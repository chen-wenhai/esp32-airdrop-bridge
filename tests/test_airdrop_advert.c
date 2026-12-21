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
    assert(result.record_mask == AIRDROP_MDNS_RECORD_PTR);

    len = build_query(query, "f85b1b920e78._airdrop._tcp.local", 33, 0x8001, false);
    assert(airdrop_advert_parse_query(query, len, service_id, host_name, &result));
    assert(result.wanted && result.unicast);
    assert(result.record_mask == AIRDROP_MDNS_RECORD_SRV);

    len = build_query(query, "F85B1B920E78._airdrop._tcp.local", 16, 1, false);
    assert(airdrop_advert_parse_query(query, len, service_id, host_name, &result));
    assert(result.wanted && !result.unicast);
    assert(result.record_mask == AIRDROP_MDNS_RECORD_TXT);

    len = build_query(query, "s3bridge.local", 28, 1, false);
    assert(airdrop_advert_parse_query(query, len, service_id, host_name, &result));
    assert(result.wanted && !result.unicast);
    assert(result.record_mask == AIRDROP_MDNS_RECORD_AAAA);

    len = build_query(query, "_airdrop._tcp.local", 255, 1, false);
    assert(airdrop_advert_parse_query(query, len, service_id, host_name, &result) && result.wanted);
    assert(result.record_mask == AIRDROP_MDNS_RECORD_PTR);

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
    assert(result.record_mask == AIRDROP_MDNS_RECORD_PTR);
}

static void test_build_query(void)
{
    uint8_t packet[160];
    airdrop_mdns_message_t message;
    airdrop_mdns_query_t parsed;

    // Standard multicast PTR browse query for the Sender.
    size_t len = airdrop_advert_build_query(packet, sizeof(packet), "_airdrop._tcp.local", 12, false);
    assert(len == 37);
    assert(airdrop_advert_parse_message(packet, len, &message));
    assert(!message.is_response && message.id == 0 && message.question_count == 1);
    assert(message.stored_questions == 1 && message.stored_records == 0);
    assert(strcmp(message.questions[0].name, "_airdrop._tcp.local") == 0);
    assert(message.questions[0].type == 12);
    assert(message.questions[0].dns_class == 0x0001);
    assert(airdrop_advert_parse_query(packet, len, service_id, host_name, &parsed));
    assert(parsed.wanted && !parsed.unicast && parsed.record_mask == AIRDROP_MDNS_RECORD_PTR);

    // Same PTR query with QU bit set (QCLASS 0x8001) requests a unicast reply.
    len = airdrop_advert_build_query(packet, sizeof(packet), "_airdrop._tcp.local", 12, true);
    assert(len == 37);
    assert(airdrop_advert_parse_message(packet, len, &message));
    assert(message.questions[0].dns_class == 0x8001);
    assert(message.questions[0].unicast);
    assert(airdrop_advert_parse_query(packet, len, service_id, host_name, &parsed));
    assert(parsed.wanted && parsed.unicast && parsed.record_mask == AIRDROP_MDNS_RECORD_PTR);

    // Resolution questions for an iPhone receiver instance and host.
    len = airdrop_advert_build_query(packet, sizeof(packet),
                                     "0123456789ab._airdrop._tcp.local", 33, true);
    assert(len > 37);
    assert(airdrop_advert_parse_message(packet, len, &message));
    assert(strcmp(message.questions[0].name, "0123456789ab._airdrop._tcp.local") == 0);
    assert(message.questions[0].type == 33 && message.questions[0].dns_class == 0x8001);

    len = airdrop_advert_build_query(packet, sizeof(packet),
                                     "0123456789ab._airdrop._tcp.local", 16, false);
    assert(len > 37);
    assert(airdrop_advert_parse_message(packet, len, &message));
    assert(message.questions[0].type == 16 && message.questions[0].dns_class == 0x0001);

    len = airdrop_advert_build_query(packet, sizeof(packet), "iPhone.local", 28, true);
    assert(len == 30);
    assert(airdrop_advert_parse_message(packet, len, &message));
    assert(strcmp(message.questions[0].name, "iPhone.local") == 0);
    assert(message.questions[0].type == 28 && message.questions[0].dns_class == 0x8001);

    // Invalid names and undersized output are rejected.
    assert(airdrop_advert_build_query(packet, sizeof(packet), "", 12, false) == 0);
    assert(airdrop_advert_build_query(packet, sizeof(packet), NULL, 12, false) == 0);
    assert(airdrop_advert_build_query(packet, sizeof(packet), "a..b", 12, false) == 0);
    assert(airdrop_advert_build_query(packet, sizeof(packet), ".local", 12, false) == 0);
    assert(airdrop_advert_build_query(packet, 30, "_airdrop._tcp.local", 12, false) == 0);
    assert(airdrop_advert_build_query(packet, 36, "_airdrop._tcp.local", 12, false) == 0);
    assert(airdrop_advert_build_query(packet, 37, "_airdrop._tcp.local", 12, false) == 37);
    assert(airdrop_advert_build_query(NULL, 37, "_airdrop._tcp.local", 12, false) == 0);
}

static void test_parse_response(void)
{
    uint8_t packet[512];
    const size_t length = airdrop_advert_build_announcement(
        packet, sizeof(packet), service_id, host_name, 8771, 136, ipv6);
    assert(length > 0);

    airdrop_mdns_message_t message;
    assert(airdrop_advert_parse_message(packet, length, &message));
    assert(message.id == 0 && message.flags == 0x8400 && message.is_response);
    assert(message.question_count == 0 && message.stored_questions == 0);
    assert(message.answer_count == 1 && message.authority_count == 0);
    assert(message.additional_count == 3 && message.stored_records == 4);

    char instance[96];
    snprintf(instance, sizeof(instance), "%s._airdrop._tcp.local", service_id);
    const airdrop_mdns_record_t *ptr = &message.records[0];
    assert(strcmp(ptr->owner, "_airdrop._tcp.local") == 0);
    assert(ptr->type == 12 && ptr->dns_class == 1 && ptr->ttl == 120);
    assert(ptr->section == AIRDROP_MDNS_SECTION_ANSWER);
    assert(ptr->has_target && strcmp(ptr->target, instance) == 0);

    const airdrop_mdns_record_t *srv = &message.records[1];
    assert(strcmp(srv->owner, instance) == 0);
    assert(srv->type == 33 && srv->dns_class == 0x8001 && srv->ttl == 120);
    assert(srv->section == AIRDROP_MDNS_SECTION_ADDITIONAL);
    assert(srv->has_target && srv->has_port && srv->port == 8771);
    assert(strcmp(srv->target, "s3bridge.local") == 0);

    const airdrop_mdns_record_t *txt = &message.records[2];
    assert(strcmp(txt->owner, instance) == 0);
    assert(txt->type == 16 && txt->dns_class == 0x8001 && txt->ttl == 120);
    assert(txt->has_text && strcmp(txt->text, "flags=136") == 0);

    const airdrop_mdns_record_t *aaaa = &message.records[3];
    assert(strcmp(aaaa->owner, "s3bridge.local") == 0);
    assert(aaaa->type == 28 && aaaa->dns_class == 0x8001);
    assert(aaaa->has_ipv6 && memcmp(aaaa->ipv6, ipv6, 16) == 0);
}

static void check_response_counts(const uint8_t *packet, size_t length,
                                  unsigned answers, unsigned additionals)
{
    airdrop_mdns_message_t message;
    assert(airdrop_advert_parse_message(packet, length, &message));
    assert(message.id == 0 && message.flags == 0x8400 && message.is_response);
    assert(message.question_count == 0 && message.stored_questions == 0);
    assert(message.answer_count == answers);
    assert(message.authority_count == 0);
    assert(message.additional_count == additionals);
    assert(message.stored_records == answers + additionals);
    for (unsigned i = 0; i < answers; ++i) {
        assert(message.records[i].section == AIRDROP_MDNS_SECTION_ANSWER);
    }
    for (unsigned i = answers; i < answers + additionals; ++i) {
        assert(message.records[i].section == AIRDROP_MDNS_SECTION_ADDITIONAL);
    }
}

static void test_typed_responses(void)
{
    uint8_t query_packet[160];
    uint8_t response[512];
    uint8_t announcement[512];
    const size_t announcement_length = airdrop_advert_build_announcement(
        announcement, sizeof(announcement), service_id, host_name, 8771, 136, ipv6);
    assert(announcement_length > 0);

    airdrop_mdns_message_t message;
    airdrop_mdns_query_t query;

    size_t query_length = build_query(query_packet, "_airdrop._tcp.local", 12, 1, false);
    assert(airdrop_advert_parse_message(query_packet, query_length, &message));
    assert(!message.is_response && message.question_count == 1);
    assert(message.questions[0].type == 12 && !message.questions[0].unicast);
    assert(airdrop_advert_query_from_message(&message, service_id, host_name, &query));
    assert(query.record_mask == AIRDROP_MDNS_RECORD_PTR && !query.unicast);
    assert(message.questions[0].matches);
    size_t response_length = airdrop_advert_build_response(
        response, sizeof(response), service_id, host_name, 8771, 136, ipv6,
        query.record_mask, false, message.id, message.questions, message.stored_questions);
    assert(response_length == announcement_length);
    assert(memcmp(response, announcement, announcement_length) == 0);
    check_response_counts(response, response_length, 1, 3);

    static const struct {
        const char *name;
        uint16_t type;
        uint16_t dns_class;
        unsigned mask;
        unsigned answers;
        unsigned additionals;
        uint16_t first_record_type;
        const char *expected_data;
    } cases[] = {
        {"f85b1b920e78._airdrop._tcp.local", 33, 0x8001, AIRDROP_MDNS_RECORD_SRV, 1, 3, 33, "s3bridge.local"},
        {"f85b1b920e78._airdrop._tcp.local", 16, 1, AIRDROP_MDNS_RECORD_TXT, 1, 3, 16, "flags=136"},
        {"s3bridge.local", 28, 1, AIRDROP_MDNS_RECORD_AAAA, 1, 3, 28, NULL},
        {"f85b1b920e78._airdrop._tcp.local", 255, 1,
         AIRDROP_MDNS_RECORD_SRV | AIRDROP_MDNS_RECORD_TXT, 2, 2, 33, "s3bridge.local"},
        {"s3bridge.local", 255, 1, AIRDROP_MDNS_RECORD_AAAA, 1, 3, 28, NULL},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        query_length = build_query(query_packet, cases[i].name, cases[i].type,
                                   cases[i].dns_class, false);
        assert(airdrop_advert_parse_message(query_packet, query_length, &message));
        assert(airdrop_advert_query_from_message(&message, service_id, host_name, &query));
        assert(query.record_mask == cases[i].mask);
        response_length = airdrop_advert_build_response(
            response, sizeof(response), service_id, host_name, 8771, 136, ipv6,
            query.record_mask, false, 0, NULL, 0);
        assert(response_length > 0);
        check_response_counts(response, response_length, cases[i].answers,
                              cases[i].additionals);
        airdrop_mdns_message_t parsed;
        assert(airdrop_advert_parse_message(response, response_length, &parsed));
        assert(parsed.records[0].type == cases[i].first_record_type);
        if (cases[i].first_record_type == 16) {
            assert(parsed.records[0].has_text);
            assert(strcmp(parsed.records[0].text, cases[i].expected_data) == 0);
        } else if (cases[i].first_record_type == 28) {
            assert(parsed.records[0].has_ipv6);
            assert(memcmp(parsed.records[0].ipv6, ipv6, 16) == 0);
        } else {
            assert(parsed.records[0].has_target);
            assert(strcmp(parsed.records[0].target, cases[i].expected_data) == 0);
        }
    }

    // A query for the service with AAAA is for the service owner, not our
    // host, and must not produce a reply.
    query_length = build_query(query_packet, "_airdrop._tcp.local", 28, 1, false);
    assert(airdrop_advert_parse_message(query_packet, query_length, &message));
    assert(!airdrop_advert_query_from_message(&message, service_id, host_name, &query));

    // Non-IN class is not our service.
    query_length = build_query(query_packet, "_airdrop._tcp.local", 12, 3, false);
    assert(airdrop_advert_parse_message(query_packet, query_length, &message));
    assert(!airdrop_advert_query_from_message(&message, service_id, host_name, &query));

    // A packet with PTR and AAAA questions requests both record groups.
    uint8_t multi[256];
    memset(multi, 0, sizeof(multi));
    multi[5] = 2;
    size_t p = 12;
    p += write_name(multi + p, "_airdrop._tcp.local");
    multi[p++] = 0; multi[p++] = 12; multi[p++] = 0; multi[p++] = 1;
    uint8_t second[128];
    const size_t second_length = build_query(second, "s3bridge.local", 28, 1, false);
    memcpy(multi + p, second + 12, second_length - 12);
    p += second_length - 12;
    assert(airdrop_advert_parse_message(multi, p, &message));
    assert(airdrop_advert_query_from_message(&message, service_id, host_name, &query));
    assert(query.record_mask == (AIRDROP_MDNS_RECORD_PTR | AIRDROP_MDNS_RECORD_AAAA));
    assert(!query.unicast);
    response_length = airdrop_advert_build_response(
        response, sizeof(response), service_id, host_name, 8771, 136, ipv6,
        query.record_mask, false, 0, NULL, 0);
    assert(response_length > 0);
    check_response_counts(response, response_length, 2, 2);
    airdrop_mdns_message_t parsed;
    assert(airdrop_advert_parse_message(response, response_length, &parsed));
    assert(parsed.records[0].type == 12 && parsed.records[1].type == 28);
    assert(parsed.records[2].type == 33 && parsed.records[3].type == 16);

    // Invalid masks or too-small output buffers are rejected.
    assert(airdrop_advert_build_response(response, sizeof(response), service_id, host_name,
                                         8771, 136, ipv6, 0, false, 0, NULL, 0) == 0);
    assert(airdrop_advert_build_response(response, 33, service_id, host_name,
                                         8771, 136, ipv6, AIRDROP_MDNS_RECORD_PTR,
                                         false, 0, NULL, 0) == 0);
}

static void test_legacy_unicast_response(void)
{
    uint8_t query_packet[160];
    size_t query_length = build_query(query_packet, "_airdrop._tcp.local", 12, 1, false);
    query_packet[0] = 0x12;
    query_packet[1] = 0x34;
    airdrop_mdns_message_t query_message;
    assert(airdrop_advert_parse_message(query_packet, query_length, &query_message));
    assert(query_message.id == 0x1234 && !query_message.is_response);

    airdrop_mdns_query_t query;
    assert(airdrop_advert_query_from_message(&query_message, service_id, host_name, &query));
    uint8_t response[512];
    const size_t length = airdrop_advert_build_response(
        response, sizeof(response), service_id, host_name, 8771, 136, ipv6,
        query.record_mask, true, query_message.id, query_message.questions,
        query_message.stored_questions);
    assert(length > 0);
    airdrop_mdns_message_t message;
    assert(airdrop_advert_parse_message(response, length, &message));
    assert(message.id == 0x1234 && message.flags == 0x8400 && message.is_response);
    assert(message.question_count == 1 && message.stored_questions == 1);
    assert(strcmp(message.questions[0].name, "_airdrop._tcp.local") == 0);
    assert(message.questions[0].type == 12 && message.questions[0].dns_class == 1);
    assert(message.answer_count == 1 && message.additional_count == 3);
    assert(message.stored_records == 4);
    for (unsigned i = 0; i < 4; ++i) {
        const airdrop_mdns_record_t *record = &message.records[i];
        assert(record->ttl == 10);
        assert(record->dns_class == 1);
    }
    assert(message.records[0].type == 12);
    assert(message.records[1].type == 33 && message.records[1].port == 8771);
    assert(message.records[2].type == 16 && strcmp(message.records[2].text, "flags=136") == 0);
    assert(message.records[3].type == 28);
}

static void put_be16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static void test_compressed_names_and_malformed(void)
{
    uint8_t packet[512];
    memset(packet, 0, sizeof(packet));
    put_be16(packet + 2, 0x8400);
    put_be16(packet + 6, 2);
    size_t p = 12;
    p += write_name(packet + p, "_airdrop._tcp.local");
    // PTR answer whose owner is inline and whose target is a pointer to the
    // owner at offset 12.
    put_be16(packet + p, 12); p += 2;
    put_be16(packet + p, 1); p += 2;
    packet[p++] = 0; packet[p++] = 0; packet[p++] = 0; packet[p++] = 120;
    put_be16(packet + p, 2); p += 2;
    packet[p++] = 0xc0; packet[p++] = 0x0c;
    // TXT answer whose owner is compressed and whose data is flags=136.
    packet[p++] = 0xc0; packet[p++] = 0x0c;
    put_be16(packet + p, 16); p += 2;
    put_be16(packet + p, 0x8001); p += 2;
    packet[p++] = 0; packet[p++] = 0; packet[p++] = 0; packet[p++] = 120;
    put_be16(packet + p, 10); p += 2;
    packet[p++] = 9;
    memcpy(packet + p, "flags=136", 9); p += 9;

    airdrop_mdns_message_t message;
    assert(airdrop_advert_parse_message(packet, p, &message));
    assert(message.stored_records == 2);
    assert(strcmp(message.records[0].owner, "_airdrop._tcp.local") == 0);
    assert(message.records[0].has_target);
    assert(strcmp(message.records[0].target, "_airdrop._tcp.local") == 0);
    assert(strcmp(message.records[1].owner, "_airdrop._tcp.local") == 0);
    assert(message.records[1].type == 16 && message.records[1].has_text);
    assert(strcmp(message.records[1].text, "flags=136") == 0);

    // Truncated at every byte shorter than the full packet must be rejected.
    for (size_t cut = 0; cut < p; ++cut) {
        assert(!airdrop_advert_parse_message(packet, cut, &message));
    }

    // A compression pointer that points to itself must not loop forever.
    uint8_t loop[40];
    memset(loop, 0, sizeof(loop));
    put_be16(loop + 2, 0x8400);
    put_be16(loop + 6, 1);
    loop[12] = 0xc0; loop[13] = 0x0c;
    assert(!airdrop_advert_parse_message(loop, sizeof(loop), &message));

    // A TXT record whose internal string length exceeds its RDATA is malformed.
    const size_t length = airdrop_advert_build_announcement(
        packet, sizeof(packet), service_id, host_name, 8771, 136, ipv6);
    assert(length > 0);
    // Locate the TXT RDATA: header(12) + PTR RR + SRV RR + TXT owner/type/class/
    // ttl/rdlength + one-byte TXT length. Use the parser to find the text start
    // independently: the string "flags=136" is unique in our announcement.
    uint8_t *txt = NULL;
    for (size_t i = 12; i + 9 <= length; ++i) {
        if (memcmp(packet + i, "flags=136", 9) == 0) {
            txt = packet + i;
            break;
        }
    }
    assert(txt != NULL);
    txt[-1] = 20; // Claims 20 bytes while only 9 remain in the TXT RDATA.
    assert(!airdrop_advert_parse_message(packet, length, &message));
}

static void test_extract_mdns_udp(void)
{
    uint8_t dns_query[128];
    const size_t dns_query_length = build_query(
        dns_query, "_airdrop._tcp.local", 12, 1, false);
    assert(dns_query_length == 37);
    uint8_t ipv6_packet[256];
    memset(ipv6_packet, 0, sizeof(ipv6_packet));
    const size_t udp_length = 8 + dns_query_length;
    ipv6_packet[0] = 0x60;
    put_be16(ipv6_packet + 4, (uint16_t)udp_length);
    ipv6_packet[6] = 17;
    ipv6_packet[7] = 255;
    put_be16(ipv6_packet + 40, 5353);
    put_be16(ipv6_packet + 42, 5353);
    put_be16(ipv6_packet + 44, (uint16_t)udp_length);
    memcpy(ipv6_packet + 48, dns_query, dns_query_length);
    const size_t total = 48 + dns_query_length;

    const uint8_t *dns = NULL;
    size_t dns_length = 0;
    uint16_t source_port = 0;
    assert(airdrop_advert_extract_mdns_udp(ipv6_packet, total, &dns, &dns_length, &source_port));
    assert(dns == ipv6_packet + 48 && dns_length == dns_query_length && source_port == 5353);

    // The old implementation required an IPv6 payload of at least 48 bytes;
    // this 45-byte UDP datagram is the minimal valid PTR query and must pass.
    assert(udp_length == 45);
    assert(!airdrop_advert_extract_mdns_udp(ipv6_packet, total - 1, &dns, &dns_length, &source_port));
    ipv6_packet[6] = 6; // TCP, not UDP.
    assert(!airdrop_advert_extract_mdns_udp(ipv6_packet, total, &dns, &dns_length, &source_port));
    ipv6_packet[6] = 17;
    put_be16(ipv6_packet + 42, 1234); // Not mDNS.
    assert(!airdrop_advert_extract_mdns_udp(ipv6_packet, total, &dns, &dns_length, &source_port));
    put_be16(ipv6_packet + 42, 5353);
    put_be16(ipv6_packet + 44, (uint16_t)(udp_length + 1)); // UDP exceeds IPv6 payload.
    assert(!airdrop_advert_extract_mdns_udp(ipv6_packet, total, &dns, &dns_length, &source_port));
    put_be16(ipv6_packet + 44, 19); // Too short to carry a DNS header.
    assert(!airdrop_advert_extract_mdns_udp(ipv6_packet, total, &dns, &dns_length, &source_port));
    ipv6_packet[0] = 0x40; // Not IPv6.
    put_be16(ipv6_packet + 44, (uint16_t)udp_length);
    assert(!airdrop_advert_extract_mdns_udp(ipv6_packet, total, &dns, &dns_length, &source_port));

    assert(airdrop_advert_name_has_token("f85b1b920e78._AIRDROP._tcp.local", "_airdrop"));
    assert(airdrop_advert_name_has_token("_services._dns-sd._udp.local", "_dns-sd._udp"));
    assert(!airdrop_advert_name_has_token("example.com", "_airdrop"));
    assert(!airdrop_advert_name_has_token(NULL, "_airdrop"));
    assert(!airdrop_advert_name_has_token("example.com", ""));
}

int main(void)
{
    test_announcement();
    test_queries();
    test_build_query();
    test_parse_response();
    test_typed_responses();
    test_legacy_unicast_response();
    test_compressed_names_and_malformed();
    test_extract_mdns_udp();
    return 0;
}
