#include "airdrop_dvzip_stream.h"
#include "airdrop_upload.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "puff.h"
#include "test_prng.h"
#include "upload_fixtures.inc"

static int failures;

#define CHECK(condition)                                                                         \
    do {                                                                                         \
        if (!(condition)) {                                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                          \
            ++failures;                                                                          \
        }                                                                                        \
    } while (0)

// Host inflate adapter for the whole-buffer decoder. Like test_airdrop_upload,
// puff skips the 2-byte zlib header and does not verify the trailing Adler-32;
// the target ESP-IDF build validates the real zlib stream with ROM tinfl.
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

static void put_be32(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value >> 24);
    out[1] = (uint8_t)(value >> 16);
    out[2] = (uint8_t)(value >> 8);
    out[3] = (uint8_t)value;
}

static size_t append_stored(uint8_t *wire, size_t position, const uint8_t *data, size_t length)
{
    put_be32(wire + position, UINT32_C(0x80000000) | (uint32_t)length);
    memcpy(wire + position + 4, data, length);
    return position + 4 + length;
}

static void fill_pattern(uint8_t *data, size_t length, uint32_t seed)
{
    for (size_t i = 0; i < length; ++i) {
        data[i] = (uint8_t)((i * seed + 7U) ^ (i >> 8));
    }
}

static void test_dvzip_mixed_records_and_terminator(void)
{
    static uint8_t wire[300000];
    static uint8_t output[300000];
    size_t position = 0;
    static const uint8_t hello[] = "HELLO";
    static const uint8_t world[] = "WORLD";
    position = append_stored(wire, position, hello, sizeof(hello) - 1);
    memcpy(wire + position, fixture_dvzip_compressed, sizeof(fixture_dvzip_compressed));
    position += sizeof(fixture_dvzip_compressed);
    position = append_stored(wire, position, world, sizeof(world) - 1);
    put_be32(wire + position, 0);
    position += 4;
    memset(wire + position, 0, 16);
    position += 16;

    static uint8_t expected[5 + sizeof(fixture_cpio) + 5];
    memcpy(expected, hello, 5);
    memcpy(expected + 5, fixture_cpio, sizeof(fixture_cpio));
    memcpy(expected + 5 + sizeof(fixture_cpio), world, 5);

    size_t decoded = 4242;
    CHECK(airdrop_dvzip_decode(wire, position, output, sizeof(output), &decoded, host_inflate) ==
          AIRDROP_UPLOAD_OK);
    CHECK(decoded == sizeof(expected));
    CHECK(memcmp(output, expected, sizeof(expected)) == 0);

    CHECK(airdrop_dvzip_decode(wire, position, output, sizeof(expected), &decoded,
                               host_inflate) == AIRDROP_UPLOAD_OK);
    CHECK(decoded == sizeof(expected));
    decoded = 4242;
    CHECK(airdrop_dvzip_decode(wire, position, output, sizeof(expected) - 1, &decoded,
                               host_inflate) == AIRDROP_UPLOAD_ERR_TOO_LARGE);
    CHECK(decoded == 4242);

    // A lone zero record with zero padding is an empty valid stream.
    static const uint8_t zero_record[12] = {0};
    decoded = 4242;
    CHECK(airdrop_dvzip_decode(zero_record, sizeof(zero_record), output, sizeof(output), &decoded,
                               host_inflate) == AIRDROP_UPLOAD_OK);
    CHECK(decoded == 0);

    // Trailing non-zero bytes after a zero record are not padding.
    static const uint8_t bad_padding[] = {0, 0, 0, 0, 0, 0, 0, 0, 1};
    decoded = 4242;
    CHECK(airdrop_dvzip_decode(bad_padding, sizeof(bad_padding), output, sizeof(output), &decoded,
                               host_inflate) == AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(decoded == 4242);

    // A partial trailing record header is truncated for every 1..3 byte tail.
    for (size_t tail = 1; tail <= 3; ++tail) {
        uint8_t frame[4 + 5 + 3];
        size_t used = append_stored(frame, 0, hello, 5);
        memset(frame + used, 0x11, tail);
        decoded = 4242;
        CHECK(airdrop_dvzip_decode(frame, used + tail, output, sizeof(output), &decoded,
                                   host_inflate) == AIRDROP_UPLOAD_ERR_TRUNCATED);
        CHECK(decoded == 4242);
    }

    // Invalid arguments and empty input.
    CHECK(airdrop_dvzip_decode(NULL, 4, output, sizeof(output), &decoded, host_inflate) ==
          AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(airdrop_dvzip_decode(wire, 0, output, sizeof(output), &decoded, host_inflate) ==
          AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(airdrop_dvzip_decode(wire, position, NULL, sizeof(output), &decoded, host_inflate) ==
          AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(airdrop_dvzip_decode(wire, position, output, sizeof(output), NULL, host_inflate) ==
          AIRDROP_UPLOAD_ERR_CORRUPT);
}

static void test_dvzip_large_compressed_record(void)
{
    static uint8_t output[262144];
    static const size_t payload_size = 262144;
    size_t decoded = 4242;
    CHECK(airdrop_dvzip_decode(fixture_dvzip_large_compressed,
                               sizeof(fixture_dvzip_large_compressed), output, sizeof(output),
                               &decoded, host_inflate) == AIRDROP_UPLOAD_OK);
    CHECK(decoded == payload_size);
    if (decoded == payload_size) {
        bool matches = true;
        for (size_t i = 0; i < payload_size; ++i) {
            if (output[i] != (uint8_t)(i & 0xffU)) {
                matches = false;
                break;
            }
        }
        CHECK(matches);
    }
    decoded = 4242;
    CHECK(airdrop_dvzip_decode(fixture_dvzip_large_compressed,
                               sizeof(fixture_dvzip_large_compressed), output,
                               sizeof(output) - 1, &decoded, host_inflate) ==
          AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(decoded == 4242);
}

static void test_dvzip_stored_record_size_matrix(void)
{
    static const size_t sizes[] = {4096, 65536, 131072, 262144};
    static uint8_t pattern[262144];
    static uint8_t wire[262144 + 4];
    static uint8_t output[262144];
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        const size_t size = sizes[i];
        fill_pattern(pattern, size, (uint32_t)(i + 17U));
        const size_t encoded = append_stored(wire, 0, pattern, size);
        size_t decoded = 4242;
        CHECK(airdrop_dvzip_decode(wire, encoded, output, sizeof(output), &decoded,
                                   host_inflate) == AIRDROP_UPLOAD_OK);
        CHECK(decoded == size);
        CHECK(memcmp(output, pattern, size) == 0);
        decoded = 4242;
        CHECK(airdrop_dvzip_decode(wire, encoded, output, size, &decoded, host_inflate) ==
              AIRDROP_UPLOAD_OK);
        CHECK(decoded == size);
        decoded = 4242;
        CHECK(airdrop_dvzip_decode(wire, encoded, output, size - 1, &decoded, host_inflate) ==
              AIRDROP_UPLOAD_ERR_TOO_LARGE);
        CHECK(decoded == 4242);
        // Truncating any of the 4 header bytes or the payload is an error.
        decoded = 4242;
        CHECK(airdrop_dvzip_decode(wire, 3, output, sizeof(output), &decoded, host_inflate) ==
              AIRDROP_UPLOAD_ERR_TRUNCATED);
        CHECK(airdrop_dvzip_decode(wire, encoded - 1, output, sizeof(output), &decoded,
                                   host_inflate) == AIRDROP_UPLOAD_ERR_TRUNCATED);
    }
}

static size_t odc_header(uint8_t *out, unsigned inode, unsigned mode, unsigned namesize,
                         size_t data_size)
{
    char header[80];
    const int length = snprintf(header, sizeof(header),
                                "070707000000%06o%06o000000000000000001000000"
                                "00000000000%06o%011o",
                                inode, mode, namesize, (unsigned)data_size);
    CHECK(length == 76);
    if (length != 76) {
        return 0;
    }
    memcpy(out, header, 76);
    return 76;
}

static size_t append_odc_entry(uint8_t *out, size_t position, const char *name, unsigned mode,
                               const uint8_t *data, size_t length)
{
    const size_t namesize = strlen(name) + 1U;
    const size_t header_bytes = odc_header(out + position, mode == 0 ? 0 : 2, mode,
                                           (unsigned)namesize, length);
    if (header_bytes == 0) {
        return 0;
    }
    position += header_bytes;
    memcpy(out + position, name, namesize);
    position += namesize;
    if (length != 0) {
        memcpy(out + position, data, length);
        position += length;
    }
    return position;
}

#define STREAM_FILE_BYTES 470000U
static uint8_t stream_payload[STREAM_FILE_BYTES];
static uint8_t stream_archive[STREAM_FILE_BYTES + 512U];
static uint8_t stream_wire[STREAM_FILE_BYTES + 1024U];
static uint8_t stream_captured[STREAM_FILE_BYTES];
static size_t stream_archive_length;
static union {
    uint32_t align;
    uint8_t bytes[32768];
} stream_dict;

typedef struct {
    uint8_t *data;
    size_t capacity;
    size_t length;
    size_t calls;
    bool fail;
} stream_capture_t;

static bool capture_sink(void *context, const char *name, size_t declared_size,
                         const uint8_t *data, size_t length)
{
    stream_capture_t *capture = context;
    if (capture->fail || name == NULL || strcmp(name, "./stream-big.bin") != 0 ||
        declared_size != STREAM_FILE_BYTES) {
        return false;
    }
    if (length > capture->capacity - capture->length) {
        return false;
    }
    if (length != 0) {
        memcpy(capture->data + capture->length, data, length);
        capture->length += length;
        ++capture->calls;
    }
    return true;
}

static size_t build_stream_archive(void)
{
    static const char trailer[] = "TRAILER!!!";
    size_t position = 0;
    uint8_t directory_header[80];
    const size_t directory_header_bytes = odc_header(directory_header, 1, 0040755, 2, 0);
    CHECK(directory_header_bytes == 76); // "$header" + ".\0" is emitted below
    memcpy(stream_archive + position, directory_header, directory_header_bytes);
    position += directory_header_bytes;
    stream_archive[position++] = '.';
    stream_archive[position++] = '\0';
    position = append_odc_entry(stream_archive, position, "./stream-big.bin", 0100644,
                                stream_payload, STREAM_FILE_BYTES);
    CHECK(position != 0);
    const size_t trailer_header = odc_header(stream_archive + position, 0, 0, sizeof(trailer), 0);
    CHECK(trailer_header == 76);
    position += trailer_header;
    memcpy(stream_archive + position, trailer, sizeof(trailer));
    position += sizeof(trailer);
    memset(stream_archive + position, 0, 16);
    stream_archive_length = position + 16;
    return stream_archive_length;
}

static size_t encode_stream_records(bool terminator)
{
    static const size_t block_sizes[] = {4096U, 65536U, 131072U, 262144U};
    size_t source = 0;
    size_t output = 0;
    size_t block = 0;
    while (source < stream_archive_length) {
        size_t count;
        if (block < sizeof(block_sizes) / sizeof(block_sizes[0])) {
            count = block_sizes[block];
        } else {
            count = stream_archive_length - source;
        }
        if (count > stream_archive_length - source) {
            count = stream_archive_length - source;
        }
        put_be32(stream_wire + output, UINT32_C(0x80000000) | (uint32_t)count);
        output += 4;
        memcpy(stream_wire + output, stream_archive + source, count);
        output += count;
        source += count;
        ++block;
    }
    if (terminator) {
        put_be32(stream_wire + output, 0);
        output += 4;
    }
    return output;
}

static void run_stream_variant(bool terminator, uint32_t seed)
{
    const size_t archive_length = build_stream_archive();
    CHECK(archive_length > 4096U + 65536U + 131072U + 262144U);
    const size_t wire_length = encode_stream_records(terminator);
    stream_capture_t capture = {stream_captured, sizeof(stream_captured), 0, 0, false};
    airdrop_cpio_stream_t cpio;
    airdrop_cpio_stream_init(&cpio, capture_sink, &capture, STREAM_FILE_BYTES);
    airdrop_dvzip_stream_t stream;
    CHECK(airdrop_dvzip_stream_init(&stream, &cpio, stream_dict.bytes,
                                    sizeof(stream_dict.bytes)) == AIRDROP_UPLOAD_OK);
    test_prng_t rng;
    test_prng_seed(&rng, seed);
    size_t position = 0;
    while (position < wire_length) {
        const size_t remaining = wire_length - position;
        const size_t slice = test_prng_range(&rng, 1, remaining < 251 ? remaining : 251);
        const airdrop_upload_result_t result =
            airdrop_dvzip_stream_feed(&stream, stream_wire + position, slice);
        CHECK(result == AIRDROP_UPLOAD_OK);
        if (result != AIRDROP_UPLOAD_OK) {
            break;
        }
        position += slice;
    }
    CHECK(airdrop_dvzip_stream_complete(&stream));
    CHECK(airdrop_dvzip_stream_finish(&stream) == AIRDROP_UPLOAD_OK);
    CHECK(airdrop_cpio_stream_finish(&cpio) == AIRDROP_UPLOAD_OK);
    CHECK(cpio.file_count == 1 && cpio.total_output == STREAM_FILE_BYTES);
    CHECK(strcmp(cpio.files[0].name, "./stream-big.bin") == 0);
    CHECK(capture.length == STREAM_FILE_BYTES);
    CHECK(capture.calls > 0);
    CHECK(memcmp(capture.data, stream_payload, STREAM_FILE_BYTES) == 0);
    airdrop_dvzip_stream_deinit(&stream);
    // Repeated deinit must stay harmless.
    airdrop_dvzip_stream_deinit(&stream);
}

static void test_stream_errors_and_init_validation(void)
{
    static uint8_t small_wire[4 + sizeof(fixture_cpio) + 8];
    size_t used = append_stored(small_wire, 0, fixture_cpio, sizeof(fixture_cpio));
    put_be32(small_wire + used, 0);
    used += 4;
    small_wire[used++] = 0x7f;

    airdrop_cpio_stream_t cpio;
    airdrop_dvzip_stream_t stream;
    airdrop_cpio_stream_init(&cpio, NULL, NULL, SIZE_MAX);
    CHECK(airdrop_dvzip_stream_init(&stream, &cpio, stream_dict.bytes,
                                    sizeof(stream_dict.bytes)) == AIRDROP_UPLOAD_OK);
    CHECK(airdrop_dvzip_stream_feed(&stream, small_wire, used) ==
          AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(airdrop_dvzip_stream_finish(&stream) == AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(!airdrop_dvzip_stream_complete(&stream));
    // ERROR is sticky until reinitialized.
    static const uint8_t zero[4] = {0};
    CHECK(airdrop_dvzip_stream_feed(&stream, zero, sizeof(zero)) ==
          AIRDROP_UPLOAD_ERR_CORRUPT);
    airdrop_dvzip_stream_deinit(&stream);

    // Missing zero terminator after a complete stored block is accepted by
    // finish()/complete(), matching the target's missing-chunk-terminator path.
    uint8_t padded_cpio[sizeof(fixture_cpio) + 16];
    memcpy(padded_cpio, fixture_cpio, sizeof(fixture_cpio));
    memset(padded_cpio + sizeof(fixture_cpio), 0, 16);
    uint8_t no_terminator[4 + sizeof(padded_cpio)];
    const size_t no_terminator_len =
        append_stored(no_terminator, 0, padded_cpio, sizeof(padded_cpio));
    airdrop_cpio_stream_init(&cpio, NULL, NULL, SIZE_MAX);
    CHECK(airdrop_dvzip_stream_init(&stream, &cpio, stream_dict.bytes,
                                    sizeof(stream_dict.bytes)) == AIRDROP_UPLOAD_OK);
    CHECK(airdrop_dvzip_stream_feed(&stream, no_terminator, no_terminator_len) ==
          AIRDROP_UPLOAD_OK);
    CHECK(airdrop_dvzip_stream_complete(&stream));
    CHECK(airdrop_dvzip_stream_finish(&stream) == AIRDROP_UPLOAD_OK);
    airdrop_dvzip_stream_deinit(&stream);

    // Truncated stored block must not report complete.
    static const uint8_t truncated[] = {0x80, 0, 0, 5, 1, 2};
    airdrop_cpio_stream_init(&cpio, NULL, NULL, SIZE_MAX);
    CHECK(airdrop_dvzip_stream_init(&stream, &cpio, stream_dict.bytes,
                                    sizeof(stream_dict.bytes)) == AIRDROP_UPLOAD_OK);
    CHECK(airdrop_dvzip_stream_feed(&stream, truncated, sizeof(truncated)) ==
          AIRDROP_UPLOAD_OK);
    CHECK(!airdrop_dvzip_stream_complete(&stream));
    CHECK(airdrop_dvzip_stream_finish(&stream) == AIRDROP_UPLOAD_ERR_TRUNCATED);
    airdrop_dvzip_stream_deinit(&stream);

    airdrop_dvzip_stream_deinit(NULL);
    airdrop_cpio_stream_init(&cpio, NULL, NULL, SIZE_MAX);
    CHECK(airdrop_dvzip_stream_init(NULL, &cpio, stream_dict.bytes,
                                    sizeof(stream_dict.bytes)) == AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(airdrop_dvzip_stream_init(&stream, NULL, stream_dict.bytes,
                                    sizeof(stream_dict.bytes)) == AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(airdrop_dvzip_stream_init(&stream, &cpio, NULL,
                                    sizeof(stream_dict.bytes)) == AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(airdrop_dvzip_stream_init(&stream, &cpio, stream_dict.bytes,
                                    32767U) == AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(airdrop_dvzip_stream_init(&stream, &cpio, stream_dict.bytes,
                                    32769U) == AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(airdrop_dvzip_stream_init(&stream, &cpio, stream_dict.bytes + 1U,
                                    sizeof(stream_dict.bytes)) == AIRDROP_UPLOAD_ERR_CORRUPT);
}

int main(void)
{
    for (size_t i = 0; i < STREAM_FILE_BYTES; ++i) {
        stream_payload[i] = (uint8_t)(((i * 53U + 11U) ^ (i >> 8)) & 0xffU);
    }
    test_dvzip_mixed_records_and_terminator();
    test_dvzip_large_compressed_record();
    test_dvzip_stored_record_size_matrix();
    run_stream_variant(true, 0x5eed1234U);
    run_stream_variant(false, 0x13579bdfU);
    test_stream_errors_and_init_validation();
    if (failures != 0) {
        printf("airdrop_dvzip: %d failure(s)\n", failures);
        return 1;
    }
    printf("airdrop_dvzip: all checks passed\n");
    return 0;
}
