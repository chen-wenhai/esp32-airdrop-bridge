#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <string.h>

#include "awdl_data.h"

static const uint8_t self_mac[6] = {0xf8, 0x5b, 0x1b, 0x92, 0x0e, 0x78};
static const uint8_t peer_mac[6] = {0x52, 0xf4, 0x36, 0xb8, 0xfd, 0xf5};

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] << 8) | p[1];
}

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t sum_bytes(uint32_t sum, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i += 2) {
        uint16_t word = (uint16_t)((uint16_t)p[i] << 8);
        if (i + 1 < n) {
            word |= p[i + 1];
        }
        sum += word;
    }
    return sum;
}

static uint16_t checksum(const uint8_t source[16], const uint8_t destination[16],
                         const uint8_t *icmp, size_t length)
{
    uint8_t pseudo[8] = {0, 0, 0, (uint8_t)length, 0, 0, 0, 58};
    uint32_t sum = sum_bytes(0, source, 16);
    sum = sum_bytes(sum, destination, 16);
    sum = sum_bytes(sum, pseudo, sizeof(pseudo));
    sum = sum_bytes(sum, icmp, length);
    while (sum >> 16) {
        sum = (sum & 0xffffu) + (sum >> 16);
    }
    return (uint16_t)~sum;
}

static void test_link_local(void)
{
    uint8_t address[16];
    static const uint8_t expected[16] = {
        0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0xfa, 0x5b, 0x1b, 0xff, 0xfe, 0x92, 0x0e, 0x78,
    };
    awdl_link_local_from_mac(self_mac, address);
    assert(memcmp(address, expected, 16) == 0);
}

static void test_echo_request(void)
{
    uint8_t frame[AWDL_DATA_FRAME_MAX];
    const uint16_t id = 0x1234;
    const uint16_t seq = 0x5678;
    const size_t length = awdl_build_echo_request(frame, sizeof(frame), self_mac, peer_mac,
                                                  0x123, 0x0042, id, seq);
    assert(length == 96);

    assert(frame[0] == 0x08 && frame[1] == 0);
    assert(memcmp(frame + 4, peer_mac, 6) == 0);
    assert(memcmp(frame + 10, self_mac, 6) == 0);
    static const uint8_t bssid[6] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};
    assert(memcmp(frame + 16, bssid, 6) == 0);
    assert(le16(frame + 22) == (uint16_t)((0x123u & 0xfffu) << 4));

    static const uint8_t llc[8] = {0xaa, 0xaa, 0x03, 0x00, 0x17, 0xf2, 0x08, 0x00};
    assert(memcmp(frame + 24, llc, 8) == 0);
    // AWDL data header: version/type, sequence, reserved, EtherType IPv6.
    assert(frame[32] == 0x03 && frame[33] == 0x04);
    assert(le16(frame + 34) == 0x0042);
    assert(frame[36] == 0 && frame[37] == 0);
    assert(be16(frame + 38) == 0x86dd);

    const uint8_t *ipv6 = frame + 40;
    assert(ipv6[0] == 0x60 && ipv6[6] == 58 && ipv6[7] == 64);
    assert(be16(ipv6 + 4) == 16);
    uint8_t self_ip[16];
    uint8_t peer_ip[16];
    awdl_link_local_from_mac(self_mac, self_ip);
    awdl_link_local_from_mac(peer_mac, peer_ip);
    assert(memcmp(ipv6 + 8, self_ip, 16) == 0);
    assert(memcmp(ipv6 + 24, peer_ip, 16) == 0);

    const uint8_t *icmp = ipv6 + 40;
    assert(icmp[0] == 128 && icmp[1] == 0);
    assert(checksum(self_ip, peer_ip, icmp, 16) == 0);
    assert(be16(icmp + 4) == id && be16(icmp + 6) == seq);
    assert(memcmp(icmp + 8, "S3Bridge", 8) == 0);

    awdl_data_t data;
    awdl_ipv6_t parsed;
    assert(awdl_parse_data(frame, length, &data));
    assert(!data.qos && !data.amsdu && data.ethertype == 0x86dd && data.sequence == 0x0042);
    assert(data.payload_length == 56);
    assert(memcmp(data.source, self_mac, 6) == 0 && memcmp(data.destination, peer_mac, 6) == 0);
    assert(awdl_parse_ipv6(&data, &parsed));
    assert(parsed.next_header == 58 && parsed.hop_limit == 64);
    assert(parsed.icmp_type == 128 && parsed.icmp_code == 0 && parsed.icmp_payload_length == 12);
    assert(be16(parsed.icmp_payload) == id && be16(parsed.icmp_payload + 2) == seq);
    // A request is not a matching Echo Reply.
    assert(!awdl_matches_echo_reply(&data, &parsed, peer_ip, id, seq));
}

static void test_echo_reply_match(void)
{
    uint8_t frame[AWDL_DATA_FRAME_MAX];
    assert(awdl_build_echo_request(frame, sizeof(frame), self_mac, peer_mac,
                                   7, 8, 0xabcd, 0x0003) == 96);
    uint8_t *icmp = frame + 80;
    icmp[0] = 129; // Echo Reply.
    icmp[2] = 0;
    icmp[3] = 0;
    uint8_t peer_ip[16];
    uint8_t self_ip[16];
    awdl_link_local_from_mac(peer_mac, peer_ip);
    awdl_link_local_from_mac(self_mac, self_ip);
    // A reply travels from the peer to the local address: swap the IPv6
    // source/destination fields of the request before recomputing ICMPv6 sum.
    memcpy(frame + 48, peer_ip, 16);
    memcpy(frame + 64, self_ip, 16);
    const uint16_t sum = checksum(peer_ip, self_ip, icmp, 16);
    icmp[2] = (uint8_t)(sum >> 8);
    icmp[3] = (uint8_t)sum;
    assert(checksum(peer_ip, self_ip, icmp, 16) == 0);

    awdl_data_t data;
    awdl_ipv6_t parsed;
    assert(awdl_parse_data(frame, 96, &data));
    assert(awdl_parse_ipv6(&data, &parsed));
    assert(awdl_matches_echo_reply(&data, &parsed, peer_ip, 0xabcd, 3));
    assert(!awdl_matches_echo_reply(&data, &parsed, peer_ip, 0xabcd, 4));
    assert(!awdl_matches_echo_reply(&data, &parsed, self_ip, 0xabcd, 3));
    uint8_t bad[16];
    memcpy(bad, peer_ip, 16);
    bad[15] ^= 1;
    assert(!awdl_matches_echo_reply(&data, &parsed, bad, 0xabcd, 3));
}

static void test_neighbor_solicitation(void)
{
    uint8_t frame[AWDL_DATA_FRAME_MAX];
    const size_t length = awdl_build_neighbor_solicitation(frame, sizeof(frame), self_mac,
                                                           peer_mac, 1, 2);
    assert(length == 112);
    awdl_data_t data;
    awdl_ipv6_t parsed;
    assert(awdl_parse_data(frame, length, &data));
    assert(awdl_parse_ipv6(&data, &parsed));
    assert(parsed.next_header == 58 && parsed.hop_limit == 255);
    assert(parsed.icmp_type == 135 && parsed.icmp_code == 0);
    assert(parsed.icmp_payload_length == 28);
    uint8_t self_ip[16];
    uint8_t peer_ip[16];
    awdl_link_local_from_mac(self_mac, self_ip);
    awdl_link_local_from_mac(peer_mac, peer_ip);
    const uint8_t *icmp = frame + 80;
    assert(checksum(self_ip, peer_ip, icmp, 32) == 0);
    assert(memcmp(icmp + 8, peer_ip, 16) == 0);
    // Source link-layer address option carries the local MAC.
    assert(icmp[24] == 1 && icmp[25] == 1 && memcmp(icmp + 26, self_mac, 6) == 0);
}

static void test_qos_and_amsdu(void)
{
    uint8_t request[96];
    assert(awdl_build_echo_request(request, sizeof(request), self_mac, peer_mac, 1, 2, 9, 1) == 96);

    // QoS data without A-MSDU: 24-byte header, 2-byte QoS control, then MSDU.
    uint8_t qos_frame[98];
    memcpy(qos_frame, request, 24);
    qos_frame[0] = 0x88;
    qos_frame[24] = 0;
    qos_frame[25] = 0;
    memcpy(qos_frame + 26, request + 24, 72);
    awdl_data_t data;
    awdl_ipv6_t parsed;
    assert(awdl_parse_data(qos_frame, sizeof(qos_frame), &data));
    assert(data.qos && !data.amsdu && data.ethertype == 0x86dd);
    assert(memcmp(data.source, self_mac, 6) == 0 && memcmp(data.destination, peer_mac, 6) == 0);
    assert(awdl_parse_ipv6(&data, &parsed) && parsed.icmp_type == 128);

    // QoS A-MSDU: QoS control has the A-MSDU-present bit; the 14-byte
    // subframe header supplies its own DA/SA and length.
    uint8_t amsdu_frame[26 + 14 + 72];
    memset(amsdu_frame, 0, sizeof(amsdu_frame));
    memcpy(amsdu_frame, request, 24);
    amsdu_frame[0] = 0x88;
    amsdu_frame[24] = 0x80;
    memcpy(amsdu_frame + 26, peer_mac, 6);
    memcpy(amsdu_frame + 32, self_mac, 6);
    amsdu_frame[26 + 12] = 0;
    amsdu_frame[26 + 13] = 72;
    memcpy(amsdu_frame + 26 + 14, request + 24, 72);
    assert(awdl_parse_data(amsdu_frame, sizeof(amsdu_frame), &data));
    assert(data.qos && data.amsdu && data.ethertype == 0x86dd);
    assert(memcmp(data.source, self_mac, 6) == 0 && memcmp(data.destination, peer_mac, 6) == 0);
    assert(awdl_parse_ipv6(&data, &parsed) && parsed.icmp_type == 128);
}

static void test_rejects(void)
{
    uint8_t frame[96];
    assert(awdl_build_echo_request(frame, sizeof(frame), self_mac, peer_mac, 1, 2, 3, 4) == 96);
    awdl_data_t data;
    awdl_ipv6_t parsed;
    assert(!awdl_parse_data(frame, 23, &data));
    assert(awdl_parse_data(frame, 96, &data) == true);
    frame[0] = 0xd0; // Management frame, not data.
    assert(!awdl_parse_data(frame, 96, &data));
    frame[0] = 0x88; // QoS frame needs two more bytes.
    assert(!awdl_parse_data(frame, 24, &data));
    frame[0] = 0x88;
    frame[24] = 0x80;
    assert(!awdl_parse_data(frame, 26 + 10, &data));
    // A-MSDU length larger than available payload.
    uint8_t amsdu[26 + 14 + 8];
    memset(amsdu, 0, sizeof(amsdu));
    memcpy(amsdu, frame, 24);
    amsdu[0] = 0x88;
    amsdu[24] = 0x80;
    amsdu[38] = 0xff;
    amsdu[39] = 0xff;
    assert(!awdl_parse_data(amsdu, sizeof(amsdu), &data));
    // Wrong BSSID is not AWDL data.
    frame[0] = 0x08;
    frame[16] ^= 0xff;
    assert(!awdl_parse_data(frame, 96, &data));
    frame[16] ^= 0xff;

    // Rebuild a valid request before checking IPv6 header handling.
    assert(awdl_build_echo_request(frame, sizeof(frame), self_mac, peer_mac, 1, 2, 3, 4) == 96);
    assert(awdl_parse_data(frame, 96, &data));
    assert(awdl_parse_ipv6(&data, &parsed));
    frame[38] = 0x88;
    frame[39] = 0xb5; // Not IPv6.
    assert(awdl_parse_data(frame, 96, &data));
    assert(!awdl_parse_ipv6(&data, &parsed));
}

static void test_ethernet(void)
{
    uint8_t frame[96];
    uint8_t ethernet[128];
    size_t length = 0;
    assert(awdl_build_echo_request(frame, sizeof(frame), self_mac, peer_mac, 1, 2, 9, 1) == 96);
    awdl_data_t data;
    assert(awdl_parse_data(frame, 96, &data));
    assert(awdl_data_to_ethernet(&data, ethernet, sizeof(ethernet), &length));
    assert(length == 70);
    assert(memcmp(ethernet, peer_mac, 6) == 0 && memcmp(ethernet + 6, self_mac, 6) == 0);
    assert(ethernet[12] == 0x86 && ethernet[13] == 0xdd);
    assert(memcmp(ethernet + 14, frame + 40, 56) == 0);
    assert(!awdl_data_to_ethernet(&data, ethernet, 69, &length));
    assert(awdl_build_echo_request(frame, 95, self_mac, peer_mac, 1, 2, 3, 4) == 0);
    assert(awdl_build_echo_request(NULL, 96, self_mac, peer_mac, 1, 2, 3, 4) == 0);
}

static void test_ethernet_to_awdl(void)
{
    uint8_t ethernet[AWDL_ETHERNET_HEADER_BYTES + 40];
    memset(ethernet, 0, sizeof(ethernet));
    memcpy(ethernet, peer_mac, 6);
    memcpy(ethernet + 6, self_mac, 6);
    ethernet[12] = 0x86;
    ethernet[13] = 0xdd;
    ethernet[14] = 0x60;
    for (size_t i = 15; i < sizeof(ethernet); ++i) {
        ethernet[i] = (uint8_t)(i * 3 + 1);
    }
    uint8_t raw[AWDL_DATA_FRAME_MAX];
    const size_t length = awdl_build_data_from_ethernet(
        raw, sizeof(raw), self_mac, 0x456, 0x789, ethernet, sizeof(ethernet));
    assert(length == sizeof(ethernet) + 26);
    awdl_data_t decoded;
    assert(awdl_parse_data(raw, length, &decoded));
    assert(memcmp(decoded.destination, peer_mac, 6) == 0);
    assert(memcmp(decoded.source, self_mac, 6) == 0);
    assert(decoded.ethertype == 0x86dd && decoded.sequence == 0x789 && !decoded.qos);
    assert(decoded.payload_length == 40);
    assert(memcmp(decoded.payload, ethernet + 14, 40) == 0);
    // The inverse conversion reproduces the Ethernet frame byte for byte.
    uint8_t roundtrip[128];
    size_t roundtrip_length = 0;
    assert(awdl_data_to_ethernet(&decoded, roundtrip, sizeof(roundtrip), &roundtrip_length));
    assert(roundtrip_length == sizeof(ethernet));
    assert(memcmp(roundtrip, ethernet, sizeof(ethernet)) == 0);

    // Capacity and EtherType validation.
    assert(awdl_build_data_from_ethernet(raw, length - 1, self_mac, 1, 2, ethernet,
                                         sizeof(ethernet)) == 0);
    ethernet[13] = 0x00;
    assert(awdl_build_data_from_ethernet(raw, sizeof(raw), self_mac, 1, 2, ethernet,
                                         sizeof(ethernet)) == 0);
    ethernet[13] = 0xdd;
    assert(awdl_build_data_from_ethernet(NULL, sizeof(raw), self_mac, 1, 2, ethernet,
                                         sizeof(ethernet)) == 0);
    assert(awdl_build_data_from_ethernet(raw, sizeof(raw), self_mac, 1, 2, ethernet, 13) == 0);
    // 24-byte 802.11 header + 8-byte LLC + 8-byte AWDL data header.
    const size_t maximum_payload = AWDL_DATA_FRAME_MAX - 24 - 16;
    assert(maximum_payload == 1460);
}

static void test_udp_frame(void)
{
    uint8_t frame[AWDL_DATA_FRAME_MAX];
    static const uint8_t payload[] = {1, 2, 3, 4, 5};
    static const uint8_t multicast_mac[6] = {0x33, 0x33, 0, 0, 0, 0xfb};
    static const uint8_t source_ip[16] = {
        0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0xfa, 0x5b, 0x1b, 0xff, 0xfe, 0x92, 0x0e, 0x78,
    };
    static const uint8_t destination_ip[16] = {
        0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xfb,
    };
    const size_t length = awdl_build_ipv6_udp_frame(
        frame, sizeof(frame), self_mac, multicast_mac, source_ip, destination_ip, 5353, 5353,
        255, 0x123, 0x42, payload, sizeof(payload));
    assert(length == 93);
    assert(frame[0] == 0x08 && memcmp(frame + 4, multicast_mac, 6) == 0);
    assert(memcmp(frame + 10, self_mac, 6) == 0);
    awdl_data_t data;
    awdl_ipv6_t ipv6;
    assert(awdl_parse_data(frame, length, &data));
    assert(memcmp(data.destination, multicast_mac, 6) == 0);
    assert(awdl_parse_ipv6(&data, &ipv6));
    assert(ipv6.next_header == 17 && ipv6.hop_limit == 255);
    assert(memcmp(ipv6.source, source_ip, 16) == 0);
    assert(memcmp(ipv6.destination, destination_ip, 16) == 0);
    const uint8_t *udp = data.payload + 40;
    assert(be16(udp) == 5353 && be16(udp + 2) == 5353);
    assert(be16(udp + 4) == 13);
    assert(be16(udp + 6) != 0);
    assert(memcmp(udp + 8, payload, sizeof(payload)) == 0);
    // Independent one's complement check over IPv6 pseudo header and UDP.
    uint32_t sum = 0;
    sum = sum_bytes(sum, source_ip, 16);
    sum = sum_bytes(sum, destination_ip, 16);
    static const uint8_t tail[8] = {0, 0, 0, 13, 0, 0, 0, 17};
    sum = sum_bytes(sum, tail, sizeof(tail));
    sum = sum_bytes(sum, udp, 13);
    while (sum >> 16) {
        sum = (sum & 0xffffu) + (sum >> 16);
    }
    assert(sum == 0xffffu);
    assert(awdl_build_ipv6_udp_frame(frame, 92, self_mac, multicast_mac, source_ip,
                                     destination_ip, 5353, 5353, 255, 1, 2, payload,
                                     sizeof(payload)) == 0);
}

int main(void)
{
    test_link_local();
    test_echo_request();
    test_echo_reply_match();
    test_neighbor_solicitation();
    test_qos_and_amsdu();
    test_rejects();
    test_ethernet();
    test_ethernet_to_awdl();
    test_udp_frame();
    return 0;
}
