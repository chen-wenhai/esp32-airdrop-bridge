#include "airdrop_receiver_session.h"

#include <string.h>

static bool peer_is_valid(const uint8_t peer_ipv6[16])
{
    if (peer_ipv6 == NULL) {
        return false;
    }
    for (size_t i = 0; i < 16; ++i) {
        if (peer_ipv6[i] != 0) {
            return true;
        }
    }
    return false;
}

static bool peers_equal(const uint8_t left[16], const uint8_t right[16])
{
    return memcmp(left, right, 16) == 0;
}

static bool session_is_pending(const airdrop_receiver_session_t *session)
{
    return session->state == AIRDROP_RECEIVER_SESSION_STATE_ASK_PENDING ||
           session->state == AIRDROP_RECEIVER_SESSION_STATE_ASK_ACKED;
}

static bool session_is_receiving(const airdrop_receiver_session_t *session)
{
    return session->state == AIRDROP_RECEIVER_SESSION_STATE_RECEIVING;
}

static bool transfer_id_valid(const char *transfer_id)
{
    return transfer_id == NULL ||
           (transfer_id[0] != '\0' &&
            memchr(transfer_id, '\0',
                   AIRDROP_RECEIVER_SESSION_TRANSFER_ID_BYTES) != NULL);
}

static bool transfer_id_matches(const airdrop_receiver_session_t *session,
                                const char *transfer_id)
{
    return transfer_id == NULL || !session->has_transfer_id ||
           strcmp(session->transfer_id, transfer_id) == 0;
}

static void absorb_transfer_id(airdrop_receiver_session_t *session, const char *transfer_id)
{
    if (transfer_id != NULL && !session->has_transfer_id) {
        const size_t length = strlen(transfer_id);
        memcpy(session->transfer_id, transfer_id, length + 1U);
        session->has_transfer_id = true;
    }
}

static airdrop_receiver_session_t *find_pending_by_peer(
    airdrop_receiver_session_table_t *table, const uint8_t peer_ipv6[16])
{
    for (unsigned i = 0; i < AIRDROP_RECEIVER_SESSION_MAX; ++i) {
        airdrop_receiver_session_t *session = &table->sessions[i];
        if (session_is_pending(session) && peers_equal(session->peer_ipv6, peer_ipv6)) {
            return session;
        }
    }
    return NULL;
}

static airdrop_receiver_session_t *find_receiving(
    airdrop_receiver_session_table_t *table, const uint8_t **peer_out)
{
    for (unsigned i = 0; i < AIRDROP_RECEIVER_SESSION_MAX; ++i) {
        airdrop_receiver_session_t *session = &table->sessions[i];
        if (session_is_receiving(session)) {
            if (peer_out != NULL) {
                *peer_out = session->peer_ipv6;
            }
            return session;
        }
    }
    return NULL;
}

static airdrop_receiver_session_t *allocate_session(airdrop_receiver_session_table_t *table)
{
    for (unsigned pass = 0; pass < 2; ++pass) {
        for (unsigned i = 0; i < AIRDROP_RECEIVER_SESSION_MAX; ++i) {
            airdrop_receiver_session_t *session = &table->sessions[i];
            const bool terminal =
                session->state == AIRDROP_RECEIVER_SESSION_STATE_COMPLETE ||
                session->state == AIRDROP_RECEIVER_SESSION_STATE_ABORTED;
            if ((pass == 0 && session->state == AIRDROP_RECEIVER_SESSION_STATE_IDLE) ||
                (pass == 1 && terminal)) {
                memset(session, 0, sizeof(*session));
                return session;
            }
        }
    }
    return NULL;
}

static uint32_t next_generation(airdrop_receiver_session_table_t *table)
{
    ++table->next_generation;
    if (table->next_generation == 0) {
        ++table->next_generation;
    }
    return table->next_generation;
}

void airdrop_receiver_session_table_init(airdrop_receiver_session_table_t *table)
{
    if (table != NULL) {
        memset(table, 0, sizeof(*table));
    }
}

airdrop_receiver_session_result_t airdrop_receiver_session_ask_begin(
    airdrop_receiver_session_table_t *table, const uint8_t peer_ipv6[16],
    uint64_t now_us, const char *transfer_id, airdrop_receiver_session_t **out)
{
    if (table == NULL || out == NULL || !peer_is_valid(peer_ipv6) ||
        !transfer_id_valid(transfer_id)) {
        return AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT;
    }
    *out = NULL;
    (void)airdrop_receiver_session_expire(table, now_us);

    airdrop_receiver_session_t *pending = find_pending_by_peer(table, peer_ipv6);
    if (pending != NULL) {
        if (!transfer_id_matches(pending, transfer_id)) {
            return AIRDROP_RECEIVER_SESSION_ERR_MISMATCH;
        }
        absorb_transfer_id(pending, transfer_id);
        pending->ask_seen = true;
        pending->last_activity_us = now_us;
        *out = pending;
        return AIRDROP_RECEIVER_SESSION_OK;
    }

    const uint8_t *receiving_peer = NULL;
    if (find_receiving(table, &receiving_peer) != NULL) {
        return peers_equal(receiving_peer, peer_ipv6)
                   ? AIRDROP_RECEIVER_SESSION_ERR_DUPLICATE
                   : AIRDROP_RECEIVER_SESSION_ERR_BUSY;
    }

    airdrop_receiver_session_t *session = allocate_session(table);
    if (session == NULL) {
        return AIRDROP_RECEIVER_SESSION_ERR_BUSY;
    }
    session->generation = next_generation(table);
    memcpy(session->peer_ipv6, peer_ipv6, 16);
    session->created_at_us = now_us;
    session->last_activity_us = now_us;
    absorb_transfer_id(session, transfer_id);
    session->ask_seen = true;
    session->state = AIRDROP_RECEIVER_SESSION_STATE_ASK_PENDING;
    *out = session;
    return AIRDROP_RECEIVER_SESSION_OK;
}

airdrop_receiver_session_result_t airdrop_receiver_session_ask_acknowledged(
    airdrop_receiver_session_t *session, uint64_t now_us)
{
    if (session == NULL || !session_is_pending(session)) {
        return AIRDROP_RECEIVER_SESSION_ERR_STATE;
    }
    if (session->state == AIRDROP_RECEIVER_SESSION_STATE_ASK_PENDING) {
        session->state = AIRDROP_RECEIVER_SESSION_STATE_ASK_ACKED;
    }
    session->last_activity_us = now_us;
    return AIRDROP_RECEIVER_SESSION_OK;
}

airdrop_receiver_session_result_t airdrop_receiver_session_upload_begin(
    airdrop_receiver_session_table_t *table, const uint8_t peer_ipv6[16],
    uint64_t now_us, const char *transfer_id, airdrop_receiver_session_t **out)
{
    if (table == NULL || out == NULL || !peer_is_valid(peer_ipv6) ||
        !transfer_id_valid(transfer_id)) {
        return AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT;
    }
    *out = NULL;
    (void)airdrop_receiver_session_expire(table, now_us);

    const uint8_t *receiving_peer = NULL;
    if (find_receiving(table, &receiving_peer) != NULL) {
        return peers_equal(receiving_peer, peer_ipv6)
                   ? AIRDROP_RECEIVER_SESSION_ERR_DUPLICATE
                   : AIRDROP_RECEIVER_SESSION_ERR_BUSY;
    }

    airdrop_receiver_session_t *session = find_pending_by_peer(table, peer_ipv6);
    if (session == NULL) {
        return AIRDROP_RECEIVER_SESSION_ERR_NO_ASK;
    }
    if (!transfer_id_matches(session, transfer_id)) {
        return AIRDROP_RECEIVER_SESSION_ERR_MISMATCH;
    }
    absorb_transfer_id(session, transfer_id);
    session->upload_started = true;
    session->completed = false;
    session->received_bytes = 0;
    session->last_activity_us = now_us;
    session->state = AIRDROP_RECEIVER_SESSION_STATE_RECEIVING;
    *out = session;
    return AIRDROP_RECEIVER_SESSION_OK;
}

airdrop_receiver_session_result_t airdrop_receiver_session_add_received(
    airdrop_receiver_session_t *session, uint64_t bytes, uint64_t now_us)
{
    if (session == NULL) {
        return AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT;
    }
    if (!session_is_receiving(session)) {
        return AIRDROP_RECEIVER_SESSION_ERR_STATE;
    }
    if (bytes > UINT64_MAX - session->received_bytes) {
        session->received_bytes = UINT64_MAX;
    } else {
        session->received_bytes += bytes;
    }
    session->last_activity_us = now_us;
    return AIRDROP_RECEIVER_SESSION_OK;
}

airdrop_receiver_session_result_t airdrop_receiver_session_complete(
    airdrop_receiver_session_t *session, uint64_t now_us)
{
    if (session == NULL) {
        return AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT;
    }
    if (!session_is_receiving(session)) {
        return AIRDROP_RECEIVER_SESSION_ERR_STATE;
    }
    session->completed = true;
    session->last_activity_us = now_us;
    session->state = AIRDROP_RECEIVER_SESSION_STATE_COMPLETE;
    return AIRDROP_RECEIVER_SESSION_OK;
}

airdrop_receiver_session_result_t airdrop_receiver_session_abort(
    airdrop_receiver_session_t *session, uint64_t now_us)
{
    if (session == NULL) {
        return AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT;
    }
    if (session->state == AIRDROP_RECEIVER_SESSION_STATE_ABORTED ||
        session->state == AIRDROP_RECEIVER_SESSION_STATE_COMPLETE) {
        return AIRDROP_RECEIVER_SESSION_OK;
    }
    if (!session_is_pending(session) && !session_is_receiving(session)) {
        return AIRDROP_RECEIVER_SESSION_ERR_STATE;
    }
    session->completed = false;
    session->last_activity_us = now_us;
    session->state = AIRDROP_RECEIVER_SESSION_STATE_ABORTED;
    return AIRDROP_RECEIVER_SESSION_OK;
}

uint32_t airdrop_receiver_session_expire(airdrop_receiver_session_table_t *table,
                                         uint64_t now_us)
{
    if (table == NULL) {
        return 0;
    }
    uint32_t expired = 0;
    for (unsigned i = 0; i < AIRDROP_RECEIVER_SESSION_MAX; ++i) {
        airdrop_receiver_session_t *session = &table->sessions[i];
        uint64_t timeout_us = 0;
        if (session_is_pending(session)) {
            timeout_us = AIRDROP_RECEIVER_SESSION_ASK_TIMEOUT_US;
        } else if (session_is_receiving(session)) {
            timeout_us = AIRDROP_RECEIVER_SESSION_ACTIVE_TIMEOUT_US;
        } else {
            continue;
        }
        if (now_us >= session->last_activity_us &&
            now_us - session->last_activity_us >= timeout_us) {
            session->state = AIRDROP_RECEIVER_SESSION_STATE_ABORTED;
            session->completed = false;
            ++expired;
        }
    }
    return expired;
}

const char *airdrop_receiver_session_state_name(airdrop_receiver_session_state_t state)
{
    switch (state) {
    case AIRDROP_RECEIVER_SESSION_STATE_IDLE:
        return "idle";
    case AIRDROP_RECEIVER_SESSION_STATE_ASK_PENDING:
        return "ask_pending";
    case AIRDROP_RECEIVER_SESSION_STATE_ASK_ACKED:
        return "ask_acked";
    case AIRDROP_RECEIVER_SESSION_STATE_RECEIVING:
        return "receiving";
    case AIRDROP_RECEIVER_SESSION_STATE_COMPLETE:
        return "complete";
    case AIRDROP_RECEIVER_SESSION_STATE_ABORTED:
        return "aborted";
    default:
        return "unknown";
    }
}

const char *airdrop_receiver_session_result_name(airdrop_receiver_session_result_t result)
{
    switch (result) {
    case AIRDROP_RECEIVER_SESSION_OK:
        return "ok";
    case AIRDROP_RECEIVER_SESSION_ERR_ARGUMENT:
        return "invalid_argument";
    case AIRDROP_RECEIVER_SESSION_ERR_BUSY:
        return "busy";
    case AIRDROP_RECEIVER_SESSION_ERR_DUPLICATE:
        return "duplicate";
    case AIRDROP_RECEIVER_SESSION_ERR_NO_ASK:
        return "no_ask";
    case AIRDROP_RECEIVER_SESSION_ERR_MISMATCH:
        return "transfer_id_mismatch";
    case AIRDROP_RECEIVER_SESSION_ERR_STATE:
        return "invalid_state";
    default:
        return "unknown";
    }
}
