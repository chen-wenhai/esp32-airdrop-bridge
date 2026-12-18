#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    AIRDROP_CHUNK_INVALID = -1,
    AIRDROP_CHUNK_INCOMPLETE = 0,
    AIRDROP_CHUNK_COMPLETE = 1,
} airdrop_chunk_result_t;

// Returns true when the HTTP headers contain a Transfer-Encoding line whose
// comma-separated value list includes the case-insensitive token "chunked".
bool airdrop_has_chunked_transfer_encoding(const uint8_t *headers, size_t header_bytes);

// Decodes an HTTP/1.1 chunked request body into output. The caller may pass a
// growing prefix of the wire bytes on every call. COMPLETE is returned only
// after the terminating zero-length chunk (and optional trailers) is present.
// INVALID is returned for malformed input, an overflowing chunk size, or a
// decoded body larger than output_capacity. decoded_length is written only on
// COMPLETE; output may contain partial decoded bytes after INCOMPLETE or INVALID.
airdrop_chunk_result_t airdrop_chunked_decode(const uint8_t *wire, size_t wire_length,
                                               uint8_t *output, size_t output_capacity,
                                               size_t *decoded_length);
