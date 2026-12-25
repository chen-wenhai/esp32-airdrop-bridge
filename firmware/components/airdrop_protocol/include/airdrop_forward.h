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
// True when the complete dvzip/CPIO archive has been decoded and delivered to
// the relay up to the declared main-file size, even if the client has not yet
// sent the HTTP chunked zero-length terminator.
bool airdrop_forward_upload_semantic_complete(void);
// Marks the session complete for the HTTP consumer. Call only after the
// AirDrop 200 response was successfully submitted.
bool airdrop_forward_upload_complete(void);
void airdrop_forward_upload_abort(void);
// Rejects an upload that is waiting for the Windows user to confirm it
// (metadata ready, no HTTP consumer attached yet). The TLS producer wakes up
// and unwinds through its normal failure path. Returns true if a pending
// upload was actually aborted.
bool airdrop_forward_decline_pending(void);

// Consumer side (one USB HTTP handler at a time).
// Waits for the next upload's file metadata, attaching the bounded relay.
// socket_fd is only polled for peer closure while waiting (armed auto-receive
// downloads stay pending indefinitely; a closed tab or cancelled download must
// release the consumer promptly so the outgoing Sender can start).
bool airdrop_forward_http_open(int socket_fd, airdrop_forward_file_info_t *info);
airdrop_forward_read_result_t airdrop_forward_http_read(uint8_t *data, size_t capacity,
                                                        size_t *read);
// completed=false cancels an in-flight upload (client disconnected/aborted).
void airdrop_forward_http_close(bool completed);

// "enabled":true for the live-forward provider. Returns false if the forward
// adapter has not been initialized.
bool airdrop_forward_status_json(char *out, size_t capacity);

// True while an upload or a waiting HTTP consumer owns the live relay. The
// duplex Sender refuses to start a new outgoing transfer during this window.
bool airdrop_forward_busy(void);
