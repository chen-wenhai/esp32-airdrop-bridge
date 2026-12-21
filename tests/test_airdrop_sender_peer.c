#include "airdrop_sender_peer.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(condition)                                                                         \
    do {                                                                                         \
        if (!(condition)) {                                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                          \
            ++failures;                                                                          \
        }                                                                                        \
    } while (0)

static void test_complete_endpoint(void)
{
    static const uint8_t ipv6[16] = {0xfe, 0x80, 0, 0, 0, 0, 0, 0,
                                     0xbc, 0x4b, 0xd8, 0xff, 0xfe, 0x53, 0x44, 0x70};
    uint8_t packet[512];
    const size_t length = airdrop_advert_build_announcement(
        packet, sizeof(packet), "957afbe2b208", "phone-receiver",
        8770, 111611, ipv6);
    CHECK(length > 0);
    airdrop_mdns_message_t message;
    CHECK(airdrop_advert_parse_message(packet, length, &message));

    airdrop_sender_peer_table_t table;
    airdrop_sender_peer_table_reset(&table);
    CHECK(airdrop_sender_peer_select(&table) == NULL);
    airdrop_sender_peer_table_add_message(&table, &message);
    const airdrop_sender_peer_t *peer = airdrop_sender_peer_select(&table);
    CHECK(peer != NULL);
    if (peer != NULL) {
        CHECK(strcmp(peer->instance, "957afbe2b208._airdrop._tcp.local") == 0);
        CHECK(strcmp(peer->host, "phone-receiver.local") == 0);
        CHECK(peer->port == 8770);
        CHECK(peer->flags == 111611);
        CHECK(memcmp(peer->ipv6, ipv6, 16) == 0);
        CHECK(peer->has_ptr && peer->has_srv && peer->has_txt && peer->has_aaaa);
    }
}

static void test_split_across_messages(void)
{
    static const uint8_t ipv6[16] = {0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xfe, 0, 0, 1};
    uint8_t packet[512];
    const size_t first_length = airdrop_advert_build_response(
        packet, sizeof(packet), "aabbccddeeff", "phone-host", 8771, 136, ipv6,
        AIRDROP_MDNS_RECORD_PTR | AIRDROP_MDNS_RECORD_SRV | AIRDROP_MDNS_RECORD_TXT,
        false, 0, NULL, 0);
    CHECK(first_length > 0);
    airdrop_mdns_message_t first;
    CHECK(airdrop_advert_parse_message(packet, first_length, &first));
    // build_response places records outside answer_mask into the additional
    // section; drop the AAAA entry to simulate a first message without IPv6.
    for (size_t i = 0; i < first.stored_records; ++i) {
        if (first.records[i].type == 28) {
            first.records[i].has_ipv6 = false;
        }
    }
    airdrop_sender_peer_table_t table;
    airdrop_sender_peer_table_reset(&table);
    airdrop_sender_peer_table_add_message(&table, &first);
    CHECK(airdrop_sender_peer_select(&table) == NULL);

    const size_t second_length = airdrop_advert_build_response(
        packet, sizeof(packet), "aabbccddeeff", "phone-host", 8771, 136, ipv6,
        AIRDROP_MDNS_RECORD_AAAA, false, 0, NULL, 0);
    CHECK(second_length > 0);
    airdrop_mdns_message_t second;
    CHECK(airdrop_advert_parse_message(packet, second_length, &second));
    airdrop_sender_peer_table_add_message(&table, &second);
    const airdrop_sender_peer_t *peer = airdrop_sender_peer_select(&table);
    CHECK(peer != NULL);
    if (peer != NULL) {
        CHECK(strcmp(peer->host, "phone-host.local") == 0);
        CHECK(peer->port == 8771);
        CHECK(peer->flags == 136);
        CHECK(memcmp(peer->ipv6, ipv6, 16) == 0);
    }
}

static void test_service_type_ptr_ignored(void)
{
    airdrop_sender_peer_table_t table;
    airdrop_sender_peer_table_reset(&table);
    airdrop_mdns_message_t message;
    memset(&message, 0, sizeof(message));
    message.is_response = true;
    message.stored_records = 1;
    message.records[0].type = 12;
    message.records[0].has_target = true;
    snprintf(message.records[0].owner, sizeof(message.records[0].owner), "%s",
             "_services._dns-sd._udp.local");
    snprintf(message.records[0].target, sizeof(message.records[0].target), "%s",
             "_airdrop._tcp.local");
    airdrop_sender_peer_table_add_message(&table, &message);
    CHECK(table.count == 0);
    CHECK(airdrop_sender_peer_select(&table) == NULL);

    // The real browse PTR below _airdrop._tcp.local still adds an instance.
    memset(&message, 0, sizeof(message));
    message.is_response = true;
    message.stored_records = 1;
    message.records[0].type = 12;
    message.records[0].has_target = true;
    snprintf(message.records[0].owner, sizeof(message.records[0].owner), "%s",
             "_airdrop._tcp.local");
    snprintf(message.records[0].target, sizeof(message.records[0].target), "%s",
             "aabbccddeeff._airdrop._tcp.local");
    airdrop_sender_peer_table_add_message(&table, &message);
    CHECK(table.count == 1);
    CHECK(table.peers[0].has_ptr);
    CHECK(strcmp(table.peers[0].instance, "aabbccddeeff._airdrop._tcp.local") == 0);
    CHECK(airdrop_sender_peer_select(&table) == NULL);
}

static void test_format_host(void)
{
    static const uint8_t ipv6[16] = {0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    char output[64];
    const size_t length = airdrop_sender_format_ipv6_host(ipv6, output, sizeof(output));
    CHECK(length == strlen("[fe80:0:0:0:0:0:0:1]"));
    CHECK(strcmp(output, "[fe80:0:0:0:0:0:0:1]") == 0);
    CHECK(airdrop_sender_format_ipv6_host(ipv6, output, 8) == 0);
    CHECK(airdrop_sender_peer_select(NULL) == NULL);
}

int main(void)
{
    test_complete_endpoint();
    test_split_across_messages();
    test_service_type_ptr_ignored();
    test_format_host();
    if (failures != 0) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("airdrop_sender_peer: all checks passed\n");
    return 0;
}
