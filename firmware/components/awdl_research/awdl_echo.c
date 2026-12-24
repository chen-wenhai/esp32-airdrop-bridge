#include "awdl_echo.h"
#if CONFIG_BRIDGE_AIRDROP_CADENCE_V2
#include "awdl_cadence.h"
#endif

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "sdkconfig.h"
#include "awdl_data.h"
#include "awdl_link.h"
#include "awdl_txseq.h"
#if CONFIG_BRIDGE_AIRDROP_ADVERTISE
#include "airdrop_advert.h"
#if CONFIG_BRIDGE_AIRDROP_MDNS_EXTENDED_RECORDS
#include "airdrop_advert_ext.h"
#endif
#endif
#if CONFIG_BRIDGE_AIRDROP_NETIF
#include "awdl_netif.h"
#endif
#if CONFIG_BRIDGE_AIRDROP_SENDER
// Implemented by the airdrop_protocol component's Sender lab task. Declared
// locally to keep the component dependency one-way (airdrop_protocol already
// depends on awdl_research for mDNS/message definitions).
void airdrop_sender_observe_mdns(const airdrop_mdns_message_t *message);
bool airdrop_sender_next_query(airdrop_mdns_query_request_t *request);
#endif
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
#include "awdl_tls_trace.h"
#endif
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "awdl_echo";

#if CONFIG_BRIDGE_AIRDROP_TX_AP_SYSTEM_SEQ
#define AWDL_RAW_TX_IFACE WIFI_IF_AP
#define AWDL_RAW_TX_SYS_SEQ true
#else
#define AWDL_RAW_TX_IFACE WIFI_IF_STA
#define AWDL_RAW_TX_SYS_SEQ false
#endif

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
/* Bumped whenever the selected peer changes; lets echo_task abandon a wait
 * already scheduled against the previous peer's channel plan. */
static volatile uint32_t echo_peer_generation;
#if CONFIG_BRIDGE_AIRDROP_NETIF && CONFIG_BRIDGE_AIRDROP_NETIF_TX_BATCH && \
    CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
enum {
    TX_DRAIN_TASK_STACK = 4096,
    TX_DRAIN_TASK_PRIORITY = 6,
    TX_DRAIN_TAIL_GUARD_US = 12000,
};
static TaskHandle_t tx_drain_task_handle;
static portMUX_TYPE tx_drain_lock = portMUX_INITIALIZER_UNLOCKED;
static uint64_t tx_drain_usable_until_us;
#endif

// With unified TX sequencing enabled every sender reserves numbers from the
// same allocator. The legacy counters are then left untouched so they cannot
// diverge from the numbers actually placed on air. These helpers are needed
// by echo_task regardless of whether anonymous mDNS advertising is enabled.
static uint16_t take_wifi_sequence(uint16_t *legacy_counter)
{
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
    (void)legacy_counter;
    return awdl_txseq_next_wifi();
#else
    return (*legacy_counter)++;
#endif
}

static void take_sequence_pair(uint16_t *legacy_wifi, uint16_t *legacy_awdl,
                               uint16_t *wifi, uint16_t *awdl)
{
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
    (void)legacy_wifi;
    (void)legacy_awdl;
    awdl_txseq_next_pair(wifi, awdl);
#else
    *wifi = (*legacy_wifi)++;
    *awdl = (*legacy_awdl)++;
#endif
}

#if CONFIG_BRIDGE_AIRDROP_ADVERTISE
enum {
#if CONFIG_BRIDGE_AIRDROP_MDNS_BATCHED_REPLIES
    ADVERT_QUERY_QUEUE_DEPTH = 16,
#else
    ADVERT_QUERY_QUEUE_DEPTH = 4,
#endif
    MDNS_TASK_STACK = 6144,
};

typedef struct {
    bool unicast;
    bool legacy;
    uint16_t transaction_id;
    unsigned answer_mask;
    uint8_t question_count;
    airdrop_mdns_question_t questions[AIRDROP_MDNS_MAX_QUESTIONS];
    uint8_t target_mac[6];
    uint8_t target_ip[16];
    uint16_t target_port;
#if CONFIG_BRIDGE_AIRDROP_MDNS_LATENCY_PROBE
    uint64_t probe_rx_us;
    uint64_t probe_enqueue_us;
#endif
} advert_request_t;

typedef struct {
    char service_id[13];
    uint8_t ipv6[16];
    advert_request_t queue[ADVERT_QUERY_QUEUE_DEPTH];
    uint8_t queue_head;
    uint8_t queue_count;
    uint32_t queries_received;
    uint32_t queries_ptr;
    uint32_t queries_srv;
    uint32_t queries_txt;
    uint32_t queries_aaaa;
    uint32_t queries_any;
    uint32_t queries_other;
    uint32_t queries_unicast;
    uint32_t queries_legacy;
    uint32_t queries_dropped;
    uint32_t query_known_answers;
    uint32_t peer_responses;
    uint32_t peer_records;
    uint32_t malformed_packets;
    uint32_t tcp_packets;
    uint32_t tcp_syn;
    uint32_t tcp_to_advertised_port;
    uint32_t announcements;
    uint32_t responses;
    uint32_t response_failures;
#if CONFIG_BRIDGE_AIRDROP_MDNS_IMMEDIATE_REPLY
    uint32_t queries_burst_suppressed;
    uint64_t last_reply_us;
    uint8_t last_reply_target[6];
    bool last_reply_valid;
#endif
} advert_state_t;

static advert_state_t advert;
#if CONFIG_BRIDGE_AIRDROP_MDNS_EXTENDED_RECORDS
enum { ADVERT_DNS_BYTES = 1280 };
#else
enum { ADVERT_DNS_BYTES = 512 };
#endif
static uint8_t advert_dns[ADVERT_DNS_BYTES];
static uint8_t advert_reply_dns[ADVERT_DNS_BYTES];
static uint8_t advert_frame[AWDL_DATA_FRAME_MAX];
static SemaphoreHandle_t advert_mutex;
#if CONFIG_BRIDGE_AIRDROP_MDNS_WINDOW_GATED
static volatile uint64_t mdns_gate_actual_us;
static volatile uint64_t mdns_gate_usable_until_us;
#endif
#if CONFIG_BRIDGE_AIRDROP_MDNS_BATCHED_REPLIES
static uint32_t mdns_batch_sent;
static uint32_t mdns_batch_failed;
static uint64_t mdns_batch_first_rx_us;
static uint64_t mdns_batch_last_tx_us;
#endif
// Only the Wi-Fi receive task touches these scratch objects. Keeping them out
// of the receive callback stack matters because mDNS packets can arrive in
// bursts while the Wi-Fi task has a small stack.
static airdrop_mdns_message_t mdns_rx_message;
static advert_request_t mdns_rx_request;

#if CONFIG_BRIDGE_AIRDROP_MDNS_ASYNC_LOGS
enum {
    MDNS_DEBUG_QUEUE_DEPTH = 16,
    MDNS_DEBUG_LINE_MAX = 224,
};

typedef struct {
    char line[MDNS_DEBUG_LINE_MAX];
} mdns_debug_event_t;

static QueueHandle_t mdns_debug_queue;
static uint32_t mdns_debug_drops;
static mdns_debug_event_t mdns_debug_scratch;

static void mdns_debug_log_fmt(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    const int length = vsnprintf(mdns_debug_scratch.line, sizeof(mdns_debug_scratch.line),
                                format, args);
    va_end(args);
    if (length <= 0) {
        return;
    }
    if (mdns_debug_queue == NULL ||
        xQueueSend(mdns_debug_queue, &mdns_debug_scratch, 0) != pdTRUE) {
        ++mdns_debug_drops;
    }
}

static void mdns_debug_task(void *argument)
{
    (void)argument;
    mdns_debug_event_t event;
    for (;;) {
        if (xQueueReceive(mdns_debug_queue, &event, portMAX_DELAY) == pdTRUE) {
            ESP_LOGI(TAG, "%s", event.line);
        }
    }
}

#define MDNS_RX_LOG(format, ...) mdns_debug_log_fmt(format, ##__VA_ARGS__)
#else
#define MDNS_RX_LOG(format, ...) ESP_LOGI(TAG, format, ##__VA_ARGS__)
#endif

static esp_err_t transmit_mdns_datagram(const uint8_t self_mac[6], bool unicast,
                                        const uint8_t target_mac[6], const uint8_t target_ip[16],
                                        uint16_t target_port, const uint8_t *dns, size_t dns_bytes,
                                        uint16_t *wifi_sequence, uint16_t *awdl_sequence,
                                        size_t *frame_length)
{
    static const uint8_t multicast_mac[6] = {0x33, 0x33, 0x00, 0x00, 0x00, 0xfb};
    static const uint8_t multicast_ip[16] = {
        0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xfb,
    };
    if (!dns || dns_bytes == 0) {
        *frame_length = 0;
        return ESP_ERR_INVALID_SIZE;
    }
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
    awdl_txseq_lock();
#endif
    uint16_t wifi_sequence_value = 0;
    uint16_t awdl_sequence_value = 0;
    take_sequence_pair(wifi_sequence, awdl_sequence, &wifi_sequence_value,
                       &awdl_sequence_value);
    const size_t length = awdl_build_ipv6_udp_frame(
        advert_frame, sizeof(advert_frame), self_mac, unicast ? target_mac : multicast_mac,
        advert.ipv6, unicast ? target_ip : multicast_ip, AIRDROP_ADVERT_MDNS_PORT,
        unicast ? target_port : AIRDROP_ADVERT_MDNS_PORT, 255, wifi_sequence_value,
        awdl_sequence_value, dns, dns_bytes);
    *frame_length = length;
    if (length == 0) {
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
        awdl_txseq_unlock();
#endif
        return ESP_ERR_INVALID_SIZE;
    }
    const esp_err_t result = esp_wifi_80211_tx(AWDL_RAW_TX_IFACE, advert_frame, (int)length,
                                               AWDL_RAW_TX_SYS_SEQ);
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
    awdl_txseq_unlock();
#endif
    return result;
}

static esp_err_t transmit_advertisement(const uint8_t self_mac[6], uint16_t *wifi_sequence,
                                        uint16_t *awdl_sequence, size_t *frame_length,
                                        size_t *dns_bytes_out)
{
#if CONFIG_BRIDGE_AIRDROP_MDNS_EXTENDED_RECORDS
    const size_t dns_bytes = airdrop_advert_ext_build(
        advert_dns, sizeof(advert_dns), advert.service_id, CONFIG_BRIDGE_AIRDROP_HOSTNAME,
        CONFIG_BRIDGE_AIRDROP_PORT, advert.ipv6);
#else
    const size_t dns_bytes = airdrop_advert_build_announcement(
        advert_dns, sizeof(advert_dns), advert.service_id, CONFIG_BRIDGE_AIRDROP_HOSTNAME,
        CONFIG_BRIDGE_AIRDROP_PORT, AIRDROP_ADVERT_FLAGS_ANONYMOUS, advert.ipv6);
#endif
    *dns_bytes_out = dns_bytes;
    if (dns_bytes == 0) {
        *frame_length = 0;
        return ESP_ERR_INVALID_SIZE;
    }
    return transmit_mdns_datagram(self_mac, false, NULL, NULL, 0, advert_dns, dns_bytes,
                                  wifi_sequence, awdl_sequence, frame_length);
}

esp_err_t awdl_echo_send_announcement(void)
{
#if CONFIG_BRIDGE_AIRDROP_ADVERTISE && CONFIG_BRIDGE_AIRDROP_CADENCE_V2
    uint8_t self_mac[6];
    bool ready = false;
    portENTER_CRITICAL(&echo_lock);
    memcpy(self_mac, echo.self_mac, 6);
    ready = echo.initialized;
    portEXIT_CRITICAL(&echo_lock);
    if (!ready || advert_mutex == NULL ||
        xSemaphoreTake(advert_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_INVALID_STATE;
    }
    uint16_t wifi_sequence = 0;
    uint16_t awdl_sequence = 0;
    size_t frame_length = 0;
    size_t dns_length = 0;
    const esp_err_t result = transmit_advertisement(
        self_mac, &wifi_sequence, &awdl_sequence, &frame_length, &dns_length);
    if (result == ESP_OK) {
        portENTER_CRITICAL(&echo_lock);
        ++advert.announcements;
        portEXIT_CRITICAL(&echo_lock);
    }
    xSemaphoreGive(advert_mutex);
    ESP_LOGI(TAG, "AWDL-ADVERT-TX group=cadence dns=%u frame=%u driver=%s "
                  "host=%s port=%u flags=%u",
             (unsigned)dns_length, (unsigned)frame_length, esp_err_to_name(result),
             CONFIG_BRIDGE_AIRDROP_HOSTNAME, (unsigned)CONFIG_BRIDGE_AIRDROP_PORT,
             (unsigned)AIRDROP_ADVERT_FLAGS_ANONYMOUS);
    return result;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

static esp_err_t transmit_reply(const uint8_t self_mac[6], const advert_request_t *request,
                                uint16_t *wifi_sequence, uint16_t *awdl_sequence,
                                size_t *frame_length, size_t *dns_bytes_out)
{
#if CONFIG_BRIDGE_AIRDROP_MDNS_EXTENDED_RECORDS
    (void)request->answer_mask;
    (void)request->legacy;
    (void)request->transaction_id;
    (void)request->questions;
    (void)request->question_count;
    const size_t dns_bytes = airdrop_advert_ext_build(
        advert_reply_dns, sizeof(advert_reply_dns), advert.service_id,
        CONFIG_BRIDGE_AIRDROP_HOSTNAME, CONFIG_BRIDGE_AIRDROP_PORT, advert.ipv6);
#else
    const size_t dns_bytes = airdrop_advert_build_response(
        advert_reply_dns, sizeof(advert_reply_dns), advert.service_id,
        CONFIG_BRIDGE_AIRDROP_HOSTNAME, CONFIG_BRIDGE_AIRDROP_PORT,
        AIRDROP_ADVERT_FLAGS_ANONYMOUS, advert.ipv6, request->answer_mask, request->legacy,
        request->transaction_id, request->questions, request->question_count);
#endif
    *dns_bytes_out = dns_bytes;
    if (dns_bytes == 0) {
        *frame_length = 0;
        return ESP_ERR_INVALID_SIZE;
    }
    return transmit_mdns_datagram(self_mac, request->unicast, request->target_mac,
                                  request->target_ip, request->target_port, advert_reply_dns,
                                  dns_bytes, wifi_sequence, awdl_sequence, frame_length);
}

static const char *record_type_name(uint16_t type)
{
    switch (type) {
    case 12:
        return "PTR";
    case 16:
        return "TXT";
    case 28:
        return "AAAA";
    case 33:
        return "SRV";
    default:
        return "OTHER";
    }
}

static void log_mdns_header(const char *kind, const airdrop_mdns_message_t *message,
                            const awdl_data_t *data, uint16_t source_port)
{
    MDNS_RX_LOG("AWDL-MDNS-RX kind=%s id=0x%04x flags=0x%04x qd=%u an=%u ns=%u ar=%u "
                "src=%02x:%02x:%02x:%02x:%02x:%02x sport=%u",
             kind, (unsigned)message->id, (unsigned)message->flags,
             (unsigned)message->question_count, (unsigned)message->answer_count,
             (unsigned)message->authority_count, (unsigned)message->additional_count,
             data->source[0], data->source[1], data->source[2], data->source[3],
             data->source[4], data->source[5], (unsigned)source_port);
}

static void log_mdns_question(const airdrop_mdns_question_t *question)
{
    MDNS_RX_LOG("AWDL-MDNS-Q name=%s type=%u(%s) class=0x%04x qu=%u match=%u",
             question->name, (unsigned)question->type, record_type_name(question->type),
             (unsigned)question->dns_class, question->unicast ? 1u : 0u,
             question->matches ? 1u : 0u);
}

static void log_mdns_record(const airdrop_mdns_record_t *record)
{
    const char *section = record->section == AIRDROP_MDNS_SECTION_ANSWER ? "answer" :
                          record->section == AIRDROP_MDNS_SECTION_AUTHORITY ? "authority" :
                          "additional";
    if (record->type == 12) {
        MDNS_RX_LOG("AWDL-MDNS-RR section=%s owner=%s type=12(PTR) class=0x%04x ttl=%lu "
                    "data=%s",
                 section, record->owner, (unsigned)record->dns_class,
                 (unsigned long)record->ttl, record->has_target ? record->target : "-");
    } else if (record->type == 33) {
        MDNS_RX_LOG("AWDL-MDNS-RR section=%s owner=%s type=33(SRV) class=0x%04x ttl=%lu "
                    "port=%u target=%s",
                 section, record->owner, (unsigned)record->dns_class,
                 (unsigned long)record->ttl, (unsigned)record->port,
                 record->has_target ? record->target : "-");
    } else if (record->type == 16) {
        MDNS_RX_LOG("AWDL-MDNS-RR section=%s owner=%s type=16(TXT) class=0x%04x ttl=%lu "
                    "text=\"%s\"",
                 section, record->owner, (unsigned)record->dns_class,
                 (unsigned long)record->ttl, record->has_text ? record->text : "");
    } else if (record->type == 28) {
        MDNS_RX_LOG("AWDL-MDNS-RR section=%s owner=%s type=28(AAAA) class=0x%04x ttl=%lu "
                    "ipv6=%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:"
                    "%02x%02x",
                 section, record->owner, (unsigned)record->dns_class,
                 (unsigned long)record->ttl, record->ipv6[0], record->ipv6[1],
                 record->ipv6[2], record->ipv6[3], record->ipv6[4], record->ipv6[5],
                 record->ipv6[6], record->ipv6[7], record->ipv6[8], record->ipv6[9],
                 record->ipv6[10], record->ipv6[11], record->ipv6[12], record->ipv6[13],
                 record->ipv6[14], record->ipv6[15]);
    } else {
        MDNS_RX_LOG("AWDL-MDNS-RR section=%s owner=%s type=%u class=0x%04x ttl=%lu rdlen=%u",
                 section, record->owner, (unsigned)record->type,
                 (unsigned)record->dns_class, (unsigned long)record->ttl,
                 (unsigned)record->rdlength);
    }
}

static bool record_is_airdrop(const airdrop_mdns_record_t *record)
{
    return airdrop_advert_name_has_token(record->owner, "_airdrop") ||
           (record->has_target && airdrop_advert_name_has_token(record->target, "_airdrop"));
}

static void observe_mdns_packet(const awdl_data_t *data, const uint8_t ipv6_source[16])
{
#if CONFIG_BRIDGE_AIRDROP_MDNS_LATENCY_PROBE
    const uint64_t probe_rx_us = (uint64_t)esp_timer_get_time();
#endif
    const uint8_t *dns = NULL;
    size_t dns_length = 0;
    uint16_t source_port = 0;
    if (!airdrop_advert_extract_mdns_udp(data->payload, data->payload_length, &dns,
                                         &dns_length, &source_port)) {
        return;
    }
    airdrop_mdns_message_t *message = &mdns_rx_message;
    if (!airdrop_advert_parse_message(dns, dns_length, message)) {
        portENTER_CRITICAL(&echo_lock);
        ++advert.malformed_packets;
        const uint32_t malformed = advert.malformed_packets;
        portEXIT_CRITICAL(&echo_lock);
        MDNS_RX_LOG("AWDL-MDNS-MALFORMED src=%02x:%02x:%02x:%02x:%02x:%02x sport=%u bytes=%u "
                    "count=%lu",
                 data->source[0], data->source[1], data->source[2], data->source[3],
                 data->source[4], data->source[5], (unsigned)source_port,
                 (unsigned)dns_length, (unsigned long)malformed);
        return;
    }

    if (message->is_response) {
#if CONFIG_BRIDGE_AIRDROP_NETIF && CONFIG_BRIDGE_AIRDROP_SENDER
        // Remember the responder as an ND6 neighbor (source IPv6 + AWDL MAC)
        // so the Sender's outbound TCP connect does not have to wait for
        // neighbor discovery before the receiver's mDNS answer is processed.
        awdl_netif_learn_neighbor(ipv6_source, data->source);
#endif
#if CONFIG_BRIDGE_AIRDROP_SENDER
        airdrop_sender_observe_mdns(message);
#endif
        bool relevant = false;
        for (unsigned i = 0; i < message->stored_records; ++i) {
            if (record_is_airdrop(&message->records[i])) {
                relevant = true;
            }
        }
        if (!relevant) {
            return;
        }
        log_mdns_header("response", message, data, source_port);
        unsigned shown = 0;
        for (unsigned i = 0; i < message->stored_records; ++i) {
            if (record_is_airdrop(&message->records[i])) {
                log_mdns_record(&message->records[i]);
                ++shown;
            }
        }
        portENTER_CRITICAL(&echo_lock);
        ++advert.peer_responses;
        advert.peer_records += shown;
        portEXIT_CRITICAL(&echo_lock);
        return;
    }

    airdrop_mdns_query_t query;
    bool wanted = airdrop_advert_query_from_message(
        message, advert.service_id, CONFIG_BRIDGE_AIRDROP_HOSTNAME, &query);
    bool relevant = wanted;
    for (unsigned i = 0; i < message->stored_questions; ++i) {
        if (airdrop_advert_name_has_token(message->questions[i].name, "_airdrop") ||
            airdrop_advert_name_has_token(message->questions[i].name, "_services._dns-sd._udp")) {
            relevant = true;
        }
#if CONFIG_BRIDGE_AIRDROP_MDNS_EXTENDED_RECORDS
        if (airdrop_advert_name_has_token(message->questions[i].name,
                                          "_applicationServicePairing") ||
            airdrop_advert_name_has_token(message->questions[i].name, "_appSvcPrePair")) {
            relevant = true;
            wanted = true;
            query.record_mask |= AIRDROP_MDNS_RECORD_PTR;
        }
#endif
    }
    if (!relevant) {
        return;
    }
    log_mdns_header("query", message, data, source_port);
    for (unsigned i = 0; i < message->stored_questions; ++i) {
        log_mdns_question(&message->questions[i]);
    }
    unsigned known_answers = 0;
    for (unsigned i = 0; i < message->stored_records; ++i) {
        if (record_is_airdrop(&message->records[i])) {
            log_mdns_record(&message->records[i]);
            ++known_answers;
        }
    }
    if (known_answers != 0) {
        portENTER_CRITICAL(&echo_lock);
        advert.query_known_answers += known_answers;
        portEXIT_CRITICAL(&echo_lock);
    }
    if (!wanted) {
        return;
    }

    const bool legacy = source_port != AIRDROP_ADVERT_MDNS_PORT;
    memset(&mdns_rx_request, 0, sizeof(mdns_rx_request));
#if CONFIG_BRIDGE_AIRDROP_MDNS_EXTENDED_RECORDS
    mdns_rx_request.unicast = true;   // ESP32Drop: unicast reply to the querier.
#else
    mdns_rx_request.unicast = query.unicast || legacy;
#endif
    mdns_rx_request.legacy = legacy;
    mdns_rx_request.transaction_id = message->id;
    mdns_rx_request.answer_mask = query.record_mask;
    memcpy(mdns_rx_request.target_mac, data->source, 6);
    memcpy(mdns_rx_request.target_ip, ipv6_source, 16);
    mdns_rx_request.target_port = source_port;
    if (legacy) {
        mdns_rx_request.question_count = message->stored_questions;
        memcpy(mdns_rx_request.questions, message->questions,
               sizeof(message->questions[0]) * message->stored_questions);
    }
#if CONFIG_BRIDGE_AIRDROP_MDNS_LATENCY_PROBE
    mdns_rx_request.probe_rx_us = probe_rx_us;
    mdns_rx_request.probe_enqueue_us = (uint64_t)esp_timer_get_time();
#endif

    bool queued = false;
    portENTER_CRITICAL(&echo_lock);
    ++advert.queries_received;
    if (mdns_rx_request.unicast) {
        ++advert.queries_unicast;
    }
    if (legacy) {
        ++advert.queries_legacy;
    }
    for (unsigned i = 0; i < message->stored_questions; ++i) {
        const airdrop_mdns_question_t *question = &message->questions[i];
        if (!question->matches) {
            continue;
        }
        switch (question->type) {
        case 12:
            ++advert.queries_ptr;
            break;
        case 33:
            ++advert.queries_srv;
            break;
        case 16:
            ++advert.queries_txt;
            break;
        case 28:
            ++advert.queries_aaaa;
            break;
        case 255:
            ++advert.queries_any;
            break;
        default:
            ++advert.queries_other;
            break;
        }
    }
    bool accept_query = true;
#if CONFIG_BRIDGE_AIRDROP_MDNS_IMMEDIATE_REPLY
    /* iPhone often repeats the same query several times in one burst. Our
     * extended reply is the same fixed 12-RR answer regardless of which
     * service it asked, so one immediate unicast reply answers the burst.
     * Retries a window later (>50 ms) are still answered normally. */
    const uint64_t burst_now_us = (uint64_t)esp_timer_get_time();
    if (advert.last_reply_valid &&
        memcmp(advert.last_reply_target, data->source, 6) == 0 &&
        burst_now_us - advert.last_reply_us < 50000ULL) {
        accept_query = false;
        ++advert.queries_burst_suppressed;
    }
#endif
    if (accept_query) {
        if (advert.queue_count < ADVERT_QUERY_QUEUE_DEPTH) {
            const uint8_t index = (uint8_t)((advert.queue_head + advert.queue_count) %
                                            ADVERT_QUERY_QUEUE_DEPTH);
            advert.queue[index] = mdns_rx_request;
            ++advert.queue_count;
            queued = true;
#if CONFIG_BRIDGE_AIRDROP_MDNS_IMMEDIATE_REPLY
            memcpy(advert.last_reply_target, data->source, 6);
            advert.last_reply_us = burst_now_us;
            advert.last_reply_valid = true;
#endif
        } else {
            ++advert.queries_dropped;
        }
    }
    const uint32_t received = advert.queries_received;
    const uint32_t dropped = advert.queries_dropped;
    const uint32_t mask = query.record_mask;
    portEXIT_CRITICAL(&echo_lock);
    MDNS_RX_LOG("AWDL-MDNS-QUERY wanted=1 unicast=%u legacy=%u mask=0x%lx queued=%u dropped=%lu "
                "queries=%lu from=%02x:%02x:%02x:%02x:%02x:%02x sport=%u",
             mdns_rx_request.unicast ? 1u : 0u, legacy ? 1u : 0u, (unsigned long)mask,
             queued ? 1u : 0u, (unsigned long)dropped, (unsigned long)received,
             data->source[0], data->source[1], data->source[2], data->source[3],
             data->source[4], data->source[5], (unsigned)source_port);
}

static uint16_t get_be16(const uint8_t *p);

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)get_be16(p) << 16) | get_be16(p + 2);
}

// M4-B readiness observer: record inbound TCP segments addressed to our
// advertised link-local address, especially SYNs to the advertised AirDrop
// port. This firmware has no TCP listener yet, so it must never answer them.
static void observe_tcp_packet(const awdl_data_t *data, const awdl_ipv6_t *ipv6)
{
    if (ipv6->next_header != 6 || data->payload_length < 40 + 20 ||
        memcmp(ipv6->destination, advert.ipv6, 16) != 0) {
        return;
    }
    const uint8_t *tcp = data->payload + 40;
    const size_t header_bytes = (size_t)(tcp[12] >> 4) * 4;
    if (header_bytes < 20 || header_bytes > data->payload_length - 40) {
        return;
    }
    const uint16_t source_port = get_be16(tcp);
    const uint16_t destination_port = get_be16(tcp + 2);
#if !CONFIG_BRIDGE_AIRDROP_QUIET_FRAME_LOGS
    const uint32_t sequence = get_be32(tcp + 4);
    const uint32_t acknowledgment = get_be32(tcp + 8);
#endif
    const uint8_t flags = tcp[13];
    const bool syn_only = (flags & 0x02) != 0 && (flags & 0x10) == 0;
    const bool to_advertised = destination_port == CONFIG_BRIDGE_AIRDROP_PORT;
    portENTER_CRITICAL(&echo_lock);
    ++advert.tcp_packets;
    if (syn_only) {
        ++advert.tcp_syn;
    }
    if (to_advertised) {
        ++advert.tcp_to_advertised_port;
    }
#if !CONFIG_BRIDGE_AIRDROP_QUIET_FRAME_LOGS
    const uint32_t total = advert.tcp_packets;
    const uint32_t syns = advert.tcp_syn;
    const uint32_t to_port = advert.tcp_to_advertised_port;
#endif
    portEXIT_CRITICAL(&echo_lock);
#if !CONFIG_BRIDGE_AIRDROP_QUIET_FRAME_LOGS
    if (to_advertised || source_port == CONFIG_BRIDGE_AIRDROP_PORT || syn_only) {
        ESP_LOGI(TAG, "AWDL-TCP-RX src_port=%u dst_port=%u flags=0x%02x seq=%lu ack=%lu "
                      "bytes=%u from=%02x:%02x:%02x:%02x:%02x:%02x tcp=%lu syn=%lu to_port=%lu",
                 (unsigned)source_port, (unsigned)destination_port, (unsigned)flags,
                 (unsigned long)sequence, (unsigned long)acknowledgment,
                 (unsigned)(data->payload_length - 40 - header_bytes),
                 data->source[0], data->source[1], data->source[2], data->source[3],
                 data->source[4], data->source[5], (unsigned long)total,
                 (unsigned long)syns, (unsigned long)to_port);
    }
#endif
}

static void mdns_responder_task(void *argument)
{
    (void)argument;
    uint16_t wifi_sequence = 0x900;
    uint16_t awdl_sequence = 0x900;
    for (;;) {
        advert_request_t request;
        bool answer = false;
#if CONFIG_BRIDGE_AIRDROP_MDNS_LATENCY_PROBE
        uint64_t probe_dequeue_us = 0;
        uint64_t probe_tx_begin_us = 0;
        uint64_t probe_tx_end_us = 0;
#endif
        memset(&request, 0, sizeof(request));
        uint8_t self_mac[6] = {0};
        portENTER_CRITICAL(&echo_lock);
        if (advert.queue_count > 0) {
            request = advert.queue[advert.queue_head];
            advert.queue_head = (uint8_t)((advert.queue_head + 1) % ADVERT_QUERY_QUEUE_DEPTH);
            --advert.queue_count;
            answer = true;
            memcpy(self_mac, echo.self_mac, 6);
#if CONFIG_BRIDGE_AIRDROP_MDNS_LATENCY_PROBE
            probe_dequeue_us = (uint64_t)esp_timer_get_time();
#endif
        }
        portEXIT_CRITICAL(&echo_lock);
        if (!answer) {
            // At 100 Hz pdMS_TO_TICKS(1) is zero; always block for one tick
            // so the idle task and BLE/Wi-Fi stacks keep running.
            vTaskDelay(1);
            continue;
        }
#if CONFIG_BRIDGE_AIRDROP_MDNS_WINDOW_GATED && !CONFIG_BRIDGE_AIRDROP_MDNS_IMMEDIATE_REPLY
        bool gate_ok = false;
        const uint64_t gate_start_us = (uint64_t)esp_timer_get_time();
        while ((uint64_t)esp_timer_get_time() - gate_start_us < 1500000ULL) {
            const uint64_t gate_now_us = (uint64_t)esp_timer_get_time();
            const uint64_t gate_until_us = mdns_gate_usable_until_us;
            if (gate_until_us > gate_now_us + 1500ULL) {
                gate_ok = true;
                break;
            }
            vTaskDelay(1);
        }
        if (!gate_ok) {
            portENTER_CRITICAL(&echo_lock);
            ++advert.response_failures;
            const uint32_t failures = advert.response_failures;
            portEXIT_CRITICAL(&echo_lock);
            ESP_LOGW(TAG, "AWDL-MDNS-GATE-TIMEOUT mask=0x%lx actual_us=%lld until_us=%lld "
                          "failures=%lu",
                     (unsigned long)request.answer_mask, (long long)mdns_gate_actual_us,
                     (long long)mdns_gate_usable_until_us, (unsigned long)failures);
            continue;
        }
#endif
        xSemaphoreTake(advert_mutex, portMAX_DELAY);
        size_t frame_length = 0;
        size_t dns_bytes = 0;
#if CONFIG_BRIDGE_AIRDROP_MDNS_LATENCY_PROBE
        probe_tx_begin_us = (uint64_t)esp_timer_get_time();
#endif
        const esp_err_t result = transmit_reply(self_mac, &request, &wifi_sequence,
                                                &awdl_sequence, &frame_length, &dns_bytes);
#if CONFIG_BRIDGE_AIRDROP_MDNS_LATENCY_PROBE
        probe_tx_end_us = (uint64_t)esp_timer_get_time();
#endif
        xSemaphoreGive(advert_mutex);
        portENTER_CRITICAL(&echo_lock);
        if (result == ESP_OK) {
            ++advert.responses;
        } else {
            ++advert.response_failures;
        }
        const uint32_t received = advert.queries_received;
        const uint32_t responses = advert.responses;
        const uint32_t failures = advert.response_failures;
        const uint32_t dropped = advert.queries_dropped;
        const uint32_t mask = request.answer_mask;
        const uint32_t queue_left = advert.queue_count;
        portEXIT_CRITICAL(&echo_lock);
#if !CONFIG_BRIDGE_AIRDROP_MDNS_BATCHED_REPLIES
        ESP_LOGI(TAG, "AWDL-MDNS-REPLY unicast=%u legacy=%u txid=0x%04x mask=0x%lx dns=%u frame=%u "
                      "driver=%s queries=%lu responses=%lu failures=%lu dropped=%lu",
                 request.unicast ? 1u : 0u, request.legacy ? 1u : 0u,
                 (unsigned)request.transaction_id, (unsigned long)mask,
                 (unsigned)dns_bytes, (unsigned)frame_length, esp_err_to_name(result),
                 (unsigned long)received, (unsigned long)responses,
                 (unsigned long)failures, (unsigned long)dropped);
#if CONFIG_BRIDGE_AIRDROP_MDNS_LATENCY_PROBE
        ESP_LOGI(TAG,
                 "AWDL-MDNS-PROBE id=0x%04x mask=0x%lx rx_us=%lld enq_us=%lld deq_us=%lld "
                 "tx_begin_us=%lld tx_end_us=%lld rx_to_enq_ms=%lld enq_to_deq_ms=%lld "
                 "deq_to_tx_ms=%lld submit_ms=%lld dns=%u frame=%u driver=%s",
                 (unsigned)request.transaction_id, (unsigned long)request.answer_mask,
                 (long long)request.probe_rx_us, (long long)request.probe_enqueue_us,
                 (long long)probe_dequeue_us, (long long)probe_tx_begin_us,
                 (long long)probe_tx_end_us,
                 (long long)((request.probe_enqueue_us >= request.probe_rx_us)
                                 ? (request.probe_enqueue_us - request.probe_rx_us) / 1000
                                 : -1),
                 (long long)((probe_dequeue_us >= request.probe_enqueue_us)
                                 ? (probe_dequeue_us - request.probe_enqueue_us) / 1000
                                 : -1),
                 (long long)((probe_tx_begin_us >= probe_dequeue_us)
                                 ? (probe_tx_begin_us - probe_dequeue_us) / 1000
                                 : -1),
                 (long long)((probe_tx_end_us >= probe_tx_begin_us)
                                 ? (probe_tx_end_us - probe_tx_begin_us) / 1000
                                 : -1),
                 (unsigned)dns_bytes, (unsigned)frame_length, esp_err_to_name(result));
#endif
#else
        (void)received; (void)responses; (void)failures; (void)dropped; (void)mask;
#if CONFIG_BRIDGE_AIRDROP_MDNS_LATENCY_PROBE
        (void)probe_dequeue_us;
        (void)probe_tx_begin_us;
#endif
        if (result == ESP_OK) {
            ++mdns_batch_sent;
        } else {
            ++mdns_batch_failed;
        }
#if CONFIG_BRIDGE_AIRDROP_MDNS_LATENCY_PROBE
        if (mdns_batch_sent + mdns_batch_failed == 1) {
            mdns_batch_first_rx_us = request.probe_rx_us;
        }
        mdns_batch_last_tx_us = probe_tx_end_us;
#endif
        if (queue_left == 0) {
            ESP_LOGI(TAG, "AWDL-MDNS-BATCH ok=%lu fail=%lu first_rx_us=%lld last_tx_us=%lld",
                     (unsigned long)mdns_batch_sent, (unsigned long)mdns_batch_failed,
                     (long long)mdns_batch_first_rx_us, (long long)mdns_batch_last_tx_us);
            mdns_batch_sent = 0;
            mdns_batch_failed = 0;
            mdns_batch_first_rx_us = 0;
            mdns_batch_last_tx_us = 0;
        }
#endif
    }
}

static void log_advert_summary(void)
{
    uint32_t queries;
    uint32_t ptr;
    uint32_t srv;
    uint32_t txt;
    uint32_t aaaa;
    uint32_t any;
    uint32_t other;
    uint32_t unicast;
    uint32_t legacy;
    uint32_t dropped;
    uint32_t known_answers;
    uint32_t responses;
    uint32_t failures;
    uint32_t announcements;
    uint32_t peer_responses;
    uint32_t peer_records;
    uint32_t malformed;
    uint32_t tcp_packets;
    uint32_t tcp_syn;
    uint32_t tcp_to_port;
    portENTER_CRITICAL(&echo_lock);
    queries = advert.queries_received;
    ptr = advert.queries_ptr;
    srv = advert.queries_srv;
    txt = advert.queries_txt;
    aaaa = advert.queries_aaaa;
    any = advert.queries_any;
    other = advert.queries_other;
    unicast = advert.queries_unicast;
    legacy = advert.queries_legacy;
    dropped = advert.queries_dropped;
    known_answers = advert.query_known_answers;
    responses = advert.responses;
    failures = advert.response_failures;
    announcements = advert.announcements;
    peer_responses = advert.peer_responses;
    peer_records = advert.peer_records;
    malformed = advert.malformed_packets;
    tcp_packets = advert.tcp_packets;
    tcp_syn = advert.tcp_syn;
    tcp_to_port = advert.tcp_to_advertised_port;
    portEXIT_CRITICAL(&echo_lock);
    ESP_LOGI(TAG, "AWDL-MDNS-SUMMARY queries=%lu ptr=%lu srv=%lu txt=%lu aaaa=%lu any=%lu "
                  "other=%lu unicast=%lu legacy=%lu dropped=%lu replies_ok=%lu replies_failed=%lu "
                  "announcements=%lu known_answers=%lu peer_responses=%lu peer_records=%lu "
                  "malformed=%lu tcp=%lu tcp_syn=%lu tcp_to_port=%lu",
             (unsigned long)queries, (unsigned long)ptr, (unsigned long)srv,
             (unsigned long)txt, (unsigned long)aaaa, (unsigned long)any,
             (unsigned long)other, (unsigned long)unicast, (unsigned long)legacy,
             (unsigned long)dropped, (unsigned long)responses,
             (unsigned long)failures, (unsigned long)announcements,
             (unsigned long)known_answers, (unsigned long)peer_responses,
             (unsigned long)peer_records, (unsigned long)malformed,
             (unsigned long)tcp_packets, (unsigned long)tcp_syn,
             (unsigned long)tcp_to_port);
#if CONFIG_BRIDGE_AIRDROP_MDNS_ASYNC_LOGS
    ESP_LOGI(TAG, "AWDL-MDNS-ASYNC drops=%lu depth=%u",
             (unsigned long)mdns_debug_drops, (unsigned)MDNS_DEBUG_QUEUE_DEPTH);
#endif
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

void awdl_echo_notify_tx_ready(void)
{
#if CONFIG_BRIDGE_AIRDROP_CADENCE_V2
    awdl_cadence_notify_tx();
#endif
#if CONFIG_BRIDGE_AIRDROP_NETIF && CONFIG_BRIDGE_AIRDROP_NETIF_TX_BATCH && \
    CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
    if (tx_drain_task_handle != NULL) {
        xTaskNotifyGive(tx_drain_task_handle);
    }
#endif
}

#if CONFIG_BRIDGE_AIRDROP_NETIF && CONFIG_BRIDGE_AIRDROP_NETIF_TX_BATCH && \
    CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
/* ESP32Drop cadence-style drain: lwIP runs in the tcpip task and the mbedTLS
 * listener runs in its own task, so a frame produced in the middle of an
 * open ch6 window is flushed here immediately instead of waiting for the
 * next window's echo_task pass. Only this task consumes awdl_netif's TX
 * queue in unified-sequence batch builds. */
static void tx_drain_task(void *argument)
{
    (void)argument;
    uint16_t wifi_sequence = 0;
    uint16_t awdl_sequence = 0;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2));
        uint64_t usable_until_us = 0;
        portENTER_CRITICAL(&tx_drain_lock);
        usable_until_us = tx_drain_usable_until_us;
        portEXIT_CRITICAL(&tx_drain_lock);
        uint8_t self_mac[6] = {0};
        portENTER_CRITICAL(&echo_lock);
        memcpy(self_mac, echo.self_mac, 6);
        const bool started = echo.initialized;
        portEXIT_CRITICAL(&echo_lock);
        if (!started || !awdl_netif_is_started()) {
            continue;
        }
        for (;;) {
            const uint64_t now = now_us();
#if CONFIG_BRIDGE_AIRDROP_CADENCE_V2
            if (awdl_cadence_ready()) {
                break;
            }
#endif
            if (now + 500ULL >= usable_until_us) {
                break;
            }
            const size_t flushed = awdl_netif_flush_tx(self_mac, &wifi_sequence,
                                                       &awdl_sequence, 16);
            if (flushed == 0) {
                break;
            }
        }
    }
}
#endif

void awdl_echo_observe_rx(const uint8_t *frame, size_t length, int rssi, uint64_t observed_us)
{
    if (!frame || length < 24) {
        return;
    }
    portENTER_CRITICAL(&echo_lock);
    const bool initialized = echo.initialized;
    uint8_t local_mac[6];
    memcpy(local_mac, echo.self_mac, 6);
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
                if (announce) {
                    ++echo_peer_generation;
                }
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
#if CONFIG_BRIDGE_AIRDROP_NETIF
    if (has_ipv6 && memcmp(data.source, local_mac, 6) != 0) {
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
        awdl_tls_trace_observe_rx_frame(data.payload, data.payload_length, observed_us,
                                        CONFIG_BRIDGE_AIRDROP_PORT);
#endif
        // Hand TCP segments to lwIP before doing the diagnostic formatting
        // below; socket ACK/SYN-ACK latency matters for the phone's deadlines.
        awdl_netif_receive(&data);
    }
#endif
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
        if (memcmp(data.source, local_mac, 6) != 0) {
            observe_mdns_packet(&data, ipv6.source);
            observe_tcp_packet(&data, &ipv6);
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

static bool wait_until_us_or_peer_change(uint64_t target, uint32_t generation)
{
    while (now_us() < target) {
        if (echo_peer_generation != generation) {
            return false;
        }
        const uint64_t remaining = target - now_us();
        if (remaining > 3000) {
            const uint32_t delay_ms = (uint32_t)((remaining - 1500) / 1000);
            if (delay_ms > 0) {
                vTaskDelay(pdMS_TO_TICKS(delay_ms));
            }
        } else {
            while (now_us() < target) {
                if (echo_peer_generation != generation) {
                    return false;
                }
            }
        }
    }
    return true;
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
#if CONFIG_BRIDGE_AIRDROP_CADENCE_V2
        if (awdl_cadence_ready()) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
#endif
        awdl_peer_t peer;
        uint8_t self_mac[6];
        uint8_t channel;
        uint32_t max_groups;
        uint16_t identifier;
        bool have_peer = false;
        uint32_t peer_generation = 0;
        const uint64_t before = now_us();
        portENTER_CRITICAL(&echo_lock);
        if (echo.has_peer && before >= echo.peer.observed_us &&
            before - echo.peer.observed_us <= PEER_STALE_US) {
            peer = echo.peer;
            have_peer = true;
            peer_generation = echo_peer_generation;
        }
        memcpy(self_mac, echo.self_mac, 6);
        channel = echo.channel;
        max_groups = echo.max_groups;
        identifier = echo.echo_identifier;
        portEXIT_CRITICAL(&echo_lock);

        if (max_groups != 0 && groups >= max_groups) {
#if CONFIG_BRIDGE_AIRDROP_ADVERTISE
            log_advert_summary();
#endif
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
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
        const uint32_t trace_window_len_us =
            (uint32_t)((uint64_t)peer.sync.aw_period_tu * peer.sync.presence_mode *
                       AWDL_TU_US);
        awdl_tls_trace_window_scheduled(scheduled, trace_window_len_us);
#endif
        if (!wait_until_us_or_peer_change(scheduled, peer_generation)) {
            /* A newer peer (the iPhone) arrived while we were waiting for the
             * old peer's window. Recompute the schedule from its MIF now
             * instead of burning a window on a stale plan. */
            continue;
        }
#if CONFIG_BRIDGE_AIRDROP_CADENCE_V2
        if (awdl_cadence_ready()) {
            continue;
        }
#endif
        const uint64_t actual = now_us();
#if CONFIG_BRIDGE_AIRDROP_MDNS_WINDOW_GATED
        {
            const uint64_t gate_len_us =
                (uint64_t)peer.sync.aw_period_tu * peer.sync.presence_mode * AWDL_TU_US;
            const uint64_t gate_usable_us = gate_len_us > WINDOW_GUARD_US
                ? gate_len_us - WINDOW_GUARD_US : 0;
            mdns_gate_actual_us = actual;
            mdns_gate_usable_until_us = actual + gate_usable_us;
        }
#endif
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_SAME_WINDOW_POST_FLIGHT
        if (awdl_netif_is_started()) {
            const uint64_t window_len_us =
                (uint64_t)peer.sync.aw_period_tu * peer.sync.presence_mode * AWDL_TU_US;
            const uint64_t usable_us = window_len_us > WINDOW_GUARD_US
                ? window_len_us - WINDOW_GUARD_US : 0;
            awdl_netif_set_window_until_us(actual + usable_us);
        }
#endif
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
        awdl_tls_trace_window_ready(scheduled, actual, trace_window_len_us);
#endif

#if CONFIG_BRIDGE_AIRDROP_NETIF
        // Select the experimental lwIP TX scheduling mode at each synchronized
        // peer window. Batch flushes queued frames together; gated opens a
        // bounded immediate window; immediate mode needs no call here.
        if (awdl_netif_is_started()) {
#if CONFIG_BRIDGE_AIRDROP_NETIF_TX_BATCH && !CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
            const size_t flushed = awdl_netif_flush_tx(self_mac, &wifi_sequence,
                                                       &awdl_sequence, 10);
            awdl_tls_trace_window_flush_end(now_us(), flushed);
#else
            (void)awdl_netif_flush_tx(self_mac, &wifi_sequence, &awdl_sequence, 10);
#endif
#elif CONFIG_BRIDGE_AIRDROP_NETIF_TX_GATED
            awdl_netif_open_window(250);
#endif
        }
#endif
#if CONFIG_BRIDGE_AIRDROP_ADVERTISE
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
        awdl_txseq_lock();
#endif
        const uint16_t mif_wifi_sequence = take_wifi_sequence(&wifi_sequence);
        const awdl_mif_service_t mif_service = {
            .service_id = advert.service_id,
            .host_name = CONFIG_BRIDGE_AIRDROP_HOSTNAME,
            .port = CONFIG_BRIDGE_AIRDROP_PORT,
        };
        const size_t mif_length = awdl_build_mif_frame_esp32drop(
            mif_frame, sizeof(mif_frame), self_mac, &peer, actual, mif_wifi_sequence,
            &mif_service);
#else
        const uint16_t mif_wifi_sequence = take_wifi_sequence(&wifi_sequence);
        const size_t mif_length = awdl_build_mif_frame(mif_frame, sizeof(mif_frame), self_mac,
                                                       &peer, actual, mif_wifi_sequence, "s3-bridge");
#endif
        const esp_err_t mif_result = mif_length == 0
            ? ESP_ERR_INVALID_SIZE
            : esp_wifi_80211_tx(AWDL_RAW_TX_IFACE, mif_frame, (int)mif_length,
                                AWDL_RAW_TX_SYS_SEQ);
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
        awdl_txseq_unlock();
#endif
        record_tx(true, false, mif_result);
#if CONFIG_BRIDGE_AIRDROP_NETIF && CONFIG_BRIDGE_AIRDROP_NETIF_TX_BATCH && \
    CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
        /* MIF is always first in the window. Publish the drain deadline only
         * after the MIF has been submitted, then wake the TX drain task so it
         * can flush any lwIP/TLS frame produced during this same window. */
        if (awdl_netif_is_started()) {
            const uint64_t drain_window_len_us =
                (uint64_t)peer.sync.aw_period_tu * peer.sync.presence_mode * AWDL_TU_US;
            const uint64_t drain_usable_us =
                drain_window_len_us > TX_DRAIN_TAIL_GUARD_US
                    ? drain_window_len_us - TX_DRAIN_TAIL_GUARD_US : 0;
            portENTER_CRITICAL(&tx_drain_lock);
            tx_drain_usable_until_us = actual + drain_usable_us;
            portEXIT_CRITICAL(&tx_drain_lock);
            awdl_echo_notify_tx_ready();
        }
#endif

        vTaskDelay(pdMS_TO_TICKS(DATA_GAP_MS));
#if CONFIG_BRIDGE_AIRDROP_ADVERTISE && !CONFIG_BRIDGE_AIRDROP_TX_AP_SYSTEM_SEQ
        size_t advert_length = 0;
        size_t advert_dns_length = 0;
        xSemaphoreTake(advert_mutex, portMAX_DELAY);
        const esp_err_t advert_result = transmit_advertisement(
            self_mac, &wifi_sequence, &awdl_sequence, &advert_length, &advert_dns_length);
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
#if CONFIG_BRIDGE_AIRDROP_ADVERTISE && CONFIG_BRIDGE_AIRDROP_SENDER
        {
            airdrop_mdns_query_request_t query_request;
            memset(&query_request, 0, sizeof(query_request));
            if (airdrop_sender_next_query(&query_request)) {
                uint8_t query_packet[192];
                const size_t query_dns_length = airdrop_advert_build_query(
                    query_packet, sizeof(query_packet), query_request.name, query_request.type,
                    query_request.unicast_response);
                size_t query_frame_length = 0;
                esp_err_t query_result = ESP_ERR_INVALID_SIZE;
                if (query_dns_length > 0) {
                    xSemaphoreTake(advert_mutex, portMAX_DELAY);
                    query_result = transmit_mdns_datagram(
                        self_mac, false, NULL, NULL, 0, query_packet, query_dns_length,
                        &wifi_sequence, &awdl_sequence, &query_frame_length);
                    xSemaphoreGive(advert_mutex);
                }
                ESP_LOGI(TAG, "SENDER-MDNS-QUERY name=%s type=%u qu=%u dns=%u frame=%u driver=%s",
                         query_request.name, (unsigned)query_request.type,
                         query_request.unicast_response ? 1u : 0u, (unsigned)query_dns_length,
                         (unsigned)query_frame_length, esp_err_to_name(query_result));
            }
        }
#endif
        uint16_t ns_wifi_sequence = 0;
        uint16_t ns_awdl_sequence = 0;
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
        awdl_txseq_lock();
#endif
        take_sequence_pair(&wifi_sequence, &awdl_sequence, &ns_wifi_sequence, &ns_awdl_sequence);
        const size_t ns_length = awdl_build_neighbor_solicitation(
            ns_frame, sizeof(ns_frame), self_mac, peer.mac, ns_wifi_sequence, ns_awdl_sequence);
        const esp_err_t ns_result = ns_length == 0
            ? ESP_ERR_INVALID_SIZE
            : esp_wifi_80211_tx(AWDL_RAW_TX_IFACE, ns_frame, (int)ns_length,
                                AWDL_RAW_TX_SYS_SEQ);
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
        awdl_txseq_unlock();
#endif
        record_tx(false, true, ns_result);

        vTaskDelay(pdMS_TO_TICKS(DATA_GAP_MS));
        ++echo_sequence;
        uint16_t echo_wifi_sequence = 0;
        uint16_t echo_awdl_sequence = 0;
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
        awdl_txseq_lock();
#endif
        take_sequence_pair(&wifi_sequence, &awdl_sequence, &echo_wifi_sequence, &echo_awdl_sequence);
        const size_t echo_length = awdl_build_echo_request(
            echo_frame, sizeof(echo_frame), self_mac, peer.mac, echo_wifi_sequence, echo_awdl_sequence,
            identifier, echo_sequence);
        const esp_err_t echo_result = echo_length == 0
            ? ESP_ERR_INVALID_SIZE
            : esp_wifi_80211_tx(AWDL_RAW_TX_IFACE, echo_frame, (int)echo_length,
                                AWDL_RAW_TX_SYS_SEQ);
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
        awdl_txseq_unlock();
#endif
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
#if CONFIG_BRIDGE_AIRDROP_RANDOM_SERVICE_ID
    uint8_t service_bytes[6] = {0};
    bool service_nonzero = false;
    while (!service_nonzero) {
        for (unsigned i = 0; i < sizeof(service_bytes); ++i) {
            service_bytes[i] = (uint8_t)(esp_random() & 0xffu);
            service_nonzero = service_nonzero || service_bytes[i] != 0;
        }
    }
    airdrop_advert_service_id(service_bytes, advert.service_id);
#else
    airdrop_advert_service_id(self_mac, advert.service_id);
#endif
    awdl_link_local_from_mac(self_mac, advert.ipv6);
#endif
    echo.initialized = true;
    portEXIT_CRITICAL(&echo_lock);

#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
    // Start the shared allocator at the same zero base as echo_task's legacy
    // counters. Tasks are created below, so no concurrent reservation yet.
    awdl_txseq_reset(0, 0);
    ESP_LOGI(TAG, "AWDL-TXSEQ mode=unified wifi_start=0 awdl_start=0");
#endif
#if CONFIG_BRIDGE_AIRDROP_ADVERTISE
    if (advert_mutex == NULL) {
        advert_mutex = xSemaphoreCreateMutex();
    }
    if (advert_mutex == NULL ||
        xTaskCreate(mdns_responder_task, "mdns_responder", MDNS_TASK_STACK, NULL, 7, NULL) != pdPASS) {
        portENTER_CRITICAL(&echo_lock);
        echo.initialized = false;
        portEXIT_CRITICAL(&echo_lock);
        return ESP_ERR_NO_MEM;
    }
#if CONFIG_BRIDGE_AIRDROP_MDNS_ASYNC_LOGS
    mdns_debug_queue = xQueueCreate(MDNS_DEBUG_QUEUE_DEPTH, sizeof(mdns_debug_event_t));
    if (mdns_debug_queue == NULL ||
        xTaskCreate(mdns_debug_task, "mdns_debug", 4096, NULL, 1, NULL) != pdPASS) {
        ESP_LOGE(TAG, "AWDL-MDNS-ASYNC init failed");
        portENTER_CRITICAL(&echo_lock);
        echo.initialized = false;
        portEXIT_CRITICAL(&echo_lock);
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "AWDL-MDNS-ASYNC ready=1 depth=%u line=%u priority=1",
             (unsigned)MDNS_DEBUG_QUEUE_DEPTH, (unsigned)MDNS_DEBUG_LINE_MAX);
#endif
#endif
#if CONFIG_BRIDGE_AIRDROP_CADENCE_V2
    {
#if CONFIG_BRIDGE_AIRDROP_ADVERTISE
        const char *cadence_instance = advert.service_id;
#else
        char cadence_instance[13];
        snprintf(cadence_instance, sizeof(cadence_instance),
                 "%02x%02x%02x%02x%02x%02x", self_mac[0], self_mac[1], self_mac[2],
                 self_mac[3], self_mac[4], self_mac[5]);
#endif
        const esp_err_t cadence_result = awdl_cadence_start(self_mac, cadence_instance);
        if (cadence_result != ESP_OK) {
            ESP_LOGE(TAG, "AWDL-CADENCE-V2 start failed: %s",
                     esp_err_to_name(cadence_result));
            portENTER_CRITICAL(&echo_lock);
            echo.initialized = false;
            portEXIT_CRITICAL(&echo_lock);
            return cadence_result;
        }
    }
#endif
    if (xTaskCreate(echo_task, "awdl_echo", ECHO_TASK_STACK, NULL, ECHO_TASK_PRIORITY, NULL) != pdPASS) {
        portENTER_CRITICAL(&echo_lock);
        echo.initialized = false;
        portEXIT_CRITICAL(&echo_lock);
        return ESP_ERR_NO_MEM;
    }
#if CONFIG_BRIDGE_AIRDROP_NETIF && CONFIG_BRIDGE_AIRDROP_NETIF_TX_BATCH && \
    CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
    if (xTaskCreate(tx_drain_task, "awdl_txdrain", TX_DRAIN_TASK_STACK, NULL,
                    TX_DRAIN_TASK_PRIORITY, &tx_drain_task_handle) != pdPASS) {
        ESP_LOGE(TAG, "AWDL-TX-DRAIN task creation failed");
        portENTER_CRITICAL(&echo_lock);
        echo.initialized = false;
        portEXIT_CRITICAL(&echo_lock);
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "AWDL-TX-DRAIN ready=1 mode=window-notify tail_guard_us=%u",
             (unsigned)TX_DRAIN_TAIL_GUARD_US);
#endif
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
