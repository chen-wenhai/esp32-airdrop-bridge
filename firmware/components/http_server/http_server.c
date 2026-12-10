#include "http_server.h"

#include <stdio.h>
#include "esp_http_server.h"
#include "esp_system.h"
#include "wifi_manager.h"

extern const char status_html_start[] asm("_binary_status_html_start");

static esp_err_t serve_page(httpd_req_t *request)
{
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    return httpd_resp_sendstr(request, status_html_start);
}

static esp_err_t serve_status(httpd_req_t *request)
{
    unsigned clients;
    if (wifi_manager_ap_clients(&clients) != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "Wi-Fi status unavailable");
    }

    char json[128];
    int length = snprintf(json, sizeof(json),
                          "{\"ap_clients\":%u,\"free_heap_bytes\":%u,\"min_free_heap_bytes\":%u}\n",
                          clients, (unsigned)esp_get_free_heap_size(),
                          (unsigned)esp_get_minimum_free_heap_size());
    if (length < 0 || length >= (int)sizeof(json)) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "Status serialization failed");
    }
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, json, length);
}

esp_err_t bridge_http_server_start(void)
{
    const httpd_uri_t page = {.uri = "/", .method = HTTP_GET, .handler = serve_page};
    const httpd_uri_t status = {
        .uri = "/api/status", .method = HTTP_GET, .handler = serve_status,
    };
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    httpd_handle_t server;
    esp_err_t result = httpd_start(&server, &config);
    if (result != ESP_OK) {
        return result;
    }
    result = httpd_register_uri_handler(server, &page);
    if (result == ESP_OK) {
        result = httpd_register_uri_handler(server, &status);
    }
    if (result != ESP_OK) {
        httpd_stop(server);
    }
    return result;
}
