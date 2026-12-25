#include "airdrop_chunk_stream.h"

#include <string.h>

enum {
    CHUNK_STREAM_SIZE = 0,
    CHUNK_STREAM_DATA,
    CHUNK_STREAM_DATA_CRLF,
    CHUNK_STREAM_TRAILER,
    CHUNK_STREAM_DONE,
    CHUNK_STREAM_ERROR,
};

void airdrop_chunk_stream_init(airdrop_chunk_stream_t *stream)
{
    if (stream != NULL) {
        memset(stream, 0, sizeof(*stream));
        stream->phase = CHUNK_STREAM_SIZE;
    }
}

static bool chunk_hex_value(uint8_t c, unsigned *value)
{
    if (c >= '0' && c <= '9') {
        *value = (unsigned)(c - '0');
        return true;
    }
    if (c >= 'a' && c <= 'f') {
        *value = (unsigned)(c - 'a' + 10);
        return true;
    }
    if (c >= 'A' && c <= 'F') {
        *value = (unsigned)(c - 'A' + 10);
        return true;
    }
    return false;
}

bool airdrop_chunk_stream_feed(airdrop_chunk_stream_t *stream, const uint8_t *data,
                               size_t length, airdrop_chunk_emit_fn emit, void *context)
{
    if (stream == NULL || emit == NULL || (length != 0 && data == NULL)) {
        return false;
    }
    if (stream->phase == CHUNK_STREAM_ERROR) {
        return false;
    }
    size_t position = 0;
    while (position < length && stream->phase != CHUNK_STREAM_DONE) {
        switch (stream->phase) {
        case CHUNK_STREAM_SIZE:
        case CHUNK_STREAM_TRAILER: {
            const uint8_t c = data[position++];
            if (stream->line_length >= sizeof(stream->line)) {
                stream->phase = CHUNK_STREAM_ERROR;
                return false;
            }
            stream->line[stream->line_length++] = c;
            if (c != '\n') {
                break;
            }
            size_t line_length = stream->line_length;
            if (line_length > 0 && stream->line[line_length - 1] == '\n') {
                --line_length;
            }
            if (line_length > 0 && stream->line[line_length - 1] == '\r') {
                --line_length;
            }
            stream->line_length = 0;
            if (stream->phase == CHUNK_STREAM_TRAILER) {
                if (line_length == 0) {
                    stream->phase = CHUNK_STREAM_DONE;
                }
                break;
            }
            uint64_t chunk_bytes = 0;
            bool have_digit = false;
            for (size_t i = 0; i < line_length; ++i) {
                const uint8_t value = stream->line[i];
                if (value == ';' || value == ' ' || value == '\t') {
                    break;
                }
                unsigned digit = 0;
                if (!chunk_hex_value(value, &digit)) {
                    stream->phase = CHUNK_STREAM_ERROR;
                    return false;
                }
                if (chunk_bytes > (UINT64_MAX - digit) / 16U) {
                    stream->phase = CHUNK_STREAM_ERROR;
                    return false;
                }
                chunk_bytes = chunk_bytes * 16U + digit;
                have_digit = true;
            }
            if (!have_digit) {
                stream->phase = CHUNK_STREAM_ERROR;
                return false;
            }
            if (chunk_bytes == 0) {
                stream->phase = CHUNK_STREAM_TRAILER;
            } else {
                stream->remaining = chunk_bytes;
                stream->phase = CHUNK_STREAM_DATA;
            }
            break;
        }
        case CHUNK_STREAM_DATA: {
            uint64_t available = (uint64_t)(length - position);
            const size_t take = available < stream->remaining
                                    ? (size_t)available : (size_t)stream->remaining;
            if (take != 0 && !emit(context, data + position, take)) {
                stream->phase = CHUNK_STREAM_ERROR;
                return false;
            }
            position += take;
            stream->remaining -= take;
            if (stream->remaining == 0) {
                stream->phase = CHUNK_STREAM_DATA_CRLF;
                stream->crlf_position = 0;
            }
            break;
        }
        case CHUNK_STREAM_DATA_CRLF: {
            const uint8_t expected = stream->crlf_position == 0 ? '\r' : '\n';
            if (data[position++] != expected) {
                stream->phase = CHUNK_STREAM_ERROR;
                return false;
            }
            ++stream->crlf_position;
            if (stream->crlf_position == 2) {
                stream->phase = CHUNK_STREAM_SIZE;
            }
            break;
        }
        case CHUNK_STREAM_DONE:
        case CHUNK_STREAM_ERROR:
        default:
            break;
        }
    }
    return stream->phase != CHUNK_STREAM_ERROR;
}

bool airdrop_chunk_stream_done(const airdrop_chunk_stream_t *stream)
{
    return stream != NULL && stream->phase == CHUNK_STREAM_DONE;
}

const char *airdrop_chunk_stream_error(const airdrop_chunk_stream_t *stream)
{
    if (stream == NULL) {
        return "invalid_state";
    }
    if (stream->phase == CHUNK_STREAM_ERROR) {
        return "malformed_chunked_body";
    }
    if (stream->phase == CHUNK_STREAM_DONE) {
        return "ok";
    }
    return "truncated_chunked_body";
}
