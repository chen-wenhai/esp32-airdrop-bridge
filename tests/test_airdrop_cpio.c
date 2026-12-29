#include "airdrop_upload.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(condition)                                                                         \
    do {                                                                                         \
        if (!(condition)) {                                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                          \
            ++failures;                                                                          \
        }                                                                                        \
    } while (0)

static size_t append_raw_entry(uint8_t *out, size_t capacity, size_t position, unsigned inode,
                               unsigned mode, const uint8_t *name, size_t name_bytes,
                               const uint8_t *data, size_t data_bytes)
{
    char header[80];
    const int header_length = snprintf(header, sizeof(header),
                                       "070707000000%06o%06o000000000000000001000000"
                                       "00000000000%06o%011o",
                                       inode, mode, (unsigned)name_bytes, (unsigned)data_bytes);
    if (header_length != 76 || position > capacity ||
        76U + name_bytes + data_bytes > capacity - position) {
        return 0;
    }
    memcpy(out + position, header, 76);
    position += 76;
    memcpy(out + position, name, name_bytes);
    position += name_bytes;
    if (data_bytes != 0) {
        memcpy(out + position, data, data_bytes);
        position += data_bytes;
    }
    return position;
}

static size_t append_cstr_entry(uint8_t *out, size_t capacity, size_t position, unsigned inode,
                                unsigned mode, const char *name, const uint8_t *data,
                                size_t data_bytes)
{
    return append_raw_entry(out, capacity, position, inode, mode, (const uint8_t *)name,
                            strlen(name) + 1U, data, data_bytes);
}

static size_t append_trailer(uint8_t *out, size_t capacity, size_t position)
{
    return append_cstr_entry(out, capacity, position, 0, 0, "TRAILER!!!", NULL, 0);
}

static size_t build_multi_archive(uint8_t *out, size_t capacity, bool with_trailer, bool padding,
                                  bool include_prefixed)
{
    static const uint8_t alpha[] = {'a', 'l', 'p', 'h', 'a'};
    static const uint8_t sidecar[] = {0xde, 0xad, 0xbe};
    static const uint8_t unicode[] = {'u', 'n', 'i'};
    static const uint8_t prefixed[] = {'p', 'r', 'e', 'f', 'i', 'x'};
    size_t position = 0;
    position = append_cstr_entry(out, capacity, position, 1, 0040755, ".", NULL, 0);
    position = append_cstr_entry(out, capacity, position, 2, 0100644, "alpha.txt", alpha,
                                 sizeof(alpha));
    position = append_cstr_entry(out, capacity, position, 3, 0100644, "._alpha.txt", sidecar,
                                 sizeof(sidecar));
    position = append_cstr_entry(out, capacity, position, 4, 0100644,
                                 "\xE6\xB5\x8B\xE8\xAF\x95.txt", unicode, sizeof(unicode));
    position = append_cstr_entry(out, capacity, position, 5, 0100644, "empty.bin", NULL, 0);
    if (include_prefixed) {
        position = append_cstr_entry(out, capacity, position, 6, 0100644, "./prefixed.txt",
                                     prefixed, sizeof(prefixed));
        if (position == 0) {
            return 0;
        }
    }
    if (with_trailer) {
        position = append_trailer(out, capacity, position);
    }
    if (position == 0) {
        return 0;
    }
    if (padding) {
        if (position + 16 > capacity) {
            return 0;
        }
        memset(out + position, 0, 16);
        position += 16;
    }
    return position;
}

typedef struct {
    uint8_t data[8192];
    size_t length;
    size_t calls;
    bool fail;
} capture_t;

static bool capture_sink(void *context, const char *name, size_t declared_size,
                         const uint8_t *data, size_t length)
{
    capture_t *capture = context;
    if (capture->fail || name == NULL || (length != 0 && data == NULL) ||
        length > declared_size || length > sizeof(capture->data) - capture->length) {
        return false;
    }
    if (length != 0) {
        memcpy(capture->data + capture->length, data, length);
        capture->length += length;
        ++capture->calls;
    }
    return true;
}

static airdrop_upload_result_t feed_archive(airdrop_cpio_stream_t *stream, const uint8_t *data,
                                            size_t length, size_t slice)
{
    size_t position = 0;
    while (position < length) {
        const size_t take = length - position < slice ? length - position : slice;
        const airdrop_upload_result_t result = airdrop_cpio_stream_feed(stream, data + position, take);
        if (result != AIRDROP_UPLOAD_OK) {
            return result;
        }
        position += take;
    }
    return AIRDROP_UPLOAD_OK;
}

static void test_extract_multifile_unicode_empty_and_sidecar(void)
{
    static uint8_t archive[8192];
    const size_t length = build_multi_archive(archive, sizeof(archive), true, true, true);
    CHECK(length > 0);
    airdrop_upload_file_t files[8];
    size_t count = 0;
    CHECK(airdrop_cpio_extract(archive, length, files, 8, &count) == AIRDROP_UPLOAD_OK);
    CHECK(count == 5);
    if (count == 5) {
        CHECK(strcmp(files[0].name, "alpha.txt") == 0 && files[0].size == 5);
        CHECK(memcmp(files[0].data, "alpha", 5) == 0);
        CHECK(strcmp(files[1].name, "._alpha.txt") == 0 && files[1].size == 3);
        CHECK(memcmp(files[1].data, "\xde\xad\xbe", 3) == 0);
        CHECK(strcmp(files[2].name, "\xE6\xB5\x8B\xE8\xAF\x95.txt") == 0);
        CHECK(files[2].size == 3 && memcmp(files[2].data, "uni", 3) == 0);
        CHECK(strcmp(files[3].name, "empty.bin") == 0 && files[3].size == 0);
        CHECK(strcmp(files[4].name, "./prefixed.txt") == 0 && files[4].size == 6);
        CHECK(memcmp(files[4].data, "prefix", 6) == 0);
    }
    // max_files applies to regular files and reports TOO_LARGE at the fifth.
    count = 0;
    CHECK(airdrop_cpio_extract(archive, length, files, 4, &count) ==
          AIRDROP_UPLOAD_ERR_TOO_LARGE);
    // Missing trailer and missing final data byte are truncated.
    const size_t without_trailer =
        build_multi_archive(archive, sizeof(archive), false, false, true);
    CHECK(without_trailer > 0);
    CHECK(airdrop_cpio_extract(archive, without_trailer, files, 8, &count) ==
          AIRDROP_UPLOAD_ERR_TRUNCATED);
    const size_t full = build_multi_archive(archive, sizeof(archive), true, true, true);
    CHECK(airdrop_cpio_extract(archive, full - 16 - 1, files, 8, &count) ==
          AIRDROP_UPLOAD_ERR_TRUNCATED);
    // Null arguments.
    CHECK(airdrop_cpio_extract(NULL, length, files, 8, &count) == AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(airdrop_cpio_extract(archive, length, NULL, 8, &count) == AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(airdrop_cpio_extract(archive, length, files, 8, NULL) == AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(airdrop_cpio_extract(archive, 0, files, 8, &count) == AIRDROP_UPLOAD_ERR_CORRUPT);
}

static void test_stream_multifile_unicode_empty_and_trailer_without_padding(void)
{
    static uint8_t archive[8192];
    const size_t length = build_multi_archive(archive, sizeof(archive), true, false, false);
    CHECK(length > 0);
    capture_t capture = {{0}, 0, 0, false};
    airdrop_cpio_stream_t stream;
    airdrop_cpio_stream_init(&stream, capture_sink, &capture, SIZE_MAX);
    // Feed one byte at a time across every header/name/payload boundary.
    CHECK(feed_archive(&stream, archive, length, 1) == AIRDROP_UPLOAD_OK);
    // The TRAILER entry ends exactly at the input end without CPIO padding.
    CHECK(stream.trailer && stream.data_remaining == 0);
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_OK);
    CHECK(stream.file_count == 4);
    CHECK(strcmp(stream.files[0].name, "alpha.txt") == 0 && stream.files[0].size == 5);
    CHECK(strcmp(stream.files[1].name, "._alpha.txt") == 0 && stream.files[1].size == 3);
    CHECK(strcmp(stream.files[2].name, "\xE6\xB5\x8B\xE8\xAF\x95.txt") == 0);
    CHECK(stream.files[2].size == 3);
    CHECK(strcmp(stream.files[3].name, "empty.bin") == 0 && stream.files[3].size == 0);
    CHECK(stream.total_output == 11);
    CHECK(capture.length == 11 && capture.calls >= 3);
    CHECK(memcmp(capture.data, "alpha\xde\xad\xbeuni", 11) == 0);

    // Trailer followed by zero padding is also complete.
    const size_t padded_length =
        build_multi_archive(archive, sizeof(archive), true, true, false);
    capture_t padded_capture = {{0}, 0, 0, false};
    airdrop_cpio_stream_init(&stream, capture_sink, &padded_capture, SIZE_MAX);
    CHECK(feed_archive(&stream, archive, padded_length, 17) == AIRDROP_UPLOAD_OK);
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_OK);
    CHECK(padded_capture.length == 11);

    // Leading "./" is accepted for a normal basename entry.
    static uint8_t prefixed_archive[512];
    static const uint8_t prefixed_payload[] = {'p', 'r', 'e', 'f', 'i', 'x'};
    size_t prefixed_length = append_cstr_entry(prefixed_archive, sizeof(prefixed_archive), 0, 2,
                                               0100644, "./prefixed.txt", prefixed_payload,
                                               sizeof(prefixed_payload));
    prefixed_length = append_trailer(prefixed_archive, sizeof(prefixed_archive), prefixed_length);
    capture_t prefixed_capture = {{0}, 0, 0, false};
    airdrop_cpio_stream_init(&stream, capture_sink, &prefixed_capture, SIZE_MAX);
    CHECK(feed_archive(&stream, prefixed_archive, prefixed_length, 3) == AIRDROP_UPLOAD_OK);
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_OK);
    CHECK(stream.file_count == 1 && strcmp(stream.files[0].name, "./prefixed.txt") == 0);
    CHECK(prefixed_capture.length == 6 &&
          memcmp(prefixed_capture.data, "prefix", 6) == 0);
}

static void test_name_safety_and_length_boundaries(void)
{
    static const char *const unsafe_names[] = {
        "../escape.txt",
        "/absolute.txt",
        "dir\\file.txt",
        "dir/../escape.txt",
        "dir/./file.txt",
        "dir//file.txt",
        "dir/",
        "dir/..",
        "./dir/../escape.txt",
        "./../escape.txt",
        "./",
        "./.",
        "./..",
    };
    for (size_t i = 0; i < sizeof(unsafe_names) / sizeof(unsafe_names[0]); ++i) {
        static uint8_t archive[1024];
        const uint8_t payload[] = {'x'};
        size_t length = append_cstr_entry(archive, sizeof(archive), 0, 2, 0100644,
                                          unsafe_names[i], payload, sizeof(payload));
        CHECK(length > 0);
        length = append_trailer(archive, sizeof(archive), length);
        CHECK(length > 0);
        airdrop_upload_file_t files[4];
        size_t count = 0;
        CHECK(airdrop_cpio_extract(archive, length, files, 4, &count) ==
              AIRDROP_UPLOAD_ERR_CORRUPT);
        capture_t capture = {{0}, 0, 0, false};
        airdrop_cpio_stream_t stream;
        airdrop_cpio_stream_init(&stream, capture_sink, &capture, SIZE_MAX);
        const airdrop_upload_result_t result = feed_archive(&stream, archive, length, 5);
        CHECK(result == AIRDROP_UPLOAD_ERR_CORRUPT);
        CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_ERR_CORRUPT);
    }

    // Embedded NUL inside a regular-file name is malformed, not a truncation.
    {
        static uint8_t archive[1024];
        static const uint8_t raw_name[] = {'a', 'b', '\0', 'c', '\0'};
        const uint8_t payload[] = {'x'};
        size_t length = append_raw_entry(archive, sizeof(archive), 0, 2, 0100644, raw_name,
                                         sizeof(raw_name), payload, sizeof(payload));
        CHECK(length > 0);
        length = append_trailer(archive, sizeof(archive), length);
        airdrop_upload_file_t files[4];
        size_t count = 0;
        CHECK(airdrop_cpio_extract(archive, length, files, 4, &count) ==
              AIRDROP_UPLOAD_ERR_CORRUPT);
        capture_t capture = {{0}, 0, 0, false};
        airdrop_cpio_stream_t stream;
        airdrop_cpio_stream_init(&stream, capture_sink, &capture, SIZE_MAX);
        CHECK(feed_archive(&stream, archive, length, 1) == AIRDROP_UPLOAD_ERR_CORRUPT);
    }

    // 63-byte basename is the maximum accepted; 64 bytes must not be silently
    // truncated into a colliding name.
    static uint8_t archive[2048];
    char name63[64];
    memset(name63, 'n', 63);
    name63[63] = '\0';
    const uint8_t payload[] = {'x'};
    size_t length = append_cstr_entry(archive, sizeof(archive), 0, 2, 0100644, name63, payload, 1);
    CHECK(length > 0);
    length = append_trailer(archive, sizeof(archive), length);
    airdrop_upload_file_t files[4];
    size_t count = 0;
    CHECK(airdrop_cpio_extract(archive, length, files, 4, &count) == AIRDROP_UPLOAD_OK);
    CHECK(count == 1 && strcmp(files[0].name, name63) == 0);
    capture_t capture = {{0}, 0, 0, false};
    airdrop_cpio_stream_t stream;
    airdrop_cpio_stream_init(&stream, capture_sink, &capture, SIZE_MAX);
    CHECK(feed_archive(&stream, archive, length, 13) == AIRDROP_UPLOAD_OK);
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_OK);
    CHECK(stream.file_count == 1 && strcmp(stream.files[0].name, name63) == 0);

    char name64[65];
    memset(name64, 'm', 64);
    name64[64] = '\0';
    length = append_cstr_entry(archive, sizeof(archive), 0, 2, 0100644, name64, payload, 1);
    CHECK(length > 0);
    length = append_trailer(archive, sizeof(archive), length);
    count = 0;
    CHECK(airdrop_cpio_extract(archive, length, files, 4, &count) ==
          AIRDROP_UPLOAD_ERR_CORRUPT);
    capture = (capture_t){{0}, 0, 0, false};
    airdrop_cpio_stream_init(&stream, capture_sink, &capture, SIZE_MAX);
    CHECK(feed_archive(&stream, archive, length, 7) == AIRDROP_UPLOAD_ERR_CORRUPT);
}

static void test_stream_finish_and_error_boundaries(void)
{
    static uint8_t archive[2048];
    const uint8_t payload[] = {'a', 'b', 'c'};
    size_t length = append_cstr_entry(archive, sizeof(archive), 0, 2, 0100644, "file.bin",
                                      payload, sizeof(payload));
    CHECK(length > 0);
    // Missing trailer: feed accepts the complete file data, finish truncates.
    capture_t capture = {{0}, 0, 0, false};
    airdrop_cpio_stream_t stream;
    airdrop_cpio_stream_init(&stream, capture_sink, &capture, SIZE_MAX);
    CHECK(feed_archive(&stream, archive, length, 7) == AIRDROP_UPLOAD_OK);
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_ERR_TRUNCATED);
    CHECK(capture.length == 3);

    // Trailer with declared data is consumed as non-regular trailer data and
    // still finishes; malformed trailer data does not leak to the sink.
    static uint8_t trailer_data[1024];
    size_t td = append_cstr_entry(trailer_data, sizeof(trailer_data), 0, 2, 0100644,
                                  "file.bin", payload, sizeof(payload));
    td = append_cstr_entry(trailer_data, sizeof(trailer_data), td, 0, 0, "TRAILER!!!",
                           payload, sizeof(payload));
    capture = (capture_t){{0}, 0, 0, false};
    airdrop_cpio_stream_init(&stream, capture_sink, &capture, SIZE_MAX);
    CHECK(feed_archive(&stream, trailer_data, td, 5) == AIRDROP_UPLOAD_OK);
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_OK);
    CHECK(capture.length == sizeof(payload));

    // Nine regular files exceed the fixed eight-entry stream table.
    static uint8_t too_many[4096];
    size_t pos = 0;
    for (unsigned i = 0; i < 9; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "file%u.bin", i);
        pos = append_cstr_entry(too_many, sizeof(too_many), pos, i + 1, 0100644, name,
                                payload, sizeof(payload));
        CHECK(pos > 0);
    }
    pos = append_trailer(too_many, sizeof(too_many), pos);
    capture = (capture_t){{0}, 0, 0, false};
    airdrop_cpio_stream_init(&stream, capture_sink, &capture, SIZE_MAX);
    CHECK(feed_archive(&stream, too_many, pos, 11) == AIRDROP_UPLOAD_ERR_TOO_LARGE);
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_ERR_CORRUPT);

    // Null arguments and zero-length feeds.
    CHECK(airdrop_cpio_stream_feed(NULL, payload, sizeof(payload)) ==
          AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(airdrop_cpio_stream_feed(&stream, NULL, 1) == AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(airdrop_cpio_stream_feed(&stream, NULL, 0) == AIRDROP_UPLOAD_ERR_CORRUPT);
    CHECK(airdrop_cpio_stream_finish(NULL) == AIRDROP_UPLOAD_ERR_CORRUPT);
    airdrop_cpio_stream_init(&stream, NULL, NULL, SIZE_MAX);
    CHECK(airdrop_cpio_stream_feed(&stream, NULL, 0) == AIRDROP_UPLOAD_OK);
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_ERR_TRUNCATED);

    // Header corruption and truncation.
    static uint8_t broken[2048];
    length = append_cstr_entry(broken, sizeof(broken), 0, 2, 0100644, "ok.bin", payload,
                               sizeof(payload));
    length = append_trailer(broken, sizeof(broken), length);
    static const size_t header_offsets[] = {0, 18, 59, 65};
    for (size_t i = 0; i < sizeof(header_offsets) / sizeof(header_offsets[0]); ++i) {
        memcpy(archive, broken, length);
        archive[header_offsets[i]] = i == 0 ? '8' : (i == 3 ? 'x' : '9');
        airdrop_upload_file_t files[4];
        size_t count = 0;
        CHECK(airdrop_cpio_extract(archive, length, files, 4, &count) ==
              AIRDROP_UPLOAD_ERR_CORRUPT);
        capture = (capture_t){{0}, 0, 0, false};
        airdrop_cpio_stream_init(&stream, capture_sink, &capture, SIZE_MAX);
        CHECK(feed_archive(&stream, archive, length, 1) == AIRDROP_UPLOAD_ERR_CORRUPT);
        CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_ERR_CORRUPT);
    }
    airdrop_upload_file_t files[4];
    size_t count = 0;
    CHECK(airdrop_cpio_extract(broken, 20, files, 4, &count) == AIRDROP_UPLOAD_ERR_TRUNCATED);
}

typedef struct {
    char names[8][64];
    size_t sizes[8];
    size_t begins;
    size_t ends;
    size_t fail_begin_at;
    size_t fail_end_at;
} entry_trace_t;

static bool trace_begin(void *context, const char *name, size_t declared_size)
{
    entry_trace_t *trace = context;
    if (trace->fail_begin_at != 0 && trace->begins + 1 == trace->fail_begin_at) {
        return false;
    }
    if (trace->begins >= 8 || name == NULL) {
        return false;
    }
    snprintf(trace->names[trace->begins], sizeof(trace->names[0]), "%s", name);
    trace->sizes[trace->begins] = declared_size;
    ++trace->begins;
    return true;
}

static bool trace_end(void *context, const char *name, size_t declared_size)
{
    entry_trace_t *trace = context;
    if (trace->fail_end_at != 0 && trace->ends + 1 == trace->fail_end_at) {
        return false;
    }
    if (trace->ends >= trace->begins || trace->sizes[trace->ends] != declared_size ||
        strcmp(trace->names[trace->ends], name) != 0) {
        return false;
    }
    ++trace->ends;
    return true;
}

static void test_stream_entry_callbacks(void)
{
    static uint8_t archive[8192];
    const size_t length = build_multi_archive(archive, sizeof(archive), true, false, true);
    CHECK(length > 0);
    capture_t capture = {{0}, 0, 0, false};
    entry_trace_t trace = {0};
    airdrop_cpio_stream_t stream;
    airdrop_cpio_stream_init(&stream, capture_sink, &capture, SIZE_MAX);
    airdrop_cpio_stream_set_entry_callbacks(&stream, trace_begin, trace_end, &trace);
    CHECK(feed_archive(&stream, archive, length, 1) == AIRDROP_UPLOAD_OK);
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_OK);
    CHECK(trace.begins == 5 && trace.ends == 5);
    CHECK(strcmp(trace.names[0], "alpha.txt") == 0 && trace.sizes[0] == 5);
    CHECK(strcmp(trace.names[1], "._alpha.txt") == 0 && trace.sizes[1] == 3);
    CHECK(strcmp(trace.names[2], "\xE6\xB5\x8B\xE8\xAF\x95.txt") == 0 &&
          trace.sizes[2] == 3);
    CHECK(strcmp(trace.names[3], "empty.bin") == 0 && trace.sizes[3] == 0);
    CHECK(strcmp(trace.names[4], "./prefixed.txt") == 0 && trace.sizes[4] == 6);
    CHECK(stream.entry_open == false && capture.length == 17);

    // Begin failure aborts before payload is delivered and surfaces ERR_SINK.
    capture = (capture_t){{0}, 0, 0, false};
    trace = (entry_trace_t){0};
    trace.fail_begin_at = 3;
    airdrop_cpio_stream_init(&stream, capture_sink, &capture, SIZE_MAX);
    airdrop_cpio_stream_set_entry_callbacks(&stream, trace_begin, trace_end, &trace);
    CHECK(feed_archive(&stream, archive, length, 7) == AIRDROP_UPLOAD_ERR_SINK);
    CHECK(trace.begins == 2 && trace.ends == 2);
    CHECK(capture.length == 8); // alpha.txt + sidecar only
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_ERR_CORRUPT);

    // End failure for the zero-byte entry fires during header/name handling.
    capture = (capture_t){{0}, 0, 0, false};
    trace = (entry_trace_t){0};
    trace.fail_end_at = 4;
    airdrop_cpio_stream_init(&stream, capture_sink, &capture, SIZE_MAX);
    airdrop_cpio_stream_set_entry_callbacks(&stream, trace_begin, trace_end, &trace);
    CHECK(feed_archive(&stream, archive, length, 5) == AIRDROP_UPLOAD_ERR_SINK);
    CHECK(trace.begins == 4 && trace.ends == 3);
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_ERR_CORRUPT);

    // A trailer-only archive never calls entry callbacks.
    static uint8_t trailer_only[256];
    const size_t trailer_length =
        append_trailer(trailer_only, sizeof(trailer_only), 0);
    trace = (entry_trace_t){0};
    airdrop_cpio_stream_init(&stream, NULL, NULL, SIZE_MAX);
    airdrop_cpio_stream_set_entry_callbacks(&stream, trace_begin, trace_end, &trace);
    CHECK(trailer_length > 0);
    CHECK(feed_archive(&stream, trailer_only, trailer_length, 1) == AIRDROP_UPLOAD_OK);
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_OK);
    CHECK(trace.begins == 0 && trace.ends == 0);
}

static void test_nested_wrapper_paths_and_safe_basename(void)
{
    static uint8_t archive[4096];
    static const char wrapper[] = "./NSIRD_\xE9\x9A\x94\xE7\xA9\xBA\xE6\x8A\x95"
                                  "\xE9\x80\x81_J1xmEH";
    static const char first_name[] = "./NSIRD_\xE9\x9A\x94\xE7\xA9\xBA\xE6\x8A\x95"
                                     "\xE9\x80\x81_J1xmEH/IMG_2602.JPG";
    static const char second_name[] = "./NSIRD_\xE9\x9A\x94\xE7\xA9\xBA\xE6\x8A\x95"
                                      "\xE9\x80\x81_J1xmEH/IMG_2603.JPG";
    static const uint8_t first_payload[] = {'i', 'm', 'g', '2'};
    static const uint8_t second_payload[] = {'i', 'm', 'g', '3'};
    size_t length = append_cstr_entry(archive, sizeof(archive), 0, 1, 0040755, ".", NULL, 0);
    CHECK(length > 0);
    length = append_cstr_entry(archive, sizeof(archive), length, 2, 0040700, wrapper, NULL, 0);
    CHECK(length > 0);
    length = append_cstr_entry(archive, sizeof(archive), length, 3, 0100644, first_name,
                               first_payload, sizeof(first_payload));
    CHECK(length > 0);
    length = append_cstr_entry(archive, sizeof(archive), length, 4, 0100644, second_name,
                               second_payload, sizeof(second_payload));
    CHECK(length > 0);
    length = append_trailer(archive, sizeof(archive), length);
    CHECK(length > 0);

    airdrop_upload_file_t files[8];
    size_t count = 0;
    CHECK(airdrop_cpio_extract(archive, length, files, 8, &count) == AIRDROP_UPLOAD_OK);
    CHECK(count == 2);
    if (count == 2) {
        CHECK(strcmp(files[0].name, first_name) == 0 && files[0].size == sizeof(first_payload));
        CHECK(memcmp(files[0].data, first_payload, sizeof(first_payload)) == 0);
        CHECK(strcmp(files[1].name, second_name) == 0 &&
              files[1].size == sizeof(second_payload));
        CHECK(memcmp(files[1].data, second_payload, sizeof(second_payload)) == 0);
    }

    // The incremental parser accepts the same nested wrapper path and exposes
    // it unchanged to consumers; forward/storage flatten via the helper.
    capture_t capture = {{0}, 0, 0, false};
    airdrop_cpio_stream_t stream;
    airdrop_cpio_stream_init(&stream, capture_sink, &capture, SIZE_MAX);
    CHECK(feed_archive(&stream, archive, length, 3) == AIRDROP_UPLOAD_OK);
    CHECK(airdrop_cpio_stream_finish(&stream) == AIRDROP_UPLOAD_OK);
    CHECK(stream.file_count == 2);
    CHECK(strcmp(stream.files[0].name, first_name) == 0);
    CHECK(strcmp(stream.files[1].name, second_name) == 0);
    CHECK(capture.length == 8 && memcmp(capture.data, "img2img3", 8) == 0);

    CHECK(strcmp(airdrop_upload_safe_basename(first_name), "IMG_2602.JPG") == 0);
    CHECK(strcmp(airdrop_upload_safe_basename(second_name), "IMG_2603.JPG") == 0);
    CHECK(strcmp(airdrop_upload_safe_basename("dir/file.txt"), "file.txt") == 0);
    CHECK(strcmp(airdrop_upload_safe_basename("./a.png"), "a.png") == 0);
    static const char *const unsafe_paths[] = {
        NULL,
        "",
        ".",
        "..",
        "./",
        "./.",
        "./..",
        "../escape.txt",
        "/absolute.txt",
        "dir/../escape.txt",
        "dir/./file.txt",
        "dir//file.txt",
        "dir/",
        "dir\\file.txt",
        "./dir/../escape.txt",
    };
    for (size_t i = 0; i < sizeof(unsafe_paths) / sizeof(unsafe_paths[0]); ++i) {
        CHECK(airdrop_upload_safe_basename(unsafe_paths[i]) == NULL);
    }
    char too_long[AIRDROP_UPLOAD_NAME_BYTES + 1];
    memset(too_long, 'p', AIRDROP_UPLOAD_NAME_BYTES);
    too_long[AIRDROP_UPLOAD_NAME_BYTES] = '\0';
    CHECK(airdrop_upload_safe_basename(too_long) == NULL);
}

int main(void)
{
    test_extract_multifile_unicode_empty_and_sidecar();
    test_stream_multifile_unicode_empty_and_trailer_without_padding();
    test_name_safety_and_length_boundaries();
    test_stream_finish_and_error_boundaries();
    test_stream_entry_callbacks();
    test_nested_wrapper_paths_and_safe_basename();
    if (failures != 0) {
        printf("airdrop_cpio: %d failure(s)\n", failures);
        return 1;
    }
    printf("airdrop_cpio: all checks passed\n");
    return 0;
}
