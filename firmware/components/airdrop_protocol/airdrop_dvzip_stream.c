#include "airdrop_dvzip_stream.h"

#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "miniz.h"
#endif

enum {
    DVZIP_STREAM_HEADER = 0,
    DVZIP_STREAM_STORED,
    DVZIP_STREAM_ZLIB,
    DVZIP_STREAM_DONE,
    DVZIP_STREAM_ERROR,
};

static uint32_t stream_read_be32(const uint8_t *data)
{
    return ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) |
           ((uint32_t)data[2] << 8) | (uint32_t)data[3];
}

static airdrop_upload_result_t stream_fail(airdrop_dvzip_stream_t *stream,
                                           airdrop_upload_result_t result)
{
    stream->phase = DVZIP_STREAM_ERROR;
    stream->error = (int8_t)result;
    return result;
}

airdrop_upload_result_t airdrop_dvzip_stream_init(
    airdrop_dvzip_stream_t *stream, airdrop_cpio_stream_t *cpio,
    uint8_t *dict, size_t dict_size)
{
    if (stream == NULL || cpio == NULL || dict == NULL ||
        dict_size < 32768U || (dict_size & (dict_size - 1U)) != 0 ||
        ((uintptr_t)dict & 3U) != 0) {
        return AIRDROP_UPLOAD_ERR_CORRUPT;
    }
    memset(stream, 0, sizeof(*stream));
    stream->cpio = cpio;
    stream->dict = dict;
    stream->dict_size = dict_size;
    stream->phase = DVZIP_STREAM_HEADER;
    return AIRDROP_UPLOAD_OK;
}

void airdrop_dvzip_stream_deinit(airdrop_dvzip_stream_t *stream)
{
    if (stream == NULL) {
        return;
    }
#ifdef ESP_PLATFORM
    free(stream->inflator_state);
#endif
    stream->inflator_state = NULL;
}

static airdrop_upload_result_t stream_feed_stored(
    airdrop_dvzip_stream_t *stream, const uint8_t *data, size_t *position,
    size_t length)
{
    size_t available = length - *position;
    if ((uint64_t)available > stream->block_remaining) {
        available = (size_t)stream->block_remaining;
    }
    if (available != 0) {
        const airdrop_upload_result_t result =
            airdrop_cpio_stream_feed(stream->cpio, data + *position, available);
        if (result != AIRDROP_UPLOAD_OK) {
            return stream_fail(stream, result);
        }
        *position += available;
        stream->block_remaining -= available;
    }
    if (stream->block_remaining == 0) {
        stream->phase = DVZIP_STREAM_HEADER;
        stream->header_used = 0;
    }
    return AIRDROP_UPLOAD_OK;
}

#ifdef ESP_PLATFORM
static airdrop_upload_result_t stream_feed_zlib(
    airdrop_dvzip_stream_t *stream, const uint8_t *data, size_t *position,
    size_t length)
{
    tinfl_decompressor *inflator = (tinfl_decompressor *)stream->inflator_state;
    for (;;) {
        if (stream->phase != DVZIP_STREAM_ZLIB) {
            break;
        }
        const bool have_input = *position < length && stream->block_remaining != 0;
        if (!have_input && !stream->inflate_pending) {
            break;
        }
        const size_t available = have_input ? length - *position : 0;
        const size_t supplied = have_input
                                    ? ((uint64_t)available < stream->block_remaining
                                           ? available : (size_t)stream->block_remaining)
                                    : 0;
        const bool at_block_end = !have_input ||
                                  (uint64_t)supplied == stream->block_remaining;
        size_t input_consumed = supplied;
        const size_t output_space = stream->dict_size - stream->dict_offset;
        size_t output_produced = output_space;
        mz_uint32 flags = TINFL_FLAG_PARSE_ZLIB_HEADER;
        if (!at_block_end) {
            flags |= TINFL_FLAG_HAS_MORE_INPUT;
        }
        const tinfl_status status = tinfl_decompress(
            inflator, data + *position, &input_consumed, stream->dict,
            stream->dict + stream->dict_offset, &output_produced, flags);
        *position += input_consumed;
        stream->block_remaining -= input_consumed;
        if (output_produced != 0) {
            const airdrop_upload_result_t result = airdrop_cpio_stream_feed(
                stream->cpio, stream->dict + stream->dict_offset, output_produced);
            if (result != AIRDROP_UPLOAD_OK) {
                return stream_fail(stream, result);
            }
            stream->dict_offset =
                (stream->dict_offset + output_produced) & (stream->dict_size - 1U);
        }
        if (status == TINFL_STATUS_DONE) {
            if (stream->block_remaining != 0) {
                return stream_fail(stream, AIRDROP_UPLOAD_ERR_CORRUPT);
            }
            stream->inflate_pending = false;
            stream->phase = DVZIP_STREAM_HEADER;
            stream->header_used = 0;
            stream->dict_offset = 0;
            break;
        }
        if (status == TINFL_STATUS_HAS_MORE_OUTPUT) {
            if (input_consumed == 0 && output_produced == 0) {
                return stream_fail(stream, AIRDROP_UPLOAD_ERR_CORRUPT);
            }
            stream->inflate_pending = true;
            continue;
        }
        if (status == TINFL_STATUS_NEEDS_MORE_INPUT) {
            stream->inflate_pending = false;
            if (stream->block_remaining == 0) {
                return stream_fail(stream, AIRDROP_UPLOAD_ERR_TRUNCATED);
            }
            if (input_consumed == 0 && output_produced == 0) {
                // A very short TLS slice may not contain enough bits for even
                // one zlib symbol. If the whole slice was consumed (zero), we
                // simply need the caller's next slice; otherwise no progress
                // would spin forever inside this feed call.
                if (*position == length) {
                    return AIRDROP_UPLOAD_OK;
                }
                return stream_fail(stream, AIRDROP_UPLOAD_ERR_CORRUPT);
            }
            return AIRDROP_UPLOAD_OK;
        }
        return stream_fail(stream, AIRDROP_UPLOAD_ERR_CORRUPT);
    }
    return AIRDROP_UPLOAD_OK;
}
#endif

airdrop_upload_result_t airdrop_dvzip_stream_feed(
    airdrop_dvzip_stream_t *stream, const uint8_t *data, size_t length)
{
    if (stream == NULL || (length != 0 && data == NULL)) {
        return AIRDROP_UPLOAD_ERR_CORRUPT;
    }
    if (stream->phase == DVZIP_STREAM_ERROR) {
        return (airdrop_upload_result_t)stream->error;
    }
    size_t position = 0;
    while (position < length) {
        switch (stream->phase) {
        case DVZIP_STREAM_HEADER: {
            const size_t take = length - position < 4U - stream->header_used
                                    ? length - position : 4U - stream->header_used;
            memcpy(stream->header + stream->header_used, data + position, take);
            stream->header_used += take;
            position += take;
            if (stream->header_used < 4U) {
                break;
            }
            const uint32_t header = stream_read_be32(stream->header);
            stream->header_used = 0;
            stream->stored = (header & UINT32_C(0x80000000)) != 0;
            stream->block_remaining = (uint64_t)(header & UINT32_C(0x7fffffff));
            if (stream->block_remaining == 0) {
                stream->phase = DVZIP_STREAM_DONE;
                break;
            }
            stream->saw_block = true;
            if (stream->stored) {
                stream->phase = DVZIP_STREAM_STORED;
            } else {
                stream->phase = DVZIP_STREAM_ZLIB;
                stream->dict_offset = 0;
                stream->inflate_pending = false;
#ifdef ESP_PLATFORM
                if (stream->inflator_state == NULL) {
                    stream->inflator_state = malloc(sizeof(tinfl_decompressor));
                    if (stream->inflator_state == NULL) {
                        return stream_fail(stream, AIRDROP_UPLOAD_ERR_ALLOC);
                    }
                }
                tinfl_init((tinfl_decompressor *)stream->inflator_state);
#else
                return stream_fail(stream, AIRDROP_UPLOAD_ERR_UNSUPPORTED);
#endif
            }
            break;
        }
        case DVZIP_STREAM_STORED: {
            const airdrop_upload_result_t result =
                stream_feed_stored(stream, data, &position, length);
            if (result != AIRDROP_UPLOAD_OK) {
                return result;
            }
            break;
        }
        case DVZIP_STREAM_ZLIB: {
#ifdef ESP_PLATFORM
            const airdrop_upload_result_t result =
                stream_feed_zlib(stream, data, &position, length);
            if (result != AIRDROP_UPLOAD_OK) {
                return result;
            }
#else
            return stream_fail(stream, AIRDROP_UPLOAD_ERR_UNSUPPORTED);
#endif
            break;
        }
        case DVZIP_STREAM_DONE: {
            for (size_t index = position; index < length; ++index) {
                if (data[index] != 0) {
                    return stream_fail(stream, AIRDROP_UPLOAD_ERR_CORRUPT);
                }
            }
            position = length;
            break;
        }
        case DVZIP_STREAM_ERROR:
        default:
            return (airdrop_upload_result_t)stream->error;
        }
    }
    return AIRDROP_UPLOAD_OK;
}

airdrop_upload_result_t airdrop_dvzip_stream_finish(
    const airdrop_dvzip_stream_t *stream)
{
    if (stream == NULL) {
        return AIRDROP_UPLOAD_ERR_CORRUPT;
    }
    if (stream->phase == DVZIP_STREAM_ERROR) {
        return (airdrop_upload_result_t)stream->error;
    }
    if (stream->phase == DVZIP_STREAM_HEADER && stream->header_used == 0 &&
        stream->saw_block) {
        const airdrop_upload_result_t cpio_result =
            airdrop_cpio_stream_finish(stream->cpio);
        return cpio_result == AIRDROP_UPLOAD_OK
                   ? AIRDROP_UPLOAD_OK
                   : (cpio_result == AIRDROP_UPLOAD_ERR_TRUNCATED
                          ? AIRDROP_UPLOAD_ERR_TRUNCATED
                          : cpio_result);
    }
    if (stream->phase == DVZIP_STREAM_DONE) {
        return airdrop_cpio_stream_finish(stream->cpio);
    }
    return AIRDROP_UPLOAD_ERR_TRUNCATED;
}

bool airdrop_dvzip_stream_complete(const airdrop_dvzip_stream_t *stream)
{
    if (stream == NULL || stream->phase == DVZIP_STREAM_ERROR) {
        return false;
    }
    if (stream->phase != DVZIP_STREAM_DONE &&
        !(stream->phase == DVZIP_STREAM_HEADER && stream->header_used == 0 &&
          stream->saw_block)) {
        return false;
    }
    return airdrop_cpio_stream_finish(stream->cpio) == AIRDROP_UPLOAD_OK;
}
