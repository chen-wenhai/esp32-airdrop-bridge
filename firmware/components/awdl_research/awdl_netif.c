#include "awdl_netif.h"
#include "awdl_echo.h"
#include "awdl_tcp_meta.h"
#include "awdl_txseq.h"

#include <stdlib.h>
#include <string.h>

#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_net_stack.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
#include "awdl_tls_trace.h"
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lwip/netif.h"
#include "lwip/priv/nd6_priv.h"
#include "lwip/tcpip.h"

static const char *TAG = "awdl_netif";

#if CONFIG_BRIDGE_AIRDROP_TX_AP_SYSTEM_SEQ
#define AWDL_RAW_TX_IFACE WIFI_IF_AP
#define AWDL_RAW_TX_SYS_SEQ true
#else
#define AWDL_RAW_TX_IFACE WIFI_IF_STA
#define AWDL_RAW_TX_SYS_SEQ false
#endif

#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_BATCH
#define AWDL_NETIF_TX_MODE_NAME "batch"
#elif CONFIG_BRIDGE_AIRDROP_NETIF_TX_IMMEDIATE
#define AWDL_NETIF_TX_MODE_NAME "immediate"
#elif CONFIG_BRIDGE_AIRDROP_NETIF_TX_GATED
#define AWDL_NETIF_TX_MODE_NAME "gated"
#else
#error "Select a BRIDGE_AIRDROP_NETIF_TX_* mode"
#endif

enum {
    NETIF_RX_QUEUE_DEPTH = 4,
    NETIF_TX_QUEUE_DEPTH = 10,
    NETIF_TX_MTU_BYTES = AWDL_NETIF_MTU + 14,
    NETIF_FRAME_BYTES = AWDL_NETIF_MAX_ETHERNET_BYTES,
    NETIF_RX_TASK_STACK = 4096,
    NETIF_RX_TASK_PRIORITY = 5,
#if !CONFIG_BRIDGE_AIRDROP_NETIF_TX_BATCH
    NETIF_TX_TASK_STACK = 4096,
    NETIF_TX_TASK_PRIORITY = 12,
#endif
};

typedef struct {
    uint16_t length;
    uint8_t bytes[NETIF_FRAME_BYTES];
} net_frame_t;

typedef struct {
    esp_netif_driver_base_t base;
} net_driver_t;

typedef struct {
    struct netif *netif;
    ip6_addr_t address;
    uint8_t mac[6];
    err_t result;
    bool created;
} neighbor_mapping_t;

static net_driver_t driver;
static esp_netif_t *awdl_netif;
static struct netif *lwip_netif;
static QueueHandle_t rx_queue;
static QueueHandle_t tx_queue;
static uint8_t own_mac[6];
static uint8_t own_ipv6[16];
static bool initialized;
static awdl_netif_stats_t stats;
#if !CONFIG_BRIDGE_AIRDROP_NETIF_TX_BATCH
static uint16_t net_wifi_sequence = 0x2000;
static uint16_t net_awdl_sequence = 0x4000;
#endif
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_GATED
static volatile uint32_t tx_window_until_ms;
#endif
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_SAME_WINDOW_POST_FLIGHT
static volatile uint64_t same_window_until_us;
#endif
static bool have_last_neighbor;
static uint8_t last_neighbor_ip[16];
static uint8_t last_neighbor_mac[6];
static int64_t last_neighbor_learn_us;

// Each of these belongs to exactly one serialized context: tx scratch to the
// lwIP tcpip thread, rx scratch to the RX task, radio scratch to echo_task.
static net_frame_t driver_tx_scratch;
static net_frame_t rx_task_scratch;
static net_frame_t promiscuous_rx_scratch;
static net_frame_t radio_tx_scratch;
static uint8_t radio_raw_scratch[AWDL_DATA_FRAME_MAX];

#if CONFIG_BRIDGE_AIRDROP_TX_DONE_RETRY
enum {
    NETIF_TX_RETRY_MAX = 7,
    NETIF_TX_RETRY_SLOTS = 64,
};
/* Owned by the Wi-Fi task (submit_frame in the lwIP tcpip task writes the
 * per-seq metadata; callback clears in-flight and may re-queue). */
static volatile uint16_t netif_retry_seq[NETIF_TX_RETRY_SLOTS];
static volatile uint8_t netif_retry_count[NETIF_TX_RETRY_SLOTS];
static volatile uint8_t netif_inflight_used[NETIF_TX_RETRY_SLOTS];
static net_frame_t netif_retry_scratch; /* only the TX-done callback touches */
#endif

#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_IMMEDIATE_AFTER_FLIGHT
static volatile bool fast_post_flight_active;
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_FINAL_FLIGHT_IMMEDIATE
static volatile bool final_flight_ccs_seen;
static volatile bool final_flight_finished_seen;
#endif
static uint16_t fast_wifi_sequence = 0x6000;
static uint16_t fast_awdl_sequence = 0x7000;
static uint8_t fast_radio_raw_scratch[AWDL_DATA_FRAME_MAX];
static bool fast_post_flight_transmit(const net_frame_t *frame, uint64_t trace_time_us);
#endif

static void add_neighbor_on_tcpip(void *argument)
{
    neighbor_mapping_t *mapping = argument;
    int selected = -1;
    for (int index = 0; index < LWIP_ND6_NUM_NEIGHBORS; ++index) {
        if (neighbor_cache[index].state != ND6_NO_ENTRY &&
            ip6_addr_eq(&neighbor_cache[index].next_hop_address, &mapping->address)) {
            selected = index;
            break;
        }
        if (selected < 0 && neighbor_cache[index].state == ND6_NO_ENTRY) {
            selected = index;
            mapping->created = true;
        }
    }
    if (selected < 0) {
        mapping->result = ERR_MEM;
        return;
    }
    struct nd6_neighbor_cache_entry *entry = &neighbor_cache[selected];
    if (entry->q != NULL) {
        mapping->result = ERR_INPROGRESS;
        return;
    }
    ip6_addr_copy(entry->next_hop_address, mapping->address);
    entry->netif = mapping->netif;
    memset(entry->lladdr, 0, sizeof(entry->lladdr));
    memcpy(entry->lladdr, mapping->mac, sizeof(mapping->mac));
    entry->isrouter = 0;
    entry->state = ND6_REACHABLE;
    entry->counter.reachable_time = reachable_time;
    mapping->result = ERR_OK;
}

static void learn_neighbor(const uint8_t source_ip[16], const uint8_t source_mac[6])
{
    neighbor_mapping_t mapping = {
        .netif = lwip_netif,
        .result = ERR_IF,
    };
    memcpy(&mapping.address, source_ip, sizeof(mapping.address));
    ip6_addr_assign_zone(&mapping.address, IP6_UNICAST, lwip_netif);
    memcpy(mapping.mac, source_mac, sizeof(mapping.mac));
    const err_t callback = tcpip_callback_wait(add_neighbor_on_tcpip, &mapping);
    if (callback == ERR_OK && mapping.result == ERR_OK) {
        if (mapping.created) {
            ++stats.neighbors_added;
        } else {
            ++stats.neighbors_refreshed;
        }
        ESP_LOGI(TAG, "AWDL-NEIGHBOR source=%02x%02x:%02x%02x:%02x%02x:%02x%02x:"
                      "%02x%02x:%02x%02x:%02x%02x:%02x%02x peer=%02x:%02x:%02x:%02x:%02x:%02x "
                      "created=%u",
                 source_ip[0], source_ip[1], source_ip[2], source_ip[3],
                 source_ip[4], source_ip[5], source_ip[6], source_ip[7],
                 source_ip[8], source_ip[9], source_ip[10], source_ip[11],
                 source_ip[12], source_ip[13], source_ip[14], source_ip[15],
                 source_mac[0], source_mac[1], source_mac[2], source_mac[3],
                 source_mac[4], source_mac[5], mapping.created ? 1u : 0u);
    } else {
        ++stats.neighbor_failed;
        ESP_LOGW(TAG, "AWDL-NEIGHBOR failed callback=%d result=%d", callback, mapping.result);
    }
}

static esp_err_t driver_transmit(void *handle, void *buffer, size_t length)
{
    (void)handle;
    if (!initialized || tx_queue == NULL || !buffer || length < 14 ||
        length > NETIF_TX_MTU_BYTES) {
        ++stats.tx_queue_dropped;
        return ESP_ERR_INVALID_SIZE;
    }
#if CONFIG_BRIDGE_AIRDROP_NETIF_RX_NDP_MTU
    /* esp_wifi_80211_tx refuses a raw DATA frame with a group destination.
     * lwIP now emits multicast NS/MLD when we feed it all IPv6; those are not
     * converted to AWDL ACTION frames here, so drop them locally instead of
     * handing the driver frames it will always reject. Unicast NA/TCP still
     * drains normally. Our own periodic NS/MIF/Echo cadence covers discovery. */
    if ((((const uint8_t *)buffer)[0] & 0x01) != 0) {
        ++stats.tx_multicast_dropped;
        return ESP_OK;
    }
#endif
    driver_tx_scratch.length = (uint16_t)length;
    memcpy(driver_tx_scratch.bytes, buffer, length);
#if CONFIG_BRIDGE_AIRDROP_HANDSHAKE_TRACE
    {
        awdl_tcp_meta_t diag_meta;
        if (awdl_tcp_parse_frame((const uint8_t *)buffer, length, &diag_meta) &&
            (diag_meta.src_port == CONFIG_BRIDGE_AIRDROP_PORT ||
             diag_meta.dst_port == CONFIG_BRIDGE_AIRDROP_PORT)) {
            ESP_LOGI(TAG, "AWDL-DIAG-TX-ENQ now_us=%lld flags=0x%02x hs=0x%02x "
                          "sport=%u dport=%u seq=%lu payload=%u len=%u q=%u",
                     (long long)esp_timer_get_time(), (unsigned)diag_meta.flags,
                     (unsigned)diag_meta.handshake_type, (unsigned)diag_meta.src_port,
                     (unsigned)diag_meta.dst_port, (unsigned long)diag_meta.seq,
                     (unsigned)diag_meta.tcp_payload_length, (unsigned)length,
                     (unsigned)uxQueueMessagesWaiting(tx_queue));
        }
    }
#endif
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE || CONFIG_BRIDGE_AIRDROP_NETIF_TX_IMMEDIATE_AFTER_FLIGHT
    const uint64_t trace_time_us = (uint64_t)esp_timer_get_time();
#endif
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_IMMEDIATE_AFTER_FLIGHT
    if (fast_post_flight_active &&
        fast_post_flight_transmit(&driver_tx_scratch, trace_time_us)) {
        ++stats.tx_enqueued;
        return ESP_OK;
    }
#endif
    if (xQueueSend(tx_queue, &driver_tx_scratch, 0) != pdTRUE) {
        ++stats.tx_queue_dropped;
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
        awdl_tls_trace_observe_tx_enqueue((const uint8_t *)buffer, length, trace_time_us,
                                          CONFIG_BRIDGE_AIRDROP_PORT, -1);
#endif
        return ESP_ERR_NO_MEM;
    }
    ++stats.tx_enqueued;
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_BATCH
    awdl_echo_notify_tx_ready();
#endif
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
    awdl_tls_trace_observe_tx_enqueue((const uint8_t *)buffer, length, trace_time_us,
                                      CONFIG_BRIDGE_AIRDROP_PORT,
                                      (int)uxQueueMessagesWaiting(tx_queue));
#endif
    return ESP_OK;
}

static void driver_free_rx(void *handle, void *buffer)
{
    (void)handle;
    free(buffer);
}

static esp_err_t driver_post_attach(esp_netif_t *netif, esp_netif_iodriver_handle handle)
{
    net_driver_t *attached = handle;
    attached->base.netif = netif;
    esp_netif_action_start(netif, NULL, 0, NULL);
    esp_netif_action_connected(netif, NULL, 0, NULL);
    return ESP_OK;
}

static void rx_task(void *argument)
{
    (void)argument;
    for (;;) {
        if (xQueueReceive(rx_queue, &rx_task_scratch, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (rx_task_scratch.length < 14 + 40) {
            ++stats.rx_inject_failed;
            continue;
        }
        const uint8_t *ipv6 = rx_task_scratch.bytes + 14;
        const uint8_t *source_ip = ipv6 + 8;
        const uint8_t *source_mac = rx_task_scratch.bytes + 6;
#if CONFIG_BRIDGE_AIRDROP_NETIF_RX_NDP_MTU
        if (source_ip[0] == 0xfe && source_ip[1] == 0x80) {
            const int64_t now = esp_timer_get_time();
            const bool changed = !have_last_neighbor ||
                                 memcmp(source_ip, last_neighbor_ip, 16) != 0 ||
                                 memcmp(source_mac, last_neighbor_mac, 6) != 0;
            /* ESP32Drop seed_refresh(): keep the tiny lwIP ND6 table fresh
             * while the peer is active; refresh at most every 500 ms. */
            if (changed || now - last_neighbor_learn_us >= 500000) {
                learn_neighbor(source_ip, source_mac);
                memcpy(last_neighbor_ip, source_ip, 16);
                memcpy(last_neighbor_mac, source_mac, 6);
                last_neighbor_learn_us = now;
                have_last_neighbor = true;
            }
        }
#else
        if (!have_last_neighbor || memcmp(source_ip, last_neighbor_ip, 16) != 0 ||
            memcmp(source_mac, last_neighbor_mac, 6) != 0) {
            learn_neighbor(source_ip, source_mac);
            memcpy(last_neighbor_ip, source_ip, 16);
            memcpy(last_neighbor_mac, source_mac, 6);
            have_last_neighbor = true;
        }
#endif
        uint8_t *owned = malloc(rx_task_scratch.length);
        if (!owned) {
            ++stats.rx_inject_failed;
            continue;
        }
        memcpy(owned, rx_task_scratch.bytes, rx_task_scratch.length);
        const esp_err_t result = esp_netif_receive(awdl_netif, owned, rx_task_scratch.length, NULL);
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
        awdl_tls_trace_record_injected(rx_task_scratch.bytes + 14,
                                       (size_t)rx_task_scratch.length - 14,
                                       (uint64_t)esp_timer_get_time(),
                                       CONFIG_BRIDGE_AIRDROP_PORT, (int)result);
#endif
        if (result == ESP_OK) {
            ++stats.rx_injected;
        } else {
            ++stats.rx_inject_failed;
        }
    }
}

static size_t build_wireless_frame(uint8_t *raw, size_t capacity, const uint8_t self_mac[6],
                                   const net_frame_t *frame, uint16_t *wifi_sequence,
                                   uint16_t *awdl_sequence)
{
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
    // Diagnostic control: all senders draw from one lock-protected sequence
    // space. Legacy per-task/per-path counters are intentionally not advanced.
    uint16_t wifi = 0;
    uint16_t awdl = 0;
    awdl_txseq_next_pair(&wifi, &awdl);
    (void)wifi_sequence;
    (void)awdl_sequence;
    const size_t raw_length = awdl_build_data_from_ethernet(
        raw, capacity, self_mac, wifi, awdl, frame->bytes, frame->length);
#else
    const size_t raw_length = awdl_build_data_from_ethernet(
        raw, capacity, self_mac, *wifi_sequence, *awdl_sequence,
        frame->bytes, frame->length);
#endif
    if (raw_length == 0) {
        return 0;
    }
#if !CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
    ++(*wifi_sequence);
    ++(*awdl_sequence);
#endif
    return raw_length;
}

static bool submit_frame(const net_frame_t *frame, const uint8_t self_mac[6],
                         uint16_t *wifi_sequence, uint16_t *awdl_sequence)
{
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
    awdl_txseq_lock();
#endif
    const size_t raw_length = build_wireless_frame(
        radio_raw_scratch, sizeof(radio_raw_scratch), self_mac, frame,
        wifi_sequence, awdl_sequence);
    if (raw_length == 0) {
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
        awdl_txseq_unlock();
#endif
        ++stats.tx_build_failed;
        return false;
    }
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
    awdl_tls_trace_tcp_t trace_tcp;
    const bool trace_tcp_ok = awdl_tls_trace_parse_ethernet(frame->bytes, frame->length,
                                                            &trace_tcp);
    if (trace_tcp_ok) {
        awdl_tls_trace_record_tx_radio(AWDL_TLS_TRACE_TX_RADIO_PRE, &trace_tcp,
                                       (uint64_t)esp_timer_get_time(), 0,
                                       CONFIG_BRIDGE_AIRDROP_PORT);
    }
#endif
#if CONFIG_BRIDGE_AIRDROP_TX_DONE_RETRY
    const uint16_t awdl_seq = (uint16_t)(radio_raw_scratch[34] |
                                         ((uint16_t)radio_raw_scratch[35] << 8));
    const uint8_t retry_slot = (uint8_t)(awdl_seq & (NETIF_TX_RETRY_SLOTS - 1));
    netif_retry_seq[retry_slot] = awdl_seq;
    netif_retry_count[retry_slot] = 0;
    netif_inflight_used[retry_slot] = 1;
#endif
    const int64_t diag_tx_start_us = (int64_t)esp_timer_get_time();
    const esp_err_t result = esp_wifi_80211_tx(AWDL_RAW_TX_IFACE, radio_raw_scratch,
                                               (int)raw_length, AWDL_RAW_TX_SYS_SEQ);
#if CONFIG_BRIDGE_AIRDROP_HANDSHAKE_TRACE
    {
        awdl_tcp_meta_t diag_meta;
        if (awdl_tcp_parse_frame(frame->bytes, frame->length, &diag_meta) &&
            (diag_meta.src_port == CONFIG_BRIDGE_AIRDROP_PORT ||
             diag_meta.dst_port == CONFIG_BRIDGE_AIRDROP_PORT)) {
            ESP_LOGI(TAG, "AWDL-DIAG-TX-RADIO submit_us=%lld done_us=%lld flags=0x%02x "
                          "hs=0x%02x sport=%u dport=%u seq=%lu payload=%u len=%u result=%s",
                     (long long)diag_tx_start_us, (long long)esp_timer_get_time(),
                     (unsigned)diag_meta.flags, (unsigned)diag_meta.handshake_type,
                     (unsigned)diag_meta.src_port, (unsigned)diag_meta.dst_port,
                     (unsigned long)diag_meta.seq,
                     (unsigned)diag_meta.tcp_payload_length, (unsigned)frame->length,
                     esp_err_to_name(result));
        }
    }
#else
    (void)diag_tx_start_us;
#endif
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
    if (trace_tcp_ok) {
        awdl_tls_trace_record_tx_radio(AWDL_TLS_TRACE_TX_RADIO_POST, &trace_tcp,
                                       (uint64_t)esp_timer_get_time(), (int)result,
                                       CONFIG_BRIDGE_AIRDROP_PORT);
    }
#endif
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
    awdl_txseq_unlock();
#endif
    if (result == ESP_OK) {
        ++stats.tx_radio_ok;
    } else {
        ++stats.tx_radio_failed;
#if CONFIG_BRIDGE_AIRDROP_TX_DONE_RETRY
        netif_inflight_used[retry_slot] = 0;
#endif
    }
#if !CONFIG_BRIDGE_AIRDROP_QUIET_FRAME_LOGS
    const uint8_t *ip = frame->bytes + 14;
    const uint8_t next = frame->length >= 54 ? ip[6] : 0;
    unsigned source_port = 0;
    unsigned destination_port = 0;
    uint8_t flags = 0;
    if (next == 6 && frame->length >= 14 + 40 + 14) {
        source_port = (unsigned)((frame->bytes[54] << 8) | frame->bytes[55]);
        destination_port = (unsigned)((frame->bytes[56] << 8) | frame->bytes[57]);
        flags = frame->bytes[67];
    }
    ESP_LOGI(TAG, "AWDL-NETIF-TX eth=%u raw=%u next=%u tcp_src=%u tcp_dst=%u flags=0x%02x "
                  "driver=%s ok=%lu failed=%lu",
             (unsigned)frame->length, (unsigned)raw_length, (unsigned)next,
             source_port, destination_port, (unsigned)flags, esp_err_to_name(result),
             (unsigned long)stats.tx_radio_ok, (unsigned long)stats.tx_radio_failed);
#endif
    return true;
}

#if CONFIG_BRIDGE_AIRDROP_TX_DONE_RETRY
/* ESP32Drop raw_tx_done_cb(), adapted to our Ethernet-frame TX queue:
 * successful completions just clear the in-flight mark. A failed unicast
 * IPv6/TCP netif frame is converted back from the raw 802.11 shape (dest at
 * +4, source at +10, IPv6 at +40) to an Ethernet frame and put at the HEAD of
 * the window-gated queue, up to 7 retries per AWDL sequence. Immediate
 * mDNS/Echo frames also use the AWDL data shape but were never marked
 * in-flight here, so their completions are ignored. */
static void awdl_netif_tx_done_cb(const esp_80211_tx_info_t *ti)
{
    if (!ti || !ti->data) {
        return;
    }
    const uint8_t *f = ti->data;
    const bool ok = (ti->tx_status == WIFI_SEND_SUCCESS);
    if ((f[0] & 0x0c) != 0x08) {
        return; /* action frames (MIF/NS) are not retried */
    }
    if (f[32] != 0x03 || f[33] != 0x04 || (f[40] >> 4) != 6) {
        return;
    }
    const uint16_t seq = (uint16_t)f[34] | ((uint16_t)f[35] << 8);
    const uint8_t slot = (uint8_t)(seq & (NETIF_TX_RETRY_SLOTS - 1));
    if (!netif_inflight_used[slot] || netif_retry_seq[slot] != seq) {
        return;
    }
    netif_inflight_used[slot] = 0;
    if (ok) {
        ++stats.tx_done_ok;
        return;
    }
    ++stats.tx_done_failed;
    if (netif_retry_count[slot] >= NETIF_TX_RETRY_MAX) {
        ++stats.tx_retry_exhausted;
        return;
    }
    const uint16_t iplen = ((uint16_t)f[44] << 8) | (uint16_t)f[45];
    const size_t ethernet_length = 14u + (size_t)iplen;
    if (iplen < 40u || ethernet_length > NETIF_FRAME_BYTES) {
        ++stats.tx_retry_dropped;
        return;
    }
    netif_retry_scratch.length = (uint16_t)ethernet_length;
    memcpy(netif_retry_scratch.bytes, f + 4, 6);
    memcpy(netif_retry_scratch.bytes + 6, f + 10, 6);
    netif_retry_scratch.bytes[12] = 0x86;
    netif_retry_scratch.bytes[13] = 0xdd;
    memcpy(netif_retry_scratch.bytes + 14, f + 40, iplen);
    ++netif_retry_count[slot];
    if (xQueueSendToFront(tx_queue, &netif_retry_scratch, 0) == pdTRUE) {
        ++stats.tx_retry_queued;
        awdl_echo_notify_tx_ready();
    } else {
        ++stats.tx_retry_dropped;
    }
}
#endif

#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_BATCH
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_SPLIT_FLIGHT
enum {
    FLIGHT_SEEN_SLOTS = 32,
};

typedef struct {
    uint16_t dst_port;
    uint32_t seq;
    uint8_t handshake_type;
    bool valid;
} flight_seen_t;

static flight_seen_t flight_seen[FLIGHT_SEEN_SLOTS];
static unsigned flight_seen_next;
static uint64_t flight_hold_until_us;

static bool flight_seen_before(uint16_t dst_port, uint32_t seq, uint8_t handshake_type)
{
    for (size_t i = 0; i < FLIGHT_SEEN_SLOTS; ++i) {
        if (flight_seen[i].valid && flight_seen[i].dst_port == dst_port &&
            flight_seen[i].seq == seq && flight_seen[i].handshake_type == handshake_type) {
            return true;
        }
    }
    return false;
}

static void flight_mark_seen(uint16_t dst_port, uint32_t seq, uint8_t handshake_type)
{
    flight_seen[flight_seen_next].dst_port = dst_port;
    flight_seen[flight_seen_next].seq = seq;
    flight_seen[flight_seen_next].handshake_type = handshake_type;
    flight_seen[flight_seen_next].valid = true;
    flight_seen_next = (flight_seen_next + 1) % FLIGHT_SEEN_SLOTS;
}

#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_IMMEDIATE_AFTER_FLIGHT
static bool fast_post_flight_transmit(const net_frame_t *frame, uint64_t trace_time_us)
{
    awdl_tcp_meta_t info = {0};
    if (!awdl_tcp_parse_frame(frame->bytes, frame->length, &info) ||
        info.src_port != CONFIG_BRIDGE_AIRDROP_PORT) {
        return false;
    }
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_FINAL_FLIGHT_IMMEDIATE
    const awdl_post_flight_record_t final_record =
        awdl_tcp_classify_post_flight(&info, final_flight_ccs_seen,
                                      final_flight_finished_seen);
    const bool immediate_final = final_record != AWDL_POST_FLIGHT_NONE;
    const bool encrypted_finished_candidate =
        final_record == AWDL_POST_FLIGHT_FINISHED;
    const bool final_outside_window = trace_time_us >= same_window_until_us;
#else
    const bool encrypted_finished_candidate = false;
#endif
    // SYN/SYN-ACK and the unencrypted server flight stay on the synchronized
    // BATCH path. Everything after the initial SKE/SHD is eligible.
    if ((info.flags & 0x02) != 0 ||
        (awdl_tcp_is_server_flight_handshake(info.handshake_type) &&
         !encrypted_finished_candidate)) {
        return false;
    }
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_SAME_WINDOW_POST_FLIGHT
    // The usable peer window may already be over while crypto is still
    // computing. In that case return false so driver_transmit puts the frame
    // on the normal BATCH queue for the next synchronized window.
    if (
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_FINAL_FLIGHT_IMMEDIATE
        !immediate_final &&
#endif
        trace_time_us >= same_window_until_us) {
        return false;
    }
#endif
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
    awdl_txseq_lock();
#endif
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_SAME_WINDOW_POST_FLIGHT
    if (
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_FINAL_FLIGHT_IMMEDIATE
        !immediate_final &&
#endif
        (uint64_t)esp_timer_get_time() >= same_window_until_us) {
        awdl_txseq_unlock();
        return false;
    }
#endif
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
    awdl_tls_trace_observe_tx_enqueue(frame->bytes, frame->length, trace_time_us,
                                      CONFIG_BRIDGE_AIRDROP_PORT, 0);
#else
    (void)trace_time_us;
#endif
    const size_t raw_length = build_wireless_frame(
        fast_radio_raw_scratch, sizeof(fast_radio_raw_scratch), own_mac, frame,
        &fast_wifi_sequence, &fast_awdl_sequence);
    if (raw_length == 0) {
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
        awdl_txseq_unlock();
#endif
        ++stats.tx_build_failed;
        return true;
    }
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
    awdl_tls_trace_tcp_t trace_tcp;
    const bool trace_tcp_ok = awdl_tls_trace_parse_ethernet(frame->bytes, frame->length,
                                                            &trace_tcp);
    if (trace_tcp_ok) {
        awdl_tls_trace_record_tx_radio(AWDL_TLS_TRACE_TX_RADIO_PRE, &trace_tcp,
                                       (uint64_t)esp_timer_get_time(), 0,
                                       CONFIG_BRIDGE_AIRDROP_PORT);
    }
#endif
    const esp_err_t result = esp_wifi_80211_tx(AWDL_RAW_TX_IFACE, fast_radio_raw_scratch,
                                               (int)raw_length, AWDL_RAW_TX_SYS_SEQ);
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
    if (trace_tcp_ok) {
        awdl_tls_trace_record_tx_radio(AWDL_TLS_TRACE_TX_RADIO_POST, &trace_tcp,
                                       (uint64_t)esp_timer_get_time(), (int)result,
                                       CONFIG_BRIDGE_AIRDROP_PORT);
    }
#endif
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
    awdl_txseq_unlock();
#endif
    if (result == ESP_OK) {
        ++stats.tx_radio_ok;
    } else {
        ++stats.tx_radio_failed;
    }
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_FINAL_FLIGHT_IMMEDIATE
    if (result == ESP_OK && final_record == AWDL_POST_FLIGHT_CCS) {
        final_flight_ccs_seen = true;
    } else if (result == ESP_OK && final_record == AWDL_POST_FLIGHT_FINISHED) {
        final_flight_finished_seen = true;
        // Emit only after Finished has been submitted: a log between CCS and
        // Finished could itself consume several milliseconds of the window.
        ESP_LOGI(TAG, "AWDL-NETIF-FINAL-TX eth=%u raw=%u tcp_dst=%u outside_window=%u seq=%u",
                 (unsigned)frame->length, (unsigned)raw_length,
                 (unsigned)info.dst_port, final_outside_window ? 1u : 0u,
                 (unsigned)info.seq);
    }
#endif
#if !CONFIG_BRIDGE_AIRDROP_QUIET_FRAME_LOGS
    ESP_LOGI(TAG, "AWDL-NETIF-TX-FAST eth=%u raw=%u tcp_src=%u tcp_dst=%u flags=0x%02x "
                  "driver=%s ok=%lu failed=%lu",
             (unsigned)frame->length, (unsigned)raw_length, (unsigned)info.src_port,
             (unsigned)info.dst_port, (unsigned)info.flags, esp_err_to_name(result),
             (unsigned long)stats.tx_radio_ok, (unsigned long)stats.tx_radio_failed);
#endif
    return true;
}
#endif
#endif

#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_SAME_WINDOW_POST_FLIGHT
void awdl_netif_set_window_until_us(uint64_t until_us)
{
    same_window_until_us = until_us;
}
#endif

size_t awdl_netif_flush_tx(const uint8_t self_mac[6], uint16_t *wifi_sequence,
                           uint16_t *awdl_sequence, size_t maximum_frames)
{
    if (!initialized || !self_mac || !wifi_sequence || !awdl_sequence) {
        return 0;
    }
    if (maximum_frames == 0 || maximum_frames > NETIF_TX_QUEUE_DEPTH) {
        maximum_frames = NETIF_TX_QUEUE_DEPTH;
    }
    size_t flushed = 0;
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_SPLIT_FLIGHT
    // P0 single-variable experiment: keep the unencrypted server handshake
    // flight to at most two frames per synchronized window. ServerHello and
    // Certificate go first; ServerKeyExchange/ServerHelloDone stay queued for
    // the next window instead of being bundled with the first flight.
    unsigned handshake_frames = 0;
    while (flushed < maximum_frames &&
           xQueuePeek(tx_queue, &radio_tx_scratch, 0) == pdTRUE) {
        const uint64_t now_us = (uint64_t)esp_timer_get_time();
        awdl_tcp_meta_t info = {0};
        const bool parsed = awdl_tcp_parse_frame(radio_tx_scratch.bytes,
                                                 radio_tx_scratch.length, &info);
        const bool server_flight =
            parsed && awdl_tcp_is_server_flight_handshake(info.handshake_type);
        const bool retransmission =
            server_flight &&
            flight_seen_before(info.dst_port, info.seq, info.handshake_type);
        // A second "window" can be computed a few milliseconds later when a
        // fresh peer MIF shifts the local clock reference inside the same
        // physical channel slot. Hold the remainder of the flight for at
        // least half an AWDL cycle so it really goes out in a later window.
        if (server_flight && now_us < flight_hold_until_us) {
            break;
        }
        if (server_flight && !retransmission && handshake_frames >= 2) {
            flight_hold_until_us = now_us + 500000;
            break;
        }
        if (xQueueReceive(tx_queue, &radio_tx_scratch, 0) != pdTRUE) {
            break;
        }
        if (server_flight && !retransmission) {
            flight_mark_seen(info.dst_port, info.seq, info.handshake_type);
            ++handshake_frames;
        }
        if (!submit_frame(&radio_tx_scratch, self_mac, wifi_sequence, awdl_sequence)) {
            ++flushed;
            continue;
        }
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_IMMEDIATE_AFTER_FLIGHT
        if (server_flight && !retransmission) {
            if (info.handshake_type == 0x02) {
                fast_post_flight_active = false;
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_FINAL_FLIGHT_IMMEDIATE
                final_flight_ccs_seen = false;
                final_flight_finished_seen = false;
#endif
            } else if (info.handshake_type == 0x0c || info.handshake_type == 0x0e) {
                fast_post_flight_active = true;
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_FINAL_FLIGHT_IMMEDIATE
                final_flight_ccs_seen = false;
                final_flight_finished_seen = false;
#endif
            }
        }
#endif
        ++flushed;
    }
#else
    while (flushed < maximum_frames &&
           xQueueReceive(tx_queue, &radio_tx_scratch, 0) == pdTRUE) {
        if (!submit_frame(&radio_tx_scratch, self_mac, wifi_sequence, awdl_sequence)) {
            ++flushed;
            continue;
        }
        ++flushed;
    }
#endif
    return flushed;
}
#else
static void transmit_one_frame(const net_frame_t *frame)
{
    (void)submit_frame(frame, own_mac, &net_wifi_sequence, &net_awdl_sequence);
}
#endif

#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_IMMEDIATE
static void tx_task(void *argument)
{
    (void)argument;
    for (;;) {
        if (xQueueReceive(tx_queue, &radio_tx_scratch, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        transmit_one_frame(&radio_tx_scratch);
        for (unsigned i = 0; i < NETIF_TX_QUEUE_DEPTH; ++i) {
            if (xQueueReceive(tx_queue, &radio_tx_scratch, 0) != pdTRUE) {
                break;
            }
            transmit_one_frame(&radio_tx_scratch);
        }
    }
}
#elif CONFIG_BRIDGE_AIRDROP_NETIF_TX_GATED
void awdl_netif_open_window(uint32_t duration_ms)
{
    if (!initialized || duration_ms == 0) {
        return;
    }
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    const uint32_t until_ms = now_ms + duration_ms;
    if ((int32_t)(until_ms - tx_window_until_ms) > 0) {
        tx_window_until_ms = until_ms;
    }
}

static void tx_task(void *argument)
{
    (void)argument;
    for (;;) {
        const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
        if ((int32_t)(now_ms - tx_window_until_ms) >= 0) {
            vTaskDelay(1);
            continue;
        }
        if (xQueueReceive(tx_queue, &radio_tx_scratch, pdMS_TO_TICKS(2)) == pdTRUE) {
            transmit_one_frame(&radio_tx_scratch);
        }
    }
}
#endif

/* Run on the lwIP tcpip thread via esp_netif_tcpip_exec(): touching struct
 * netif fields directly from the application task trips the thread-safety
 * assert in some IDF configurations. IPv6 TCP reads mtu6, so both must move. */
static esp_err_t awdl_netif_set_mtu_cb(void *ctx)
{
    if (!lwip_netif) {
        return ESP_ERR_INVALID_STATE;
    }
    const uint16_t mtu = (uint16_t)(uintptr_t)ctx;
    lwip_netif->mtu = mtu;
#if LWIP_IPV6
    lwip_netif->mtu6 = mtu;
#endif
    return ESP_OK;
}

esp_err_t awdl_netif_start(const uint8_t self_mac[6])
{
    if (initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!self_mac) {
        return ESP_ERR_INVALID_ARG;
    }
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_BATCH && CONFIG_BRIDGE_AIRDROP_NETIF_TX_SPLIT_FLIGHT
    memset(flight_seen, 0, sizeof(flight_seen));
    flight_seen_next = 0;
    flight_hold_until_us = 0;
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_IMMEDIATE_AFTER_FLIGHT
    fast_post_flight_active = false;
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_FINAL_FLIGHT_IMMEDIATE
    final_flight_ccs_seen = false;
    final_flight_finished_seen = false;
#endif
    fast_wifi_sequence = 0x6000;
    fast_awdl_sequence = 0x7000;
#endif
#endif
    memcpy(own_mac, self_mac, sizeof(own_mac));
    awdl_link_local_from_mac(self_mac, own_ipv6);
    rx_queue = xQueueCreate(NETIF_RX_QUEUE_DEPTH, sizeof(net_frame_t));
    tx_queue = xQueueCreate(NETIF_TX_QUEUE_DEPTH, sizeof(net_frame_t));
    if (!rx_queue || !tx_queue) {
        ESP_LOGE(TAG, "queue allocation failed rx=%p tx=%p", (void *)rx_queue, (void *)tx_queue);
        return ESP_ERR_NO_MEM;
    }
#if CONFIG_BRIDGE_AIRDROP_TX_DONE_RETRY
    memset((void *)netif_retry_seq, 0, sizeof(netif_retry_seq));
    memset((void *)netif_retry_count, 0, sizeof(netif_retry_count));
    memset((void *)netif_inflight_used, 0, sizeof(netif_inflight_used));
    const esp_err_t tx_cb_result = esp_wifi_register_80211_tx_cb(awdl_netif_tx_done_cb);
    if (tx_cb_result != ESP_OK) {
        ESP_LOGE(TAG, "register raw TX-done callback failed: %s", esp_err_to_name(tx_cb_result));
        return tx_cb_result;
    }
    ESP_LOGI(TAG, "AWDL-TX-DONE-RETRY ready=1 max_retries=%u slots=%u",
             (unsigned)NETIF_TX_RETRY_MAX, (unsigned)NETIF_TX_RETRY_SLOTS);
#endif

    driver.base.post_attach = driver_post_attach;
    esp_netif_inherent_config_t base_config = {
        .flags = ESP_NETIF_FLAG_AUTOUP,
        .if_key = "AWDL_BRG",
        .if_desc = "awdl-bridge",
        .route_prio = 5,
    };
    memcpy(base_config.mac, self_mac, sizeof(base_config.mac));
    const esp_netif_driver_ifconfig_t driver_config = {
        .handle = &driver,
        .transmit = driver_transmit,
        .driver_free_rx_buffer = driver_free_rx,
    };
    const esp_netif_config_t config = {
        .base = &base_config,
        .driver = &driver_config,
        .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH,
    };
    awdl_netif = esp_netif_new(&config);
    if (!awdl_netif) {
        ESP_LOGE(TAG, "esp_netif_new failed");
        return ESP_FAIL;
    }
    esp_err_t result = esp_netif_attach(awdl_netif, &driver);
    if (result == ESP_OK) {
        result = esp_netif_set_mac(awdl_netif, own_mac);
    }
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "AWDL netif attach/set_mac failed: %s", esp_err_to_name(result));
        return result;
    }
    lwip_netif = esp_netif_get_netif_impl(awdl_netif);
    if (!lwip_netif) {
        ESP_LOGE(TAG, "esp_netif_get_netif_impl returned NULL");
        return ESP_FAIL;
    }
    result = esp_netif_tcpip_exec(awdl_netif_set_mtu_cb,
                                 (void *)(uintptr_t)AWDL_NETIF_MTU);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "AWDL netif MTU set failed: %s", esp_err_to_name(result));
        return result;
    }
    result = esp_netif_create_ip6_linklocal(awdl_netif);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "link-local address creation failed: %s", esp_err_to_name(result));
        return result;
    }
    if (xTaskCreate(rx_task, "awdl_netif_rx", NETIF_RX_TASK_STACK, NULL,
                    NETIF_RX_TASK_PRIORITY, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
#if !CONFIG_BRIDGE_AIRDROP_NETIF_TX_BATCH
    if (xTaskCreate(tx_task, "awdl_netif_tx", NETIF_TX_TASK_STACK, NULL,
                    NETIF_TX_TASK_PRIORITY, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
#endif
    initialized = true;
    ESP_LOGI(TAG, "AWDL-NETIF-TX-MODE mode=%s", AWDL_NETIF_TX_MODE_NAME);
    ESP_LOGI(TAG, "AWDL esp-netif ready mtu=%u own=%02x:%02x:%02x:%02x:%02x:%02x "
                  "ipv6=%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x "
                  "rx_queue=%u tx_queue=%u",
             (unsigned)AWDL_NETIF_MTU, own_mac[0], own_mac[1], own_mac[2], own_mac[3],
             own_mac[4], own_mac[5], own_ipv6[0], own_ipv6[1], own_ipv6[2], own_ipv6[3],
             own_ipv6[4], own_ipv6[5], own_ipv6[6], own_ipv6[7], own_ipv6[8], own_ipv6[9],
             own_ipv6[10], own_ipv6[11], own_ipv6[12], own_ipv6[13], own_ipv6[14],
             own_ipv6[15], (unsigned)NETIF_RX_QUEUE_DEPTH, (unsigned)NETIF_TX_QUEUE_DEPTH);
    return ESP_OK;
}

bool awdl_netif_is_started(void)
{
    return initialized;
}

int awdl_netif_get_index(void)
{
    if (!initialized || !awdl_netif) {
        return -1;
    }
    return esp_netif_get_netif_impl_index(awdl_netif);
}

bool awdl_netif_local_ipv6(uint8_t address[16])
{
    if (!initialized || !address) {
        return false;
    }
    memcpy(address, own_ipv6, 16);
    return true;
}

bool awdl_netif_link_ready(void)
{
    return initialized && lwip_netif != NULL && netif_is_up(lwip_netif) &&
           netif_is_link_up(lwip_netif);
}

int awdl_netif_ip6_state(void)
{
    if (!initialized || !lwip_netif) {
        return -1;
    }
    return (int)netif_ip6_addr_state(lwip_netif, 0);
}

void awdl_netif_learn_neighbor(const uint8_t ipv6[16], const uint8_t mac[6])
{
    if (!initialized || !ipv6 || !mac || ipv6[0] != 0xfe || ipv6[1] != 0x80) {
        return;
    }
    learn_neighbor(ipv6, mac);
}

void awdl_netif_receive(const awdl_data_t *data)
{
    if (!initialized || !data || data->ethertype != 0x86dd || !data->payload ||
        data->payload_length < 40 || (data->payload[0] >> 4) != 6) {
        ++stats.rx_filtered;
        return;
    }
#if CONFIG_BRIDGE_AIRDROP_NETIF_RX_NDP_MTU
    /* ESP32Drop handle_data(): feed every IPv6 frame for us OR for the
     * solicited-node/all-nodes multicast groups lwIP needs for NDP/MLD.
     * Next-header is deliberately unrestricted (ICMPv6, UDP, TCP...). The
     * application-layer mDNS tap still sees the original frame separately in
     * awdl_echo_observe_rx; generic ff02::fb multicast is not injected here. */
    const bool for_us = memcmp(data->destination, own_mac, 6) == 0;
    const bool sol_node = data->destination[0] == 0x33 &&
                          data->destination[1] == 0x33 &&
                          data->destination[2] == 0xff &&
                          data->destination[3] == own_mac[3] &&
                          data->destination[4] == own_mac[4] &&
                          data->destination[5] == own_mac[5];
    const bool all_nodes = data->destination[0] == 0x33 &&
                           data->destination[1] == 0x33 &&
                           data->destination[2] == 0x00 &&
                           data->destination[3] == 0x00 &&
                           data->destination[4] == 0x00 &&
                           data->destination[5] == 0x01;
    if (!for_us && !sol_node && !all_nodes) {
        ++stats.rx_filtered;
        return;
    }
#else
    // Legacy path: only IPv6/TCP addressed to our derived link-local address.
    if (data->payload[6] != 6 || memcmp(data->payload + 24, own_ipv6, 16) != 0 ||
        memcmp(data->destination, own_mac, 6) != 0) {
        ++stats.rx_filtered;
        return;
    }
#endif
    size_t ethernet_length = 0;
    if (!awdl_data_to_ethernet(data, promiscuous_rx_scratch.bytes,
                               sizeof(promiscuous_rx_scratch.bytes), &ethernet_length) ||
        ethernet_length > 0xffffu) {
        ++stats.rx_queue_dropped;
        return;
    }
    promiscuous_rx_scratch.length = (uint16_t)ethernet_length;
    if (xQueueSend(rx_queue, &promiscuous_rx_scratch, 0) != pdTRUE) {
        ++stats.rx_queue_dropped;
        return;
    }
}

awdl_netif_stats_t awdl_netif_stats(void)
{
    return stats;
}
