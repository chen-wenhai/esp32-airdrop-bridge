#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Incremental HTTP/1.1 Transfer-Encoding: chunked decoder. Arbitrary input
// slices are accepted; decoded body bytes are delivered directly to emit()
// without a body-sized intermediate buffer. If emit() returns false (for
// example because the bounded relay was cancelled), decoding stops in ERROR.

typedef bool (*airdrop_chunk_emit_fn)(void *context, const uint8_t *data, size_t length);

typedef struct {
    uint8_t phase;
    uint8_t line[40];
    uint8_t line_length;
    uint64_t remaining;
    uint8_t crlf_position;
} airdrop_chunk_stream_t;

void airdrop_chunk_stream_init(airdrop_chunk_stream_t *stream);
bool airdrop_chunk_stream_feed(airdrop_chunk_stream_t *stream, const uint8_t *data,
                               size_t length, airdrop_chunk_emit_fn emit, void *context);
bool airdrop_chunk_stream_done(const airdrop_chunk_stream_t *stream);
const char *airdrop_chunk_stream_error(const airdrop_chunk_stream_t *stream);
