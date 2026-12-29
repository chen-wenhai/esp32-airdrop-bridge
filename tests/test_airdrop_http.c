#include "airdrop_http.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "test_prng.h"

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            return 1;                                                        \
        }                                                                    \
    } while (0)

static airdrop_chunk_result_t decode_text(const char *wire, uint8_t *output,
                                           size_t output_capacity, size_t *decoded_length)
{
    return airdrop_chunked_decode((const uint8_t *)wire, strlen(wire), output,
                                   output_capacity, decoded_length);
}

static int test_headers(void)
{
    static const char lower[] =
        "POST /Discover HTTP/1.1\r\ntransfer-encoding: chunked\r\n\r\n";
    static const char upper[] = "Transfer-Encoding: CHUNKED\r\n\r\n";
    static const char list_after[] = "Transfer-Encoding: gzip, chunked\r\n\r\n";
    static const char list_before[] = "Transfer-Encoding: chunked, gzip\r\n\r\n";
    static const char other_header[] = "X-Transfer-Encoding: chunked\r\n\r\n";
    static const char not_token[] = "Transfer-Encoding: notchunked\r\n\r\n";
    static const char suffix_token[] = "Transfer-Encoding: chunkedx\r\n\r\n";
    static const char gzip_only[] = "Transfer-Encoding: gzip\r\n\r\n";
    static const char empty_value[] = "Transfer-Encoding:\r\n\r\n";
    static const char bare[] = "Transfer-Encoding: chunked";
    static const char two_lines[] =
        "Transfer-Encoding: gzip\r\nTransfer-Encoding: chunked\r\n\r\n";
    static const char spaces_and_commas[] =
        "Transfer-Encoding:\t , chunked , \t\r\n\r\n";
    static const char repeated[] = "Transfer-Encoding: chunked, chunked\r\n\r\n";
    CHECK(airdrop_has_chunked_transfer_encoding((const uint8_t *)lower, sizeof(lower) - 1));
    CHECK(airdrop_has_chunked_transfer_encoding((const uint8_t *)upper, sizeof(upper) - 1));
    CHECK(airdrop_has_chunked_transfer_encoding((const uint8_t *)list_after, sizeof(list_after) - 1));
    CHECK(airdrop_has_chunked_transfer_encoding((const uint8_t *)list_before, sizeof(list_before) - 1));
    CHECK(!airdrop_has_chunked_transfer_encoding((const uint8_t *)other_header,
                                                 sizeof(other_header) - 1));
    CHECK(!airdrop_has_chunked_transfer_encoding((const uint8_t *)not_token,
                                                 sizeof(not_token) - 1));
    CHECK(!airdrop_has_chunked_transfer_encoding((const uint8_t *)suffix_token,
                                                 sizeof(suffix_token) - 1));
    CHECK(!airdrop_has_chunked_transfer_encoding((const uint8_t *)gzip_only,
                                                 sizeof(gzip_only) - 1));
    CHECK(!airdrop_has_chunked_transfer_encoding((const uint8_t *)empty_value,
                                                 sizeof(empty_value) - 1));
    CHECK(!airdrop_has_chunked_transfer_encoding((const uint8_t *)bare, sizeof(bare) - 1));
    CHECK(!airdrop_has_chunked_transfer_encoding(NULL, 0));
    CHECK(airdrop_has_chunked_transfer_encoding((const uint8_t *)two_lines,
                                                sizeof(two_lines) - 1));
    CHECK(airdrop_has_chunked_transfer_encoding((const uint8_t *)spaces_and_commas,
                                                sizeof(spaces_and_commas) - 1));
    CHECK(airdrop_has_chunked_transfer_encoding((const uint8_t *)repeated,
                                                sizeof(repeated) - 1));
    return 0;
}

static int test_decode_basic(void)
{
    static const char multi[] = "5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n";
    static const char upper_hex[] = "A\r\n0123456789\r\n0\r\n\r\n";
    static const char extension[] = "5;foo=bar\r\nhello\r\n0\r\n\r\n";
    static const char space_extension[] = "5 \r\nhello\r\n0\r\n\r\n";
    static const char trailers[] =
        "5\r\nhello\r\n0\r\nX-Test: yes\r\nX-Other: no\r\n\r\n";
    uint8_t output[64];
    size_t decoded = 0;
    CHECK(decode_text(multi, output, sizeof(output), &decoded) == AIRDROP_CHUNK_COMPLETE);
    CHECK(decoded == 11 && memcmp(output, "hello world", 11) == 0);
    CHECK(decode_text(upper_hex, output, sizeof(output), &decoded) == AIRDROP_CHUNK_COMPLETE);
    CHECK(decoded == 10 && memcmp(output, "0123456789", 10) == 0);
    CHECK(decode_text(extension, output, sizeof(output), &decoded) == AIRDROP_CHUNK_COMPLETE);
    CHECK(decoded == 5 && memcmp(output, "hello", 5) == 0);
    CHECK(decode_text(space_extension, output, sizeof(output), &decoded) == AIRDROP_CHUNK_COMPLETE);
    CHECK(decoded == 5 && memcmp(output, "hello", 5) == 0);
    CHECK(decode_text(trailers, output, sizeof(output), &decoded) == AIRDROP_CHUNK_COMPLETE);
    CHECK(decoded == 5 && memcmp(output, "hello", 5) == 0);
    return 0;
}

static int test_decode_incremental(void)
{
    static const char wire[] = "4\r\nWiki\r\n5\r\npedia\r\nE\r\n in\r\n\r\nchunks.\r\n0\r\n\r\n";
    const size_t wire_length = sizeof(wire) - 1;
    uint8_t output[64];
    for (size_t prefix = 0; prefix < wire_length; ++prefix) {
        size_t decoded = 4242;
        CHECK(airdrop_chunked_decode((const uint8_t *)wire, prefix, output, sizeof(output),
                                     &decoded) == AIRDROP_CHUNK_INCOMPLETE);
        CHECK(decoded == 4242);
    }
    size_t decoded = 0;
    CHECK(airdrop_chunked_decode((const uint8_t *)wire, wire_length, output, sizeof(output),
                                 &decoded) == AIRDROP_CHUNK_COMPLETE);
    CHECK(decoded == 23);
    CHECK(memcmp(output, "Wikipedia in\r\n\r\nchunks.", 23) == 0);
    return 0;
}

static int test_decode_errors_and_bounds(void)
{
    static const char hello[] = "5\r\nhello\r\n0\r\n\r\n";
    static const char binary[] = "3\r\nA\0B\r\n0\r\n\r\n";
    uint8_t output[64];
    size_t decoded = 4242;

    CHECK(decode_text(hello, output, sizeof(output), &decoded) == AIRDROP_CHUNK_COMPLETE);
    CHECK(decoded == 5);
    decoded = 4242;
    CHECK(decode_text(hello, output, 4, &decoded) == AIRDROP_CHUNK_INVALID);
    CHECK(decoded == 4242);
    CHECK(decode_text(hello, NULL, 0, &decoded) == AIRDROP_CHUNK_INVALID);
    CHECK(decoded == 4242);
    CHECK(decode_text("0\r\n\r\n", NULL, 0, &decoded) == AIRDROP_CHUNK_COMPLETE);
    CHECK(decoded == 0);

    CHECK(airdrop_chunked_decode((const uint8_t *)binary, sizeof(binary) - 1, output,
                                 sizeof(output), &decoded) == AIRDROP_CHUNK_COMPLETE);
    CHECK(decoded == 3 && output[0] == 'A' && output[1] == 0 && output[2] == 'B');

    decoded = 4242;
    CHECK(decode_text("5x\r\nhello\r\n0\r\n\r\n", output, sizeof(output), &decoded) ==
          AIRDROP_CHUNK_INVALID);
    CHECK(decoded == 4242);
    CHECK(decode_text("\r\n0\r\n\r\n", output, sizeof(output), &decoded) ==
          AIRDROP_CHUNK_INVALID);
    CHECK(decode_text("5\r\nhelloX0\r\n\r\n", output, sizeof(output), &decoded) ==
          AIRDROP_CHUNK_INVALID);
    CHECK(decode_text("5\r\nhello\n0\r\n\r\n", output, sizeof(output), &decoded) ==
          AIRDROP_CHUNK_INVALID);
    CHECK(decode_text("FFFFFFFFFFFFFFFFF\r\n", output, sizeof(output), &decoded) ==
          AIRDROP_CHUNK_INVALID);
    CHECK(decode_text("10000000000000000\r\n", output, sizeof(output), &decoded) ==
          AIRDROP_CHUNK_INVALID);
    CHECK(decode_text("5\r\nhel", output, sizeof(output), &decoded) ==
          AIRDROP_CHUNK_INCOMPLETE);
    CHECK(decode_text("5\r\nhello", output, sizeof(output), &decoded) ==
          AIRDROP_CHUNK_INCOMPLETE);
    CHECK(decode_text("5\r\nhello\r\n0\r\n", output, sizeof(output), &decoded) ==
          AIRDROP_CHUNK_INCOMPLETE);
    CHECK(decode_text("5\r\nhello\r\n0\r\nX-Test: yes\r\n", output, sizeof(output), &decoded) ==
          AIRDROP_CHUNK_INCOMPLETE);
    CHECK(decode_text("", output, sizeof(output), &decoded) == AIRDROP_CHUNK_INCOMPLETE);
    CHECK(airdrop_chunked_decode(NULL, 0, output, sizeof(output), &decoded) ==
          AIRDROP_CHUNK_INVALID);
    CHECK(airdrop_chunked_decode((const uint8_t *)hello, sizeof(hello) - 1, output,
                                 sizeof(output), NULL) == AIRDROP_CHUNK_INVALID);
    return 0;
}

static int test_decode_max_body(void)
{
    static uint8_t wire[8224];
    static uint8_t output[8192];
    size_t position = 0;
    memcpy(wire + position, "1000\r\n", 6);
    position += 6;
    memset(wire + position, 'A', 4096);
    position += 4096;
    memcpy(wire + position, "\r\n1000\r\n", 8);
    position += 8;
    memset(wire + position, 'B', 4096);
    position += 4096;
    memcpy(wire + position, "\r\n0\r\n\r\n", 7);
    position += 7;
    CHECK(position == 8213);

    size_t decoded = 0;
    CHECK(airdrop_chunked_decode(wire, position, output, sizeof(output), &decoded) ==
          AIRDROP_CHUNK_COMPLETE);
    CHECK(decoded == 8192);
    CHECK(output[0] == 'A' && output[4095] == 'A' && output[4096] == 'B' &&
          output[8191] == 'B');
    decoded = 4242;
    CHECK(airdrop_chunked_decode(wire, position, output, sizeof(output) - 1, &decoded) ==
          AIRDROP_CHUNK_INVALID);
    CHECK(decoded == 4242);
    return 0;
}

static size_t build_random_chunked_wire(uint8_t *wire, size_t capacity, const uint8_t *payload,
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
    if (5 > capacity - position) {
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
    wire[position++] = '\r';
    wire[position++] = '\n';
    return position;
}

static int test_decode_randomized_wire(void)
{
    static uint8_t payload[2048];
    static uint8_t wire[65536];
    static uint8_t output[2048];
    for (uint32_t seed = 1; seed <= 32; ++seed) {
        test_prng_t rng;
        test_prng_seed(&rng, seed * 2654435761U);
        const size_t length = test_prng_next(&rng) % (sizeof(payload) + 1);
        for (size_t i = 0; i < length; ++i) {
            payload[i] = (uint8_t)test_prng_next(&rng);
        }
        const size_t wire_length =
            build_random_chunked_wire(wire, sizeof(wire), payload, length, &rng);
        CHECK(wire_length != 0);
        if (wire_length == 0) {
            continue;
        }
        size_t decoded = 4242;
        CHECK(airdrop_chunked_decode(wire, wire_length, output, sizeof(output), &decoded) ==
              AIRDROP_CHUNK_COMPLETE);
        CHECK(decoded == length);
        CHECK(length == 0 || memcmp(output, payload, length) == 0);

        if (length > 0) {
            decoded = 4242;
            CHECK(airdrop_chunked_decode(wire, wire_length, output, length - 1, &decoded) ==
                  AIRDROP_CHUNK_INVALID);
            CHECK(decoded == 4242);
        } else {
            decoded = 4242;
            CHECK(airdrop_chunked_decode(wire, wire_length, NULL, 0, &decoded) ==
                  AIRDROP_CHUNK_COMPLETE);
            CHECK(decoded == 0);
        }

        const size_t cuts[] = {0, 1, wire_length / 4, wire_length / 2, wire_length - 1};
        for (size_t i = 0; i < sizeof(cuts) / sizeof(cuts[0]); ++i) {
            decoded = 4242;
            CHECK(airdrop_chunked_decode(wire, cuts[i], output, sizeof(output), &decoded) ==
                  AIRDROP_CHUNK_INCOMPLETE);
            CHECK(decoded == 4242);
        }
    }
    return 0;
}

static int test_decode_extra_bounds(void)
{
    uint8_t output[64];
    size_t decoded = 4242;
    CHECK(decode_text("0;ext=1\r\n\r\n", output, sizeof(output), &decoded) ==
          AIRDROP_CHUNK_COMPLETE);
    CHECK(decoded == 0);
    decoded = 4242;
    CHECK(decode_text("5\r\nhello\r\n0\r\n", output, sizeof(output), &decoded) ==
          AIRDROP_CHUNK_INCOMPLETE);
    CHECK(decoded == 4242);
    decoded = 4242;
    CHECK(decode_text("ffffffffffffffff\r\n", output, sizeof(output), &decoded) ==
          AIRDROP_CHUNK_INVALID);
    CHECK(decoded == 4242);
    decoded = 4242;
    CHECK(airdrop_chunked_decode((const uint8_t *)"5\r\nhello\r\n0\r\n\r\n", 15, NULL, 8,
                                 &decoded) == AIRDROP_CHUNK_INVALID);
    CHECK(decoded == 4242);
    // A complete zero chunk is only complete after the empty trailer line.
    decoded = 0;
    CHECK(airdrop_chunked_decode((const uint8_t *)"0\r\n", 3, output, sizeof(output), &decoded) ==
          AIRDROP_CHUNK_INCOMPLETE);
    CHECK(decoded == 0);
    return 0;
}

static int test_esp32drop_header_first_routes(void)
{
    /* The exact 99-byte Discover header shape captured from iPhone: only
     * headers, no chunked body. ESP32Drop answers from headers alone. */
    static const char discover_header[] =
        "POST /Discover HTTP/1.1\r\n"
        "User-Agent: AirDrop/1.0\r\n"
        "Connection: close\r\n"
        "Transfer-Encoding: chunked\r\n\r\n";
    /* /Ask's real body can be ~129 KiB and is never awaited by upstream. */
    static const char ask_header[] =
        "POST /Ask HTTP/1.1\r\n"
        "User-Agent: AirDrop/1.0\r\n"
        "Transfer-Encoding: chunked\r\n\r\n";
    static const char upload_header[] =
        "POST /Upload HTTP/1.1\r\n"
        "Content-Length: 10\r\n\r\n";
    static const char other_header[] = "GET / HTTP/1.1\r\n\r\n";

    const size_t discover_len = sizeof(discover_header) - 1;
    const size_t ask_len = sizeof(ask_header) - 1;
    const size_t upload_len = sizeof(upload_header) - 1;
    CHECK(discover_len == 99);
    CHECK(airdrop_http_classify_request((const uint8_t *)discover_header, discover_len,
                                        discover_len) == AIRDROP_HTTP_ROUTE_DISCOVER);
    CHECK(airdrop_http_responds_before_body(AIRDROP_HTTP_ROUTE_DISCOVER));
    CHECK(airdrop_http_classify_request((const uint8_t *)ask_header, ask_len, ask_len) ==
          AIRDROP_HTTP_ROUTE_ASK);
    CHECK(airdrop_http_responds_before_body(AIRDROP_HTTP_ROUTE_ASK));
    CHECK(airdrop_http_classify_request((const uint8_t *)upload_header, upload_len,
                                        upload_len) == AIRDROP_HTTP_ROUTE_UPLOAD);
    CHECK(!airdrop_http_responds_before_body(AIRDROP_HTTP_ROUTE_UPLOAD));
    CHECK(airdrop_http_classify_request((const uint8_t *)other_header,
                                        sizeof(other_header) - 1,
                                        sizeof(other_header) - 1) == AIRDROP_HTTP_ROUTE_OTHER);
    CHECK(!airdrop_http_responds_before_body(AIRDROP_HTTP_ROUTE_OTHER));
    /* Incomplete headers or a header length beyond the received prefix must
     * not classify as an early-answer route. */
    CHECK(airdrop_http_classify_request((const uint8_t *)discover_header, discover_len, 0) ==
          AIRDROP_HTTP_ROUTE_OTHER);
    CHECK(airdrop_http_classify_request((const uint8_t *)discover_header, discover_len,
                                        discover_len + 1) == AIRDROP_HTTP_ROUTE_OTHER);
    CHECK(airdrop_http_classify_request(NULL, 0, 0) == AIRDROP_HTTP_ROUTE_OTHER);
    return 0;
}

static int test_route_header_boundaries(void)
{
    static const char ask[] =
        "POST /Ask HTTP/1.1\r\n"
        "User-Agent: AirDrop/1.0\r\n"
        "Transfer-Encoding: chunked\r\n\r\n"
        "chunked-body-is-not-part-of-the-header";
    const size_t total_length = sizeof(ask) - 1;
    const size_t header_length = total_length - strlen("chunked-body-is-not-part-of-the-header");
    CHECK(header_length < total_length);
    CHECK(airdrop_http_classify_request((const uint8_t *)ask, total_length, header_length) ==
          AIRDROP_HTTP_ROUTE_ASK);
    // The request-line prefix "POST /Ask HTTP/1." is 17 bytes. When header_bytes
    // ends anywhere inside it, body bytes must not be used to complete the match.
    for (size_t declared = 1; declared < strlen("POST /Ask HTTP/1."); ++declared) {
        CHECK(airdrop_http_classify_request((const uint8_t *)ask, total_length, declared) ==
              AIRDROP_HTTP_ROUTE_OTHER);
    }
    CHECK(airdrop_http_classify_request((const uint8_t *)ask, total_length, 0) ==
          AIRDROP_HTTP_ROUTE_OTHER);
    CHECK(airdrop_http_classify_request((const uint8_t *)ask, total_length, total_length + 1) ==
          AIRDROP_HTTP_ROUTE_OTHER);

    // A body containing route-like text cannot turn a different request into
    // an AirDrop route, and malformed methods/paths stay OTHER.
    static const char other_with_body[] =
        "POST /Other HTTP/1.1\r\nContent-Length: 25\r\n\r\nPOST /Upload HTTP/1.1\r\n\r\n";
    CHECK(airdrop_http_classify_request((const uint8_t *)other_with_body,
                                        sizeof(other_with_body) - 1,
                                        strlen("POST /Other HTTP/1.1\r\nContent-Length: 25\r\n\r\n")) ==
          AIRDROP_HTTP_ROUTE_OTHER);
    static const char lower_method[] = "post /Ask HTTP/1.1\r\n\r\n";
    CHECK(airdrop_http_classify_request((const uint8_t *)lower_method,
                                        strlen(lower_method), strlen(lower_method)) ==
          AIRDROP_HTTP_ROUTE_OTHER);
    static const char suffix_path[] = "POST /AskX HTTP/1.1\r\n\r\n";
    CHECK(airdrop_http_classify_request((const uint8_t *)suffix_path, strlen(suffix_path),
                                        strlen(suffix_path)) == AIRDROP_HTTP_ROUTE_OTHER);
    static const char http2[] = "POST /Ask HTTP/2.0\r\n\r\n";
    CHECK(airdrop_http_classify_request((const uint8_t *)http2, strlen(http2), strlen(http2)) ==
          AIRDROP_HTTP_ROUTE_OTHER);
    return 0;
}

int main(void)
{
    static const struct {
        const char *name;
        int (*run)(void);
    } tests[] = {
        {"headers", test_headers},
        {"decode_basic", test_decode_basic},
        {"decode_incremental", test_decode_incremental},
        {"decode_errors_and_bounds", test_decode_errors_and_bounds},
        {"decode_max_body", test_decode_max_body},
        {"decode_extra_bounds", test_decode_extra_bounds},
        {"decode_randomized_wire", test_decode_randomized_wire},
        {"esp32drop_header_first_routes", test_esp32drop_header_first_routes},
        {"route_header_boundaries", test_route_header_boundaries},
    };
    size_t failed = 0;
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); ++i) {
        const int result = tests[i].run();
        printf("%s %s\n", result == 0 ? "PASS" : "FAIL", tests[i].name);
        if (result != 0) {
            ++failed;
        }
    }
    return failed == 0 ? 0 : 1;
}
