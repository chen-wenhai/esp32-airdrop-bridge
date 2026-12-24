#include <stdlib.h>
#include <string.h>

#include "sdkconfig.h"
#if CONFIG_USB_NCM_AIRDROP_RECEIVER
#include "airdrop_tls.h"
#endif
#if CONFIG_USB_NCM_AWDL_ECHO || CONFIG_USB_NCM_AIRDROP_RECEIVER
#include "awdl_echo.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"
#include "wifi_manager.h"
#endif
#if CONFIG_USB_NCM_AIRDROP_RECEIVER
#include "awdl_netif.h"
#endif
#if CONFIG_BRIDGE_AIRDROP_CADENCE_V2
#include "awdl_cadence.h"
#endif
#include "airdrop_storage.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "http_server.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_net.h"

static const char *TAG = "usb_ncm";
static const esp_netif_ip_info_t usb_ip = {
    .ip.addr = ESP_IP4TOADDR(192, 168, 73, 1),
    .netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0),
};

static bool airdrop_download_info(void *context, bridge_http_airdrop_info_t *info)
{
    (void)context;
    if (info == NULL) {
        return false;
    }
    airdrop_file_meta_t meta;
    if (airdrop_storage_get_file(&meta) != ESP_OK) {
        return false;
    }
    memset(info, 0, sizeof(*info));
    const size_t name_length = strlen(meta.name);
    if (name_length >= sizeof(info->name)) {
        return false;
    }
    memcpy(info->name, meta.name, name_length + 1);
    info->size = meta.size;
    memcpy(info->sha256, meta.sha256, sizeof(info->sha256));
    return true;
}

static bool airdrop_download_send(void *context, bridge_http_send_chunk_fn send,
                                  void *send_context)
{
    (void)context;
    if (send == NULL) {
        return false;
    }
    airdrop_file_meta_t meta;
    if (airdrop_storage_get_file(&meta) != ESP_OK) {
        return false;
    }
    return airdrop_storage_stream_file(&meta, send, send_context) == ESP_OK;
}

static const bridge_http_airdrop_provider_t airdrop_downloads = {
    .context = NULL,
    .get_info = airdrop_download_info,
    .send = airdrop_download_send,
};

static esp_err_t usb_transmit(void *handle, void *buffer, size_t length)
{
    return tinyusb_net_send_sync(buffer, length, NULL, pdMS_TO_TICKS(25));
}

static void usb_free_rx(void *handle, void *buffer)
{
    free(buffer);
}

static esp_err_t usb_receive(void *buffer, uint16_t length, void *context)
{
    /* TinyUSB reuses its receive buffer when this callback returns. */
    void *frame = malloc(length);
    if (!frame) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(frame, buffer, length);
    esp_netif_receive(context, frame, length, NULL);
    return ESP_OK;
}

void app_main(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    static esp_netif_inherent_config_t base = {
        .flags = ESP_NETIF_DHCP_SERVER | ESP_NETIF_FLAG_AUTOUP,
        .ip_info = &usb_ip,
        .if_key = "USB_NCM",
        .if_desc = "USB CDC-NCM",
        .route_prio = 5,
    };
    ESP_ERROR_CHECK(esp_read_mac(base.mac, ESP_MAC_ETH));
    esp_netif_driver_ifconfig_t driver = {
        .handle = &base,
        .transmit = usb_transmit,
        .driver_free_rx_buffer = usb_free_rx,
    };
    const esp_netif_config_t config = {
        .base = &base,
        .driver = &driver,
        .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH,
    };
    esp_netif_t *netif = esp_netif_new(&config);
    ESP_ERROR_CHECK(netif ? ESP_OK : ESP_ERR_NO_MEM);

    /* Keep the USB network local and leave the host's existing default route alone. */
    uint8_t disabled = 0;
    ESP_ERROR_CHECK(esp_netif_dhcps_option(netif, ESP_NETIF_OP_SET,
                                         ESP_NETIF_ROUTER_SOLICITATION_ADDRESS,
                                         &disabled, sizeof(disabled)));
    ESP_ERROR_CHECK(esp_netif_dhcps_option(netif, ESP_NETIF_OP_SET,
                                         ESP_NETIF_DOMAIN_NAME_SERVER,
                                         &disabled, sizeof(disabled)));
    esp_netif_action_start(netif, NULL, 0, NULL);
    esp_netif_action_connected(netif, NULL, 0, NULL);

    const tinyusb_config_t usb_config = TINYUSB_DEFAULT_CONFIG();
    ESP_ERROR_CHECK(tinyusb_driver_install(&usb_config));
    tinyusb_net_config_t ncm_config = {
        .on_recv_callback = usb_receive,
        .user_context = netif,
    };
    /* CDC-NCM exposes a host-side MAC. The device uses its own address. */
    ESP_ERROR_CHECK(esp_derive_local_mac(ncm_config.mac_addr, base.mac));
    ESP_ERROR_CHECK(tinyusb_net_init(&ncm_config));
    ESP_ERROR_CHECK(bridge_http_server_start_with_airdrop(NULL, &airdrop_downloads));

    ESP_LOGI(TAG, "USB CDC-NCM ready at http://" IPSTR "/", IP2STR(&usb_ip.ip));

#if CONFIG_USB_NCM_AWDL_ECHO || CONFIG_USB_NCM_AIRDROP_RECEIVER
    esp_err_t nvs_result = nvs_flash_init();
    if (nvs_result == ESP_ERR_NVS_NO_FREE_PAGES || nvs_result == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_result = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs_result);

#if CONFIG_USB_NCM_AIRDROP_RECEIVER
    const uint8_t wifi_channel = CONFIG_BRIDGE_WIFI_CHANNEL;
#else
    const uint8_t wifi_channel = CONFIG_USB_NCM_WIFI_CHANNEL;
#endif
    ESP_ERROR_CHECK(wifi_manager_start_tx_probe(wifi_channel));
    uint8_t echo_mac[6];
    ESP_ERROR_CHECK(wifi_manager_local_mac(echo_mac));
#if CONFIG_USB_NCM_AIRDROP_RECEIVER
    ESP_ERROR_CHECK(awdl_netif_start(echo_mac));
#endif
    const awdl_echo_config_t echo_config = {
        .channel = wifi_channel,
#if CONFIG_USB_NCM_AIRDROP_RECEIVER
        .target_mac = CONFIG_BRIDGE_AWDL_ECHO_TARGET,
        .max_groups = CONFIG_BRIDGE_AWDL_ECHO_GROUPS,
#else
        .target_mac = CONFIG_USB_NCM_ECHO_TARGET,
        .max_groups = CONFIG_USB_NCM_ECHO_GROUPS,
#endif
    };
    ESP_ERROR_CHECK(awdl_echo_start(&echo_config, echo_mac));
#if CONFIG_USB_NCM_AIRDROP_RECEIVER
    ESP_ERROR_CHECK(airdrop_tls_listener_start(CONFIG_BRIDGE_AIRDROP_PORT));
    ESP_LOGI(TAG, "AirDrop Receiver active: AWDL channel=%u port=%u, USB download path="
                  BRIDGE_HTTP_AIRDROP_PATH,
             (unsigned)wifi_channel, (unsigned)CONFIG_BRIDGE_AIRDROP_PORT);
#endif

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        wifi_manager_log_rx_counts();
        awdl_echo_counts_t echo_counts;
        awdl_echo_take_counts(&echo_counts);
        ESP_LOGI(TAG, "AWDL echo: groups=%u mif_ok=%u ns_ok=%u echo_ok=%u failed=%u "
                      "last_error=%d valid_mifs=%u rx_data=%u rx_ipv6=%u replies=%u na=%u",
                 echo_counts.groups, echo_counts.mif_ok, echo_counts.ns_ok, echo_counts.echo_ok,
                 echo_counts.driver_failed, echo_counts.last_error, echo_counts.valid_mifs,
                 echo_counts.rx_data_frames, echo_counts.rx_ipv6_frames,
                 echo_counts.echo_replies, echo_counts.neighbor_advertisements);
#if CONFIG_USB_NCM_AIRDROP_RECEIVER
        const awdl_netif_stats_t netif_counts = awdl_netif_stats();
        ESP_LOGI(TAG, "AWDL netif: tx_enq=%lu radio_ok=%lu radio_fail=%lu "
                      "done_ok=%lu done_fail=%lu retry_q=%lu retry_exhaust=%lu retry_drop=%lu "
                      "mcast_drop=%lu rx_filtered=%lu rx_inject=%lu rx_fail=%lu "
                      "neighbor=%lu/%lu/%lu",
                 (unsigned long)netif_counts.tx_enqueued,
                 (unsigned long)netif_counts.tx_radio_ok,
                 (unsigned long)netif_counts.tx_radio_failed,
                 (unsigned long)netif_counts.tx_done_ok,
                 (unsigned long)netif_counts.tx_done_failed,
                 (unsigned long)netif_counts.tx_retry_queued,
                 (unsigned long)netif_counts.tx_retry_exhausted,
                 (unsigned long)netif_counts.tx_retry_dropped,
                 (unsigned long)netif_counts.tx_multicast_dropped,
                 (unsigned long)netif_counts.rx_filtered,
                 (unsigned long)netif_counts.rx_injected,
                 (unsigned long)netif_counts.rx_inject_failed,
                 (unsigned long)netif_counts.neighbors_added,
                 (unsigned long)netif_counts.neighbors_refreshed,
                 (unsigned long)netif_counts.neighbor_failed);
#endif
        ESP_LOGI(TAG, "heap=%u B min_heap=%u B largest_internal_block=%u B",
                 (unsigned)esp_get_free_heap_size(),
                 (unsigned)esp_get_minimum_free_heap_size(),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL |
                                                            MALLOC_CAP_8BIT));
#if CONFIG_SPIRAM
        ESP_LOGI(TAG, "psram total=%u B free=%u B largest=%u B",
                 (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
#endif
#if CONFIG_BRIDGE_AIRDROP_CADENCE_V2
        awdl_cadence_log_status();
#endif
    }
#endif
}
