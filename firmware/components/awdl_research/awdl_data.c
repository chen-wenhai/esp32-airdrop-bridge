#include "awdl_data.h"

#include <string.h>

enum {
    IEEE80211_HEADER_BYTES = 24,
    LLC_HEADER_BYTES = 8,
    AWDL_DATA_HEADER_BYTES = 8,
    IPV6_HEADER_BYTES = 40,
    UDP_HEADER_BYTES = 8,
    ICMPV6_HEADER_BYTES = 4,
    ICMPV6_ECHO_BYTES = 16,
    ICMPV6_NS_BYTES = 32,
    ECHO_TOTAL_BYTES = IEEE80211_HEADER_BYTES + LLC_HEADER_BYTES + AWDL_DATA_HEADER_BYTES +
                       IPV6_HEADER_BYTES + ICMPV6_ECHO_BYTES,
    NS_TOTAL_BYTES = IEEE80211_HEADER_BYTES + LLC_HEADER_BYTES + AWDL_DATA_HEADER_BYTES +
                     IPV6_HEADER_BYTES + ICMPV6_NS_BYTES,
};

static const uint8_t awdl_bssid[6] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};
static const uint8_t llc_header[LLC_HEADER_BYTES] = {
    0xaa, 0xaa, 0x03, 0x00, 0x17, 0xf2, 0x08, 0x00,
};

static uint16_t get_be16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] << 8) | p[1];
}

static uint16_t get_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static void put_be16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static void put_le16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static uint32_t checksum_add(uint32_t sum, const uint8_t *data, size_t length)
{
    while (length >= 2) {
        sum += get_be16(data);
        data += 2;
        length -= 2;
    }
    if (length != 0) {
        sum += (uint16_t)((uint16_t)data[0] << 8);
    }
    return sum;
}

static uint16_t checksum_fold(uint32_t sum)
{
    while ((sum >> 16) != 0) {
        sum = (sum & 0xffffu) + (sum >> 16);
    }
    return (uint16_t)~sum;
}

static uint16_t icmpv6_checksum(const uint8_t source[16], const uint8_t destination[16],
                                const uint8_t *icmp, uint16_t length)
{
    uint32_t sum = 0;
    sum = checksum_add(sum, source, 16);
    sum = checksum_add(sum, destination, 16);
    const uint8_t tail[8] = {0, 0, (uint8_t)(length >> 8), (uint8_t)length, 0, 0, 0, 58};
    sum = checksum_add(sum, tail, sizeof(tail));
    sum = checksum_add(sum, icmp, length);
    return checksum_fold(sum);
}

void awdl_link_local_from_mac(const uint8_t mac[6], uint8_t address[16])
{
    memset(address, 0, 16);
    address[0] = 0xfe;
    address[1] = 0x80;
    address[8] = (uint8_t)(mac[0] ^ 0x02);
    address[9] = mac[1];
    address[10] = mac[2];
    address[11] = 0xff;
    address[12] = 0xfe;
    address[13] = mac[3];
    address[14] = mac[4];
    address[15] = mac[5];
}

static void write_wifi_data_header(uint8_t *frame, const uint8_t self_mac[6],
                                   const uint8_t target_mac[6], uint16_t wifi_sequence)
{
    frame[0] = 0x08;
    memcpy(frame + 4, target_mac, 6);
    memcpy(frame + 10, self_mac, 6);
    memcpy(frame + 16, awdl_bssid, sizeof(awdl_bssid));
    put_le16(frame + 22, (uint16_t)((wifi_sequence & 0x0fffu) << 4));
}

static uint8_t *write_llc_and_awdl_header(uint8_t *cursor, uint16_t awdl_sequence)
{
    memcpy(cursor, llc_header, sizeof(llc_header));
    cursor += LLC_HEADER_BYTES;
    cursor[0] = 0x03;
    cursor[1] = 0x04;
    put_le16(cursor + 2, awdl_sequence);
    put_be16(cursor + 6, 0x86dd);
    return cursor + AWDL_DATA_HEADER_BYTES;
}

static uint8_t *write_ipv6_header(uint8_t *cursor, uint16_t payload_length,
                                  const uint8_t source[16], const uint8_t target[16],
                                  uint8_t hop_limit, uint8_t next_header)
{
    memset(cursor, 0, IPV6_HEADER_BYTES);
    cursor[0] = 0x60;
    put_be16(cursor + 4, payload_length);
    cursor[6] = next_header;
    cursor[7] = hop_limit;
    memcpy(cursor + 8, source, 16);
    memcpy(cursor + 24, target, 16);
    return cursor + IPV6_HEADER_BYTES;
}

size_t awdl_build_echo_request(uint8_t *frame, size_t capacity, const uint8_t self_mac[6],
                               const uint8_t target_mac[6], uint16_t wifi_sequence,
                               uint16_t awdl_sequence, uint16_t identifier,
                               uint16_t echo_sequence)
{
    if (!frame || !self_mac || !target_mac || capacity < ECHO_TOTAL_BYTES) {
        return 0;
    }
    memset(frame, 0, ECHO_TOTAL_BYTES);
    write_wifi_data_header(frame, self_mac, target_mac, wifi_sequence);

    uint8_t source_ip[16];
    uint8_t target_ip[16];
    awdl_link_local_from_mac(self_mac, source_ip);
    awdl_link_local_from_mac(target_mac, target_ip);

    uint8_t *icmp = write_llc_and_awdl_header(frame + IEEE80211_HEADER_BYTES, awdl_sequence);
    icmp = write_ipv6_header(icmp, ICMPV6_ECHO_BYTES, source_ip, target_ip, 64, 58);
    icmp[0] = 128; // Echo Request.
    icmp[1] = 0;
    put_be16(icmp + 4, identifier);
    put_be16(icmp + 6, echo_sequence);
    static const uint8_t payload[8] = {'S', '3', 'B', 'r', 'i', 'd', 'g', 'e'};
    memcpy(icmp + 8, payload, sizeof(payload));
    put_be16(icmp + 2, icmpv6_checksum(source_ip, target_ip, icmp, ICMPV6_ECHO_BYTES));
    return ECHO_TOTAL_BYTES;
}

size_t awdl_build_neighbor_solicitation(uint8_t *frame, size_t capacity,
                                        const uint8_t self_mac[6], const uint8_t target_mac[6],
                                        uint16_t wifi_sequence, uint16_t awdl_sequence)
{
    if (!frame || !self_mac || !target_mac || capacity < NS_TOTAL_BYTES) {
        return 0;
    }
    memset(frame, 0, NS_TOTAL_BYTES);
    write_wifi_data_header(frame, self_mac, target_mac, wifi_sequence);

    uint8_t source_ip[16];
    uint8_t target_ip[16];
    awdl_link_local_from_mac(self_mac, source_ip);
    awdl_link_local_from_mac(target_mac, target_ip);

    uint8_t *icmp = write_llc_and_awdl_header(frame + IEEE80211_HEADER_BYTES, awdl_sequence);
    icmp = write_ipv6_header(icmp, ICMPV6_NS_BYTES, source_ip, target_ip, 255, 58);
    icmp[0] = 135; // Neighbor Solicitation.
    icmp[1] = 0;
    memcpy(icmp + 8, target_ip, 16);
    icmp[24] = 1; // Source link-layer address option.
    icmp[25] = 1;
    memcpy(icmp + 26, self_mac, 6);
    put_be16(icmp + 2, icmpv6_checksum(source_ip, target_ip, icmp, ICMPV6_NS_BYTES));
    return NS_TOTAL_BYTES;
}

size_t awdl_build_ipv6_udp_frame(uint8_t *frame, size_t capacity,
                                 const uint8_t self_mac[6], const uint8_t destination_mac[6],
                                 const uint8_t source_ip[16], const uint8_t destination_ip[16],
                                 uint16_t source_port, uint16_t destination_port,
                                 uint8_t hop_limit, uint16_t wifi_sequence,
                                 uint16_t awdl_sequence, const uint8_t *payload,
                                 size_t payload_length)
{
    if (!frame || !self_mac || !destination_mac || !source_ip || !destination_ip ||
        (!payload && payload_length != 0) || payload_length > 0xffff - UDP_HEADER_BYTES) {
        return 0;
    }
    const size_t udp_length = UDP_HEADER_BYTES + payload_length;
    const size_t total = IEEE80211_HEADER_BYTES + LLC_HEADER_BYTES + AWDL_DATA_HEADER_BYTES +
                         IPV6_HEADER_BYTES + udp_length;
    if (capacity < total || total > 0xffff) {
        return 0;
    }
    memset(frame, 0, total);
    write_wifi_data_header(frame, self_mac, destination_mac, wifi_sequence);
    uint8_t *udp = write_llc_and_awdl_header(frame + IEEE80211_HEADER_BYTES, awdl_sequence);
    udp = write_ipv6_header(udp, (uint16_t)udp_length, source_ip, destination_ip, hop_limit, 17);
    put_be16(udp, source_port);
    put_be16(udp + 2, destination_port);
    put_be16(udp + 4, (uint16_t)udp_length);
    put_be16(udp + 6, 0);
    if (payload_length != 0) {
        memcpy(udp + UDP_HEADER_BYTES, payload, payload_length);
    }
    uint32_t sum = 0;
    sum = checksum_add(sum, source_ip, 16);
    sum = checksum_add(sum, destination_ip, 16);
    const uint8_t tail[8] = {0, 0, (uint8_t)(udp_length >> 8), (uint8_t)udp_length, 0, 0, 0, 17};
    sum = checksum_add(sum, tail, sizeof(tail));
    sum = checksum_add(sum, udp, udp_length);
    uint16_t checksum = checksum_fold(sum);
    if (checksum == 0) {
        checksum = 0xffff;
    }
    put_be16(udp + 6, checksum);
    return total;
}

static bool parse_msdu(const uint8_t *msdu, size_t length, awdl_data_t *data)
{
    if (length < LLC_HEADER_BYTES + AWDL_DATA_HEADER_BYTES) {
        return false;
    }
    if (memcmp(msdu, llc_header, sizeof(llc_header)) != 0) {
        return false;
    }
    const uint8_t *awdl = msdu + LLC_HEADER_BYTES;
    if (awdl[0] != 0x03 || awdl[1] != 0x04 || awdl[4] != 0 || awdl[5] != 0) {
        return false;
    }
    data->sequence = get_le16(awdl + 2);
    data->ethertype = get_be16(awdl + 6);
    data->payload = awdl + AWDL_DATA_HEADER_BYTES;
    data->payload_length = length - LLC_HEADER_BYTES - AWDL_DATA_HEADER_BYTES;
    return true;
}

bool awdl_parse_data(const uint8_t *frame, size_t length, awdl_data_t *data)
{
    if (!frame || !data || length < IEEE80211_HEADER_BYTES) {
        return false;
    }
    memset(data, 0, sizeof(*data));
    if ((frame[0] & 0x0c) != 0x08 || (frame[1] & 0x03) != 0 ||
        memcmp(frame + 16, awdl_bssid, sizeof(awdl_bssid)) != 0) {
        return false;
    }
    const uint8_t subtype = frame[0] & 0xf0;
    if (subtype != 0x00 && subtype != 0x80) {
        return false;
    }
    size_t offset = IEEE80211_HEADER_BYTES;
    data->qos = subtype == 0x80;
    if (data->qos) {
        if (length < offset + 2) {
            return false;
        }
        data->amsdu = (frame[offset] & 0x80) != 0;
        offset += 2;
    }
    if (data->amsdu) {
        if (length < offset + 14) {
            return false;
        }
        const uint16_t msdu_length = get_be16(frame + offset + 12);
        if ((size_t)msdu_length > length - offset - 14) {
            return false;
        }
        memcpy(data->destination, frame + offset, 6);
        memcpy(data->source, frame + offset + 6, 6);
        return parse_msdu(frame + offset + 14, msdu_length, data);
    }
    memcpy(data->destination, frame + 4, 6);
    memcpy(data->source, frame + 10, 6);
    return parse_msdu(frame + offset, length - offset, data);
}

bool awdl_parse_ipv6(const awdl_data_t *data, awdl_ipv6_t *ipv6)
{
    if (!data || !ipv6 || data->ethertype != 0x86dd || !data->payload ||
        data->payload_length < IPV6_HEADER_BYTES || (data->payload[0] >> 4) != 6) {
        return false;
    }
    const uint16_t payload_length = get_be16(data->payload + 4);
    if ((size_t)payload_length > data->payload_length - IPV6_HEADER_BYTES) {
        return false;
    }
    memset(ipv6, 0, sizeof(*ipv6));
    ipv6->next_header = data->payload[6];
    ipv6->hop_limit = data->payload[7];
    memcpy(ipv6->source, data->payload + 8, 16);
    memcpy(ipv6->destination, data->payload + 24, 16);
    if (ipv6->next_header == 58 && payload_length >= ICMPV6_HEADER_BYTES) {
        const uint8_t *icmp = data->payload + IPV6_HEADER_BYTES;
        ipv6->icmp_type = icmp[0];
        ipv6->icmp_code = icmp[1];
        ipv6->icmp_payload = icmp + ICMPV6_HEADER_BYTES;
        ipv6->icmp_payload_length = payload_length - ICMPV6_HEADER_BYTES;
    }
    return true;
}

bool awdl_matches_echo_reply(const awdl_data_t *data, const awdl_ipv6_t *ipv6,
                             const uint8_t expected_source[16], uint16_t identifier,
                             uint16_t echo_sequence)
{
    if (!data || !ipv6 || !expected_source || ipv6->next_header != 58 ||
        ipv6->icmp_type != 129 || ipv6->icmp_code != 0 ||
        ipv6->icmp_payload_length < 4 ||
        memcmp(ipv6->source, expected_source, 16) != 0) {
        return false;
    }
    return get_be16(ipv6->icmp_payload) == identifier &&
           get_be16(ipv6->icmp_payload + 2) == echo_sequence;
}

bool awdl_data_to_ethernet(const awdl_data_t *data, uint8_t *ethernet,
                           size_t capacity, size_t *length)
{
    if (!data || !ethernet || !length || !data->payload) {
        return false;
    }
    const size_t total = AWDL_ETHERNET_HEADER_BYTES + data->payload_length;
    if (capacity < total) {
        return false;
    }
    memcpy(ethernet, data->destination, 6);
    memcpy(ethernet + 6, data->source, 6);
    put_be16(ethernet + 12, data->ethertype);
    memcpy(ethernet + AWDL_ETHERNET_HEADER_BYTES, data->payload, data->payload_length);
    *length = total;
    return true;
}

size_t awdl_build_data_from_ethernet(uint8_t *frame, size_t capacity,
                                     const uint8_t self_mac[6], uint16_t wifi_sequence,
                                     uint16_t awdl_sequence, const uint8_t *ethernet,
                                     size_t ethernet_length)
{
    if (!frame || !self_mac || !ethernet || ethernet_length < AWDL_ETHERNET_HEADER_BYTES ||
        get_be16(ethernet + 12) != 0x86dd) {
        return 0;
    }
    const size_t payload_length = ethernet_length - AWDL_ETHERNET_HEADER_BYTES;
    const size_t total = IEEE80211_HEADER_BYTES + LLC_HEADER_BYTES + AWDL_DATA_HEADER_BYTES +
                         payload_length;
    if (capacity < total || total > AWDL_DATA_FRAME_MAX) {
        return 0;
    }
    memset(frame, 0, total);
    write_wifi_data_header(frame, self_mac, ethernet, wifi_sequence);
    uint8_t *payload = write_llc_and_awdl_header(frame + IEEE80211_HEADER_BYTES, awdl_sequence);
    if (payload_length != 0) {
        memcpy(payload, ethernet + AWDL_ETHERNET_HEADER_BYTES, payload_length);
    }
    return total;
}
