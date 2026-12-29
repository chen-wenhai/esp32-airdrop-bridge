#include "airdrop_chunk_stream.h"
#include "airdrop_dvzip_stream.h"
#include "airdrop_http.h"
#include "airdrop_sender.h"
#include "airdrop_upload.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "puff.h"
#include "test_prng.h"
#include "sender_ask_response_fixture.inc"
#include "upload_fixtures.inc"

// Deterministic mutation/fuzz smoke test for the host protocol parsers. The
// normal build checks invariants and bounded buffers; a sanitizer build
// (BRIDGE_HOST_SANITIZERS=ON) turns the same run into an ASan/UBSan pass.

#define FUZZ_ITERATIONS 800U
#define FUZZ_MUTATIONS 300U
#define FUZZ_BUFFER_BYTES 2048U
#define FUZZ_OUTPUT_BYTES 512U
#define FUZZ_CANARY_BYTES 16U

static uint8_t input[FUZZ_BUFFER_BYTES];
static uint8_t output[FUZZ_OUTPUT_BYTES + FUZZ_CANARY_BYTES];
static uint8_t captured[FUZZ_OUTPUT_BYTES];
static size_t captured_length;
static int failures;

#define CHECK(condition)                                                                         \
    do {                                                                                         \
        if (!(condition)) {                                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                          \
            ++failures;                                                                          \
        }                                                                                        \
    } while (0)

static void reset_outputs(void)
{
    memset(output, 0xa5, sizeof(output));
    memset(captured, 0x5a, sizeof(captured));
    captured_length = 0;
}

static bool output_canary_intact(void)
{
    for (size_t i = FUZZ_OUTPUT_BYTES; i < sizeof(output); ++i) {
        if (output[i] != 0xa5) {
            return false;
        }
    }
    return true;
}

static bool host_inflate(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap,
                         size_t *out_len)
{
    if (!in || !out || !out_len || in_len < 2) {
        return false;
    }
    unsigned long dest_len = (unsigned long)out_cap;
    unsigned long source_len = (unsigned long)(in_len - 2);
    if (puff(out, &dest_len, in + 2, &source_len) != 0) {
        return false;
    }
    *out_len = (size_t)dest_len;
    return true;
}

static bool capture_emit(void *context, const uint8_t *data, size_t length)
{
    (void)context;
    if (length == 0) {
        return true;
    }
    if (length > sizeof(captured) - captured_length) {
        return false;
    }
    memcpy(captured + captured_length, data, length);
    captured_length += length;
    return true;
}

static bool capture_sink(void *context, const char *name, size_t declared_size,
                         const uint8_t *data, size_t length)
{
    (void)context;
    if (name == NULL || (length != 0 && data == NULL) || length > declared_size ||
        length > sizeof(captured) - captured_length) {
        return false;
    }
    if (length != 0) {
        memcpy(captured + captured_length, data, length);
        captured_length += length;
    }
    return true;
}

static void fill_random(uint8_t *data, size_t length, test_prng_t *rng)
{
    for (size_t i = 0; i < length; ++i) {
        data[i] = (uint8_t)test_prng_next(rng);
    }
}

static void check_chunked_decode(const uint8_t *data, size_t length)
{
    size_t decoded = 0xdeadbeefU;
    reset_outputs();
    const airdrop_chunk_result_t result =
        airdrop_chunked_decode(data, length, output, FUZZ_OUTPUT_BYTES, &decoded);
    if (result == AIRDROP_CHUNK_COMPLETE) {
        CHECK(decoded <= FUZZ_OUTPUT_BYTES);
    } else {
        CHECK(decoded == 0xdeadbeefU);
    }
    CHECK(output_canary_intact());
}

static void check_chunk_stream(const uint8_t *data, size_t length, test_prng_t *rng)
{
    airdrop_chunk_stream_t stream;
    reset_outputs();
    airdrop_chunk_stream_init(&stream);
    size_t position = 0;
    bool ok = true;
    while (position < length && ok) {
        const size_t remaining = length - position;
        const size_t slice = test_prng_range(rng, 1, remaining < 37 ? remaining : 37);
        ok = airdrop_chunk_stream_feed(&stream, data + position, slice, capture_emit, NULL);
        position += slice;
        CHECK(captured_length <= FUZZ_OUTPUT_BYTES);
    }
    if (airdrop_chunk_stream_done(&stream)) {
        CHECK(strcmp(airdrop_chunk_stream_error(&stream), "ok") == 0);
    } else if (!ok) {
        CHECK(strcmp(airdrop_chunk_stream_error(&stream), "malformed_chunked_body") == 0);
    } else {
        CHECK(strcmp(airdrop_chunk_stream_error(&stream), "truncated_chunked_body") == 0);
    }
}

static void check_dvzip_decode(const uint8_t *data, size_t length)
{
    size_t decoded = 0xdeadbeefU;
    reset_outputs();
    const airdrop_upload_result_t result =
        airdrop_dvzip_decode(data, length, output, FUZZ_OUTPUT_BYTES, &decoded, host_inflate);
    if (result == AIRDROP_UPLOAD_OK) {
        CHECK(decoded <= FUZZ_OUTPUT_BYTES);
    } else {
        CHECK(decoded == 0xdeadbeefU);
    }
    CHECK(output_canary_intact());
}

static void check_cpio_extract(const uint8_t *data, size_t length)
{
    airdrop_upload_file_t files[4];
    memset(files, 0x5a, sizeof(files));
    size_t count = 0;
    const airdrop_upload_result_t result = airdrop_cpio_extract(data, length, files, 4, &count);
    CHECK(count <= 4);
    if (result == AIRDROP_UPLOAD_OK) {
        for (size_t i = 0; i < count; ++i) {
            CHECK(memchr(files[i].name, '\0', sizeof(files[i].name)) != NULL);
        }
    }
}

static void check_cpio_stream(const uint8_t *data, size_t length, test_prng_t *rng)
{
    airdrop_cpio_stream_t stream;
    reset_outputs();
    airdrop_cpio_stream_init(&stream, capture_sink, NULL, FUZZ_OUTPUT_BYTES);
    size_t position = 0;
    airdrop_upload_result_t result = AIRDROP_UPLOAD_OK;
    while (position < length && result == AIRDROP_UPLOAD_OK) {
        const size_t remaining = length - position;
        const size_t slice = test_prng_range(rng, 1, remaining < 41 ? remaining : 41);
        result = airdrop_cpio_stream_feed(&stream, data + position, slice);
        position += slice;
        CHECK(captured_length <= FUZZ_OUTPUT_BYTES);
    }
    if (result == AIRDROP_UPLOAD_OK) {
        const airdrop_upload_result_t finished = airdrop_cpio_stream_finish(&stream);
        CHECK(finished == AIRDROP_UPLOAD_OK || finished == AIRDROP_UPLOAD_ERR_TRUNCATED);
    }
    CHECK(captured_length <= FUZZ_OUTPUT_BYTES);
    CHECK(stream.file_count <= AIRDROP_UPLOAD_MAX_FILES);
}

static void check_ask_response(const uint8_t *data, size_t length)
{
    airdrop_sender_ask_response_t response;
    memset(&response, 0x5a, sizeof(response));
    if (airdrop_sender_parse_ask_response(data, length, &response)) {
        CHECK(memchr(response.receiver_computer_name, '\0',
                     sizeof(response.receiver_computer_name)) != NULL);
        CHECK(memchr(response.ids_session_id, '\0', sizeof(response.ids_session_id)) != NULL);
        CHECK(memchr(response.receiver_pseudonym, '\0',
                     sizeof(response.receiver_pseudonym)) != NULL);
        CHECK(memchr(response.receiver_push_token, '\0',
                     sizeof(response.receiver_push_token)) != NULL);
        CHECK(response.has_receiver_pseudonym == (response.receiver_pseudonym[0] != '\0'));
        CHECK(response.has_receiver_push_token == (response.receiver_push_token[0] != '\0'));
    }
}

static size_t mutate_seed(uint8_t *dst, size_t capacity, const uint8_t *seed, size_t length,
                          test_prng_t *rng)
{
    size_t out_length = length < capacity ? length : capacity;
    memcpy(dst, seed, out_length);
    const unsigned mutations = 1U + (unsigned)(test_prng_next(rng) % 4U);
    for (unsigned i = 0; i < mutations && out_length != 0; ++i) {
        const size_t position = (size_t)(test_prng_next(rng) % out_length);
        if ((test_prng_next(rng) & 1U) != 0) {
            dst[position] ^= (uint8_t)(1U << (test_prng_next(rng) % 8U));
        } else {
            dst[position] = (uint8_t)test_prng_next(rng);
        }
    }
    if (out_length > 1 && (test_prng_next(rng) % 9U) == 0) {
        out_length = 1U + (size_t)(test_prng_next(rng) % (out_length - 1U));
    }
    return out_length;
}

static void test_random_inputs(test_prng_t *rng)
{
    for (unsigned i = 0; i < FUZZ_ITERATIONS; ++i) {
        size_t length = (size_t)(test_prng_next(rng) % 192U);
        fill_random(input, length, rng);
        check_chunked_decode(input, length);
        check_chunk_stream(input, length, rng);
        check_cpio_extract(input, length);
        check_cpio_stream(input, length, rng);
        check_ask_response(input, length);
        length %= 128U;
        check_dvzip_decode(input, length);
    }
}

static void test_mutated_seeds(test_prng_t *rng)
{
    static const uint8_t http_seed[] = "5\r\nhello\r\n0\r\n\r\n";
    for (unsigned i = 0; i < FUZZ_MUTATIONS; ++i) {
        size_t length = mutate_seed(input, sizeof(input), http_seed, sizeof(http_seed) - 1U, rng);
        check_chunked_decode(input, length);
        check_chunk_stream(input, length, rng);
    }
    for (unsigned i = 0; i < FUZZ_MUTATIONS; ++i) {
        size_t length = mutate_seed(input, sizeof(input), fixture_cpio, sizeof(fixture_cpio), rng);
        check_cpio_extract(input, length);
        check_cpio_stream(input, length, rng);
    }
    for (unsigned i = 0; i < FUZZ_MUTATIONS; ++i) {
        size_t length = mutate_seed(input, sizeof(input), fixture_dvzip_compressed,
                                    sizeof(fixture_dvzip_compressed), rng);
        check_dvzip_decode(input, length);
    }
    for (unsigned i = 0; i < FUZZ_MUTATIONS; ++i) {
        size_t length = mutate_seed(input, sizeof(input), fixture_dvzip_two_blocks,
                                    sizeof(fixture_dvzip_two_blocks), rng);
        check_dvzip_decode(input, length);
    }
    for (unsigned i = 0; i < FUZZ_MUTATIONS; ++i) {
        size_t length = mutate_seed(input, sizeof(input), fixture_ask_response,
                                    sizeof(fixture_ask_response), rng);
        check_ask_response(input, length);
    }
}

int main(void)
{
    test_prng_t rng;
    test_prng_seed(&rng, 0xC0FFEE11U);
    test_random_inputs(&rng);
    test_mutated_seeds(&rng);
    if (failures != 0) {
        printf("fuzz_smoke: %d failure(s)\n", failures);
        return 1;
    }
    printf("fuzz_smoke: random + mutated seeds passed (%u iterations each)\n",
           (unsigned)FUZZ_ITERATIONS);
    return 0;
}
