#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ESP32 Sender side of AirDrop (ESP32 -> iPhone): pure C builders for the
// binary plists and HTTP requests that mirror the wire format demonstrated by
// espDrop's attended ESP32-S3 -> iPhone runs (see
// docs/lab/2026-08-24-airdrop-ask.json and ...-airdrop-upload.json). This
// module does not perform I/O; it prepares bounded request bytes and drives a
// small state machine that the TLS client / AWDL sender task can execute.

// Maximum decoded UTF-8 file-name bytes (including the terminating NUL) kept
// by the Sender service. URL-encoded X-File-Name headers may be up to 3x this
// size because every non-ASCII byte can become "%XX".
#define AIRDROP_SENDER_FILE_NAME_BYTES 256U
#define AIRDROP_SENDER_ENCODED_NAME_BYTES (AIRDROP_SENDER_FILE_NAME_BYTES * 3U)

typedef enum {
    AIRDROP_SENDER_IDLE = 0,
    AIRDROP_SENDER_DISCOVERING,
    AIRDROP_SENDER_PEER_SELECTED,
    AIRDROP_SENDER_TLS_CONNECTED,
    AIRDROP_SENDER_DISCOVER_SENT,
    AIRDROP_SENDER_ASK_READY,
    AIRDROP_SENDER_ASK_SENT,
    AIRDROP_SENDER_ACCEPTED,
    AIRDROP_SENDER_UPLOADING,
    AIRDROP_SENDER_COMPLETE,
    AIRDROP_SENDER_FAILED,
} airdrop_sender_state_t;

typedef enum {
    AIRDROP_SENDER_EVENT_PEER_FOUND = 1,
    AIRDROP_SENDER_EVENT_TLS_READY,
    AIRDROP_SENDER_EVENT_DISCOVER_200,
    AIRDROP_SENDER_EVENT_ASK_SENT,
    AIRDROP_SENDER_EVENT_ASK_200,
    AIRDROP_SENDER_EVENT_ASK_ACCEPTED_BY_USER,
    AIRDROP_SENDER_EVENT_UPLOAD_200,
    AIRDROP_SENDER_EVENT_ERROR,
    AIRDROP_SENDER_EVENT_DECLINED,
} airdrop_sender_event_t;

typedef struct {
    char receiver_computer_name[64];
    char ids_session_id[128];
    char receiver_pseudonym[128];
    char receiver_push_token[256];
    bool has_receiver_pseudonym;
    bool has_receiver_push_token;
} airdrop_sender_ask_response_t;

// Formats random_bytes[16] as an upper-case RFC 4122 version-4 UUID in
// output[37]. Random bytes are not modified.
void airdrop_sender_format_transfer_id(char output[37], const uint8_t random_bytes[16]);

// Formats random_bytes[6] as 12 lower-case hex characters (ephemeral SenderID).
void airdrop_sender_format_sender_id(char output[13], const uint8_t random_bytes[6]);

// Sanitizes a UTF-8 file name for the Sender's plist/CPIO/JSON paths. Valid
// non-ASCII UTF-8 is preserved, ASCII path separators and shell/Windows
// reserved characters become '_', control characters and invalid UTF-8 bytes
// become '_', trailing dots are removed, and an empty result falls back to
// "airdrop-file.bin". Output is always NUL-terminated when capacity > 0.
void airdrop_sender_sanitize_file_name(const char *input, char *output, size_t capacity);

// Builds the empty binary plist body for POST /Discover (42 bytes).
size_t airdrop_sender_build_discover_body(uint8_t *output, size_t capacity);

// Builds the binary plist /Ask body matching espDrop's proven one-file shape:
// BundleID, ConvertMediaFormats, Files[{ConvertMediaFormats, FileBomPath,
// FileIsDirectory, FileName, FileSize, FileType}], SenderComputerName,
// SenderID, SenderModelName, TransferID{id}, TransferType{files:{}}.
// Returns 0 on invalid arguments or insufficient capacity.
size_t airdrop_sender_build_ask_body(uint8_t *output, size_t capacity,
                                     const char *file_name, const char *file_type,
                                     uint64_t file_size, const char *sender_computer_name,
                                     const char *sender_id, const char *transfer_id);

// Builds a bounded HTTP/1.1 request head. body_bytes is the Content-Length for
// /Discover and /Ask. Returns 0 when capacity is insufficient.
size_t airdrop_sender_build_discover_head(uint8_t *output, size_t capacity,
                                          const char *host, uint16_t port, size_t body_bytes);
size_t airdrop_sender_build_ask_head(uint8_t *output, size_t capacity,
                                     const char *host, uint16_t port, size_t body_bytes);

// Builds the /Upload head using the values returned by the accepted /Ask
// response (ReceiverPseudonym, ReceiverPushToken) and the same TransferID.
size_t airdrop_sender_build_upload_head(uint8_t *output, size_t capacity,
                                        size_t total_bytes, const char *sender_pseudonym,
                                        const char *sender_push_token, const char *transfer_id);

// Frames bytes as one HTTP/1.1 chunk (size in hex + CRLF + data + CRLF).
size_t airdrop_sender_frame_chunk(uint8_t *output, size_t capacity,
                                  const uint8_t *data, size_t data_bytes);
// Appends the terminating zero-length chunk ("0\r\n\r\n").
size_t airdrop_sender_append_final_chunk(uint8_t *output, size_t capacity);

// Wraps one payload in a stored dvzip block: u32 BE header with high bit set,
// then the payload. Used for the Sender's /Upload body (espDrop relay profile).
size_t airdrop_sender_wrap_dvzip_stored(uint8_t *output, size_t capacity,
                                        const uint8_t *payload, size_t payload_bytes);

// Builds a bounded ODC CPIO archive containing one regular file (plus the
// leading "." directory entry and TRAILER!!! required by Apple receivers).
// Returns 0 on invalid arguments or insufficient capacity.
size_t airdrop_sender_build_single_file_cpio(uint8_t *output, size_t capacity,
                                             const char *file_name, const uint8_t *data,
                                             size_t data_bytes);

// Builds one ODC CPIO entry header plus its NUL-terminated name. The file data
// (if any) follows separately, which lets the Sender stream a file from RAM
// without building a second full-size archive copy. Returns 0 on invalid
// arguments or insufficient capacity.
size_t airdrop_sender_build_cpio_header(uint8_t *output, size_t capacity, const char *name,
                                        unsigned mode, size_t data_bytes, unsigned inode);

// Parses an HTTP status line ("HTTP/1.1 200 OK...") and returns the status code,
// or 0 when no valid status line is present.
unsigned airdrop_sender_parse_http_status(const uint8_t *response, size_t length);

// Parses a binary-plist /Ask 200 response body (bplist00 dict) and extracts
// the string fields needed by the Sender: ReceiverComputerName, IDSSessionID,
// ReceiverPseudonym and ReceiverPushToken. Unknown keys and non-string values
// are ignored. Returns false for malformed/truncated plists.
bool airdrop_sender_parse_ask_response(const uint8_t *plist, size_t length,
                                       airdrop_sender_ask_response_t *out);

// Pure state transition. Returns the next state; unknown event/state
// combinations leave the state unchanged.
airdrop_sender_state_t airdrop_sender_advance(airdrop_sender_state_t state,
                                              airdrop_sender_event_t event);

const char *airdrop_sender_state_name(airdrop_sender_state_t state);
