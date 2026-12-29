#include "http_server.h"

#include "sdkconfig.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_http_server.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if CONFIG_BRIDGE_AIRDROP_SENDER
#include "airdrop_sender_service.h"
#endif

static const char *TAG = "http_server";

extern const char status_html_start[] asm("_binary_status_html_start");

static esp_err_t serve_page(httpd_req_t *request)
{
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    return httpd_resp_sendstr(request, status_html_start);
}

static esp_err_t serve_status(httpd_req_t *request)
{
    const bridge_http_ap_clients_fn *read_clients = request->user_ctx;
    unsigned clients = 0;
    if (*read_clients && (*read_clients)(&clients) != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "Wi-Fi status unavailable");
    }

    char client_count[12] = "null";
    if (*read_clients) {
        snprintf(client_count, sizeof(client_count), "%u", clients);
    }
    char json[144];
    int length = snprintf(json, sizeof(json),
                          "{\"ap_clients\":%s,\"free_heap_bytes\":%u,\"min_free_heap_bytes\":%u}\n",
                          client_count, (unsigned)esp_get_free_heap_size(),
                          (unsigned)esp_get_minimum_free_heap_size());
    if (length < 0 || length >= (int)sizeof(json)) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "Status serialization failed");
    }
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, json, length);
}

static const bridge_http_airdrop_provider_t *airdrop_provider(httpd_req_t *request)
{
    const bridge_http_airdrop_provider_t *provider = request->user_ctx;
    if (provider == NULL || provider->get_info == NULL || provider->send == NULL) {
        return NULL;
    }
    return provider;
}

static const bridge_http_airdrop_live_provider_t *airdrop_live_provider(
    httpd_req_t *request)
{
    const bridge_http_airdrop_live_provider_t *provider = request->user_ctx;
    if (provider == NULL || provider->open == NULL || provider->send == NULL ||
        provider->close == NULL) {
        return NULL;
    }
    return provider;
}

static void digest_hex(const uint8_t digest[BRIDGE_HTTP_SHA256_BYTES],
                       char hex[BRIDGE_HTTP_SHA256_BYTES * 2 + 1])
{
    static const char digits[] = "0123456789abcdef";
    for (size_t index = 0; index < BRIDGE_HTTP_SHA256_BYTES; ++index) {
        hex[index * 2] = digits[digest[index] >> 4];
        hex[index * 2 + 1] = digits[digest[index] & 0x0f];
    }
    hex[BRIDGE_HTTP_SHA256_BYTES * 2] = '\0';
}

// Sanitize the uploaded name for an HTTP quoted-string and the status page.
// Keep printable ASCII filename characters; replace everything else with '_'.
static void header_filename(const char *name, char *out, size_t out_size)
{
    if (out == NULL || out_size == 0) {
        return;
    }
    size_t length = 0;
    if (name != NULL) {
        for (size_t index = 0; name[index] != '\0' && length + 1 < out_size; ++index) {
            const unsigned char value = (unsigned char)name[index];
            const bool safe = (value >= 'a' && value <= 'z') ||
                              (value >= 'A' && value <= 'Z') ||
                              (value >= '0' && value <= '9') ||
                              value == '.' || value == '-' || value == '_' || value == ' ';
            out[length++] = safe ? (char)value : '_';
        }
    }
    if (length == 0) {
        const char *fallback = "airdrop-file.bin";
        while (*fallback != '\0' && length + 1 < out_size) {
            out[length++] = *fallback++;
        }
    }
    out[length] = '\0';
}

static esp_err_t serve_airdrop_status(httpd_req_t *request)
{
    const bridge_http_airdrop_provider_t *provider = airdrop_provider(request);
    bridge_http_airdrop_info_t info;
    memset(&info, 0, sizeof(info));
    const bool available = provider != NULL && info.size == 0 &&
                           provider->get_info(provider->context, &info) &&
                           info.size != 0;
    // A bounded multi-file status payload (up to 8 files with sanitized names
    // and byte counters) needs more than the old single-file 512-byte buffer.
    // httpd serves handlers sequentially on its task, so a static scratch
    // buffer is safe here and keeps the 8 KiB httpd stack small.
    static char json[3072];
    int length;
    if (available) {
        char hex[BRIDGE_HTTP_SHA256_BYTES * 2 + 1];
        digest_hex(info.sha256, hex);
        char display_name[96];
        header_filename(info.name, display_name, sizeof(display_name));
        length = snprintf(json, sizeof(json),
                          "{\"available\":true,\"name\":\"%s\",\"size\":%u,\"sha256\":\"%s\"}\n",
                          display_name, (unsigned)info.size, hex);
    } else {
        length = snprintf(json, sizeof(json), "{\"available\":false}\n");
    }
    if (length < 0 || length >= (int)sizeof(json)) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Airdrop status serialization failed");
    }
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, json, length);
}

static bool send_airdrop_chunk(void *context, const uint8_t *data, size_t length)
{
    httpd_req_t *request = context;
    return httpd_resp_send_chunk(request, (const char *)data, length) == ESP_OK;
}

static esp_err_t serve_airdrop_download(httpd_req_t *request)
{
    const bridge_http_airdrop_provider_t *provider = airdrop_provider(request);
    bridge_http_airdrop_info_t info;
    memset(&info, 0, sizeof(info));
    if (provider == NULL || !provider->get_info(provider->context, &info) ||
        info.size == 0) {
        return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND,
                                   "No verified AirDrop file available");
    }
    char safe_name[96];
    header_filename(info.name, safe_name, sizeof(safe_name));
    char disposition[192];
    const int disposition_length =
        snprintf(disposition, sizeof(disposition), "attachment; filename=\"%s\"", safe_name);
    if (disposition_length < 0 || disposition_length >= (int)sizeof(disposition)) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Airdrop header serialization failed");
    }
    char hex[BRIDGE_HTTP_SHA256_BYTES * 2 + 1];
    digest_hex(info.sha256, hex);
    if (httpd_resp_set_type(request, "application/octet-stream") != ESP_OK ||
        httpd_resp_set_hdr(request, "Content-Disposition", disposition) != ESP_OK ||
        httpd_resp_set_hdr(request, "X-Airdrop-SHA256", hex) != ESP_OK ||
        httpd_resp_set_hdr(request, "Cache-Control", "no-store") != ESP_OK) {
        return ESP_FAIL;
    }
    if (!provider->send(provider->context, send_airdrop_chunk, request)) {
        // Deliberately omit the terminating zero chunk: the browser must see an
        // incomplete transfer if reading or the trailing SHA-256 check failed.
        return ESP_FAIL;
    }
    return httpd_resp_send_chunk(request, NULL, 0);
}

static esp_err_t serve_airdrop_live_status(httpd_req_t *request)
{
    const bridge_http_airdrop_live_provider_t *provider =
        airdrop_live_provider(request);
    char json[512];
    if (provider == NULL || provider->status_json == NULL ||
        !provider->status_json(provider->context, json, sizeof(json))) {
        static const char disabled[] = "{\"enabled\":false}\n";
        httpd_resp_set_type(request, "application/json");
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
        return httpd_resp_sendstr(request, disabled);
    }
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request, json);
}

static esp_err_t serve_airdrop_live_decline(httpd_req_t *request)
{
    const bridge_http_airdrop_live_provider_t *provider =
        airdrop_live_provider(request);
    bool declined = false;
    if (provider != NULL && provider->decline != NULL) {
        declined = provider->decline(provider->context);
    }
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request, declined ? "{\"ok\":true}\n"
                                                : "{\"ok\":false}\n");
}

typedef struct {
    httpd_req_t *request;
    bridge_http_airdrop_live_provider_t provider;
    uint32_t file_id;
} airdrop_live_job_t;

static void airdrop_live_worker(void *argument)
{
    airdrop_live_job_t *job = (airdrop_live_job_t *)argument;
    httpd_req_t *request = job->request;
    bridge_http_airdrop_live_provider_t provider = job->provider;
    const uint32_t file_id = job->file_id;
    free(job);
    bridge_http_airdrop_info_t info;
    memset(&info, 0, sizeof(info));
    const int sockfd = httpd_req_to_sockfd(request);
    if (!provider.open(provider.context, sockfd, file_id, &info) ||
        info.name[0] == '\0') {
        (void)httpd_resp_send_err(request, HTTPD_404_NOT_FOUND,
                                  "No live AirDrop upload available");
        goto done;
    }
    char safe_name[96];
    header_filename(info.name, safe_name, sizeof(safe_name));
    char disposition[192];
    const int disposition_length =
        snprintf(disposition, sizeof(disposition), "attachment; filename=\"%s\"", safe_name);
    if (disposition_length < 0 || disposition_length >= (int)sizeof(disposition)) {
        provider.close(provider.context, false);
        (void)httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "Airdrop header serialization failed");
        goto done;
    }
    if (httpd_resp_set_type(request, "application/octet-stream") != ESP_OK ||
        httpd_resp_set_hdr(request, "Content-Disposition", disposition) != ESP_OK ||
        httpd_resp_set_hdr(request, "X-Airdrop-Live", "1") != ESP_OK ||
        httpd_resp_set_hdr(request, "Cache-Control", "no-store") != ESP_OK) {
        provider.close(provider.context, false);
        goto done;
    }
    if (!provider.send(provider.context, send_airdrop_chunk, request)) {
        // Omit the terminating chunk on upstream failure: the browser must
        // treat a cancelled/truncated upload as incomplete, never as a file.
        provider.close(provider.context, false);
        goto done;
    }
    provider.close(provider.context, true);
    (void)httpd_resp_send_chunk(request, NULL, 0);
done:
    (void)httpd_req_async_handler_complete(request);
    vTaskDelete(NULL);
}

static esp_err_t serve_airdrop_live_download(httpd_req_t *request)
{
    const bridge_http_airdrop_live_provider_t *provider =
        airdrop_live_provider(request);
    if (provider == NULL) {
        return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND,
                                   "Live AirDrop streaming unavailable");
    }
    uint32_t file_id = 0;
    char query[96];
    const esp_err_t query_result =
        httpd_req_get_url_query_str(request, query, sizeof(query));
    if (query_result == ESP_OK) {
        char value[16];
        if (httpd_query_key_value(query, "file", value, sizeof(value)) == ESP_OK) {
            bool valid = value[0] != '\0';
            uint64_t parsed = 0;
            for (size_t i = 0; valid && value[i] != '\0'; ++i) {
                if (value[i] < '0' || value[i] > '9') {
                    valid = false;
                } else {
                    parsed = parsed * 10U + (uint64_t)(value[i] - '0');
                    if (parsed > UINT32_MAX || parsed == 0) {
                        valid = false;
                    }
                }
            }
            if (!valid) {
                return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                           "Invalid file id");
            }
            file_id = (uint32_t)parsed;
        }
    } else if (query_result != ESP_ERR_NOT_FOUND) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                   "Invalid live query");
    }
    httpd_req_t *async_request = NULL;
    esp_err_t result = httpd_req_async_handler_begin(request, &async_request);
    if (result != ESP_OK) {
        return result;
    }
    airdrop_live_job_t *job = (airdrop_live_job_t *)calloc(1, sizeof(*job));
    if (job == NULL) {
        (void)httpd_req_async_handler_complete(async_request);
        return ESP_ERR_NO_MEM;
    }
    job->request = async_request;
    job->provider = *provider;
    job->file_id = file_id;
    if (xTaskCreate(airdrop_live_worker, "airdrop_live", 8192, job, 5, NULL) != pdPASS) {
        ESP_LOGW(TAG, "Unable to create live stream worker");
        free(job);
        (void)httpd_req_async_handler_complete(async_request);
        return ESP_ERR_NO_MEM;
    }
    // The worker owns the socket/request now; the httpd task is immediately
    // free to serve /api/airdrop-live progress polls while the file streams.
    return ESP_OK;
}

#if CONFIG_BRIDGE_AIRDROP_SENDER
#define SENDER_FILE_URI "/api/airdrop-send/file"
#define SENDER_START_URI "/api/airdrop-send/start"
#define SENDER_SELECT_URI "/api/airdrop-send/select"
#define SENDER_STATUS_URI "/api/airdrop-send/status"
#define SENDER_CANCEL_URI "/api/airdrop-send/cancel"
#define SENDER_MAX_NAME_BYTES AIRDROP_SENDER_ENCODED_NAME_BYTES

static esp_err_t sender_send_json(httpd_req_t *request, const char *status, const char *json)
{
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request, json);
}

static int sender_hex_digit(char value)
{
    if (value >= '0' && value <= '9') {
        return value - '0';
    }
    if (value >= 'a' && value <= 'f') {
        return value - 'a' + 10;
    }
    if (value >= 'A' && value <= 'F') {
        return value - 'A' + 10;
    }
    return -1;
}

static bool sender_decode_name(const char *encoded, char *decoded, size_t capacity,
                               bool *too_long)
{
    size_t used = 0;
    if (too_long != NULL) {
        *too_long = false;
    }
    if (encoded == NULL || decoded == NULL || capacity == 0) {
        return false;
    }
    for (size_t index = 0; encoded[index] != '\0';) {
        unsigned char value = (unsigned char)encoded[index];
        if (value == '%' && encoded[index + 1] != '\0' && encoded[index + 2] != '\0') {
            const int high = sender_hex_digit(encoded[index + 1]);
            const int low = sender_hex_digit(encoded[index + 2]);
            if (high >= 0 && low >= 0) {
                value = (unsigned char)((high << 4) | low);
                index += 3;
            } else {
                ++index;
            }
        } else {
            ++index;
        }
        if (value == 0) {
            // A decoded NUL would silently truncate the C string later.
            return false;
        }
        if (used + 1 >= capacity) {
            if (too_long != NULL) {
                *too_long = true;
            }
            return false;
        }
        decoded[used++] = (char)value;
    }
    decoded[used] = '\0';
    return true;
}

static esp_err_t serve_sender_status(httpd_req_t *request)
{
    char json[1280];
    if (!airdrop_sender_service_status_json(json, sizeof(json))) {
        return sender_send_json(request, "500 Internal Server Error",
                                "{\"enabled\":false,\"error\":\"status_failed\"}\n");
    }
    return sender_send_json(request, "200 OK", json);
}

static esp_err_t serve_sender_start(httpd_req_t *request)
{
    const esp_err_t result = airdrop_sender_service_start();
    if (result == ESP_OK) {
        return sender_send_json(request, "200 OK", "{\"ok\":true}\n");
    }
    if (result == ESP_ERR_INVALID_STATE) {
        return sender_send_json(request, "409 Conflict",
                                "{\"ok\":false,\"error\":\"busy_or_no_file\"}\n");
    }
    return sender_send_json(request, "500 Internal Server Error",
                            "{\"ok\":false,\"error\":\"start_failed\"}\n");
}

static esp_err_t serve_sender_select(httpd_req_t *request)
{
    char body[96];
    if (request->content_len == 0 || request->content_len >= sizeof(body)) {
        return sender_send_json(request, "400 Bad Request",
                                "{\"ok\":false,\"error\":\"bad_target\"}\n");
    }
    size_t received = 0;
    while (received < request->content_len) {
        const int got = httpd_req_recv(request, body + received,
                                       request->content_len - received);
        if (got == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (got <= 0) {
            return sender_send_json(request, "400 Bad Request",
                                    "{\"ok\":false,\"error\":\"bad_target\"}\n");
        }
        received += (size_t)got;
    }
    body[received] = '\0';
    const char *key = strstr(body, "\"target\"");
    const char *colon = key != NULL ? strchr(key + 8, ':') : NULL;
    if (colon == NULL) {
        return sender_send_json(request, "400 Bad Request",
                                "{\"ok\":false,\"error\":\"bad_target\"}\n");
    }
    char *end = NULL;
    const long target = strtol(colon + 1, &end, 10);
    if (end == colon + 1 || target < 0 || target > 31) {
        return sender_send_json(request, "400 Bad Request",
                                "{\"ok\":false,\"error\":\"bad_target\"}\n");
    }
    const esp_err_t result = airdrop_sender_service_select_target((int)target);
    if (result == ESP_OK) {
        return sender_send_json(request, "200 OK", "{\"ok\":true}\n");
    }
    if (result == ESP_ERR_NOT_FOUND) {
        return sender_send_json(request, "409 Conflict",
                                "{\"ok\":false,\"error\":\"target_unavailable\"}\n");
    }
    return sender_send_json(request, "409 Conflict",
                            "{\"ok\":false,\"error\":\"not_discovering\"}\n");
}

static esp_err_t serve_sender_cancel(httpd_req_t *request)
{
    const esp_err_t result = airdrop_sender_service_cancel();
    if (result == ESP_OK) {
        return sender_send_json(request, "200 OK", "{\"ok\":true}\n");
    }
    if (result == ESP_ERR_INVALID_STATE) {
        return sender_send_json(request, "409 Conflict",
                                "{\"ok\":false,\"error\":\"not_sending\"}\n");
    }
    return sender_send_json(request, "500 Internal Server Error",
                            "{\"ok\":false,\"error\":\"cancel_failed\"}\n");
}

typedef struct {
    httpd_req_t *request;
} sender_upload_job_t;

static void sender_upload_worker(void *argument)
{
    sender_upload_job_t *job = (sender_upload_job_t *)argument;
    httpd_req_t *request = job->request;
    free(job);
    uint8_t *buffer = (uint8_t *)malloc(2048);
    if (buffer == NULL) {
        (void)sender_send_json(request, "500 Internal Server Error",
                               "{\"ok\":false,\"error\":\"no_memory\"}\n");
        goto done;
    }
    char length_text[24];
    const size_t length_header = httpd_req_get_hdr_value_len(request, "Content-Length");
    if (length_header == 0 || length_header >= sizeof(length_text) ||
        httpd_req_get_hdr_value_str(request, "Content-Length", length_text, sizeof(length_text)) !=
            ESP_OK) {
        (void)sender_send_json(request, "411 Length Required",
                               "{\"ok\":false,\"error\":\"length_required\"}\n");
        goto release_buffer;
    }
    char *end = NULL;
    const unsigned long parsed_length = strtoul(length_text, &end, 10);
    if (end == length_text || *end != '\0' || parsed_length == 0 ||
        parsed_length > AIRDROP_SENDER_SERVICE_MAX_FILE_BYTES) {
        (void)sender_send_json(request, "413 Payload Too Large",
                               "{\"ok\":false,\"error\":\"file_too_large\"}\n");
        goto release_buffer;
    }
    const size_t encoded_header = httpd_req_get_hdr_value_len(request, "X-File-Name");
    if (encoded_header == 0) {
        (void)sender_send_json(request, "400 Bad Request",
                               "{\"ok\":false,\"error\":\"missing_file_name\"}\n");
        goto release_buffer;
    }
    if (encoded_header >= SENDER_MAX_NAME_BYTES) {
        (void)sender_send_json(request, "400 Bad Request",
                               "{\"ok\":false,\"error\":\"file_name_too_long\"}\n");
        goto release_buffer;
    }
    char encoded_name[SENDER_MAX_NAME_BYTES];
    if (httpd_req_get_hdr_value_str(request, "X-File-Name", encoded_name,
                                    sizeof(encoded_name)) != ESP_OK) {
        (void)sender_send_json(request, "400 Bad Request",
                               "{\"ok\":false,\"error\":\"missing_file_name\"}\n");
        goto release_buffer;
    }
    char decoded_name[AIRDROP_SENDER_FILE_NAME_BYTES];
    bool name_too_long = false;
    if (!sender_decode_name(encoded_name, decoded_name, sizeof(decoded_name), &name_too_long)) {
        (void)sender_send_json(request, "400 Bad Request",
                               name_too_long ? "{\"ok\":false,\"error\":\"file_name_too_long\"}\n"
                                             : "{\"ok\":false,\"error\":\"bad_file_name\"}\n");
        goto release_buffer;
    }
    esp_err_t stage_result =
        airdrop_sender_service_stage_begin((uint32_t)parsed_length, decoded_name);
    if (stage_result != ESP_OK) {
        const char *status = stage_result == ESP_ERR_INVALID_SIZE ? "413 Payload Too Large" :
                             stage_result == ESP_ERR_INVALID_STATE ? "409 Conflict" :
                                                                    "500 Internal Server Error";
        const char *error = stage_result == ESP_ERR_NO_MEM ? "no_memory" :
                            stage_result == ESP_ERR_INVALID_STATE ? "sender_busy" : "stage_failed";
        char json[96];
        snprintf(json, sizeof(json), "{\"ok\":false,\"error\":\"%s\"}\n", error);
        (void)sender_send_json(request, status, json);
        goto release_buffer;
    }
    size_t remaining = (size_t)parsed_length;
    unsigned timeouts = 0;
    while (remaining > 0) {
        const size_t request_bytes = remaining < 2048U ? remaining : 2048U;
        const int received = httpd_req_recv(request, (char *)buffer, request_bytes);
        if (received == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeouts > 5U) {
                airdrop_sender_service_stage_abort();
                (void)sender_send_json(request, "408 Request Timeout",
                                       "{\"ok\":false,\"error\":\"upload_timeout\"}\n");
                goto release_buffer;
            }
            continue;
        }
        if (received <= 0) {
            airdrop_sender_service_stage_abort();
            (void)sender_send_json(request, "400 Bad Request",
                                   "{\"ok\":false,\"error\":\"upload_interrupted\"}\n");
            goto release_buffer;
        }
        timeouts = 0;
        if (airdrop_sender_service_stage_write(buffer, (size_t)received) != ESP_OK) {
            airdrop_sender_service_stage_abort();
            (void)sender_send_json(request, "500 Internal Server Error",
                                   "{\"ok\":false,\"error\":\"stage_write_failed\"}\n");
            goto release_buffer;
        }
        remaining -= (size_t)received;
    }
    if (airdrop_sender_service_stage_finish() != ESP_OK) {
        airdrop_sender_service_stage_abort();
        (void)sender_send_json(request, "500 Internal Server Error",
                               "{\"ok\":false,\"error\":\"stage_finish_failed\"}\n");
        goto release_buffer;
    }
    (void)sender_send_json(request, "200 OK", "{\"ok\":true}\n");
release_buffer:
    free(buffer);
done:
    (void)httpd_req_async_handler_complete(request);
    vTaskDelete(NULL);
}

static esp_err_t serve_sender_file(httpd_req_t *request)
{
    httpd_req_t *async_request = NULL;
    esp_err_t result = httpd_req_async_handler_begin(request, &async_request);
    if (result != ESP_OK) {
        return result;
    }
    sender_upload_job_t *job = (sender_upload_job_t *)calloc(1, sizeof(*job));
    if (job == NULL) {
        (void)httpd_req_async_handler_complete(async_request);
        return ESP_ERR_NO_MEM;
    }
    job->request = async_request;
    if (xTaskCreate(sender_upload_worker, "sender_upload", 8192, job, 5, NULL) != pdPASS) {
        free(job);
        (void)httpd_req_async_handler_complete(async_request);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
#endif

esp_err_t bridge_http_server_start_with_providers(
    bridge_http_ap_clients_fn ap_clients,
    const bridge_http_airdrop_provider_t *airdrop,
    const bridge_http_airdrop_live_provider_t *live)
{
    static bridge_http_ap_clients_fn read_clients;
    static bridge_http_airdrop_provider_t active_airdrop;
    static bridge_http_airdrop_live_provider_t active_live;
    read_clients = ap_clients;
    memset(&active_airdrop, 0, sizeof(active_airdrop));
    if (airdrop != NULL) {
        active_airdrop = *airdrop;
    }
    memset(&active_live, 0, sizeof(active_live));
    if (live != NULL) {
        active_live = *live;
    }
    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = serve_page},
        {.uri = "/api/status", .method = HTTP_GET, .handler = serve_status,
         .user_ctx = &read_clients},
        {.uri = BRIDGE_HTTP_AIRDROP_STATUS_PATH, .method = HTTP_GET,
         .handler = serve_airdrop_status, .user_ctx = &active_airdrop},
        {.uri = BRIDGE_HTTP_AIRDROP_PATH, .method = HTTP_GET,
         .handler = serve_airdrop_download, .user_ctx = &active_airdrop},
        {.uri = BRIDGE_HTTP_AIRDROP_LIVE_STATUS_PATH, .method = HTTP_GET,
         .handler = serve_airdrop_live_status, .user_ctx = &active_live},
        {.uri = BRIDGE_HTTP_AIRDROP_LIVE_PATH, .method = HTTP_GET,
         .handler = serve_airdrop_live_download, .user_ctx = &active_live},
        {.uri = BRIDGE_HTTP_AIRDROP_LIVE_DECLINE_PATH, .method = HTTP_POST,
         .handler = serve_airdrop_live_decline, .user_ctx = &active_live},
    };
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    // Live-stream downloads are handed off to a dedicated 8 KiB worker; keep
    // the main httpd task at 8 KiB as well for the remaining handlers.
    config.stack_size = 8192;
    // Long UTF-8 file names arrive percent-encoded in X-File-Name. The
    // default 1024-byte header budget is too small for Chrome's request
    // headers plus up to 768 encoded name characters. httpd grows this
    // scratch buffer on demand, so short requests keep their old footprint.
    config.max_req_hdr_len = 2048;
    config.max_open_sockets = 10;
    config.lru_purge_enable = true;
#if CONFIG_BRIDGE_AIRDROP_SENDER
    // Existing receiver routes plus status/start/file/select for the web
    // Sender and the live-decline route.
    config.max_uri_handlers = 14;
#endif
    httpd_handle_t server;
    esp_err_t result = httpd_start(&server, &config);
    if (result != ESP_OK) {
        return result;
    }
    for (size_t index = 0; index < sizeof(routes) / sizeof(routes[0]); ++index) {
        result = httpd_register_uri_handler(server, &routes[index]);
        if (result != ESP_OK) {
            httpd_stop(server);
            return result;
        }
    }
#if CONFIG_BRIDGE_AIRDROP_SENDER
    const httpd_uri_t sender_routes[] = {
        {.uri = SENDER_STATUS_URI, .method = HTTP_GET, .handler = serve_sender_status},
        {.uri = SENDER_START_URI, .method = HTTP_POST, .handler = serve_sender_start},
        {.uri = SENDER_CANCEL_URI, .method = HTTP_POST, .handler = serve_sender_cancel},
        {.uri = SENDER_SELECT_URI, .method = HTTP_POST, .handler = serve_sender_select},
        {.uri = SENDER_FILE_URI, .method = HTTP_POST, .handler = serve_sender_file},
    };
    for (size_t index = 0; index < sizeof(sender_routes) / sizeof(sender_routes[0]); ++index) {
        result = httpd_register_uri_handler(server, &sender_routes[index]);
        if (result != ESP_OK) {
            httpd_stop(server);
            return result;
        }
    }
#endif
    return ESP_OK;
}

esp_err_t bridge_http_server_start_with_airdrop(
    bridge_http_ap_clients_fn ap_clients,
    const bridge_http_airdrop_provider_t *airdrop)
{
    return bridge_http_server_start_with_providers(ap_clients, airdrop, NULL);
}

esp_err_t bridge_http_server_start(bridge_http_ap_clients_fn ap_clients)
{
    return bridge_http_server_start_with_providers(ap_clients, NULL, NULL);
}
