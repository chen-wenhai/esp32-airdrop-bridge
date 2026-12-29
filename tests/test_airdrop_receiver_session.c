#include "airdrop_receiver_session.h"

#include <stdint.h>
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

static void make_peer(uint8_t peer[16], uint8_t tag)
{
    memset(peer, 0, 16);
    peer[0] = 0xfe;
    peer[1] = 0x80;
    peer[15] = tag;
}

static void test_ask_upload_cross_connection_flow(void)
{
    airdrop_receiver_session_table_t table;
    airdrop_receiver_session_table_init(&table);
    uint8_t peer_a[16];
    make_peer(peer_a, 0x0a);
    airdrop_receiver_session_t *session = NULL;

    CHECK(airdrop_receiver_session_ask_begin(&table, peer_a, 1000, NULL, &session) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(session != NULL && session == &table.sessions[0]);
    CHECK(session->generation == 1 && session->state == AIRDROP_RECEIVER_SESSION_STATE_ASK_PENDING);
    CHECK(session->ask_seen && !session->upload_started && !session->completed);
    CHECK(memcmp(session->peer_ipv6, peer_a, 16) == 0);
    CHECK(session->created_at_us == 1000 && session->last_activity_us == 1000);
    CHECK(!session->has_transfer_id && session->transfer_id[0] == '\0');
    CHECK(session->received_bytes == 0);

    CHECK(airdrop_receiver_session_ask_acknowledged(session, 1100) == AIRDROP_RECEIVER_SESSION_OK);
    CHECK(session->state == AIRDROP_RECEIVER_SESSION_STATE_ASK_ACKED);
    CHECK(session->last_activity_us == 1100);

    // Duplicate Ask for the same pending peer coalesces onto the same session.
    airdrop_receiver_session_t *same = NULL;
    CHECK(airdrop_receiver_session_ask_begin(&table, peer_a, 1200, "T-1", &same) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(same == session && same->generation == 1);
    CHECK(same->state == AIRDROP_RECEIVER_SESSION_STATE_ASK_ACKED);
    CHECK(same->has_transfer_id && strcmp(same->transfer_id, "T-1") == 0);
    CHECK(same->created_at_us == 1000 && same->last_activity_us == 1200);
    CHECK(airdrop_receiver_session_ask_acknowledged(same, 1250) == AIRDROP_RECEIVER_SESSION_OK);
    CHECK(same->state == AIRDROP_RECEIVER_SESSION_STATE_ASK_ACKED);

    // Upload without any Ask for this peer is rejected.
    uint8_t peer_b[16];
    make_peer(peer_b, 0x0b);
    airdrop_receiver_session_t *other = (airdrop_receiver_session_t *)1;
    CHECK(airdrop_receiver_session_upload_begin(&table, peer_b, 1300, NULL, &other) ==
          AIRDROP_RECEIVER_SESSION_ERR_NO_ASK);
    CHECK(other == NULL);

    // A conflicting optional TransferID is rejected without consuming the pending Ask.
    CHECK(airdrop_receiver_session_upload_begin(&table, peer_a, 1300, "T-2", &other) ==
          AIRDROP_RECEIVER_SESSION_ERR_MISMATCH);
    CHECK(other == NULL && same->state == AIRDROP_RECEIVER_SESSION_STATE_ASK_ACKED);

    // Upload from the same peer may arrive on a fresh connection: no connection
    // identifier is required for association.
    CHECK(airdrop_receiver_session_upload_begin(&table, peer_a, 1400, "T-1", &other) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(other == same && other->state == AIRDROP_RECEIVER_SESSION_STATE_RECEIVING);
    CHECK(other->upload_started && !other->completed && other->received_bytes == 0);
    CHECK(other->last_activity_us == 1400);

    CHECK(airdrop_receiver_session_add_received(other, 100, 1500) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(other->received_bytes == 100 && other->last_activity_us == 1500);
    CHECK(airdrop_receiver_session_add_received(other, 23, 1600) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(other->received_bytes == 123 && other->last_activity_us == 1600);

    // Duplicate Upload and duplicate Ask while actively receiving are rejected.
    CHECK(airdrop_receiver_session_upload_begin(&table, peer_a, 1700, NULL, &other) ==
          AIRDROP_RECEIVER_SESSION_ERR_DUPLICATE);
    CHECK(other == NULL && same->state == AIRDROP_RECEIVER_SESSION_STATE_RECEIVING);
    CHECK(same->received_bytes == 123);
    CHECK(airdrop_receiver_session_ask_begin(&table, peer_a, 1700, NULL, &other) ==
          AIRDROP_RECEIVER_SESSION_ERR_DUPLICATE);
    CHECK(other == NULL);

    // Another peer cannot start an Ask or Upload while a transfer is active.
    CHECK(airdrop_receiver_session_ask_begin(&table, peer_b, 1700, NULL, &other) ==
          AIRDROP_RECEIVER_SESSION_ERR_BUSY);
    CHECK(other == NULL);
    CHECK(airdrop_receiver_session_upload_begin(&table, peer_b, 1700, NULL, &other) ==
          AIRDROP_RECEIVER_SESSION_ERR_BUSY);

    CHECK(airdrop_receiver_session_complete(same, 2000) == AIRDROP_RECEIVER_SESSION_OK);
    CHECK(same->state == AIRDROP_RECEIVER_SESSION_STATE_COMPLETE);
    CHECK(same->completed && same->upload_started && same->last_activity_us == 2000);
    CHECK(airdrop_receiver_session_abort(same, 2100) == AIRDROP_RECEIVER_SESSION_OK);
    CHECK(same->state == AIRDROP_RECEIVER_SESSION_STATE_COMPLETE);
    CHECK(airdrop_receiver_session_add_received(same, 1, 2100) ==
          AIRDROP_RECEIVER_SESSION_ERR_STATE);
    CHECK(airdrop_receiver_session_complete(same, 2100) ==
          AIRDROP_RECEIVER_SESSION_ERR_STATE);

    // Replaying Upload after completion needs a new Ask and gets a new generation.
    CHECK(airdrop_receiver_session_upload_begin(&table, peer_a, 2200, NULL, &other) ==
          AIRDROP_RECEIVER_SESSION_ERR_NO_ASK);
    airdrop_receiver_session_t *next = NULL;
    CHECK(airdrop_receiver_session_ask_begin(&table, peer_a, 2300, NULL, &next) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(next != NULL && next != same && next->generation == 2);
    CHECK(next->state == AIRDROP_RECEIVER_SESSION_STATE_ASK_PENDING);
    CHECK(!next->has_transfer_id && next->received_bytes == 0);
}

static void test_optional_transfer_id(void)
{
    airdrop_receiver_session_table_t table;
    airdrop_receiver_session_table_init(&table);
    uint8_t peer_a[16];
    uint8_t peer_b[16];
    make_peer(peer_a, 0x11);
    make_peer(peer_b, 0x22);
    airdrop_receiver_session_t *session = NULL;

    // Ask without TransferID, then Upload with one: allowed and recorded.
    CHECK(airdrop_receiver_session_ask_begin(&table, peer_a, 100, NULL, &session) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(!session->has_transfer_id);
    CHECK(airdrop_receiver_session_ask_acknowledged(session, 200) == AIRDROP_RECEIVER_SESSION_OK);
    airdrop_receiver_session_t *upload = NULL;
    CHECK(airdrop_receiver_session_upload_begin(&table, peer_a, 300, "UPLOAD-ID", &upload) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(upload == session && upload->has_transfer_id);
    CHECK(strcmp(upload->transfer_id, "UPLOAD-ID") == 0);
    CHECK(airdrop_receiver_session_complete(upload, 400) == AIRDROP_RECEIVER_SESSION_OK);

    // Ask with TransferID, duplicate Ask with a different ID is rejected.
    airdrop_receiver_session_t *b = NULL;
    CHECK(airdrop_receiver_session_ask_begin(&table, peer_b, 500, "ASK-ID", &b) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(airdrop_receiver_session_ask_begin(&table, peer_b, 600, "OTHER", &session) ==
          AIRDROP_RECEIVER_SESSION_ERR_MISMATCH);
    CHECK(session == NULL && b->state == AIRDROP_RECEIVER_SESSION_STATE_ASK_PENDING);
    // Upload without TransferID is accepted because the field is optional.
    CHECK(airdrop_receiver_session_ask_acknowledged(b, 700) == AIRDROP_RECEIVER_SESSION_OK);
    CHECK(airdrop_receiver_session_upload_begin(&table, peer_b, 800, NULL, &upload) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(upload == b && upload->state == AIRDROP_RECEIVER_SESSION_STATE_RECEIVING);
    CHECK(airdrop_receiver_session_abort(upload, 900) == AIRDROP_RECEIVER_SESSION_OK);
    CHECK(upload->state == AIRDROP_RECEIVER_SESSION_STATE_ABORTED);
}

static void test_timeouts(void)
{
    airdrop_receiver_session_table_t table;
    airdrop_receiver_session_table_init(&table);
    uint8_t peer_a[16];
    uint8_t peer_b[16];
    uint8_t peer_c[16];
    make_peer(peer_a, 0x31);
    make_peer(peer_b, 0x32);
    make_peer(peer_c, 0x33);
    airdrop_receiver_session_t *session = NULL;

    // Pending Ask timeout is measured from the last Ask activity.
    CHECK(airdrop_receiver_session_ask_begin(&table, peer_a, 1000, NULL, &session) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(airdrop_receiver_session_ask_acknowledged(session, 2000) == AIRDROP_RECEIVER_SESSION_OK);
    const uint64_t deadline_a = 2000 + AIRDROP_RECEIVER_SESSION_ASK_TIMEOUT_US;
    CHECK(airdrop_receiver_session_expire(&table, deadline_a - 1) == 0);
    CHECK(session->state == AIRDROP_RECEIVER_SESSION_STATE_ASK_ACKED);
    CHECK(airdrop_receiver_session_expire(&table, deadline_a) == 1);
    CHECK(session->state == AIRDROP_RECEIVER_SESSION_STATE_ABORTED);
    airdrop_receiver_session_t *upload = NULL;
    CHECK(airdrop_receiver_session_upload_begin(&table, peer_a, deadline_a + 1, NULL, &upload) ==
          AIRDROP_RECEIVER_SESSION_ERR_NO_ASK);

    // Upload_begin itself expires an older pending Ask without an explicit call.
    airdrop_receiver_session_t *pending_b = NULL;
    CHECK(airdrop_receiver_session_ask_begin(&table, peer_b, 5000, NULL, &pending_b) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(airdrop_receiver_session_ask_acknowledged(pending_b, 5100) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(airdrop_receiver_session_upload_begin(
              &table, peer_b, 5100 + AIRDROP_RECEIVER_SESSION_ASK_TIMEOUT_US, NULL, &upload) ==
          AIRDROP_RECEIVER_SESSION_ERR_NO_ASK);
    CHECK(pending_b->state == AIRDROP_RECEIVER_SESSION_STATE_ABORTED);

    // Active timeout uses last activity; add_received refreshes it.
    airdrop_receiver_session_t *active = NULL;
    CHECK(airdrop_receiver_session_ask_begin(&table, peer_c, 10000, NULL, &active) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(airdrop_receiver_session_ask_acknowledged(active, 10100) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(airdrop_receiver_session_upload_begin(&table, peer_c, 11000, NULL, &active) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(airdrop_receiver_session_add_received(active, 50, 12000) ==
          AIRDROP_RECEIVER_SESSION_OK);
    // Timestamps earlier than last_activity must not expire or underflow.
    CHECK(airdrop_receiver_session_expire(&table, 11500) == 0);
    const uint64_t active_deadline = 12000 + AIRDROP_RECEIVER_SESSION_ACTIVE_TIMEOUT_US;
    CHECK(airdrop_receiver_session_expire(&table, active_deadline - 1) == 0);
    CHECK(active->state == AIRDROP_RECEIVER_SESSION_STATE_RECEIVING);
    CHECK(airdrop_receiver_session_expire(&table, active_deadline) == 1);
    CHECK(active->state == AIRDROP_RECEIVER_SESSION_STATE_ABORTED);
    CHECK(active->upload_started && !active->completed);
    CHECK(airdrop_receiver_session_upload_begin(&table, peer_c, active_deadline, NULL, &upload) ==
          AIRDROP_RECEIVER_SESSION_ERR_NO_ASK);

    // A new Ask can reuse the expired slot with a fresh generation.
    CHECK(airdrop_receiver_session_ask_begin(&table, peer_c, active_deadline + 10, NULL,
                                              &session) == AIRDROP_RECEIVER_SESSION_OK);
    CHECK(session != NULL && session->generation == active->generation + 1);
    CHECK(session->state == AIRDROP_RECEIVER_SESSION_STATE_ASK_PENDING);

    // add_received saturates rather than overflowing.
    airdrop_receiver_session_t *big = NULL;
    make_peer(peer_a, 0x44);
    CHECK(airdrop_receiver_session_ask_begin(&table, peer_a, 20000, NULL, &big) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(airdrop_receiver_session_ask_acknowledged(big, 20100) == AIRDROP_RECEIVER_SESSION_OK);
    CHECK(airdrop_receiver_session_upload_begin(&table, peer_a, 20200, NULL, &big) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(airdrop_receiver_session_add_received(big, UINT64_MAX, 20300) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(big->received_bytes == UINT64_MAX);
    CHECK(airdrop_receiver_session_add_received(big, 5, 20400) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(big->received_bytes == UINT64_MAX);
}

static void test_capacity_busy_and_slot_reuse(void)
{
    airdrop_receiver_session_table_t table;
    airdrop_receiver_session_table_init(&table);
    uint8_t peers[6][16];
    for (unsigned i = 0; i < 6; ++i) {
        make_peer(peers[i], (uint8_t)(0x50 + i));
    }
    static const char *const ids[] = {"P0", "P1", "P2", "P3", "P4", "P5"};
    for (unsigned i = 0; i < AIRDROP_RECEIVER_SESSION_MAX; ++i) {
        airdrop_receiver_session_t *session = NULL;
        CHECK(airdrop_receiver_session_ask_begin(&table, peers[i], 1000 + i, ids[i], &session) ==
              AIRDROP_RECEIVER_SESSION_OK);
        CHECK(session != NULL && session->generation == i + 1);
        CHECK(airdrop_receiver_session_ask_acknowledged(session, 1100 + i) ==
              AIRDROP_RECEIVER_SESSION_OK);
    }
    airdrop_receiver_session_t *rejected = NULL;
    CHECK(airdrop_receiver_session_ask_begin(&table, peers[4], 1200, ids[4], &rejected) ==
          AIRDROP_RECEIVER_SESSION_ERR_BUSY);
    CHECK(rejected == NULL);

    // Start peer 0; a pending peer 2 cannot upload while peer 0 is receiving.
    airdrop_receiver_session_t *active0 = NULL;
    airdrop_receiver_session_t *upload2 = NULL;
    CHECK(airdrop_receiver_session_upload_begin(&table, peers[0], 1300, ids[0], &active0) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(airdrop_receiver_session_upload_begin(&table, peers[2], 1300, ids[2], &upload2) ==
          AIRDROP_RECEIVER_SESSION_ERR_BUSY);
    CHECK(upload2 == NULL);
    // Another peer without pending Ask gets BUSY rather than NO_ASK while busy.
    CHECK(airdrop_receiver_session_ask_begin(&table, peers[4], 1300, NULL, &rejected) ==
          AIRDROP_RECEIVER_SESSION_ERR_BUSY);

    CHECK(airdrop_receiver_session_complete(active0, 1400) == AIRDROP_RECEIVER_SESSION_OK);
    CHECK(airdrop_receiver_session_upload_begin(&table, peers[2], 1500, ids[2], &upload2) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(upload2 == &table.sessions[2]);
    CHECK(airdrop_receiver_session_complete(upload2, 1600) == AIRDROP_RECEIVER_SESSION_OK);

    // Abort a pending session; a new peer can take the reusable slot.
    CHECK(airdrop_receiver_session_abort(&table.sessions[3], 1700) == AIRDROP_RECEIVER_SESSION_OK);
    airdrop_receiver_session_t *fresh = NULL;
    CHECK(airdrop_receiver_session_ask_begin(&table, peers[4], 1800, ids[4], &fresh) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(fresh != NULL && fresh->generation > 4);
    CHECK(memcmp(fresh->peer_ipv6, peers[4], 16) == 0);
    CHECK(fresh->state == AIRDROP_RECEIVER_SESSION_STATE_ASK_PENDING);

    // Generation skips zero after 32-bit wrap.
    table.next_generation = UINT32_MAX;
    airdrop_receiver_session_t *wrapped = NULL;
    CHECK(airdrop_receiver_session_ask_begin(&table, peers[5], 1900, ids[5], &wrapped) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(wrapped != NULL && wrapped->generation == 1);
}

static void test_invalid_arguments_and_states(void)
{
    airdrop_receiver_session_table_t table;
    airdrop_receiver_session_table_init(&table);
    uint8_t peer[16];
    uint8_t zero_peer[16] = {0};
    make_peer(peer, 0x77);
    airdrop_receiver_session_t *session = (airdrop_receiver_session_t *)1;

    CHECK(airdrop_receiver_session_ask_begin(NULL, peer, 1, NULL, &session) ==
          AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT);
    CHECK(session == (airdrop_receiver_session_t *)1);
    session = NULL;
    CHECK(airdrop_receiver_session_ask_begin(&table, NULL, 1, NULL, &session) ==
          AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT);
    CHECK(airdrop_receiver_session_ask_begin(&table, zero_peer, 1, NULL, &session) ==
          AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT);
    CHECK(airdrop_receiver_session_ask_begin(&table, peer, 1, NULL, NULL) ==
          AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT);
    CHECK(airdrop_receiver_session_ask_begin(&table, peer, 1, "", &session) ==
          AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT);
    char too_long[80];
    memset(too_long, 'x', sizeof(too_long));
    CHECK(airdrop_receiver_session_ask_begin(&table, peer, 1, too_long, &session) ==
          AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT);
    char max_id[AIRDROP_RECEIVER_SESSION_TRANSFER_ID_BYTES];
    memset(max_id, 'y', sizeof(max_id) - 1);
    max_id[sizeof(max_id) - 1] = '\0';
    CHECK(airdrop_receiver_session_ask_begin(&table, peer, 100, max_id, &session) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(session != NULL && session->has_transfer_id &&
          strcmp(session->transfer_id, max_id) == 0);
    CHECK(airdrop_receiver_session_ask_begin(&table, peer, 100, NULL, &session) ==
          AIRDROP_RECEIVER_SESSION_OK);
    CHECK(airdrop_receiver_session_ask_acknowledged(NULL, 100) ==
          AIRDROP_RECEIVER_SESSION_ERR_STATE);
    CHECK(airdrop_receiver_session_ask_acknowledged(&table.sessions[1], 100) ==
          AIRDROP_RECEIVER_SESSION_ERR_STATE);
    CHECK(airdrop_receiver_session_upload_begin(NULL, peer, 100, NULL, &session) ==
          AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT);
    CHECK(airdrop_receiver_session_upload_begin(&table, peer, 100, NULL, NULL) ==
          AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT);
    CHECK(airdrop_receiver_session_upload_begin(&table, zero_peer, 100, NULL, &session) ==
          AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT);
    CHECK(airdrop_receiver_session_add_received(NULL, 1, 100) ==
          AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT);
    CHECK(airdrop_receiver_session_add_received(session, 1, 100) ==
          AIRDROP_RECEIVER_SESSION_ERR_STATE);
    CHECK(airdrop_receiver_session_complete(NULL, 100) ==
          AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT);
    CHECK(airdrop_receiver_session_complete(session, 100) ==
          AIRDROP_RECEIVER_SESSION_ERR_STATE);
    CHECK(airdrop_receiver_session_abort(NULL, 100) == AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT);
    CHECK(airdrop_receiver_session_abort(session, 100) == AIRDROP_RECEIVER_SESSION_OK);
    CHECK(session->state == AIRDROP_RECEIVER_SESSION_STATE_ABORTED);
    CHECK(airdrop_receiver_session_abort(session, 100) == AIRDROP_RECEIVER_SESSION_OK);
    CHECK(airdrop_receiver_session_complete(session, 100) ==
          AIRDROP_RECEIVER_SESSION_ERR_STATE);
    CHECK(airdrop_receiver_session_expire(NULL, 100) == 0);
    airdrop_receiver_session_table_init(NULL);
    CHECK(strcmp(airdrop_receiver_session_state_name(AIRDROP_RECEIVER_SESSION_STATE_RECEIVING),
                 "receiving") == 0);
    CHECK(strcmp(airdrop_receiver_session_state_name((airdrop_receiver_session_state_t)99),
                 "unknown") == 0);
    CHECK(strcmp(airdrop_receiver_session_result_name(AIRDROP_RECEIVER_SESSION_ERR_NO_ASK),
                 "no_ask") == 0);
    CHECK(strcmp(airdrop_receiver_session_result_name((airdrop_receiver_session_result_t)99),
                 "unknown") == 0);
}

int main(void)
{
    test_ask_upload_cross_connection_flow();
    test_optional_transfer_id();
    test_timeouts();
    test_capacity_busy_and_slot_reuse();
    test_invalid_arguments_and_states();
    if (failures != 0) {
        printf("airdrop_receiver_session: %d failure(s)\n", failures);
        return 1;
    }
    printf("airdrop_receiver_session: all checks passed\n");
    return 0;
}
