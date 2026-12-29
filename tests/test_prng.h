#pragma once

#include <stddef.h>
#include <stdint.h>

// Small deterministic PRNG for reproducible fragmentation tests. A fixed seed
// yields the same byte stream on every platform; a zero seed is replaced with
// a non-zero constant because xorshift requires non-zero state.

typedef struct {
    uint32_t state;
} test_prng_t;

static inline void test_prng_seed(test_prng_t *rng, uint32_t seed)
{
    rng->state = seed != 0 ? seed : 0x9e3779b9U;
}

static inline uint32_t test_prng_next(test_prng_t *rng)
{
    uint32_t value = rng->state;
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    rng->state = value;
    return value;
}

// Returns a value in [low, high_inclusive]. Caller ensures high_inclusive >= low.
static inline size_t test_prng_range(test_prng_t *rng, size_t low, size_t high_inclusive)
{
    if (high_inclusive <= low) {
        return low;
    }
    return low + (size_t)(test_prng_next(rng) % (uint32_t)(high_inclusive - low + 1U));
}
