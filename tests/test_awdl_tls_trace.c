#include "awdl_tls_trace.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(condition)                                                                         \
    do {                                                                                         \
        if (!(condition)) {                                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                          \
            ++failures;                                                                          \
        }                                                                                        \
    } while (0)

static void put_be16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static void put_be32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static size_t build_ipv6_tcp(uint8_t *packet, size_t capacity, uint16_t src_port,
                             uint16_t dst_port, uint32_t seq, uint32_t ack, uint8_t flags,
                             const uint8_t *payload, size_t payload_len,
                             size_t tcp_header_len)
{
    if (tcp_header_len < 20 || tcp_header_len > 60 || tcp_header_len % 4 != 0 ||
        capacity < 40 + tcp_header_len + payload_len) {
        return 0;
    }
    const size_t ip_payload_len = tcp_header_len + payload_len;
    memset(packet, 0, 40 + ip_payload_len);
    packet[0] = 0x60;
    put_be16(packet + 4, (uint16_t)ip_payload_len);
    packet[6] = 6;
    packet[7] = 64;
    packet[8] = 0xfe;
    packet[9] = 0x80;
    packet[23] = 0x01;
    packet[24] = 0xfe;
    packet[25] = 0x80;
    packet[39] = 0x02;
    uint8_t *tcp = packet + 40;
    put_be16(tcp, src_port);
    put_be16(tcp + 2, dst_port);
    put_be32(tcp + 4, seq);
    put_be32(tcp + 8, ack);
    tcp[12] = (uint8_t)((tcp_header_len / 4) << 4);
    tcp[13] = flags;
    tcp[14] = 0xff;
    tcp[15] = 0xff;
    if (payload_len != 0 && payload != NULL) {
        memcpy(tcp + tcp_header_len, payload, payload_len);
    }
    return 40 + ip_payload_len;
}

static size_t build_ethernet(uint8_t *frame, size_t capacity, const uint8_t *ipv6,
                             size_t ipv6_len)
{
    if (capacity < 14 + ipv6_len) {
        return 0;
    }
    memset(frame, 0, 14);
    frame[0] = 0x02;
    frame[5] = 0x01;
    frame[6] = 0x02;
    frame[11] = 0x02;
    frame[12] = 0x86;
    frame[13] = 0xdd;
    memcpy(frame + 14, ipv6, ipv6_len);
    return 14 + ipv6_len;
}

static const uint8_t client_hello[] = {
    0x16, 0x03, 0x01, 0x00, 0x06, 0x01, 0x00, 0x00, 0x02, 0x03, 0x03,
};
static const uint8_t server_hello[] = {
    0x16, 0x03, 0x03, 0x00, 0x04, 0x02, 0x00, 0x00, 0x00,
};
static const uint8_t application_data[] = {
    0x17, 0x03, 0x03, 0x00, 0x02, 0xaa, 0xbb,
};

static void test_parsers(void)
{
    uint8_t ipv6[256];
    uint8_t ethernet[320];
    awdl_tls_trace_tcp_t tcp;

    const size_t server_len = build_ipv6_tcp(
        ipv6, sizeof(ipv6), 8771, 50000, 0x11223344u, 0x55667788u, 0x18,
        server_hello, sizeof(server_hello), 32);
    CHECK(server_len == 40 + 32 + sizeof(server_hello));
    const size_t frame_len = build_ethernet(ethernet, sizeof(ethernet), ipv6, server_len);
    CHECK(frame_len == 14 + server_len);
    CHECK(awdl_tls_trace_parse_ethernet(ethernet, frame_len, &tcp));
    CHECK(tcp.src_port == 8771);
    CHECK(tcp.dst_port == 50000);
    CHECK(tcp.seq == 0x11223344u);
    CHECK(tcp.ack == 0x55667788u);
    CHECK(tcp.flags == 0x18);
    CHECK(tcp.payload_len == sizeof(server_hello));
    CHECK(tcp.tls_type == 0x16);
    CHECK(tcp.tls_handshake_type == 0x02);
    CHECK(tcp.payload == ethernet + 14 + 40 + 32);

    const size_t client_len = build_ipv6_tcp(
        ipv6, sizeof(ipv6), 50000, 8771, 0x55667789u, 0x11223345u, 0x18,
        client_hello, sizeof(client_hello), 20);
    CHECK(awdl_tls_trace_parse_ipv6_tcp(ipv6, client_len, &tcp));
    CHECK(tcp.src_port == 50000);
    CHECK(tcp.dst_port == 8771);
    CHECK(tcp.payload_len == sizeof(client_hello));
    CHECK(tcp.tls_type == 0x16);
    CHECK(tcp.tls_handshake_type == 0x01);

    const size_t app_len = build_ipv6_tcp(
        ipv6, sizeof(ipv6), 50000, 8771, 1, 2, 0x18, application_data,
        sizeof(application_data), 20);
    CHECK(awdl_tls_trace_parse_ipv6_tcp(ipv6, app_len, &tcp));
    CHECK(tcp.tls_type == 0x17);
    CHECK(tcp.tls_handshake_type == 0);

    const size_t ack_len = build_ipv6_tcp(ipv6, sizeof(ipv6), 50000, 8771, 9, 0x11223350u,
                                          0x10, NULL, 0, 20);
    CHECK(awdl_tls_trace_parse_ipv6_tcp(ipv6, ack_len, &tcp));
    CHECK(tcp.flags == 0x10);
    CHECK(tcp.payload_len == 0);
    CHECK(tcp.tls_type == 0);
    CHECK(tcp.ack == 0x11223350u);

    CHECK(!awdl_tls_trace_parse_ipv6_tcp(NULL, 0, &tcp));
    CHECK(!awdl_tls_trace_parse_ipv6_tcp(ipv6, 39, &tcp));
    CHECK(!awdl_tls_trace_parse_ipv6_tcp(ipv6, ack_len, NULL));

    ipv6[0] = 0x40;
    CHECK(!awdl_tls_trace_parse_ipv6_tcp(ipv6, ack_len, &tcp));
    ipv6[0] = 0x60;
    ipv6[6] = 17;
    CHECK(!awdl_tls_trace_parse_ipv6_tcp(ipv6, ack_len, &tcp));
    ipv6[6] = 6;
    put_be16(ipv6 + 4, 0xffff);
    CHECK(!awdl_tls_trace_parse_ipv6_tcp(ipv6, ack_len, &tcp));
    put_be16(ipv6 + 4, 20);
    ipv6[40 + 12] = 0x40;
    CHECK(!awdl_tls_trace_parse_ipv6_tcp(ipv6, ack_len, &tcp));
    ipv6[40 + 12] = 0xf0;
    CHECK(!awdl_tls_trace_parse_ipv6_tcp(ipv6, ack_len, &tcp));

    put_be16(ethernet + 12, 0x0800);
    CHECK(!awdl_tls_trace_parse_ethernet(ethernet, frame_len, &tcp));
    CHECK(!awdl_tls_trace_parse_ethernet(ethernet, 13, &tcp));
    CHECK(!awdl_tls_trace_parse_ethernet(NULL, 0, &tcp));
}

static void test_trace_sequence(void)
{
    uint8_t ipv6[256];
    uint8_t ethernet[320];
    awdl_tls_trace_tcp_t tcp;
    awdl_tls_trace_event_t events[AWDL_TLS_TRACE_CAPACITY];
    char line[256];

    awdl_tls_trace_reset();
    CHECK(!awdl_tls_trace_handshake_active());
    CHECK(awdl_tls_trace_snapshot(events, AWDL_TLS_TRACE_CAPACITY) == 0);
    CHECK(awdl_tls_trace_dropped_count() == 0);

    const size_t client_len = build_ipv6_tcp(
        ipv6, sizeof(ipv6), 50000, 8771, 2001, 1001, 0x18, client_hello,
        sizeof(client_hello), 32);
    awdl_tls_trace_observe_rx_frame(ipv6, client_len, 1000000, 8771);
    CHECK(awdl_tls_trace_handshake_active());
    awdl_tls_trace_record_injected(ipv6, client_len, 1000040, 8771, 0);

    const size_t server_len = build_ipv6_tcp(
        ipv6, sizeof(ipv6), 8771, 50000, 5000, 2011, 0x18, server_hello,
        sizeof(server_hello), 32);
    const size_t frame_len = build_ethernet(ethernet, sizeof(ethernet), ipv6, server_len);
    CHECK(awdl_tls_trace_parse_ethernet(ethernet, frame_len, &tcp));
    awdl_tls_trace_observe_tx_enqueue(ethernet, frame_len, 1500000, 8771, 4);
    awdl_tls_trace_window_scheduled(2000000, 65536);
    awdl_tls_trace_window_ready(2000000, 2000110, 65536);
    awdl_tls_trace_record_tx_radio(AWDL_TLS_TRACE_TX_RADIO_PRE, &tcp, 2000120, 0, 8771);
    awdl_tls_trace_record_tx_radio(AWDL_TLS_TRACE_TX_RADIO_POST, &tcp, 2000300, 0, 8771);
    awdl_tls_trace_window_flush_end(2000400, 1);

    const size_t ack_len = build_ipv6_tcp(ipv6, sizeof(ipv6), 50000, 8771, 2011, 5009,
                                          0x10, NULL, 0, 20);
    awdl_tls_trace_observe_rx_frame(ipv6, ack_len, 2005000, 8771);
    awdl_tls_trace_record_tls_connected(2100000);
    CHECK(!awdl_tls_trace_handshake_active());
    awdl_tls_trace_window_ready(2000000, 2100010, 65536);
    awdl_tls_trace_record_tls_result(2200000, 0, true);

    const size_t count = awdl_tls_trace_snapshot(events, AWDL_TLS_TRACE_CAPACITY);
    CHECK(count == 11);
    if (count == 11) {
        CHECK(events[0].kind == AWDL_TLS_TRACE_RX_FRAME);
        CHECK(events[0].time_us == 1000000);
        CHECK(events[0].src_port == 50000 && events[0].dst_port == 8771);
        CHECK(events[0].seq == 2001 && events[0].ack == 1001);
        CHECK(events[0].tls_type == 0x16 && events[0].tls_handshake_type == 0x01);
        CHECK(events[1].kind == AWDL_TLS_TRACE_RX_INJECTED);
        CHECK(events[1].time_us == 1000040 && events[1].arg == 0);
        CHECK(events[2].kind == AWDL_TLS_TRACE_TX_ENQUEUE);
        CHECK(events[2].time_us == 1500000 && events[2].arg == 4);
        CHECK(events[2].window_start_us == 0 && events[2].window_len_us == 0);
        CHECK(events[2].src_port == 8771 && events[2].dst_port == 50000);
        CHECK(events[2].tls_type == 0x16 && events[2].tls_handshake_type == 0x02);
        CHECK(events[3].kind == AWDL_TLS_TRACE_WINDOW_SCHEDULED);
        CHECK(events[3].time_us == 2000000 && events[3].window_len_us == 65536);
        CHECK(events[4].kind == AWDL_TLS_TRACE_WINDOW_READY);
        CHECK(events[4].time_us == 2000110 && events[4].window_start_us == 2000000);
        CHECK(events[4].arg == 110);
        CHECK(events[5].kind == AWDL_TLS_TRACE_TX_RADIO_PRE);
        CHECK(events[5].time_us == 2000120 && events[5].window_start_us == 2000000);
        CHECK(events[5].window_len_us == 65536);
        CHECK(events[5].src_port == 8771 && events[5].dst_port == 50000);
        CHECK(events[5].tls_handshake_type == 0x02);
        CHECK(events[6].kind == AWDL_TLS_TRACE_TX_RADIO_POST);
        CHECK(events[6].time_us == 2000300 && events[6].arg == 0);
        CHECK(events[7].kind == AWDL_TLS_TRACE_WINDOW_FLUSH_END);
        CHECK(events[7].time_us == 2000400 && events[7].arg == 1);
        CHECK(events[7].window_start_us == 2000000 && events[7].window_len_us == 65536);
        CHECK(events[8].kind == AWDL_TLS_TRACE_RX_FRAME);
        CHECK(events[8].time_us == 2005000 && events[8].flags == 0x10);
        CHECK(events[8].ack == 5009 && events[8].payload_len == 0);
        CHECK(events[9].kind == AWDL_TLS_TRACE_TLS_CONNECTED);
        CHECK(events[9].time_us == 2100000);
        CHECK(events[10].kind == AWDL_TLS_TRACE_TLS_RESULT);
        CHECK(events[10].time_us == 2200000 && events[10].arg == 0);
    }

    CHECK(awdl_tls_trace_format_event(line, sizeof(line), &events[2]) != 0);
    CHECK(strstr(line, "t=1500000") != NULL);
    CHECK(strstr(line, "kind=ENQ") != NULL);
    CHECK(strstr(line, "arg=4") != NULL);
    CHECK(strstr(line, "src=8771") != NULL);
    CHECK(strstr(line, "dst=50000") != NULL);
    CHECK(strstr(line, "tls=0x16") != NULL);
    CHECK(strstr(line, "hs=0x02") != NULL);
    CHECK(awdl_tls_trace_format_event(line, sizeof(line), &events[4]) != 0);
    CHECK(strstr(line, "kind=WIN_READY") != NULL);
    CHECK(strstr(line, "win=2000000") != NULL);
    CHECK(strstr(line, "winlen=65536") != NULL);
    CHECK(strstr(line, "arg=110") != NULL);
    CHECK(awdl_tls_trace_format_event(line, sizeof(line), &events[10]) != 0);
    CHECK(strstr(line, "kind=TLS_END") != NULL);
    CHECK(strstr(line, "arg=0") != NULL);
}

static void test_filter_and_restart(void)
{
    uint8_t ipv6[256];
    awdl_tls_trace_event_t events[AWDL_TLS_TRACE_CAPACITY];
    char line[256];

    awdl_tls_trace_reset();
    const size_t other_len = build_ipv6_tcp(ipv6, sizeof(ipv6), 50000, 9999, 1, 0, 0x02,
                                            NULL, 0, 20);
    awdl_tls_trace_observe_rx_frame(ipv6, other_len, 100, 8771);
    CHECK(!awdl_tls_trace_handshake_active());
    CHECK(awdl_tls_trace_snapshot(events, AWDL_TLS_TRACE_CAPACITY) == 0);

    const size_t syn_len = build_ipv6_tcp(ipv6, sizeof(ipv6), 50001, 8771, 77, 0, 0x02,
                                          NULL, 0, 20);
    awdl_tls_trace_observe_rx_frame(ipv6, syn_len, 1000, 8771);
    CHECK(awdl_tls_trace_handshake_active());
    awdl_tls_trace_record_tls_result(2000, -80, false);
    CHECK(!awdl_tls_trace_handshake_active());
    const size_t count = awdl_tls_trace_snapshot(events, AWDL_TLS_TRACE_CAPACITY);
    CHECK(count == 2);
    if (count == 2) {
        CHECK(events[0].kind == AWDL_TLS_TRACE_RX_FRAME && events[0].flags == 0x02);
        CHECK(events[1].kind == AWDL_TLS_TRACE_TLS_RESULT);
        CHECK((int32_t)events[1].arg == -80);
        CHECK(awdl_tls_trace_format_event(line, sizeof(line), &events[1]) != 0);
        CHECK(strstr(line, "arg=-80") != NULL);
    }
}

static void test_bounded_ring(void)
{
    uint8_t ipv6[256];
    awdl_tls_trace_event_t events[AWDL_TLS_TRACE_CAPACITY];

    awdl_tls_trace_reset();
    const size_t client_len = build_ipv6_tcp(ipv6, sizeof(ipv6), 50000, 8771, 1, 0, 0x18,
                                             client_hello, sizeof(client_hello), 20);
    awdl_tls_trace_observe_rx_frame(ipv6, client_len, 1000, 8771);
    for (size_t i = 0; i < AWDL_TLS_TRACE_CAPACITY + 4; ++i) {
        awdl_tls_trace_window_ready(1000, 2000 + (uint64_t)i, 100);
    }
    const size_t count = awdl_tls_trace_snapshot(events, AWDL_TLS_TRACE_CAPACITY);
    CHECK(count == AWDL_TLS_TRACE_CAPACITY);
    CHECK(awdl_tls_trace_dropped_count() == 5);
    CHECK(events[0].kind == AWDL_TLS_TRACE_RX_FRAME);
    CHECK(events[0].time_us == 1000);
    CHECK(events[AWDL_TLS_TRACE_CAPACITY - 1].kind == AWDL_TLS_TRACE_WINDOW_READY);
    CHECK(events[AWDL_TLS_TRACE_CAPACITY - 1].time_us == 2000 + AWDL_TLS_TRACE_CAPACITY - 2);

    awdl_tls_trace_reset();
    CHECK(!awdl_tls_trace_handshake_active());
    CHECK(awdl_tls_trace_snapshot(events, AWDL_TLS_TRACE_CAPACITY) == 0);
    CHECK(awdl_tls_trace_dropped_count() == 0);
    CHECK(strcmp(awdl_tls_trace_kind_name(99), "UNKNOWN") == 0);
    CHECK(awdl_tls_trace_format_event(NULL, 0, &events[0]) == 0);
}

int main(void)
{
    test_parsers();
    test_trace_sequence();
    test_filter_and_restart();
    test_bounded_ring();
    if (failures != 0) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("awdl_tls_trace: all checks passed\n");
    return 0;
}
