#include "wifi_manager.h"

#include <string.h>
#include "sdkconfig.h"
#include "awdl_action.h"
#if CONFIG_BRIDGE_MODE_AWDL_ECHO || CONFIG_USB_NCM_AWDL_ECHO || CONFIG_USB_NCM_AIRDROP_RECEIVER
#include "awdl_echo.h"
#include "esp_timer.h"
#endif
#if CONFIG_BRIDGE_AIRDROP_CADENCE_V2
#include "awdl_cadence.h"
#endif
#include "esp_check.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "wifi_manager";
static portMUX_TYPE rx_lock = portMUX_INITIALIZER_UNLOCKED;
#if CONFIG_BRIDGE_AIRDROP_TX_AP_SYSTEM_SEQ
static uint8_t awdl_if_mac[6];
static bool awdl_if_mac_valid;
#endif
typedef struct {
    unsigned management;
    unsigned data;
    unsigned psf;
    unsigned mif;
    unsigned unsupported;
    unsigned malformed;
    unsigned sync_samples;
    awdl_action_t latest_sync;
    unsigned rx_timestamp;
    unsigned rx_channel;
    int rx_rssi;
} rx_window_t;

static rx_window_t rx_window;

static esp_err_t init_driver(void)
{
    // The USB NCM experiment initializes netif and the default event loop
    // before Wi-Fi starts. Treat an existing default loop as success.
    esp_err_t result = esp_netif_init();
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "netif initialization failed: %s", esp_err_to_name(result));
        return result;
    }
    result = esp_event_loop_create_default();
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "event loop creation failed: %s", esp_err_to_name(result));
        return result;
    }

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
    const wifi_promiscuous_pkt_t *packet = buffer;
    awdl_action_t action;
    awdl_action_result_t result = AWDL_ACTION_UNRELATED;
#if CONFIG_BRIDGE_MODE_AWDL_ECHO || CONFIG_USB_NCM_AWDL_ECHO || CONFIG_USB_NCM_AIRDROP_RECEIVER
    if (packet && packet->rx_ctrl.rx_state == 0 && packet->rx_ctrl.sig_len >= 4 &&
        (type == WIFI_PKT_MGMT || type == WIFI_PKT_DATA)) {
        awdl_echo_observe_rx(packet->payload, packet->rx_ctrl.sig_len - 4,
                             packet->rx_ctrl.rssi, (uint64_t)esp_timer_get_time());
#if CONFIG_BRIDGE_AIRDROP_CADENCE_V2
        awdl_cadence_observe_action(packet->payload, packet->rx_ctrl.sig_len - 4,
                                    packet->rx_ctrl.rssi, packet->rx_ctrl.timestamp,
                                    (int64_t)esp_timer_get_time());
#endif
    }
#endif
    // ESP-IDF includes the four-byte FCS in sig_len. Decode before locking.
    if (type == WIFI_PKT_MGMT && packet && packet->rx_ctrl.rx_state == 0 &&
        packet->rx_ctrl.sig_len >= 4) {
        result = awdl_action_parse(packet->payload, packet->rx_ctrl.sig_len - 4, &action);
    }

    portENTER_CRITICAL(&rx_lock);
    rx_window.management += type == WIFI_PKT_MGMT;
    rx_window.data += type == WIFI_PKT_DATA;
    if (result == AWDL_ACTION_PARSED) {
        rx_window.psf += action.subtype == AWDL_SUBTYPE_PSF;
        rx_window.mif += action.subtype == AWDL_SUBTYPE_MIF;
        if (action.has_sync_params) {
            ++rx_window.sync_samples;
            if (action.channel_sequence.count != 0 ||
                rx_window.latest_sync.channel_sequence.count == 0) {
                rx_window.latest_sync = action;
                rx_window.rx_timestamp = packet->rx_ctrl.timestamp;
                rx_window.rx_channel = packet->rx_ctrl.channel;
                rx_window.rx_rssi = packet->rx_ctrl.rssi;
            }
        }
    }
    rx_window.unsupported += result == AWDL_ACTION_UNSUPPORTED;
    rx_window.malformed += result == AWDL_ACTION_MALFORMED;
    portEXIT_CRITICAL(&rx_lock);
}

static esp_err_t start_promiscuous(uint8_t channel)
{
    const wifi_promiscuous_filter_t filter = {
        .filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA,
    };
    ESP_RETURN_ON_ERROR(esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE),
                        TAG, "channel selection failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_promiscuous_filter(&filter), TAG, "RX filter failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_promiscuous_rx_cb(count_frame), TAG, "RX callback failed");
    return esp_wifi_set_promiscuous(true);
}

esp_err_t wifi_manager_start_passive_rx(uint8_t channel)
{
    // WIFI_MODE_NULL fixes the channel for reception but cannot transmit.
    ESP_RETURN_ON_ERROR(init_driver(), TAG, "driver initialization failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_NULL), TAG, "null mode failed");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "Wi-Fi start failed");
    ESP_RETURN_ON_ERROR(start_promiscuous(channel), TAG, "passive RX start failed");
    ESP_LOGI(TAG, "passive Wi-Fi RX channel=%u", (unsigned)channel);
    return ESP_OK;
}

esp_err_t wifi_manager_start_tx_probe(uint8_t channel)
{
#if CONFIG_BRIDGE_AIRDROP_TX_AP_SYSTEM_SEQ
    /* ESP32Drop wifi_probe_init(): hidden AP with a locally administered MAC
     * equal to the AWDL identity. The AP exists only so the driver accepts
     * raw TX; its interface MAC must match the source/addr1 used in AWDL
     * frames so hardware ACK/retransmission works. */
    ESP_RETURN_ON_ERROR(init_driver(), TAG, "driver initialization failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_AP), TAG, "AP mode failed");
    uint8_t mac[6] = {0};
    ESP_RETURN_ON_ERROR(esp_wifi_get_mac(WIFI_IF_AP, mac), TAG, "AP MAC read failed");
    mac[0] = (uint8_t)((mac[0] | 0x02) & 0xfe);
    ESP_RETURN_ON_ERROR(esp_wifi_set_mac(WIFI_IF_AP, mac), TAG, "AP MAC set failed");
    memcpy(awdl_if_mac, mac, sizeof(awdl_if_mac));
    awdl_if_mac_valid = true;
    wifi_config_t config = {0};
    static const char probe_ssid[] = "s3bridge-awdl-probe";
    memcpy(config.ap.ssid, probe_ssid, sizeof(probe_ssid) - 1);
    config.ap.ssid_len = (uint8_t)(sizeof(probe_ssid) - 1);
    config.ap.channel = channel;
    config.ap.authmode = WIFI_AUTH_OPEN;
    config.ap.ssid_hidden = 1;
    config.ap.max_connection = 0;
    config.ap.beacon_interval = 60000;
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &config), TAG, "AP config failed");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "AP start failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_ps(WIFI_PS_NONE), TAG, "PS none failed");
    ESP_RETURN_ON_ERROR(start_promiscuous(channel), TAG, "promiscuous start failed");
    ESP_LOGI(TAG, "TX probe AP mode channel=%u local_mac=%02x:%02x:%02x:%02x:%02x:%02x",
             (unsigned)channel, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return ESP_OK;
#else
    // esp_wifi_80211_tx() requires station, AP, or station/AP mode. Station mode
    // without a connection keeps the radio on the given channel with no SSID.
    wifi_config_t config = {0};
    ESP_RETURN_ON_ERROR(init_driver(), TAG, "driver initialization failed");
    esp_netif_create_default_wifi_sta();
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "station mode failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &config), TAG, "station config failed");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "Wi-Fi start failed");
    ESP_RETURN_ON_ERROR(start_promiscuous(channel), TAG, "promiscuous start failed");

    uint8_t mac[6] = {0};
    ESP_RETURN_ON_ERROR(esp_read_mac(mac, ESP_MAC_WIFI_STA), TAG, "MAC read failed");
    ESP_LOGI(TAG, "TX probe channel=%u local_mac=%02x:%02x:%02x:%02x:%02x:%02x",
             (unsigned)channel, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return ESP_OK;
#endif
}

esp_err_t wifi_manager_local_mac(uint8_t mac[6])
{
#if CONFIG_BRIDGE_AIRDROP_TX_AP_SYSTEM_SEQ
    if (mac == NULL || !awdl_if_mac_valid) {
        return ESP_ERR_INVALID_STATE;
    }
    memcpy(mac, awdl_if_mac, sizeof(awdl_if_mac));
    return ESP_OK;
#else
    return esp_read_mac(mac, ESP_MAC_WIFI_STA);
#endif
}

void wifi_manager_log_rx_counts(void)
{
    portENTER_CRITICAL(&rx_lock);
    rx_window_t sample = rx_window;
    rx_window = (rx_window_t){0};
    portEXIT_CRITICAL(&rx_lock);
    ESP_LOGI(TAG, "RX since last report: management=%u data=%u psf=%u mif=%u "
             "awdl_unsupported=%u awdl_malformed=%u sync_samples=%u",
             sample.management, sample.data, sample.psf, sample.mif,
             sample.unsupported, sample.malformed, sample.sync_samples);
    if (sample.sync_samples != 0) {
        const awdl_action_t *sync = &sample.latest_sync;
        ESP_LOGI(TAG, "AWDL %s: rx_channel=%u rssi=%d dBm rx_timestamp=%u us "
                 "phy_tx=%u target_tx=%u next_channel=%u master_channel=%u "
                 "aw_period=%u TU action_period=%u TU down_counter=%u next_aw=%u",
                 sync->subtype == AWDL_SUBTYPE_PSF ? "PSF" : "MIF",
                 sample.rx_channel, sample.rx_rssi, sample.rx_timestamp,
                 (unsigned)sync->phy_tx_time, (unsigned)sync->target_tx_time,
                 (unsigned)sync->next_aw_channel, (unsigned)sync->master_channel,
                 (unsigned)sync->aw_period_tu, (unsigned)sync->action_period_tu,
                 (unsigned)sync->tx_down_counter, (unsigned)sync->next_aw_sequence);
        const awdl_channel_sequence_t *sequence = &sync->channel_sequence;
        if (sequence->count != 0) {
            ESP_LOGI(TAG, "AWDL channel sequence: encoding=%u slots=%u rx_channel=%u slot_mask=0x%04x",
                     (unsigned)sequence->encoding, (unsigned)sequence->count, sample.rx_channel,
                     (unsigned)awdl_channel_slot_mask(sequence, (uint8_t)sample.rx_channel));
        }
    }
}
