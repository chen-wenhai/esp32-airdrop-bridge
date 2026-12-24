#include "r6_tls_scheduler.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define FAKE_MAX_CONNS 128
#define FAKE_MAX_QUEUE 32
#define FAKE_MAX_CLOSES 128
#define FAKE_MAX_EVENTS 512

typedef enum {
    FAKE_HS_WANT = 0,
    FAKE_HS_DONE,
    FAKE_HS_ERROR,
} fake_hs_mode_t;

typedef enum {
    FAKE_HTTP_WAIT = 0,
    FAKE_HTTP_DONE,
    FAKE_HTTP_ERROR,
} fake_http_mode_t;

typedef struct {
    fake_hs_mode_t hs_mode;
    fake_http_mode_t http_mode;
    int hs_calls;
    int http_calls;
    bool http_started;
    bool trigger_upload;
    bool upload_triggered;
} fake_conn_t;

typedef struct {
    unsigned slot;
    int conn_id;
    r6_tls_close_reason_t reason;
    uint64_t now_us;
} fake_close_t;

typedef struct {
    unsigned slot;
    int conn_id;
    r6_tls_event_t event;
    uint64_t now_us;
} fake_event_t;

typedef struct {
    r6_tls_sched_t sched;
    bool memory_ok;
    int accept_queue[FAKE_MAX_QUEUE];
    int accept_head;
    int accept_tail;
    int accept_calls;
    int setup_calls;
    int setup_fail_conn;
    int http_start_calls;
    unsigned slot_conn[R6_TLS_SCHED_SLOTS];
    fake_conn_t conns[FAKE_MAX_CONNS];
    fake_close_t closes[FAKE_MAX_CLOSES];
    int close_count;
    fake_event_t events[FAKE_MAX_EVENTS];
    int event_count;
    int shared_identity_refs;
    uint64_t now_us;
} fake_env_t;

#define CHECK(condition)                                                                         \
    do {                                                                                         \
        if (!(condition)) {                                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                 \
            return 1;                                                                            \
        }                                                                                        \
    } while (0)

static bool fake_memory_can_admit(void *ctx)
{
    fake_env_t *env = ctx;
    return env->memory_ok;
}

static int fake_accept_conn(void *ctx)
{
    fake_env_t *env = ctx;
    ++env->accept_calls;
    if (env->accept_head == env->accept_tail) {
        return 0;
    }
    const int conn_id = env->accept_queue[env->accept_head];
    env->accept_head = (env->accept_head + 1) % FAKE_MAX_QUEUE;
    return conn_id;
}

static bool fake_slot_setup(void *ctx, unsigned slot, int conn_id)
{
    fake_env_t *env = ctx;
    ++env->setup_calls;
    env->slot_conn[slot] = (unsigned)conn_id;
    return conn_id != env->setup_fail_conn;
}

static void fake_slot_close(void *ctx, unsigned slot, int conn_id, r6_tls_close_reason_t reason)
{
    fake_env_t *env = ctx;
    if (env->close_count < FAKE_MAX_CLOSES) {
        env->closes[env->close_count].slot = slot;
        env->closes[env->close_count].conn_id = conn_id;
        env->closes[env->close_count].reason = reason;
        env->closes[env->close_count].now_us = env->now_us;
        ++env->close_count;
    }
    if (slot < R6_TLS_SCHED_SLOTS && env->slot_conn[slot] == (unsigned)conn_id) {
        env->slot_conn[slot] = 0;
    }
    /* Deliberately does not touch shared_identity_refs: identity outlives slots. */
}

static r6_tls_hs_result_t fake_handshake_step(void *ctx, unsigned slot)
{
    fake_env_t *env = ctx;
    fake_conn_t *conn = &env->conns[env->slot_conn[slot]];
    ++conn->hs_calls;
    switch (conn->hs_mode) {
    case FAKE_HS_WANT:
        return (conn->hs_calls & 1) != 0 ? R6_HS_WANT_READ : R6_HS_WANT_WRITE;
    case FAKE_HS_DONE:
        return R6_HS_DONE;
    case FAKE_HS_ERROR:
    default:
        return R6_HS_ERROR;
    }
}

static bool fake_http_start(void *ctx, unsigned slot)
{
    fake_env_t *env = ctx;
    ++env->http_start_calls;
    env->conns[env->slot_conn[slot]].http_started = true;
    return true;
}

static r6_tls_http_result_t fake_http_step(void *ctx, unsigned slot)
{
    fake_env_t *env = ctx;
    fake_conn_t *conn = &env->conns[env->slot_conn[slot]];
    ++conn->http_calls;
    if (conn->trigger_upload && !conn->upload_triggered) {
        conn->upload_triggered = true;
        if (!r6_tls_sched_begin_upload(&env->sched, slot, env->now_us)) {
            return R6_HTTP_ERROR;
        }
    }
    switch (conn->http_mode) {
    case FAKE_HTTP_WAIT:
        return R6_HTTP_WAIT;
    case FAKE_HTTP_DONE:
        return R6_HTTP_DONE;
    case FAKE_HTTP_ERROR:
    default:
        return R6_HTTP_ERROR;
    }
}

static void fake_on_event(void *ctx, unsigned slot, int conn_id,
                          r6_tls_event_t event, uint64_t now_us)
{
    fake_env_t *env = ctx;
    if (env->event_count < FAKE_MAX_EVENTS) {
        env->events[env->event_count].slot = slot;
        env->events[env->event_count].conn_id = conn_id;
        env->events[env->event_count].event = event;
        env->events[env->event_count].now_us = now_us;
        ++env->event_count;
    }
}

static void fake_init(fake_env_t *env, uint64_t handshake_timeout_us, uint64_t ready_timeout_us)
{
    memset(env, 0, sizeof(*env));
    env->memory_ok = true;
    env->setup_fail_conn = -1;
    env->shared_identity_refs = 1;
    static const r6_tls_sched_ops_t ops = {
        .memory_can_admit = fake_memory_can_admit,
        .accept_conn = fake_accept_conn,
        .slot_setup = fake_slot_setup,
        .slot_close = fake_slot_close,
        .handshake_step = fake_handshake_step,
        .http_start = fake_http_start,
        .http_step = fake_http_step,
        .on_event = fake_on_event,
    };
    r6_tls_sched_ops_t local_ops = ops;
    local_ops.ctx = env;
    (void)r6_tls_sched_init(&env->sched, &local_ops, handshake_timeout_us, ready_timeout_us);
}

static void fake_add_conn(fake_env_t *env, int conn_id, fake_hs_mode_t hs_mode,
                          fake_http_mode_t http_mode)
{
    fake_conn_t *conn = &env->conns[conn_id];
    memset(conn, 0, sizeof(*conn));
    conn->hs_mode = hs_mode;
    conn->http_mode = http_mode;
}

static void fake_enqueue(fake_env_t *env, int conn_id)
{
    env->accept_queue[env->accept_tail] = conn_id;
    env->accept_tail = (env->accept_tail + 1) % FAKE_MAX_QUEUE;
}

static size_t fake_poll(fake_env_t *env, uint64_t now_us)
{
    env->now_us = now_us;
    return r6_tls_sched_poll(&env->sched, now_us);
}

static int fake_event_count(const fake_env_t *env, r6_tls_event_t event)
{
    int count = 0;
    for (int i = 0; i < env->event_count; ++i) {
        if (env->events[i].event == event) {
            ++count;
        }
    }
    return count;
}

static int fake_close_reason(const fake_env_t *env, int conn_id)
{
    for (int i = 0; i < env->close_count; ++i) {
        if (env->closes[i].conn_id == conn_id) {
            return (int)env->closes[i].reason;
        }
    }
    return -1;
}

static int test_blocked_handshake_does_not_block_other_slot(void)
{
    fake_env_t env;
    fake_init(&env, 8000000, 8000000);
    fake_add_conn(&env, 1, FAKE_HS_WANT, FAKE_HTTP_WAIT);
    fake_add_conn(&env, 2, FAKE_HS_DONE, FAKE_HTTP_WAIT);
    fake_enqueue(&env, 1);
    fake_enqueue(&env, 2);

    CHECK(fake_poll(&env, 1000) > 0);
    CHECK(r6_tls_sched_active_slots(&env.sched) == 1);
    CHECK(env.conns[1].hs_calls == 1);

    CHECK(fake_poll(&env, 2000) > 0);
    CHECK(r6_tls_sched_active_slots(&env.sched) == 2);
    CHECK(r6_tls_sched_slot_state(&env.sched, 0) == R6_SLOT_HANDSHAKE);
    CHECK(r6_tls_sched_slot_conn(&env.sched, 0) == 1);
    CHECK(r6_tls_sched_slot_state(&env.sched, 1) == R6_SLOT_TLS_READY);
    CHECK(r6_tls_sched_slot_conn(&env.sched, 1) == 2);

    CHECK(fake_poll(&env, 3000) > 0);
    CHECK(r6_tls_sched_http_owner(&env.sched) == 1);
    CHECK(r6_tls_sched_slot_state(&env.sched, 1) == R6_SLOT_HTTP_ACTIVE);
    CHECK(env.conns[2].http_started && env.conns[2].http_calls == 0);

    CHECK(fake_poll(&env, 4000) == 0);
    int calls_conn1 = env.conns[1].hs_calls;
    int calls_conn2 = env.conns[2].hs_calls;
    CHECK(env.conns[2].http_calls == 1);
    CHECK(fake_poll(&env, 5000) == 0);
    CHECK(env.conns[1].hs_calls > calls_conn1);
    CHECK(env.conns[2].hs_calls == calls_conn2);
    CHECK(r6_tls_sched_slot_state(&env.sched, 0) == R6_SLOT_HANDSHAKE);
    CHECK(r6_tls_sched_slot_state(&env.sched, 1) == R6_SLOT_HTTP_ACTIVE);
    CHECK(env.close_count == 0);
    return 0;
}

static int test_http_owner_exclusive_and_handover(void)
{
    fake_env_t env;
    fake_init(&env, 8000000, 8000000);
    fake_add_conn(&env, 1, FAKE_HS_DONE, FAKE_HTTP_WAIT);
    fake_add_conn(&env, 2, FAKE_HS_DONE, FAKE_HTTP_WAIT);
    fake_enqueue(&env, 1);
    fake_enqueue(&env, 2);

    CHECK(fake_poll(&env, 0) > 0);  /* accept 1, handshake done */
    CHECK(fake_poll(&env, 10) > 0); /* accept 2, handshake done, 1 owns HTTP */
    CHECK(r6_tls_sched_slot_state(&env.sched, 1) == R6_SLOT_TLS_READY);
    CHECK(r6_tls_sched_slot_conn(&env.sched, 0) == 1);
    CHECK(r6_tls_sched_http_owner(&env.sched) == 0);

    CHECK(fake_poll(&env, 20) == 0);
    CHECK(env.conns[1].http_calls == 1);
    CHECK(env.conns[2].http_calls == 0);
    CHECK(!env.conns[2].http_started);

    env.conns[1].http_mode = FAKE_HTTP_DONE;
    CHECK(fake_poll(&env, 30) > 0);
    CHECK(fake_close_reason(&env, 1) == R6_CLOSE_HTTP_DONE);
    CHECK(r6_tls_sched_http_owner(&env.sched) == -1);
    CHECK(env.conns[2].http_calls == 0);

    CHECK(fake_poll(&env, 40) > 0);
    CHECK(r6_tls_sched_http_owner(&env.sched) == 1);
    CHECK(env.conns[2].http_started);
    CHECK(env.conns[2].http_calls == 0);

    CHECK(fake_poll(&env, 50) == 0);
    CHECK(env.conns[2].http_calls == 1);
    env.conns[2].http_mode = FAKE_HTTP_DONE;
    CHECK(fake_poll(&env, 60) > 0);
    CHECK(fake_close_reason(&env, 2) == R6_CLOSE_HTTP_DONE);
    CHECK(r6_tls_sched_active_slots(&env.sched) == 0);
    CHECK(env.shared_identity_refs == 1);
    return 0;
}

static int test_failure_isolation_and_repeated_slot_lifecycle(void)
{
    fake_env_t env;
    fake_init(&env, 8000000, 8000000);
    fake_add_conn(&env, 1, FAKE_HS_ERROR, FAKE_HTTP_WAIT);
    fake_add_conn(&env, 2, FAKE_HS_DONE, FAKE_HTTP_DONE);
    fake_enqueue(&env, 1);
    fake_enqueue(&env, 2);

    CHECK(fake_poll(&env, 0) > 0);
    CHECK(fake_close_reason(&env, 1) == R6_CLOSE_HANDSHAKE_ERROR);
    CHECK(fake_event_count(&env, R6_EV_HANDSHAKE_ERROR) == 1);
    CHECK(r6_tls_sched_active_slots(&env.sched) == 0);
    CHECK(env.shared_identity_refs == 1);

    CHECK(fake_poll(&env, 10) > 0); /* accept 2, handshake done */
    CHECK(fake_poll(&env, 20) > 0); /* 2 starts HTTP */
    CHECK(fake_poll(&env, 30) > 0); /* 2 finishes HTTP */
    CHECK(fake_close_reason(&env, 2) == R6_CLOSE_HTTP_DONE);
    CHECK(r6_tls_sched_active_slots(&env.sched) == 0);
    CHECK(r6_tls_sched_http_owner(&env.sched) == -1);
    CHECK(env.shared_identity_refs == 1);

    for (int i = 0; i < 64; ++i) {
        const int conn_id = 10 + i;
        fake_add_conn(&env, conn_id, FAKE_HS_DONE, FAKE_HTTP_DONE);
        fake_enqueue(&env, conn_id);
        const uint64_t base = 1000u + (uint64_t)i * 100u;
        CHECK(fake_poll(&env, base) > 0);
        CHECK(fake_poll(&env, base + 10) > 0);
        CHECK(fake_poll(&env, base + 20) > 0);
        CHECK(fake_close_reason(&env, conn_id) == R6_CLOSE_HTTP_DONE);
        CHECK(r6_tls_sched_active_slots(&env.sched) == 0);
        CHECK(r6_tls_sched_http_owner(&env.sched) == -1);
        CHECK(!r6_tls_sched_upload_reserved(&env.sched));
    }
    CHECK(env.shared_identity_refs == 1);
    return 0;
}

static int test_memory_admission_setup_failure_and_shutdown(void)
{
    fake_env_t env;
    fake_init(&env, 8000000, 8000000);
    fake_add_conn(&env, 1, FAKE_HS_DONE, FAKE_HTTP_DONE);
    fake_add_conn(&env, 2, FAKE_HS_DONE, FAKE_HTTP_WAIT);
    fake_enqueue(&env, 1);
    fake_enqueue(&env, 2);

    env.memory_ok = false;
    CHECK(fake_poll(&env, 0) == 0);
    CHECK(env.accept_calls == 0);
    CHECK(r6_tls_sched_active_slots(&env.sched) == 0);

    env.memory_ok = true;
    env.setup_fail_conn = 1;
    CHECK(fake_poll(&env, 10) > 0);
    CHECK(env.accept_calls == 1);
    CHECK(fake_close_reason(&env, 1) == R6_CLOSE_SETUP_FAILED);
    CHECK(fake_event_count(&env, R6_EV_SETUP_FAILED) == 1);
    CHECK(r6_tls_sched_active_slots(&env.sched) == 0);

    CHECK(fake_poll(&env, 20) > 0); /* conn 2 accepted and handshaken */
    CHECK(env.conns[2].hs_calls == 1);
    CHECK(fake_poll(&env, 30) > 0); /* conn 2 HTTP_ACTIVE */
    CHECK(r6_tls_sched_http_owner(&env.sched) == 0);

    fake_add_conn(&env, 3, FAKE_HS_WANT, FAKE_HTTP_WAIT);
    fake_add_conn(&env, 4, FAKE_HS_DONE, FAKE_HTTP_DONE);
    fake_enqueue(&env, 3);
    CHECK(fake_poll(&env, 40) > 0); /* accept 3 -> second slot HANDSHAKE */
    CHECK(r6_tls_sched_active_slots(&env.sched) == 2);
    CHECK(env.conns[3].hs_calls == 1);
    fake_enqueue(&env, 4);
    const int accept_before_full = env.accept_calls;
    CHECK(fake_poll(&env, 50) == 0); /* both slots busy: queued conn is not accepted */
    CHECK(env.accept_calls == accept_before_full);
    CHECK(env.conns[4].hs_calls == 0);
    CHECK(r6_tls_sched_active_slots(&env.sched) == 2);
    CHECK(r6_tls_sched_http_owner(&env.sched) == 0);
    CHECK(env.shared_identity_refs == 1);

    r6_tls_sched_shutdown(&env.sched, 60);
    CHECK(fake_close_reason(&env, 2) == R6_CLOSE_SHUTDOWN);
    CHECK(fake_close_reason(&env, 3) == R6_CLOSE_SHUTDOWN);
    CHECK(fake_event_count(&env, R6_EV_SHUTDOWN) == 2);
    CHECK(r6_tls_sched_active_slots(&env.sched) == 0);
    CHECK(r6_tls_sched_http_owner(&env.sched) == -1);
    CHECK(!r6_tls_sched_upload_reserved(&env.sched));
    return 0;
}

static int test_upload_priority_eviction_and_admission_block(void)
{
    fake_env_t env;
    fake_init(&env, 8000000, 8000000);
    fake_add_conn(&env, 1, FAKE_HS_DONE, FAKE_HTTP_WAIT);
    fake_add_conn(&env, 2, FAKE_HS_DONE, FAKE_HTTP_WAIT);
    fake_add_conn(&env, 3, FAKE_HS_DONE, FAKE_HTTP_DONE);
    env.conns[1].trigger_upload = true;
    fake_enqueue(&env, 1);
    fake_enqueue(&env, 2);

    CHECK(fake_poll(&env, 0) > 0); /* accept 1 -> READY */
    CHECK(fake_poll(&env, 10) > 0); /* accept 2 -> READY; 1 owns HTTP */
    CHECK(r6_tls_sched_slot_conn(&env.sched, 0) == 1);
    CHECK(r6_tls_sched_slot_state(&env.sched, 1) == R6_SLOT_TLS_READY);
    CHECK(r6_tls_sched_http_owner(&env.sched) == 0);

    CHECK(fake_poll(&env, 20) > 0); /* owner HTTP step triggers begin_upload */
    CHECK(r6_tls_sched_upload_reserved(&env.sched));
    CHECK(fake_close_reason(&env, 2) == R6_CLOSE_EVICTED_UPLOAD);
    CHECK(fake_event_count(&env, R6_EV_EVICTED_UPLOAD) == 1);
    CHECK(r6_tls_sched_slot_state(&env.sched, 1) == R6_SLOT_FREE);
    CHECK(r6_tls_sched_slot_state(&env.sched, 0) == R6_SLOT_HTTP_ACTIVE);
    CHECK(r6_tls_sched_http_owner(&env.sched) == 0);
    CHECK(env.conns[1].http_calls == 1);
    CHECK(env.conns[2].http_calls == 0);

    fake_enqueue(&env, 3);
    const int accept_before = env.accept_calls;
    CHECK(fake_poll(&env, 30) == 0); /* upload_reserved blocks admission despite free slot */
    CHECK(env.accept_calls == accept_before);
    CHECK(env.conns[3].hs_calls == 0);
    CHECK(r6_tls_sched_active_slots(&env.sched) == 1);
    CHECK(r6_tls_sched_upload_reserved(&env.sched));
    CHECK(r6_tls_sched_pump_others(&env.sched, 0, 35) == 0);
    CHECK(env.accept_calls == accept_before);
    CHECK(env.conns[3].hs_calls == 0);

    env.conns[1].http_mode = FAKE_HTTP_DONE;
    CHECK(fake_poll(&env, 40) > 0); /* owner closes; reservation released after accept phase */
    CHECK(fake_close_reason(&env, 1) == R6_CLOSE_HTTP_DONE);
    CHECK(!r6_tls_sched_upload_reserved(&env.sched));
    CHECK(env.accept_calls == accept_before);

    CHECK(fake_poll(&env, 50) > 0); /* admission resumes */
    CHECK(env.accept_calls == accept_before + 1);
    CHECK(env.conns[3].hs_calls == 1);
    CHECK(fake_poll(&env, 60) > 0);
    const int owner3 = r6_tls_sched_http_owner(&env.sched);
    CHECK(owner3 >= 0 && (unsigned)owner3 < R6_TLS_SCHED_SLOTS);
    CHECK(r6_tls_sched_slot_conn(&env.sched, (unsigned)owner3) == 3);
    CHECK(fake_poll(&env, 70) > 0);
    CHECK(fake_close_reason(&env, 3) == R6_CLOSE_HTTP_DONE);
    CHECK(r6_tls_sched_active_slots(&env.sched) == 0);
    return 0;
}

static int test_upload_evicts_passive_handshake_slot(void)
{
    fake_env_t env;
    fake_init(&env, 8000000, 8000000);
    fake_add_conn(&env, 1, FAKE_HS_DONE, FAKE_HTTP_WAIT);
    fake_add_conn(&env, 2, FAKE_HS_WANT, FAKE_HTTP_WAIT);
    fake_enqueue(&env, 1);

    CHECK(fake_poll(&env, 0) > 0); /* accept 1 -> READY */
    CHECK(fake_poll(&env, 10) > 0); /* 1 starts HTTP */
    CHECK(fake_poll(&env, 20) == 0); /* HTTP owner waits for request */
    fake_enqueue(&env, 2);
    CHECK(fake_poll(&env, 30) > 0); /* accept 2 -> passive HANDSHAKE */
    CHECK(r6_tls_sched_active_slots(&env.sched) == 2);
    CHECK(r6_tls_sched_slot_state(&env.sched, 1) == R6_SLOT_HANDSHAKE);
    CHECK(env.conns[2].hs_calls == 1);

    const int owner = r6_tls_sched_http_owner(&env.sched);
    CHECK(owner == 0);
    CHECK(!r6_tls_sched_begin_upload(&env.sched, 1, 40)); /* non-owner cannot reserve */
    CHECK(!r6_tls_sched_upload_reserved(&env.sched));
    CHECK(env.close_count == 0);
    CHECK(r6_tls_sched_begin_upload(&env.sched, (unsigned)owner, 40));
    CHECK(r6_tls_sched_upload_reserved(&env.sched));
    CHECK(fake_close_reason(&env, 2) == R6_CLOSE_EVICTED_UPLOAD);
    CHECK(r6_tls_sched_active_slots(&env.sched) == 1);
    CHECK(r6_tls_sched_http_owner(&env.sched) == 0);
    return 0;
}

static int test_per_slot_timeouts(void)
{
    fake_env_t env;
    fake_init(&env, 1000, 8000000);
    fake_add_conn(&env, 1, FAKE_HS_WANT, FAKE_HTTP_WAIT);
    fake_add_conn(&env, 2, FAKE_HS_DONE, FAKE_HTTP_WAIT);
    fake_enqueue(&env, 1);
    fake_enqueue(&env, 2);

    CHECK(fake_poll(&env, 0) > 0); /* accept 1 -> HANDSHAKE deadline 1000 */
    CHECK(fake_poll(&env, 100) > 0); /* accept 2 -> READY, 1 still HANDSHAKE */
    CHECK(fake_poll(&env, 200) > 0); /* 2 becomes owner, starts HTTP */
    CHECK(r6_tls_sched_http_owner(&env.sched) == 1);
    CHECK(fake_poll(&env, 1001) > 0); /* only slot 0 times out */
    CHECK(fake_close_reason(&env, 1) == R6_CLOSE_HANDSHAKE_TIMEOUT);
    CHECK(fake_event_count(&env, R6_EV_HANDSHAKE_TIMEOUT) == 1);
    CHECK(r6_tls_sched_slot_state(&env.sched, 1) == R6_SLOT_HTTP_ACTIVE);
    CHECK(r6_tls_sched_http_owner(&env.sched) == 1);
    CHECK(fake_close_reason(&env, 2) == -1);

    fake_init(&env, 8000000, 500);
    fake_add_conn(&env, 1, FAKE_HS_DONE, FAKE_HTTP_WAIT);
    fake_add_conn(&env, 2, FAKE_HS_DONE, FAKE_HTTP_WAIT);
    fake_enqueue(&env, 1);
    CHECK(fake_poll(&env, 0) > 0); /* accept 1 -> READY */
    CHECK(fake_poll(&env, 10) > 0); /* 1 -> HTTP owner */
    CHECK(fake_poll(&env, 20) == 0); /* 1 waits */
    fake_enqueue(&env, 2);
    CHECK(fake_poll(&env, 30) > 0); /* accept 2 -> READY, waits behind owner */
    CHECK(r6_tls_sched_http_owner(&env.sched) == 0);
    CHECK(r6_tls_sched_slot_state(&env.sched, 1) == R6_SLOT_TLS_READY);
    const int owner_http_calls = env.conns[1].http_calls;
    /* Pumping from a synchronous owner wait must expire slot 2 without stepping owner HTTP. */
    CHECK(r6_tls_sched_pump_others(&env.sched, 0, 531) > 0);
    CHECK(fake_close_reason(&env, 2) == R6_CLOSE_READY_TIMEOUT);
    CHECK(fake_event_count(&env, R6_EV_READY_TIMEOUT) == 1);
    CHECK(env.conns[1].http_calls == owner_http_calls);
    CHECK(r6_tls_sched_http_owner(&env.sched) == 0);
    CHECK(fake_close_reason(&env, 1) == -1);
    return 0;
}

static int test_pump_others_for_synchronous_http_wait(void)
{
    fake_env_t env;
    fake_init(&env, 8000000, 8000000);
    fake_add_conn(&env, 1, FAKE_HS_DONE, FAKE_HTTP_WAIT);
    fake_add_conn(&env, 2, FAKE_HS_DONE, FAKE_HTTP_WAIT);
    fake_add_conn(&env, 3, FAKE_HS_DONE, FAKE_HTTP_DONE);
    fake_enqueue(&env, 1);

    CHECK(fake_poll(&env, 0) > 0);  /* accept 1, handshake done */
    CHECK(fake_poll(&env, 10) > 0); /* 1 owns HTTP */
    CHECK(fake_poll(&env, 20) == 0); /* owner http_step WAIT */
    CHECK(env.conns[1].http_calls == 1);
    CHECK(r6_tls_sched_http_owner(&env.sched) == 0);

    fake_enqueue(&env, 2);
    CHECK(r6_tls_sched_pump_others(&env.sched, 0, 30) > 0);
    CHECK(r6_tls_sched_active_slots(&env.sched) == 2);
    CHECK(r6_tls_sched_slot_state(&env.sched, 1) == R6_SLOT_TLS_READY);
    CHECK(r6_tls_sched_slot_conn(&env.sched, 1) == 2);
    CHECK(env.conns[2].hs_calls == 1);
    CHECK(!env.conns[2].http_started);
    CHECK(env.conns[2].http_calls == 0);
    CHECK(env.conns[1].http_calls == 1); /* busy owner HTTP was not re-entered */
    CHECK(r6_tls_sched_http_owner(&env.sched) == 0);

    CHECK(r6_tls_sched_pump_others(&env.sched, 0, 40) == 0);
    CHECK(r6_tls_sched_slot_state(&env.sched, 1) == R6_SLOT_TLS_READY);
    CHECK(!env.conns[2].http_started);
    CHECK(env.conns[2].http_calls == 0);
    CHECK(env.conns[1].http_calls == 1);

    /* Non-owner cannot use the pump hook, so a queued connection stays pending. */
    fake_enqueue(&env, 3);
    const int accept_before_invalid = env.accept_calls;
    CHECK(r6_tls_sched_pump_others(&env.sched, 1, 45) == 0);
    CHECK(env.accept_calls == accept_before_invalid);
    CHECK(env.conns[3].hs_calls == 0);

    /* Once the synchronous owner finishes, normal poll() hands HTTP to slot 2. */
    env.conns[1].http_mode = FAKE_HTTP_DONE;
    CHECK(fake_poll(&env, 50) > 0);
    CHECK(fake_close_reason(&env, 1) == R6_CLOSE_HTTP_DONE);
    CHECK(r6_tls_sched_http_owner(&env.sched) == -1);
    CHECK(fake_poll(&env, 60) > 0);
    CHECK(r6_tls_sched_http_owner(&env.sched) == 1);
    CHECK(env.conns[2].http_started);
    env.conns[2].http_mode = FAKE_HTTP_DONE;
    CHECK(fake_poll(&env, 70) > 0);
    CHECK(fake_close_reason(&env, 2) == R6_CLOSE_HTTP_DONE);
    /* Conn 3 was left queued and is eventually accepted/admitted by normal poll. */
    for (int i = 0; i < 3; ++i) {
        (void)fake_poll(&env, (uint64_t)(80 + i * 10));
    }
    CHECK(env.conns[3].hs_calls == 1);
    CHECK(env.conns[3].http_calls == 1);
    CHECK(fake_close_reason(&env, 3) == R6_CLOSE_HTTP_DONE);
    CHECK(r6_tls_sched_active_slots(&env.sched) == 0);
    return 0;
}

static int test_round_robin_and_no_progress_signal(void)
{
    fake_env_t env;
    fake_init(&env, 8000000, 8000000);
    fake_add_conn(&env, 1, FAKE_HS_WANT, FAKE_HTTP_WAIT);
    fake_add_conn(&env, 2, FAKE_HS_WANT, FAKE_HTTP_WAIT);
    fake_enqueue(&env, 1);
    fake_enqueue(&env, 2);

    CHECK(fake_poll(&env, 0) > 0);
    CHECK(fake_poll(&env, 10) > 0);
    CHECK(r6_tls_sched_active_slots(&env.sched) == 2);
    const int calls1 = env.conns[1].hs_calls;
    const int calls2 = env.conns[2].hs_calls;
    CHECK(fake_poll(&env, 20) == 0);
    CHECK(env.conns[1].hs_calls == calls1 + 1);
    CHECK(env.conns[2].hs_calls == calls2 + 1);
    CHECK(fake_poll(&env, 30) == 0);
    CHECK(env.conns[1].hs_calls == calls1 + 2);
    CHECK(env.conns[2].hs_calls == calls2 + 2);
    CHECK(env.accept_calls == 2);
    return 0;
}

static int test_init_validation(void)
{
    r6_tls_sched_t sched;
    r6_tls_sched_ops_t ops;
    memset(&ops, 0, sizeof(ops));
    CHECK(!r6_tls_sched_init(NULL, &ops, 1, 1));
    CHECK(!r6_tls_sched_init(&sched, NULL, 1, 1));
    CHECK(!r6_tls_sched_init(&sched, &ops, 0, 1));
    CHECK(!r6_tls_sched_init(&sched, &ops, 1, 0));
    CHECK(!r6_tls_sched_init(&sched, &ops, 1, 1));
    CHECK(r6_tls_sched_http_owner(NULL) == -1);
    CHECK(r6_tls_sched_active_slots(NULL) == 0);
    CHECK(r6_tls_sched_slot_state(NULL, 0) == R6_SLOT_FREE);
    CHECK(r6_tls_sched_slot_conn(NULL, 0) == 0);
    CHECK(!r6_tls_sched_begin_upload(NULL, 0, 1));
    CHECK(r6_tls_sched_pump_others(NULL, 0, 1) == 0);
    r6_tls_sched_shutdown(NULL, 1);
    return 0;
}

int main(void)
{
    static const struct {
        const char *name;
        int (*run)(void);
    } tests[] = {
        {"blocked_handshake_does_not_block_other_slot",
         test_blocked_handshake_does_not_block_other_slot},
        {"http_owner_exclusive_and_handover", test_http_owner_exclusive_and_handover},
        {"failure_isolation_and_repeated_slot_lifecycle",
         test_failure_isolation_and_repeated_slot_lifecycle},
        {"memory_admission_setup_failure_and_shutdown",
         test_memory_admission_setup_failure_and_shutdown},
        {"upload_priority_eviction_and_admission_block",
         test_upload_priority_eviction_and_admission_block},
        {"upload_evicts_passive_handshake_slot", test_upload_evicts_passive_handshake_slot},
        {"per_slot_timeouts", test_per_slot_timeouts},
        {"pump_others_for_synchronous_http_wait",
         test_pump_others_for_synchronous_http_wait},
        {"round_robin_and_no_progress_signal", test_round_robin_and_no_progress_signal},
        {"init_validation", test_init_validation},
    };
    size_t failed = 0;
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); ++i) {
        const int result = tests[i].run();
        printf("%s %s\n", result == 0 ? "PASS" : "FAIL", tests[i].name);
        if (result != 0) {
            ++failed;
        }
    }
    if (failed != 0) {
        printf("%lu check(s) failed\n", (unsigned long)failed);
        return 1;
    }
    printf("r6_tls_scheduler: all checks passed\n");
    return 0;
}
