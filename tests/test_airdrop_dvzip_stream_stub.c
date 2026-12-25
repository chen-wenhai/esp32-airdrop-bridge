#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// Exercise the ESP_PLATFORM tinfl state machine with a deterministic fake
// inflater. Real zlib decoding/tinfl correctness is still validated only by
// the target build and real-device run.
#define ESP_PLATFORM 1
#include "../firmware/components/airdrop_protocol/airdrop_dvzip_stream.c"
#include "airdrop_upload.h"

#define FILE_BYTES 70000U

static uint8_t archive[FILE_BYTES + 2048U];
static uint8_t compressed_one[4096U];
static uint8_t compressed_two[4096U];
static uint8_t frame[8192U + 8U];
static uint8_t captured[FILE_BYTES];
static size_t archive_data_offset;
static union {
    uint32_t align;
    uint8_t bytes[32768];
} dict;

typedef struct {
    size_t length;
    uint32_t checksum;
} capture_t;

static bool capture_sink(void *context, const char *name, size_t declared_size,
                         const uint8_t *data, size_t length)
{
    capture_t *capture = (capture_t *)context;
    assert(strcmp(name, "./stream.bin") == 0);
    assert(declared_size == FILE_BYTES);
    assert(length <= sizeof(captured) - capture->length);
    memcpy(captured + capture->length, data, length);
    capture->length += length;
    for (size_t i = 0; i < length; ++i) {
        capture->checksum = (capture->checksum * 33U) ^ data[i];
    }
    return true;
}

static size_t append_header(size_t position, uint32_t mode, uint32_t namesize,
                            uint32_t filesize)
{
    uint8_t *header = archive + position;
    memset(header, 0, 76);
    memcpy(header, "070707", 6);
    char field[16];
    snprintf(field, sizeof(field), "%06o", (unsigned)mode);
    memcpy(header + 18, field, 6);
    snprintf(field, sizeof(field), "%06o", (unsigned)namesize);
    memcpy(header + 59, field, 6);
    snprintf(field, sizeof(field), "%011o", (unsigned)filesize);
    memcpy(header + 65, field, 11);
    return position + 76;
}

static size_t build_archive(void)
{
    static const char name[] = "./stream.bin";
    static const char trailer[] = "TRAILER!!!";
    size_t position = append_header(0, 0100644, sizeof(name), FILE_BYTES);
    memcpy(archive + position, name, sizeof(name));
    position += sizeof(name);
    archive_data_offset = position;
    memset(archive + position, 'Z', FILE_BYTES);
    position += FILE_BYTES;
    position = append_header(position, 0, sizeof(trailer), 0);
    memcpy(archive + position, trailer, sizeof(trailer));
    position += sizeof(trailer);
    memset(archive + position, 0, 16);
    return position + 16;
}

static size_t emit_command(uint8_t *output, size_t capacity, size_t position,
                           size_t count, uint8_t value)
{
    assert(position + 3 <= capacity);
    output[position++] = (uint8_t)(count & 0xffU);
    output[position++] = (uint8_t)((count >> 8) & 0xffU);
    output[position++] = value;
    return position;
}

static size_t encode_fake_zlib(const uint8_t *bytes, size_t length,
                               uint8_t *output, size_t capacity)
{
    size_t encoded_length = 0;
    size_t index = 0;
    while (index < length) {
        size_t run = 1;
        while (index + run < length && bytes[index + run] == bytes[index] &&
               run < 0xffffU) {
            ++run;
        }
        encoded_length = emit_command(output, capacity, encoded_length, run,
                                      bytes[index]);
        index += run;
    }
    return encoded_length;
}

static void test_compressed_stream_and_zero_input_drain(void)
{
    const size_t archive_length = build_archive();
    const size_t split = archive_data_offset + 35000U;
    const size_t length_one = encode_fake_zlib(archive, split, compressed_one,
                                               sizeof(compressed_one));
    const size_t length_two = encode_fake_zlib(
        archive + split, archive_length - split, compressed_two, sizeof(compressed_two));
    size_t frame_length = 0;
    frame[frame_length++] = (uint8_t)(length_one >> 24);
    frame[frame_length++] = (uint8_t)(length_one >> 16);
    frame[frame_length++] = (uint8_t)(length_one >> 8);
    frame[frame_length++] = (uint8_t)length_one;
    memcpy(frame + frame_length, compressed_one, length_one);
    frame_length += length_one;
    frame[frame_length++] = (uint8_t)(length_two >> 24);
    frame[frame_length++] = (uint8_t)(length_two >> 16);
    frame[frame_length++] = (uint8_t)(length_two >> 8);
    frame[frame_length++] = (uint8_t)length_two;
    memcpy(frame + frame_length, compressed_two, length_two);
    frame_length += length_two;

    capture_t capture = {0, 0x12345678U};
    airdrop_cpio_stream_t cpio;
    airdrop_cpio_stream_init(&cpio, capture_sink, &capture, SIZE_MAX);
    airdrop_dvzip_stream_t stream;
    assert(airdrop_dvzip_stream_init(&stream, &cpio, dict.bytes,
                                     sizeof(dict.bytes)) == AIRDROP_UPLOAD_OK);
    assert(!airdrop_dvzip_stream_complete(&stream));

    static const size_t slices[] = {1, 2, 3, 1, 5, 7, 11};
    size_t position = 0;
    size_t slice = 0;
    while (position < frame_length) {
        size_t take = slices[slice++ % (sizeof(slices) / sizeof(slices[0]))];
        if (take > frame_length - position) {
            take = frame_length - position;
        }
        const airdrop_upload_result_t result =
            airdrop_dvzip_stream_feed(&stream, frame + position, take);
        if (result != AIRDROP_UPLOAD_OK) {
            fprintf(stderr, "feed failed at %u take=%u result=%s\n",
                    (unsigned)position, (unsigned)take,
                    airdrop_upload_result_name(result));
            assert(result == AIRDROP_UPLOAD_OK);
        }
        position += take;
    }
    assert(stream.phase == DVZIP_STREAM_HEADER);
    assert(airdrop_dvzip_stream_complete(&stream));
    assert(airdrop_dvzip_stream_finish(&stream) == AIRDROP_UPLOAD_OK);
    assert(airdrop_cpio_stream_finish(&cpio) == AIRDROP_UPLOAD_OK);
    assert(cpio.file_count == 1 && cpio.total_output == FILE_BYTES);
    assert(capture.length == FILE_BYTES);
    assert(memcmp(captured, archive + archive_data_offset, FILE_BYTES) == 0);
    airdrop_dvzip_stream_deinit(&stream);
}

int main(void)
{
    test_compressed_stream_and_zero_input_drain();
    printf("airdrop_dvzip_stream_stub: all checks passed\n");
    return 0;
}
