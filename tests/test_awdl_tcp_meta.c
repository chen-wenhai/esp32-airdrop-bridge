#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "awdl_tcp_meta.h"

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "CHECK failed at line %d: %s\n", __LINE__, #condition); \
        return 1; \
    } \
} while (0)

enum {
    FRAME_BYTES = 14 + 40 + 20,
};

static void build_frame(uint8_t frame[FRAME_BYTES + 16], size_t *length,
                        uint16_t tcp_payload_len, const uint8_t *payload,
                        size_t payload_len, uint8_t tcp_flags,
                        uint16_t src_port, uint16_t dst_port)
{
    memset(frame, 0, FRAME_BYTES + 16);
    /* Ethernet: dst/src arbitrary, ethertype IPv6. */
    frame[12] = 0x86;
    frame[13] = 0xdd;
    uint8_t *ipv6 = frame + 14;
    ipv6[0] = 0x60;
    ipv6[4] = (uint8_t)(tcp_payload_len >> 8);
    ipv6[5] = (uint8_t)tcp_payload_len;
    ipv6[6] = 6;
    uint8_t *tcp = ipv6 + 40;
    tcp[0] = (uint8_t)(src_port >> 8);
    tcp[1] = (uint8_t)src_port;
    tcp[2] = (uint8_t)(dst_port >> 8);
    tcp[3] = (uint8_t)dst_port;
    tcp[4] = 0x12;
    tcp[5] = 0x34;
    tcp[6] = 0x56;
    tcp[7] = 0x78;
    tcp[12] = 0x50; /* 20-byte TCP header, no options. */
    tcp[13] = tcp_flags;
    if (payload_len != 0) {
        memcpy(tcp + 20, payload, payload_len);
    }
    *length = FRAME_BYTES + payload_len;
}

int main(void)
{
    uint8_t frame[FRAME_BYTES + 16];
    uint8_t payload[16] = {0};
    size_t length = 0;
    awdl_tcp_meta_t meta;
    memset(&meta, 0xA5, sizeof(meta));

    // Regression: a pure TCP ACK is exactly 74 bytes on Ethernet and must be
    // classified so the same-window post-flight path can transmit it.
    build_frame(frame, &length, 20, NULL, 0, 0x10, 8771, 61909);
    CHECK(length == 74);
    CHECK(awdl_tcp_parse_frame(frame, length, &meta));
    CHECK(meta.src_port == 8771);
    CHECK(meta.dst_port == 61909);
    CHECK(meta.seq == 0x12345678U);
    CHECK(meta.flags == 0x10);
    CHECK(meta.handshake_type == 0);

    // SYN has no payload as well; handshake classification remains zero.
    build_frame(frame, &length, 20, NULL, 0, 0x02, 8771, 50000);
    CHECK(awdl_tcp_parse_frame(frame, length, &meta));
    CHECK(meta.flags == 0x02 && meta.handshake_type == 0);
    CHECK(meta.dst_port == 50000);

    // TLS handshake type is parsed only when six payload bytes are present.
    payload[0] = 0x16;
    payload[1] = 0x03;
    payload[5] = 0x0c; // ServerKeyExchange
    build_frame(frame, &length, 20 + 6, payload, 6, 0x18, 8771, 50001);
    CHECK(awdl_tcp_parse_frame(frame, length, &meta));
    CHECK(meta.handshake_type == 0x0c);
    CHECK(awdl_tcp_is_server_flight_handshake(meta.handshake_type));
    CHECK(awdl_tcp_is_server_flight_handshake(0x02));
    CHECK(awdl_tcp_is_server_flight_handshake(0x0b));
    CHECK(awdl_tcp_is_server_flight_handshake(0x0e));
    CHECK(!awdl_tcp_is_server_flight_handshake(0x00));
    CHECK(!awdl_tcp_is_server_flight_handshake(0x10));

    // Shorter non-TLS payloads are valid TCP metadata but never a handshake.
    payload[0] = 0x16;
    payload[1] = 0x03;
    payload[5] = 0x0b;
    build_frame(frame, &length, 20 + 5, payload, 5, 0x18, 8771, 50002);
    CHECK(awdl_tcp_parse_frame(frame, length, &meta));
    CHECK(meta.handshake_type == 0);
    payload[0] = 0x17;
    build_frame(frame, &length, 20 + 6, payload, 6, 0x18, 8771, 50003);
    CHECK(awdl_tcp_parse_frame(frame, length, &meta));
    CHECK(meta.handshake_type == 0);

    // Malformed/truncated frames are rejected without reading past bounds.
    build_frame(frame, &length, 20, NULL, 0, 0x10, 8771, 50004);
    CHECK(!awdl_tcp_parse_frame(frame, 73, &meta));
    CHECK(!awdl_tcp_parse_frame(NULL, 74, &meta));
    CHECK(!awdl_tcp_parse_frame(frame, 74, NULL));
    frame[13] = 0xdc; // not IPv6
    CHECK(!awdl_tcp_parse_frame(frame, 74, &meta));
    build_frame(frame, &length, 20, NULL, 0, 0x10, 8771, 50004);
    frame[14] = 0x40; // IPv4 nibble, next header not TCP
    CHECK(!awdl_tcp_parse_frame(frame, 74, &meta));
    build_frame(frame, &length, 20, NULL, 0, 0x10, 8771, 50004);
    frame[14 + 6] = 17; // UDP next header
    CHECK(!awdl_tcp_parse_frame(frame, 74, &meta));
    build_frame(frame, &length, 20, NULL, 0, 0x10, 8771, 50004);
    frame[14 + 4] = 0x00;
    frame[14 + 5] = 19; // IP payload shorter than a minimum TCP header
    CHECK(!awdl_tcp_parse_frame(frame, 74, &meta));
    build_frame(frame, &length, 20, NULL, 0, 0x10, 8771, 50004);
    frame[14 + 4] = 0x00;
    frame[14 + 5] = 21; // claims more bytes than the Ethernet frame holds
    CHECK(!awdl_tcp_parse_frame(frame, 74, &meta));
    build_frame(frame, &length, 20, NULL, 0, 0x10, 8771, 50004);
    frame[14 + 40 + 12] = 0x40; // TCP data offset 4 (16 bytes) is invalid
    CHECK(!awdl_tcp_parse_frame(frame, 74, &meta));

    printf("awdl_tcp_meta: all checks passed\n");
    return 0;
}
