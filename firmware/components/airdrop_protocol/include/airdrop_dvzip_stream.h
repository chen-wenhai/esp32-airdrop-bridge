#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "airdrop_upload.h"

// Incremental x-dvzip decoder. Feed arbitrary encoded input slices as they
// arrive from HTTP/TLS; decoded bytes go straight into the bounded incremental
// ODC CPIO parser. No compressed block or decoded CPIO archive is retained in
// full. On ESP_PLATFORM zlib blocks use the ROM tinfl streaming API; the host
// build deliberately handles only stored blocks and reports compressed blocks
// as unsupported (full-buffer host inflate tests remain in test_airdrop_upload).

typedef struct {
    airdrop_cpio_stream_t *cpio;
    uint8_t *dict;
    size_t dict_size;
    size_t dict_offset;
    uint8_t header[4];
    size_t header_used;
    uint64_t block_remaining;
    uint8_t phase;
    int8_t error;
    bool stored;
    bool saw_block;
    bool inflate_pending;
    void *inflator_state;
} airdrop_dvzip_stream_t;

airdrop_upload_result_t airdrop_dvzip_stream_init(
    airdrop_dvzip_stream_t *stream, airdrop_cpio_stream_t *cpio,
    uint8_t *dict, size_t dict_size);

airdrop_upload_result_t airdrop_dvzip_stream_feed(
    airdrop_dvzip_stream_t *stream, const uint8_t *data, size_t length);

airdrop_upload_result_t airdrop_dvzip_stream_finish(
    const airdrop_dvzip_stream_t *stream);
// True once the dvzip stream is at a clean block boundary/terminator and the
// CPIO trailer was parsed successfully. Lets the AirDrop receiver finish when
// the complete archive is already decoded even if the client withholds the
// optional HTTP chunked zero-length terminator.
bool airdrop_dvzip_stream_complete(const airdrop_dvzip_stream_t *stream);

// Releases any platform inflater allocation. The CPIO parser and dict remain
// caller-owned and are not freed.
void airdrop_dvzip_stream_deinit(airdrop_dvzip_stream_t *stream);
