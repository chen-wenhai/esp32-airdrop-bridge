#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AIRDROP_ADVERT_FLAGS_ANONYMOUS 136u
#define AIRDROP_ADVERT_MDNS_PORT 5353u

typedef struct {
    bool wanted;
    bool unicast;
} airdrop_mdns_query_t;

// Formats the 6-byte MAC as 12 lowercase hexadecimal characters plus NUL.
void airdrop_advert_service_id(const uint8_t mac[6], char output[13]);

// Builds an unsolicited mDNS response for <service_id>._airdrop._tcp.local:
// PTR in answer section, SRV (port), TXT "flags=<flags>", and AAAA (ipv6)
// in additional section. Returns packet length or 0 on error.
size_t airdrop_advert_build_announcement(uint8_t *packet, size_t capacity,
                                         const char *service_id, const char *host_name,
                                         uint16_t port, uint32_t flags,
                                         const uint8_t ipv6[16]);

// Inspects an mDNS query for our PTR (_airdrop._tcp.local), SRV/TXT
// (<service_id>._airdrop._tcp.local), or AAAA (<host_name>.local) questions.
bool airdrop_advert_parse_query(const uint8_t *packet, size_t length,
                                const char *service_id, const char *host_name,
                                airdrop_mdns_query_t *query);
