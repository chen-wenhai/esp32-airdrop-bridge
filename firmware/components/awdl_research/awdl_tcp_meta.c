#include "awdl_tcp_meta.h"

enum {
    ETHERNET_HEADER_BYTES = 14,
    IPV6_HEADER_BYTES = 40,
    TCP_MIN_HEADER_BYTES = 20,
    TCP_HEADER_AND_PAYLOAD_MIN_BYTES = TCP_MIN_HEADER_BYTES + 6,
};

bool awdl_tcp_parse_frame(const uint8_t *frame, size_t frame_length,
                          awdl_tcp_meta_t *out)
{
    if (frame == NULL || out == NULL ||
        frame_length < ETHERNET_HEADER_BYTES + IPV6_HEADER_BYTES + TCP_MIN_HEADER_BYTES) {
        return false;
    }
    const uint8_t *ipv6 = frame + ETHERNET_HEADER_BYTES;
    if (frame[12] != 0x86 || frame[13] != 0xdd ||
        (ipv6[0] >> 4) != 6 || ipv6[6] != 6) {
        return false;
    }
    const size_t ip_payload_len = ((size_t)ipv6[4] << 8) | ipv6[5];
    if (ip_payload_len < TCP_MIN_HEADER_BYTES ||
        IPV6_HEADER_BYTES + ip_payload_len > frame_length - ETHERNET_HEADER_BYTES) {
        return false;
    }
    const uint8_t *tcp = ipv6 + IPV6_HEADER_BYTES;
    const size_t tcp_header_len = (size_t)(tcp[12] >> 4) * 4U;
    if (tcp_header_len < TCP_MIN_HEADER_BYTES || tcp_header_len > ip_payload_len) {
        return false;
    }
    out->handshake_type = 0;
    out->flags = tcp[13];
    out->src_port = (uint16_t)(((uint16_t)tcp[0] << 8) | tcp[1]);
    out->dst_port = (uint16_t)(((uint16_t)tcp[2] << 8) | tcp[3]);
    out->seq = ((uint32_t)tcp[4] << 24) | ((uint32_t)tcp[5] << 16) |
               ((uint32_t)tcp[6] << 8) | tcp[7];
    const size_t payload_len = ip_payload_len - tcp_header_len;
    const uint8_t *payload = tcp + tcp_header_len;
    if (payload_len < 6 || payload[0] != 0x16 || payload[1] != 0x03) {
        return true;
    }
    out->handshake_type = payload[5];
    return true;
}

bool awdl_tcp_is_server_flight_handshake(uint8_t handshake_type)
{
    return handshake_type == 0x02 || handshake_type == 0x0b ||
           handshake_type == 0x0c || handshake_type == 0x0e;
}
