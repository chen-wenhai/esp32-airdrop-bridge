#include "stream_manager.h"

#include <string.h>

static size_t smaller(size_t left, size_t right)
{
    return left < right ? left : right;
}

static size_t advance(size_t position, size_t count, size_t capacity)
{
    size_t to_end = capacity - position;
    return count < to_end ? position + count : count - to_end;
}

stream_result_t stream_manager_init(stream_manager_t *stream, uint8_t *buffer, size_t capacity)
{
    if (!stream || !buffer || capacity == 0) {
        return STREAM_INVALID_ARGUMENT;
    }
    *stream = (stream_manager_t){.buffer = buffer, .capacity = capacity};
    return STREAM_OK;
}

stream_result_t stream_manager_begin(stream_manager_t *stream, uint64_t expected)
{
    if (stream->progress.state == STREAM_OPEN || stream->progress.state == STREAM_DRAINING) {
        return STREAM_INVALID_STATE;
    }
    stream->progress = (stream_progress_t){.state = STREAM_OPEN, .expected = expected};
    stream->read_pos = 0;
    return STREAM_OK;
}

stream_result_t stream_manager_write(stream_manager_t *stream,
                                     const uint8_t *data, size_t length, size_t *written)
{
    *written = 0;
    if (!data || length == 0) {
        return STREAM_INVALID_ARGUMENT;
    }
    stream_progress_t *progress = &stream->progress;
    if (progress->state == STREAM_ABORTED) {
        return STREAM_CANCELLED;
    }
    if (progress->state != STREAM_OPEN) {
        return STREAM_INVALID_STATE;
    }
    if (length > progress->expected - progress->received) {
        return STREAM_LENGTH_MISMATCH;
    }

    size_t count = smaller(length, stream->capacity - progress->buffered);
    if (count == 0) {
        return STREAM_WOULD_BLOCK;
    }
    size_t position = advance(stream->read_pos, progress->buffered, stream->capacity);
    size_t first = smaller(count, stream->capacity - position);
    memcpy(stream->buffer + position, data, first);
    if (first < count) {
        memcpy(stream->buffer, data + first, count - first);
    }
    progress->buffered += count;
    progress->received += count;
    *written = count;
    return STREAM_OK;
}

stream_result_t stream_manager_read(stream_manager_t *stream,
                                    uint8_t *data, size_t capacity, size_t *read)
{
    *read = 0;
    if (!data || capacity == 0) {
        return STREAM_INVALID_ARGUMENT;
    }
    stream_progress_t *progress = &stream->progress;
    if (progress->state == STREAM_COMPLETE) {
        return STREAM_END;
    }
    if (progress->state == STREAM_ABORTED) {
        return STREAM_CANCELLED;
    }
    if (progress->state == STREAM_IDLE) {
        return STREAM_INVALID_STATE;
    }

    size_t count = smaller(capacity, progress->buffered);
    if (count == 0) {
        return STREAM_WOULD_BLOCK;
    }
    size_t first = smaller(count, stream->capacity - stream->read_pos);
    memcpy(data, stream->buffer + stream->read_pos, first);
    if (first < count) {
        memcpy(data + first, stream->buffer, count - first);
    }
    stream->read_pos = advance(stream->read_pos, count, stream->capacity);
    progress->buffered -= count;
    progress->delivered += count;
    *read = count;
    if (progress->buffered == 0 && progress->state == STREAM_DRAINING) {
        progress->state = STREAM_COMPLETE;
    }
    return STREAM_OK;
}

stream_result_t stream_manager_finish(stream_manager_t *stream)
{
    stream_progress_t *progress = &stream->progress;
    if (progress->state != STREAM_OPEN) {
        return STREAM_INVALID_STATE;
    }
    if (progress->received != progress->expected) {
        stream_manager_abort(stream);
        return STREAM_LENGTH_MISMATCH;
    }
    progress->state = progress->buffered ? STREAM_DRAINING : STREAM_COMPLETE;
    return STREAM_OK;
}

stream_result_t stream_manager_abort(stream_manager_t *stream)
{
    stream_progress_t *progress = &stream->progress;
    if (progress->state == STREAM_ABORTED) {
        return STREAM_OK;
    }
    if (progress->state != STREAM_OPEN && progress->state != STREAM_DRAINING) {
        return STREAM_INVALID_STATE;
    }
    progress->state = STREAM_ABORTED;
    progress->buffered = 0;
    stream->read_pos = 0;
    return STREAM_OK;
}
