#pragma once

#include <stddef.h>
#include <stdint.h>

typedef enum {
    STREAM_IDLE,
    STREAM_OPEN,
    STREAM_DRAINING,
    STREAM_COMPLETE,
    STREAM_ABORTED,
} stream_state_t;

typedef enum {
    STREAM_OK,
    STREAM_WOULD_BLOCK,
    STREAM_END,
    STREAM_CANCELLED,
    STREAM_INVALID_ARGUMENT,
    STREAM_INVALID_STATE,
    STREAM_LENGTH_MISMATCH,
} stream_result_t;

typedef struct {
    stream_state_t state;
    uint64_t expected;
    uint64_t received;
    uint64_t delivered;
    size_t buffered;
} stream_progress_t;

// Serialize operations and progress reads. Apart from init, functions require
// an initialized manager. Callers can inspect progress without editing it.
// The caller's buffer must remain available for the lifetime of this manager.
typedef struct {
    stream_progress_t progress;
    uint8_t *buffer;
    size_t capacity;
    size_t read_pos;
} stream_manager_t;

stream_result_t stream_manager_init(stream_manager_t *stream, uint8_t *buffer, size_t capacity);
stream_result_t stream_manager_begin(stream_manager_t *stream, uint64_t expected);

// Each call requires a non-null count pointer and a separate data buffer.
// STREAM_OK transfers the returned count, which may be shorter than requested.
// STREAM_WOULD_BLOCK means the other side must make progress before retrying.
stream_result_t stream_manager_write(stream_manager_t *stream,
                                     const uint8_t *data, size_t length, size_t *written);
stream_result_t stream_manager_read(stream_manager_t *stream,
                                    uint8_t *data, size_t capacity, size_t *read);

// Confirm the declared length and allow the consumer to drain pending data.
// A length mismatch cancels the session and discards pending data.
stream_result_t stream_manager_finish(stream_manager_t *stream);
stream_result_t stream_manager_abort(stream_manager_t *stream);
