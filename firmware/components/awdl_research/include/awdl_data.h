#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AWDL_DATA_FRAME_MAX 1500
#define AWDL_ETHERNET_HEADER_BYTES 14

typedef struct {
    uint8_t destination[6];
    uint8_t source[6];
    uint16_t sequence;
    uint16_t ethertype;
    bool qos;
    bool amsdu;
    const uint8_t *payload;
    size_t payload_length;
} awdl_data_t;

typedef struct {
    uint8_t source[16];
    uint8_t destination[16];
    uint8_t next_header;
    uint8_t hop_limit;
    uint8_t icmp_type;
    uint8_t icmp_code;
    const uint8_t *icmp_payload;
    size_t icmp_payload_length;
} awdl_ipv6_t;

// RFC 4291 modified EUI-64 link-local address derived from a local MAC.
void awdl_link_local_from_mac(const uint8_t mac[6], uint8_t address[16]);

// Builds a non-QoS AWDL data frame carrying an IPv6 ICMPv6 Echo Request.
// Returns 0 when the buffer is too small or an argument is invalid.
size_t awdl_build_echo_request(uint8_t *frame, size_t capacity,
                               const uint8_t self_mac[6], const uint8_t target_mac[6],
                               uint16_t wifi_sequence, uint16_t awdl_sequence,
                               uint16_t identifier, uint16_t echo_sequence);

// Builds a non-QoS AWDL data frame carrying an IPv6 Neighbor Solicitation
// with source link-layer option.
size_t awdl_build_neighbor_solicitation(uint8_t *frame, size_t capacity,
                                        const uint8_t self_mac[6], const uint8_t target_mac[6],
                                        uint16_t wifi_sequence, uint16_t awdl_sequence);

// Builds a non-QoS AWDL data frame carrying an IPv6 UDP datagram with a
// computed UDP checksum. The whole 802.11 frame is written to `frame`.
size_t awdl_build_ipv6_udp_frame(uint8_t *frame, size_t capacity,
                                 const uint8_t self_mac[6], const uint8_t destination_mac[6],
                                 const uint8_t source_ip[16], const uint8_t destination_ip[16],
                                 uint16_t source_port, uint16_t destination_port,
                                 uint8_t hop_limit, uint16_t wifi_sequence,
                                 uint16_t awdl_sequence, const uint8_t *payload,
                                 size_t payload_length);

// Parses one AWDL data frame (non-QoS, QoS, or first A-MSDU subframe).
bool awdl_parse_data(const uint8_t *frame, size_t length, awdl_data_t *data);

// Parses the IPv6 header and ICMPv6 type/code from a decoded data frame.
bool awdl_parse_ipv6(const awdl_data_t *data, awdl_ipv6_t *ipv6);

// True when data is an Echo Reply from expected_source with matching id/seq.
bool awdl_matches_echo_reply(const awdl_data_t *data, const awdl_ipv6_t *ipv6,
                             const uint8_t expected_source[16],
                             uint16_t identifier, uint16_t echo_sequence);

// Converts a decoded AWDL data frame to an Ethernet frame for netif input.
bool awdl_data_to_ethernet(const awdl_data_t *data, uint8_t *ethernet,
                           size_t capacity, size_t *length);

// Wraps an Ethernet II IPv6 frame (destination/source MAC + 0x86dd + payload)
// in an AWDL non-QoS 802.11 data frame. The AWDL destination address is copied
// from the Ethernet destination and the source from self_mac. Returns the raw
// frame length, or 0 for invalid arguments/unsupported EtherType or capacity.
size_t awdl_build_data_from_ethernet(uint8_t *frame, size_t capacity,
                                     const uint8_t self_mac[6], uint16_t wifi_sequence,
                                     uint16_t awdl_sequence, const uint8_t *ethernet,
                                     size_t ethernet_length);
