#ifdef NDEBUG
#undef NDEBUG
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "airdrop_forward.h"
#include "esp_timer.h"

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <unistd.h>
#endif

static int failures;

#define CHECK(condition)                                                                         \
    do {                                                                                         \
        if (!(condition)) {                                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                          \
            ++failures;                                                                          \
        }                                                                                        \
    } while (0)

#define BIG_BYTES 70000U
#define UNICODE_BYTES 300U
#define DUPLICATE_BYTES 17U
#define SINGLE_BYTES 5000U

static uint8_t big_payload[BIG_BYTES];
static uint8_t unicode_payload[UNICODE_BYTES];
static uint8_t duplicate_payload[DUPLICATE_BYTES];
static uint8_t single_payload[SINGLE_BYTES];
static uint8_t archive_bytes[BIG_BYTES + 16384U];
static uint8_t dvzip_bytes[BIG_BYTES + 32768U];

typedef struct {
    const char *name;
    uint32_t size;
    const uint8_t *expected;
} expected_file_t;

static const expected_file_t multi_expected[] = {
    {"first.bin", BIG_BYTES, big_payload},
    {"empty.bin", 0, NULL},
    {"\xE6\xB5\x8B\xE8\xAF\x95.txt", UNICODE_BYTES, unicode_payload},
    {"first.bin", DUPLICATE_BYTES, duplicate_payload},
};

static void sleep_ms(unsigned milliseconds)
{
#ifdef _WIN32
    Sleep(milliseconds);
#else
    struct timespec delay = {
        .tv_sec = (time_t)(milliseconds / 1000U),
        .tv_nsec = (long)((milliseconds % 1000U) * 1000000U),
    };
    while (nanosleep(&delay, &delay) != 0) {
    }
#endif
}

static int64_t test_now_us(void)
{
    return esp_timer_get_time();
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
                           const char *name, const uint8_t *data, size_t length)
{
    const size_t namesize = strlen(name) + 1U;
    position = append_header(out, position, mode, (uint32_t)namesize, (uint32_t)length);
    memcpy(out + position, name, namesize);
    position += namesize;
    if (length != 0) {
        memcpy(out + position, data, length);
        position += length;
    }
    return position;
}

static size_t append_trailer(uint8_t *out, size_t position)
{
    position = append_header(out, position, 0, (uint32_t)sizeof("TRAILER!!!"), 0);
    memcpy(out + position, "TRAILER!!!", sizeof("TRAILER!!!"));
    position += sizeof("TRAILER!!!");
    // Real dvzip archives may include trailing zero padding; include it here.
    memset(out + position, 0, 16);
    return position + 16;
}

static size_t build_multi_archive(void)
{
    static const uint8_t sidecar[] = {0xde, 0xad, 0xbe, 0xef};
    static const char wrapper[] = "./NSIRD_test";
    size_t position = 0;
    position = append_entry(archive_bytes, position, 0040755, ".", NULL, 0);
    position = append_entry(archive_bytes, position, 0040700, wrapper, NULL, 0);
    position = append_entry(archive_bytes, position, 0100644,
                            "./NSIRD_test/first.bin", big_payload,
                            sizeof(big_payload));
    position = append_entry(archive_bytes, position, 0100644,
                            "./NSIRD_test/._first.bin", sidecar,
                            sizeof(sidecar));
    position = append_entry(archive_bytes, position, 0100644,
                            "./NSIRD_test/empty.bin", NULL, 0);
    position = append_entry(archive_bytes, position, 0100644,
                            "./NSIRD_test/\xE6\xB5\x8B\xE8\xAF\x95.txt", unicode_payload,
                            sizeof(unicode_payload));
    position = append_entry(archive_bytes, position, 0100644,
                            "./NSIRD_test/first.bin",
                            duplicate_payload, sizeof(duplicate_payload));
    return append_trailer(archive_bytes, position);
}

static size_t build_single_archive(void)
{
    size_t position = 0;
    position = append_entry(archive_bytes, position, 0040755, ".", NULL, 0);
    position = append_entry(archive_bytes, position, 0100644, "single.txt", single_payload,
                            sizeof(single_payload));
    return append_trailer(archive_bytes, position);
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
        dvzip_bytes[output++] = (uint8_t)(header >> 24);
        dvzip_bytes[output++] = (uint8_t)(header >> 16);
        dvzip_bytes[output++] = (uint8_t)(header >> 8);
        dvzip_bytes[output++] = (uint8_t)header;
        memcpy(dvzip_bytes + output, archive_bytes + source, count);
        output += count;
        source += count;
    }
    memset(dvzip_bytes + output, 0, 8);
    return output + 8;
}

typedef struct {
    const uint8_t *body;
    size_t body_length;
    bool ok;
    const char *failed_stage;
    int failed_code;
} producer_arg_t;

static void producer_run(producer_arg_t *arg)
{
    arg->ok = false;
    arg->failed_stage = NULL;
    arg->failed_code = 0;
    const airdrop_forward_result_t begin = airdrop_forward_upload_begin();
    if (begin != AIRDROP_FORWARD_OK) {
        arg->failed_stage = "begin";
        arg->failed_code = (int)begin;
        return;
    }
    static const size_t feed_slices[] = {1, 7, 97, 4096, 13, 65536, 3, 257};
    size_t offset = 0;
    size_t slice = 0;
    while (offset < arg->body_length) {
        size_t take = feed_slices[slice++ % (sizeof(feed_slices) / sizeof(feed_slices[0]))];
        if (take > arg->body_length - offset) {
            take = arg->body_length - offset;
        }
        const airdrop_upload_result_t fed =
            airdrop_forward_upload_feed(arg->body + offset, take);
        if (fed != AIRDROP_UPLOAD_OK) {
            arg->failed_stage = "feed";
            arg->failed_code = (int)fed;
            airdrop_forward_upload_abort();
            return;
        }
        offset += take;
    }
    const airdrop_upload_result_t seal = airdrop_forward_upload_seal();
    if (seal != AIRDROP_UPLOAD_OK) {
        arg->failed_stage = "seal";
        arg->failed_code = (int)seal;
        airdrop_forward_upload_abort();
        return;
    }
    if (!airdrop_forward_upload_complete()) {
        arg->failed_stage = "complete";
        arg->failed_code = -1;
        airdrop_forward_upload_abort();
        return;
    }
    arg->ok = true;
}

#ifdef _WIN32
static DWORD WINAPI producer_thread(LPVOID raw)
{
    producer_run((producer_arg_t *)raw);
    return 0;
}
typedef HANDLE test_thread_t;
static test_thread_t start_producer(producer_arg_t *arg)
{
    return CreateThread(NULL, 0, producer_thread, arg, 0, NULL);
}
static void join_producer(test_thread_t thread)
{
    if (thread != NULL) {
        (void)WaitForSingleObject(thread, 15000);
        (void)CloseHandle(thread);
    }
}
#else
static void *producer_thread(void *raw)
{
    producer_run((producer_arg_t *)raw);
    return NULL;
}
typedef pthread_t test_thread_t;
static test_thread_t start_producer(producer_arg_t *arg)
{
    pthread_t thread;
    if (pthread_create(&thread, NULL, producer_thread, arg) != 0) {
        return 0;
    }
    return thread;
}
static void join_producer(test_thread_t thread)
{
    if (thread != 0) {
        (void)pthread_join(thread, NULL);
    }
}
#endif

static bool find_awaiting_file(const char *json, uint32_t *id, uint32_t *index,
                               uint32_t *size)
{
    const char *files = strstr(json, "\"files\":[");
    if (files == NULL) {
        return false;
    }
    const char *object = strstr(files, "{\"id\":");
    while (object != NULL) {
        const char *end = strchr(object, '}');
        if (end == NULL) {
            return false;
        }
        const char *state = strstr(object, "\"state\":\"");
        if (state != NULL && state < end &&
            strncmp(state + strlen("\"state\":\""), "awaiting", strlen("awaiting")) == 0 &&
            state[strlen("\"state\":\"") + strlen("awaiting")] == '"') {
            const char *id_field = strstr(object, "\"id\":");
            const char *index_field = strstr(object, "\"index\":");
            const char *size_field = strstr(object, "\"size\":");
            if (id_field != NULL && index_field != NULL && size_field != NULL &&
                id_field < end && index_field < end && size_field < end) {
                *id = (uint32_t)strtoul(id_field + strlen("\"id\":"), NULL, 10);
                *index = (uint32_t)strtoul(index_field + strlen("\"index\":"), NULL, 10);
                *size = (uint32_t)strtoul(size_field + strlen("\"size\":"), NULL, 10);
                return true;
            }
        }
        object = strstr(end + 1, "{\"id\":");
    }
    return false;
}

static bool json_has_file_state(const char *json, uint32_t id, const char *state)
{
    char key[48];
    snprintf(key, sizeof(key), "{\"id\":%u,", (unsigned)id);
    const char *files = strstr(json, "\"files\":[");
    if (files == NULL) {
        return false;
    }
    const char *object = strstr(files, key);
    if (object == NULL) {
        return false;
    }
    const char *end = strchr(object, '}');
    const char *value = strstr(object, "\"state\":\"");
    if (end == NULL || value == NULL || value > end) {
        return false;
    }
    const size_t state_length = strlen(state);
    return strncmp(value + strlen("\"state\":\""), state, state_length) == 0 &&
           value[strlen("\"state\":\"") + state_length] == '"';
}

static size_t json_count_file_state(const char *json, const char *state)
{
    const char *files = strstr(json, "\"files\":[");
    if (files == NULL) {
        return 0;
    }
    char pattern[32];
    snprintf(pattern, sizeof(pattern), "\"state\":\"%s\"", state);
    size_t count = 0;
    const char *cursor = files;
    const char *found = strstr(cursor, pattern);
    while (found != NULL) {
        ++count;
        cursor = found + strlen(pattern);
        found = strstr(cursor, pattern);
    }
    return count;
}

static bool status_wait_for_awaiting(uint32_t *id, uint32_t *index, uint32_t *size,
                                     bool *upload_active)
{
    char json[3072];
    for (unsigned poll = 0; poll < 3000; ++poll) {
        memset(json, 0, sizeof(json));
        if (airdrop_forward_status_json(json, sizeof(json))) {
            *upload_active = strstr(json, "\"upload_active\":true") != NULL;
            if (find_awaiting_file(json, id, index, size)) {
                return true;
            }
            if (!*upload_active && poll > 20) {
                return false;
            }
        }
        sleep_ms(1);
    }
    return false;
}

static void test_multi_file_flow(void)
{
    for (size_t i = 0; i < BIG_BYTES; ++i) {
        big_payload[i] = (uint8_t)((i * 37U + (i >> 8) * 13U + 3U) & 0xffU);
    }
    for (size_t i = 0; i < UNICODE_BYTES; ++i) {
        unicode_payload[i] = (uint8_t)(0x80U + (i % 70U));
    }
    for (size_t i = 0; i < DUPLICATE_BYTES; ++i) {
        duplicate_payload[i] = (uint8_t)(0xf0U ^ i);
    }
    for (size_t i = 0; i < SINGLE_BYTES; ++i) {
        single_payload[i] = (uint8_t)(i ^ 0x5aU);
    }
    const size_t archive_length = build_multi_archive();
    const size_t body_length = build_stored_dvzip(archive_length);
    producer_arg_t producer = {.body = dvzip_bytes, .body_length = body_length};

    // One producer thread drives the TLS-side API while this thread acts as
    // the Windows browser, confirming each file individually.
    const test_thread_t thread = start_producer(&producer);
    CHECK(thread != (test_thread_t)0);

    uint8_t captured[BIG_BYTES];
    size_t served = 0;
    uint32_t previous_id = 0;
    const int64_t deadline = test_now_us() + 20000000LL;
    while (test_now_us() < deadline && served < sizeof(multi_expected) / sizeof(multi_expected[0])) {
        uint32_t id = 0, index = 0, size = 0;
        bool active = false;
        if (!status_wait_for_awaiting(&id, &index, &size, &active)) {
            if (!active) {
                break;
            }
            continue;
        }
        CHECK(id != 0 && id > previous_id);
        CHECK(index == served + 1U);
        CHECK(size == multi_expected[served].size);
        previous_id = id;

        airdrop_forward_file_info_t info;
        memset(&info, 0, sizeof(info));
        CHECK(airdrop_forward_http_open(-1, id, &info));
        CHECK(info.id == id && info.index == index && info.size == size);
        CHECK(strcmp(info.name, multi_expected[served].name) == 0);

        // A wrong/stale file id is rejected and leaves the awaiting file intact.
        airdrop_forward_file_info_t rejected_info;
        CHECK(!airdrop_forward_http_open(-1, id + 1U, &rejected_info));

        size_t length = 0;
        static const size_t read_sizes[] = {61, 4096, 257, 1024, 17, 8192, 3, 333};
        size_t read_index = 0;
        for (;;) {
            uint8_t chunk[4096];
            size_t request = read_sizes[read_index++ % (sizeof(read_sizes) / sizeof(read_sizes[0]))];
            if (request > sizeof(chunk)) {
                request = sizeof(chunk);
            }
            size_t got = 0;
            const airdrop_forward_read_result_t result =
                airdrop_forward_http_read(chunk, request, &got);
            if (result == AIRDROP_FORWARD_READ_END) {
                break;
            }
            CHECK(result == AIRDROP_FORWARD_READ_DATA);
            if (result != AIRDROP_FORWARD_READ_DATA) {
                break;
            }
            CHECK(got != 0);
            CHECK(length + got <= size);
            if (length + got <= size && size != 0) {
                memcpy(captured + length, chunk, got);
            }
            length += got;
            if (served == 0 && (read_index % 3U) == 0) {
                // Slow the first, large file to force bounded-ring backpressure.
                sleep_ms(1);
            }
        }
        CHECK(length == size);
        if (size != 0) {
            CHECK(memcmp(captured, multi_expected[served].expected, size) == 0);
        }
        airdrop_forward_http_close(true);
        ++served;

        char json[3072];
        bool found_state = false;
        for (unsigned attempt = 0; attempt < 500; ++attempt) {
            if (airdrop_forward_status_json(json, sizeof(json)) &&
                (json_has_file_state(json, id, "complete") ||
                 strstr(json, "\"upload_active\":false") != NULL)) {
                found_state = true;
                break;
            }
            sleep_ms(1);
        }
        CHECK(found_state);
    }
    CHECK(served == sizeof(multi_expected) / sizeof(multi_expected[0]));
    join_producer(thread);
    CHECK(producer.ok);
    if (!producer.ok) {
        printf("multi-file producer failed stage=%s code=%d\n",
               producer.failed_stage != NULL ? producer.failed_stage : "unknown",
               producer.failed_code);
    }

    char json[3072];
    memset(json, 0, sizeof(json));
    CHECK(airdrop_forward_status_json(json, sizeof(json)));
    CHECK(strstr(json, "\"upload_active\":false") != NULL);
    CHECK(strstr(json, "\"mode\":\"live-stream-multifile\"") != NULL);
    CHECK(strstr(json, "\"file_count\":4") != NULL);
    CHECK(json_count_file_state(json, "complete") == 4);
    CHECK(json_count_file_state(json, "aborted") == 0);
    CHECK(strstr(json, "._first.bin") == NULL);
    CHECK(strstr(json, "\"files\":[{\"id\":") != NULL);
    CHECK(strstr(json, "\"index\":1") != NULL && strstr(json, "\"index\":4") != NULL);
    CHECK(strstr(json, "\"name\":\"first.bin\"") != NULL);
    CHECK(strstr(json, "\"name\":\"empty.bin\"") != NULL);
    CHECK(strstr(json, "\"size\":0") != NULL);
    CHECK(airdrop_forward_upload_complete() == false);
    CHECK(airdrop_forward_upload_seal() != AIRDROP_UPLOAD_OK);
    CHECK(airdrop_forward_busy() == false);
    const uint32_t last_id = previous_id;
    CHECK(last_id != 0);
}

static void test_single_file_legacy_no_id_and_cleanup(void)
{
    const size_t archive_length = build_single_archive();
    const size_t body_length = build_stored_dvzip(archive_length);
    producer_arg_t producer = {.body = dvzip_bytes, .body_length = body_length};
    const test_thread_t thread = start_producer(&producer);
    CHECK(thread != (test_thread_t)0);

    uint32_t id = 0, index = 0, size = 0;
    bool active = false;
    CHECK(status_wait_for_awaiting(&id, &index, &size, &active));
    CHECK(id != 0 && index == 1 && size == SINGLE_BYTES);
    airdrop_forward_file_info_t info;
    memset(&info, 0, sizeof(info));
    // Legacy cached page requests /airdrop-live without a file id.
    CHECK(airdrop_forward_http_open(-1, 0, &info));
    CHECK(info.id == id && info.size == SINGLE_BYTES);
    CHECK(strcmp(info.name, "single.txt") == 0);

    uint8_t captured[SINGLE_BYTES];
    size_t length = 0;
    for (;;) {
        uint8_t chunk[701];
        size_t got = 0;
        const airdrop_forward_read_result_t result =
            airdrop_forward_http_read(chunk, sizeof(chunk), &got);
        if (result == AIRDROP_FORWARD_READ_END) {
            break;
        }
        CHECK(result == AIRDROP_FORWARD_READ_DATA);
        if (result != AIRDROP_FORWARD_READ_DATA) {
            break;
        }
        CHECK(got <= sizeof(captured) - length);
        if (got <= sizeof(captured) - length) {
            memcpy(captured + length, chunk, got);
            length += got;
        }
    }
    CHECK(length == SINGLE_BYTES && memcmp(captured, single_payload, SINGLE_BYTES) == 0);
    airdrop_forward_http_close(true);
    join_producer(thread);
    CHECK(producer.ok);

    char json[3072];
    CHECK(airdrop_forward_status_json(json, sizeof(json)));
    CHECK(json_count_file_state(json, "complete") == 1);
    CHECK(strstr(json, "\"upload_active\":false") != NULL);
    CHECK(airdrop_forward_busy() == false);
}

static void test_decline_and_consumer_abort_then_retry(void)
{
    const size_t archive_length = build_single_archive();
    const size_t body_length = build_stored_dvzip(archive_length);

    // User presses "decline": the current upload fails and cleans up.
    producer_arg_t producer = {.body = dvzip_bytes, .body_length = body_length};
    test_thread_t thread = start_producer(&producer);
    CHECK(thread != (test_thread_t)0);
    uint32_t id = 0, index = 0, size = 0;
    bool active = false;
    CHECK(status_wait_for_awaiting(&id, &index, &size, &active));
    CHECK(id != 0 && size == SINGLE_BYTES);
    CHECK(airdrop_forward_decline_pending());
    CHECK(!airdrop_forward_decline_pending());
    join_producer(thread);
    CHECK(!producer.ok);
    CHECK(producer.failed_stage != NULL &&
          (strcmp(producer.failed_stage, "feed") == 0 ||
           strcmp(producer.failed_stage, "seal") == 0));
    char json[3072];
    CHECK(airdrop_forward_status_json(json, sizeof(json)));
    CHECK(strstr(json, "\"upload_active\":false") != NULL);
    CHECK(json_count_file_state(json, "declined") == 1);
    CHECK(airdrop_forward_busy() == false);

    // Browser cancels a download after attaching: abort the relay/upload.
    producer = (producer_arg_t){.body = dvzip_bytes, .body_length = body_length};
    thread = start_producer(&producer);
    CHECK(thread != (test_thread_t)0);
    CHECK(status_wait_for_awaiting(&id, &index, &size, &active));
    airdrop_forward_file_info_t info;
    CHECK(airdrop_forward_http_open(-1, id, &info));
    uint8_t first[128];
    size_t got = 0;
    const airdrop_forward_read_result_t read_result =
        airdrop_forward_http_read(first, sizeof(first), &got);
    CHECK(read_result == AIRDROP_FORWARD_READ_DATA || read_result == AIRDROP_FORWARD_READ_END);
    CHECK(got <= sizeof(first));
    airdrop_forward_http_close(false);
    join_producer(thread);
    CHECK(!producer.ok);
    CHECK(producer.failed_stage != NULL);
    CHECK(airdrop_forward_status_json(json, sizeof(json)));
    CHECK(strstr(json, "\"upload_active\":false") != NULL);
    CHECK(json_count_file_state(json, "aborted") == 1);
    CHECK(airdrop_forward_busy() == false);

    // A fresh upload after both failures still works end-to-end.
    producer = (producer_arg_t){.body = dvzip_bytes, .body_length = body_length};
    thread = start_producer(&producer);
    CHECK(thread != (test_thread_t)0);
    CHECK(status_wait_for_awaiting(&id, &index, &size, &active));
    CHECK(id > 0 && size == SINGLE_BYTES);
    memset(&info, 0, sizeof(info));
    CHECK(airdrop_forward_http_open(-1, id, &info));
    uint8_t captured[SINGLE_BYTES];
    size_t length = 0;
    for (;;) {
        uint8_t chunk[333];
        size_t part = 0;
        const airdrop_forward_read_result_t result =
            airdrop_forward_http_read(chunk, sizeof(chunk), &part);
        if (result == AIRDROP_FORWARD_READ_END) {
            break;
        }
        CHECK(result == AIRDROP_FORWARD_READ_DATA);
        if (result != AIRDROP_FORWARD_READ_DATA) {
            break;
        }
        CHECK(part <= sizeof(captured) - length);
        if (part <= sizeof(captured) - length) {
            memcpy(captured + length, chunk, part);
            length += part;
        }
    }
    CHECK(length == SINGLE_BYTES && memcmp(captured, single_payload, SINGLE_BYTES) == 0);
    airdrop_forward_http_close(true);
    join_producer(thread);
    CHECK(producer.ok);
    CHECK(airdrop_forward_status_json(json, sizeof(json)));
    CHECK(json_count_file_state(json, "complete") == 1);
    CHECK(airdrop_forward_busy() == false);
}

static void test_api_guards(void)
{
    char json[64];
    CHECK(!airdrop_forward_status_json(NULL, sizeof(json)));
    CHECK(!airdrop_forward_status_json(json, 0));
    CHECK(!airdrop_forward_status_json(json, sizeof(json))); // too small for full status
    CHECK(!airdrop_forward_http_open(-1, 1, NULL));
    uint8_t data[4];
    size_t got = 0;
    CHECK(airdrop_forward_http_read(NULL, sizeof(data), &got) ==
          AIRDROP_FORWARD_READ_ERROR);
    CHECK(airdrop_forward_http_read(data, 0, &got) == AIRDROP_FORWARD_READ_ERROR);
    CHECK(airdrop_forward_http_read(data, sizeof(data), NULL) ==
          AIRDROP_FORWARD_READ_ERROR);
    CHECK(airdrop_forward_upload_begin() == AIRDROP_FORWARD_OK);
    CHECK(airdrop_forward_upload_begin() == AIRDROP_FORWARD_BUSY);
    CHECK(airdrop_forward_upload_feed(NULL, 1) == AIRDROP_UPLOAD_ERR_CORRUPT ||
          airdrop_forward_upload_feed(NULL, 1) == AIRDROP_UPLOAD_ERR_TRUNCATED);
    airdrop_forward_upload_abort();
    CHECK(airdrop_forward_busy() == false);
    // No file was attached/registered, and an upload with zero main files
    // cannot seal successfully.
    CHECK(airdrop_forward_upload_begin() == AIRDROP_FORWARD_OK);
    CHECK(airdrop_forward_upload_seal() != AIRDROP_UPLOAD_OK);
    airdrop_forward_upload_abort();
    CHECK(airdrop_forward_busy() == false);
    airdrop_forward_http_close(false);
    airdrop_forward_decline_pending();
}

int main(void)
{
    CHECK(airdrop_forward_init());
    test_multi_file_flow();
    test_single_file_legacy_no_id_and_cleanup();
    test_decline_and_consumer_abort_then_retry();
    test_api_guards();
    if (failures != 0) {
        printf("airdrop_forward: %d failure(s)\n", failures);
        return 1;
    }
    printf("airdrop_forward: all checks passed\n");
    return 0;
}
