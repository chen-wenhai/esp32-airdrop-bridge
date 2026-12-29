#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "airdrop_relay.h"

static void test_backpressure_order_and_finish(void)
{
    uint8_t ring[5];
    uint8_t output[9] = {0};
    const uint8_t data[] = "abcdefghi";
    airdrop_relay_t relay;
    airdrop_relay_snapshot_t snapshot;
    size_t count = 0;

    assert(airdrop_relay_init(&relay, ring, sizeof(ring)) == AIRDROP_RELAY_OK);
    assert(relay.state == AIRDROP_RELAY_IDLE);
    assert(airdrop_relay_read(&relay, output, sizeof(output), &count) ==
           AIRDROP_RELAY_INVALID_STATE);
    assert(airdrop_relay_start_upload(&relay) == AIRDROP_RELAY_OK);
    assert(relay.state == AIRDROP_RELAY_OPEN && relay.generation == 1);
    assert(airdrop_relay_start_upload(&relay) == AIRDROP_RELAY_INVALID_STATE);
    assert(airdrop_relay_read(&relay, output, sizeof(output), &count) ==
           AIRDROP_RELAY_INVALID_STATE);
    assert(airdrop_relay_set_file(&relay, "sample.bin", 9) == AIRDROP_RELAY_OK);
    assert(relay.state == AIRDROP_RELAY_STREAMING);
    assert(airdrop_relay_set_file(&relay, "again.bin", 9) ==
           AIRDROP_RELAY_INVALID_STATE);
    assert(airdrop_relay_read(&relay, output, sizeof(output), &count) ==
           AIRDROP_RELAY_WOULD_BLOCK);
    assert(count == 0);

    assert(airdrop_relay_write(&relay, data, sizeof(data) - 1, &count) ==
           AIRDROP_RELAY_OK);
    assert(count == 5 && relay.buffered == 5 && relay.received == 5);
    assert(airdrop_relay_write(&relay, data + 5, 4, &count) ==
           AIRDROP_RELAY_WOULD_BLOCK);
    assert(count == 0 && relay.received == 5);

    assert(airdrop_relay_read(&relay, output, 3, &count) == AIRDROP_RELAY_OK);
    assert(count == 3 && memcmp(output, "abc", 3) == 0);
    assert(airdrop_relay_write(&relay, data + 5, 4, &count) == AIRDROP_RELAY_OK);
    assert(count == 3);
    assert(airdrop_relay_read(&relay, output + 3, 2, &count) == AIRDROP_RELAY_OK);
    assert(count == 2);
    assert(airdrop_relay_write(&relay, data + 8, 1, &count) == AIRDROP_RELAY_OK);
    assert(count == 1);
    assert(airdrop_relay_finish(&relay) == AIRDROP_RELAY_OK);
    assert(relay.state == AIRDROP_RELAY_DRAINING);
    assert(airdrop_relay_finish(&relay) == AIRDROP_RELAY_INVALID_STATE);
    assert(airdrop_relay_write(&relay, data, 1, &count) ==
           AIRDROP_RELAY_INVALID_STATE);
    assert(airdrop_relay_read(&relay, output + 5, 4, &count) == AIRDROP_RELAY_OK);
    assert(count == 4 && memcmp(output, data, sizeof(output)) == 0);
    assert(relay.state == AIRDROP_RELAY_COMPLETE);
    assert(airdrop_relay_read(&relay, output, sizeof(output), &count) ==
           AIRDROP_RELAY_END);
    assert(count == 0);
    airdrop_relay_snapshot(&relay, &snapshot);
    assert(snapshot.state == AIRDROP_RELAY_COMPLETE);
    assert(snapshot.received == 9 && snapshot.delivered == 9 && snapshot.buffered == 0);
    assert(snapshot.meta_ready && snapshot.producer_done);
    assert(strcmp(snapshot.name, "sample.bin") == 0);

    // A finished generation can be replaced cleanly; no stale bytes survive.
    assert(airdrop_relay_start_upload(&relay) == AIRDROP_RELAY_OK);
    assert(relay.generation == 2 && relay.state == AIRDROP_RELAY_OPEN);
    assert(relay.meta_ready == false && relay.buffered == 0 && relay.received == 0);
    assert(relay.name[0] == '\0');
}

static void test_length_bounds_and_abort(void)
{
    uint8_t ring[8];
    uint8_t output[8];
    const uint8_t data[] = "12345678";
    airdrop_relay_t relay;
    size_t count = 0;

    assert(airdrop_relay_init(&relay, ring, sizeof(ring)) == AIRDROP_RELAY_OK);
    assert(airdrop_relay_start_upload(&relay) == AIRDROP_RELAY_OK);
    assert(airdrop_relay_set_file(&relay, "", 4) == AIRDROP_RELAY_INVALID_ARGUMENT);
    assert(airdrop_relay_set_file(&relay,
                                  "too-long-name-0123456789012345678901234567890123456789012345678901234567890123456789",
                                  4) == AIRDROP_RELAY_INVALID_ARGUMENT);
    assert(airdrop_relay_finish(&relay) == AIRDROP_RELAY_INVALID_STATE);
    assert(airdrop_relay_set_file(&relay, "sample.bin", 5) == AIRDROP_RELAY_OK);
    assert(airdrop_relay_write(&relay, data, 6, &count) == AIRDROP_RELAY_TOO_LARGE);
    assert(count == 0 && relay.received == 0);
    assert(airdrop_relay_write(&relay, data, 3, &count) == AIRDROP_RELAY_OK);
    assert(count == 3);
    assert(airdrop_relay_finish(&relay) == AIRDROP_RELAY_LENGTH_MISMATCH);
    assert(relay.state == AIRDROP_RELAY_STREAMING && relay.producer_done == false);

    // Consumer cancel discards buffered bytes and unblocks both directions.
    assert(airdrop_relay_abort(&relay) == AIRDROP_RELAY_OK);
    assert(relay.state == AIRDROP_RELAY_ABORTED && relay.buffered == 0);
    assert(airdrop_relay_write(&relay, data + 3, 2, &count) ==
           AIRDROP_RELAY_ERR_ABORTED);
    assert(airdrop_relay_read(&relay, output, sizeof(output), &count) ==
           AIRDROP_RELAY_ERR_ABORTED);
    assert(airdrop_relay_abort(&relay) == AIRDROP_RELAY_OK);
    assert(airdrop_relay_start_upload(&relay) == AIRDROP_RELAY_OK);
    assert(relay.state == AIRDROP_RELAY_OPEN && relay.generation == 2);

    // A zero-consumer upload with a ring large enough to hold everything
    // becomes DRAINING; a late consumer can still read every byte.
    assert(airdrop_relay_set_file(&relay, "late.bin", sizeof(data) - 1) ==
           AIRDROP_RELAY_OK);
    assert(airdrop_relay_write(&relay, data, sizeof(data) - 1, &count) ==
           AIRDROP_RELAY_OK);
    assert(count == sizeof(data) - 1);
    assert(airdrop_relay_finish(&relay) == AIRDROP_RELAY_OK);
    assert(relay.state == AIRDROP_RELAY_DRAINING);
    assert(airdrop_relay_read(&relay, output, 3, &count) == AIRDROP_RELAY_OK);
    assert(count == 3 && memcmp(output, data, 3) == 0);
    assert(relay.state == AIRDROP_RELAY_DRAINING);
    assert(airdrop_relay_read(&relay, output + 3, 5, &count) == AIRDROP_RELAY_OK);
    assert(count == 5 && memcmp(output, data, sizeof(data) - 1) == 0);
    assert(relay.state == AIRDROP_RELAY_COMPLETE);
    assert(airdrop_relay_abort(&relay) == AIRDROP_RELAY_OK);
    assert(relay.state == AIRDROP_RELAY_COMPLETE);
}

static void test_empty_file(void)
{
    uint8_t ring[1];
    uint8_t output[1];
    airdrop_relay_t relay;
    size_t count = 0;

    assert(airdrop_relay_init(&relay, ring, sizeof(ring)) == AIRDROP_RELAY_OK);
    assert(airdrop_relay_start_upload(&relay) == AIRDROP_RELAY_OK);
    assert(airdrop_relay_set_file(&relay, "empty.bin", 0) == AIRDROP_RELAY_OK);
    assert(relay.state == AIRDROP_RELAY_STREAMING && relay.meta_ready);
    assert(relay.declared_size == 0 && relay.buffered == 0);
    assert(airdrop_relay_write(&relay, (const uint8_t *)"x", 1, &count) ==
           AIRDROP_RELAY_TOO_LARGE);
    assert(count == 0 && relay.received == 0);
    assert(airdrop_relay_finish(&relay) == AIRDROP_RELAY_OK);
    assert(relay.state == AIRDROP_RELAY_COMPLETE && relay.producer_done);
    assert(airdrop_relay_read(&relay, output, sizeof(output), &count) ==
           AIRDROP_RELAY_END);
    assert(count == 0 && relay.received == 0 && relay.delivered == 0);
}

static void test_many_wraps(void)
{
    uint8_t ring[17];
    uint8_t input[4096];
    uint8_t output[4096] = {0};
    airdrop_relay_t relay;
    size_t sent = 0;
    size_t received = 0;
    for (size_t index = 0; index < sizeof(input); ++index) {
        input[index] = (uint8_t)(index ^ (index >> 4));
    }
    assert(airdrop_relay_init(&relay, ring, sizeof(ring)) == AIRDROP_RELAY_OK);
    assert(airdrop_relay_start_upload(&relay) == AIRDROP_RELAY_OK);
    assert(airdrop_relay_set_file(&relay, "large.bin", sizeof(input)) == AIRDROP_RELAY_OK);
    while (sent < sizeof(input)) {
        const size_t request = sizeof(input) - sent < 29 ? sizeof(input) - sent : 29;
        size_t count = 0;
        const airdrop_relay_result_t result =
            airdrop_relay_write(&relay, input + sent, request, &count);
        assert(result == AIRDROP_RELAY_OK || result == AIRDROP_RELAY_WOULD_BLOCK);
        sent += count;
        assert(relay.buffered <= sizeof(ring));
        if (relay.buffered != 0) {
            assert(airdrop_relay_read(&relay, output + received, 7, &count) ==
                   AIRDROP_RELAY_OK);
            received += count;
        }
    }
    assert(airdrop_relay_finish(&relay) == AIRDROP_RELAY_OK);
    while (received < sizeof(output)) {
        size_t count = 0;
        assert(airdrop_relay_read(&relay, output + received,
                                  sizeof(output) - received, &count) == AIRDROP_RELAY_OK);
        received += count;
    }
    assert(relay.state == AIRDROP_RELAY_COMPLETE);
    assert(memcmp(input, output, sizeof(output)) == 0);
}

int main(void)
{
    test_backpressure_order_and_finish();
    test_length_bounds_and_abort();
    test_many_wraps();
    test_empty_file();
    printf("airdrop_relay: all checks passed\n");
    return 0;
}
