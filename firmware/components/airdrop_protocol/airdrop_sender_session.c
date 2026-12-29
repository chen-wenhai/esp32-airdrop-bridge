#include "airdrop_sender_session.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "airdrop_http.h"

#if defined(ESP_PLATFORM)
#include "esp_log.h"
static const char *TAG = "airdrop_sender";
#endif

#define SESSION_RESPONSE_BUFFER_BYTES 4096U
#define SESSION_DECODED_BODY_BYTES 1024U
#define SESSION_ASK_BODY_BYTES 2048U
#define SESSION_REQUEST_HEAD_BYTES 512U
#define SESSION_CPIO_PREFIX_BYTES (78U + 76U + AIRDROP_SENDER_FILE_NAME_BYTES)
#define SESSION_CPIO_TRAILER_BYTES 96U

// AirDrop's dvzip stream uses stored blocks of at most 128 KiB payload
// (the 4-byte block header is not part of the payload length). Larger files
// must be split across multiple blocks or the iPhone resets the upload.
#define SENDER_DVZIP_STREAM_BLOCK_BYTES 131072U
#define SENDER_STREAM_SLICE_BYTES 4080U

typedef struct {
    unsigned status;
    uint8_t body[SESSION_DECODED_BODY_BYTES];
    size_t body_len;
} sender_http_response_t;

// One scratch block per session keeps response_read() and the Ask/Upload
// builders re-entrant. Previously these were function-local statics shared by
// every caller (and by the legacy and streaming interfaces).
typedef struct {
    uint8_t received[SESSION_RESPONSE_BUFFER_BYTES];
    uint8_t ask_body[SESSION_ASK_BODY_BYTES];
    uint8_t request_head[SESSION_REQUEST_HEAD_BYTES];
    uint8_t cpio_prefix[SESSION_CPIO_PREFIX_BYTES];
    uint8_t cpio_trailer[SESSION_CPIO_TRAILER_BYTES];
    sender_http_response_t response;
} sender_session_scratch_t;

typedef struct {
    const airdrop_sender_transport_t *transport;
    size_t total;
    size_t written;
    size_t block_remaining;
    uint8_t *chunk_buffer;
    size_t chunk_capacity;
} sender_dvzip_writer_t;

static bool transport_cancelled(const airdrop_sender_transport_t *transport)
{
    return transport != NULL && transport->cancelled != NULL &&
           transport->cancelled(transport->context);
}

static airdrop_sender_failure_t send_failure(const airdrop_sender_transport_t *transport)
{
    return transport_cancelled(transport) ? AIRDROP_SENDER_FAILURE_CANCELLED
                                          : AIRDROP_SENDER_FAILURE_SEND_FAILED;
}

static bool transport_send_all(const airdrop_sender_transport_t *transport,
                               const uint8_t *data, size_t length)
{
    if (!transport || !transport->send || (length != 0 && data == NULL) ||
        transport_cancelled(transport)) {
        return false;
    }
    return transport->send(transport->context, data, length);
}

static bool ascii_equal_ci(const uint8_t *value, const char *literal, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        unsigned char a = value[i];
        unsigned char b = (unsigned char)literal[i];
        if (a >= 'A' && a <= 'Z') {
            a = (unsigned char)(a + ('a' - 'A'));
        }
        if (b >= 'A' && b <= 'Z') {
            b = (unsigned char)(b + ('a' - 'A'));
        }
        if (a != b) {
            return false;
        }
    }
    return true;
}

// Parses an optional Content-Length response header case-insensitively.
// A missing header yields zero; a malformed, overflowing or over-capacity
// value is rejected instead of being silently truncated.
static bool response_content_length(const uint8_t *headers, size_t header_bytes,
                                    size_t max_length, size_t *length_out)
{
    size_t position = 0;
    while (position + 1 < header_bytes) {
        if (headers[position] == '\r' && headers[position + 1] == '\n') {
            position += 2;
            break;
        }
        ++position;
    }
    while (position + 1 < header_bytes) {
        const size_t line_start = position;
        size_t line_end = position;
        while (line_end + 1 < header_bytes &&
               !(headers[line_end] == '\r' && headers[line_end + 1] == '\n')) {
            ++line_end;
        }
        if (line_end + 1 >= header_bytes) {
            return false;
        }
        const size_t line_length = line_end - line_start;
        if (line_length == 0) {
            break;
        }
        static const char name[] = "Content-Length";
        const size_t name_length = sizeof(name) - 1;
        if (line_length > name_length && headers[line_start + name_length] == ':' &&
            ascii_equal_ci(headers + line_start, name, name_length)) {
            size_t p = line_start + name_length + 1;
            while (p < line_end && (headers[p] == ' ' || headers[p] == '\t')) {
                ++p;
            }
            const size_t digit_start = p;
            size_t value = 0;
            while (p < line_end && headers[p] >= '0' && headers[p] <= '9') {
                const size_t digit = (size_t)(headers[p] - '0');
                if (value > (SIZE_MAX - digit) / 10U) {
                    return false;
                }
                value = value * 10U + digit;
                if (value > max_length) {
                    return false;
                }
                ++p;
            }
            if (p == digit_start) {
                return false;
            }
            while (p < line_end && (headers[p] == ' ' || headers[p] == '\t')) {
                ++p;
            }
            if (p != line_end) {
                return false;
            }
            *length_out = value;
            return true;
        }
        position = line_end + 2;
    }
    *length_out = 0;
    return true;
}

typedef enum {
    SENDER_HTTP_OK = 0,
    SENDER_HTTP_TIMEOUT,
    SENDER_HTTP_CLOSED,
    SENDER_HTTP_ERROR,
    SENDER_HTTP_INVALID,
    SENDER_HTTP_CANCELLED,
} sender_http_result_t;

static airdrop_sender_failure_t ask_read_failure(sender_http_result_t result)
{
    switch (result) {
    case SENDER_HTTP_TIMEOUT:
        return AIRDROP_SENDER_FAILURE_ASK_TIMEOUT;
    case SENDER_HTTP_CLOSED:
        return AIRDROP_SENDER_FAILURE_ASK_CLOSED;
    case SENDER_HTTP_ERROR:
        return AIRDROP_SENDER_FAILURE_ASK_ERROR;
    case SENDER_HTTP_CANCELLED:
        return AIRDROP_SENDER_FAILURE_CANCELLED;
    default:
        return AIRDROP_SENDER_FAILURE_RESPONSE_INVALID;
    }
}

static airdrop_sender_failure_t upload_read_failure(sender_http_result_t result)
{
    switch (result) {
    case SENDER_HTTP_TIMEOUT:
        return AIRDROP_SENDER_FAILURE_UPLOAD_TIMEOUT;
    case SENDER_HTTP_CLOSED:
        return AIRDROP_SENDER_FAILURE_UPLOAD_CLOSED;
    case SENDER_HTTP_ERROR:
        return AIRDROP_SENDER_FAILURE_UPLOAD_ERROR;
    case SENDER_HTTP_CANCELLED:
        return AIRDROP_SENDER_FAILURE_CANCELLED;
    default:
        return AIRDROP_SENDER_FAILURE_RESPONSE_INVALID;
    }
}

static sender_http_result_t response_read(const airdrop_sender_transport_t *transport,
                                          sender_http_response_t *response,
                                          uint8_t *received_buffer, size_t received_capacity)
{
    if (!transport || !transport->recv || !response || !received_buffer ||
        received_capacity == 0) {
        return SENDER_HTTP_INVALID;
    }
    memset(response, 0, sizeof(*response));
    size_t received = 0;
    size_t header_bytes = 0;
    for (unsigned attempt = 0; attempt < 256; ++attempt) {
        if (transport_cancelled(transport)) {
            return SENDER_HTTP_CANCELLED;
        }
        if (header_bytes != 0) {
            const bool chunked = airdrop_has_chunked_transfer_encoding(received_buffer, header_bytes);
            if (chunked) {
                size_t decoded_len = 0;
                const airdrop_chunk_result_t result = airdrop_chunked_decode(
                    received_buffer + header_bytes, received - header_bytes, response->body,
                    sizeof(response->body), &decoded_len);
                if (result == AIRDROP_CHUNK_COMPLETE) {
                    response->body_len = decoded_len;
                    return SENDER_HTTP_OK;
                }
                if (result == AIRDROP_CHUNK_INVALID) {
                    return SENDER_HTTP_INVALID;
                }
            } else {
                size_t content_length = 0;
                if (!response_content_length(received_buffer, header_bytes,
                                             sizeof(response->body), &content_length)) {
                    return SENDER_HTTP_INVALID;
                }
                if (received - header_bytes >= content_length) {
                    if (content_length != 0) {
                        memcpy(response->body, received_buffer + header_bytes, content_length);
                    }
                    response->body_len = content_length;
                    return SENDER_HTTP_OK;
                }
            }
        }
        if (received >= received_capacity) {
            return SENDER_HTTP_INVALID;
        }
        if (transport_cancelled(transport)) {
            return SENDER_HTTP_CANCELLED;
        }
        const int got = transport->recv(transport->context, received_buffer + received,
                                        received_capacity - received);
        if (got == AIRDROP_SENDER_RECV_CANCELLED ||
            ((got == 0 || got == AIRDROP_SENDER_RECV_TIMEOUT ||
              got == AIRDROP_SENDER_RECV_ERROR) &&
             transport_cancelled(transport))) {
            return SENDER_HTTP_CANCELLED;
        }
        if (got == 0) {
            return SENDER_HTTP_CLOSED;
        }
        if (got == AIRDROP_SENDER_RECV_TIMEOUT) {
            return SENDER_HTTP_TIMEOUT;
        }
        if (got < 0) {
            return SENDER_HTTP_ERROR;
        }
        received += (size_t)got;
        if (header_bytes == 0) {
            for (size_t i = 0; i + 3 < received; ++i) {
                if (memcmp(received_buffer + i, "\r\n\r\n", 4) == 0) {
                    header_bytes = i + 4;
                    break;
                }
            }
            if (header_bytes != 0) {
                response->status = airdrop_sender_parse_http_status(received_buffer, header_bytes);
            }
        }
    }
    return SENDER_HTTP_INVALID;
}

static size_t format_chunk_prefix(char *output, size_t capacity, size_t value)
{
    static const char hex[] = "0123456789abcdef";
    char reversed[16];
    size_t count = 0;
    do {
        reversed[count++] = hex[value & 0x0fU];
        value >>= 4;
    } while (value != 0);
    size_t length = 0;
    while (count > 0 && length + 3 <= capacity) {
        output[length++] = reversed[--count];
    }
    if (length + 2 > capacity) {
        return 0;
    }
    output[length++] = '\r';
    output[length++] = '\n';
    return length;
}

// Frames prefix + payload + CRLF into one caller-provided bounded scratch
// buffer and hands the whole chunk to the transport in a single call. This
// avoids three TLS writes (and their WANT_READ/WANT_WRITE polling overhead)
// per upload slice while producing the exact same HTTP chunked wire bytes.
static bool send_http_chunk_buffered(const airdrop_sender_transport_t *transport,
                                     uint8_t *scratch, size_t scratch_capacity,
                                     const uint8_t *data, size_t bytes)
{
    char prefix[24];
    const size_t prefix_length = format_chunk_prefix(prefix, sizeof(prefix), bytes);
    if (prefix_length == 0 || scratch == NULL || bytes > scratch_capacity ||
        scratch_capacity - bytes < prefix_length + 2U ||
        (bytes != 0 && data == NULL)) {
        return false;
    }
    memcpy(scratch, prefix, prefix_length);
    if (bytes != 0) {
        memcpy(scratch + prefix_length, data, bytes);
    }
    scratch[prefix_length + bytes] = '\r';
    scratch[prefix_length + bytes + 1U] = '\n';
    return transport_send_all(transport, scratch, prefix_length + bytes + 2U);
}

static bool sender_dvzip_layout(size_t cpio_total, size_t *dvzip_bytes)
{
    if (cpio_total == 0) {
        return false;
    }
    const uint64_t blocks =
        ((uint64_t)cpio_total + SENDER_DVZIP_STREAM_BLOCK_BYTES - 1U) /
        SENDER_DVZIP_STREAM_BLOCK_BYTES;
    if (blocks == 0) {
        return false;
    }
    const uint64_t total = (uint64_t)cpio_total + blocks * 4U;
    if (total > UINT32_MAX) {
        return false;
    }
    *dvzip_bytes = (size_t)total;
    return true;
}

static void sender_dvzip_writer_init(sender_dvzip_writer_t *writer,
                                     const airdrop_sender_transport_t *transport,
                                     size_t cpio_total, uint8_t *chunk_buffer,
                                     size_t chunk_capacity)
{
    writer->transport = transport;
    writer->total = cpio_total;
    writer->written = 0;
    writer->block_remaining = 0;
    writer->chunk_buffer = chunk_buffer;
    writer->chunk_capacity = chunk_capacity;
}

static bool sender_dvzip_writer_begin_block(sender_dvzip_writer_t *writer)
{
    const size_t remaining = writer->total - writer->written;
    const size_t block_payload = remaining < SENDER_DVZIP_STREAM_BLOCK_BYTES
                                     ? remaining
                                     : SENDER_DVZIP_STREAM_BLOCK_BYTES;
    if (block_payload == 0) {
        return false;
    }
    const uint32_t encoded = (uint32_t)block_payload | 0x80000000U;
    const uint8_t block_header[4] = {
        (uint8_t)(encoded >> 24),
        (uint8_t)(encoded >> 16),
        (uint8_t)(encoded >> 8),
        (uint8_t)encoded,
    };
    if (!send_http_chunk_buffered(writer->transport, writer->chunk_buffer,
                                  writer->chunk_capacity, block_header,
                                  sizeof(block_header))) {
        return false;
    }
    writer->block_remaining = block_payload;
    return true;
}

// Writes CPIO bytes as one or more stored dvzip blocks, each carried in
// bounded HTTP chunks. Both the legacy contiguous-CPIO interface and the
// file-streaming interface use this single framing implementation.
static bool sender_dvzip_writer_write(sender_dvzip_writer_t *writer, const uint8_t *data,
                                      size_t length)
{
    if (length > writer->total - writer->written) {
        return false;
    }
    while (length > 0) {
        if (writer->block_remaining == 0 && !sender_dvzip_writer_begin_block(writer)) {
            return false;
        }
        size_t portion = length;
        if (portion > writer->block_remaining) {
            portion = writer->block_remaining;
        }
        if (portion > SENDER_STREAM_SLICE_BYTES) {
            portion = SENDER_STREAM_SLICE_BYTES;
        }
        if (!send_http_chunk_buffered(writer->transport, writer->chunk_buffer,
                                      writer->chunk_capacity, data, portion)) {
            return false;
        }
        data += portion;
        length -= portion;
        writer->written += portion;
        writer->block_remaining -= portion;
    }
    return true;
}

static bool sender_session_ask_upload_with_scratch(const airdrop_sender_transport_t *transport,
                                                   const airdrop_sender_job_t *job,
                                                   airdrop_sender_result_t *result,
                                                   sender_session_scratch_t *scratch)
{
    if (!transport || !transport->send || !transport->recv || !job || !job->host ||
        job->host[0] == '\0' || job->port == 0 || !job->sender_computer_name ||
        !job->file_name || !job->file_type || !job->payload || job->payload_bytes == 0 ||
        !scratch) {
        return false;
    }
    airdrop_sender_result_t local_result;
    memset(&local_result, 0, sizeof(local_result));
    airdrop_sender_format_transfer_id(local_result.transfer_id, job->random_transfer);
    airdrop_sender_format_sender_id(local_result.sender_id, job->random_sender);

    const size_t ask_body_len = airdrop_sender_build_ask_body(
        scratch->ask_body, sizeof(scratch->ask_body), job->file_name, job->file_type,
        job->file_size, job->sender_computer_name, local_result.sender_id,
        local_result.transfer_id);
    if (ask_body_len == 0) {
        return false;
    }
    size_t head_len = airdrop_sender_build_ask_head(
        scratch->request_head, sizeof(scratch->request_head), job->host, job->port, ask_body_len);
    if (head_len == 0) {
        return false;
    }
    if (!transport_send_all(transport, scratch->request_head, head_len) ||
        !transport_send_all(transport, scratch->ask_body, ask_body_len)) {
        local_result.failure = send_failure(transport);
        if (result) {
            *result = local_result;
        }
        return false;
    }
    const sender_http_result_t ask_read = response_read(
        transport, &scratch->response, scratch->received, sizeof(scratch->received));
    if (ask_read != SENDER_HTTP_OK) {
        local_result.failure = ask_read_failure(ask_read);
        if (result) {
            *result = local_result;
        }
        return false;
    }
    local_result.ask_status = scratch->response.status;
    if (scratch->response.status != 200 ||
        !airdrop_sender_parse_ask_response(scratch->response.body, scratch->response.body_len,
                                           &local_result.ask_response) ||
        !local_result.ask_response.has_receiver_pseudonym ||
        !local_result.ask_response.has_receiver_push_token) {
        if (result) {
            *result = local_result;
        }
        return false;
    }

    size_t dvzip_bytes = 0;
    if (!sender_dvzip_layout(job->payload_bytes, &dvzip_bytes)) {
        if (result) {
            *result = local_result;
        }
        return false;
    }
    head_len = airdrop_sender_build_upload_head(
        scratch->request_head, sizeof(scratch->request_head), dvzip_bytes,
        local_result.ask_response.receiver_pseudonym,
        local_result.ask_response.receiver_push_token, local_result.transfer_id);
    if (head_len == 0 || !transport_send_all(transport, scratch->request_head, head_len)) {
        local_result.failure = head_len == 0 ? AIRDROP_SENDER_FAILURE_SEND_FAILED
                                             : send_failure(transport);
        if (result) {
            *result = local_result;
        }
        return false;
    }
    sender_dvzip_writer_t writer;
    sender_dvzip_writer_init(&writer, transport, job->payload_bytes, scratch->received,
                             sizeof(scratch->received));
    static const uint8_t final_chunk[] = "0\r\n\r\n";
    if (!sender_dvzip_writer_write(&writer, job->payload, job->payload_bytes) ||
        !transport_send_all(transport, final_chunk, sizeof(final_chunk) - 1)) {
        local_result.failure = send_failure(transport);
        if (result) {
            *result = local_result;
        }
        return false;
    }
    local_result.upload_complete_sent = true;
    const sender_http_result_t upload_read = response_read(
        transport, &scratch->response, scratch->received, sizeof(scratch->received));
    if (upload_read != SENDER_HTTP_OK) {
        local_result.failure = upload_read_failure(upload_read);
        if (result) {
            *result = local_result;
        }
        return false;
    }
    local_result.upload_status = scratch->response.status;
    if (result) {
        *result = local_result;
    }
    return scratch->response.status == 200;
}

bool airdrop_sender_session_ask_upload(const airdrop_sender_transport_t *transport,
                                       const airdrop_sender_job_t *job,
                                       airdrop_sender_result_t *result)
{
    sender_session_scratch_t *scratch = (sender_session_scratch_t *)malloc(sizeof(*scratch));
    if (scratch == NULL) {
        return false;
    }
    const bool ok = sender_session_ask_upload_with_scratch(transport, job, result, scratch);
    free(scratch);
    return ok;
}

static bool progress_report(airdrop_sender_progress_fn progress, void *context,
                            airdrop_sender_progress_event_t event, uint64_t done,
                            uint64_t total)
{
    return progress == NULL || progress(context, event, done, total);
}

static bool sender_session_ask_upload_file_with_scratch(
    const airdrop_sender_transport_t *transport, const airdrop_sender_job_t *job,
    const uint8_t *file_data, size_t file_bytes, airdrop_sender_progress_fn progress,
    void *progress_context, airdrop_sender_result_t *result, sender_session_scratch_t *scratch)
{
    if (!transport || !transport->send || !transport->recv || !job || !job->host ||
        job->host[0] == '\0' || job->port == 0 || !job->sender_computer_name ||
        !job->file_name || !job->file_type || (file_bytes != 0 && !file_data) ||
        job->file_size != file_bytes || !scratch) {
        return false;
    }
    airdrop_sender_result_t local_result;
    memset(&local_result, 0, sizeof(local_result));
    airdrop_sender_format_transfer_id(local_result.transfer_id, job->random_transfer);
    airdrop_sender_format_sender_id(local_result.sender_id, job->random_sender);

    const size_t ask_body_len = airdrop_sender_build_ask_body(
        scratch->ask_body, sizeof(scratch->ask_body), job->file_name, job->file_type,
        job->file_size, job->sender_computer_name, local_result.sender_id,
        local_result.transfer_id);
    if (ask_body_len == 0) {
        return false;
    }
    size_t head_len = airdrop_sender_build_ask_head(
        scratch->request_head, sizeof(scratch->request_head), job->host, job->port, ask_body_len);
    if (head_len == 0) {
        return false;
    }
    if (!transport_send_all(transport, scratch->request_head, head_len) ||
        !transport_send_all(transport, scratch->ask_body, ask_body_len)) {
        local_result.failure = send_failure(transport);
        if (result) {
            *result = local_result;
        }
        return false;
    }
    if (!progress_report(progress, progress_context, AIRDROP_SENDER_PROGRESS_ASK_WAIT, 0,
                         job->file_size)) {
        local_result.failure = transport_cancelled(transport)
                                   ? AIRDROP_SENDER_FAILURE_CANCELLED
                                   : AIRDROP_SENDER_FAILURE_PROGRESS_CANCELLED;
        if (result) {
            *result = local_result;
        }
        return false;
    }
    if (transport_cancelled(transport)) {
        local_result.failure = AIRDROP_SENDER_FAILURE_CANCELLED;
        if (result) {
            *result = local_result;
        }
        return false;
    }
    const sender_http_result_t ask_read = response_read(
        transport, &scratch->response, scratch->received, sizeof(scratch->received));
    if (ask_read != SENDER_HTTP_OK) {
        local_result.failure = ask_read_failure(ask_read);
        if (result) {
            *result = local_result;
        }
        return false;
    }
    local_result.ask_status = scratch->response.status;
    if (scratch->response.status != 200 ||
        !airdrop_sender_parse_ask_response(scratch->response.body, scratch->response.body_len,
                                           &local_result.ask_response) ||
        !local_result.ask_response.has_receiver_pseudonym ||
        !local_result.ask_response.has_receiver_push_token) {
        if (result) {
            *result = local_result;
        }
        return false;
    }

    size_t prefix_bytes = airdrop_sender_build_cpio_header(
        scratch->cpio_prefix, sizeof(scratch->cpio_prefix), ".", 0040755U, 0, 1);
    if (prefix_bytes != 0) {
        const size_t file_header = airdrop_sender_build_cpio_header(
            scratch->cpio_prefix + prefix_bytes, sizeof(scratch->cpio_prefix) - prefix_bytes,
            job->file_name, 0100644U, file_bytes, 2);
        prefix_bytes = file_header == 0 ? 0 : prefix_bytes + file_header;
    }
    const size_t trailer_bytes = airdrop_sender_build_cpio_header(
        scratch->cpio_trailer, sizeof(scratch->cpio_trailer), "TRAILER!!!", 0, 0, 0);
    const uint64_t cpio_total_u64 =
        (uint64_t)prefix_bytes + (uint64_t)file_bytes + (uint64_t)trailer_bytes;
    if (prefix_bytes == 0 || trailer_bytes == 0 || file_bytes > UINT32_MAX ||
        prefix_bytes > UINT32_MAX || trailer_bytes > UINT32_MAX || cpio_total_u64 == 0 ||
        cpio_total_u64 > SIZE_MAX) {
        if (result) {
            *result = local_result;
        }
        return false;
    }
    const size_t cpio_total = (size_t)cpio_total_u64;
    size_t dvzip_bytes = 0;
    if (!sender_dvzip_layout(cpio_total, &dvzip_bytes)) {
        if (result) {
            *result = local_result;
        }
        return false;
    }
    head_len = airdrop_sender_build_upload_head(
        scratch->request_head, sizeof(scratch->request_head), dvzip_bytes,
        local_result.ask_response.receiver_pseudonym,
        local_result.ask_response.receiver_push_token, local_result.transfer_id);
    if (head_len == 0) {
        local_result.failure = AIRDROP_SENDER_FAILURE_SEND_FAILED;
        if (result) {
            *result = local_result;
        }
        return false;
    }
    if (!transport_send_all(transport, scratch->request_head, head_len)) {
        local_result.failure = send_failure(transport);
        if (result) {
            *result = local_result;
        }
        return false;
    }
    if (!progress_report(progress, progress_context, AIRDROP_SENDER_PROGRESS_UPLOAD_BEGIN, 0,
                         job->file_size)) {
        local_result.failure = transport_cancelled(transport)
                                   ? AIRDROP_SENDER_FAILURE_CANCELLED
                                   : AIRDROP_SENDER_FAILURE_PROGRESS_CANCELLED;
        if (result) {
            *result = local_result;
        }
        return false;
    }
    static const uint8_t final_chunk[] = "0\r\n\r\n";
    sender_dvzip_writer_t writer;
    sender_dvzip_writer_init(&writer, transport, cpio_total, scratch->received,
                             sizeof(scratch->received));
    bool sent_ok = sender_dvzip_writer_write(&writer, scratch->cpio_prefix, prefix_bytes);
    bool progress_cancelled = false;
    size_t file_offset = 0;
    while (sent_ok && file_offset < file_bytes) {
        size_t portion = file_bytes - file_offset;
        if (portion > SENDER_STREAM_SLICE_BYTES) {
            portion = SENDER_STREAM_SLICE_BYTES;
        }
        sent_ok = sender_dvzip_writer_write(&writer, file_data + file_offset, portion);
        if (!sent_ok) {
#if defined(ESP_PLATFORM)
            ESP_LOGW(TAG, "SENDER-UPLOAD-CHUNK-FAIL offset=%u slice=%u file=%u",
                     (unsigned)file_offset, (unsigned)portion, (unsigned)file_bytes);
#endif
            break;
        }
        file_offset += portion;
        sent_ok = progress_report(progress, progress_context,
                                  AIRDROP_SENDER_PROGRESS_UPLOAD_BYTES, file_offset,
                                  job->file_size);
        if (!sent_ok) {
#if defined(ESP_PLATFORM)
            ESP_LOGW(TAG, "SENDER-UPLOAD-PROGRESS-FAIL offset=%u file=%u",
                     (unsigned)file_offset, (unsigned)file_bytes);
#endif
            progress_cancelled = true;
            break;
        }
    }
    if (sent_ok) {
        sent_ok = sender_dvzip_writer_write(&writer, scratch->cpio_trailer, trailer_bytes) &&
                  writer.written == cpio_total;
    }
    if (sent_ok) {
        sent_ok = transport_send_all(transport, final_chunk, sizeof(final_chunk) - 1);
    }
    if (!sent_ok) {
#if defined(ESP_PLATFORM)
        ESP_LOGW(TAG, "SENDER-UPLOAD-SEND-FAIL file_offset=%u file=%u logical=%u/%u",
                 (unsigned)file_offset, (unsigned)file_bytes, (unsigned)writer.written,
                 (unsigned)cpio_total);
#endif
        local_result.failure = transport_cancelled(transport)
                                   ? AIRDROP_SENDER_FAILURE_CANCELLED
                                   : (progress_cancelled
                                          ? AIRDROP_SENDER_FAILURE_PROGRESS_CANCELLED
                                          : AIRDROP_SENDER_FAILURE_SEND_FAILED);
        if (result) {
            *result = local_result;
        }
        return false;
    }
    local_result.upload_complete_sent = true;
    const sender_http_result_t upload_read = response_read(
        transport, &scratch->response, scratch->received, sizeof(scratch->received));
    if (upload_read != SENDER_HTTP_OK) {
#if defined(ESP_PLATFORM)
        ESP_LOGW(TAG, "SENDER-UPLOAD-RESPONSE-FAIL file_offset=%u file=%u",
                 (unsigned)file_offset, (unsigned)file_bytes);
#endif
        local_result.failure = upload_read_failure(upload_read);
        if (result) {
            *result = local_result;
        }
        return false;
    }
    local_result.upload_status = scratch->response.status;
    if (result) {
        *result = local_result;
    }
    return scratch->response.status == 200;
}

bool airdrop_sender_session_ask_upload_file(const airdrop_sender_transport_t *transport,
                                            const airdrop_sender_job_t *job,
                                            const uint8_t *file_data, size_t file_bytes,
                                            airdrop_sender_progress_fn progress,
                                            void *progress_context,
                                            airdrop_sender_result_t *result)
{
    sender_session_scratch_t *scratch = (sender_session_scratch_t *)malloc(sizeof(*scratch));
    if (scratch == NULL) {
        return false;
    }
    const bool ok = sender_session_ask_upload_file_with_scratch(
        transport, job, file_data, file_bytes, progress, progress_context, result, scratch);
    free(scratch);
    return ok;
}

static bool sender_session_discover_with_scratch(const airdrop_sender_transport_t *transport,
                                                 const char *host, uint16_t port,
                                                 unsigned *http_status,
                                                 sender_session_scratch_t *scratch)
{
    if (http_status) {
        *http_status = 0;
    }
    if (!transport || !transport->send || !transport->recv || !host || host[0] == '\0' ||
        port == 0 || !scratch) {
        return false;
    }
    uint8_t body[64];
    const size_t body_len = airdrop_sender_build_discover_body(body, sizeof(body));
    const size_t head_len = airdrop_sender_build_discover_head(
        scratch->request_head, sizeof(scratch->request_head), host, port, body_len);
    if (body_len == 0 || head_len == 0 ||
        !transport_send_all(transport, scratch->request_head, head_len) ||
        !transport_send_all(transport, body, body_len)) {
        return false;
    }
    if (response_read(transport, &scratch->response, scratch->received,
                      sizeof(scratch->received)) != SENDER_HTTP_OK) {
        return false;
    }
    if (http_status) {
        *http_status = scratch->response.status;
    }
    return scratch->response.status == 200;
}

bool airdrop_sender_session_discover(const airdrop_sender_transport_t *transport,
                                     const char *host, uint16_t port, unsigned *http_status)
{
    sender_session_scratch_t *scratch = (sender_session_scratch_t *)malloc(sizeof(*scratch));
    if (scratch == NULL) {
        if (http_status) {
            *http_status = 0;
        }
        return false;
    }
    const bool ok = sender_session_discover_with_scratch(transport, host, port, http_status,
                                                         scratch);
    free(scratch);
    return ok;
}

airdrop_sender_outcome_t airdrop_sender_classify_outcome(
    bool ok, bool cancel_requested, bool was_waiting_accept,
    const airdrop_sender_result_t *result)
{
    airdrop_sender_outcome_t outcome = {
        .status = AIRDROP_SENDER_OUTCOME_FAILED,
        .error = "connection_lost",
    };
    if (ok) {
        outcome.status = AIRDROP_SENDER_OUTCOME_COMPLETE;
        outcome.error = "";
        return outcome;
    }
    const airdrop_sender_failure_t failure =
        result != NULL ? result->failure : AIRDROP_SENDER_FAILURE_NONE;
    if (cancel_requested || failure == AIRDROP_SENDER_FAILURE_CANCELLED ||
        failure == AIRDROP_SENDER_FAILURE_PROGRESS_CANCELLED) {
        outcome.status = AIRDROP_SENDER_OUTCOME_CANCELLED;
        outcome.error = "cancelled";
        return outcome;
    }
    if (result == NULL) {
        return outcome;
    }
    if (result->ask_status == 0 && was_waiting_accept) {
        outcome.error = failure == AIRDROP_SENDER_FAILURE_ASK_TIMEOUT
                            ? "accept_timeout"
                            : "connection_lost";
        return outcome;
    }
    if (result->ask_status != 0 && result->ask_status != 200) {
        outcome.status = AIRDROP_SENDER_OUTCOME_REJECTED;
        outcome.error = "ask_rejected";
        return outcome;
    }
    if (result->ask_status == 200 && result->upload_status != 200) {
        if (result->upload_status != 0) {
            outcome.error = "upload_failed";
        } else if (result->upload_complete_sent) {
            outcome.status = AIRDROP_SENDER_OUTCOME_UNCERTAIN;
            outcome.error = "upload_uncertain";
        } else if (failure == AIRDROP_SENDER_FAILURE_UPLOAD_CLOSED ||
                   failure == AIRDROP_SENDER_FAILURE_UPLOAD_ERROR ||
                   failure == AIRDROP_SENDER_FAILURE_SEND_FAILED) {
            outcome.error = "connection_lost";
        } else {
            outcome.error = "upload_no_response";
        }
    }
    return outcome;
}
