#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Single-file bounded relay from an AirDrop /Upload producer to one HTTP
// consumer. This module is pure C and deliberately contains no locking or
// blocking; the ESP-IDF adapter (airdrop_forward.c) serializes operations and
// waits for progress. A ring full (write returns WOULD_BLOCK) is the sole
// backpressure signal: bytes are never dropped or accepted past declared size.

typedef enum {
    AIRDROP_RELAY_IDLE = 0,
    AIRDROP_RELAY_OPEN,
    AIRDROP_RELAY_STREAMING,
    AIRDROP_RELAY_DRAINING,
    AIRDROP_RELAY_COMPLETE,
    AIRDROP_RELAY_ABORTED,
} airdrop_relay_state_t;

typedef enum {
    AIRDROP_RELAY_OK = 0,
    AIRDROP_RELAY_WOULD_BLOCK,
    AIRDROP_RELAY_END,
    AIRDROP_RELAY_INVALID_ARGUMENT,
    AIRDROP_RELAY_INVALID_STATE,
    AIRDROP_RELAY_LENGTH_MISMATCH,
    AIRDROP_RELAY_TOO_LARGE,
    AIRDROP_RELAY_ERR_ABORTED,
} airdrop_relay_result_t;

typedef struct {
    char name[64];
    uint32_t size;
    airdrop_relay_state_t state;
    uint32_t generation;
    uint64_t received;
    uint64_t delivered;
    size_t buffered;
    bool meta_ready;
    bool producer_done;
} airdrop_relay_snapshot_t;

typedef struct {
    uint8_t *buffer;
    size_t capacity;
    size_t read_pos;
    size_t buffered;
    airdrop_relay_state_t state;
    uint32_t generation;
    char name[64];
    uint32_t declared_size;
    uint64_t received;
    uint64_t delivered;
    bool meta_ready;
    bool producer_done;
} airdrop_relay_t;

airdrop_relay_result_t airdrop_relay_init(airdrop_relay_t *relay, uint8_t *buffer,
                                         size_t capacity);

// Starts a fresh upload generation. Allowed only when IDLE, COMPLETE or
// ABORTED. A consumer for the new generation may wait for set_file().
airdrop_relay_result_t airdrop_relay_start_upload(airdrop_relay_t *relay);

// Publishes the single main file's metadata and enters STREAMING. May be
// called once per upload generation. declared_size == 0 is valid: the file
// has metadata but no payload, finish() completes it immediately and read()
// returns END so the HTTP consumer can still save a zero-byte file.
airdrop_relay_result_t airdrop_relay_set_file(airdrop_relay_t *relay, const char *name,
                                             uint32_t declared_size);

// Copies at most min(length, free space) bytes. Never accepts bytes beyond the
// declared file size and never overwrites unread data.
airdrop_relay_result_t airdrop_relay_write(airdrop_relay_t *relay, const uint8_t *data,
                                          size_t length, size_t *written);

// Copies at most capacity bytes. Returns WOULD_BLOCK while STREAMING with no
// buffered bytes, END once all declared bytes were delivered, or ABORTED.
airdrop_relay_result_t airdrop_relay_read(airdrop_relay_t *relay, uint8_t *data,
                                         size_t capacity, size_t *read);

// Confirms that exactly declared_size bytes were written. The consumer may
// continue draining; the relay becomes COMPLETE when the last byte is read.
airdrop_relay_result_t airdrop_relay_finish(airdrop_relay_t *relay);

// Terminal error/cancel: discards buffered bytes and rejects further reads and
// writes. IDLE and already COMPLETE relays are left unchanged.
airdrop_relay_result_t airdrop_relay_abort(airdrop_relay_t *relay);

void airdrop_relay_snapshot(const airdrop_relay_t *relay,
                            airdrop_relay_snapshot_t *snapshot);

const char *airdrop_relay_state_name(airdrop_relay_state_t state);
