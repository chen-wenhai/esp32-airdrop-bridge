#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AIRDROP_ADVERT_FLAGS_ANONYMOUS 136u
#define AIRDROP_ADVERT_MDNS_PORT 5353u

#define AIRDROP_MDNS_NAME_MAX 128
#define AIRDROP_MDNS_TXT_MAX 128
#define AIRDROP_MDNS_MAX_QUESTIONS 8
#define AIRDROP_MDNS_MAX_RECORDS 16

#define AIRDROP_MDNS_RECORD_PTR (1u << 0)
#define AIRDROP_MDNS_RECORD_SRV (1u << 1)
#define AIRDROP_MDNS_RECORD_TXT (1u << 2)
#define AIRDROP_MDNS_RECORD_AAAA (1u << 3)
#define AIRDROP_MDNS_RECORD_ALL \
    (AIRDROP_MDNS_RECORD_PTR | AIRDROP_MDNS_RECORD_SRV | AIRDROP_MDNS_RECORD_TXT | \
     AIRDROP_MDNS_RECORD_AAAA)

#define AIRDROP_MDNS_SECTION_ANSWER 0u
#define AIRDROP_MDNS_SECTION_AUTHORITY 1u
#define AIRDROP_MDNS_SECTION_ADDITIONAL 2u

typedef struct {
    bool wanted;
    bool unicast;
    // Bitmask of records requested by questions that match our advertised
    // service instance, host, or PTR owner.
    unsigned record_mask;
} airdrop_mdns_query_t;

typedef struct {
    char name[AIRDROP_MDNS_NAME_MAX];
    uint16_t type;
    uint16_t dns_class;
    bool unicast;
    bool matches;
} airdrop_mdns_question_t;

typedef struct {
    char owner[AIRDROP_MDNS_NAME_MAX];
    char target[AIRDROP_MDNS_NAME_MAX];
    char text[AIRDROP_MDNS_TXT_MAX];
    uint16_t type;
    uint16_t dns_class;
    uint32_t ttl;
    uint16_t rdlength;
    uint8_t section;
    bool has_target;
    bool has_text;
    uint16_t port;
    bool has_port;
    uint8_t ipv6[16];
    bool has_ipv6;
} airdrop_mdns_record_t;

typedef struct {
    uint16_t id;
    uint16_t flags;
    bool is_response;
    uint16_t question_count;
    uint16_t answer_count;
    uint16_t authority_count;
    uint16_t additional_count;
    uint8_t stored_questions;
    uint8_t stored_records;
    airdrop_mdns_question_t questions[AIRDROP_MDNS_MAX_QUESTIONS];
    airdrop_mdns_record_t records[AIRDROP_MDNS_MAX_RECORDS];
} airdrop_mdns_message_t;

// Formats the 6-byte MAC as 12 lowercase hexadecimal characters plus NUL.
void airdrop_advert_service_id(const uint8_t mac[6], char output[13]);

// Builds an unsolicited mDNS response for <service_id>._airdrop._tcp.local:
// PTR in answer section, SRV (port), TXT "flags=<flags>", and AAAA (ipv6)
// in additional section. Returns packet length or 0 on error.
size_t airdrop_advert_build_announcement(uint8_t *packet, size_t capacity,
                                         const char *service_id, const char *host_name,
                                         uint16_t port, uint32_t flags,
                                         const uint8_t ipv6[16]);

// A single DNS question requested by the Sender discovery logic. name is a
// dotted DNS name without a trailing dot (e.g. "_airdrop._tcp.local" or
// "<instance>._airdrop._tcp.local"). unicast_response sets the QU bit
// (QCLASS 0x8001) so the peer replies directly to the querier.
typedef struct {
    char name[AIRDROP_MDNS_NAME_MAX];
    uint16_t type;
    bool unicast_response;
} airdrop_mdns_query_request_t;

// Builds a single-question mDNS query (ID 0, flags 0, QDCOUNT 1). Returns the
// DNS message length, or 0 when the name is empty/invalid or the output is too
// small.
size_t airdrop_advert_build_query(uint8_t *packet, size_t capacity, const char *name,
                                  uint16_t type, bool unicast_response);

// Builds a response whose answer section contains the records selected by
// answer_mask (AIRDROP_MDNS_RECORD_*); the remaining advertised records are
// placed in the additional section. For a standard mDNS response the packet
// has ID 0 and no questions. For a legacy unicast response (source port other
// than 5353) the transaction ID and decoded questions are copied into the
// response, TTLs are capped at 10 seconds, and cache-flush is cleared, as
// required by RFC 6762 section 6.7.
size_t airdrop_advert_build_response(uint8_t *packet, size_t capacity,
                                     const char *service_id, const char *host_name,
                                     uint16_t port, uint32_t flags,
                                     const uint8_t ipv6[16], unsigned answer_mask,
                                     bool legacy_unicast, uint16_t transaction_id,
                                     const airdrop_mdns_question_t *questions,
                                     size_t question_count);

// Full, bounded mDNS message parser. Stored questions/records are truncated to
// the fixed capacities in this header; counts always reflect the packet header.
// The parser accepts compressed names and unknown RR types but rejects
// malformed or truncated data and pointer loops.
bool airdrop_advert_parse_message(const uint8_t *packet, size_t length,
                                  airdrop_mdns_message_t *message);

// Evaluates a parsed query against our advertised service, instance and host.
// Returns true when at least one question matches.
bool airdrop_advert_query_from_message(airdrop_mdns_message_t *message,
                                       const char *service_id, const char *host_name,
                                       airdrop_mdns_query_t *query);

// Inspects an mDNS query for our PTR (_airdrop._tcp.local), SRV/TXT
// (<service_id>._airdrop._tcp.local), or AAAA (<host_name>.local) questions.
bool airdrop_advert_parse_query(const uint8_t *packet, size_t length,
                                const char *service_id, const char *host_name,
                                airdrop_mdns_query_t *query);

// Extracts the DNS payload from an IPv6/UDP datagram addressed to mDNS port
// 5353. ipv6_packet includes the 40-byte IPv6 header and has no Ethernet header.
// The minimal 37-byte DNS PTR query (45-byte UDP datagram) is accepted.
bool airdrop_advert_extract_mdns_udp(const uint8_t *ipv6_packet, size_t length,
                                     const uint8_t **dns, size_t *dns_length,
                                     uint16_t *source_port);

// Case-insensitive substring search used to classify discovered names for
// diagnostics (for example "_airdrop" or "_services._dns-sd._udp").
bool airdrop_advert_name_has_token(const char *name, const char *token);
