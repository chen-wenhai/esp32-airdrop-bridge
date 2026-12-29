#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "airdrop_sender.h"

// Sender session driver over an abstract byte-stream transport (TLS on the
// target, a scripted mock in host tests). It performs the espDrop-proven
// ESP-to-iPhone flow on one accepted sender connection:
//   POST /Ask (first request on a fresh sender TLS connection)
//   -> wait for HTTP 200 with chunked binary plist (ReceiverPseudonym,
//      ReceiverPushToken, ...)
//   -> POST /Upload with the same TransferID, stored dvzip body, chunked.
// It does not open sockets, run TLS or drive AWDL; the caller provides a
// connected transport.

typedef bool (*airdrop_sender_cancel_fn)(void *context);

typedef struct {
    void *context;
    // Returns true when all bytes were written to the transport.
    bool (*send)(void *context, const uint8_t *data, size_t length);
    // Returns >0 bytes read, 0 on EOF/peer close, AIRDROP_SENDER_RECV_TIMEOUT
    // on a read timeout, or AIRDROP_SENDER_RECV_ERROR on a fatal transport
    // error. The distinct timeout/error values let the Sender report a
    // receiver RST/EOF as connection_lost instead of accept_timeout.
    int (*recv)(void *context, uint8_t *data, size_t length);
    // Optional cooperative cancellation callback. When it returns true the
    // session stops sending/receiving at the next slice/wait boundary and
    // reports AIRDROP_SENDER_FAILURE_CANCELLED. It must not block.
    airdrop_sender_cancel_fn cancelled;
} airdrop_sender_transport_t;

#define AIRDROP_SENDER_RECV_TIMEOUT (-1)
#define AIRDROP_SENDER_RECV_ERROR (-2)
#define AIRDROP_SENDER_RECV_CANCELLED (-3)

typedef struct {
    const char *host;  // Host header value, e.g. "[fe80::1]" or "uuid.local"
    uint16_t port;
    const char *sender_computer_name;
    const char *file_name;
    const char *file_type;
    uint64_t file_size;
    const uint8_t *payload;  // ODC CPIO archive bytes for the Upload body
    size_t payload_bytes;
    uint8_t random_transfer[16];
    uint8_t random_sender[6];
} airdrop_sender_job_t;

typedef enum {
    AIRDROP_SENDER_FAILURE_NONE = 0,
    AIRDROP_SENDER_FAILURE_ASK_TIMEOUT,
    AIRDROP_SENDER_FAILURE_ASK_CLOSED,
    AIRDROP_SENDER_FAILURE_ASK_ERROR,
    AIRDROP_SENDER_FAILURE_UPLOAD_TIMEOUT,
    AIRDROP_SENDER_FAILURE_UPLOAD_CLOSED,
    AIRDROP_SENDER_FAILURE_UPLOAD_ERROR,
    AIRDROP_SENDER_FAILURE_RESPONSE_INVALID,
    AIRDROP_SENDER_FAILURE_SEND_FAILED,
    AIRDROP_SENDER_FAILURE_PROGRESS_CANCELLED,
    AIRDROP_SENDER_FAILURE_CANCELLED,
} airdrop_sender_failure_t;

typedef struct {
    char transfer_id[37];
    char sender_id[13];
    unsigned ask_status;
    unsigned upload_status;
    // True once the terminating zero chunk of /Upload was handed to the
    // transport. If the response is then lost, the receiver may or may not
    // have accepted the file; callers must treat that as an uncertain result
    // instead of blindly resending the whole upload.
    bool upload_complete_sent;
    airdrop_sender_failure_t failure;
    airdrop_sender_ask_response_t ask_response;
} airdrop_sender_result_t;

typedef enum {
    AIRDROP_SENDER_PROGRESS_ASK_WAIT = 1,
    AIRDROP_SENDER_PROGRESS_UPLOAD_BEGIN,
    AIRDROP_SENDER_PROGRESS_UPLOAD_BYTES,
} airdrop_sender_progress_event_t;

typedef enum {
    AIRDROP_SENDER_OUTCOME_COMPLETE = 0,
    AIRDROP_SENDER_OUTCOME_FAILED,
    AIRDROP_SENDER_OUTCOME_REJECTED,
    AIRDROP_SENDER_OUTCOME_CANCELLED,
    AIRDROP_SENDER_OUTCOME_UNCERTAIN,
} airdrop_sender_outcome_status_t;

typedef struct {
    airdrop_sender_outcome_status_t status;
    const char *error;
} airdrop_sender_outcome_t;

// Reports sender progress to the UI adapter. done/total count original file
// bytes only. Returning false requests cancellation.
typedef bool (*airdrop_sender_progress_fn)(void *context,
                                           airdrop_sender_progress_event_t event,
                                           uint64_t done, uint64_t total);

// Runs Ask -> Upload on transport. Returns true only when Ask returned 200
// with usable ReceiverPseudonym/ReceiverPushToken and Upload returned 200.
// result (optional) is filled with statuses, identifiers and Ask fields.
bool airdrop_sender_session_ask_upload(const airdrop_sender_transport_t *transport,
                                       const airdrop_sender_job_t *job,
                                       airdrop_sender_result_t *result);

// Same Ask -> Upload exchange, but streams one CPIO file entry directly from
// file_data in bounded HTTP chunks instead of requiring one contiguous CPIO
// copy in job->payload. job->payload is ignored. progress is optional.
bool airdrop_sender_session_ask_upload_file(const airdrop_sender_transport_t *transport,
                                            const airdrop_sender_job_t *job,
                                            const uint8_t *file_data, size_t file_bytes,
                                            airdrop_sender_progress_fn progress,
                                            void *progress_context,
                                            airdrop_sender_result_t *result);

// Optional Discover probe on a separate transport/connection. Sends
// POST /Discover with the 42-byte empty binary plist and checks for HTTP 200.
bool airdrop_sender_session_discover(const airdrop_sender_transport_t *transport,
                                     const char *host, uint16_t port,
                                     unsigned *http_status);

// Pure classification of a finished/aborted Ask->Upload attempt for service
// layers and UI error codes. In particular:
//   - cancel flag / cancelled failure => CANCELLED;
//   - Ask HTTP status != 200 => REJECTED ("ask_rejected");
//   - Upload terminating chunk sent (upload_complete_sent) but response lost
//     with no HTTP status => UNCERTAIN ("upload_uncertain"), never an automatic
//     whole-file resend;
//   - other failures keep the existing timeout/connection/upload error codes.
airdrop_sender_outcome_t airdrop_sender_classify_outcome(
    bool ok, bool cancel_requested, bool was_waiting_accept,
    const airdrop_sender_result_t *result);
