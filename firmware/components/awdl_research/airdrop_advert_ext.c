#include "airdrop_advert_ext.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    uint8_t *bytes;
    size_t capacity;
    size_t pos;
    int failed;
} ext_writer_t;

static void w8(ext_writer_t *w, uint8_t v)
{
    if (w->failed || w->pos >= w->capacity) {
        w->failed = 1;
        return;
    }
    w->bytes[w->pos++] = v;
}

static void w16(ext_writer_t *w, uint16_t v)
{
    w8(w, (uint8_t)(v >> 8));
    w8(w, (uint8_t)v);
}

static void w32(ext_writer_t *w, uint32_t v)
{
    w16(w, (uint16_t)(v >> 16));
    w16(w, (uint16_t)v);
}

static void wbytes(ext_writer_t *w, const void *data, size_t n)
{
    if (w->failed || n > w->capacity - w->pos) {
        w->failed = 1;
        return;
    }
    memcpy(w->bytes + w->pos, data, n);
    w->pos += n;
}

static void wname(ext_writer_t *w, const char *name)
{
    while (*name) {
        const char *dot = strchr(name, '.');
        const size_t n = dot ? (size_t)(dot - name) : strlen(name);
        if (n == 0 || n > 63) {
            w->failed = 1;
            return;
        }
        w8(w, (uint8_t)n);
        wbytes(w, name, n);
        if (!dot) {
            break;
        }
        name = dot + 1;
    }
    w8(w, 0);
}

static void rr_head(ext_writer_t *w, uint16_t type, uint16_t dns_class, uint32_t ttl)
{
    w16(w, type);
    w16(w, dns_class);
    w32(w, ttl);
    const size_t length_pos = w->pos;
    w16(w, 0);
    if (w->failed) {
        return;
    }
    // The caller patches the length after writing the RDATA.
    (void)length_pos;
}

static void rr_finish(ext_writer_t *w, size_t length_pos)
{
    if (w->failed || length_pos + 2 > w->capacity) {
        w->failed = 1;
        return;
    }
    const size_t n = w->pos - (length_pos + 2);
    if (n > 0xffff) {
        w->failed = 1;
        return;
    }
    w->bytes[length_pos] = (uint8_t)(n >> 8);
    w->bytes[length_pos + 1] = (uint8_t)n;
}

static void put_pair_service(ext_writer_t *w, const char *svc, uint16_t port,
                             const char *host, const char *host_name,
                             const char *service_id)
{
    char inst[128];
    char sid[48], at[24], dnm[32];
    snprintf(inst, sizeof(inst), "%s.%s", host_name, svc);
    snprintf(sid, sizeof(sid), "sid=%c%c%c%c%c%c%c%c-%c%c%c%c-4D5E-8F00-%c%c%c%c%c%c%c%c%c%c%c%c",
             service_id[0], service_id[1], service_id[2], service_id[3],
             service_id[4], service_id[5], service_id[6], service_id[7],
             service_id[8], service_id[9], service_id[10], service_id[11],
             service_id[0], service_id[1], service_id[2], service_id[3],
             service_id[4], service_id[5], service_id[6], service_id[7],
             service_id[8], service_id[9], service_id[10], service_id[11]);
    snprintf(at, sizeof(at), "at=%s", service_id);
    snprintf(dnm, sizeof(dnm), "dnm=%s", host_name);
    // Caller supplied lower-case hex; pairing UUID in ESP32Drop is upper-case.
    for (char *p = sid; *p; ++p) {
        if (*p >= 'a' && *p <= 'f') {
            *p = (char)(*p - 'a' + 'A');
        }
    }
    wname(w, svc);
    rr_head(w, 12, 1, 4500);
    const size_t l1 = w->pos - 2;
    wname(w, inst);
    rr_finish(w, l1);

    wname(w, inst);
    rr_head(w, 33, 0x8001, 120);
    const size_t l2 = w->pos - 2;
    w16(w, 0);
    w16(w, 0);
    w16(w, port);
    wname(w, host);
    rr_finish(w, l2);

    wname(w, inst);
    rr_head(w, 16, 0x8001, 120);
    const size_t l3 = w->pos - 2;
    const char *kv[4] = {"sn=com.apple.sharingd.AirDrop", at, sid, dnm};
    for (int i = 0; i < 4; ++i) {
        const size_t n = strlen(kv[i]);
        w8(w, (uint8_t)n);
        wbytes(w, kv[i], n);
    }
    rr_finish(w, l3);
}

size_t airdrop_advert_ext_build(uint8_t *packet, size_t capacity,
                                const char *service_id, const char *host_name,
                                uint16_t port, const uint8_t ipv6[16])
{
    if (!packet || !service_id || strlen(service_id) != 12 || !host_name ||
        !*host_name || !ipv6 || !port || capacity < 12) {
        return 0;
    }
    ext_writer_t w = {.bytes = packet, .capacity = capacity};
    w8(&w, 0); w8(&w, 0);                 // id
    w8(&w, 0x84); w8(&w, 0x00);           // authoritative response
    w16(&w, 0);                           // qdcount
    w16(&w, 12);                          // ancount
    w16(&w, 0);                           // nscount
    w16(&w, 0);                           // arcount

    char inst[48], host[48];
    snprintf(inst, sizeof(inst), "%s._airdrop._tcp.local", service_id);
    snprintf(host, sizeof(host), "%s.local", host_name);

    wname(&w, "_airdrop._tcp.local");
    rr_head(&w, 12, 1, 4500);
    size_t l = w.pos - 2;
    wname(&w, inst);
    rr_finish(&w, l);

    wname(&w, inst);
    rr_head(&w, 33, 0x8001, 120);
    l = w.pos - 2;
    w16(&w, 0); w16(&w, 0); w16(&w, port);
    wname(&w, host);
    rr_finish(&w, l);

    wname(&w, inst);
    rr_head(&w, 16, 0x8001, 120);
    l = w.pos - 2;
    {
        static const char txt[] = "flags=1019";
        w8(&w, (uint8_t)(sizeof(txt) - 1));
        wbytes(&w, txt, sizeof(txt) - 1);
    }
    rr_finish(&w, l);

    wname(&w, host);
    rr_head(&w, 28, 0x8001, 120);
    l = w.pos - 2;
    wbytes(&w, ipv6, 16);
    rr_finish(&w, l);

    // NSEC host: AAAA exists, A does not (stops iOS re-querying A forever).
    wname(&w, host);
    rr_head(&w, 47, 0x8001, 120);
    l = w.pos - 2;
    wname(&w, host);
    w8(&w, 0x00); w8(&w, 0x04); w16(&w, 0); w8(&w, 0x00); w8(&w, 0x08);
    rr_finish(&w, l);

    // NSEC instance: SRV + TXT exist.
    wname(&w, inst);
    rr_head(&w, 47, 0x8001, 120);
    l = w.pos - 2;
    wname(&w, inst);
    w8(&w, 0x00); w8(&w, 0x05); w16(&w, 0); w8(&w, 0x80); w8(&w, 0x00); w8(&w, 0x40);
    rr_finish(&w, l);

    put_pair_service(&w, "_applicationServicePairing._tcp.local", 54763, host,
                     host_name, service_id);
    put_pair_service(&w, "_appSvcPrePair._tcp.local", 54764, host, host_name, service_id);
    return w.failed ? 0 : w.pos;
}
