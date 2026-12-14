#include "sdkconfig.h"

#include <string.h>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#if CONFIG_BRIDGE_MODE_BLE || CONFIG_BRIDGE_MODE_COEXIST
#include "ble_manager.h"
#endif
#if CONFIG_BRIDGE_MODE_AP || CONFIG_BRIDGE_MODE_COEXIST || CONFIG_BRIDGE_MODE_WIFI_RX || \
    CONFIG_BRIDGE_MODE_AWDL_TX
#include "wifi_manager.h"
#endif
#if CONFIG_BRIDGE_MODE_AWDL_TX
#include "awdl_probe.h"
#endif
#if CONFIG_BRIDGE_MODE_AP || CONFIG_BRIDGE_MODE_COEXIST
#include "http_server.h"
#endif

static const char *TAG = "bridge";

void app_main(void)
{
    ESP_LOGI(TAG, "Wireless lab target=%s, ESP-IDF %s", CONFIG_IDF_TARGET,
             esp_get_idf_version());
    ESP_ERROR_CHECK(nvs_flash_init());

#if CONFIG_BRIDGE_MODE_AP || CONFIG_BRIDGE_MODE_COEXIST
    ESP_ERROR_CHECK(wifi_manager_start_ap(CONFIG_BRIDGE_AP_SSID,
                                         CONFIG_BRIDGE_AP_PASSWORD,
                                         CONFIG_BRIDGE_WIFI_CHANNEL));
    ESP_ERROR_CHECK(bridge_http_server_start(wifi_manager_ap_clients));
#endif
#if CONFIG_BRIDGE_MODE_BLE || CONFIG_BRIDGE_MODE_COEXIST
    ESP_ERROR_CHECK(ble_manager_start());
#endif
#if CONFIG_BRIDGE_MODE_WIFI_RX
    ESP_ERROR_CHECK(wifi_manager_start_passive_rx(CONFIG_BRIDGE_WIFI_CHANNEL));
#endif
#if CONFIG_BRIDGE_MODE_AWDL_TX
    ESP_ERROR_CHECK(wifi_manager_start_tx_probe(CONFIG_BRIDGE_WIFI_CHANNEL));
    awdl_probe_config_t probe = {
        .period_ms = CONFIG_BRIDGE_AWDL_TX_PERIOD_MS,
        .channel = CONFIG_BRIDGE_WIFI_CHANNEL,
    };
    // Broadcast destination reaches any listener on the channel.
    memset(probe.destination, 0xff, sizeof(probe.destination));
    ESP_ERROR_CHECK(wifi_manager_local_mac(probe.local_mac));
    ESP_ERROR_CHECK(awdl_probe_start(&probe));
#endif

    while (true) {
        ESP_LOGI(TAG, "heap=%u B min_heap=%u B largest_internal_block=%u B",
                 (unsigned)esp_get_free_heap_size(),
                 (unsigned)esp_get_minimum_free_heap_size(),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL |
                                                            MALLOC_CAP_8BIT));
#if CONFIG_BRIDGE_MODE_WIFI_RX
        wifi_manager_log_rx_counts();
#endif
#if CONFIG_BRIDGE_MODE_AWDL_TX
        wifi_manager_log_rx_counts();
        awdl_probe_counts_t counts;
        awdl_probe_take_counts(&counts);
        ESP_LOGI(TAG, "TX probe: built=%u sent=%u failed=%u last_error=%d last_phy_tx=%u",
                 counts.built, counts.sent, counts.failed, counts.last_error,
                 (unsigned)counts.last_phy_tx_time);
#endif
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
