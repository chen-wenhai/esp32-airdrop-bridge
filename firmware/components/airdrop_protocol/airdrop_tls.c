#include "airdrop_tls.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdkconfig.h"
#include "airdrop_http.h"
#include "airdrop_upload.h"
#include "ask_response.inc"
#include "discover_response.inc"
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
#include "awdl_tls_trace.h"
#endif
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/version.h"
#include "mbedtls/x509_crt.h"

extern const unsigned char s3bridge_lab_cert_pem_start[] asm("_binary_s3bridge_lab_cert_pem_start");
extern const unsigned char s3bridge_lab_cert_pem_end[] asm("_binary_s3bridge_lab_cert_pem_end");
extern const unsigned char s3bridge_lab_key_pem_start[] asm("_binary_s3bridge_lab_key_pem_start");
extern const unsigned char s3bridge_lab_key_pem_end[] asm("_binary_s3bridge_lab_key_pem_end");

enum {
    TLS_TASK_STACK_BYTES = 16384,
    TLS_REQUEST_BYTES = 16384,
    TLS_HEADER_LIMIT_BYTES = 4096,
    TLS_HANDSHAKE_TIMEOUT_MS = 45000,
    TLS_REQUEST_TIMEOUT_MS = 20000,
    TLS_RESPONSE_TIMEOUT_MS = 20000,
    TLS_UPLOAD_TIMEOUT_MS = 30000,
    TLS_UPLOAD_MAX_BODY_BYTES = 65536,
    TLS_UPLOAD_MAX_CPIO_BYTES = 65536,
    TLS_MAX_CONNECTIONS = 64,
    TLS_DECODED_BODY_BYTES = 8192,
};

static const char *TAG = "airdrop_tls";
static uint16_t listener_port;
static bool listener_started;
static uint8_t request_buffer[TLS_REQUEST_BYTES];
static uint8_t decoded_body[TLS_DECODED_BODY_BYTES];

typedef struct {
    mbedtls_x509_crt certificate;
    mbedtls_pk_context private_key;
    mbedtls_ssl_config config;
    mbedtls_ssl_context ssl;
    mbedtls_net_context net;
} tls_session_t;

static tls_session_t session;

static size_t find_header_end(const uint8_t *data, size_t length)
{
    for (size_t i = 0; i + 3 < length; ++i) {
        if (memcmp(data + i, "\r\n\r\n", 4) == 0) {
            return i + 4;
        }
    }
    return 0;
}

static bool starts_with_case(const uint8_t *data, size_t length, const char *prefix)
{
    const size_t prefix_length = strlen(prefix);
    if (length < prefix_length) {
        return false;
    }
    for (size_t i = 0; i < prefix_length; ++i) {
        unsigned char a = data[i];
        unsigned char b = (unsigned char)prefix[i];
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

static bool parse_content_length(const uint8_t *headers, size_t header_bytes, size_t *length_out)
{
    *length_out = 0;
    size_t offset = 0;
    while (offset < header_bytes) {
        size_t end = offset;
        while (end + 1 < header_bytes && !(headers[end] == '\r' && headers[end + 1] == '\n')) {
            ++end;
        }
        if (starts_with_case(headers + offset, end - offset, "Content-Length:")) {
            size_t p = offset + strlen("Content-Length:");
            while (p < end && (headers[p] == ' ' || headers[p] == '\t')) {
                ++p;
            }
            if (p == end) {
                return false;
            }
            size_t value = 0;
            for (; p < end; ++p) {
                if (headers[p] < '0' || headers[p] > '9') {
                    return false;
                }
                if (value > (SIZE_MAX - (size_t)(headers[p] - '0')) / 10) {
                    return false;
                }
                value = value * 10 + (size_t)(headers[p] - '0');
            }
            *length_out = value;
            return true;
        }
        if (end + 1 >= header_bytes) {
            break;
        }
        offset = end + 2;
    }
    return true;
}

static bool tls_write_all(const uint8_t *bytes, size_t length, int64_t deadline_us, int *status)
{
    size_t written = 0;
    while (written < length && esp_timer_get_time() < deadline_us) {
        *status = mbedtls_ssl_write(&session.ssl, bytes + written, length - written);
        if (*status > 0) {
            written += (size_t)*status;
        } else if (*status == MBEDTLS_ERR_SSL_WANT_READ || *status == MBEDTLS_ERR_SSL_WANT_WRITE) {
            vTaskDelay(pdMS_TO_TICKS(10));
        } else {
            return false;
        }
    }
    if (written != length) {
        *status = MBEDTLS_ERR_SSL_TIMEOUT;
        return false;
    }
    return true;
}

static void log_request_summary(const uint8_t *request, size_t received, size_t header_bytes,
                                size_t body_bytes, bool chunked)
{
    char header_line[512];
    size_t written = 0;
    const size_t limit = header_bytes < sizeof(header_line) - 1 ? header_bytes : sizeof(header_line) - 1;
    for (size_t i = 0; i < limit; ++i) {
        const uint8_t c = request[i];
        if (c == '\r' || c == '\n') {
            if (written == 0 || header_line[written - 1] != '|') {
                header_line[written++] = '|';
            }
        } else if (c >= 0x20 && c < 0x7f) {
            header_line[written++] = (char)c;
        } else {
            header_line[written++] = '.';
        }
    }
    header_line[written] = '\0';
    char body_prefix[65];
    const size_t prefix_bytes = body_bytes < 32 ? body_bytes : 32;
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < prefix_bytes; ++i) {
        body_prefix[i * 2] = hex[decoded_body[i] >> 4];
        body_prefix[i * 2 + 1] = hex[decoded_body[i] & 0x0f];
    }
    body_prefix[prefix_bytes * 2] = '\0';
    ESP_LOGI(TAG, "AIRDROP-HTTP-REQUEST wire_bytes=%u header=%u chunked=%u body=%u "
                  "body_prefix=%s decrypted_request=\"%s\"",
             (unsigned)received, (unsigned)header_bytes, chunked ? 1u : 0u,
             (unsigned)body_bytes, body_prefix, header_line);
}

static bool header_value(const uint8_t *headers, size_t header_bytes, const char *name,
                         char *out, size_t out_cap)
{
    const size_t name_length = strlen(name);
    if (!headers || !name || !out || out_cap == 0) {
        return false;
    }
    out[0] = '\0';
    size_t offset = 0;
    while (offset < header_bytes) {
        size_t end = offset;
        while (end + 1 < header_bytes && !(headers[end] == '\r' && headers[end + 1] == '\n')) {
            ++end;
        }
        if (end > offset + name_length && starts_with_case(headers + offset, end - offset, name) &&
            headers[offset + name_length] == ':') {
            size_t value_start = offset + name_length + 1;
            while (value_start < end && (headers[value_start] == ' ' || headers[value_start] == '\t')) {
                ++value_start;
            }
            size_t value_end = end;
            while (value_end > value_start &&
                   (headers[value_end - 1] == ' ' || headers[value_end - 1] == '\t')) {
                --value_end;
            }
            const size_t length = value_end - value_start;
            const size_t copied = length < out_cap - 1 ? length : out_cap - 1;
            memcpy(out, headers + value_start, copied);
            out[copied] = '\0';
            return true;
        }
        if (end + 1 >= header_bytes) {
            break;
        }
        offset = end + 2;
    }
    return false;
}

static bool value_equals_case_insensitive(const char *value, const char *expected)
{
    return starts_with_case((const uint8_t *)value, strlen(value), expected) &&
           strlen(value) == strlen(expected);
}

static bool content_type_supported(const char *content_type)
{
    while (*content_type == ' ' || *content_type == '\t') {
        ++content_type;
    }
    size_t length = 0;
    while (content_type[length] != '\0' && content_type[length] != ';' &&
           content_type[length] != ' ' && content_type[length] != '\t') {
        ++length;
    }
    return (length == strlen("application/x-dvzip") &&
            starts_with_case((const uint8_t *)content_type, length, "application/x-dvzip")) ||
           (length == strlen("application/x-cpio") &&
            starts_with_case((const uint8_t *)content_type, length, "application/x-cpio"));
}

typedef enum {
    UPLOAD_CHUNK_SIZE = 0,
    UPLOAD_CHUNK_DATA,
    UPLOAD_CHUNK_DATA_CRLF,
    UPLOAD_CHUNK_TRAILER,
    UPLOAD_CHUNK_DONE,
    UPLOAD_CHUNK_ERROR,
} upload_chunk_phase_t;

typedef struct {
    upload_chunk_phase_t phase;
    char line[40];
    size_t line_length;
    size_t remaining;
    size_t crlf_position;
} upload_chunk_state_t;

// Streaming HTTP chunked decoder for /Upload: feeds arbitrary TLS read slices
// into the bounded decoded-body buffer. Never treats a malformed size line as
// the terminating zero chunk.
static bool upload_chunk_feed(upload_chunk_state_t *state, const uint8_t *data, size_t length,
                              uint8_t *output, size_t output_capacity, size_t *produced)
{
    size_t position = 0;
    while (position < length && state->phase != UPLOAD_CHUNK_DONE) {
        switch (state->phase) {
        case UPLOAD_CHUNK_SIZE:
        case UPLOAD_CHUNK_TRAILER: {
            const uint8_t c = data[position++];
            if (state->line_length >= sizeof(state->line) - 1) {
                state->phase = UPLOAD_CHUNK_ERROR;
                return false;
            }
            state->line[state->line_length++] = (char)c;
            if (c != '\n') {
                break;
            }
            size_t line_length = state->line_length;
            if (line_length > 0 && state->line[line_length - 1] == '\n') {
                --line_length;
            }
            if (line_length > 0 && state->line[line_length - 1] == '\r') {
                --line_length;
            }
            if (state->phase == UPLOAD_CHUNK_TRAILER) {
                state->line_length = 0;
                if (line_length == 0) {
                    state->phase = UPLOAD_CHUNK_DONE;
                }
                break;
            }
            size_t chunk_bytes = 0;
            bool have_digit = false;
            for (size_t i = 0; i < line_length; ++i) {
                const char h = state->line[i];
                if (h == ';' || h == ' ' || h == '\t') {
                    break;
                }
                unsigned digit;
                if (h >= '0' && h <= '9') {
                    digit = (unsigned)(h - '0');
                } else if (h >= 'a' && h <= 'f') {
                    digit = (unsigned)(h - 'a' + 10);
                } else if (h >= 'A' && h <= 'F') {
                    digit = (unsigned)(h - 'A' + 10);
                } else {
                    state->phase = UPLOAD_CHUNK_ERROR;
                    return false;
                }
                if (chunk_bytes > (SIZE_MAX - digit) / 16) {
                    state->phase = UPLOAD_CHUNK_ERROR;
                    return false;
                }
                chunk_bytes = chunk_bytes * 16 + digit;
                have_digit = true;
            }
            state->line_length = 0;
            if (!have_digit) {
                state->phase = UPLOAD_CHUNK_ERROR;
                return false;
            }
            if (chunk_bytes == 0) {
                state->phase = UPLOAD_CHUNK_TRAILER;
            } else {
                state->remaining = chunk_bytes;
                state->phase = UPLOAD_CHUNK_DATA;
            }
            break;
        }
        case UPLOAD_CHUNK_DATA: {
            size_t take = length - position;
            if (take > state->remaining) {
                take = state->remaining;
            }
            if (take > output_capacity - *produced) {
                state->phase = UPLOAD_CHUNK_ERROR;
                return false;
            }
            memcpy(output + *produced, data + position, take);
            *produced += take;
            position += take;
            state->remaining -= take;
            if (state->remaining == 0) {
                state->phase = UPLOAD_CHUNK_DATA_CRLF;
                state->crlf_position = 0;
            }
            break;
        }
        case UPLOAD_CHUNK_DATA_CRLF: {
            const uint8_t expected = state->crlf_position == 0 ? '\r' : '\n';
            if (data[position++] != expected) {
                state->phase = UPLOAD_CHUNK_ERROR;
                return false;
            }
            ++state->crlf_position;
            if (state->crlf_position == 2) {
                state->phase = UPLOAD_CHUNK_SIZE;
                state->line_length = 0;
            }
            break;
        }
        case UPLOAD_CHUNK_DONE:
        case UPLOAD_CHUNK_ERROR:
        default:
            break;
        }
    }
    return state->phase != UPLOAD_CHUNK_ERROR;
}

static bool send_upload_status(int code, const char *reason, int *status)
{
    char response[128];
    const int length = snprintf(response, sizeof(response),
                                "HTTP/1.1 %d %s\r\nContent-Length: 0\r\n"
                                "Connection: close\r\n\r\n", code, reason);
    if (length <= 0 || (size_t)length >= sizeof(response)) {
        return false;
    }
    return tls_write_all((const uint8_t *)response, (size_t)length,
                         esp_timer_get_time() + (int64_t)TLS_RESPONSE_TIMEOUT_MS * 1000, status);
}

static int serve_upload(size_t header_bytes, size_t received, bool chunked, size_t content_length)
{
    int status = 0;
    char content_type[64] = "";
    char expect[32] = "";
    (void)header_value(request_buffer, header_bytes, "Content-Type", content_type,
                       sizeof(content_type));
    (void)header_value(request_buffer, header_bytes, "Expect", expect, sizeof(expect));
    if (!content_type_supported(content_type)) {
        ESP_LOGW(TAG, "AIRDROP-UPLOAD-UNSUPPORTED content_type=\"%s\"", content_type);
        (void)send_upload_status(406, "Not Acceptable", &status);
        return -2;
    }
    if (value_equals_case_insensitive(expect, "100-continue")) {
        static const uint8_t continue_response[] = "HTTP/1.1 100 Continue\r\n\r\n";
        if (!tls_write_all(continue_response, sizeof(continue_response) - 1,
                           esp_timer_get_time() + (int64_t)TLS_RESPONSE_TIMEOUT_MS * 1000,
                           &status)) {
            return status;
        }
        ESP_LOGI(TAG, "AIRDROP-UPLOAD-CONTINUE sent=1");
    }
    uint8_t *body = malloc(TLS_UPLOAD_MAX_BODY_BYTES);
    if (!body) {
        (void)send_upload_status(500, "Internal Server Error", &status);
        return -1;
    }
    const int64_t deadline_us = esp_timer_get_time() + (int64_t)TLS_UPLOAD_TIMEOUT_MS * 1000;
    upload_chunk_state_t chunk_state = {0};
    chunk_state.phase = UPLOAD_CHUNK_SIZE;
    size_t body_bytes = 0;
    bool complete = false;
    size_t wire_bytes = received - header_bytes;
    const uint8_t *initial = request_buffer + header_bytes;
    if (chunked) {
        if (!upload_chunk_feed(&chunk_state, initial, wire_bytes, body,
                               TLS_UPLOAD_MAX_BODY_BYTES, &body_bytes)) {
            free(body);
            (void)send_upload_status(400, "Bad Request", &status);
            return -2;
        }
        complete = chunk_state.phase == UPLOAD_CHUNK_DONE;
    } else {
        if (content_length > TLS_UPLOAD_MAX_BODY_BYTES) {
            free(body);
            (void)send_upload_status(413, "Payload Too Large", &status);
            return -2;
        }
        size_t take = wire_bytes < content_length ? wire_bytes : content_length;
        memcpy(body, initial, take);
        body_bytes = take;
        complete = body_bytes == content_length;
    }
    uint8_t rx[1024];
    while (!complete && esp_timer_get_time() < deadline_us) {
        status = mbedtls_ssl_read(&session.ssl, rx, sizeof(rx));
        if (status > 0) {
            wire_bytes += (size_t)status;
            if (chunked) {
                if (!upload_chunk_feed(&chunk_state, rx, (size_t)status, body,
                                       TLS_UPLOAD_MAX_BODY_BYTES, &body_bytes)) {
                    free(body);
                    (void)send_upload_status(413, "Payload Too Large", &status);
                    return -2;
                }
                complete = chunk_state.phase == UPLOAD_CHUNK_DONE;
            } else {
                size_t take = (size_t)status;
                if (body_bytes + take > content_length) {
                    take = content_length - body_bytes;
                }
                if (body_bytes + take > TLS_UPLOAD_MAX_BODY_BYTES) {
                    free(body);
                    (void)send_upload_status(413, "Payload Too Large", &status);
                    return -2;
                }
                memcpy(body + body_bytes, rx, take);
                body_bytes += take;
                complete = body_bytes == content_length;
            }
        } else if (status == MBEDTLS_ERR_SSL_WANT_READ || status == MBEDTLS_ERR_SSL_WANT_WRITE) {
            vTaskDelay(pdMS_TO_TICKS(10));
        } else {
            free(body);
            return status;
        }
    }
    if (!complete) {
        free(body);
        (void)send_upload_status(408, "Request Timeout", &status);
        return MBEDTLS_ERR_SSL_TIMEOUT;
    }
    ESP_LOGI(TAG, "AIRDROP-UPLOAD-BODY content_type=\"%s\" chunked=%u wire=%u body=%u",
             content_type, chunked ? 1u : 0u, (unsigned)wire_bytes, (unsigned)body_bytes);

    uint8_t *cpio_scratch = malloc(TLS_UPLOAD_MAX_CPIO_BYTES);
    if (!cpio_scratch) {
        free(body);
        (void)send_upload_status(500, "Internal Server Error", &status);
        return -1;
    }
    airdrop_upload_file_t files[AIRDROP_UPLOAD_MAX_FILES];
    size_t file_count = 0;
    const airdrop_upload_result_t decoded = airdrop_upload_decode(
        content_type, body, body_bytes, cpio_scratch, TLS_UPLOAD_MAX_CPIO_BYTES,
        files, AIRDROP_UPLOAD_MAX_FILES, &file_count, NULL);
    int result = 0;
    if (decoded == AIRDROP_UPLOAD_OK && file_count > 0) {
        for (size_t i = 0; i < file_count; ++i) {
            ESP_LOGI(TAG, "AIRDROP-UPLOAD-FILE index=%u name=\"%s\" bytes=%u",
                     (unsigned)i, files[i].name, (unsigned)files[i].size);
        }
        if (send_upload_status(200, "OK", &status)) {
            ESP_LOGI(TAG, "AIRDROP-UPLOAD-OK files=%u bytes=%u", (unsigned)file_count,
                     (unsigned)body_bytes);
        } else {
            result = status;
        }
    } else {
        ESP_LOGW(TAG, "AIRDROP-UPLOAD-REJECT reason=%s result=%d",
                 airdrop_upload_result_name(decoded), (int)decoded);
        (void)send_upload_status(decoded == AIRDROP_UPLOAD_ERR_TOO_LARGE ? 413 : 400,
                                 decoded == AIRDROP_UPLOAD_ERR_TOO_LARGE ? "Payload Too Large"
                                                                         : "Bad Request",
                                 &status);
        result = -2;
    }
    free(cpio_scratch);
    free(body);
    return result;
}

static int serve_http(void)
{
    const int64_t deadline_us = esp_timer_get_time() + (int64_t)TLS_REQUEST_TIMEOUT_MS * 1000;
    size_t received = 0;
    size_t header_bytes = 0;
    size_t body_bytes = 0;
    bool chunked = false;
    bool body_complete = false;
    int status = 0;
    while (esp_timer_get_time() < deadline_us && received < sizeof(request_buffer)) {
        status = mbedtls_ssl_read(&session.ssl, request_buffer + received,
                                  sizeof(request_buffer) - received);
        if (status > 0) {
            received += (size_t)status;
            if (header_bytes == 0) {
                header_bytes = find_header_end(request_buffer, received);
                if (header_bytes > TLS_HEADER_LIMIT_BYTES) {
                    return -1;
                }
                if (header_bytes == 0 && received > TLS_HEADER_LIMIT_BYTES) {
                    return -1;
                }
                if (header_bytes != 0) {
                    chunked = airdrop_has_chunked_transfer_encoding(request_buffer, header_bytes);
                    if (!parse_content_length(request_buffer, header_bytes, &body_bytes)) {
                        return -1;
                    }
                    static const char upload_prefix[] = "POST /Upload HTTP/1.";
                    if (received >= sizeof(upload_prefix) - 1 &&
                        memcmp(request_buffer, upload_prefix, sizeof(upload_prefix) - 1) == 0) {
                        return serve_upload(header_bytes, received, chunked, body_bytes);
                    }
                    if (!chunked && body_bytes > sizeof(request_buffer) - header_bytes) {
                        return -1;
                    }
                    decoded_body[0] = 0;
                }
            }
            if (header_bytes != 0 && !body_complete) {
                if (chunked) {
                    const airdrop_chunk_result_t chunk_result = airdrop_chunked_decode(
                        request_buffer + header_bytes, received - header_bytes, decoded_body,
                        sizeof(decoded_body), &body_bytes);
                    if (chunk_result == AIRDROP_CHUNK_INVALID) {
                        return -1;
                    }
                    body_complete = chunk_result == AIRDROP_CHUNK_COMPLETE;
                } else if (received >= header_bytes + body_bytes) {
                    if (body_bytes != 0 && body_bytes <= TLS_DECODED_BODY_BYTES) {
                        memcpy(decoded_body, request_buffer + header_bytes, body_bytes);
                    }
                    body_complete = true;
                }
            }
            if (header_bytes != 0 && body_complete) {
                break;
            }
        } else if (status == MBEDTLS_ERR_SSL_WANT_READ || status == MBEDTLS_ERR_SSL_WANT_WRITE) {
            vTaskDelay(pdMS_TO_TICKS(10));
        } else {
            return status;
        }
    }
    if (header_bytes == 0 || !body_complete) {
        return MBEDTLS_ERR_SSL_TIMEOUT;
    }
    log_request_summary(request_buffer, received, header_bytes, body_bytes, chunked);

    static const char discover_prefix[] = "POST /Discover HTTP/1.";
    static const char ask_prefix[] = "POST /Ask HTTP/1.";
    const bool discover = received >= sizeof(discover_prefix) - 1 &&
                          memcmp(request_buffer, discover_prefix, sizeof(discover_prefix) - 1) == 0;
    const bool ask = received >= sizeof(ask_prefix) - 1 &&
                     memcmp(request_buffer, ask_prefix, sizeof(ask_prefix) - 1) == 0;
    const int64_t response_deadline = esp_timer_get_time() + (int64_t)TLS_RESPONSE_TIMEOUT_MS * 1000;
    if (!discover && !ask) {
        static const uint8_t not_found[] =
            "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        (void)tls_write_all(not_found, sizeof(not_found) - 1, response_deadline, &status);
        return -2;
    }
    const char *content_type = ask ? "application/x-apple-plist" : "application/octet-stream";
    const uint8_t *response_body = ask ? airdrop_ask_response : airdrop_discover_response;
    const size_t response_body_bytes = ask ? sizeof(airdrop_ask_response)
                                           : sizeof(airdrop_discover_response);
    char head[192];
    const int head_length = snprintf(head, sizeof(head),
                                     "HTTP/1.1 200 OK\r\nContent-Length: %u\r\n"
                                     "Content-Type: %s\r\n"
                                     "Connection: close\r\n\r\n",
                                     (unsigned)response_body_bytes, content_type);
    if (head_length <= 0 || (size_t)head_length >= sizeof(head) ||
        !tls_write_all((const uint8_t *)head, (size_t)head_length, response_deadline, &status) ||
        !tls_write_all(response_body, response_body_bytes, response_deadline, &status)) {
        return status;
    }
    ESP_LOGI(TAG, "AIRDROP-HTTP-200 route=%s content_type=%s body=%u",
             ask ? "/Ask" : "/Discover", content_type, (unsigned)response_body_bytes);
    return 0;
}

static void handle_connection(int client_fd, const struct sockaddr_in6 *source, unsigned number)
{
    (void)fcntl(client_fd, F_SETFL, fcntl(client_fd, F_GETFL, 0) | O_NONBLOCK);
    const int no_delay = 1;
    (void)setsockopt(client_fd, IPPROTO_TCP, TCP_NODELAY, &no_delay, sizeof(no_delay));
    mbedtls_x509_crt_init(&session.certificate);
    mbedtls_pk_init(&session.private_key);
    mbedtls_ssl_config_init(&session.config);
    mbedtls_ssl_init(&session.ssl);
    mbedtls_net_init(&session.net);
    session.net.fd = client_fd;

    int status = 0;
    if (status == 0) {
        status = mbedtls_x509_crt_parse(
            &session.certificate, s3bridge_lab_cert_pem_start,
            (size_t)(s3bridge_lab_cert_pem_end - s3bridge_lab_cert_pem_start));
    }
    if (status == 0) {
        status = mbedtls_pk_parse_key(
            &session.private_key, s3bridge_lab_key_pem_start,
            (size_t)(s3bridge_lab_key_pem_end - s3bridge_lab_key_pem_start),
            NULL, 0);
    }
    if (status == 0) {
        status = mbedtls_ssl_config_defaults(
            &session.config, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM,
            MBEDTLS_SSL_PRESET_DEFAULT);
    }
    if (status == 0) {
        mbedtls_ssl_conf_authmode(&session.config, MBEDTLS_SSL_VERIFY_NONE);
#if defined(MBEDTLS_SSL_PROTO_TLS1_2)
        mbedtls_ssl_conf_min_tls_version(&session.config, MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_max_tls_version(&session.config, MBEDTLS_SSL_VERSION_TLS1_2);
#endif
        status = mbedtls_ssl_conf_own_cert(&session.config, &session.certificate,
                                           &session.private_key);
    }
    if (status == 0) {
        status = mbedtls_ssl_setup(&session.ssl, &session.config);
    }
    if (status == 0) {
#if defined(MBEDTLS_SSL_VARIABLE_BUFFER_LENGTH)
        (void)mbedtls_ssl_set_mtu(&session.ssl, 1460);
#endif
        mbedtls_ssl_set_bio(&session.ssl, &session.net, mbedtls_net_send, mbedtls_net_recv, NULL);
        const int64_t deadline_us = esp_timer_get_time() +
                                    (int64_t)TLS_HANDSHAKE_TIMEOUT_MS * 1000;
        do {
            status = mbedtls_ssl_handshake(&session.ssl);
            if (status == MBEDTLS_ERR_SSL_WANT_READ || status == MBEDTLS_ERR_SSL_WANT_WRITE) {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
        } while ((status == MBEDTLS_ERR_SSL_WANT_READ ||
                  status == MBEDTLS_ERR_SSL_WANT_WRITE) && esp_timer_get_time() < deadline_us);
        if ((status == MBEDTLS_ERR_SSL_WANT_READ || status == MBEDTLS_ERR_SSL_WANT_WRITE) &&
            esp_timer_get_time() >= deadline_us) {
            status = MBEDTLS_ERR_SSL_TIMEOUT;
        }
    }
    const bool tls_connected = status == 0;
    if (tls_connected) {
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
        awdl_tls_trace_record_tls_connected((uint64_t)esp_timer_get_time());
#endif
        const mbedtls_x509_crt *peer_cert = mbedtls_ssl_get_peer_cert(&session.ssl);
        const size_t peer_cert_bytes = peer_cert ? peer_cert->raw.len : 0;
        ESP_LOGI(TAG, "AIRDROP-TLS-CONNECTED connection=%u version=%s cipher=%s "
                      "peer_cert_bytes=%u lab_self_signed=1",
                 number, mbedtls_ssl_get_version(&session.ssl),
                 mbedtls_ssl_get_ciphersuite(&session.ssl), (unsigned)peer_cert_bytes);
        status = serve_http();
        const int close_status = mbedtls_ssl_close_notify(&session.ssl);
        ESP_LOGI(TAG, "AIRDROP-TLS-END connection=%u http_status=%d notify=%d",
                 number, status, close_status);
    }
    char address[INET6_ADDRSTRLEN] = "-";
    (void)inet6_ntoa_r(source->sin6_addr, address, sizeof(address));
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
    awdl_tls_trace_record_tls_result((uint64_t)esp_timer_get_time(), status, tls_connected);
#endif
    ESP_LOGW(TAG, "AIRDROP-TLS-RESULT connection=%u source=%s port=%u tls=%u status=%d",
             number, address, (unsigned)ntohs(source->sin6_port), tls_connected ? 1u : 0u,
             status);
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
    awdl_tls_trace_dump(number, status, tls_connected);
#endif
    mbedtls_ssl_free(&session.ssl);
    mbedtls_ssl_config_free(&session.config);
    mbedtls_pk_free(&session.private_key);
    mbedtls_x509_crt_free(&session.certificate);
    session.net.fd = -1;
}

static void listener_task(void *argument)
{
    (void)argument;
    const int listener = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    if (listener < 0) {
        ESP_LOGE(TAG, "socket(AF_INET6,SOCK_STREAM) failed");
        vTaskDelete(NULL);
        return;
    }
    const int enabled = 1;
    (void)setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled));
    (void)setsockopt(listener, IPPROTO_IPV6, IPV6_V6ONLY, &enabled, sizeof(enabled));
    const struct sockaddr_in6 address = {
        .sin6_family = AF_INET6,
        .sin6_port = htons(listener_port),
        .sin6_addr = IN6ADDR_ANY_INIT,
    };
    if (bind(listener, (const struct sockaddr *)&address, sizeof(address)) != 0 ||
        listen(listener, 4) != 0) {
        ESP_LOGE(TAG, "listen port=%u failed errno=%d", (unsigned)listener_port, errno);
        close(listener);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGW(TAG, "AIRDROP-TLS-LISTEN ready port=%u identity=lab-self-signed-invalid "
                  "profile=anonymous-discover-only",
             (unsigned)listener_port);
    for (unsigned connection = 1; connection <= TLS_MAX_CONNECTIONS; ++connection) {
        struct sockaddr_in6 source = {0};
        socklen_t source_bytes = sizeof(source);
        const int client = accept(listener, (struct sockaddr *)&source, &source_bytes);
        if (client < 0) {
            ESP_LOGW(TAG, "accept failed errno=%d", errno);
            vTaskDelay(pdMS_TO_TICKS(100));
            --connection;
            continue;
        }
        handle_connection(client, &source, connection);
        close(client);
    }
    ESP_LOGW(TAG, "connection budget exhausted");
    close(listener);
    vTaskDelete(NULL);
}

esp_err_t airdrop_tls_listener_start(uint16_t port)
{
    if (port == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (listener_started) {
        return ESP_ERR_INVALID_STATE;
    }
    listener_port = port;
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
    awdl_tls_trace_reset();
#endif
    if (xTaskCreate(listener_task, "airdrop_tls", TLS_TASK_STACK_BYTES, NULL, 6, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    listener_started = true;
    return ESP_OK;
}
