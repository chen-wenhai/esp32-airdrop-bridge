#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Per-upload file metadata and independent confirmation/completion state for
// the multi-file live relay. Pure C (no ESP-IDF dependencies) and not
// thread-safe: airdrop_forward.c protects the table with its relay mutex.
// Entries are sequential through the single 32 KiB relay, but each file keeps
// its own id, metadata, state and byte counters for the HTTP status page.

#define AIRDROP_FORWARD_MAX_FILES 8U
#define AIRDROP_FORWARD_FILE_NAME_BYTES 64U

typedef enum {
    AIRDROP_FORWARD_FILE_AWAITING = 0,
    AIRDROP_FORWARD_FILE_RECEIVING,
    AIRDROP_FORWARD_FILE_COMPLETE,
    AIRDROP_FORWARD_FILE_DECLINED,
    AIRDROP_FORWARD_FILE_ABORTED,
} airdrop_forward_file_state_t;

typedef struct {
    uint32_t id;
    uint16_t index;
    char name[AIRDROP_FORWARD_FILE_NAME_BYTES];
    uint32_t size;
    airdrop_forward_file_state_t state;
    uint64_t received;
    uint64_t delivered;
} airdrop_forward_file_t;

typedef struct {
    airdrop_forward_file_t files[AIRDROP_FORWARD_MAX_FILES];
    size_t count;
    uint32_t next_id;
} airdrop_forward_file_table_t;

// Initializes an empty table; the first assigned file id is 1.
void airdrop_forward_file_table_init(airdrop_forward_file_table_t *table);

// Starts a new upload/archive and clears per-upload entries. The monotonic
// file id sequence is retained across uploads so stale download URLs can
// never match a later file.
void airdrop_forward_file_table_reset_upload(airdrop_forward_file_table_t *table);

// Registers one main-file entry in AWAITING state. AppleDouble ._* sidecars
// are filtered by the caller and never reach this table. Duplicate names are
// allowed and distinguished by file id/index. Returns the new entry or NULL.
airdrop_forward_file_t *airdrop_forward_file_table_add(
    airdrop_forward_file_table_t *table, const char *name, uint32_t size);

airdrop_forward_file_t *airdrop_forward_file_table_find_by_id(
    airdrop_forward_file_table_t *table, uint32_t id);
airdrop_forward_file_t *airdrop_forward_file_table_find_by_index(
    airdrop_forward_file_table_t *table, size_t index);
// First entry in AWAITING state, or NULL.
airdrop_forward_file_t *airdrop_forward_file_table_find_awaiting(
    airdrop_forward_file_table_t *table);
// First entry in RECEIVING state, or NULL.
airdrop_forward_file_t *airdrop_forward_file_table_find_receiving(
    airdrop_forward_file_table_t *table);

// AWAITING -> RECEIVING when the HTTP consumer attaches for this file.
bool airdrop_forward_file_table_begin_receiving(airdrop_forward_file_table_t *table,
                                                uint32_t id);
// Adds bytes fed into the relay. Only valid while RECEIVING; bytes must not
// exceed the declared file size.
bool airdrop_forward_file_table_add_received(airdrop_forward_file_table_t *table,
                                             uint32_t id, size_t bytes);
// Adds bytes read by the HTTP consumer. Only valid while RECEIVING; delivered
// must never exceed received.
bool airdrop_forward_file_table_add_delivered(airdrop_forward_file_table_t *table,
                                              uint32_t id, size_t bytes);
// RECEIVING -> COMPLETE, only after all declared bytes were both received and
// delivered. Zero-byte files complete when both counters are zero.
bool airdrop_forward_file_table_complete(airdrop_forward_file_table_t *table, uint32_t id);
// AWAITING/RECEIVING -> DECLINED only from AWAITING (the user refused before
// any download consumer attached).
bool airdrop_forward_file_table_decline(airdrop_forward_file_table_t *table,
                                        uint32_t id);
// AWAITING/RECEIVING -> ABORTED (transfer failure/cancel).
bool airdrop_forward_file_table_abort(airdrop_forward_file_table_t *table, uint32_t id);
// Marks every AWAITING/RECEIVING entry ABORTED; terminal COMPLETE and DECLINED
// entries are preserved. Returns the number of newly aborted entries.
size_t airdrop_forward_file_table_abort_incomplete(
    airdrop_forward_file_table_t *table);

const char *airdrop_forward_file_state_name(airdrop_forward_file_state_t state);
