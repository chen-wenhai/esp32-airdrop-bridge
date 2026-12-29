#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "airdrop_upload.h"

typedef enum {
    AIRDROP_FORWARD_OK = 0,
    AIRDROP_FORWARD_ERROR = -1,
    AIRDROP_FORWARD_BUSY = -2,
} airdrop_forward_result_t;

typedef enum {
    AIRDROP_FORWARD_READ_DATA = 1,
    AIRDROP_FORWARD_READ_END = 0,
    AIRDROP_FORWARD_READ_ERROR = -1,
    AIRDROP_FORWARD_READ_WOULD_BLOCK = -2,
} airdrop_forward_read_result_t;

typedef struct {
    uint32_t id;
    uint16_t index;
    char name[64];
    uint32_t size;
} airdrop_forward_file_info_t;

// Allocates the fixed ring/dictionary workspace and synchronization objects.
// Safe to call repeatedly; no per-file-sized buffer is ever allocated.
bool airdrop_forward_init(void);

// Producer side (AirDrop TLS listener task).
airdrop_forward_result_t airdrop_forward_upload_begin(void);
airdrop_upload_result_t airdrop_forward_upload_feed(const uint8_t *data, size_t length);
airdrop_upload_result_t airdrop_forward_upload_seal(void);
// True when the HTTP consumer disconnected/cancelled the active upload.
// The TLS read loop polls this during idle/WANT_READ waits so cancellation is
// noticed promptly even when no further AirDrop bytes are arriving.
bool airdrop_forward_upload_cancelled(void);
// True when the complete dvzip/CPIO archive has been decoded and every main
// file was confirmed, delivered and completed, even if the client has not yet
// sent the HTTP chunked zero-length terminator.
bool airdrop_forward_upload_semantic_complete(void);
// Marks the session complete for the HTTP consumer. Call only after the
// AirDrop 200 response was successfully submitted.
bool airdrop_forward_upload_complete(void);
void airdrop_forward_upload_abort(void);
// Rejects the current upload that is waiting for the Windows user to confirm
// the current file (metadata ready, no HTTP consumer attached yet). The TLS
// producer wakes up and unwinds through its normal failure path. Returns true
// if a pending confirmation was actually declined.
bool airdrop_forward_decline_pending(void);

// Consumer side (one USB HTTP handler at a time). Each archive file is
// consumed through its own sequential download identified by file id.
// file_id == 0 attaches to the earliest AWAITING file of the active upload
// (legacy single-file compatibility); a non-zero id attaches only to that
// exact file and fails if it is not awaiting. Returns false when no matching
// file is awaiting or another consumer is already attached. The 32 KiB relay
// remains fixed; the producer is parked on the current file until each
// consumer completes its download.
bool airdrop_forward_http_open(int socket_fd, uint32_t file_id,
                               airdrop_forward_file_info_t *info);
airdrop_forward_read_result_t airdrop_forward_http_read(uint8_t *data, size_t capacity,
                                                        size_t *read);
// completed=false cancels the current file/upload (client disconnected/aborted).
// completed=true advances the file to COMPLETE only after all declared bytes
// were received, delivered and the relay finished; the producer then proceeds
// to the next archive entry.
void airdrop_forward_http_close(bool completed);

// "enabled":true for the live-forward provider. Returns false if the forward
// adapter has not been initialized or the JSON does not fit the caller buffer.
// Includes top-level fields for the current/last file plus a bounded "files"
// array carrying independent metadata/state/byte counters for every file.
bool airdrop_forward_status_json(char *out, size_t capacity);

// True while an upload or a waiting HTTP consumer owns the live relay. The
// duplex Sender refuses to start a new outgoing transfer during this window.
bool airdrop_forward_busy(void);
