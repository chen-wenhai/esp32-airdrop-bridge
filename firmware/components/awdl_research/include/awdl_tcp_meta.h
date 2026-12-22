#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Pure C Ethernet/IPv6/TCP metadata classification used by awdl_netif's
// same-window post-flight fast path. Accepts ACK/SYN/FIN frames with no
// payload (minimum 74-byte Ethernet + IPv6 + TCP header) and only parses a
// TLS handshake type when at least six payload bytes are present.
typedef struct {
    uint8_t handshake_type;
    uint8_t flags;
    uint8_t record_type;
    uint8_t record_version_major;
    uint8_t record_version_minor;
    uint16_t src_port;
    uint16_t dst_port;
    uint16_t tcp_payload_length;
    uint32_t seq;
} awdl_tcp_meta_t;

typedef enum {
    AWDL_POST_FLIGHT_NONE = 0,
    AWDL_POST_FLIGHT_CCS,
    AWDL_POST_FLIGHT_FINISHED,
} awdl_post_flight_record_t;

bool awdl_tcp_parse_frame(const uint8_t *frame, size_t frame_length,
                          awdl_tcp_meta_t *out);
bool awdl_tcp_is_server_flight_handshake(uint8_t handshake_type);
awdl_post_flight_record_t awdl_tcp_classify_post_flight(const awdl_tcp_meta_t *info,
                                                       bool ccs_seen,
                                                       bool finished_seen);
