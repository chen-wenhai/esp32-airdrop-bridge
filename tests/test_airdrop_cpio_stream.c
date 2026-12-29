#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "airdrop_upload.h"

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "CHECK failed at line %d: %s\n", __LINE__, #condition); \
        return 1; \
    } \
} while (0)

typedef struct {
    uint8_t data[2048];
    size_t length;
    size_t calls;
    bool fail_after_one;
} sink_capture_t;

static bool capture_sink(void *context, const char *name, size_t declared_size,
                         const uint8_t *data, size_t len)
{
    sink_capture_t *capture = context;
    (void)name;
    (void)declared_size;
    ++capture->calls;
    if (capture->fail_after_one) {
        return false;
    }
    if (len > sizeof(capture->data) - capture->length) {
        return false;
    }
    memcpy(capture->data + capture->length, data, len);
    capture->length += len;
    return true;
}

static size_t append_header(uint8_t *out, size_t position, uint32_t mode,
                            uint32_t namesize, uint32_t filesize)
{
    uint8_t *header = out + position;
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

static size_t append_entry(uint8_t *out, size_t position, uint32_t mode,
                           const char *name, size_t data_length, uint8_t seed)
{
    const size_t namesize = strlen(name) + 1;
    position = append_header(out, position, mode, (uint32_t)namesize,
                             (uint32_t)data_length);
    memcpy(out + position, name, namesize);
    position += namesize;
    for (size_t i = 0; i < data_length; ++i) {
        out[position + i] = (uint8_t)(seed + i);
    }
    return position + data_length;
}

static size_t build_archive(uint8_t *out)
{
    size_t position = 0;
    position = append_entry(out, position, 0040755, ".", 0, 0);
    position = append_entry(out, position, 0100644, "sample.bin", 1000, 7);
    const char trailer[] = "TRAILER!!!";
    position = append_header(out, position, 0, (uint32_t)sizeof(trailer), 0);
    memcpy(out + position, trailer, sizeof(trailer));
    position += sizeof(trailer);
    memset(out + position, 0, 16);
    return position + 16;
}

int main(void)
{
    uint8_t archive[2048];
    const size_t archive_length = build_archive(archive);
    sink_capture_t capture = {{0}, 0, 0, false};
    airdrop_cpio_stream_t stream;
    airdrop_cpio_stream_init(&stream, capture_sink, &capture, 1000);

    // Every header/name/payload structure crosses short feed boundaries.
    for (size_t offset = 0; offset < archive_length; offset += 17) {
        size_t length = archive_length - offset < 17 ? archive_length - offset : 17;
        CHECK(airdrop_cpio_stream_feed(&stream, archive + offset, length) == AIRDROP_UPLOAD_OK);
    }
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_OK);
    CHECK(stream.file_count == 1);
    CHECK(strcmp(stream.files[0].name, "sample.bin") == 0);
    CHECK(stream.files[0].size == 1000);
    CHECK(stream.total_output == 1000);
    CHECK(capture.length == 1000);
    CHECK(capture.calls >= 2);
    for (size_t i = 0; i < 1000; ++i) {
        CHECK(capture.data[i] == (uint8_t)(7 + i));
    }

    // A sink failure is reported distinctly and stops further output.
    capture = (sink_capture_t){{0}, 0, 0, true};
    airdrop_cpio_stream_init(&stream, capture_sink, &capture, 2000);
    CHECK(airdrop_cpio_stream_feed(&stream, archive, archive_length) == AIRDROP_UPLOAD_ERR_SINK);
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_ERR_CORRUPT);

    // Output bound is enforced before writing beyond the declared file size.
    capture = (sink_capture_t){{0}, 0, 0, false};
    airdrop_cpio_stream_init(&stream, capture_sink, &capture, 999);
    CHECK(airdrop_cpio_stream_feed(&stream, archive, archive_length) == AIRDROP_UPLOAD_ERR_TOO_LARGE);

    // A trailer ending exactly at the input end (no trailing CPIO padding) is
    // complete, while removing the trailer entry entirely is truncated.
    capture = (sink_capture_t){{0}, 0, 0, false};
    airdrop_cpio_stream_init(&stream, capture_sink, &capture, 1000);
    CHECK(airdrop_cpio_stream_feed(&stream, archive, archive_length - 16) == AIRDROP_UPLOAD_OK);
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_OK);
    capture = (sink_capture_t){{0}, 0, 0, false};
    airdrop_cpio_stream_init(&stream, capture_sink, &capture, 1000);
    CHECK(airdrop_cpio_stream_feed(&stream, archive,
                                   archive_length - 16 - (76 + (int)sizeof("TRAILER!!!"))) ==
          AIRDROP_UPLOAD_OK);
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_ERR_TRUNCATED);
    uint8_t bad[2048];
    build_archive(bad);
    bad[0] = '8';
    airdrop_cpio_stream_init(&stream, capture_sink, &capture, 1000);
    CHECK(airdrop_cpio_stream_feed(&stream, bad, 76) == AIRDROP_UPLOAD_ERR_CORRUPT);

    printf("airdrop_cpio_stream: all checks passed\n");
    return 0;
}
