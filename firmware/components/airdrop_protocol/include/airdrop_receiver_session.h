#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Receiver-side AirDrop transfer session manager (pure C, no ESP-IDF
// dependencies). A transfer is identified by the peer IPv6 address, request
// order and time window; TransferID is optional and only used when both sides
// provide it. The manager is deliberately independent of the TLS connection or
// TCP socket so /Ask and /Upload may arrive on the same or different
// connections.

#define AIRDROP_RECEIVER_SESSION_MAX 4U
#define AIRDROP_RECEIVER_SESSION_TRANSFER_ID_BYTES 64U
#define AIRDROP_RECEIVER_SESSION_ASK_TIMEOUT_US (120ULL * 1000000ULL)
#define AIRDROP_RECEIVER_SESSION_ACTIVE_TIMEOUT_US (300ULL * 1000000ULL)

typedef enum {
    AIRDROP_RECEIVER_SESSION_STATE_IDLE = 0,
    AIRDROP_RECEIVER_SESSION_STATE_ASK_PENDING,
    AIRDROP_RECEIVER_SESSION_STATE_ASK_ACKED,
    AIRDROP_RECEIVER_SESSION_STATE_RECEIVING,
    AIRDROP_RECEIVER_SESSION_STATE_COMPLETE,
    AIRDROP_RECEIVER_SESSION_STATE_ABORTED,
} airdrop_receiver_session_state_t;

typedef enum {
    AIRDROP_RECEIVER_SESSION_OK = 0,
    AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT,
    AIRDROP_RECEIVER_SESSION_ERR_BUSY,
    AIRDROP_RECEIVER_SESSION_ERR_DUPLICATE,
    AIRDROP_RECEIVER_SESSION_ERR_NO_ASK,
    AIRDROP_RECEIVER_SESSION_ERR_MISMATCH,
    AIRDROP_RECEIVER_SESSION_ERR_STATE,
} airdrop_receiver_session_result_t;

typedef struct {
    uint32_t generation;
    uint8_t peer_ipv6[16];
    uint64_t created_at_us;
    uint64_t last_activity_us;
    bool has_transfer_id;
    char transfer_id[AIRDROP_RECEIVER_SESSION_TRANSFER_ID_BYTES];
    uint32_t expected_file_count;
    uint64_t expected_total_bytes;
    uint64_t received_bytes;
    bool ask_seen;
    bool upload_started;
    bool completed;
    airdrop_receiver_session_state_t state;
} airdrop_receiver_session_t;

typedef struct {
    airdrop_receiver_session_t sessions[AIRDROP_RECEIVER_SESSION_MAX];
    uint32_t next_generation;
} airdrop_receiver_session_table_t;

void airdrop_receiver_session_table_init(airdrop_receiver_session_table_t *table);

// /Ask header observed (before sending the header-first 200). A duplicate Ask
// while a session for the same peer is still pending is coalesced without a
// new generation; TransferID may be NULL and, if both values exist, must match.
airdrop_receiver_session_result_t airdrop_receiver_session_ask_begin(
    airdrop_receiver_session_table_t *table, const uint8_t peer_ipv6[16],
    uint64_t now_us, const char *transfer_id, airdrop_receiver_session_t **out);

// Called after the /Ask 200 response was successfully submitted.
airdrop_receiver_session_result_t airdrop_receiver_session_ask_acknowledged(
    airdrop_receiver_session_t *session, uint64_t now_us);

// /Upload header observed. Requires a still-pending Ask (ASK_PENDING or
// ASK_ACKED) from the same peer; rejects another peer's active transfer and
// duplicate Uploads. TransferID may be NULL.
airdrop_receiver_session_result_t airdrop_receiver_session_upload_begin(
    airdrop_receiver_session_table_t *table, const uint8_t peer_ipv6[16],
    uint64_t now_us, const char *transfer_id, airdrop_receiver_session_t **out);

// Optional accounting while an Upload is in progress; updates activity time.
airdrop_receiver_session_result_t airdrop_receiver_session_add_received(
    airdrop_receiver_session_t *session, uint64_t bytes, uint64_t now_us);

airdrop_receiver_session_result_t airdrop_receiver_session_complete(
    airdrop_receiver_session_t *session, uint64_t now_us);

airdrop_receiver_session_result_t airdrop_receiver_session_abort(
    airdrop_receiver_session_t *session, uint64_t now_us);

// Expires pending Ask sessions after ASK_TIMEOUT_US and silent RECEIVING
// sessions after ACTIVE_TIMEOUT_US. Returns the number of sessions expired.
uint32_t airdrop_receiver_session_expire(airdrop_receiver_session_table_t *table,
                                         uint64_t now_us);

const char *airdrop_receiver_session_state_name(airdrop_receiver_session_state_t state);
const char *airdrop_receiver_session_result_name(airdrop_receiver_session_result_t result);
