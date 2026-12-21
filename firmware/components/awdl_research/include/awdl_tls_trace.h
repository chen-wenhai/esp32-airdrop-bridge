#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Bounded, low-overhead handshake timing evidence for the M4-B experiments.
// Events are kept in RAM and are printed only after a TLS connection ends, so
// UART output cannot block the handshake while the evidence is being captured.
#define AWDL_TLS_TRACE_CAPACITY 160

typedef enum {
    AWDL_TLS_TRACE_RX_FRAME = 1,
    AWDL_TLS_TRACE_RX_INJECTED = 2,
    AWDL_TLS_TRACE_TX_ENQUEUE = 3,
    AWDL_TLS_TRACE_TX_RADIO_PRE = 4,
    AWDL_TLS_TRACE_TX_RADIO_POST = 5,
    AWDL_TLS_TRACE_WINDOW_SCHEDULED = 6,
    AWDL_TLS_TRACE_WINDOW_READY = 7,
    AWDL_TLS_TRACE_WINDOW_FLUSH_END = 8,
    AWDL_TLS_TRACE_TLS_CONNECTED = 9,
    AWDL_TLS_TRACE_TLS_RESULT = 10,
} awdl_tls_trace_kind_t;

typedef struct {
    uint16_t src_port;
    uint16_t dst_port;
    uint32_t seq;
    uint32_t ack;
    uint8_t flags;
    uint16_t payload_len;
    uint8_t tls_type;
    uint8_t tls_handshake_type;
    const uint8_t *payload;
} awdl_tls_trace_tcp_t;

typedef struct {
    uint64_t time_us;
    uint64_t window_start_us;
    uint32_t seq;
    uint32_t ack;
    // Negative driver/result codes are preserved through this signed view.
    uint32_t arg;
    uint32_t window_len_us;
    uint16_t src_port;
    uint16_t dst_port;
    uint16_t payload_len;
    uint8_t kind;
    uint8_t flags;
    uint8_t tls_type;
    uint8_t tls_handshake_type;
} awdl_tls_trace_event_t;

// Pure C parsers used by both the firmware and the host test.
bool awdl_tls_trace_parse_ipv6_tcp(const uint8_t *packet, size_t length,
                                   awdl_tls_trace_tcp_t *out);
bool awdl_tls_trace_parse_ethernet(const uint8_t *frame, size_t length,
                                   awdl_tls_trace_tcp_t *out);

void awdl_tls_trace_reset(void);
bool awdl_tls_trace_handshake_active(void);

// Inbound IPv6/TCP observed in the Wi-Fi receive callback, before lwIP.
void awdl_tls_trace_observe_rx_frame(const uint8_t *ipv6_packet, size_t length,
                                     uint64_t observed_us, uint16_t local_port);
// Inbound frame handed to esp_netif_receive() by the netif RX task.
void awdl_tls_trace_record_injected(const uint8_t *ipv6_packet, size_t length,
                                    uint64_t time_us, uint16_t local_port, int result);
// lwIP driver_transmit() copied an Ethernet frame into the netif TX queue.
void awdl_tls_trace_observe_tx_enqueue(const uint8_t *ethernet_frame, size_t length,
                                       uint64_t time_us, uint16_t local_port,
                                       int queue_depth);
// Immediately before/after esp_wifi_80211_tx() for a queued frame.
void awdl_tls_trace_record_tx_radio(awdl_tls_trace_kind_t kind,
                                    const awdl_tls_trace_tcp_t *tcp, uint64_t time_us,
                                    int result, uint16_t local_port);

void awdl_tls_trace_window_scheduled(uint64_t scheduled_us, uint32_t window_len_us);
void awdl_tls_trace_window_ready(uint64_t scheduled_us, uint64_t actual_us,
                                 uint32_t window_len_us);
void awdl_tls_trace_window_flush_end(uint64_t time_us, size_t frames);

void awdl_tls_trace_record_tls_connected(uint64_t time_us);
void awdl_tls_trace_record_tls_result(uint64_t time_us, int status, bool tls_connected);
void awdl_tls_trace_dump(unsigned connection, int status, bool tls_connected);

size_t awdl_tls_trace_snapshot(awdl_tls_trace_event_t *out, size_t capacity);
uint32_t awdl_tls_trace_dropped_count(void);
const char *awdl_tls_trace_kind_name(uint8_t kind);
size_t awdl_tls_trace_format_event(char *out, size_t capacity,
                                   const awdl_tls_trace_event_t *event);
