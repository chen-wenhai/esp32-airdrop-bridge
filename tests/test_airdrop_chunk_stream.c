#include "airdrop_chunk_stream.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "test_prng.h"

static int failures;

#define CHECK(condition)                                                                         \
    do {                                                                                         \
        if (!(condition)) {                                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                          \
            ++failures;                                                                          \
        }                                                                                        \
    } while (0)

typedef struct {
    uint8_t data[8192];
    size_t length;
    size_t calls;
    bool fail;
} capture_t;

static bool capture_emit(void *context, const uint8_t *data, size_t length)
{
    capture_t *capture = context;
    if (capture->fail || (length != 0 && data == NULL) || length == 0) {
        return !capture->fail;
    }
    if (length > sizeof(capture->data) - capture->length) {
        return false;
    }
    ++capture->calls;
    memcpy(capture->data + capture->length, data, length);
    capture->length += length;
    return true;
}

static void reset_capture(capture_t *capture)
{
    memset(capture, 0, sizeof(*capture));
}

static void test_basic_extensions_and_trailers(void)
{
    static const char wire[] =
        "4\r\nWiki\r\n"
        "5;foo=bar\r\npedia\r\n"
        "3 \r\n in\r\n"
        "0\r\nX-Test: one\r\nX-Other: two\r\n\r\n";
    airdrop_chunk_stream_t stream;
    capture_t capture;
    reset_capture(&capture);
    airdrop_chunk_stream_init(&stream);
    CHECK(strcmp(airdrop_chunk_stream_error(&stream), "truncated_chunked_body") == 0);
    for (size_t i = 0; i < sizeof(wire) - 1; ++i) {
        CHECK(airdrop_chunk_stream_feed(&stream, (const uint8_t *)wire + i, 1,
                                        capture_emit, &capture));
        CHECK(airdrop_chunk_stream_done(&stream) == (i == sizeof(wire) - 2));
    }
    CHECK(capture.length == 12 && memcmp(capture.data, "Wikipedia in", 12) == 0);
    CHECK(strcmp(airdrop_chunk_stream_error(&stream), "ok") == 0);

    // Uppercase hex digits and binary payload including CR/LF/NUL bytes.
    uint8_t binary_payload[] = {0x00, 0x0d, 0x0a, 0x41, 0x42, 0x43};
    uint8_t binary_wire[64];
    size_t position = 0;
    static const char prefix[] = "6\r\n";
    memcpy(binary_wire + position, prefix, sizeof(prefix) - 1);
    position += sizeof(prefix) - 1;
    memcpy(binary_wire + position, binary_payload, sizeof(binary_payload));
    position += sizeof(binary_payload);
    memcpy(binary_wire + position, "\r\n0\r\n\r\n", 7);
    position += 7;
    reset_capture(&capture);
    airdrop_chunk_stream_init(&stream);
    CHECK(airdrop_chunk_stream_feed(&stream, binary_wire, 4, capture_emit, &capture));
    CHECK(airdrop_chunk_stream_feed(&stream, binary_wire + 4, position - 4,
                                    capture_emit, &capture));
    CHECK(airdrop_chunk_stream_done(&stream));
    CHECK(capture.length == sizeof(binary_payload));
    CHECK(memcmp(capture.data, binary_payload, sizeof(binary_payload)) == 0);

    // A zero chunk with an extension is still the terminator, followed by an
    // empty trailer line.
    reset_capture(&capture);
    airdrop_chunk_stream_init(&stream);
    static const char empty_with_extension[] = "0;ext=1\r\n\r\n";
    CHECK(airdrop_chunk_stream_feed(&stream, (const uint8_t *)empty_with_extension,
                                    sizeof(empty_with_extension) - 1, capture_emit, &capture));
    CHECK(airdrop_chunk_stream_done(&stream));
    CHECK(capture.length == 0 && capture.calls == 0);
}

static void test_state_arguments_and_errors(void)
{
    airdrop_chunk_stream_t stream;
    capture_t capture;
    reset_capture(&capture);
    CHECK(strcmp(airdrop_chunk_stream_error(NULL), "invalid_state") == 0);
    CHECK(!airdrop_chunk_stream_done(NULL));
    CHECK(!airdrop_chunk_stream_feed(NULL, (const uint8_t *)"0\r\n\r\n", 5,
                                     capture_emit, &capture));
    airdrop_chunk_stream_init(&stream);
    CHECK(!airdrop_chunk_stream_feed(&stream, (const uint8_t *)"0\r\n\r\n", 5, NULL, &capture));
    CHECK(!airdrop_chunk_stream_feed(&stream, NULL, 1, capture_emit, &capture));
    CHECK(airdrop_chunk_stream_feed(&stream, NULL, 0, capture_emit, &capture));
    CHECK(!airdrop_chunk_stream_done(&stream));

    CHECK(airdrop_chunk_stream_feed(&stream, (const uint8_t *)"0\r\n\r\n", 5,
                                    capture_emit, &capture));
    CHECK(airdrop_chunk_stream_done(&stream));
    // Extra bytes after the terminating chunk are left untouched by design.
    CHECK(airdrop_chunk_stream_feed(&stream, (const uint8_t *)"ignored", 7,
                                    capture_emit, &capture));
    CHECK(airdrop_chunk_stream_done(&stream));

    reset_capture(&capture);
    airdrop_chunk_stream_init(&stream);
    capture.fail = true;
    static const char one_chunk[] = "1\r\na\r\n0\r\n\r\n";
    CHECK(!airdrop_chunk_stream_feed(&stream, (const uint8_t *)one_chunk,
                                     sizeof(one_chunk) - 1, capture_emit, &capture));
    CHECK(!airdrop_chunk_stream_done(&stream));
    CHECK(strcmp(airdrop_chunk_stream_error(&stream), "malformed_chunked_body") == 0);
    CHECK(!airdrop_chunk_stream_feed(&stream, (const uint8_t *)one_chunk, 1,
                                     capture_emit, &capture));
    // Reinitializing clears ERROR and is required before reuse.
    airdrop_chunk_stream_init(&stream);
    reset_capture(&capture);
    CHECK(airdrop_chunk_stream_feed(&stream, (const uint8_t *)one_chunk,
                                    sizeof(one_chunk) - 1, capture_emit, &capture));
    CHECK(airdrop_chunk_stream_done(&stream));
    CHECK(capture.length == 1 && capture.data[0] == 'a');
}

static void expect_malformed(const char *wire, size_t length)
{
    airdrop_chunk_stream_t stream;
    capture_t capture;
    reset_capture(&capture);
    airdrop_chunk_stream_init(&stream);
    CHECK(!airdrop_chunk_stream_feed(&stream, (const uint8_t *)wire, length,
                                     capture_emit, &capture));
    CHECK(!airdrop_chunk_stream_done(&stream));
    CHECK(strcmp(airdrop_chunk_stream_error(&stream), "malformed_chunked_body") == 0);
}

static void test_malformed_inputs_and_limits(void)
{
    static const char *const malformed[] = {
        "z\r\n",
        "\r\n",
        "5x\r\nhello\r\n",
        "5\r\nhelloX",
        "5\r\nhello\rX",
        "5\r\nhello\n0\r\n\r\n",
        "FFFFFFFFFFFFFFFFF\r\n",
        "-1\r\n",
        "  \r\n",
    };
    for (size_t i = 0; i < sizeof(malformed) / sizeof(malformed[0]); ++i) {
        expect_malformed(malformed[i], strlen(malformed[i]));
    }

    airdrop_chunk_stream_t stream;
    capture_t capture;
    reset_capture(&capture);
    airdrop_chunk_stream_init(&stream);
    static const char huge[] = "ffffffffffffffff\r\nabcd";
    CHECK(airdrop_chunk_stream_feed(&stream, (const uint8_t *)huge, sizeof(huge) - 1,
                                    capture_emit, &capture));
    CHECK(capture.length == 4 && memcmp(capture.data, "abcd", 4) == 0);
    CHECK(!airdrop_chunk_stream_done(&stream));
    CHECK(strcmp(airdrop_chunk_stream_error(&stream), "truncated_chunked_body") == 0);

    // A size line is limited to the 40-byte decoder buffer. The terminating
    // chunk line plus its final CRLF fits exactly; one extra byte is rejected.
    char max_line[48];
    size_t pos = 0;
    memcpy(max_line + pos, "0;", 2);
    pos += 2;
    memset(max_line + pos, 'x', 36);
    pos += 36;
    max_line[pos++] = '\r';
    max_line[pos++] = '\n';
    CHECK(pos == 40);
    reset_capture(&capture);
    airdrop_chunk_stream_init(&stream);
    CHECK(airdrop_chunk_stream_feed(&stream, (const uint8_t *)max_line, pos,
                                    capture_emit, &capture));
    CHECK(airdrop_chunk_stream_feed(&stream, (const uint8_t *)"\r\n", 2,
                                    capture_emit, &capture));
    CHECK(airdrop_chunk_stream_done(&stream));

    pos = 0;
    memcpy(max_line + pos, "0;", 2);
    pos += 2;
    memset(max_line + pos, 'x', 37);
    pos += 37;
    max_line[pos++] = '\r';
    max_line[pos++] = '\n';
    CHECK(pos == 41);
    expect_malformed(max_line, pos);

    // Trailing incomplete trailer must be reported as truncated, not malformed.
    reset_capture(&capture);
    airdrop_chunk_stream_init(&stream);
    static const char incomplete_trailer[] = "0\r\nX-Test: yes\r\n";
    CHECK(airdrop_chunk_stream_feed(&stream, (const uint8_t *)incomplete_trailer,
                                    sizeof(incomplete_trailer) - 1, capture_emit, &capture));
    CHECK(!airdrop_chunk_stream_done(&stream));
    CHECK(strcmp(airdrop_chunk_stream_error(&stream), "truncated_chunked_body") == 0);
}

static void test_large_chunk_spanning_many_feeds(void)
{
    static const uint8_t expected[] = {
        'a', 'b', 'c', 0x00, '\r', '\n', 'd'
    };
    static const uint8_t wire[] = "7\r\nabc\0\r\nd\r\n0\r\n\r\n";
    airdrop_chunk_stream_t stream;
    capture_t capture;
    reset_capture(&capture);
    airdrop_chunk_stream_init(&stream);
    for (size_t i = 0; i < sizeof(wire) - 1; i += 3) {
        size_t take = sizeof(wire) - 1 - i < 3 ? sizeof(wire) - 1 - i : 3;
        CHECK(airdrop_chunk_stream_feed(&stream, wire + i, take, capture_emit, &capture));
        CHECK(capture.length <= sizeof(expected));
    }
    CHECK(airdrop_chunk_stream_done(&stream));
    CHECK(capture.length == sizeof(expected));
    CHECK(memcmp(capture.data, expected, sizeof(expected)) == 0);
}

static size_t build_random_chunked(uint8_t *wire, size_t capacity, const uint8_t *payload,
                                   size_t length, test_prng_t *rng)
{
    size_t position = 0;
    size_t offset = 0;
    while (offset < length) {
        const size_t remaining = length - offset;
        const size_t chunk = test_prng_range(rng, 1, remaining < 97 ? remaining : 97);
        char prefix[32];
        int prefix_length = 0;
        if ((test_prng_next(rng) & 1U) != 0) {
            prefix_length = snprintf(prefix, sizeof(prefix), "%x;ext=%x\r\n",
                                     (unsigned)chunk, (unsigned)(test_prng_next(rng) & 0xffU));
        } else {
            prefix_length = snprintf(prefix, sizeof(prefix), "%X\r\n", (unsigned)chunk);
        }
        if (prefix_length <= 0 || (size_t)prefix_length > capacity - position) {
            return 0;
        }
        memcpy(wire + position, prefix, (size_t)prefix_length);
        position += (size_t)prefix_length;
        if (chunk + 2 > capacity - position) {
            return 0;
        }
        memcpy(wire + position, payload + offset, chunk);
        position += chunk;
        wire[position++] = '\r';
        wire[position++] = '\n';
        offset += chunk;
    }
    if (4 > capacity - position) {
        return 0;
    }
    memcpy(wire + position, "0\r\n", 3);
    position += 3;
    const unsigned trailers = (unsigned)(test_prng_next(rng) % 3U);
    for (unsigned i = 0; i < trailers; ++i) {
        char trailer[48];
        const int trailer_length = snprintf(trailer, sizeof(trailer), "X-Trailer-%u: value-%u\r\n",
                                            i, (unsigned)(test_prng_next(rng) & 0xffU));
        if (trailer_length <= 0 || (size_t)trailer_length > capacity - position) {
            return 0;
        }
        memcpy(wire + position, trailer, (size_t)trailer_length);
        position += (size_t)trailer_length;
    }
    if (2 > capacity - position) {
        return 0;
    }
    wire[position++] = '\r';
    wire[position++] = '\n';
    return position;
}

static void test_randomized_fragmentation(void)
{
    static uint8_t payload[2048];
    static uint8_t wire[65536];
    for (uint32_t seed = 1; seed <= 24; ++seed) {
        test_prng_t rng;
        test_prng_seed(&rng, seed * 2654435761U);
        const size_t length = test_prng_next(&rng) % (sizeof(payload) + 1);
        for (size_t i = 0; i < length; ++i) {
            payload[i] = (uint8_t)test_prng_next(&rng);
        }
        const size_t wire_length = build_random_chunked(wire, sizeof(wire), payload, length, &rng);
        CHECK(wire_length != 0);
        if (wire_length == 0) {
            continue;
        }
        airdrop_chunk_stream_t stream;
        capture_t capture;
        reset_capture(&capture);
        airdrop_chunk_stream_init(&stream);
        size_t position = 0;
        while (position < wire_length) {
            const size_t remaining = wire_length - position;
            const size_t slice = test_prng_range(&rng, 1, remaining < 251 ? remaining : 251);
            const bool ok = airdrop_chunk_stream_feed(&stream, wire + position, slice,
                                                      capture_emit, &capture);
            CHECK(ok);
            if (!ok) {
                break;
            }
            position += slice;
            CHECK(capture.length <= length);
        }
        CHECK(airdrop_chunk_stream_done(&stream));
        CHECK(capture.length == length);
        CHECK(length == 0 || memcmp(capture.data, payload, length) == 0);
        CHECK(strcmp(airdrop_chunk_stream_error(&stream), "ok") == 0);
    }
}

int main(void)
{
    test_basic_extensions_and_trailers();
    test_state_arguments_and_errors();
    test_malformed_inputs_and_limits();
    test_large_chunk_spanning_many_feeds();
    test_randomized_fragmentation();
    if (failures != 0) {
        printf("airdrop_chunk_stream: %d failure(s)\n", failures);
        return 1;
    }
    printf("airdrop_chunk_stream: all checks passed\n");
    return 0;
}
