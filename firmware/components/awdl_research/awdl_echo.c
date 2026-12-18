#include "awdl_echo.h"

#include <string.h>

#include "sdkconfig.h"
#include "awdl_data.h"
#include "awdl_link.h"
#if CONFIG_BRIDGE_AIRDROP_ADVERTISE
#include "airdrop_advert.h"
#endif
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "awdl_echo";

enum {
    WINDOW_GUARD_US = 4000,
    DATA_GAP_MS = 2,
    PEER_STALE_US = 5000000,
    ECHO_TASK_STACK = 10240,
    ECHO_TASK_PRIORITY = 5,
};

typedef struct {
    bool initialized;
    bool target_set;
    uint8_t target_mac[6];
    bool has_peer;
    awdl_peer_t peer;
    uint8_t self_mac[6];
    uint8_t channel;
    uint32_t max_groups;
    uint16_t echo_identifier;
    awdl_echo_counts_t counts;
} echo_context_t;

static portMUX_TYPE echo_lock = portMUX_INITIALIZER_UNLOCKED;
static echo_context_t echo;

#if CONFIG_BRIDGE_AIRDROP_ADVERTISE
typedef struct {
    char service_id[13];
    uint8_t ipv6[16];
    bool query_pending;
    bool query_unicast;
    uint8_t query_mac[6];
    uint8_t query_ip[16];
    uint16_t query_port;
    uint32_t queries_received;
    uint32_t announcements;
    uint32_t responses;
} advert_state_t;

static advert_state_t advert;
static uint8_t advert_dns[512];
static uint8_t advert_frame[AWDL_DATA_FRAME_MAX];
static SemaphoreHandle_t advert_mutex;

static esp_err_t transmit_advertisement(const uint8_t self_mac[6], bool unicast,
                                        const uint8_t target_mac[6], const uint8_t target_ip[16],
                                        uint16_t target_port, uint16_t *wifi_sequence,
                                        uint16_t *awdl_sequence, size_t *frame_length,
                                        size_t *dns_bytes_out)
{
    static const uint8_t multicast_mac[6] = {0x33, 0x33, 0x00, 0x00, 0x00, 0xfb};
    static const uint8_t multicast_ip[16] = {
        0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xfb,
    };
    const size_t dns_bytes = airdrop_advert_build_announcement(
        advert_dns, sizeof(advert_dns), advert.service_id, CONFIG_BRIDGE_AIRDROP_HOSTNAME,
        CONFIG_BRIDGE_AIRDROP_PORT, AIRDROP_ADVERT_FLAGS_ANONYMOUS, advert.ipv6);
    *dns_bytes_out = dns_bytes;
    if (dns_bytes == 0) {
        *frame_length = 0;
        return ESP_ERR_INVALID_SIZE;
    }
    const size_t length = awdl_build_ipv6_udp_frame(
        advert_frame, sizeof(advert_frame), self_mac, unicast ? target_mac : multicast_mac,
        advert.ipv6, unicast ? target_ip : multicast_ip, AIRDROP_ADVERT_MDNS_PORT,
        unicast ? target_port : AIRDROP_ADVERT_MDNS_PORT, 255, (*wifi_sequence)++,
        (*awdl_sequence)++, advert_dns, dns_bytes);
    *frame_length = length;
    if (length == 0) {
        return ESP_ERR_INVALID_SIZE;
    }
    return esp_wifi_80211_tx(WIFI_IF_STA, advert_frame, (int)length, false);
}

static void mdns_responder_task(void *argument)
{
    (void)argument;
    uint16_t wifi_sequence = 0x900;
    uint16_t awdl_sequence = 0x900;
    for (;;) {
        bool answer = false;
        bool answer_unicast = false;
        uint8_t answer_mac[6] = {0};
        uint8_t answer_ip[16] = {0};
        uint8_t self_mac[6] = {0};
        uint16_t answer_port = 0;
        portENTER_CRITICAL(&echo_lock);
        if (advert.query_pending) {
            answer = true;
            answer_unicast = advert.query_unicast;
            memcpy(answer_mac, advert.query_mac, 6);
            memcpy(answer_ip, advert.query_ip, 16);
            answer_port = advert.query_port;
            memcpy(self_mac, echo.self_mac, 6);
            advert.query_pending = false;
        }
        portEXIT_CRITICAL(&echo_lock);
        if (!answer) {
            // At 100 Hz pdMS_TO_TICKS(1) is zero; always block for one tick
            // so the idle task and BLE/Wi-Fi stacks keep running.
            vTaskDelay(1);
            continue;
        }
        xSemaphoreTake(advert_mutex, portMAX_DELAY);
        size_t frame_length = 0;
        size_t dns_bytes = 0;
        const esp_err_t result = transmit_advertisement(
            self_mac, answer_unicast, answer_mac, answer_ip, answer_port,
            &wifi_sequence, &awdl_sequence, &frame_length, &dns_bytes);
        xSemaphoreGive(advert_mutex);
        portENTER_CRITICAL(&echo_lock);
        if (result == ESP_OK) {
            ++advert.responses;
        }
        const uint32_t received = advert.queries_received;
        const uint32_t responses = advert.responses;
        portEXIT_CRITICAL(&echo_lock);
        ESP_LOGI(TAG, "AWDL-MDNS-REPLY unicast=%u frame=%u driver=%s queries=%lu responses=%lu",
                 answer_unicast ? 1u : 0u, (unsigned)frame_length,
                 esp_err_to_name(result), (unsigned long)received,
                 (unsigned long)responses);
    }
}
#endif

static uint16_t get_be16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] << 8) | p[1];
}

static bool mac_nonzero(const uint8_t mac[6])
{
    for (unsigned i = 0; i < 6; ++i) {
        if (mac[i] != 0) {
            return true;
        }
    }
    return false;
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static bool parse_mac(const char *text, uint8_t output[6])
{
    if (!text || strlen(text) != 17) {
        return false;
    }
    for (unsigned i = 0; i < 6; ++i) {
        const int high = hex_value(text[i * 3]);
        const int low = hex_value(text[i * 3 + 1]);
        if (high < 0 || low < 0 || (i < 5 && text[i * 3 + 2] != ':')) {
            return false;
        }
        output[i] = (uint8_t)((high << 4) | low);
    }
    return true;
}

static uint64_t now_us(void)
{
    return (uint64_t)esp_timer_get_time();
}

void awdl_echo_observe_rx(const uint8_t *frame, size_t length, int rssi, uint64_t observed_us)
{
    if (!frame || length < 24) {
        return;
    }
    portENTER_CRITICAL(&echo_lock);
    const bool initialized = echo.initialized;
    portEXIT_CRITICAL(&echo_lock);
    if (!initialized) {
        return;
    }

    if (frame[0] == 0xd0) {
        awdl_peer_t parsed;
        if (!awdl_parse_mif_peer(frame, length, rssi, observed_us, &parsed) ||
            !awdl_peer_usable(&parsed)) {
            return;
        }
        bool announce = false;
        portENTER_CRITICAL(&echo_lock);
        if (!echo.target_set || memcmp(parsed.mac, echo.target_mac, 6) == 0) {
            ++echo.counts.valid_mifs;
            const bool had = echo.has_peer;
            const bool same = had && memcmp(echo.peer.mac, parsed.mac, 6) == 0;
            const bool stale = !had || observed_us - echo.peer.observed_us > PEER_STALE_US;
            if (same || stale || parsed.rssi > echo.peer.rssi) {
                echo.peer = parsed;
                echo.has_peer = true;
                announce = !had || !same;
            }
        }
        portEXIT_CRITICAL(&echo_lock);
        if (announce) {
            ESP_LOGI(TAG, "peer=%02x:%02x:%02x:%02x:%02x:%02x rssi=%d version=0x%02x/%u "
                          "plan=%u/%u channels=%u",
                     parsed.mac[0], parsed.mac[1], parsed.mac[2], parsed.mac[3],
                     parsed.mac[4], parsed.mac[5], parsed.rssi, parsed.version,
                     parsed.device_class, parsed.plan.encoding, parsed.plan.count,
                     parsed.plan.count);
        }
        return;
    }

    if ((frame[0] & 0x0c) != 0x08) {
        return;
    }
    awdl_data_t data;
    if (!awdl_parse_data(frame, length, &data)) {
        return;
    }
    awdl_ipv6_t ipv6;
    const bool has_ipv6 = awdl_parse_ipv6(&data, &ipv6);
    bool reply = false;
    bool neighbor_adv = false;
    uint16_t reply_id = 0;
    uint16_t reply_seq = 0;
    uint8_t reply_source[16];
    memset(reply_source, 0, sizeof(reply_source));
    if (has_ipv6) {
        uint16_t identifier = 0;
        uint8_t peer_mac[6];
        bool have_peer = false;
        portENTER_CRITICAL(&echo_lock);
        identifier = echo.echo_identifier;
        have_peer = echo.has_peer;
        if (have_peer) {
            memcpy(peer_mac, echo.peer.mac, 6);
        }
        portEXIT_CRITICAL(&echo_lock);
        if (ipv6.icmp_type == 136 && ipv6.icmp_code == 0) {
            neighbor_adv = true;
        }
        if (ipv6.icmp_type == 129 && ipv6.icmp_code == 0 &&
            ipv6.icmp_payload_length >= 4 && have_peer) {
            uint8_t expected[16];
            awdl_link_local_from_mac(peer_mac, expected);
            if (memcmp(ipv6.source, expected, 16) == 0 &&
                get_be16(ipv6.icmp_payload) == identifier) {
                reply = true;
                reply_id = identifier;
                reply_seq = get_be16(ipv6.icmp_payload + 2);
                memcpy(reply_source, ipv6.source, 16);
            }
        }
#if CONFIG_BRIDGE_AIRDROP_ADVERTISE
        if (ipv6.next_header == 17 && data.payload_length >= 48 &&
            get_be16(data.payload + 4) >= 48) {
            const uint8_t *udp = data.payload + 40;
            const uint16_t udp_length = get_be16(udp + 4);
            if (get_be16(udp + 2) == AIRDROP_ADVERT_MDNS_PORT && udp_length >= 12 &&
                (size_t)udp_length <= data.payload_length - 40) {
                airdrop_mdns_query_t query;
                if (airdrop_advert_parse_query(udp + 8, udp_length - 8, advert.service_id,
                                               CONFIG_BRIDGE_AIRDROP_HOSTNAME, &query) &&
                    query.wanted) {
                    portENTER_CRITICAL(&echo_lock);
                    ++advert.queries_received;
                    if (!advert.query_pending || query.unicast) {
                        advert.query_pending = true;
                        advert.query_unicast = query.unicast;
                        memcpy(advert.query_mac, data.source, 6);
                        memcpy(advert.query_ip, ipv6.source, 16);
                        advert.query_port = get_be16(udp);
                    }
                    portEXIT_CRITICAL(&echo_lock);
                    ESP_LOGI(TAG, "AWDL-MDNS-QUERY wanted=1 unicast=%u from=%02x:%02x:%02x:%02x:%02x:%02x",
                             query.unicast ? 1u : 0u, data.source[0], data.source[1],
                             data.source[2], data.source[3], data.source[4], data.source[5]);
                }
            }
        }
#endif
    }
    portENTER_CRITICAL(&echo_lock);
    ++echo.counts.rx_data_frames;
    if (has_ipv6) {
        ++echo.counts.rx_ipv6_frames;
    }
    if (reply) {
        ++echo.counts.echo_replies;
    }
    if (neighbor_adv) {
        ++echo.counts.neighbor_advertisements;
    }
    portEXIT_CRITICAL(&echo_lock);
    if (reply) {
        ESP_LOGI(TAG, "AWDL-ECHO-REPLY match=1 id=0x%04x seq=%u src=%02x%02x:%02x%02x:%02x%02x:"
                      "%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x",
                 (unsigned)reply_id, (unsigned)reply_seq,
                 reply_source[0], reply_source[1], reply_source[2], reply_source[3],
                 reply_source[4], reply_source[5], reply_source[6], reply_source[7],
                 reply_source[8], reply_source[9], reply_source[10], reply_source[11],
                 reply_source[12], reply_source[13], reply_source[14], reply_source[15]);
    }
}

static void wait_until_us(uint64_t target)
{
    while (now_us() < target) {
        const uint64_t remaining = target - now_us();
        if (remaining > 3000) {
            const uint32_t delay_ms = (uint32_t)((remaining - 1500) / 1000);
            if (delay_ms > 0) {
                vTaskDelay(pdMS_TO_TICKS(delay_ms));
            }
        } else {
            while (now_us() < target) {
            }
        }
    }
}

static void record_tx(bool is_mif, bool is_ns, esp_err_t result)
{
    portENTER_CRITICAL(&echo_lock);
    if (result == ESP_OK) {
        if (is_mif) {
            ++echo.counts.mif_ok;
        } else if (is_ns) {
            ++echo.counts.ns_ok;
        } else {
            ++echo.counts.echo_ok;
        }
    } else {
        ++echo.counts.driver_failed;
        echo.counts.last_error = (int)result;
    }
    portEXIT_CRITICAL(&echo_lock);
}

static void echo_task(void *argument)
{
    (void)argument;
    uint8_t mif_frame[AWDL_MIF_FRAME_MAX];
    uint8_t ns_frame[AWDL_DATA_FRAME_MAX];
    uint8_t echo_frame[AWDL_DATA_FRAME_MAX];
    uint16_t wifi_sequence = 0;
    uint16_t awdl_sequence = 0;
    uint16_t echo_sequence = 0;
    uint32_t groups = 0;

    for (;;) {
        awdl_peer_t peer;
        uint8_t self_mac[6];
        uint8_t channel;
        uint32_t max_groups;
        uint16_t identifier;
        bool have_peer = false;
        const uint64_t before = now_us();
        portENTER_CRITICAL(&echo_lock);
        if (echo.has_peer && before >= echo.peer.observed_us &&
            before - echo.peer.observed_us <= PEER_STALE_US) {
            peer = echo.peer;
            have_peer = true;
        }
        memcpy(self_mac, echo.self_mac, 6);
        channel = echo.channel;
        max_groups = echo.max_groups;
        identifier = echo.echo_identifier;
        portEXIT_CRITICAL(&echo_lock);

        if (max_groups != 0 && groups >= max_groups) {
            ESP_LOGI(TAG, "AWDL-ECHO-DONE groups=%lu max_groups=%lu",
                     (unsigned long)groups, (unsigned long)max_groups);
            break;
        }
        if (!have_peer) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        uint64_t scheduled = 0;
        if (!awdl_next_channel_window_us(&peer, channel, before, WINDOW_GUARD_US, &scheduled)) {
            vTaskDelay(pdMS_TO_TICKS(2));
            continue;
        }
        wait_until_us(scheduled);
        const uint64_t actual = now_us();

#if CONFIG_BRIDGE_AIRDROP_ADVERTISE
        const awdl_mif_service_t mif_service = {
            .service_id = advert.service_id,
            .host_name = CONFIG_BRIDGE_AIRDROP_HOSTNAME,
            .port = CONFIG_BRIDGE_AIRDROP_PORT,
        };
        const size_t mif_length = awdl_build_mif_frame_service(
            mif_frame, sizeof(mif_frame), self_mac, &peer, actual, wifi_sequence++,
            "s3-bridge", &mif_service);
#else
        const size_t mif_length = awdl_build_mif_frame(mif_frame, sizeof(mif_frame), self_mac,
                                                       &peer, actual, wifi_sequence++, "s3-bridge");
#endif
        const esp_err_t mif_result = mif_length == 0
            ? ESP_ERR_INVALID_SIZE
            : esp_wifi_80211_tx(WIFI_IF_STA, mif_frame, (int)mif_length, false);
        record_tx(true, false, mif_result);

        vTaskDelay(pdMS_TO_TICKS(DATA_GAP_MS));
#if CONFIG_BRIDGE_AIRDROP_ADVERTISE
        size_t advert_length = 0;
        size_t advert_dns_length = 0;
        xSemaphoreTake(advert_mutex, portMAX_DELAY);
        const esp_err_t advert_result = transmit_advertisement(
            self_mac, false, NULL, NULL, 0, &wifi_sequence, &awdl_sequence, &advert_length,
            &advert_dns_length);
        xSemaphoreGive(advert_mutex);
        portENTER_CRITICAL(&echo_lock);
        if (advert_result == ESP_OK) {
            ++advert.announcements;
        }
        portEXIT_CRITICAL(&echo_lock);
        ESP_LOGI(TAG, "AWDL-ADVERT-TX group=%lu dns=%u frame=%u driver=%s "
                      "host=%s port=%u flags=%u",
                 (unsigned long)(groups + 1), (unsigned)advert_dns_length,
                 (unsigned)advert_length, esp_err_to_name(advert_result),
                 CONFIG_BRIDGE_AIRDROP_HOSTNAME, (unsigned)CONFIG_BRIDGE_AIRDROP_PORT,
                 (unsigned)AIRDROP_ADVERT_FLAGS_ANONYMOUS);
#endif
        vTaskDelay(pdMS_TO_TICKS(DATA_GAP_MS));
        const size_t ns_length = awdl_build_neighbor_solicitation(
            ns_frame, sizeof(ns_frame), self_mac, peer.mac, wifi_sequence++, awdl_sequence++);
        const esp_err_t ns_result = ns_length == 0
            ? ESP_ERR_INVALID_SIZE
            : esp_wifi_80211_tx(WIFI_IF_STA, ns_frame, (int)ns_length, false);
        record_tx(false, true, ns_result);

        vTaskDelay(pdMS_TO_TICKS(DATA_GAP_MS));
        ++echo_sequence;
        const size_t echo_length = awdl_build_echo_request(
            echo_frame, sizeof(echo_frame), self_mac, peer.mac, wifi_sequence++, awdl_sequence++,
            identifier, echo_sequence);
        const esp_err_t echo_result = echo_length == 0
            ? ESP_ERR_INVALID_SIZE
            : esp_wifi_80211_tx(WIFI_IF_STA, echo_frame, (int)echo_length, false);
        record_tx(false, false, echo_result);
        ++groups;
        portENTER_CRITICAL(&echo_lock);
        ++echo.counts.groups;
        portEXIT_CRITICAL(&echo_lock);

        ESP_LOGI(TAG, "AWDL-ECHO-TX group=%lu sched=%llu actual=%llu late=%llu "
                      "mif=%d(%s) ns=%d(%s) echo=%d(%s) id=0x%04x seq=%u "
                      "peer=%02x:%02x:%02x:%02x:%02x:%02x",
                 (unsigned long)groups, (unsigned long long)scheduled,
                 (unsigned long long)actual, (unsigned long long)(actual - scheduled),
                 (int)mif_length, esp_err_to_name(mif_result),
                 (int)ns_length, esp_err_to_name(ns_result),
                 (int)echo_length, esp_err_to_name(echo_result),
                 (unsigned)identifier, (unsigned)echo_sequence,
                 peer.mac[0], peer.mac[1], peer.mac[2], peer.mac[3], peer.mac[4], peer.mac[5]);
    }
    vTaskDelete(NULL);
}

esp_err_t awdl_echo_start(const awdl_echo_config_t *config, const uint8_t self_mac[6])
{
    if (!config || !self_mac || !mac_nonzero(self_mac) || config->channel == 0 ||
        config->channel > 14) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t target_mac[6] = {0};
    bool target_set = false;
    if (config->target_mac && config->target_mac[0] != '\0' &&
        strcmp(config->target_mac, "auto") != 0) {
        if (!parse_mac(config->target_mac, target_mac)) {
            return ESP_ERR_INVALID_ARG;
        }
        target_set = true;
    }
    uint16_t identifier = (uint16_t)(esp_random() & 0xffffu);
    if (identifier == 0) {
        identifier = 1;
    }
    portENTER_CRITICAL(&echo_lock);
    echo = (echo_context_t){0};
    echo.target_set = target_set;
    memcpy(echo.target_mac, target_mac, 6);
    memcpy(echo.self_mac, self_mac, 6);
    echo.channel = config->channel;
    echo.max_groups = config->max_groups;
    echo.echo_identifier = identifier;
#if CONFIG_BRIDGE_AIRDROP_ADVERTISE
    advert = (advert_state_t){0};
    airdrop_advert_service_id(self_mac, advert.service_id);
    awdl_link_local_from_mac(self_mac, advert.ipv6);
#endif
    echo.initialized = true;
    portEXIT_CRITICAL(&echo_lock);

#if CONFIG_BRIDGE_AIRDROP_ADVERTISE
    if (advert_mutex == NULL) {
        advert_mutex = xSemaphoreCreateMutex();
    }
    if (advert_mutex == NULL ||
        xTaskCreate(mdns_responder_task, "mdns_responder", 4096, NULL, 7, NULL) != pdPASS) {
        portENTER_CRITICAL(&echo_lock);
        echo.initialized = false;
        portEXIT_CRITICAL(&echo_lock);
        return ESP_ERR_NO_MEM;
    }
#endif
    if (xTaskCreate(echo_task, "awdl_echo", ECHO_TASK_STACK, NULL, ECHO_TASK_PRIORITY, NULL) != pdPASS) {
        portENTER_CRITICAL(&echo_lock);
        echo.initialized = false;
        portEXIT_CRITICAL(&echo_lock);
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "IPv6 echo probe started channel=%u target=%s groups=%lu id=0x%04x",
             (unsigned)config->channel, target_set ? config->target_mac : "auto",
             (unsigned long)config->max_groups, (unsigned)identifier);
#if CONFIG_BRIDGE_AIRDROP_ADVERTISE
    ESP_LOGI(TAG, "AirDrop advertiser active host=%s.local port=%u flags=%u service_id=%s",
             CONFIG_BRIDGE_AIRDROP_HOSTNAME, (unsigned)CONFIG_BRIDGE_AIRDROP_PORT,
             (unsigned)AIRDROP_ADVERT_FLAGS_ANONYMOUS, advert.service_id);
#endif
    return ESP_OK;
}

void awdl_echo_take_counts(awdl_echo_counts_t *counts)
{
    if (!counts) {
        return;
    }
    portENTER_CRITICAL(&echo_lock);
    *counts = echo.counts;
    echo.counts = (awdl_echo_counts_t){0};
    portEXIT_CRITICAL(&echo_lock);
}
