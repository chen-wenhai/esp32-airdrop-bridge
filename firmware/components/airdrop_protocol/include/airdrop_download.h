#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Pure C helpers for the E16 download path: persist a small verified-file
// record next to the raw storage slot, then stream the file in bounded chunks.
// No ESP-IDF or heap dependency; the target supplies flash read/emit callbacks.

#define AIRDROP_FILE_NAME_BYTES 64
#define AIRDROP_FILE_SHA256_BYTES 32
#define AIRDROP_FILE_META_RECORD_BYTES 128
#define AIRDROP_FILE_META_VERSION 1U

typedef enum {
    AIRDROP_FILE_OK = 0,
    AIRDROP_FILE_ERR_ARGUMENT = -1,
    AIRDROP_FILE_ERR_FORMAT = -2,
    AIRDROP_FILE_ERR_CRC = -3,
    AIRDROP_FILE_ERR_SIZE = -4,
    AIRDROP_FILE_ERR_READ = -5,
    AIRDROP_FILE_ERR_SINK = -6,
} airdrop_file_result_t;

typedef struct {
    char name[AIRDROP_FILE_NAME_BYTES];
    uint32_t size;
    uint8_t sha256[AIRDROP_FILE_SHA256_BYTES];
} airdrop_file_meta_t;

// Serializes a verified main file into a fixed 128-byte, little-endian record
// protected by CRC-32. The name must be a non-empty safe basename (no '/' or
// '\\') that fits with its NUL terminator; size must be non-zero.
airdrop_file_result_t airdrop_file_meta_encode(
    const airdrop_file_meta_t *meta,
    uint8_t record[AIRDROP_FILE_META_RECORD_BYTES]);

// Validates magic, version, CRC and bounds, then copies the metadata out.
// Returns AIRDROP_FILE_ERR_CRC for a checksum mismatch and
// AIRDROP_FILE_ERR_FORMAT for any other malformed/blank record.
airdrop_file_result_t airdrop_file_meta_decode(
    const uint8_t *record, size_t record_bytes, airdrop_file_meta_t *meta);

typedef bool (*airdrop_file_read_fn)(void *context, uint32_t offset,
                                     uint8_t *out, size_t length);
typedef bool (*airdrop_file_chunk_fn)(void *context, const uint8_t *data,
                                      size_t length);

// Streams exactly meta->size bytes in scratch_size-bounded chunks. The caller
// owns all buffers; this function never allocates or reads past meta->size.
airdrop_file_result_t airdrop_file_stream(
    const airdrop_file_meta_t *meta,
    uint8_t *scratch, size_t scratch_size,
    airdrop_file_read_fn read, void *read_context,
    airdrop_file_chunk_fn emit, void *emit_context);

const char *airdrop_file_result_name(airdrop_file_result_t result);
