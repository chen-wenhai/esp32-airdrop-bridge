#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Modern AirDrop /Upload payload compatibility: dvzip (framed zlib/stored
// blocks) wrapping an ODC CPIO archive (magic "070707"). Pure C; the default
// inflater uses ESP32-S3 ROM tinfl on the target and an injected implementation
// on the host. All outputs are caller-owned bounded buffers.

#define AIRDROP_UPLOAD_MAX_FILES 4
#define AIRDROP_UPLOAD_NAME_BYTES 64

typedef enum {
    AIRDROP_UPLOAD_OK = 0,
    AIRDROP_UPLOAD_ERR_TRUNCATED = -1,
    AIRDROP_UPLOAD_ERR_CORRUPT = -2,
    AIRDROP_UPLOAD_ERR_TOO_LARGE = -3,
    AIRDROP_UPLOAD_ERR_UNSUPPORTED = -4,
} airdrop_upload_result_t;

typedef struct {
    char name[AIRDROP_UPLOAD_NAME_BYTES];
    const uint8_t *data;
    size_t size;
} airdrop_upload_file_t;

// Inflate one zlib stream into out. Returns true on success and stores the
// number of produced bytes in *out_len. Must fail rather than truncate.
typedef bool (*airdrop_inflate_fn)(const uint8_t *in, size_t in_len,
                                   uint8_t *out, size_t out_cap, size_t *out_len);

// ESP_PLATFORM only: tinfl from ESP32-S3 ROM (zlib header + Adler-32 checked).
// Host tests pass their own inflate implementation (see tests/test_airdrop_upload.c).
bool airdrop_upload_inflate_default(const uint8_t *in, size_t in_len,
                                    uint8_t *out, size_t out_cap, size_t *out_len);

// Decodes dvzip: repeated [u32 big-endian header][payload]. High bit 0x80000000
// means a stored block (payload copied verbatim); otherwise the payload is one
// zlib stream inflated into out. Trailing partial headers are an error.
airdrop_upload_result_t airdrop_dvzip_decode(const uint8_t *in, size_t in_len,
                                             uint8_t *out, size_t out_cap,
                                             size_t *out_len,
                                             airdrop_inflate_fn inflate);

// Extracts regular files from an ODC CPIO archive. Directory entries (including
// the leading "." of Apple archives), "." / ".." and non-regular entries are
// skipped. Stops at the "TRAILER!!!" entry; a missing trailer is truncated.
airdrop_upload_result_t airdrop_cpio_extract(const uint8_t *cpio, size_t cpio_len,
                                             airdrop_upload_file_t *files,
                                             size_t max_files, size_t *file_count);

// Convenience: dispatch on Content-Type (application/x-dvzip or x-cpio; ignores
// parameters after ';' and case). For x-dvzip the inflated ODC CPIO is written
// to cpio_scratch; for x-cpio the body itself is parsed. Returned file data
// pointers reference cpio_scratch (x-dvzip) or body (x-cpio).
airdrop_upload_result_t airdrop_upload_decode(const char *content_type,
                                              const uint8_t *body, size_t body_len,
                                              uint8_t *cpio_scratch, size_t cpio_capacity,
                                              airdrop_upload_file_t *files, size_t max_files,
                                              size_t *file_count,
                                              airdrop_inflate_fn inflate);

const char *airdrop_upload_result_name(airdrop_upload_result_t result);
