#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "airdrop_download.h"

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "CHECK failed at line %d: %s\n", __LINE__, #condition); \
        return 1; \
    } \
} while (0)

enum {
    TEST_SOURCE_SIZE = 4096,
};

static uint8_t test_source[TEST_SOURCE_SIZE];
static uint8_t test_record[AIRDROP_FILE_META_RECORD_BYTES];

static uint8_t pattern(size_t index)
{
    return (uint8_t)((index * 73U + 0x5AU) ^ (index >> 5));
}

static void fill_meta(airdrop_file_meta_t *meta, const char *name, uint32_t size)
{
    memset(meta, 0, sizeof(*meta));
    strcpy(meta->name, name);
    meta->size = size;
    for (size_t index = 0; index < AIRDROP_FILE_SHA256_BYTES; ++index) {
        meta->sha256[index] = (uint8_t)(0xA5U ^ (index * 7U));
    }
}

static bool meta_equals(const airdrop_file_meta_t *left,
                        const airdrop_file_meta_t *right)
{
    return strcmp(left->name, right->name) == 0 &&
           left->size == right->size &&
           memcmp(left->sha256, right->sha256, AIRDROP_FILE_SHA256_BYTES) == 0;
}

typedef struct {
    const uint8_t *source;
    uint32_t source_size;
    uint32_t fail_read_at;
    size_t calls;
    uint32_t next_offset;
} mock_read_t;

static bool mock_read(void *context, uint32_t offset, uint8_t *out, size_t length)
{
    mock_read_t *mock = context;
    ++mock->calls;
    if (mock->fail_read_at != 0 && mock->calls >= mock->fail_read_at) {
        return false;
    }
    if (offset != mock->next_offset || length == 0 ||
        offset > mock->source_size || length > (size_t)(mock->source_size - offset)) {
        return false;
    }
    memcpy(out, mock->source + offset, length);
    mock->next_offset = offset + (uint32_t)length;
    return true;
}

typedef struct {
    uint8_t captured[TEST_SOURCE_SIZE];
    size_t length;
    size_t calls;
    size_t fail_at_call;
} capture_t;

static bool capture_emit(void *context, const uint8_t *data, size_t length)
{
    capture_t *capture = context;
    ++capture->calls;
    if (capture->fail_at_call != 0 && capture->calls >= capture->fail_at_call) {
        return false;
    }
    if (length == 0 || length > sizeof(capture->captured) - capture->length) {
        return false;
    }
    memcpy(capture->captured + capture->length, data, length);
    capture->length += length;
    return true;
}

int main(void)
{
    for (size_t index = 0; index < sizeof(test_source); ++index) {
        test_source[index] = pattern(index);
    }

    airdrop_file_meta_t meta;
    fill_meta(&meta, "s3-bridge-demo.bin", 1000);

    // Round-trip the fixed-size persistent catalog record.
    CHECK(airdrop_file_meta_encode(&meta, test_record) == AIRDROP_FILE_OK);
    CHECK(memcmp(test_record, "S3AIRDF1", 8) == 0);
    airdrop_file_meta_t decoded;
    memset(&decoded, 0, sizeof(decoded));
    CHECK(airdrop_file_meta_decode(test_record, sizeof(test_record), &decoded) ==
          AIRDROP_FILE_OK);
    CHECK(meta_equals(&meta, &decoded));

    // Record bounds, magic, version and CRC are enforced.
    CHECK(airdrop_file_meta_decode(test_record, sizeof(test_record) - 1, &decoded) ==
          AIRDROP_FILE_ERR_FORMAT);
    uint8_t damaged[AIRDROP_FILE_META_RECORD_BYTES];
    memcpy(damaged, test_record, sizeof(damaged));
    damaged[17] ^= 0x01;
    CHECK(airdrop_file_meta_decode(damaged, sizeof(damaged), &decoded) ==
          AIRDROP_FILE_ERR_CRC);
    memcpy(damaged, test_record, sizeof(damaged));
    damaged[0] ^= 0x01;
    CHECK(airdrop_file_meta_decode(damaged, sizeof(damaged), &decoded) ==
          AIRDROP_FILE_ERR_FORMAT);
    memcpy(damaged, test_record, sizeof(damaged));
    damaged[8] = 0x02;
    CHECK(airdrop_file_meta_decode(damaged, sizeof(damaged), &decoded) ==
          AIRDROP_FILE_ERR_FORMAT);
    uint8_t blank[AIRDROP_FILE_META_RECORD_BYTES];
    memset(blank, 0xFF, sizeof(blank));
    CHECK(airdrop_file_meta_decode(blank, sizeof(blank), &decoded) ==
          AIRDROP_FILE_ERR_FORMAT);

    // Invalid metadata is rejected before it can be persisted.
    airdrop_file_meta_t invalid = meta;
    invalid.size = 0;
    CHECK(airdrop_file_meta_encode(&invalid, damaged) == AIRDROP_FILE_ERR_SIZE);
    strcpy(invalid.name, "../escape.bin");
    invalid.size = 10;
    CHECK(airdrop_file_meta_encode(&invalid, damaged) == AIRDROP_FILE_ERR_FORMAT);
    strcpy(invalid.name, "a/b.bin");
    CHECK(airdrop_file_meta_encode(&invalid, damaged) == AIRDROP_FILE_ERR_FORMAT);
    invalid.name[0] = '\0';
    CHECK(airdrop_file_meta_encode(&invalid, damaged) == AIRDROP_FILE_ERR_FORMAT);
    memset(invalid.name, 'x', sizeof(invalid.name));
    CHECK(airdrop_file_meta_encode(&invalid, damaged) == AIRDROP_FILE_ERR_FORMAT);
    CHECK(airdrop_file_meta_encode(NULL, damaged) == AIRDROP_FILE_ERR_ARGUMENT);
    CHECK(airdrop_file_meta_encode(&meta, NULL) == AIRDROP_FILE_ERR_ARGUMENT);

    // Bounded streaming crosses many odd-sized chunk boundaries.
    uint8_t scratch[7];
    mock_read_t reader = {.source = test_source, .source_size = sizeof(test_source)};
    capture_t capture;
    memset(&capture, 0, sizeof(capture));
    CHECK(airdrop_file_stream(&meta, scratch, sizeof(scratch),
                              mock_read, &reader, capture_emit, &capture) ==
          AIRDROP_FILE_OK);
    CHECK(capture.length == meta.size);
    CHECK(memcmp(capture.captured, test_source, meta.size) == 0);
    CHECK(reader.next_offset == meta.size);
    CHECK(reader.calls == (meta.size + sizeof(scratch) - 1) / sizeof(scratch));
    CHECK(capture.calls == reader.calls);

    // A read failure is distinct from a sink/cancellation failure.
    reader = (mock_read_t){.source = test_source, .source_size = sizeof(test_source),
                           .fail_read_at = 4};
    memset(&capture, 0, sizeof(capture));
    CHECK(airdrop_file_stream(&meta, scratch, sizeof(scratch),
                              mock_read, &reader, capture_emit, &capture) ==
          AIRDROP_FILE_ERR_READ);
    CHECK(reader.calls == 4);
    CHECK(capture.calls == 3);
    CHECK(capture.length == 21);

    reader = (mock_read_t){.source = test_source, .source_size = sizeof(test_source)};
    memset(&capture, 0, sizeof(capture));
    capture.fail_at_call = 3;
    CHECK(airdrop_file_stream(&meta, scratch, sizeof(scratch),
                              mock_read, &reader, capture_emit, &capture) ==
          AIRDROP_FILE_ERR_SINK);
    CHECK(reader.calls == 3);
    CHECK(capture.calls == 3);
    CHECK(capture.length == 14);

    // Zero scratch/zero size and missing callbacks never start a transfer.
    CHECK(airdrop_file_stream(&meta, scratch, 0, mock_read, &reader,
                              capture_emit, &capture) == AIRDROP_FILE_ERR_ARGUMENT);
    airdrop_file_meta_t empty = meta;
    empty.size = 0;
    CHECK(airdrop_file_stream(&empty, scratch, sizeof(scratch), mock_read, &reader,
                              capture_emit, &capture) == AIRDROP_FILE_ERR_ARGUMENT);
    CHECK(airdrop_file_stream(&meta, scratch, sizeof(scratch), NULL, &reader,
                              capture_emit, &capture) == AIRDROP_FILE_ERR_ARGUMENT);
    CHECK(airdrop_file_stream(&meta, scratch, sizeof(scratch), mock_read, &reader,
                              NULL, &capture) == AIRDROP_FILE_ERR_ARGUMENT);

    // An exact chunk boundary emits no extra zero-length chunk.
    uint8_t exact_scratch[100];
    reader = (mock_read_t){.source = test_source, .source_size = sizeof(test_source)};
    memset(&capture, 0, sizeof(capture));
    CHECK(airdrop_file_stream(&meta, exact_scratch, sizeof(exact_scratch),
                              mock_read, &reader, capture_emit, &capture) ==
          AIRDROP_FILE_OK);
    CHECK(reader.calls == 10);
    CHECK(capture.calls == 10);
    CHECK(capture.length == 1000);

    printf("airdrop_download: all checks passed\n");
    return 0;
}
