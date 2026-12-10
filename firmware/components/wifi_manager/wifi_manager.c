#include "wifi_manager.h"

#include <string.h>
#include "esp_check.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "wifi_manager";
static portMUX_TYPE rx_lock = portMUX_INITIALIZER_UNLOCKED;
static unsigned management_frames;
static unsigned data_frames;

static esp_err_t init_driver(void)
{
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif initialization failed");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "event loop creation failed");

    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&config), TAG, "Wi-Fi initialization failed");
    return esp_wifi_set_storage(WIFI_STORAGE_RAM);
}

static void on_ap_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;
    if (id == WIFI_EVENT_AP_STACONNECTED) {
        ESP_LOGI(TAG, "station connected");
    } else if (id == WIFI_EVENT_AP_STADISCONNECTED) {
        ESP_LOGI(TAG, "station disconnected");
    }
}

esp_err_t wifi_manager_start_ap(const char *ssid, const char *password, uint8_t channel)
{
    wifi_config_t config = {
        .ap = {
            .channel = channel,
            .authmode = WIFI_AUTH_WPA2_PSK,
            .max_connection = 1,
        },
    };
    size_t ssid_length = strlen(ssid);
    size_t password_length = strlen(password);
    ESP_RETURN_ON_FALSE(ssid_length > 0 && ssid_length <= sizeof(config.ap.ssid),
                        ESP_ERR_INVALID_ARG, TAG, "SSID must be 1-32 bytes");
    ESP_RETURN_ON_FALSE(password_length >= 8 && password_length < sizeof(config.ap.password),
                        ESP_ERR_INVALID_ARG, TAG, "WPA2 password must be 8-63 bytes");
    memcpy(config.ap.ssid, ssid, ssid_length);
    memcpy(config.ap.password, password, password_length);
    config.ap.ssid_len = ssid_length;

    ESP_RETURN_ON_ERROR(init_driver(), TAG, "driver initialization failed");
    esp_netif_t *netif = esp_netif_create_default_wifi_ap();
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                    on_ap_event, NULL),
                        TAG, "AP event registration failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_AP), TAG, "AP mode failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &config), TAG, "AP config failed");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "AP start failed");

    esp_netif_ip_info_t ip;
    ESP_RETURN_ON_ERROR(esp_netif_get_ip_info(netif, &ip), TAG, "AP IP unavailable");
    ESP_LOGI(TAG, "SSID=%s channel=%u URL=http://" IPSTR "/", ssid,
             (unsigned)channel, IP2STR(&ip.ip));
    return ESP_OK;
}

esp_err_t wifi_manager_ap_clients(unsigned *count)
{
    wifi_sta_list_t stations;
    esp_err_t result = esp_wifi_ap_get_sta_list(&stations);
    if (result == ESP_OK) {
        *count = stations.num;
    }
    return result;
}

static void count_frame(void *buffer, wifi_promiscuous_pkt_type_t type)
{
    (void)buffer;
    // This callback runs in the Wi-Fi task. Keep work limited to counters.
    portENTER_CRITICAL(&rx_lock);
    if (type == WIFI_PKT_MGMT) {
        ++management_frames;
    } else if (type == WIFI_PKT_DATA) {
        ++data_frames;
    }
    portEXIT_CRITICAL(&rx_lock);
}

esp_err_t wifi_manager_start_passive_rx(uint8_t channel)
{
    const wifi_promiscuous_filter_t filter = {
        .filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA,
    };
    ESP_RETURN_ON_ERROR(init_driver(), TAG, "driver initialization failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_NULL), TAG, "null mode failed");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "Wi-Fi start failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE),
                        TAG, "channel selection failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_promiscuous_filter(&filter), TAG, "RX filter failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_promiscuous_rx_cb(count_frame), TAG, "RX callback failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_promiscuous(true), TAG, "passive RX start failed");
    ESP_LOGI(TAG, "passive Wi-Fi RX channel=%u", (unsigned)channel);
    return ESP_OK;
}

void wifi_manager_log_rx_counts(void)
{
    portENTER_CRITICAL(&rx_lock);
    unsigned management = management_frames;
    unsigned data = data_frames;
    management_frames = 0;
    data_frames = 0;
    portEXIT_CRITICAL(&rx_lock);
    ESP_LOGI(TAG, "RX since last report: management=%u data=%u", management, data);
}
