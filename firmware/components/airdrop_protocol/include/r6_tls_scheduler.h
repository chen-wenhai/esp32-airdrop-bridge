#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Host-testable scheduler core for the R6 bounded-2-slot TLS receiver design.
 * It owns only slot state, HTTP ownership and deadlines; all TLS/socket/HTTP
 * work is injected through callbacks. Nothing in this file is linked into the
 * ESP32-S3 firmware yet.
 */

#define R6_TLS_SCHED_SLOTS 2u
#define R6_TLS_NO_SLOT 0xffffffffu

typedef enum {
    R6_SLOT_FREE = 0,
    R6_SLOT_HANDSHAKE,
    R6_SLOT_TLS_READY,
    R6_SLOT_HTTP_ACTIVE,
} r6_tls_slot_state_t;

typedef enum {
    R6_HS_WANT_READ = 0,
    R6_HS_WANT_WRITE,
    R6_HS_DONE,
    R6_HS_ERROR,
} r6_tls_hs_result_t;

typedef enum {
    R6_HTTP_WAIT = 0,
    R6_HTTP_DONE,
    R6_HTTP_ERROR,
} r6_tls_http_result_t;

typedef enum {
    R6_CLOSE_HTTP_DONE = 0,
    R6_CLOSE_HTTP_ERROR,
    R6_CLOSE_SETUP_FAILED,
    R6_CLOSE_HANDSHAKE_TIMEOUT,
    R6_CLOSE_HANDSHAKE_ERROR,
    R6_CLOSE_READY_TIMEOUT,
    R6_CLOSE_EVICTED_UPLOAD,
    R6_CLOSE_SHUTDOWN,
} r6_tls_close_reason_t;

typedef enum {
    R6_EV_ADMITTED = 1,
    R6_EV_ACCEPT_ERROR,
    R6_EV_SETUP_FAILED,
    R6_EV_HANDSHAKE_DONE,
    R6_EV_HANDSHAKE_TIMEOUT,
    R6_EV_HANDSHAKE_ERROR,
    R6_EV_HTTP_STARTED,
    R6_EV_HTTP_DONE,
    R6_EV_HTTP_ERROR,
    R6_EV_READY_TIMEOUT,
    R6_EV_EVICTED_UPLOAD,
    R6_EV_UPLOAD_RESERVED,
    R6_EV_SHUTDOWN,
} r6_tls_event_t;

typedef struct {
    void *ctx;

    /* Called before accept_conn() for every admission attempt. */
    bool (*memory_can_admit)(void *ctx);

    /*
     * Non-blocking accept. Return a positive connection id, 0 when no
     * connection is pending, or a negative value on accept error.
     */
    int (*accept_conn)(void *ctx);

    /*
     * Called once per admitted connection. Must prepare per-slot transport
     * and TLS state and make handshake_step()/http_step() usable for this
     * slot. Returning false is a setup failure; the scheduler then calls
     * slot_close(slot, conn_id, R6_CLOSE_SETUP_FAILED) so partial resources
     * are released in one place.
     */
    bool (*slot_setup)(void *ctx, unsigned slot, int conn_id);

    /* Called exactly once for every accepted conn_id, including setup failure. */
    void (*slot_close)(void *ctx, unsigned slot, int conn_id, r6_tls_close_reason_t reason);

    /* One non-blocking mbedTLS handshake step. */
    r6_tls_hs_result_t (*handshake_step)(void *ctx, unsigned slot);

    /* Optional: called once when a TLS_READY slot becomes the HTTP owner. */
    bool (*http_start)(void *ctx, unsigned slot);

    /*
     * One non-blocking HTTP step. The owner may call
     * r6_tls_sched_begin_upload(sched, slot, now_us) when it has parsed the
     * /Upload headers and needs the upload workspace reserved/evicted.
     */
    r6_tls_http_result_t (*http_step)(void *ctx, unsigned slot);

    /* Optional state-transition trace callback. */
    void (*on_event)(void *ctx, unsigned slot, int conn_id,
                     r6_tls_event_t event, uint64_t now_us);
} r6_tls_sched_ops_t;

typedef struct {
    r6_tls_slot_state_t state;
    int conn_id;
    uint64_t deadline_us;
} r6_tls_sched_slot_t;

typedef struct {
    r6_tls_sched_ops_t ops;
    r6_tls_sched_slot_t slots[R6_TLS_SCHED_SLOTS];
    int http_owner;
    bool upload_reserved;
    unsigned round_robin;
    uint64_t handshake_timeout_us;
    uint64_t ready_timeout_us;
    uint64_t state_changes;
} r6_tls_sched_t;

/*
 * Both timeouts must be non-zero. In R6 the handshake timeout is 8,000,000 us;
 * ready_timeout_us bounds how long a TLS_READY slot may wait for the single
 * HTTP engine, also initially 8,000,000 us.
 */
bool r6_tls_sched_init(r6_tls_sched_t *sched, const r6_tls_sched_ops_t *ops,
                       uint64_t handshake_timeout_us, uint64_t ready_timeout_us);

/*
 * One cooperative scheduling pass. Accepts at most one pending connection and
 * makes at most one handshake call and at most one HTTP step per slot.
 * Returns the number of state changes (ownership/state/reservation), not raw
 * callback invocations: 0 means the task should sleep until network activity
 * or the next deadline instead of busy-spinning.
 */
size_t r6_tls_sched_poll(r6_tls_sched_t *sched, uint64_t now_us);

/*
 * Minimal integration hook for a synchronous HTTP owner that is currently
 * waiting inside serve_http()/serve_upload() and cannot return to poll():
 * accept at most one pending connection and advance every other slot's
 * handshake/ready-timeout without re-entering the owner's http_step and
 * without granting HTTP ownership to another slot. Returns 0 and does
 * nothing unless `busy_slot` is the current HTTP_ACTIVE owner.
 *
 * A synchronous serve_http() wait loop should call this once per yielded
 * wait (then delay/sleep as before). The pure poll() path does not need it.
 */
size_t r6_tls_sched_pump_others(r6_tls_sched_t *sched, unsigned busy_slot, uint64_t now_us);

/*
 * Called by the current HTTP owner when /Upload headers have been parsed and
 * before the upload workspace is allocated. Evicts every passive slot and
 * blocks new admission until the owner closes. Returns false (and changes
 * nothing) unless `slot` is the current HTTP owner.
 */
bool r6_tls_sched_begin_upload(r6_tls_sched_t *sched, unsigned slot, uint64_t now_us);

/* Close all active slots with R6_CLOSE_SHUTDOWN and clear ownership/reservation. */
void r6_tls_sched_shutdown(r6_tls_sched_t *sched, uint64_t now_us);

r6_tls_slot_state_t r6_tls_sched_slot_state(const r6_tls_sched_t *sched, unsigned slot);
int r6_tls_sched_slot_conn(const r6_tls_sched_t *sched, unsigned slot);
int r6_tls_sched_http_owner(const r6_tls_sched_t *sched);
bool r6_tls_sched_upload_reserved(const r6_tls_sched_t *sched);
size_t r6_tls_sched_active_slots(const r6_tls_sched_t *sched);
