#include "awdl_tls_trace.h"

#include <stdio.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#endif

#if !defined(ESP_PLATFORM) || CONFIG_BRIDGE_AIRDROP_TLS_TRACE

#ifdef ESP_PLATFORM
static const char *TAG = "awdl_tls_trace";
static portMUX_TYPE trace_lock = portMUX_INITIALIZER_UNLOCKED;
#define TRACE_ENTER() portENTER_CRITICAL(&trace_lock)
#define TRACE_EXIT() portEXIT_CRITICAL(&trace_lock)
#define TRACE_LOGI(...) ESP_LOGI(TAG, __VA_ARGS__)
#else
#define TRACE_ENTER() ((void)0)
#define TRACE_EXIT() ((void)0)
#define TRACE_LOGI(...) ((void)0)
#endif

static awdl_tls_trace_event_t trace_events[AWDL_TLS_TRACE_CAPACITY];
static size_t trace_count;
static uint32_t trace_dropped;
static bool trace_active;
static bool trace_dumping;
static uint64_t trace_window_start_us;
static uint32_t trace_window_len_us;

static uint16_t read_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)read_be16(p) << 16) | read_be16(p + 2);
}

static bool parse_tcp_from_ipv6(const uint8_t *ipv6, size_t length,
                                awdl_tls_trace_tcp_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (!ipv6 || length < 40 || (ipv6[0] >> 4) != 6 || ipv6[6] != 6) {
        return false;
    }
    const size_t ip_payload_len = read_be16(ipv6 + 4);
    if (ip_payload_len < 20 || 40 + ip_payload_len > length) {
        return false;
    }
    const uint8_t *tcp = ipv6 + 40;
    const size_t tcp_header_len = (size_t)(tcp[12] >> 4) * 4;
    if (tcp_header_len < 20 || tcp_header_len > ip_payload_len) {
        return false;
    }
    out->src_port = read_be16(tcp);
    out->dst_port = read_be16(tcp + 2);
    out->seq = read_be32(tcp + 4);
    out->ack = read_be32(tcp + 8);
    out->flags = tcp[13];
    out->payload_len = (uint16_t)(ip_payload_len - tcp_header_len);
    out->payload = tcp + tcp_header_len;
    if (out->payload_len >= 5 && out->payload[0] >= 0x14 && out->payload[0] <= 0x17 &&
        out->payload[1] == 0x03) {
        out->tls_type = out->payload[0];
        if (out->tls_type == 0x16 && out->payload_len >= 6) {
            out->tls_handshake_type = out->payload[5];
        }
    }
    return true;
}

bool awdl_tls_trace_parse_ipv6_tcp(const uint8_t *packet, size_t length,
                                   awdl_tls_trace_tcp_t *out)
{
    return parse_tcp_from_ipv6(packet, length, out);
}

bool awdl_tls_trace_parse_ethernet(const uint8_t *frame, size_t length,
                                   awdl_tls_trace_tcp_t *out)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!frame || length < 14 || read_be16(frame + 12) != 0x86dd) {
        return false;
    }
    return parse_tcp_from_ipv6(frame + 14, length - 14, out);
}

static void set_quiet(bool quiet)
{
#ifdef ESP_PLATFORM
#if CONFIG_BRIDGE_AIRDROP_HANDSHAKE_QUIET_LOGS
    static const char *const tags[] = {"awdl_echo", "awdl_netif", "wifi_manager", "bridge"};
    for (size_t i = 0; i < sizeof(tags) / sizeof(tags[0]); ++i) {
        esp_log_level_set(tags[i], quiet ? ESP_LOG_WARN : ESP_LOG_INFO);
    }
#else
    (void)quiet;
#endif
#else
    (void)quiet;
#endif
}

static void fill_tcp_event(awdl_tls_trace_event_t *event, awdl_tls_trace_kind_t kind,
                           const awdl_tls_trace_tcp_t *tcp, uint64_t time_us, int result)
{
    memset(event, 0, sizeof(*event));
    event->kind = (uint8_t)kind;
    event->time_us = time_us;
    event->arg = (uint32_t)result;
    event->src_port = tcp->src_port;
    event->dst_port = tcp->dst_port;
    event->seq = tcp->seq;
    event->ack = tcp->ack;
    event->flags = tcp->flags;
    event->payload_len = tcp->payload_len;
    event->tls_type = tcp->tls_type;
    event->tls_handshake_type = tcp->tls_handshake_type;
    if (kind == AWDL_TLS_TRACE_TX_RADIO_PRE || kind == AWDL_TLS_TRACE_TX_RADIO_POST) {
        event->window_start_us = trace_window_start_us;
        event->window_len_us = trace_window_len_us;
    }
}

static void append_event_locked(const awdl_tls_trace_event_t *event)
{
    if (trace_dumping) {
        return;
    }
    if (trace_count >= AWDL_TLS_TRACE_CAPACITY) {
        ++trace_dropped;
        return;
    }
    trace_events[trace_count++] = *event;
}

static void append_simple_event_locked(awdl_tls_trace_kind_t kind, uint64_t time_us,
                                       int result)
{
    awdl_tls_trace_event_t event;
    memset(&event, 0, sizeof(event));
    event.kind = (uint8_t)kind;
    event.time_us = time_us;
    event.arg = (uint32_t)result;
    if (kind == AWDL_TLS_TRACE_WINDOW_FLUSH_END) {
        event.window_start_us = trace_window_start_us;
        event.window_len_us = trace_window_len_us;
    }
    append_event_locked(&event);
}

void awdl_tls_trace_reset(void)
{
    TRACE_ENTER();
    trace_count = 0;
    trace_dropped = 0;
    trace_active = false;
    trace_dumping = false;
    trace_window_start_us = 0;
    trace_window_len_us = 0;
    TRACE_EXIT();
    set_quiet(false);
}

bool awdl_tls_trace_handshake_active(void)
{
    return trace_active;
}

void awdl_tls_trace_observe_rx_frame(const uint8_t *ipv6_packet, size_t length,
                                     uint64_t observed_us, uint16_t local_port)
{
    awdl_tls_trace_tcp_t tcp;
    if (!parse_tcp_from_ipv6(ipv6_packet, length, &tcp) || tcp.dst_port != local_port) {
        return;
    }
    bool became_active = false;
    awdl_tls_trace_event_t event;
    TRACE_ENTER();
    if (!trace_active && !trace_dumping) {
        trace_active = true;
        became_active = true;
    }
    fill_tcp_event(&event, AWDL_TLS_TRACE_RX_FRAME, &tcp, observed_us, 0);
    append_event_locked(&event);
    TRACE_EXIT();
    if (became_active) {
        set_quiet(true);
    }
}

void awdl_tls_trace_record_injected(const uint8_t *ipv6_packet, size_t length,
                                    uint64_t time_us, uint16_t local_port, int result)
{
    awdl_tls_trace_tcp_t tcp;
    if (!parse_tcp_from_ipv6(ipv6_packet, length, &tcp) || tcp.dst_port != local_port) {
        return;
    }
    awdl_tls_trace_event_t event;
    TRACE_ENTER();
    if (!trace_active || trace_dumping) {
        TRACE_EXIT();
        return;
    }
    fill_tcp_event(&event, AWDL_TLS_TRACE_RX_INJECTED, &tcp, time_us, result);
    append_event_locked(&event);
    TRACE_EXIT();
}

void awdl_tls_trace_observe_tx_enqueue(const uint8_t *ethernet_frame, size_t length,
                                       uint64_t time_us, uint16_t local_port,
                                       int queue_depth)
{
    awdl_tls_trace_tcp_t tcp;
    if (!awdl_tls_trace_parse_ethernet(ethernet_frame, length, &tcp) ||
        tcp.src_port != local_port) {
        return;
    }
    awdl_tls_trace_event_t event;
    TRACE_ENTER();
    if (!trace_active || trace_dumping) {
        TRACE_EXIT();
        return;
    }
    fill_tcp_event(&event, AWDL_TLS_TRACE_TX_ENQUEUE, &tcp, time_us, queue_depth);
    append_event_locked(&event);
    TRACE_EXIT();
}

void awdl_tls_trace_record_tx_radio(awdl_tls_trace_kind_t kind,
                                    const awdl_tls_trace_tcp_t *tcp, uint64_t time_us,
                                    int result, uint16_t local_port)
{
    if (!tcp || tcp->src_port != local_port ||
        (kind != AWDL_TLS_TRACE_TX_RADIO_PRE && kind != AWDL_TLS_TRACE_TX_RADIO_POST)) {
        return;
    }
    awdl_tls_trace_event_t event;
    TRACE_ENTER();
    if (!trace_active || trace_dumping) {
        TRACE_EXIT();
        return;
    }
    fill_tcp_event(&event, kind, tcp, time_us, result);
    append_event_locked(&event);
    TRACE_EXIT();
}

void awdl_tls_trace_window_scheduled(uint64_t scheduled_us, uint32_t window_len_us)
{
    TRACE_ENTER();
    if (!trace_active || trace_dumping) {
        TRACE_EXIT();
        return;
    }
    trace_window_start_us = scheduled_us;
    trace_window_len_us = window_len_us;
    awdl_tls_trace_event_t event;
    memset(&event, 0, sizeof(event));
    event.kind = (uint8_t)AWDL_TLS_TRACE_WINDOW_SCHEDULED;
    event.time_us = scheduled_us;
    event.window_start_us = scheduled_us;
    event.window_len_us = window_len_us;
    append_event_locked(&event);
    TRACE_EXIT();
}

void awdl_tls_trace_window_ready(uint64_t scheduled_us, uint64_t actual_us,
                                 uint32_t window_len_us)
{
    TRACE_ENTER();
    if (!trace_active || trace_dumping) {
        TRACE_EXIT();
        return;
    }
    trace_window_start_us = scheduled_us;
    trace_window_len_us = window_len_us;
    awdl_tls_trace_event_t event;
    memset(&event, 0, sizeof(event));
    event.kind = (uint8_t)AWDL_TLS_TRACE_WINDOW_READY;
    event.time_us = actual_us;
    event.window_start_us = scheduled_us;
    event.window_len_us = window_len_us;
    event.arg = actual_us >= scheduled_us ? (uint32_t)(actual_us - scheduled_us) : 0;
    append_event_locked(&event);
    TRACE_EXIT();
}

void awdl_tls_trace_window_flush_end(uint64_t time_us, size_t frames)
{
    TRACE_ENTER();
    if (!trace_active || trace_dumping) {
        TRACE_EXIT();
        return;
    }
    append_simple_event_locked(AWDL_TLS_TRACE_WINDOW_FLUSH_END, time_us, (int)frames);
    TRACE_EXIT();
}

void awdl_tls_trace_record_tls_connected(uint64_t time_us)
{
    TRACE_ENTER();
    append_simple_event_locked(AWDL_TLS_TRACE_TLS_CONNECTED, time_us, 0);
#if CONFIG_BRIDGE_AIRDROP_QUIET_HTTP_RESPONSE
    // Keep recording and suppressing critical-path INFO logs until the HTTP
    // reply has been submitted and record_tls_result() runs.
    const bool keep_active = trace_active;
#else
    const bool keep_active = false;
#endif
    if (!keep_active) {
        trace_active = false;
    }
    TRACE_EXIT();
    if (!keep_active) {
        set_quiet(false);
    }
}

void awdl_tls_trace_record_tls_result(uint64_t time_us, int status, bool tls_connected)
{
    TRACE_ENTER();
    trace_active = false;
    append_simple_event_locked(AWDL_TLS_TRACE_TLS_RESULT, time_us, status);
    TRACE_EXIT();
    set_quiet(false);
    (void)tls_connected;
}

const char *awdl_tls_trace_kind_name(uint8_t kind)
{
    switch ((awdl_tls_trace_kind_t)kind) {
    case AWDL_TLS_TRACE_RX_FRAME:
        return "RX";
    case AWDL_TLS_TRACE_RX_INJECTED:
        return "INJECT";
    case AWDL_TLS_TRACE_TX_ENQUEUE:
        return "ENQ";
    case AWDL_TLS_TRACE_TX_RADIO_PRE:
        return "TX_PRE";
    case AWDL_TLS_TRACE_TX_RADIO_POST:
        return "TX_POST";
    case AWDL_TLS_TRACE_WINDOW_SCHEDULED:
        return "WIN_SCHED";
    case AWDL_TLS_TRACE_WINDOW_READY:
        return "WIN_READY";
    case AWDL_TLS_TRACE_WINDOW_FLUSH_END:
        return "WIN_END";
    case AWDL_TLS_TRACE_TLS_CONNECTED:
        return "TLS_UP";
    case AWDL_TLS_TRACE_TLS_RESULT:
        return "TLS_END";
    default:
        return "UNKNOWN";
    }
}

static void format_u64(char *out, size_t capacity, uint64_t value)
{
    char digits[24];
    size_t count = 0;
    do {
        digits[count++] = (char)('0' + (value % 10));
        value /= 10;
    } while (value != 0 && count < sizeof(digits));
    size_t written = 0;
    while (count != 0 && written + 1 < capacity) {
        out[written++] = digits[--count];
    }
    if (capacity != 0) {
        out[written] = '\0';
    }
}

size_t awdl_tls_trace_format_event(char *out, size_t capacity,
                                   const awdl_tls_trace_event_t *event)
{
    if (!out || capacity == 0 || !event) {
        return 0;
    }
    char time_text[24];
    char window_text[24];
    format_u64(time_text, sizeof(time_text), event->time_us);
    format_u64(window_text, sizeof(window_text), event->window_start_us);
    const int written = snprintf(
        out, capacity,
        "TLS-TRACE t=%s kind=%s win=%s winlen=%lu arg=%ld src=%u dst=%u flags=0x%02x "
        "seq=%lu ack=%lu len=%u tls=0x%02x hs=0x%02x",
        time_text, awdl_tls_trace_kind_name(event->kind), window_text,
        (unsigned long)event->window_len_us,
        (long)(int32_t)event->arg, (unsigned)event->src_port, (unsigned)event->dst_port,
        (unsigned)event->flags, (unsigned long)event->seq, (unsigned long)event->ack,
        (unsigned)event->payload_len, (unsigned)event->tls_type,
        (unsigned)event->tls_handshake_type);
    if (written < 0) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)written < capacity ? (size_t)written : capacity - 1;
}

size_t awdl_tls_trace_snapshot(awdl_tls_trace_event_t *out, size_t capacity)
{
    if (!out || capacity == 0) {
        return 0;
    }
    TRACE_ENTER();
    const size_t copied = trace_count < capacity ? trace_count : capacity;
    if (copied != 0) {
        memcpy(out, trace_events, copied * sizeof(*out));
    }
    TRACE_EXIT();
    return copied;
}

uint32_t awdl_tls_trace_dropped_count(void)
{
    TRACE_ENTER();
    const uint32_t dropped = trace_dropped;
    TRACE_EXIT();
    return dropped;
}

void awdl_tls_trace_dump(unsigned connection, int status, bool tls_connected)
{
    TRACE_ENTER();
    trace_dumping = true;
    const size_t count = trace_count;
    const uint32_t dropped = trace_dropped;
    TRACE_EXIT();
    (void)connection;
    (void)status;
    (void)tls_connected;
    (void)dropped;
    TRACE_LOGI("TLS-TRACE-BEGIN connection=%u status=%d tls=%u events=%u dropped=%lu",
               connection, status, tls_connected ? 1u : 0u, (unsigned)count,
               (unsigned long)dropped);
    char line[256];
    for (size_t i = 0; i < count; ++i) {
        awdl_tls_trace_event_t event;
        TRACE_ENTER();
        event = trace_events[i];
        TRACE_EXIT();
        if (awdl_tls_trace_format_event(line, sizeof(line), &event) != 0) {
            TRACE_LOGI("%s", line);
        }
    }
    TRACE_LOGI("TLS-TRACE-END connection=%u events=%u dropped=%lu", connection,
               (unsigned)count, (unsigned long)dropped);
    TRACE_ENTER();
    trace_count = 0;
    trace_dropped = 0;
    trace_active = false;
    trace_window_start_us = 0;
    trace_window_len_us = 0;
    trace_dumping = false;
    TRACE_EXIT();
    set_quiet(false);
}

#endif
