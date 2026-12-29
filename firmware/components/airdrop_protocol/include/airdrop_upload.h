#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Modern AirDrop /Upload payload compatibility: dvzip (framed zlib/stored
// blocks) wrapping an ODC CPIO archive (magic "070707"). Pure C; the default
// inflater uses ESP32-S3 ROM tinfl on the target and an injected implementation
// on the host. All outputs are caller-owned bounded buffers.

#define AIRDROP_UPLOAD_MAX_FILES 8
#define AIRDROP_UPLOAD_NAME_BYTES 64

typedef enum {
    AIRDROP_UPLOAD_OK = 0,
    AIRDROP_UPLOAD_ERR_TRUNCATED = -1,
    AIRDROP_UPLOAD_ERR_CORRUPT = -2,
    AIRDROP_UPLOAD_ERR_TOO_LARGE = -3,
    AIRDROP_UPLOAD_ERR_UNSUPPORTED = -4,
    AIRDROP_UPLOAD_ERR_SINK = -5,
    AIRDROP_UPLOAD_ERR_ALLOC = -6,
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

#if defined(ESP_PLATFORM) && CONFIG_BRIDGE_AIRDROP_UPLOAD_TINFL_LOWLEVEL
// E14d diagnostic probe only; does not replace airdrop_upload_decode().
airdrop_upload_result_t airdrop_upload_diagnose_tinfl(
    const uint8_t *body, size_t body_len, uint8_t *out, size_t out_cap);
#endif

const char *airdrop_upload_result_name(airdrop_upload_result_t result);

// E15 bounded incremental ODC CPIO parser. Unlike airdrop_cpio_extract(), it
// never requires the complete archive in one buffer. Header, name and regular
// file payload may span arbitrary feed() boundaries; regular-file data is
// delivered to the sink in bounded slices and never retained in full.
// Called only for regular-file payload. name/size identify the current file
// (for example "./s3-bridge-demo.bin" and 65536); data may span many calls.
typedef bool (*airdrop_upload_sink_fn)(void *context, const char *name,
                                       size_t declared_size,
                                       const uint8_t *data, size_t len);
// Optional per-entry lifecycle callbacks for incremental CPIO. begin() fires
// once when a regular file's header/name is accepted (before any payload);
// end() fires once after its last payload byte, or immediately for a zero-byte
// file. They allow a consumer to publish per-file metadata and release the
// bounded relay before the next entry begins. Returning false aborts parsing
// with AIRDROP_UPLOAD_ERR_SINK. AppleDouble/ordinary entries all receive the
// callbacks; the consumer decides which to forward.
typedef bool (*airdrop_cpio_entry_fn)(void *context, const char *name,
                                      size_t declared_size);

// Validates an ODC CPIO regular-file name as a safe relative path (optional
// single leading "./", no empty/"."/".." segments, no backslash or embedded
// NUL, bound by AIRDROP_UPLOAD_NAME_BYTES) and returns a pointer to the final
// path component within name, or NULL when unsafe. This lets iPhone multi-file
// wrapper directories (for example "./NSIRD_.../IMG_0001.JPG") be flattened to
// their basename for Windows delivery without accepting traversal paths.
const char *airdrop_upload_safe_basename(const char *name);

typedef struct {
    char name[AIRDROP_UPLOAD_NAME_BYTES];
    size_t size;
} airdrop_upload_stream_file_t;

typedef struct {
    // Implementation state; initialize only with airdrop_cpio_stream_init().
    uint8_t header[76];
    size_t header_used;
    uint8_t name[AIRDROP_UPLOAD_NAME_BYTES];
    size_t name_used;
    size_t name_remaining;
    uint32_t namesize;
    uint32_t filesize;
    uint32_t mode;
    size_t data_remaining;
    size_t position;
    size_t total_output;
    size_t max_output;
    size_t file_count;
    size_t max_files;
    airdrop_upload_stream_file_t files[AIRDROP_UPLOAD_MAX_FILES];
    airdrop_upload_sink_fn sink;
    void *sink_context;
    airdrop_cpio_entry_fn entry_begin;
    airdrop_cpio_entry_fn entry_end;
    void *entry_context;
    uint8_t phase;
    bool regular;
    bool trailer;
    bool entry_open;
} airdrop_cpio_stream_t;

void airdrop_cpio_stream_init(airdrop_cpio_stream_t *stream,
                              airdrop_upload_sink_fn sink, void *sink_context,
                              size_t max_output_bytes);
void airdrop_cpio_stream_set_entry_callbacks(airdrop_cpio_stream_t *stream,
                                            airdrop_cpio_entry_fn begin,
                                            airdrop_cpio_entry_fn end,
                                            void *entry_context);
airdrop_upload_result_t airdrop_cpio_stream_feed(airdrop_cpio_stream_t *stream,
                                                 const uint8_t *data, size_t length);
airdrop_upload_result_t airdrop_cpio_stream_finish(const airdrop_cpio_stream_t *stream);

#if defined(ESP_PLATFORM)
// E15 streaming target path: incrementally inflate x-dvzip blocks with the
// low-level ESP-ROM tinfl ring API and feed decoded bytes directly into an
// initialized incremental ODC CPIO stream. dict must point to a 4-byte aligned
// 32768-byte dictionary/ring buffer. No full CPIO or file copy is retained.
airdrop_upload_result_t airdrop_dvzip_stream_to_cpio(
    const uint8_t *body, size_t body_len, uint8_t *dict, size_t dict_size,
    airdrop_cpio_stream_t *cpio);
#endif
