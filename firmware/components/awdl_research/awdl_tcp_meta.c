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
    out->record_type = 0;
    out->record_version_major = 0;
    out->record_version_minor = 0;
    out->tcp_payload_length = 0;
    out->seq = ((uint32_t)tcp[4] << 24) | ((uint32_t)tcp[5] << 16) |
               ((uint32_t)tcp[6] << 8) | tcp[7];
    const size_t payload_len = ip_payload_len - tcp_header_len;
    const uint8_t *payload = tcp + tcp_header_len;
    if (payload_len != 0) {
        out->record_type = payload[0];
        out->tcp_payload_length = (uint16_t)payload_len;
    }
    if (payload_len >= 2) {
        out->record_version_major = payload[1];
    }
    if (payload_len >= 3) {
        out->record_version_minor = payload[2];
    }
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

awdl_post_flight_record_t awdl_tcp_classify_post_flight(const awdl_tcp_meta_t *info,
                                                       bool ccs_seen,
                                                       bool finished_seen)
{
    if (info == NULL || finished_seen) {
        return AWDL_POST_FLIGHT_NONE;
    }
    if (!ccs_seen) {
        return info->record_type == 0x14 && info->tcp_payload_length == 6
                   ? AWDL_POST_FLIGHT_CCS
                   : AWDL_POST_FLIGHT_NONE;
    }
    // R6 uses TLS 1.2 AES-GCM: after the six-byte CCS, the encrypted Finished
    // record is 45 bytes total (5-byte TLS header + 8-byte explicit nonce +
    // 16-byte ciphertext + 16-byte tag). Keep a conservative 40..64 range so
    // the 96-byte plaintext ServerHello and larger flight records can never
    // be classified as Finished even if a ciphertext byte mimics a type.
    return info->record_type == 0x16 &&
                   info->record_version_major == 0x03 &&
                   info->record_version_minor == 0x03 &&
                   info->tcp_payload_length >= 40 &&
                   info->tcp_payload_length <= 64
               ? AWDL_POST_FLIGHT_FINISHED
               : AWDL_POST_FLIGHT_NONE;
}
