#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "airdrop_advert.h"

// Sender-side mDNS receiver discovery: consumes parsed mDNS responses (e.g.
// iPhone's _airdrop._tcp PTR/SRV/TXT/AAAA records) and reconstructs a complete
// receiver endpoint: service instance, host, IPv6 address, TCP port and TXT
// flags. Records may arrive in any order and across multiple messages.

#define AIRDROP_SENDER_MAX_PEERS 4U
#define AIRDROP_SENDER_NAME_BYTES 128U

typedef struct {
    char instance[AIRDROP_SENDER_NAME_BYTES];
    char host[AIRDROP_SENDER_NAME_BYTES];
    uint8_t ipv6[16];
    uint16_t port;
    uint32_t flags;
    bool has_ptr;
    bool has_srv;
    bool has_txt;
    bool has_aaaa;
} airdrop_sender_peer_t;

typedef struct {
    airdrop_sender_peer_t peers[AIRDROP_SENDER_MAX_PEERS];
    size_t count;
} airdrop_sender_peer_table_t;

void airdrop_sender_peer_table_reset(airdrop_sender_peer_table_t *table);

// Merges the records of a parsed mDNS message into the table. Only
// _airdrop._tcp related records are considered; records for other services are
// ignored. A peer is complete only when PTR (instance), SRV (host+port), TXT
// (flags) and AAAA (IPv6) have all been observed.
void airdrop_sender_peer_table_add_message(airdrop_sender_peer_table_t *table,
                                           const airdrop_mdns_message_t *message);

// True when PTR, SRV, TXT and AAAA have all been observed and the port is set.
bool airdrop_sender_peer_complete(const airdrop_sender_peer_t *peer);

// Returns the first complete receiver endpoint, or NULL when none is complete.
const airdrop_sender_peer_t *airdrop_sender_peer_select(const airdrop_sender_peer_table_t *table);

// Formats an IPv6 link-local address as "[xxxx:xxxx:...:xxxx]" for HTTP Host.
size_t airdrop_sender_format_ipv6_host(const uint8_t ipv6[16], char *output, size_t capacity);
