#include "airdrop_sender_peer.h"

#include <stdio.h>
#include <string.h>

static bool name_equals_ci(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0') {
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

static void copy_name(char *destination, size_t capacity, const char *source)
{
    if (capacity == 0) {
        return;
    }
    size_t length = strlen(source);
    while (length > 0 && source[length - 1] == '.') {
        --length;
    }
    if (length >= capacity) {
        length = capacity - 1;
    }
    memcpy(destination, source, length);
    destination[length] = '\0';
}

static airdrop_sender_peer_t *find_or_add(airdrop_sender_peer_table_t *table, const char *instance)
{
    for (size_t i = 0; i < table->count; ++i) {
        if (name_equals_ci(table->peers[i].instance, instance)) {
            return &table->peers[i];
        }
    }
    if (table->count >= AIRDROP_SENDER_MAX_PEERS) {
        return NULL;
    }
    airdrop_sender_peer_t *peer = &table->peers[table->count++];
    memset(peer, 0, sizeof(*peer));
    copy_name(peer->instance, sizeof(peer->instance), instance);
    return peer;
}

static bool contains_airdrop(const char *name)
{
    return airdrop_advert_name_has_token(name, "_airdrop");
}

void airdrop_sender_peer_table_reset(airdrop_sender_peer_table_t *table)
{
    if (table) {
        memset(table, 0, sizeof(*table));
    }
}

void airdrop_sender_peer_table_add_message(airdrop_sender_peer_table_t *table,
                                           const airdrop_mdns_message_t *message)
{
    if (!table || !message) {
        return;
    }
    // Pass 1: PTR records at _airdrop._tcp.local identify service instances.
    // A PTR from _services._dns-sd._udp.local only lists service types and its
    // target "_airdrop._tcp.local" is not itself a receiver instance.
    for (size_t i = 0; i < message->stored_records; ++i) {
        const airdrop_mdns_record_t *record = &message->records[i];
        if (record->type == 12 && record->has_target && contains_airdrop(record->target) &&
            name_equals_ci(record->owner, "_airdrop._tcp.local")) {
            airdrop_sender_peer_t *peer = find_or_add(table, record->target);
            if (peer) {
                peer->has_ptr = true;
            }
        }
    }
    // Pass 2: SRV records give host and port for an instance.
    for (size_t i = 0; i < message->stored_records; ++i) {
        const airdrop_mdns_record_t *record = &message->records[i];
        if (record->type == 33 && record->has_target && record->has_port &&
            contains_airdrop(record->owner)) {
            airdrop_sender_peer_t *peer = find_or_add(table, record->owner);
            if (peer) {
                copy_name(peer->host, sizeof(peer->host), record->target);
                peer->port = record->port;
                peer->has_srv = true;
            }
        }
    }
    // Pass 3: TXT records give receiver flags.
    for (size_t i = 0; i < message->stored_records; ++i) {
        const airdrop_mdns_record_t *record = &message->records[i];
        if (record->type == 16 && record->has_text && contains_airdrop(record->owner)) {
            airdrop_sender_peer_t *peer = find_or_add(table, record->owner);
            if (peer) {
                peer->has_txt = true;
                const char *flags = strstr(record->text, "flags=");
                if (flags != NULL) {
                    unsigned long value = 0;
                    bool have_digit = false;
                    for (const char *p = flags + 6; *p >= '0' && *p <= '9'; ++p) {
                        value = value * 10UL + (unsigned long)(*p - '0');
                        have_digit = true;
                    }
                    if (have_digit) {
                        peer->flags = (uint32_t)value;
                    }
                }
            }
        }
    }
    // Pass 4: AAAA records attach the link-local address to a resolved host.
    for (size_t i = 0; i < message->stored_records; ++i) {
        const airdrop_mdns_record_t *record = &message->records[i];
        if (record->type == 28 && record->has_ipv6) {
            for (size_t p = 0; p < table->count; ++p) {
                airdrop_sender_peer_t *peer = &table->peers[p];
                if (peer->has_srv && name_equals_ci(peer->host, record->owner)) {
                    memcpy(peer->ipv6, record->ipv6, sizeof(peer->ipv6));
                    peer->has_aaaa = true;
                }
            }
        }
    }
}

bool airdrop_sender_peer_complete(const airdrop_sender_peer_t *peer)
{
    return peer != NULL && peer->has_ptr && peer->has_srv && peer->has_txt &&
           peer->has_aaaa && peer->port != 0;
}

const airdrop_sender_peer_t *airdrop_sender_peer_select(const airdrop_sender_peer_table_t *table)
{
    if (!table) {
        return NULL;
    }
    for (size_t i = 0; i < table->count; ++i) {
        const airdrop_sender_peer_t *peer = &table->peers[i];
        if (airdrop_sender_peer_complete(peer)) {
            return peer;
        }
    }
    return NULL;
}

size_t airdrop_sender_format_ipv6_host(const uint8_t ipv6[16], char *output, size_t capacity)
{
    if (!ipv6 || !output || capacity == 0) {
        return 0;
    }
    const int written = snprintf(output, capacity,
                                 "[%x:%x:%x:%x:%x:%x:%x:%x]",
                                 (unsigned)((ipv6[0] << 8) | ipv6[1]),
                                 (unsigned)((ipv6[2] << 8) | ipv6[3]),
                                 (unsigned)((ipv6[4] << 8) | ipv6[5]),
                                 (unsigned)((ipv6[6] << 8) | ipv6[7]),
                                 (unsigned)((ipv6[8] << 8) | ipv6[9]),
                                 (unsigned)((ipv6[10] << 8) | ipv6[11]),
                                 (unsigned)((ipv6[12] << 8) | ipv6[13]),
                                 (unsigned)((ipv6[14] << 8) | ipv6[15]));
    if (written <= 0 || (size_t)written >= capacity) {
        output[0] = '\0';
        return 0;
    }
    return (size_t)written;
}
