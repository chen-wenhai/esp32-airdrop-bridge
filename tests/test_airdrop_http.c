#include "airdrop_http.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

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
        {"esp32drop_header_first_routes", test_esp32drop_header_first_routes},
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
