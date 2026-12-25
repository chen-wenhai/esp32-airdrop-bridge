#include "airdrop_sender_session.h"

#include <string.h>

#include "airdrop_http.h"

#if defined(ESP_PLATFORM)
#include "esp_log.h"
static const char *TAG = "airdrop_sender";
#endif

#define SESSION_RESPONSE_BUFFER_BYTES 4096U
#define SESSION_DECODED_BODY_BYTES 1024U

typedef struct {
    unsigned status;
    uint8_t body[SESSION_DECODED_BODY_BYTES];
    size_t body_len;
} sender_http_response_t;

static bool transport_send_all(const airdrop_sender_transport_t *transport,
                               const uint8_t *data, size_t length)
{
    return transport && transport->send && (length == 0 || data) &&
           transport->send(transport->context, data, length);
}

static bool response_read(const airdrop_sender_transport_t *transport,
                          sender_http_response_t *response)
{
    if (!transport || !transport->recv || !response) {
        return false;
    }
    static uint8_t received_buffer[SESSION_RESPONSE_BUFFER_BYTES];
    static uint8_t decoded_buffer[SESSION_DECODED_BODY_BYTES];
    memset(response, 0, sizeof(*response));
    size_t received = 0;
    size_t header_bytes = 0;
    for (unsigned attempt = 0; attempt < 256; ++attempt) {
        if (header_bytes != 0) {
            const bool chunked = airdrop_has_chunked_transfer_encoding(received_buffer, header_bytes);
            if (chunked) {
                size_t decoded_len = 0;
                const airdrop_chunk_result_t result = airdrop_chunked_decode(
                    received_buffer + header_bytes, received - header_bytes, decoded_buffer,
                    sizeof(decoded_buffer), &decoded_len);
                if (result == AIRDROP_CHUNK_COMPLETE) {
                    if (decoded_len > sizeof(response->body)) {
                        return false;
                    }
                    memcpy(response->body, decoded_buffer, decoded_len);
                    response->body_len = decoded_len;
                    return true;
                }
                if (result == AIRDROP_CHUNK_INVALID) {
                    return false;
                }
            } else {
                size_t content_length = 0;
                bool have_length = false;
                for (size_t i = 0; i + 15 < header_bytes; ++i) {
                    if (memcmp(received_buffer + i, "Content-Length:", 15) == 0) {
                        size_t p = i + 15;
                        while (p < header_bytes && (received_buffer[p] == ' ' ||
                                                    received_buffer[p] == '\t')) {
                            ++p;
                        }
                        while (p < header_bytes && received_buffer[p] >= '0' &&
                               received_buffer[p] <= '9') {
                            content_length = content_length * 10 +
                                             (size_t)(received_buffer[p] - '0');
                            have_length = true;
                            ++p;
                        }
                        break;
                    }
                }
                if (!have_length) {
                    content_length = 0;
                }
                if (received >= header_bytes + content_length) {
                    const size_t copy = content_length < sizeof(response->body)
                                            ? content_length : sizeof(response->body);
                    memcpy(response->body, received_buffer + header_bytes, copy);
                    response->body_len = copy;
                    return true;
                }
            }
        }
        if (received >= sizeof(received_buffer)) {
            return false;
        }
        const int got = transport->recv(transport->context, received_buffer + received,
                                        sizeof(received_buffer) - received);
        if (got <= 0) {
            return false;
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
    return false;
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

bool airdrop_sender_session_ask_upload(const airdrop_sender_transport_t *transport,
                                       const airdrop_sender_job_t *job,
                                       airdrop_sender_result_t *result)
{
    if (!transport || !transport->send || !transport->recv || !job || !job->host ||
        job->host[0] == '\0' || job->port == 0 || !job->sender_computer_name ||
        !job->file_name || !job->file_type || !job->payload || job->payload_bytes == 0) {
        return false;
    }
    airdrop_sender_result_t local_result;
    memset(&local_result, 0, sizeof(local_result));
    airdrop_sender_format_transfer_id(local_result.transfer_id, job->random_transfer);
    airdrop_sender_format_sender_id(local_result.sender_id, job->random_sender);

    static uint8_t ask_body[2048];
    static uint8_t request_head[512];
    const size_t ask_body_len = airdrop_sender_build_ask_body(
        ask_body, sizeof(ask_body), job->file_name, job->file_type, job->file_size,
        job->sender_computer_name, local_result.sender_id, local_result.transfer_id);
    if (ask_body_len == 0) {
        return false;
    }
    size_t head_len = airdrop_sender_build_ask_head(request_head, sizeof(request_head), job->host,
                                                    job->port, ask_body_len);
    if (head_len == 0 || !transport_send_all(transport, request_head, head_len) ||
        !transport_send_all(transport, ask_body, ask_body_len)) {
        return false;
    }
    sender_http_response_t response;
    if (!response_read(transport, &response)) {
        return false;
    }
    local_result.ask_status = response.status;
    if (response.status != 200 ||
        !airdrop_sender_parse_ask_response(response.body, response.body_len,
                                           &local_result.ask_response) ||
        !local_result.ask_response.has_receiver_pseudonym ||
        !local_result.ask_response.has_receiver_push_token) {
        if (result) {
            *result = local_result;
        }
        return false;
    }

    const size_t dvzip_bytes = job->payload_bytes + 4U;
    head_len = airdrop_sender_build_upload_head(request_head, sizeof(request_head), dvzip_bytes,
                                                local_result.ask_response.receiver_pseudonym,
                                                local_result.ask_response.receiver_push_token,
                                                local_result.transfer_id);
    if (head_len == 0 || !transport_send_all(transport, request_head, head_len)) {
        if (result) {
            *result = local_result;
        }
        return false;
    }
    char chunk_prefix[24];
    const size_t prefix_len = format_chunk_prefix(chunk_prefix, sizeof(chunk_prefix), dvzip_bytes);
    uint8_t dvzip_header[4] = {
        (uint8_t)(0x80U | ((dvzip_bytes >> 24) & 0x7fU)),
        (uint8_t)(dvzip_bytes >> 16),
        (uint8_t)(dvzip_bytes >> 8),
        (uint8_t)dvzip_bytes,
    };
    static const uint8_t final_chunk[] = "\r\n0\r\n\r\n";
    if (prefix_len == 0 || !transport_send_all(transport, (const uint8_t *)chunk_prefix, prefix_len) ||
        !transport_send_all(transport, dvzip_header, sizeof(dvzip_header)) ||
        !transport_send_all(transport, job->payload, job->payload_bytes) ||
        !transport_send_all(transport, final_chunk, sizeof(final_chunk) - 1)) {
        if (result) {
            *result = local_result;
        }
        return false;
    }
    if (!response_read(transport, &response)) {
        if (result) {
            *result = local_result;
        }
        return false;
    }
    local_result.upload_status = response.status;
    if (result) {
        *result = local_result;
    }
    return response.status == 200;
}

// AirDrop's dvzip stream uses stored blocks of at most 128 KiB payload
// (the 4-byte block header is not part of the payload length). Larger files
// must be split across multiple blocks or the iPhone resets the upload.
#define SENDER_DVZIP_STREAM_BLOCK_BYTES 131072U
#define SENDER_STREAM_SLICE_BYTES 4096U

static bool progress_report(airdrop_sender_progress_fn progress, void *context,
                            airdrop_sender_progress_event_t event, uint64_t done,
                            uint64_t total)
{
    return progress == NULL || progress(context, event, done, total);
}

static bool send_http_chunk(const airdrop_sender_transport_t *transport, const uint8_t *data,
                            size_t bytes)
{
    char prefix[24];
    const size_t prefix_length = format_chunk_prefix(prefix, sizeof(prefix), bytes);
    static const uint8_t suffix[] = "\r\n";
    return prefix_length != 0 && transport_send_all(transport, (const uint8_t *)prefix,
                                                   prefix_length) &&
           transport_send_all(transport, data, bytes) &&
           transport_send_all(transport, suffix, sizeof(suffix) - 1);
}

bool airdrop_sender_session_ask_upload_file(const airdrop_sender_transport_t *transport,
                                            const airdrop_sender_job_t *job,
                                            const uint8_t *file_data, size_t file_bytes,
                                            airdrop_sender_progress_fn progress,
                                            void *progress_context,
                                            airdrop_sender_result_t *result)
{
    if (!transport || !transport->send || !transport->recv || !job || !job->host ||
        job->host[0] == '\0' || job->port == 0 || !job->sender_computer_name ||
        !job->file_name || !job->file_type || (file_bytes != 0 && !file_data) ||
        job->file_size != file_bytes) {
        return false;
    }
    airdrop_sender_result_t local_result;
    memset(&local_result, 0, sizeof(local_result));
    airdrop_sender_format_transfer_id(local_result.transfer_id, job->random_transfer);
    airdrop_sender_format_sender_id(local_result.sender_id, job->random_sender);

    static uint8_t ask_body[2048];
    static uint8_t request_head[512];
    const size_t ask_body_len = airdrop_sender_build_ask_body(
        ask_body, sizeof(ask_body), job->file_name, job->file_type, job->file_size,
        job->sender_computer_name, local_result.sender_id, local_result.transfer_id);
    if (ask_body_len == 0) {
        return false;
    }
    size_t head_len = airdrop_sender_build_ask_head(request_head, sizeof(request_head), job->host,
                                                    job->port, ask_body_len);
    if (head_len == 0 || !transport_send_all(transport, request_head, head_len) ||
        !transport_send_all(transport, ask_body, ask_body_len) ||
        !progress_report(progress, progress_context, AIRDROP_SENDER_PROGRESS_ASK_WAIT, 0,
                         job->file_size)) {
        return false;
    }
    sender_http_response_t response;
    if (!response_read(transport, &response)) {
        return false;
    }
    local_result.ask_status = response.status;
    if (response.status != 200 ||
        !airdrop_sender_parse_ask_response(response.body, response.body_len,
                                           &local_result.ask_response) ||
        !local_result.ask_response.has_receiver_pseudonym ||
        !local_result.ask_response.has_receiver_push_token) {
        if (result) {
            *result = local_result;
        }
        return false;
    }

    static uint8_t cpio_prefix[384];
    static uint8_t cpio_trailer[96];
    size_t prefix_bytes = airdrop_sender_build_cpio_header(
        cpio_prefix, sizeof(cpio_prefix), ".", 0040755U, 0, 1);
    if (prefix_bytes != 0) {
        const size_t file_header = airdrop_sender_build_cpio_header(
            cpio_prefix + prefix_bytes, sizeof(cpio_prefix) - prefix_bytes, job->file_name,
            0100644U, file_bytes, 2);
        prefix_bytes = file_header == 0 ? 0 : prefix_bytes + file_header;
    }
    const size_t trailer_bytes = airdrop_sender_build_cpio_header(
        cpio_trailer, sizeof(cpio_trailer), "TRAILER!!!", 0, 0, 0);
    if (prefix_bytes == 0 || trailer_bytes == 0 || file_bytes > UINT32_MAX ||
        prefix_bytes > UINT32_MAX || trailer_bytes > UINT32_MAX) {
        if (result) {
            *result = local_result;
        }
        return false;
    }
    const uint64_t cpio_total = (uint64_t)prefix_bytes + (uint64_t)file_bytes + trailer_bytes;
    const uint64_t dvzip_blocks =
        (cpio_total + SENDER_DVZIP_STREAM_BLOCK_BYTES - 1U) /
        SENDER_DVZIP_STREAM_BLOCK_BYTES;
    if (cpio_total == 0 || dvzip_blocks == 0 ||
        cpio_total + dvzip_blocks * 4U > UINT32_MAX) {
        if (result) {
            *result = local_result;
        }
        return false;
    }
    const size_t dvzip_bytes = (size_t)(cpio_total + dvzip_blocks * 4U);
    head_len = airdrop_sender_build_upload_head(request_head, sizeof(request_head), dvzip_bytes,
                                                local_result.ask_response.receiver_pseudonym,
                                                local_result.ask_response.receiver_push_token,
                                                local_result.transfer_id);
    if (head_len == 0 || !transport_send_all(transport, request_head, head_len) ||
        !progress_report(progress, progress_context, AIRDROP_SENDER_PROGRESS_UPLOAD_BEGIN, 0,
                         job->file_size)) {
        if (result) {
            *result = local_result;
        }
        return false;
    }
    static const uint8_t final_chunk[] = "0\r\n\r\n";
    bool sent_ok = true;
    size_t logical_sent = 0;
    size_t file_offset = 0;
    while (sent_ok && logical_sent < (size_t)cpio_total) {
        const size_t total_remaining = (size_t)cpio_total - logical_sent;
        const size_t block_payload = total_remaining < SENDER_DVZIP_STREAM_BLOCK_BYTES
                                         ? total_remaining
                                         : SENDER_DVZIP_STREAM_BLOCK_BYTES;
        const uint32_t encoded = (uint32_t)block_payload | 0x80000000U;
        const uint8_t block_header[4] = {
            (uint8_t)(encoded >> 24),
            (uint8_t)(encoded >> 16),
            (uint8_t)(encoded >> 8),
            (uint8_t)encoded,
        };
        sent_ok = send_http_chunk(transport, block_header, sizeof(block_header));
        size_t block_sent = 0;
        while (sent_ok && block_sent < block_payload) {
            const size_t logical = logical_sent + block_sent;
            const size_t block_room = block_payload - block_sent;
            if (logical < prefix_bytes) {
                size_t portion = prefix_bytes - logical;
                if (portion > block_room) portion = block_room;
                sent_ok = send_http_chunk(transport, cpio_prefix + logical, portion);
                if (sent_ok) block_sent += portion;
            } else if (logical < (size_t)prefix_bytes + file_bytes) {
                const size_t file_pos = logical - prefix_bytes;
                size_t portion = file_bytes - file_pos;
                if (portion > SENDER_STREAM_SLICE_BYTES) portion = SENDER_STREAM_SLICE_BYTES;
                if (portion > block_room) portion = block_room;
                sent_ok = send_http_chunk(transport, file_data + file_pos, portion);
                if (sent_ok) {
                    block_sent += portion;
                    file_offset = file_pos + portion;
                    sent_ok = progress_report(progress, progress_context,
                                              AIRDROP_SENDER_PROGRESS_UPLOAD_BYTES,
                                              file_offset, job->file_size);
                    if (!sent_ok) {
#if defined(ESP_PLATFORM)
                        ESP_LOGW(TAG, "SENDER-UPLOAD-PROGRESS-FAIL offset=%u file=%u",
                                 (unsigned)file_offset, (unsigned)file_bytes);
#endif
                    }
                } else {
#if defined(ESP_PLATFORM)
                    ESP_LOGW(TAG, "SENDER-UPLOAD-CHUNK-FAIL offset=%u slice=%u file=%u",
                             (unsigned)file_pos, (unsigned)portion, (unsigned)file_bytes);
#endif
                }
            } else {
                const size_t trailer_pos = logical - (size_t)prefix_bytes - file_bytes;
                if (trailer_pos >= trailer_bytes) {
                    sent_ok = false;
                    break;
                }
                size_t portion = trailer_bytes - trailer_pos;
                if (portion > block_room) portion = block_room;
                sent_ok = send_http_chunk(transport, cpio_trailer + trailer_pos, portion);
                if (sent_ok) block_sent += portion;
            }
        }
        logical_sent += block_sent;
    }
    if (sent_ok) {
        sent_ok = transport_send_all(transport, final_chunk, sizeof(final_chunk) - 1);
    }
    if (!sent_ok) {
#if defined(ESP_PLATFORM)
        ESP_LOGW(TAG, "SENDER-UPLOAD-SEND-FAIL file_offset=%u file=%u logical=%u/%u",
                 (unsigned)file_offset, (unsigned)file_bytes,
                 (unsigned)logical_sent, (unsigned)cpio_total);
#endif
        if (result) {
            *result = local_result;
        }
        return false;
    }
    if (!response_read(transport, &response)) {
#if defined(ESP_PLATFORM)
        ESP_LOGW(TAG, "SENDER-UPLOAD-RESPONSE-FAIL file_offset=%u file=%u",
                 (unsigned)file_offset, (unsigned)file_bytes);
#endif
        if (result) {
            *result = local_result;
        }
        return false;
    }
    local_result.upload_status = response.status;
    if (result) {
        *result = local_result;
    }
    return response.status == 200;
}

bool airdrop_sender_session_discover(const airdrop_sender_transport_t *transport,
                                     const char *host, uint16_t port, unsigned *http_status)
{
    if (http_status) {
        *http_status = 0;
    }
    if (!transport || !transport->send || !transport->recv || !host || host[0] == '\0' ||
        port == 0) {
        return false;
    }
    uint8_t body[64];
    uint8_t head[512];
    const size_t body_len = airdrop_sender_build_discover_body(body, sizeof(body));
    const size_t head_len = airdrop_sender_build_discover_head(head, sizeof(head), host, port,
                                                               body_len);
    if (body_len == 0 || head_len == 0 || !transport_send_all(transport, head, head_len) ||
        !transport_send_all(transport, body, body_len)) {
        return false;
    }
    sender_http_response_t response;
    if (!response_read(transport, &response)) {
        return false;
    }
    if (http_status) {
        *http_status = response.status;
    }
    return response.status == 200;
}
