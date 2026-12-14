#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "http_server.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_net.h"

static const char *TAG = "usb_ncm";
static const esp_netif_ip_info_t usb_ip = {
    .ip.addr = ESP_IP4TOADDR(192, 168, 73, 1),
    .netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0),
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
    ESP_ERROR_CHECK(bridge_http_server_start(NULL));

    ESP_LOGI(TAG, "USB CDC-NCM ready at http://" IPSTR "/", IP2STR(&usb_ip.ip));
}
