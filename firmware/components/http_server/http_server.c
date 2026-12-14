#include "http_server.h"

#include <stdio.h>
#include "demo_download.h"
#include "esp_http_server.h"
#include "esp_system.h"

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

static bool send_download_chunk(void *context, const uint8_t *data, size_t length)
{
    return httpd_resp_send_chunk(context, (const char *)data, length) == ESP_OK;
}

static esp_err_t serve_demo_download(httpd_req_t *request)
{
    if (httpd_resp_set_type(request, "application/octet-stream") != ESP_OK ||
        httpd_resp_set_hdr(request, "Content-Disposition",
                           "attachment; filename=\"" DEMO_DOWNLOAD_FILENAME "\"") != ESP_OK ||
        httpd_resp_set_hdr(request, "Cache-Control", "no-store") != ESP_OK) {
        return ESP_FAIL;
    }

    if (!demo_download_send(send_download_chunk, request)) {
        return ESP_FAIL;
    }
    return httpd_resp_send_chunk(request, NULL, 0);
}

esp_err_t bridge_http_server_start(bridge_http_ap_clients_fn ap_clients)
{
    static bridge_http_ap_clients_fn read_clients;
    read_clients = ap_clients;
    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = serve_page},
        {.uri = "/api/status", .method = HTTP_GET, .handler = serve_status,
         .user_ctx = &read_clients},
        {.uri = DEMO_DOWNLOAD_URI, .method = HTTP_GET, .handler = serve_demo_download},
    };
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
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
    return ESP_OK;
}
