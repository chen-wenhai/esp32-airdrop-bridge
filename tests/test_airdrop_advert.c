#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "airdrop_advert.h"

static const char service_id[] = "f85b1b920e78";
static const char host_name[] = "s3bridge";
static const uint8_t ipv6[16] = {
    0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0xfa, 0x5b, 0x1b, 0xff, 0xfe, 0x92, 0x0e, 0x78,
};

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] << 8) | p[1];
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)be16(p) << 16) | be16(p + 2);
}

static size_t skip_name(const uint8_t *packet, size_t length, size_t offset)
{
    while (offset < length) {
        uint8_t len = packet[offset];
        if (len == 0) {
            return offset + 1;
        }
        assert((len & 0xc0) == 0 && len <= 63 && offset + 1 + len <= length);
        offset += 1 + len;
    }
    assert(0);
    return length;
}

static void read_name(const uint8_t *packet, size_t length, size_t offset, char *out)
{
    size_t written = 0;
    while (offset < length) {
        uint8_t len = packet[offset++];
        if (len == 0) {
            out[written] = '\0';
            return;
        }
        assert((len & 0xc0) == 0 && len <= 63);
        if (written != 0) {
            out[written++] = '.';
        }
        memcpy(out + written, packet + offset, len);
        written += len;
        offset += len;
    }
    assert(0);
}

static void test_announcement(void)
{
    char id[13];
    const uint8_t mac[6] = {0xf8, 0x5b, 0x1b, 0x92, 0x0e, 0x78};
    airdrop_advert_service_id(mac, id);
    char expected_id[13] = "f85b1b920e78";
    assert(memcmp(id, expected_id, 13) == 0);

    uint8_t packet[512];
    const size_t length = airdrop_advert_build_announcement(
        packet, sizeof(packet), service_id, host_name, 8771, AIRDROP_ADVERT_FLAGS_ANONYMOUS, ipv6);
    assert(length > 0);
    assert(be16(packet) == 0 && be16(packet + 2) == 0x8400);
    assert(be16(packet + 4) == 0 && be16(packet + 6) == 1);
    assert(be16(packet + 8) == 0 && be16(packet + 10) == 3);

    size_t pos = 12;
    char name[128];
    char instance[128];
    char hostfqdn[128];
    char target[128];
    snprintf(instance, sizeof(instance), "%s._airdrop._tcp.local", service_id);
    snprintf(hostfqdn, sizeof(hostfqdn), "%s.local", host_name);

    // Answer: PTR _airdrop._tcp.local -> <id>._airdrop._tcp.local.
    read_name(packet, length, pos, name);
    assert(strcmp(name, "_airdrop._tcp.local") == 0);
    pos = skip_name(packet, length, pos);
    assert(be16(packet + pos) == 12 && be16(packet + pos + 2) == 1);
    assert(be32(packet + pos + 4) == 120);
    uint16_t rdlen = be16(packet + pos + 8);
    pos += 10;
    assert(rdlen == strlen(instance) + 2);
    read_name(packet, length, pos, target);
    assert(strcmp(target, instance) == 0);
    pos += rdlen;

    // Additional SRV: priority 0, weight 0, port 8771, target s3bridge.local.
    read_name(packet, length, pos, name);
    assert(strcmp(name, instance) == 0);
    pos = skip_name(packet, length, pos);
    assert(be16(packet + pos) == 33 && be16(packet + pos + 2) == 0x8001);
    assert(be32(packet + pos + 4) == 120);
    rdlen = be16(packet + pos + 8);
    pos += 10;
    assert(be16(packet + pos) == 0 && be16(packet + pos + 2) == 0);
    assert(be16(packet + pos + 4) == 8771);
    read_name(packet, length, pos + 6, target);
    assert(strcmp(target, hostfqdn) == 0);
    assert(rdlen == 6 + strlen(hostfqdn) + 2);
    pos += rdlen;

    // Additional TXT: one length-prefixed string "flags=136".
    read_name(packet, length, pos, name);
    assert(strcmp(name, instance) == 0);
    pos = skip_name(packet, length, pos);
    assert(be16(packet + pos) == 16 && be16(packet + pos + 2) == 0x8001);
    assert(be32(packet + pos + 4) == 120);
    rdlen = be16(packet + pos + 8);
    pos += 10;
    assert(rdlen == 10 && packet[pos] == 9 && memcmp(packet + pos + 1, "flags=136", 9) == 0);
    pos += rdlen;

    // Additional AAAA with cache-flush class and 16-byte link-local address.
    read_name(packet, length, pos, name);
    assert(strcmp(name, hostfqdn) == 0);
    pos = skip_name(packet, length, pos);
    assert(be16(packet + pos) == 28 && be16(packet + pos + 2) == 0x8001);
    assert(be32(packet + pos + 4) == 120);
    rdlen = be16(packet + pos + 8);
    pos += 10;
    assert(rdlen == 16 && memcmp(packet + pos, ipv6, 16) == 0);
    pos += rdlen;
    assert(pos == length);

    // Invalid parameters or small buffers are rejected.
    assert(airdrop_advert_build_announcement(packet, 33, service_id, host_name, 8771, 136, ipv6) == 0);
    assert(airdrop_advert_build_announcement(packet, sizeof(packet), service_id, host_name, 0, 136, ipv6) == 0);
    assert(airdrop_advert_build_announcement(packet, sizeof(packet), "short", host_name, 8771, 136, ipv6) == 0);
    assert(airdrop_advert_build_announcement(packet, sizeof(packet), service_id, "bad host", 8771, 136, ipv6) == 0);
}

static size_t write_name(uint8_t *out, const char *name)
{
    size_t pos = 0;
    const char *label = name;
    while (*label) {
        const char *dot = strchr(label, '.');
        size_t len = dot ? (size_t)(dot - label) : strlen(label);
        out[pos++] = (uint8_t)len;
        memcpy(out + pos, label, len);
        pos += len;
        if (!dot) {
            break;
        }
        label = dot + 1;
    }
    out[pos++] = 0;
    return pos;
}

static size_t build_query(uint8_t *packet, const char *name, uint16_t type, uint16_t dns_class,
                          bool response)
{
    memset(packet, 0, 128);
    packet[2] = response ? 0x84 : 0x00;
    packet[5] = 1;
    size_t pos = 12 + write_name(packet + 12, name);
    packet[pos++] = (uint8_t)(type >> 8);
    packet[pos++] = (uint8_t)type;
    packet[pos++] = (uint8_t)(dns_class >> 8);
    packet[pos++] = (uint8_t)dns_class;
    return pos;
}

static void test_queries(void)
{
    uint8_t query[128];
    airdrop_mdns_query_t result;
    size_t len = build_query(query, "_airdrop._tcp.local", 12, 1, false);
    assert(airdrop_advert_parse_query(query, len, service_id, host_name, &result));
    assert(result.wanted && !result.unicast);

    len = build_query(query, "f85b1b920e78._airdrop._tcp.local", 33, 0x8001, false);
    assert(airdrop_advert_parse_query(query, len, service_id, host_name, &result));
    assert(result.wanted && result.unicast);

    len = build_query(query, "F85B1B920E78._airdrop._tcp.local", 16, 1, false);
    assert(airdrop_advert_parse_query(query, len, service_id, host_name, &result));
    assert(result.wanted && !result.unicast);

    len = build_query(query, "s3bridge.local", 28, 1, false);
    assert(airdrop_advert_parse_query(query, len, service_id, host_name, &result));
    assert(result.wanted && !result.unicast);

    len = build_query(query, "_airdrop._tcp.local", 255, 1, false);
    assert(airdrop_advert_parse_query(query, len, service_id, host_name, &result) && result.wanted);

    len = build_query(query, "_asquic._udp.local", 12, 1, false);
    assert(!airdrop_advert_parse_query(query, len, service_id, host_name, &result));
    len = build_query(query, "other._airdrop._tcp.local", 33, 1, false);
    assert(!airdrop_advert_parse_query(query, len, service_id, host_name, &result));
    len = build_query(query, "_airdrop._tcp.local", 28, 1, false);
    assert(!airdrop_advert_parse_query(query, len, service_id, host_name, &result));

    // mDNS responses are not queries.
    len = build_query(query, "_airdrop._tcp.local", 12, 1, true);
    assert(!airdrop_advert_parse_query(query, len, service_id, host_name, &result));
    // Truncated name/question is rejected.
    len = build_query(query, "_airdrop._tcp.local", 12, 1, false);
    assert(!airdrop_advert_parse_query(query, len - 2, service_id, host_name, &result));
    assert(!airdrop_advert_parse_query(query, 11, service_id, host_name, &result));

    // Two questions: unrelated first, matching second still triggers a reply.
    uint8_t multi[160];
    memset(multi, 0, sizeof(multi));
    multi[5] = 2;
    size_t p = 12;
    p += write_name(multi + p, "foo.local");
    multi[p++] = 0; multi[p++] = 28; multi[p++] = 0; multi[p++] = 1;
    uint8_t second[128];
    const size_t len2 = build_query(second, "_airdrop._tcp.local", 12, 0x8001, false);
    memcpy(multi + p, second + 12, len2 - 12);
    p += len2 - 12;
    assert(airdrop_advert_parse_query(multi, p, service_id, host_name, &result));
    assert(result.wanted && result.unicast);
}

int main(void)
{
    test_announcement();
    test_queries();
    return 0;
}
