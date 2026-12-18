#include "airdrop_tls.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "discover_response.inc"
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

static bool contains_case_insensitive(const uint8_t *data, size_t length, const char *needle)
{
    const size_t needle_length = strlen(needle);
    if (needle_length == 0 || length < needle_length) {
        return false;
    }
    for (size_t i = 0; i + needle_length <= length; ++i) {
        if (starts_with_case(data + i, length - i, needle)) {
            return true;
        }
    }
    return false;
}

static bool has_chunked_transfer_encoding(const uint8_t *headers, size_t header_bytes)
{
    size_t offset = 0;
    while (offset + 1 < header_bytes) {
        size_t end = offset;
        while (end + 1 < header_bytes && !(headers[end] == '\r' && headers[end + 1] == '\n')) {
            ++end;
        }
        if (starts_with_case(headers + offset, end - offset, "Transfer-Encoding:") &&
            contains_case_insensitive(headers + offset, end - offset, "chunked")) {
            return true;
        }
        if (end + 1 >= header_bytes) {
            break;
        }
        offset = end + 2;
    }
    return false;
}

enum {
    CHUNK_INVALID = -1,
    CHUNK_INCOMPLETE = 0,
    CHUNK_COMPLETE = 1,
};

// Bounded decoder for the HTTP/1.1 chunked request body used by AirDrop's
// /Discover. No bytes leave request_buffer except the de-framed payload, which
// is capped to decoded_body[]. Returns COMPLETE only after the terminating
// zero-length chunk (and optional trailers) has been received.
static int decode_chunked_request_body(const uint8_t *wire, size_t wire_length,
                                       size_t *decoded_length)
{
    size_t position = 0;
    size_t output = 0;
    for (;;) {
        size_t line_end = position;
        while (line_end + 1 < wire_length &&
               !(wire[line_end] == '\r' && wire[line_end + 1] == '\n')) {
            ++line_end;
        }
        if (line_end + 1 >= wire_length) {
            return CHUNK_INCOMPLETE;
        }
        size_t chunk_bytes = 0;
        bool have_digit = false;
        for (size_t p = position; p < line_end; ++p) {
            const uint8_t c = wire[p];
            if (c == ';' || c == ' ' || c == '\t') {
                break;
            }
            unsigned digit;
            if (c >= '0' && c <= '9') {
                digit = (unsigned)(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                digit = (unsigned)(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                digit = (unsigned)(c - 'A' + 10);
            } else {
                return CHUNK_INVALID;
            }
            if (chunk_bytes > (SIZE_MAX - digit) / 16) {
                return CHUNK_INVALID;
            }
            chunk_bytes = chunk_bytes * 16 + digit;
            have_digit = true;
        }
        if (!have_digit) {
            return CHUNK_INVALID;
        }
        position = line_end + 2;
        if (chunk_bytes == 0) {
            if (position + 2 <= wire_length && wire[position] == '\r' &&
                wire[position + 1] == '\n') {
                *decoded_length = output;
                return CHUNK_COMPLETE;
            }
            for (size_t end = position; end + 3 < wire_length; ++end) {
                if (memcmp(wire + end, "\r\n\r\n", 4) == 0) {
                    *decoded_length = output;
                    return CHUNK_COMPLETE;
                }
            }
            return CHUNK_INCOMPLETE;
        }
        if (chunk_bytes > TLS_DECODED_BODY_BYTES - output ||
            chunk_bytes > SIZE_MAX - position - 2) {
            return CHUNK_INVALID;
        }
        if (position + chunk_bytes + 2 > wire_length) {
            return CHUNK_INCOMPLETE;
        }
        memcpy(decoded_body + output, wire + position, chunk_bytes);
        output += chunk_bytes;
        position += chunk_bytes;
        if (wire[position] != '\r' || wire[position + 1] != '\n') {
            return CHUNK_INVALID;
        }
        position += 2;
    }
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
                    chunked = has_chunked_transfer_encoding(request_buffer, header_bytes);
                    if (!parse_content_length(request_buffer, header_bytes, &body_bytes) ||
                        (!chunked && body_bytes > sizeof(request_buffer) - header_bytes)) {
                        return -1;
                    }
                    decoded_body[0] = 0;
                }
            }
            if (header_bytes != 0 && !body_complete) {
                if (chunked) {
                    const int chunk_result = decode_chunked_request_body(
                        request_buffer + header_bytes, received - header_bytes, &body_bytes);
                    if (chunk_result == CHUNK_INVALID) {
                        return -1;
                    }
                    body_complete = chunk_result == CHUNK_COMPLETE;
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
    const bool discover = received >= sizeof(discover_prefix) - 1 &&
                          memcmp(request_buffer, discover_prefix, sizeof(discover_prefix) - 1) == 0;
    const int64_t response_deadline = esp_timer_get_time() + (int64_t)TLS_RESPONSE_TIMEOUT_MS * 1000;
    if (!discover) {
        static const uint8_t not_found[] =
            "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        (void)tls_write_all(not_found, sizeof(not_found) - 1, response_deadline, &status);
        return -2;
    }
    char head[192];
    const int head_length = snprintf(head, sizeof(head),
                                     "HTTP/1.1 200 OK\r\nContent-Length: %u\r\n"
                                     "Content-Type: application/octet-stream\r\n"
                                     "Connection: close\r\n\r\n",
                                     (unsigned)sizeof(airdrop_discover_response));
    if (head_length <= 0 || (size_t)head_length >= sizeof(head) ||
        !tls_write_all((const uint8_t *)head, (size_t)head_length, response_deadline, &status) ||
        !tls_write_all(airdrop_discover_response, sizeof(airdrop_discover_response),
                       response_deadline, &status)) {
        return status;
    }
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
    ESP_LOGW(TAG, "AIRDROP-TLS-RESULT connection=%u source=%s port=%u tls=%u status=%d",
             number, address, (unsigned)ntohs(source->sin6_port), tls_connected ? 1u : 0u,
             status);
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
    if (xTaskCreate(listener_task, "airdrop_tls", TLS_TASK_STACK_BYTES, NULL, 6, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    listener_started = true;
    return ESP_OK;
}
