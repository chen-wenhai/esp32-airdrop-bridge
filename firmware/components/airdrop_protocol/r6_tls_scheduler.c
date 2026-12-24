#include "r6_tls_scheduler.h"

#include <string.h>

static void emit_event(r6_tls_sched_t *sched, unsigned slot, int conn_id,
                       r6_tls_event_t event, uint64_t now_us)
{
    if (sched->ops.on_event != NULL) {
        sched->ops.on_event(sched->ops.ctx, slot, conn_id, event, now_us);
    }
}

static void release_slot(r6_tls_sched_t *sched, unsigned slot,
                         r6_tls_close_reason_t reason, uint64_t now_us)
{
    const int conn_id = sched->slots[slot].conn_id;

    if ((int)slot == sched->http_owner) {
        sched->http_owner = -1;
        sched->upload_reserved = false;
    }
    sched->slots[slot].state = R6_SLOT_FREE;
    sched->slots[slot].conn_id = 0;
    sched->slots[slot].deadline_us = 0;
    ++sched->state_changes;
    sched->ops.slot_close(sched->ops.ctx, slot, conn_id, reason);
    (void)now_us;
}

static bool slot_is_passive(const r6_tls_sched_t *sched, unsigned slot)
{
    return sched->slots[slot].state == R6_SLOT_HANDSHAKE ||
           sched->slots[slot].state == R6_SLOT_TLS_READY;
}

static void try_accept(r6_tls_sched_t *sched, uint64_t now_us)
{
    unsigned free_slot = R6_TLS_NO_SLOT;

    if (sched->upload_reserved) {
        return;
    }
    for (unsigned i = 0; i < R6_TLS_SCHED_SLOTS; ++i) {
        const unsigned slot = (sched->round_robin + i) % R6_TLS_SCHED_SLOTS;
        if (sched->slots[slot].state == R6_SLOT_FREE) {
            free_slot = slot;
            break;
        }
    }
    if (free_slot == R6_TLS_NO_SLOT || !sched->ops.memory_can_admit(sched->ops.ctx)) {
        return;
    }

    const int conn_id = sched->ops.accept_conn(sched->ops.ctx);
    if (conn_id == 0) {
        return;
    }
    if (conn_id < 0) {
        emit_event(sched, R6_TLS_NO_SLOT, 0, R6_EV_ACCEPT_ERROR, now_us);
        return;
    }

    sched->slots[free_slot].state = R6_SLOT_HANDSHAKE;
    sched->slots[free_slot].conn_id = conn_id;
    sched->slots[free_slot].deadline_us = now_us + sched->handshake_timeout_us;
    ++sched->state_changes;
    emit_event(sched, free_slot, conn_id, R6_EV_ADMITTED, now_us);

    if (!sched->ops.slot_setup(sched->ops.ctx, free_slot, conn_id)) {
        emit_event(sched, free_slot, conn_id, R6_EV_SETUP_FAILED, now_us);
        release_slot(sched, free_slot, R6_CLOSE_SETUP_FAILED, now_us);
    }
}

static void step_handshake(r6_tls_sched_t *sched, unsigned slot, uint64_t now_us)
{
    const int conn_id = sched->slots[slot].conn_id;

    if (now_us >= sched->slots[slot].deadline_us) {
        emit_event(sched, slot, conn_id, R6_EV_HANDSHAKE_TIMEOUT, now_us);
        release_slot(sched, slot, R6_CLOSE_HANDSHAKE_TIMEOUT, now_us);
        return;
    }

    const r6_tls_hs_result_t result = sched->ops.handshake_step(sched->ops.ctx, slot);
    if (result == R6_HS_WANT_READ || result == R6_HS_WANT_WRITE) {
        return;
    }
    if (result == R6_HS_DONE) {
        sched->slots[slot].state = R6_SLOT_TLS_READY;
        sched->slots[slot].deadline_us = now_us + sched->ready_timeout_us;
        ++sched->state_changes;
        emit_event(sched, slot, conn_id, R6_EV_HANDSHAKE_DONE, now_us);
        return;
    }
    emit_event(sched, slot, conn_id, R6_EV_HANDSHAKE_ERROR, now_us);
    release_slot(sched, slot, R6_CLOSE_HANDSHAKE_ERROR, now_us);
}

static void start_or_step_http(r6_tls_sched_t *sched, unsigned slot, uint64_t now_us)
{
    const int conn_id = sched->slots[slot].conn_id;

    if (sched->slots[slot].state == R6_SLOT_TLS_READY) {
        if (now_us >= sched->slots[slot].deadline_us) {
            emit_event(sched, slot, conn_id, R6_EV_READY_TIMEOUT, now_us);
            release_slot(sched, slot, R6_CLOSE_READY_TIMEOUT, now_us);
            return;
        }
        if (sched->http_owner >= 0 || sched->upload_reserved) {
            return;
        }
        if (sched->ops.http_start != NULL && !sched->ops.http_start(sched->ops.ctx, slot)) {
            emit_event(sched, slot, conn_id, R6_EV_HTTP_ERROR, now_us);
            release_slot(sched, slot, R6_CLOSE_HTTP_ERROR, now_us);
            return;
        }
        sched->slots[slot].state = R6_SLOT_HTTP_ACTIVE;
        sched->http_owner = (int)slot;
        ++sched->state_changes;
        emit_event(sched, slot, conn_id, R6_EV_HTTP_STARTED, now_us);
        return;
    }

    if ((int)slot != sched->http_owner) {
        return;
    }

    const r6_tls_http_result_t result = sched->ops.http_step(sched->ops.ctx, slot);
    if (result == R6_HTTP_WAIT) {
        return;
    }
    if (result == R6_HTTP_DONE) {
        emit_event(sched, slot, conn_id, R6_EV_HTTP_DONE, now_us);
        release_slot(sched, slot, R6_CLOSE_HTTP_DONE, now_us);
        return;
    }
    emit_event(sched, slot, conn_id, R6_EV_HTTP_ERROR, now_us);
    release_slot(sched, slot, R6_CLOSE_HTTP_ERROR, now_us);
}

bool r6_tls_sched_init(r6_tls_sched_t *sched, const r6_tls_sched_ops_t *ops,
                       uint64_t handshake_timeout_us, uint64_t ready_timeout_us)
{
    if (sched == NULL || ops == NULL || handshake_timeout_us == 0 || ready_timeout_us == 0 ||
        ops->memory_can_admit == NULL || ops->accept_conn == NULL || ops->slot_setup == NULL ||
        ops->slot_close == NULL || ops->handshake_step == NULL || ops->http_step == NULL) {
        return false;
    }
    memset(sched, 0, sizeof(*sched));
    sched->ops = *ops;
    sched->http_owner = -1;
    sched->handshake_timeout_us = handshake_timeout_us;
    sched->ready_timeout_us = ready_timeout_us;
    for (unsigned i = 0; i < R6_TLS_SCHED_SLOTS; ++i) {
        sched->slots[i].state = R6_SLOT_FREE;
    }
    return true;
}

size_t r6_tls_sched_poll(r6_tls_sched_t *sched, uint64_t now_us)
{
    if (sched == NULL) {
        return 0;
    }
    const uint64_t before = sched->state_changes;
    const unsigned round_robin = sched->round_robin;

    try_accept(sched, now_us);

    for (unsigned i = 0; i < R6_TLS_SCHED_SLOTS; ++i) {
        const unsigned slot = (round_robin + i) % R6_TLS_SCHED_SLOTS;
        switch (sched->slots[slot].state) {
        case R6_SLOT_HANDSHAKE:
            step_handshake(sched, slot, now_us);
            break;
        case R6_SLOT_TLS_READY:
        case R6_SLOT_HTTP_ACTIVE:
            start_or_step_http(sched, slot, now_us);
            break;
        case R6_SLOT_FREE:
        default:
            break;
        }
    }

    sched->round_robin = (round_robin + 1u) % R6_TLS_SCHED_SLOTS;
    return (size_t)(sched->state_changes - before);
}

bool r6_tls_sched_begin_upload(r6_tls_sched_t *sched, unsigned slot, uint64_t now_us)
{
    if (sched == NULL || slot >= R6_TLS_SCHED_SLOTS || (int)slot != sched->http_owner ||
        sched->slots[slot].state != R6_SLOT_HTTP_ACTIVE) {
        return false;
    }

    if (!sched->upload_reserved) {
        sched->upload_reserved = true;
        ++sched->state_changes;
        emit_event(sched, slot, sched->slots[slot].conn_id, R6_EV_UPLOAD_RESERVED, now_us);
    }

    for (unsigned i = 0; i < R6_TLS_SCHED_SLOTS; ++i) {
        if (i == slot || !slot_is_passive(sched, i)) {
            continue;
        }
        const int conn_id = sched->slots[i].conn_id;
        release_slot(sched, i, R6_CLOSE_EVICTED_UPLOAD, now_us);
        emit_event(sched, i, conn_id, R6_EV_EVICTED_UPLOAD, now_us);
    }
    return true;
}

size_t r6_tls_sched_pump_others(r6_tls_sched_t *sched, unsigned busy_slot, uint64_t now_us)
{
    if (sched == NULL || busy_slot >= R6_TLS_SCHED_SLOTS || (int)busy_slot != sched->http_owner ||
        sched->slots[busy_slot].state != R6_SLOT_HTTP_ACTIVE) {
        return 0;
    }
    const uint64_t before = sched->state_changes;

    try_accept(sched, now_us);

    for (unsigned i = 0; i < R6_TLS_SCHED_SLOTS; ++i) {
        const unsigned slot = (sched->round_robin + i) % R6_TLS_SCHED_SLOTS;
        if (slot == busy_slot) {
            continue;
        }
        switch (sched->slots[slot].state) {
        case R6_SLOT_HANDSHAKE:
            step_handshake(sched, slot, now_us);
            break;
        case R6_SLOT_TLS_READY:
            if (now_us >= sched->slots[slot].deadline_us) {
                const int conn_id = sched->slots[slot].conn_id;
                emit_event(sched, slot, conn_id, R6_EV_READY_TIMEOUT, now_us);
                release_slot(sched, slot, R6_CLOSE_READY_TIMEOUT, now_us);
            }
            break;
        case R6_SLOT_HTTP_ACTIVE:
            /* There is at most one HTTP owner; the busy slot was skipped above. */
            break;
        case R6_SLOT_FREE:
        default:
            break;
        }
    }

    sched->round_robin = (sched->round_robin + 1u) % R6_TLS_SCHED_SLOTS;
    return (size_t)(sched->state_changes - before);
}

void r6_tls_sched_shutdown(r6_tls_sched_t *sched, uint64_t now_us)
{
    if (sched == NULL) {
        return;
    }
    for (unsigned i = 0; i < R6_TLS_SCHED_SLOTS; ++i) {
        if (sched->slots[i].state != R6_SLOT_FREE) {
            const int conn_id = sched->slots[i].conn_id;
            release_slot(sched, i, R6_CLOSE_SHUTDOWN, now_us);
            emit_event(sched, i, conn_id, R6_EV_SHUTDOWN, now_us);
        }
    }
    sched->http_owner = -1;
    sched->upload_reserved = false;
    sched->round_robin = 0;
}

r6_tls_slot_state_t r6_tls_sched_slot_state(const r6_tls_sched_t *sched, unsigned slot)
{
    if (sched == NULL || slot >= R6_TLS_SCHED_SLOTS) {
        return R6_SLOT_FREE;
    }
    return sched->slots[slot].state;
}

int r6_tls_sched_slot_conn(const r6_tls_sched_t *sched, unsigned slot)
{
    if (sched == NULL || slot >= R6_TLS_SCHED_SLOTS) {
        return 0;
    }
    return sched->slots[slot].conn_id;
}

int r6_tls_sched_http_owner(const r6_tls_sched_t *sched)
{
    return sched == NULL ? -1 : sched->http_owner;
}

bool r6_tls_sched_upload_reserved(const r6_tls_sched_t *sched)
{
    return sched != NULL && sched->upload_reserved;
}

size_t r6_tls_sched_active_slots(const r6_tls_sched_t *sched)
{
    size_t count = 0;
    if (sched == NULL) {
        return 0;
    }
    for (unsigned i = 0; i < R6_TLS_SCHED_SLOTS; ++i) {
        if (sched->slots[i].state != R6_SLOT_FREE) {
            ++count;
        }
    }
    return count;
}
