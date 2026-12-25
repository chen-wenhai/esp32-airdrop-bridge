#pragma once

// Host-only test double for the small tinfl_decompress() contract used by
// airdrop_dvzip_stream.c. It is NOT real decompression: each compressed-block
// byte triple [count_le16, value] expands to count copies of value, count=0
// terminates. This exercises streaming NEEDS_MORE_INPUT / HAS_MORE_OUTPUT /
// zero-input pending drain transitions deterministically on the host.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t mz_uint8;
typedef uint32_t mz_uint32;

enum {
    TINFL_FLAG_PARSE_ZLIB_HEADER = 1,
    TINFL_FLAG_HAS_MORE_INPUT = 2,
    TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF = 4,
    TINFL_FLAG_COMPUTE_ADLER32 = 8,
};

typedef enum {
    TINFL_STATUS_BAD_PARAM = -3,
    TINFL_STATUS_ADLER32_MISMATCH = -2,
    TINFL_STATUS_FAILED = -1,
    TINFL_STATUS_DONE = 0,
    TINFL_STATUS_NEEDS_MORE_INPUT = 1,
    TINFL_STATUS_HAS_MORE_OUTPUT = 2,
} tinfl_status;

typedef struct {
    uint8_t command[3];
    size_t command_used;
    size_t pending;
    uint8_t value;
    bool end_after_pending;
    bool done;
} tinfl_decompressor;

static inline void tinfl_init(tinfl_decompressor *inflator)
{
    memset(inflator, 0, sizeof(*inflator));
}

static inline tinfl_status tinfl_decompress(
    tinfl_decompressor *inflator, const mz_uint8 *input, size_t *input_size,
    mz_uint8 *output_start, mz_uint8 *output_next, size_t *output_size,
    const mz_uint32 flags)
{
    (void)output_start;
    const size_t input_capacity = *input_size;
    const size_t output_capacity = *output_size;
    size_t consumed = 0;
    size_t produced = 0;

    while (produced < output_capacity && inflator->pending != 0) {
        output_next[produced++] = inflator->value;
        --inflator->pending;
    }
    if (inflator->pending != 0) {
        *input_size = 0;
        *output_size = produced;
        return TINFL_STATUS_HAS_MORE_OUTPUT;
    }
    if (inflator->done) {
        *input_size = 0;
        *output_size = produced;
        return TINFL_STATUS_DONE;
    }
    if (inflator->end_after_pending) {
        inflator->done = true;
        inflator->end_after_pending = false;
        *input_size = 0;
        *output_size = produced;
        return TINFL_STATUS_DONE;
    }

    while (produced < output_capacity && consumed < input_capacity) {
        while (inflator->command_used < sizeof(inflator->command) &&
               consumed < input_capacity) {
            inflator->command[inflator->command_used++] = input[consumed++];
        }
        if (inflator->command_used < sizeof(inflator->command)) {
            break;
        }
        const size_t count = (size_t)inflator->command[0] |
                             ((size_t)inflator->command[1] << 8);
        inflator->value = inflator->command[2];
        inflator->command_used = 0;
        if (count == 0) {
            inflator->done = true;
            break;
        }
        output_next[produced++] = inflator->value;
        inflator->pending = count - 1;
        while (produced < output_capacity && inflator->pending != 0) {
            output_next[produced++] = inflator->value;
            --inflator->pending;
        }
    }

    *input_size = consumed;
    *output_size = produced;
    if (inflator->done) {
        return TINFL_STATUS_DONE;
    }
    const bool input_exhausted = consumed == input_capacity;
    const bool no_more_input = (flags & TINFL_FLAG_HAS_MORE_INPUT) == 0;
    if (input_exhausted && no_more_input && inflator->command_used == 0) {
        if (inflator->pending != 0) {
            inflator->end_after_pending = true;
            return TINFL_STATUS_HAS_MORE_OUTPUT;
        }
        inflator->done = true;
        return TINFL_STATUS_DONE;
    }
    if (inflator->pending != 0 || produced == output_capacity) {
        return TINFL_STATUS_HAS_MORE_OUTPUT;
    }
    return TINFL_STATUS_NEEDS_MORE_INPUT;
}
