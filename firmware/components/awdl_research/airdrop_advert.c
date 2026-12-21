#include "airdrop_advert.h"

#include <stdio.h>
#include <string.h>

enum {
    DNS_HEADER_BYTES = 12,
    DNS_TTL_SECONDS = 120,
    DNS_LEGACY_TTL_SECONDS = 10,
    DNS_TYPE_PTR = 12,
    DNS_TYPE_TXT = 16,
    DNS_TYPE_AAAA = 28,
    DNS_TYPE_SRV = 33,
    DNS_TYPE_ANY = 255,
    DNS_CLASS_IN = 1,
    DNS_CLASS_FLUSH = 0x8001,
    DNS_MAX_JUMPS = 16,
    DNS_RR_HEADER_BYTES = 10,
    DNS_IPV6_HEADER_BYTES = 40,
    DNS_UDP_HEADER_BYTES = 8,
    DNS_MIN_QUESTION_BYTES = 5,
};

typedef struct {
    uint8_t *bytes;
    size_t capacity;
    size_t position;
    bool failed;
} dns_writer_t;

static void write_u8(dns_writer_t *w, uint8_t value)
{
    if (w->failed || w->position >= w->capacity) {
        w->failed = true;
        return;
    }
    w->bytes[w->position++] = value;
}

static void write_u16(dns_writer_t *w, uint16_t value)
{
    write_u8(w, (uint8_t)(value >> 8));
    write_u8(w, (uint8_t)value);
}

static void write_u32(dns_writer_t *w, uint32_t value)
{
    write_u16(w, (uint16_t)(value >> 16));
    write_u16(w, (uint16_t)value);
}

static void write_bytes(dns_writer_t *w, const void *data, size_t length)
{
    if (w->failed || length > w->capacity - w->position) {
        w->failed = true;
        return;
    }
    memcpy(w->bytes + w->position, data, length);
    w->position += length;
}

static void write_label(dns_writer_t *w, const char *label)
{
    const size_t length = strlen(label);
    write_u8(w, (uint8_t)length);
    write_bytes(w, label, length);
}

static void write_airdrop_type(dns_writer_t *w)
{
    write_label(w, "_airdrop");
    write_label(w, "_tcp");
    write_label(w, "local");
    write_u8(w, 0);
}

static void write_instance(dns_writer_t *w, const char *service_id)
{
    write_label(w, service_id);
    write_airdrop_type(w);
}

static void write_host(dns_writer_t *w, const char *host_name)
{
    write_label(w, host_name);
    write_label(w, "local");
    write_u8(w, 0);
}

static void write_dotted_name(dns_writer_t *w, const char *name)
{
    if (!name || *name == '\0') {
        w->failed = true;
        return;
    }
    const char *label = name;
    for (;;) {
        const char *dot = strchr(label, '.');
        const size_t length = dot ? (size_t)(dot - label) : strlen(label);
        if (length == 0 || length > 63) {
            w->failed = true;
            return;
        }
        write_u8(w, (uint8_t)length);
        write_bytes(w, label, length);
        if (!dot) {
            break;
        }
        label = dot + 1;
    }
    write_u8(w, 0);
}

static void write_record_head(dns_writer_t *w, uint16_t type, uint16_t dns_class,
                              uint32_t ttl, uint16_t data_length)
{
    write_u16(w, type);
    write_u16(w, dns_class);
    write_u32(w, ttl);
    write_u16(w, data_length);
}

size_t airdrop_advert_build_query(uint8_t *packet, size_t capacity, const char *name,
                                  uint16_t type, bool unicast_response)
{
    if (!packet || !name || capacity < DNS_HEADER_BYTES + DNS_MIN_QUESTION_BYTES + 1U) {
        return 0;
    }
    memset(packet, 0, DNS_HEADER_BYTES);
    packet[5] = 1U;
    dns_writer_t w = {.bytes = packet, .capacity = capacity, .position = DNS_HEADER_BYTES};
    write_dotted_name(&w, name);
    write_u16(&w, type);
    write_u16(&w, (uint16_t)(DNS_CLASS_IN | (unicast_response ? 0x8000U : 0U)));
    return w.failed ? 0 : w.position;
}

static bool valid_label(const char *label, size_t maximum)
{
    if (!label) {
        return false;
    }
    const size_t length = strlen(label);
    if (length == 0 || length > maximum) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        const char c = label[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-')) {
            return false;
        }
    }
    return true;
}

static unsigned popcount4(unsigned value)
{
    unsigned count = 0;
    for (unsigned i = 0; i < 4; ++i) {
        count += (value >> i) & 1u;
    }
    return count;
}

void airdrop_advert_service_id(const uint8_t mac[6], char output[13])
{
    static const char digits[] = "0123456789abcdef";
    if (!mac || !output) {
        return;
    }
    for (unsigned i = 0; i < 6; ++i) {
        output[i * 2] = digits[mac[i] >> 4];
        output[i * 2 + 1] = digits[mac[i] & 0x0f];
    }
    output[12] = '\0';
}

static void write_advertised_record(dns_writer_t *w, unsigned bit, const char *service_id,
                                    const char *host_name, uint16_t port, const char *txt,
                                    size_t txt_length, const uint8_t ipv6[16],
                                    bool legacy_unicast)
{
    const uint16_t unique_class = legacy_unicast ? DNS_CLASS_IN : DNS_CLASS_FLUSH;
    const uint32_t ttl = legacy_unicast ? DNS_LEGACY_TTL_SECONDS : DNS_TTL_SECONDS;
    if (bit == AIRDROP_MDNS_RECORD_PTR) {
        const uint16_t instance_bytes =
            (uint16_t)(1 + strlen(service_id) + 21);
        write_airdrop_type(w);
        write_record_head(w, DNS_TYPE_PTR, DNS_CLASS_IN, ttl, instance_bytes);
        write_instance(w, service_id);
    } else if (bit == AIRDROP_MDNS_RECORD_SRV) {
        const uint16_t host_bytes = (uint16_t)(1 + strlen(host_name) + 7);
        write_instance(w, service_id);
        write_record_head(w, DNS_TYPE_SRV, unique_class, ttl,
                          (uint16_t)(6 + host_bytes));
        write_u16(w, 0); // Priority.
        write_u16(w, 0); // Weight.
        write_u16(w, port);
        write_host(w, host_name);
    } else if (bit == AIRDROP_MDNS_RECORD_TXT) {
        write_instance(w, service_id);
        write_record_head(w, DNS_TYPE_TXT, unique_class, ttl,
                          (uint16_t)(1 + txt_length));
        write_u8(w, (uint8_t)txt_length);
        write_bytes(w, txt, txt_length);
    } else if (bit == AIRDROP_MDNS_RECORD_AAAA) {
        write_host(w, host_name);
        write_record_head(w, DNS_TYPE_AAAA, unique_class, ttl, 16);
        write_bytes(w, ipv6, 16);
    }
}

size_t airdrop_advert_build_response(uint8_t *packet, size_t capacity,
                                     const char *service_id, const char *host_name,
                                     uint16_t port, uint32_t flags,
                                     const uint8_t ipv6[16], unsigned answer_mask,
                                     bool legacy_unicast, uint16_t transaction_id,
                                     const airdrop_mdns_question_t *questions,
                                     size_t question_count)
{
    if (!packet || !ipv6 || port == 0 || flags == 0 || !service_id ||
        strlen(service_id) != 12 || !valid_label(service_id, 12) ||
        !valid_label(host_name, 31) || capacity < DNS_HEADER_BYTES ||
        (legacy_unicast && question_count != 0 && !questions)) {
        return 0;
    }
    if (question_count > AIRDROP_MDNS_MAX_QUESTIONS) {
        question_count = AIRDROP_MDNS_MAX_QUESTIONS;
    }
    const unsigned answers = answer_mask & AIRDROP_MDNS_RECORD_ALL;
    if (answers == 0) {
        return 0;
    }
    const unsigned additionals = AIRDROP_MDNS_RECORD_ALL & ~answers;

    char txt[24];
    const int txt_length = snprintf(txt, sizeof(txt), "flags=%lu", (unsigned long)flags);
    if (txt_length <= 0 || txt_length >= (int)sizeof(txt)) {
        return 0;
    }

    dns_writer_t w = {.bytes = packet, .capacity = capacity};
    write_u16(&w, legacy_unicast ? transaction_id : 0);
    write_u16(&w, 0x8400);
    write_u16(&w, legacy_unicast ? (uint16_t)question_count : 0);
    write_u16(&w, (uint16_t)popcount4(answers));
    write_u16(&w, 0);
    write_u16(&w, (uint16_t)popcount4(additionals));

    if (legacy_unicast) {
        for (size_t i = 0; i < question_count; ++i) {
            write_dotted_name(&w, questions[i].name);
            write_u16(&w, questions[i].type);
            write_u16(&w, questions[i].dns_class);
        }
    }

    static const unsigned bits[] = {
        AIRDROP_MDNS_RECORD_PTR, AIRDROP_MDNS_RECORD_SRV,
        AIRDROP_MDNS_RECORD_TXT, AIRDROP_MDNS_RECORD_AAAA,
    };
    for (size_t pass = 0; pass < 2; ++pass) {
        const unsigned selected = pass == 0 ? answers : additionals;
        for (size_t i = 0; i < sizeof(bits) / sizeof(bits[0]); ++i) {
            if ((selected & bits[i]) != 0) {
                write_advertised_record(&w, bits[i], service_id, host_name, port, txt,
                                        (size_t)txt_length, ipv6, legacy_unicast);
            }
        }
    }
    return w.failed ? 0 : w.position;
}

size_t airdrop_advert_build_announcement(uint8_t *packet, size_t capacity,
                                         const char *service_id, const char *host_name,
                                         uint16_t port, uint32_t flags,
                                         const uint8_t ipv6[16])
{
    return airdrop_advert_build_response(packet, capacity, service_id, host_name, port,
                                         flags, ipv6, AIRDROP_MDNS_RECORD_PTR, false, 0,
                                         NULL, 0);
}

static uint16_t read_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] << 8) | p[1];
}

static uint32_t read_u32(const uint8_t *p)
{
    return ((uint32_t)read_u16(p) << 16) | read_u16(p + 2);
}

static bool name_equals(const char *a, const char *b)
{
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') {
            ca = (unsigned char)(ca + ('a' - 'A'));
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = (unsigned char)(cb + ('a' - 'A'));
        }
        if (ca != cb) {
            return false;
        }
    }
    return *a == '\0' && *b == '\0';
}

bool airdrop_advert_name_has_token(const char *name, const char *token)
{
    if (!name || !token || *token == '\0') {
        return false;
    }
    const size_t token_length = strlen(token);
    for (const char *start = name; *start; ++start) {
        size_t matched = 0;
        while (matched < token_length && start[matched]) {
            unsigned char a = (unsigned char)start[matched];
            unsigned char b = (unsigned char)token[matched];
            if (a >= 'A' && a <= 'Z') {
                a = (unsigned char)(a + ('a' - 'A'));
            }
            if (b >= 'A' && b <= 'Z') {
                b = (unsigned char)(b + ('a' - 'A'));
            }
            if (a != b) {
                break;
            }
            ++matched;
        }
        if (matched == token_length) {
            return true;
        }
    }
    return false;
}

static bool read_name(const uint8_t *packet, size_t length, size_t offset,
                      char *output, size_t output_capacity, size_t *consumed)
{
    if (!packet || !output || output_capacity == 0 || offset >= length) {
        return false;
    }
    size_t position = offset;
    size_t written = 0;
    size_t encoded = 0;
    unsigned jumps = 0;
    bool jumped = false;
    while (position < length) {
        const uint8_t label_length = packet[position];
        if ((label_length & 0xc0) == 0xc0) {
            if (position + 1 >= length || ++jumps > DNS_MAX_JUMPS) {
                return false;
            }
            const size_t target = ((size_t)(label_length & 0x3f) << 8) | packet[position + 1];
            if (target >= length) {
                return false;
            }
            if (!jumped) {
                encoded += 2;
            }
            position = target;
            jumped = true;
            continue;
        }
        if ((label_length & 0xc0) != 0 || label_length > 63) {
            return false;
        }
        ++position;
        if (!jumped) {
            ++encoded;
        }
        if (label_length == 0) {
            output[written] = '\0';
            *consumed = encoded;
            return true;
        }
        if (position + label_length > length ||
            written + (written == 0 ? 0 : 1) + label_length >= output_capacity) {
            return false;
        }
        if (written != 0) {
            output[written++] = '.';
        }
        memcpy(output + written, packet + position, label_length);
        written += label_length;
        position += label_length;
        if (!jumped) {
            encoded += label_length;
        }
    }
    return false;
}

static bool parse_txt(const uint8_t *rdata, size_t rdata_length, airdrop_mdns_record_t *record)
{
    size_t offset = 0;
    size_t written = 0;
    record->has_text = true;
    while (offset < rdata_length) {
        const size_t part = rdata[offset++];
        if (part > rdata_length - offset) {
            return false;
        }
        if (written != 0 && written + 1 < AIRDROP_MDNS_TXT_MAX) {
            record->text[written++] = ';';
        }
        for (size_t i = 0; i < part && written + 1 < AIRDROP_MDNS_TXT_MAX; ++i) {
            const uint8_t c = rdata[offset + i];
            record->text[written++] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
        }
        offset += part;
    }
    record->text[written] = '\0';
    return true;
}

bool airdrop_advert_parse_message(const uint8_t *packet, size_t length,
                                  airdrop_mdns_message_t *message)
{
    if (!packet || !message || length < DNS_HEADER_BYTES) {
        return false;
    }
    memset(message, 0, sizeof(*message));
    message->id = read_u16(packet);
    message->flags = read_u16(packet + 2);
    message->is_response = (message->flags & 0x8000) != 0;
    message->question_count = read_u16(packet + 4);
    message->answer_count = read_u16(packet + 6);
    message->authority_count = read_u16(packet + 8);
    message->additional_count = read_u16(packet + 10);

    size_t offset = DNS_HEADER_BYTES;
    for (unsigned q = 0; q < message->question_count; ++q) {
        char name[AIRDROP_MDNS_NAME_MAX];
        size_t consumed = 0;
        if (!read_name(packet, length, offset, name, sizeof(name), &consumed) ||
            consumed > length - offset || offset + consumed + 4 > length) {
            return false;
        }
        if (message->stored_questions < AIRDROP_MDNS_MAX_QUESTIONS) {
            airdrop_mdns_question_t *question =
                &message->questions[message->stored_questions++];
            memcpy(question->name, name, strlen(name) + 1);
            question->type = read_u16(packet + offset + consumed);
            question->dns_class = read_u16(packet + offset + consumed + 2);
            question->unicast = (question->dns_class & 0x8000) != 0;
            question->matches = false;
        }
        offset += consumed + 4;
    }

    const uint16_t section_counts[3] = {
        message->answer_count,
        message->authority_count,
        message->additional_count,
    };
    for (unsigned section = 0; section < 3; ++section) {
        for (unsigned r = 0; r < section_counts[section]; ++r) {
            char owner[AIRDROP_MDNS_NAME_MAX];
            size_t name_consumed = 0;
            if (!read_name(packet, length, offset, owner, sizeof(owner), &name_consumed) ||
                name_consumed > length - offset ||
                offset + name_consumed + DNS_RR_HEADER_BYTES > length) {
                return false;
            }
            const size_t fixed = offset + name_consumed;
            const uint16_t type = read_u16(packet + fixed);
            const uint16_t dns_class = read_u16(packet + fixed + 2);
            const uint32_t ttl = read_u32(packet + fixed + 4);
            const uint16_t rdlength = read_u16(packet + fixed + 8);
            const size_t data_offset = fixed + DNS_RR_HEADER_BYTES;
            if ((size_t)rdlength > length - data_offset) {
                return false;
            }

            if (message->stored_records < AIRDROP_MDNS_MAX_RECORDS) {
                airdrop_mdns_record_t *record =
                    &message->records[message->stored_records++];
                memcpy(record->owner, owner, strlen(owner) + 1);
                record->type = type;
                record->dns_class = dns_class;
                record->ttl = ttl;
                record->rdlength = rdlength;
                record->section = (uint8_t)section;
                const uint8_t *rdata = packet + data_offset;
                if (type == DNS_TYPE_PTR) {
                    size_t consumed = 0;
                    if (!read_name(packet, length, data_offset, record->target,
                                   sizeof(record->target), &consumed) ||
                        consumed > rdlength) {
                        return false;
                    }
                    record->has_target = true;
                } else if (type == DNS_TYPE_SRV) {
                    if (rdlength < 7) {
                        return false;
                    }
                    size_t consumed = 0;
                    if (!read_name(packet, length, data_offset + 6, record->target,
                                   sizeof(record->target), &consumed) ||
                        consumed > (size_t)rdlength - 6) {
                        return false;
                    }
                    record->port = read_u16(rdata + 4);
                    record->has_port = true;
                    record->has_target = true;
                } else if (type == DNS_TYPE_TXT) {
                    if (!parse_txt(rdata, rdlength, record)) {
                        return false;
                    }
                } else if (type == DNS_TYPE_AAAA) {
                    if (rdlength == 16) {
                        memcpy(record->ipv6, rdata, 16);
                        record->has_ipv6 = true;
                    }
                }
            }
            offset = data_offset + rdlength;
        }
    }
    return true;
}

bool airdrop_advert_query_from_message(airdrop_mdns_message_t *message,
                                       const char *service_id, const char *host_name,
                                       airdrop_mdns_query_t *query)
{
    if (!message || !service_id || !host_name || !query || message->is_response ||
        message->question_count == 0) {
        return false;
    }
    memset(query, 0, sizeof(*query));
    char service_name[64];
    char instance_name[96];
    char host_fqdn[64];
    snprintf(service_name, sizeof(service_name), "_airdrop._tcp.local");
    snprintf(instance_name, sizeof(instance_name), "%s._airdrop._tcp.local", service_id);
    snprintf(host_fqdn, sizeof(host_fqdn), "%s.local", host_name);

    for (unsigned q = 0; q < message->stored_questions; ++q) {
        airdrop_mdns_question_t *question = &message->questions[q];
        if ((question->dns_class & 0x7fff) != DNS_CLASS_IN) {
            continue;
        }
        unsigned record_bit = 0;
        if (name_equals(question->name, service_name) &&
            (question->type == DNS_TYPE_PTR || question->type == DNS_TYPE_ANY)) {
            record_bit = AIRDROP_MDNS_RECORD_PTR;
        } else if (name_equals(question->name, instance_name)) {
            if (question->type == DNS_TYPE_SRV || question->type == DNS_TYPE_ANY) {
                record_bit |= AIRDROP_MDNS_RECORD_SRV;
            }
            if (question->type == DNS_TYPE_TXT || question->type == DNS_TYPE_ANY) {
                record_bit |= AIRDROP_MDNS_RECORD_TXT;
            }
        } else if (name_equals(question->name, host_fqdn) &&
                   (question->type == DNS_TYPE_AAAA || question->type == DNS_TYPE_ANY)) {
            record_bit = AIRDROP_MDNS_RECORD_AAAA;
        }
        if (record_bit != 0) {
            question->matches = true;
            query->wanted = true;
            query->record_mask |= record_bit;
            if (question->unicast) {
                query->unicast = true;
            }
        }
    }
    return query->wanted;
}

bool airdrop_advert_parse_query(const uint8_t *packet, size_t length,
                                const char *service_id, const char *host_name,
                                airdrop_mdns_query_t *query)
{
    if (!service_id || !host_name || !query) {
        return false;
    }
    airdrop_mdns_message_t message;
    if (!airdrop_advert_parse_message(packet, length, &message)) {
        return false;
    }
    return airdrop_advert_query_from_message(&message, service_id, host_name, query);
}

bool airdrop_advert_extract_mdns_udp(const uint8_t *ipv6_packet, size_t length,
                                     const uint8_t **dns, size_t *dns_length,
                                     uint16_t *source_port)
{
    if (!ipv6_packet || !dns || !dns_length || !source_port ||
        length < DNS_IPV6_HEADER_BYTES + DNS_UDP_HEADER_BYTES + DNS_HEADER_BYTES ||
        (ipv6_packet[0] >> 4) != 6 || ipv6_packet[6] != 17) {
        return false;
    }
    const size_t ipv6_payload = read_u16(ipv6_packet + 4);
    if (ipv6_payload > length - DNS_IPV6_HEADER_BYTES ||
        ipv6_payload < DNS_UDP_HEADER_BYTES + DNS_HEADER_BYTES) {
        return false;
    }
    const uint8_t *udp = ipv6_packet + DNS_IPV6_HEADER_BYTES;
    const uint16_t sport = read_u16(udp);
    const uint16_t dport = read_u16(udp + 2);
    const uint16_t udp_length = read_u16(udp + 4);
    if (dport != AIRDROP_ADVERT_MDNS_PORT || sport == 0 ||
        udp_length < DNS_UDP_HEADER_BYTES + DNS_HEADER_BYTES ||
        (size_t)udp_length > ipv6_payload) {
        return false;
    }
    *source_port = sport;
    *dns = udp + DNS_UDP_HEADER_BYTES;
    *dns_length = (size_t)udp_length - DNS_UDP_HEADER_BYTES;
    return true;
}
