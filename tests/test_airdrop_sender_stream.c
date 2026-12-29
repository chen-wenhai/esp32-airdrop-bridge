#include "airdrop_sender_session.h"

#include <stdio.h>
#include <string.h>

#include "airdrop_sender.h"
#include "sender_ask_response_fixture.inc"

static int failures;

#define CHECK(condition)                                                                         \
    do {                                                                                         \
        if (!(condition)) {                                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                          \
            ++failures;                                                                          \
        }                                                                                        \
    } while (0)

typedef struct {
    uint8_t ask_capture[4096];
    size_t ask_len;
    uint8_t upload_capture[200000];
    size_t upload_len;
    uint8_t ask_response[1024];
    size_t ask_response_len;
    uint8_t upload_response[256];
    size_t upload_response_len;
    const uint8_t *recv_source;
    size_t recv_len;
    size_t recv_pos;
    unsigned send_count;
    unsigned ask_send_count;
    int recv_failure_code;
    bool upload_started;
    bool upload_final_sent;
    bool cancel_flag;
    unsigned cancel_after_send_count;
    bool cancel_after_final_send;
} mock_t;

static bool mock_send(void *context, const uint8_t *data, size_t length)
{
    mock_t *mock = context;
    ++mock->send_count;
    if (mock->cancel_after_send_count != 0 &&
        mock->send_count >= mock->cancel_after_send_count) {
        mock->cancel_flag = true;
    }
    if (!mock->upload_started && mock->ask_send_count < 2) {
        if (length > sizeof(mock->ask_capture) - mock->ask_len) {
            return false;
        }
        memcpy(mock->ask_capture + mock->ask_len, data, length);
        mock->ask_len += length;
        ++mock->ask_send_count;
        if (mock->ask_send_count == 2) {
            mock->recv_source = mock->ask_response;
            mock->recv_len = mock->ask_response_len;
            mock->recv_pos = 0;
        }
        return true;
    }
    mock->upload_started = true;
    if (length > sizeof(mock->upload_capture) - mock->upload_len) {
        return false;
    }
    memcpy(mock->upload_capture + mock->upload_len, data, length);
    mock->upload_len += length;
    if (length == 5 && memcmp(data, "0\r\n\r\n", 5) == 0) {
        mock->upload_final_sent = true;
        if (mock->cancel_after_final_send) {
            mock->cancel_flag = true;
        }
        mock->recv_source = mock->upload_response;
        mock->recv_len = mock->upload_response_len;
        mock->recv_pos = 0;
    }
    return true;
}

static bool mock_cancelled(void *context)
{
    mock_t *mock = context;
    return mock->cancel_flag;
}

static int mock_recv(void *context, uint8_t *data, size_t length)
{
    mock_t *mock = context;
    if (mock->recv_failure_code != 0) {
        return mock->recv_failure_code;
    }
    if (!mock->recv_source || mock->recv_pos >= mock->recv_len) {
        return 0;
    }
    size_t take = mock->recv_len - mock->recv_pos;
    if (take > length) {
        take = length;
    }
    if (take > 7) {
        take = 7;
    }
    memcpy(data, mock->recv_source + mock->recv_pos, take);
    mock->recv_pos += take;
    return (int)take;
}

static size_t make_chunked_response(uint8_t *output, size_t capacity, const uint8_t *body,
                                    size_t body_len)
{
    static const char head[] = "HTTP/1.1 200 OK\r\nContent-Type: application/x-apple-plist\r\n"
                               "Transfer-Encoding: chunked\r\n\r\n";
    char prefix[24];
    const int prefix_len = snprintf(prefix, sizeof(prefix), "%x\r\n", (unsigned)body_len);
    const size_t total = sizeof(head) - 1 + (size_t)prefix_len + body_len + 2 + 5;
    if (total > capacity || prefix_len <= 0) {
        return 0;
    }
    size_t position = 0;
    memcpy(output + position, head, sizeof(head) - 1);
    position += sizeof(head) - 1;
    memcpy(output + position, prefix, (size_t)prefix_len);
    position += (size_t)prefix_len;
    memcpy(output + position, body, body_len);
    position += body_len;
    memcpy(output + position, "\r\n0\r\n\r\n", 7);
    position += 7;
    return position;
}

static void init_mock(mock_t *mock)
{
    memset(mock, 0, sizeof(*mock));
    mock->ask_response_len = make_chunked_response(mock->ask_response, sizeof(mock->ask_response),
                                                   fixture_ask_response,
                                                   sizeof(fixture_ask_response));
    static const char upload_ok[] = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n"
                                    "Connection: close\r\n\r\n";
    memcpy(mock->upload_response, upload_ok, sizeof(upload_ok) - 1);
    mock->upload_response_len = sizeof(upload_ok) - 1;
}

typedef struct {
    unsigned ask_wait;
    unsigned upload_begin;
    unsigned upload_progress;
    uint64_t last_done;
    uint64_t total;
    bool monotonic;
} progress_record_t;

static bool record_progress(void *context, airdrop_sender_progress_event_t event, uint64_t done,
                            uint64_t total)
{
    progress_record_t *record = context;
    if (event == AIRDROP_SENDER_PROGRESS_ASK_WAIT) {
        ++record->ask_wait;
    } else if (event == AIRDROP_SENDER_PROGRESS_UPLOAD_BEGIN) {
        ++record->upload_begin;
        record->total = total;
    } else if (event == AIRDROP_SENDER_PROGRESS_UPLOAD_BYTES) {
        ++record->upload_progress;
        if (done < record->last_done) {
            record->monotonic = false;
        }
        record->last_done = done;
    }
    return true;
}

static bool hex_line(const uint8_t *data, size_t length, size_t *position, size_t *value)
{
    size_t result = 0;
    bool any = false;
    while (*position < length) {
        const uint8_t ch = data[(*position)++];
        if (ch == '\r') {
            if (*position >= length || data[*position] != '\n') {
                return false;
            }
            ++*position;
            *value = result;
            return any;
        }
        unsigned digit;
        if (ch >= '0' && ch <= '9') {
            digit = (unsigned)(ch - '0');
        } else if (ch >= 'a' && ch <= 'f') {
            digit = (unsigned)(ch - 'a' + 10);
        } else {
            return false;
        }
        result = (result << 4) | digit;
        any = true;
    }
    return false;
}

static size_t decode_upload_chunked(const uint8_t *capture, size_t length, uint8_t *body,
                                    size_t capacity)
{
    size_t position = 0;
    while (position + 3 < length) {
        if (memcmp(capture + position, "\r\n\r\n", 4) == 0) {
            position += 4;
            break;
        }
        ++position;
    }
    size_t used = 0;
    while (position < length) {
        size_t chunk = 0;
        if (!hex_line(capture, length, &position, &chunk)) {
            return 0;
        }
        if (chunk == 0) {
            return used;
        }
        if (chunk > length - position || chunk > capacity - used) {
            return 0;
        }
        memcpy(body + used, capture + position, chunk);
        used += chunk;
        position += chunk;
        if (position + 1 >= length || capture[position] != '\r' || capture[position + 1] != '\n') {
            return 0;
        }
        position += 2;
    }
    return 0;
}

static void test_stream_file_success(void)
{
    static uint8_t file_data[10000];
    static uint8_t expected_cpio[12000];
    static uint8_t decoded[16000];
    for (size_t i = 0; i < sizeof(file_data); ++i) {
        file_data[i] = (uint8_t)((i * 37U + 11U) & 0xffU);
    }
    const char *name = "stream-test.bin";
    const size_t expected_len = airdrop_sender_build_single_file_cpio(
        expected_cpio, sizeof(expected_cpio), name, file_data, sizeof(file_data));
    CHECK(expected_len > sizeof(file_data));

    mock_t mock;
    init_mock(&mock);
    airdrop_sender_job_t job;
    memset(&job, 0, sizeof(job));
    job.host = "[fe80::1]";
    job.port = 8770;
    job.sender_computer_name = "s3bridge";
    job.file_name = name;
    job.file_type = "public.data";
    job.file_size = sizeof(file_data);
    for (unsigned i = 0; i < 16; ++i) {
        job.random_transfer[i] = (uint8_t)i;
    }
    const uint8_t sender_id[6] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab};
    memcpy(job.random_sender, sender_id, 6);
    airdrop_sender_transport_t transport = {
        .context = &mock,
        .send = mock_send,
        .recv = mock_recv,
    };
    progress_record_t progress;
    memset(&progress, 0, sizeof(progress));
    progress.monotonic = true;
    airdrop_sender_result_t result;
    memset(&result, 0, sizeof(result));
    CHECK(airdrop_sender_session_ask_upload_file(&transport, &job, file_data,
                                                 sizeof(file_data), record_progress, &progress,
                                                 &result));
    CHECK(result.ask_status == 200);
    CHECK(result.upload_status == 200);
    CHECK(mock.upload_final_sent);
    CHECK(progress.ask_wait == 1);
    CHECK(progress.upload_begin == 1);
    CHECK(progress.upload_progress == 3);
    CHECK(progress.total == sizeof(file_data));
    CHECK(progress.last_done == sizeof(file_data));
    CHECK(progress.monotonic);

    CHECK(memcmp(mock.ask_capture, "POST /Ask HTTP/1.1\r\n", strlen("POST /Ask HTTP/1.1\r\n")) == 0);
    CHECK(memcmp(mock.upload_capture, "POST /Upload HTTP/1.1\r\n",
                 strlen("POST /Upload HTTP/1.1\r\n")) == 0);
    char total_header[48];
    snprintf(total_header, sizeof(total_header), "TotalBytes: %u", (unsigned)(expected_len + 4U));
    CHECK(mock.upload_len < sizeof(mock.upload_capture));
    mock.upload_capture[mock.upload_len] = '\0';
    CHECK(strstr((const char *)mock.upload_capture, total_header) != NULL);

    const size_t decoded_len =
        decode_upload_chunked(mock.upload_capture, mock.upload_len, decoded, sizeof(decoded));
    CHECK(decoded_len == expected_len + 4U);
    CHECK(decoded_len > 4);
    if (decoded_len > 4) {
        const uint32_t stored = ((uint32_t)decoded[0] << 24) | ((uint32_t)decoded[1] << 16) |
                                ((uint32_t)decoded[2] << 8) | (uint32_t)decoded[3];
        CHECK((stored & 0x80000000U) != 0);
        // Stored dvzip block headers carry the payload length excluding the
        // 4-byte header itself (max 128 KiB per block).
        CHECK((stored & 0x7fffffffU) == expected_len);
        CHECK(memcmp(decoded + 4, expected_cpio, expected_len) == 0);
    }
}

static void test_stream_file_multiblock(void)
{
    static uint8_t file_data[140000];
    static uint8_t expected_cpio[150000];
    static uint8_t decoded[160000];
    for (size_t i = 0; i < sizeof(file_data); ++i) {
        file_data[i] = (uint8_t)((i * 53U + 7U) & 0xffU);
    }
    const char *name = "multiblock-test.bin";
    const size_t expected_len = airdrop_sender_build_single_file_cpio(
        expected_cpio, sizeof(expected_cpio), name, file_data, sizeof(file_data));
    CHECK(expected_len > 131072U);
    CHECK(expected_len < sizeof(expected_cpio));

    static mock_t mock;
    init_mock(&mock);
    airdrop_sender_job_t job;
    memset(&job, 0, sizeof(job));
    job.host = "[fe80::1]";
    job.port = 8770;
    job.sender_computer_name = "ESP32 Bridge";
    job.file_name = name;
    job.file_type = "public.data";
    job.file_size = sizeof(file_data);
    airdrop_sender_transport_t transport = {
        .context = &mock,
        .send = mock_send,
        .recv = mock_recv,
    };
    progress_record_t progress;
    memset(&progress, 0, sizeof(progress));
    progress.monotonic = true;
    airdrop_sender_result_t result;
    memset(&result, 0, sizeof(result));
    CHECK(airdrop_sender_session_ask_upload_file(&transport, &job, file_data,
                                                 sizeof(file_data), record_progress, &progress,
                                                 &result));
    CHECK(result.ask_status == 200);
    CHECK(result.upload_status == 200);
    CHECK(mock.upload_final_sent);
    CHECK(progress.total == sizeof(file_data));
    CHECK(progress.last_done == sizeof(file_data));
    CHECK(progress.monotonic);

    const size_t expected_blocks = (expected_len + 131071U) / 131072U;
    CHECK(expected_blocks == 2U);
    char total_header[64];
    snprintf(total_header, sizeof(total_header), "TotalBytes: %u",
             (unsigned)(expected_len + expected_blocks * 4U));
    CHECK(mock.upload_len < sizeof(mock.upload_capture));
    mock.upload_capture[mock.upload_len] = '\0';
    CHECK(strstr((const char *)mock.upload_capture, total_header) != NULL);

    const size_t decoded_len =
        decode_upload_chunked(mock.upload_capture, mock.upload_len, decoded, sizeof(decoded));
    CHECK(decoded_len == expected_len + expected_blocks * 4U);
    size_t position = 0;
    size_t cpio_position = 0;
    size_t blocks = 0;
    while (position + 4U <= decoded_len) {
        const uint32_t stored = ((uint32_t)decoded[position] << 24) |
                                ((uint32_t)decoded[position + 1] << 16) |
                                ((uint32_t)decoded[position + 2] << 8) |
                                (uint32_t)decoded[position + 3];
        CHECK((stored & 0x80000000U) != 0);
        const size_t payload = (size_t)(stored & 0x7fffffffU);
        CHECK(payload > 0U && payload <= 131072U);
        CHECK(position + 4U + payload <= decoded_len);
        CHECK(cpio_position + payload <= expected_len);
        if (position + 4U + payload <= decoded_len &&
            cpio_position + payload <= expected_len) {
            CHECK(memcmp(decoded + position + 4U, expected_cpio + cpio_position, payload) == 0);
        }
        position += 4U + payload;
        cpio_position += payload;
        ++blocks;
    }
    CHECK(position == decoded_len);
    CHECK(cpio_position == expected_len);
    CHECK(blocks == expected_blocks);
}

static void test_legacy_ask_upload_multiblock(void)
{
    static uint8_t payload[140000];
    static uint8_t decoded[160000];
    for (size_t i = 0; i < sizeof(payload); ++i) {
        payload[i] = (uint8_t)((i * 29U + 3U) & 0xffU);
    }
    static mock_t mock;
    init_mock(&mock);
    airdrop_sender_job_t job;
    memset(&job, 0, sizeof(job));
    job.host = "[fe80::1]";
    job.port = 8770;
    job.sender_computer_name = "ESP32 Bridge";
    job.file_name = "legacy-multiblock.bin";
    job.file_type = "public.data";
    job.file_size = sizeof(payload);
    job.payload = payload;
    job.payload_bytes = sizeof(payload);
    for (unsigned i = 0; i < 16; ++i) {
        job.random_transfer[i] = (uint8_t)i;
    }
    const uint8_t sender_id[6] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab};
    memcpy(job.random_sender, sender_id, 6);
    airdrop_sender_transport_t transport = {
        .context = &mock,
        .send = mock_send,
        .recv = mock_recv,
    };
    airdrop_sender_result_t result;
    memset(&result, 0, sizeof(result));
    CHECK(airdrop_sender_session_ask_upload(&transport, &job, &result));
    CHECK(result.ask_status == 200);
    CHECK(result.upload_status == 200);
    CHECK(mock.upload_final_sent);

    const size_t expected_blocks = (sizeof(payload) + 131071U) / 131072U;
    CHECK(expected_blocks == 2U);
    char total_header[64];
    snprintf(total_header, sizeof(total_header), "TotalBytes: %u",
             (unsigned)(sizeof(payload) + expected_blocks * 4U));
    CHECK(mock.upload_len < sizeof(mock.upload_capture));
    mock.upload_capture[mock.upload_len] = '\0';
    CHECK(strstr((const char *)mock.upload_capture, total_header) != NULL);

    const size_t decoded_len =
        decode_upload_chunked(mock.upload_capture, mock.upload_len, decoded, sizeof(decoded));
    CHECK(decoded_len == sizeof(payload) + expected_blocks * 4U);
    size_t position = 0;
    size_t payload_position = 0;
    size_t blocks = 0;
    while (position + 4U <= decoded_len) {
        const uint32_t stored = ((uint32_t)decoded[position] << 24) |
                                ((uint32_t)decoded[position + 1] << 16) |
                                ((uint32_t)decoded[position + 2] << 8) |
                                (uint32_t)decoded[position + 3];
        CHECK((stored & 0x80000000U) != 0);
        const size_t block_payload = (size_t)(stored & 0x7fffffffU);
        CHECK(block_payload > 0U && block_payload <= 131072U);
        CHECK(position + 4U + block_payload <= decoded_len);
        CHECK(payload_position + block_payload <= sizeof(payload));
        if (position + 4U + block_payload <= decoded_len &&
            payload_position + block_payload <= sizeof(payload)) {
            CHECK(memcmp(decoded + position + 4U, payload + payload_position, block_payload) == 0);
        }
        position += 4U + block_payload;
        payload_position += block_payload;
        ++blocks;
    }
    CHECK(position == decoded_len);
    CHECK(payload_position == sizeof(payload));
    CHECK(blocks == expected_blocks);
}

static void test_stream_file_ask_read_failures(void)
{
    static const struct {
        int recv_code;
        airdrop_sender_failure_t expected;
    } cases[] = {
        {AIRDROP_SENDER_RECV_TIMEOUT, AIRDROP_SENDER_FAILURE_ASK_TIMEOUT},
        {0, AIRDROP_SENDER_FAILURE_ASK_CLOSED},
        {AIRDROP_SENDER_RECV_ERROR, AIRDROP_SENDER_FAILURE_ASK_ERROR},
    };
    static uint8_t file_data[16];
    for (size_t i = 0; i < sizeof(file_data); ++i) {
        file_data[i] = (uint8_t)i;
    }
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        static mock_t mock;
        init_mock(&mock);
        mock.ask_response_len = 0;
        mock.recv_failure_code = cases[i].recv_code;
        airdrop_sender_job_t job;
        memset(&job, 0, sizeof(job));
        job.host = "[fe80::1]";
        job.port = 8770;
        job.sender_computer_name = "ESP32 Bridge";
        job.file_name = "failure-test.bin";
        job.file_type = "public.data";
        job.file_size = sizeof(file_data);
        airdrop_sender_transport_t transport = {
            .context = &mock,
            .send = mock_send,
            .recv = mock_recv,
        };
        airdrop_sender_result_t result;
        memset(&result, 0, sizeof(result));
        CHECK(!airdrop_sender_session_ask_upload_file(&transport, &job, file_data,
                                                      sizeof(file_data), NULL, NULL, &result));
        CHECK(result.ask_status == 0);
        CHECK(result.failure == cases[i].expected);
        CHECK(!mock.upload_started);
    }
}

typedef struct {
    bool reject_upload_progress;
} progress_cancel_t;

static bool progress_cancel_cb(void *context, airdrop_sender_progress_event_t event,
                               uint64_t done, uint64_t total)
{
    progress_cancel_t *control = context;
    (void)done;
    (void)total;
    return !(control->reject_upload_progress &&
             event == AIRDROP_SENDER_PROGRESS_UPLOAD_BYTES);
}

static void test_stream_cancellation(void)
{
    static uint8_t file_data[512];
    for (size_t i = 0; i < sizeof(file_data); ++i) {
        file_data[i] = (uint8_t)i;
    }
    airdrop_sender_job_t job;
    memset(&job, 0, sizeof(job));
    job.host = "[fe80::1]";
    job.port = 8770;
    job.sender_computer_name = "ESP32 Bridge";
    job.file_name = "cancel.bin";
    job.file_type = "public.data";
    job.file_size = sizeof(file_data);

    // Cancellation during upload chunk writes.
    static mock_t mock;
    init_mock(&mock);
    mock.cancel_after_send_count = 4;
    airdrop_sender_transport_t transport = {
        .context = &mock,
        .send = mock_send,
        .recv = mock_recv,
        .cancelled = mock_cancelled,
    };
    airdrop_sender_result_t result;
    memset(&result, 0, sizeof(result));
    CHECK(!airdrop_sender_session_ask_upload_file(&transport, &job, file_data,
                                                  sizeof(file_data), NULL, NULL, &result));
    CHECK(result.ask_status == 200 && result.upload_status == 0);
    CHECK(result.failure == AIRDROP_SENDER_FAILURE_CANCELLED);
    CHECK(!result.upload_complete_sent);
    CHECK(!mock.upload_final_sent);

    // Cancellation after the final zero chunk leaves an uncertain outcome:
    // all bytes were handed off, but no Upload response was read.
    static mock_t final_mock;
    init_mock(&final_mock);
    final_mock.cancel_after_final_send = true;
    airdrop_sender_transport_t final_transport = {
        .context = &final_mock,
        .send = mock_send,
        .recv = mock_recv,
        .cancelled = mock_cancelled,
    };
    memset(&result, 0, sizeof(result));
    CHECK(!airdrop_sender_session_ask_upload_file(&final_transport, &job, file_data,
                                                  sizeof(file_data), NULL, NULL, &result));
    CHECK(result.ask_status == 200 && result.upload_status == 0);
    CHECK(result.failure == AIRDROP_SENDER_FAILURE_CANCELLED);
    CHECK(result.upload_complete_sent);
    CHECK(final_mock.upload_final_sent);

    // Progress callback rejection (without a transport cancel callback) keeps
    // the dedicated PROGRESS_CANCELLED classification.
    static mock_t progress_mock;
    init_mock(&progress_mock);
    airdrop_sender_transport_t progress_transport = {
        .context = &progress_mock,
        .send = mock_send,
        .recv = mock_recv,
    };
    progress_cancel_t control = {.reject_upload_progress = true};
    memset(&result, 0, sizeof(result));
    CHECK(!airdrop_sender_session_ask_upload_file(&progress_transport, &job, file_data,
                                                  sizeof(file_data), progress_cancel_cb,
                                                  &control, &result));
    CHECK(result.ask_status == 200 && result.upload_status == 0);
    CHECK(result.failure == AIRDROP_SENDER_FAILURE_PROGRESS_CANCELLED);
    CHECK(!result.upload_complete_sent);
    CHECK(!progress_mock.upload_final_sent);
}

int main(void)
{
    test_stream_file_success();
    test_stream_file_multiblock();
    test_legacy_ask_upload_multiblock();
    test_stream_file_ask_read_failures();
    test_stream_cancellation();
    if (failures != 0) {
        printf("airdrop_sender_stream: %d failure(s)\n", failures);
        return 1;
    }
    printf("airdrop_sender_stream: ok\n");
    return 0;
}
