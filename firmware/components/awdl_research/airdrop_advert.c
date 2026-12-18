#include "airdrop_advert.h"

#include <stdio.h>
#include <string.h>

enum {
    DNS_HEADER_BYTES = 12,
    DNS_TTL_SECONDS = 120,
    DNS_TYPE_PTR = 12,
    DNS_TYPE_TXT = 16,
    DNS_TYPE_AAAA = 28,
    DNS_TYPE_SRV = 33,
    DNS_TYPE_ANY = 255,
    DNS_CLASS_IN = 1,
    DNS_CLASS_FLUSH = 0x8001,
    DNS_MAX_QUESTIONS = 32,
    DNS_MAX_JUMPS = 16,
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

static void write_record_head(dns_writer_t *w, uint16_t type, uint16_t dns_class,
                              uint16_t data_length)
{
    write_u16(w, type);
    write_u16(w, dns_class);
    write_u32(w, DNS_TTL_SECONDS);
    write_u16(w, data_length);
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

size_t airdrop_advert_build_announcement(uint8_t *packet, size_t capacity,
                                         const char *service_id, const char *host_name,
                                         uint16_t port, uint32_t flags,
                                         const uint8_t ipv6[16])
{
    if (!packet || !ipv6 || port == 0 || flags == 0 || strlen(service_id) != 12 ||
        !valid_label(service_id, 12) || !valid_label(host_name, 31) ||
        capacity < DNS_HEADER_BYTES) {
        return 0;
    }
    char txt[24];
    const int txt_length = snprintf(txt, sizeof(txt), "flags=%lu", (unsigned long)flags);
    if (txt_length <= 0 || txt_length >= (int)sizeof(txt)) {
        return 0;
    }

    dns_writer_t w = {.bytes = packet, .capacity = capacity};
    write_u16(&w, 0);          // Transaction id is zero for mDNS.
    write_u16(&w, 0x8400);     // Authoritative response.
    write_u16(&w, 0);          // No questions.
    write_u16(&w, 1);          // One answer: PTR.
    write_u16(&w, 0);          // No authority records.
    write_u16(&w, 3);          // Additional: SRV, TXT, AAAA.

    const uint16_t instance_bytes = (uint16_t)(1 + strlen(service_id) + 21);
    const uint16_t host_bytes = (uint16_t)(1 + strlen(host_name) + 7);

    write_airdrop_type(&w);
    write_record_head(&w, DNS_TYPE_PTR, DNS_CLASS_IN, instance_bytes);
    write_instance(&w, service_id);

    write_instance(&w, service_id);
    write_record_head(&w, DNS_TYPE_SRV, DNS_CLASS_FLUSH, (uint16_t)(6 + host_bytes));
    write_u16(&w, 0); // Priority.
    write_u16(&w, 0); // Weight.
    write_u16(&w, port);
    write_host(&w, host_name);

    write_instance(&w, service_id);
    write_record_head(&w, DNS_TYPE_TXT, DNS_CLASS_FLUSH, (uint16_t)(1 + txt_length));
    write_u8(&w, (uint8_t)txt_length);
    write_bytes(&w, txt, (size_t)txt_length);

    write_host(&w, host_name);
    write_record_head(&w, DNS_TYPE_AAAA, DNS_CLASS_FLUSH, 16);
    write_bytes(&w, ipv6, 16);
    return w.failed ? 0 : w.position;
}

static uint16_t read_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] << 8) | p[1];
}

static bool name_equals(const char *a, const char *b)
{
    while (*a && *b) {
        char ca = *a++;
        char cb = *b++;
        if (ca >= 'A' && ca <= 'Z') {
            ca = (char)(ca + ('a' - 'A'));
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = (char)(cb + ('a' - 'A'));
        }
        if (ca != cb) {
            return false;
        }
    }
    return *a == '\0' && *b == '\0';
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

bool airdrop_advert_parse_query(const uint8_t *packet, size_t length,
                                const char *service_id, const char *host_name,
                                airdrop_mdns_query_t *query)
{
    if (!packet || !service_id || !host_name || !query || length < DNS_HEADER_BYTES ||
        (read_u16(packet + 2) & 0x8000) != 0) {
        return false;
    }
    query->wanted = false;
    query->unicast = false;
    const unsigned questions = read_u16(packet + 4);
    if (questions == 0 || questions > DNS_MAX_QUESTIONS) {
        return false;
    }
    char service_name[64];
    char instance_name[96];
    char host_fqdn[64];
    snprintf(service_name, sizeof(service_name), "_airdrop._tcp.local");
    snprintf(instance_name, sizeof(instance_name), "%s._airdrop._tcp.local", service_id);
    snprintf(host_fqdn, sizeof(host_fqdn), "%s.local", host_name);

    size_t offset = DNS_HEADER_BYTES;
    for (unsigned q = 0; q < questions; ++q) {
        char name[128];
        size_t consumed = 0;
        if (!read_name(packet, length, offset, name, sizeof(name), &consumed) ||
            consumed > length - offset || offset + consumed + 4 > length) {
            return false;
        }
        offset += consumed;
        const uint16_t type = read_u16(packet + offset);
        const uint16_t dns_class = read_u16(packet + offset + 2);
        offset += 4;
        bool matches = false;
        if (name_equals(name, service_name) && (type == DNS_TYPE_PTR || type == DNS_TYPE_ANY)) {
            matches = true;
        } else if (name_equals(name, instance_name) &&
                   (type == DNS_TYPE_SRV || type == DNS_TYPE_TXT || type == DNS_TYPE_ANY)) {
            matches = true;
        } else if (name_equals(name, host_fqdn) && (type == DNS_TYPE_AAAA || type == DNS_TYPE_ANY)) {
            matches = true;
        }
        if (matches) {
            query->wanted = true;
            if ((dns_class & 0x8000) != 0) {
                query->unicast = true;
            }
        }
    }
    return query->wanted;
}
