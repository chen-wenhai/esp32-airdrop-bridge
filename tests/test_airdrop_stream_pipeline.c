#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "airdrop_chunk_stream.h"
#include "airdrop_dvzip_stream.h"
#include "airdrop_relay.h"
#include "airdrop_upload.h"

#define PAYLOAD_BYTES 180000U

static uint8_t archive_bytes[PAYLOAD_BYTES + 4096U];
static uint8_t payload_bytes[PAYLOAD_BYTES];
static uint8_t encoded_bytes[PAYLOAD_BYTES + 8192U];
static uint8_t chunked_bytes[PAYLOAD_BYTES * 2U + 8192U];
static uint8_t captured_bytes[PAYLOAD_BYTES];
static union {
    uint32_t align;
    uint8_t bytes[32768];
} dictionary;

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
                           const char *name, const uint8_t *data, size_t length)
{
    const size_t namesize = strlen(name) + 1;
    position = append_header(out, position, mode, (uint32_t)namesize,
                             (uint32_t)length);
    memcpy(out + position, name, namesize);
    position += namesize;
    if (length != 0) {
        memcpy(out + position, data, length);
        position += length;
    }
    return position;
}

static size_t build_archive(void)
{
    static const uint8_t sidecar[] = {0xde, 0xad, 0xbe, 0xef, 0x01};
    static const char trailer[] = "TRAILER!!!";
    size_t position = 0;
    position = append_entry(archive_bytes, position, 0040755, ".", NULL, 0);
    position = append_entry(archive_bytes, position, 0100644, "._photo.bin",
                            sidecar, sizeof(sidecar));
    position = append_entry(archive_bytes, position, 0100644, "./photo.bin",
                            payload_bytes, sizeof(payload_bytes));
    position = append_header(archive_bytes, position, 0, sizeof(trailer), 0);
    memcpy(archive_bytes + position, trailer, sizeof(trailer));
    position += sizeof(trailer);
    memset(archive_bytes + position, 0, 16);
    return position + 16;
}

static size_t build_stored_dvzip(size_t archive_length)
{
    static const size_t block_sizes[] = {5, 4096, 17, 8192, 1, 65536};
    size_t source = 0;
    size_t output = 0;
    size_t block = 0;
    while (source < archive_length) {
        size_t count = block_sizes[block++ % (sizeof(block_sizes) / sizeof(block_sizes[0]))];
        if (count > archive_length - source) {
            count = archive_length - source;
        }
        const uint32_t header = UINT32_C(0x80000000) | (uint32_t)count;
        encoded_bytes[output++] = (uint8_t)(header >> 24);
        encoded_bytes[output++] = (uint8_t)(header >> 16);
        encoded_bytes[output++] = (uint8_t)(header >> 8);
        encoded_bytes[output++] = (uint8_t)header;
        memcpy(encoded_bytes + output, archive_bytes + source, count);
        output += count;
        source += count;
    }
    memset(encoded_bytes + output, 0, 8);
    return output + 8;
}

static size_t build_chunked(size_t encoded_length)
{
    static const size_t chunk_sizes[] = {1, 7, 3, 257, 64, 4096, 2, 17, 1024, 5};
    size_t input = 0;
    size_t output = 0;
    size_t chunk = 0;
    while (input < encoded_length) {
        size_t count = chunk_sizes[chunk++ % (sizeof(chunk_sizes) / sizeof(chunk_sizes[0]))];
        if (count > encoded_length - input) {
            count = encoded_length - input;
        }
        output += (size_t)snprintf((char *)chunked_bytes + output,
                                   sizeof(chunked_bytes) - output, "%x\r\n",
                                   (unsigned)count);
        memcpy(chunked_bytes + output, encoded_bytes + input, count);
        output += count;
        chunked_bytes[output++] = '\r';
        chunked_bytes[output++] = '\n';
        input += count;
    }
    static const char final_chunk[] = "0\r\n\r\n";
    memcpy(chunked_bytes + output, final_chunk, sizeof(final_chunk) - 1U);
    return output + sizeof(final_chunk) - 1U;
}

typedef struct {
    airdrop_relay_t *relay;
    uint8_t *capture;
    size_t capacity;
    size_t length;
    size_t declared_size;
    char name[64];
    bool started;
    bool fail;
} sink_context_t;

static bool drain_relay_into(sink_context_t *sink, size_t limit)
{
    uint8_t scratch[61];
    size_t remaining = limit;
    while (remaining != 0) {
        const size_t request = remaining < sizeof(scratch) ? remaining : sizeof(scratch);
        size_t count = 0;
        const airdrop_relay_result_t result =
            airdrop_relay_read(sink->relay, scratch, request, &count);
        if (result == AIRDROP_RELAY_WOULD_BLOCK || result == AIRDROP_RELAY_END) {
            return true;
        }
        assert(result == AIRDROP_RELAY_OK);
        assert(count <= sink->capacity - sink->length);
        memcpy(sink->capture + sink->length, scratch, count);
        sink->length += count;
        remaining -= count;
    }
    return true;
}

static bool pipeline_sink(void *context, const char *name, size_t declared_size,
                          const uint8_t *data, size_t length)
{
    sink_context_t *sink = (sink_context_t *)context;
    if (sink->fail || name == NULL || (length != 0 && data == NULL)) {
        return false;
    }
    const char *base = name[0] == '.' && name[1] == '/' ? name + 2 : name;
    if (base[0] == '.' && base[1] == '_') {
        return true;
    }
    const char *slash = strchr(base, '/');
    if (slash != NULL || base[0] == '\0' || length > declared_size) {
        return false;
    }
    if (!sink->started) {
        assert(strlen(base) < sizeof(sink->name));
        strcpy(sink->name, base);
        sink->declared_size = declared_size;
        assert(airdrop_relay_set_file(sink->relay, base, (uint32_t)declared_size) ==
               AIRDROP_RELAY_OK);
        sink->started = true;
    } else if (strcmp(sink->name, base) != 0 || sink->declared_size != declared_size) {
        return false;
    }
    size_t offset = 0;
    while (offset < length) {
        size_t written = 0;
        const airdrop_relay_result_t result =
            airdrop_relay_write(sink->relay, data + offset, length - offset, &written);
        if (result == AIRDROP_RELAY_OK) {
            offset += written;
        } else if (result == AIRDROP_RELAY_WOULD_BLOCK) {
            // Simulate a slow consumer making bounded progress to open space.
            if (!drain_relay_into(sink, 37) || sink->relay->buffered == sink->relay->capacity) {
                return false;
            }
        } else {
            return false;
        }
    }
    return true;
}

typedef struct {
    airdrop_dvzip_stream_t *dvzip;
} emit_context_t;

static bool emit_to_dvzip(void *context, const uint8_t *data, size_t length)
{
    emit_context_t *emit = (emit_context_t *)context;
    return airdrop_dvzip_stream_feed(emit->dvzip, data, length) == AIRDROP_UPLOAD_OK;
}

static void test_full_pipeline(void)
{
    for (size_t i = 0; i < sizeof(payload_bytes); ++i) {
        payload_bytes[i] = (uint8_t)((i * 31U + (i >> 8) * 17U + 7U) & 0xffU);
    }
    const size_t archive_length = build_archive();
    const size_t encoded_length = build_stored_dvzip(archive_length);
    const size_t wire_length = build_chunked(encoded_length);

    uint8_t ring[64];
    airdrop_relay_t relay;
    assert(airdrop_relay_init(&relay, ring, sizeof(ring)) == AIRDROP_RELAY_OK);
    assert(airdrop_relay_start_upload(&relay) == AIRDROP_RELAY_OK);

    sink_context_t sink = {
        .relay = &relay,
        .capture = captured_bytes,
        .capacity = sizeof(captured_bytes),
    };
    airdrop_cpio_stream_t cpio;
    airdrop_cpio_stream_init(&cpio, pipeline_sink, &sink, SIZE_MAX);
    airdrop_dvzip_stream_t dvzip;
    assert(airdrop_dvzip_stream_init(&dvzip, &cpio, dictionary.bytes,
                                     sizeof(dictionary.bytes)) == AIRDROP_UPLOAD_OK);
    airdrop_chunk_stream_t chunks;
    airdrop_chunk_stream_init(&chunks);
    emit_context_t emit = {.dvzip = &dvzip};

    static const size_t slice_sizes[] = {1, 2, 3, 5, 11, 31, 257};
    size_t offset = 0;
    size_t slice = 0;
    while (offset < wire_length) {
        size_t take = slice_sizes[slice++ % (sizeof(slice_sizes) / sizeof(slice_sizes[0]))];
        if (take > wire_length - offset) {
            take = wire_length - offset;
        }
        const bool ok = airdrop_chunk_stream_feed(&chunks, chunked_bytes + offset, take,
                                                  emit_to_dvzip, &emit);
        if (!ok) {
            fprintf(stderr, "pipeline failed at wire offset %u\n", (unsigned)offset);
            assert(ok);
        }
        assert(relay.buffered <= sizeof(ring));
        offset += take;
    }
    assert(airdrop_chunk_stream_done(&chunks));
    assert(airdrop_dvzip_stream_complete(&dvzip));
    assert(airdrop_dvzip_stream_finish(&dvzip) == AIRDROP_UPLOAD_OK);
    assert(airdrop_cpio_stream_finish(&cpio) == AIRDROP_UPLOAD_OK);
    assert(cpio.file_count == 2);
    assert(sink.started && strcmp(sink.name, "photo.bin") == 0);
    assert(sink.declared_size == sizeof(payload_bytes));
    assert(relay.state == AIRDROP_RELAY_STREAMING);
    assert(relay.received == sizeof(payload_bytes));
    assert(airdrop_relay_finish(&relay) == AIRDROP_RELAY_OK);
    assert(relay.state == AIRDROP_RELAY_DRAINING);

    // Drain everything that backpressure left in the bounded ring.
    while (sink.length < sizeof(captured_bytes)) {
        const size_t request =
            sizeof(captured_bytes) - sink.length < 211 ? sizeof(captured_bytes) - sink.length : 211;
        size_t count = 0;
        const airdrop_relay_result_t result =
            airdrop_relay_read(&relay, captured_bytes + sink.length, request, &count);
        assert(result == AIRDROP_RELAY_OK);
        sink.length += count;
    }
    size_t count = 0;
    assert(airdrop_relay_read(&relay, captured_bytes, 1, &count) == AIRDROP_RELAY_END);
    assert(relay.state == AIRDROP_RELAY_COMPLETE);
    assert(relay.buffered == 0);
    assert(relay.delivered == sizeof(payload_bytes));
    assert(memcmp(captured_bytes, payload_bytes, sizeof(payload_bytes)) == 0);
    airdrop_dvzip_stream_deinit(&dvzip);
}

typedef struct {
    uint8_t output[32];
    size_t length;
    bool reject;
} chunk_capture_t;

static bool capture_chunk(void *context, const uint8_t *data, size_t length)
{
    chunk_capture_t *capture = (chunk_capture_t *)context;
    if (capture->reject || length > sizeof(capture->output) - capture->length) {
        return false;
    }
    memcpy(capture->output + capture->length, data, length);
    capture->length += length;
    return true;
}

static void test_chunk_stream_edges(void)
{
    static const char encoded[] =
        "4\r\nWiki\r\n5;ext=1\r\npedia\r\n0\r\nX-Test: yes\r\n\r\n";
    airdrop_chunk_stream_t stream;
    chunk_capture_t capture = {{0}, 0, false};
    airdrop_chunk_stream_init(&stream);
    for (size_t i = 0; i < sizeof(encoded) - 1; ++i) {
        assert(airdrop_chunk_stream_feed(&stream, (const uint8_t *)encoded + i, 1,
                                         capture_chunk, &capture));
    }
    assert(airdrop_chunk_stream_done(&stream));
    assert(capture.length == 9 && memcmp(capture.output, "Wikipedia", 9) == 0);

    airdrop_chunk_stream_init(&stream);
    capture = (chunk_capture_t){{0}, 0, false};
    assert(!airdrop_chunk_stream_feed(&stream, (const uint8_t *)"z\r\n", 3,
                                      capture_chunk, &capture));
    assert(!airdrop_chunk_stream_done(&stream));
    assert(strcmp(airdrop_chunk_stream_error(&stream), "malformed_chunked_body") == 0);

    airdrop_chunk_stream_init(&stream);
    capture = (chunk_capture_t){{0}, 0, false};
    assert(airdrop_chunk_stream_feed(&stream, (const uint8_t *)"3\r\nabc\r\n", 8,
                                     capture_chunk, &capture));
    assert(!airdrop_chunk_stream_done(&stream));
    assert(capture.length == 3);

    airdrop_chunk_stream_init(&stream);
    capture = (chunk_capture_t){{0}, 0, true};
    assert(!airdrop_chunk_stream_feed(&stream, (const uint8_t *)"1\r\na\r\n0\r\n\r\n", 12,
                                      capture_chunk, &capture));
}

static void test_dvzip_edges(void)
{
    airdrop_cpio_stream_t cpio;
    airdrop_cpio_stream_init(&cpio, NULL, NULL, SIZE_MAX);
    airdrop_dvzip_stream_t dvzip;
    assert(airdrop_dvzip_stream_init(&dvzip, &cpio, dictionary.bytes,
                                     sizeof(dictionary.bytes)) == AIRDROP_UPLOAD_OK);
    // Stored block declares five bytes but only two arrive before EOF.
    const uint8_t truncated[] = {0x80, 0x00, 0x00, 0x05, 1, 2};
    assert(airdrop_dvzip_stream_feed(&dvzip, truncated, sizeof(truncated)) ==
           AIRDROP_UPLOAD_OK);
    assert(airdrop_dvzip_stream_finish(&dvzip) == AIRDROP_UPLOAD_ERR_TRUNCATED);
    airdrop_dvzip_stream_deinit(&dvzip);

    // Host build intentionally does not implement zlib tinfl; target build does.
    airdrop_cpio_stream_init(&cpio, NULL, NULL, SIZE_MAX);
    assert(airdrop_dvzip_stream_init(&dvzip, &cpio, dictionary.bytes,
                                     sizeof(dictionary.bytes)) == AIRDROP_UPLOAD_OK);
    const uint8_t compressed_header[] = {0x00, 0x00, 0x00, 0x04, 0, 0, 0, 0};
    assert(airdrop_dvzip_stream_feed(&dvzip, compressed_header,
                                     sizeof(compressed_header)) ==
           AIRDROP_UPLOAD_ERR_UNSUPPORTED);
    assert(airdrop_dvzip_stream_finish(&dvzip) == AIRDROP_UPLOAD_ERR_UNSUPPORTED);
    airdrop_dvzip_stream_deinit(&dvzip);
}

int main(void)
{
    test_full_pipeline();
    test_chunk_stream_edges();
    test_dvzip_edges();
    printf("airdrop_stream_pipeline: all checks passed\n");
    return 0;
}
