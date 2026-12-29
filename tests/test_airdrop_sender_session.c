#include "airdrop_sender_session.h"

#include <stdio.h>
#include <string.h>

#include "sender_ask_response_fixture.inc"
#include "upload_fixtures.inc"

static int failures;

#define CHECK(condition)                                                                         \
    do {                                                                                         \
        if (!(condition)) {                                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                          \
            ++failures;                                                                          \
        }                                                                                        \
    } while (0)

static bool contains_bytes(const uint8_t *haystack, size_t haystack_len, const void *needle,
                           size_t needle_len)
{
    if (needle_len == 0 || needle_len > haystack_len) {
        return false;
    }
    for (size_t i = 0; i + needle_len <= haystack_len; ++i) {
        if (memcmp(haystack + i, needle, needle_len) == 0) {
            return true;
        }
    }
    return false;
}

typedef struct {
    uint8_t ask_capture[2048];
    size_t ask_len;
    uint8_t upload_capture[4096];
    size_t upload_len;
    uint8_t ask_response[1024];
    size_t ask_response_len;
    uint8_t upload_response[256];
    size_t upload_response_len;
    uint8_t discover_response[256];
    size_t discover_response_len;
    const uint8_t *recv_source;
    size_t recv_len;
    size_t recv_pos;
    unsigned send_count;
    unsigned ask_send_count;
    unsigned recv_calls;
    unsigned recv_chunk_limit;
    int recv_failure_code;
    int upload_recv_failure_code;
    bool discover_mode;
    bool upload_started;
    bool upload_final_sent;
    bool trigger_inner_discover;
    bool inner_discover_done;
    bool inner_discover_ok;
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
    if (mock->discover_mode) {
        if (length > sizeof(mock->ask_capture) - mock->ask_len) {
            return false;
        }
        memcpy(mock->ask_capture + mock->ask_len, data, length);
        mock->ask_len += length;
        return true;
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
        if (mock->upload_recv_failure_code != 0) {
            mock->recv_failure_code = mock->upload_recv_failure_code;
        }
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
    ++mock->recv_calls;
    if (mock->trigger_inner_discover && !mock->inner_discover_done &&
        mock->recv_calls >= 3) {
        // A nested session runs while the outer response is partially
        // buffered. Shared function-local static buffers would be clobbered.
        mock->inner_discover_done = true;
        static mock_t inner;
        memset(&inner, 0, sizeof(inner));
        inner.discover_mode = true;
        static const char response[] = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
        memcpy(inner.discover_response, response, sizeof(response) - 1);
        inner.discover_response_len = sizeof(response) - 1;
        inner.recv_source = inner.discover_response;
        inner.recv_len = inner.discover_response_len;
        airdrop_sender_transport_t inner_transport = {&inner, mock_send, mock_recv, NULL};
        unsigned inner_status = 0;
        mock->inner_discover_ok =
            airdrop_sender_session_discover(&inner_transport, "[fe80::9]", 8770,
                                            &inner_status) &&
            inner_status == 200;
    }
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
    if (mock->recv_chunk_limit != 0 && take > mock->recv_chunk_limit) {
        take = mock->recv_chunk_limit;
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

static size_t make_content_length_response(uint8_t *output, size_t capacity,
                                           const char *header_name, const uint8_t *body,
                                           size_t body_len)
{
    char head[192];
    const int head_len = snprintf(head, sizeof(head),
                                  "HTTP/1.1 200 OK\r\n%s: %u\r\n"
                                  "Content-Type: application/x-apple-plist\r\n"
                                  "Connection: close\r\n\r\n",
                                  header_name, (unsigned)body_len);
    if (head_len <= 0 || (size_t)head_len + body_len > capacity) {
        return 0;
    }
    memcpy(output, head, (size_t)head_len);
    memcpy(output + head_len, body, body_len);
    return (size_t)head_len + body_len;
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
    mock->recv_chunk_limit = 7;
}

static void fill_job(airdrop_sender_job_t *job)
{
    memset(job, 0, sizeof(*job));
    job->host = "[fe80::1]";
    job->port = 8770;
    job->sender_computer_name = "s3bridge";
    job->file_name = "hello.jpg";
    job->file_type = "public.jpeg";
    job->file_size = 445;
    job->payload = fixture_cpio;
    job->payload_bytes = sizeof(fixture_cpio);
    for (unsigned i = 0; i < 16; ++i) {
        job->random_transfer[i] = (uint8_t)i;
    }
    const uint8_t sender_id[6] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab};
    memcpy(job->random_sender, sender_id, 6);
}

static void test_ask_upload_success(void)
{
    mock_t mock;
    init_mock(&mock);
    airdrop_sender_job_t job;
    fill_job(&job);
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
        CHECK(result.upload_complete_sent);
    CHECK(strcmp(result.transfer_id, "00010203-0405-4607-8809-0A0B0C0D0E0F") == 0);
    CHECK(strcmp(result.sender_id, "0123456789ab") == 0);
    CHECK(result.upload_complete_sent);
    CHECK(strcmp(result.ask_response.receiver_computer_name, "iPhone") == 0);
    CHECK(strcmp(result.ask_response.receiver_pseudonym, "pseudonym-value-123") == 0);
    CHECK(strcmp(result.ask_response.receiver_push_token, "push-token-value-456") == 0);
    CHECK(result.ask_response.has_receiver_pseudonym);
    CHECK(result.ask_response.has_receiver_push_token);

    // Ask request captured: first request on the sender connection.
    CHECK(mock.ask_len > 100);
    CHECK(memcmp(mock.ask_capture, "POST /Ask HTTP/1.1\r\n", strlen("POST /Ask HTTP/1.1\r\n")) == 0);
    CHECK(contains_bytes(mock.ask_capture, mock.ask_len, "hello.jpg", 9));
    CHECK(contains_bytes(mock.ask_capture, mock.ask_len, result.transfer_id, 36));

    // Upload request: same TransferID, Ask-accepted pseudonym/token, chunked dvzip.
    CHECK(mock.upload_len > 300);
    CHECK(memcmp(mock.upload_capture, "POST /Upload HTTP/1.1\r\n",
                 strlen("POST /Upload HTTP/1.1\r\n")) == 0);
    CHECK(contains_bytes(mock.upload_capture, mock.upload_len, "TransferID: ", 12));
    CHECK(contains_bytes(mock.upload_capture, mock.upload_len, result.transfer_id, 36));
    CHECK(contains_bytes(mock.upload_capture, mock.upload_len,
                         "SenderPseudonym: pseudonym-value-123",
                         strlen("SenderPseudonym: pseudonym-value-123")));
    CHECK(contains_bytes(mock.upload_capture, mock.upload_len,
                         "SenderPushToken: push-token-value-456",
                         strlen("SenderPushToken: push-token-value-456")));
    CHECK(contains_bytes(mock.upload_capture, mock.upload_len,
                         "Content-Type: application/x-dvzip",
                         strlen("Content-Type: application/x-dvzip")));
    CHECK(contains_bytes(mock.upload_capture, mock.upload_len,
                         "Transfer-Encoding: chunked", strlen("Transfer-Encoding: chunked")));
    CHECK(contains_bytes(mock.upload_capture, mock.upload_len, fixture_cpio,
                         sizeof(fixture_cpio)));

    // Upload body starts with the stored dvzip header after the HTTP head.
    size_t header_end = 0;
    for (size_t i = 0; i + 3 < mock.upload_len; ++i) {
        if (memcmp(mock.upload_capture + i, "\r\n\r\n", 4) == 0) {
            header_end = i + 4;
            break;
        }
    }
    CHECK(header_end != 0);
    if (header_end != 0) {
        const uint8_t *body = mock.upload_capture + header_end;
        const size_t remaining = mock.upload_len - (size_t)(body - mock.upload_capture);
        CHECK(remaining > 4 + sizeof(fixture_cpio));
        // The first HTTP chunk carries the 4-byte stored dvzip block header.
        size_t position = 0;
        size_t chunk_size = 0;
        bool have_digit = false;
        while (position < remaining && body[position] != '\r') {
            const uint8_t ch = body[position++];
            CHECK(ch >= '0' && ch <= '9');
            if (ch >= '0' && ch <= '9') {
                chunk_size = chunk_size * 10U + (size_t)(ch - '0');
                have_digit = true;
            }
        }
        CHECK(have_digit && chunk_size == 4);
        CHECK(position + 1 < remaining && body[position] == '\r' &&
              body[position + 1] == '\n');
        position += 2;
        if (position + 4 <= remaining) {
            const uint8_t *dvzip = body + position;
            CHECK((dvzip[0] & 0x80) != 0);
            const size_t dvzip_len = ((size_t)(dvzip[0] & 0x7f) << 24) |
                                     ((size_t)dvzip[1] << 16) | ((size_t)dvzip[2] << 8) |
                                     dvzip[3];
            // Stored-block payload length excludes the 4-byte block header.
            CHECK(dvzip_len == sizeof(fixture_cpio));
        }
    }
    CHECK(mock.upload_final_sent);
    // Ask head/body (2) + Upload head (1) + coalesced block-header chunk (1)
    // + coalesced payload chunk (1) + final zero chunk (1) = 6 transport writes.
    // Previously prefix/data/CRLF were three separate writes per chunk (10).
    CHECK(mock.send_count == 6);
}

static void test_content_length_lowercase(void)
{
    mock_t mock;
    init_mock(&mock);
    mock.ask_response_len =
        make_content_length_response(mock.ask_response, sizeof(mock.ask_response),
                                     "content-length", fixture_ask_response,
                                     sizeof(fixture_ask_response));
    CHECK(mock.ask_response_len != 0);
    airdrop_sender_job_t job;
    fill_job(&job);
    airdrop_sender_transport_t transport = {&mock, mock_send, mock_recv, NULL};
    airdrop_sender_result_t result;
    memset(&result, 0, sizeof(result));
    CHECK(airdrop_sender_session_ask_upload(&transport, &job, &result));
    CHECK(result.ask_status == 200);
    CHECK(result.upload_status == 200);
    CHECK(strcmp(result.ask_response.receiver_computer_name, "iPhone") == 0);
    CHECK(mock.upload_final_sent);
}

static void test_content_length_rejected(uint8_t *response, size_t response_len,
                                         unsigned expected_upload_status)
{
    mock_t mock;
    memset(&mock, 0, sizeof(mock));
    mock.discover_mode = true;
    mock.recv_source = response;
    mock.recv_len = response_len;
    airdrop_sender_transport_t transport = {&mock, mock_send, mock_recv, NULL};
    unsigned status = 0;
    CHECK(!airdrop_sender_session_discover(&transport, "[fe80::2]", 8770, &status));
    CHECK(status == expected_upload_status);
    CHECK(mock.upload_len == 0);
}

static void test_content_length_overflow(void)
{
    static uint8_t response[256];
    static const char head[] = "HTTP/1.1 200 OK\r\n"
                               "Content-Length: 18446744073709551617\r\n\r\n";
    memcpy(response, head, sizeof(head) - 1);
    response[sizeof(head) - 1] = 'x';
    test_content_length_rejected(response, sizeof(head), 0);
}

static void test_content_length_too_large(void)
{
    static uint8_t response[1200];
    static const char head[] = "HTTP/1.1 200 OK\r\nContent-Length: 1025\r\n\r\n";
    memcpy(response, head, sizeof(head) - 1);
    memset(response + sizeof(head) - 1, 'x', 1025);
    test_content_length_rejected(response, sizeof(head) - 1 + 1025, 0);
}

static void test_response_read_reentrant(void)
{
    mock_t mock;
    init_mock(&mock);
    mock.trigger_inner_discover = true;
    airdrop_sender_job_t job;
    fill_job(&job);
    airdrop_sender_transport_t transport = {&mock, mock_send, mock_recv, NULL};
    airdrop_sender_result_t result;
    memset(&result, 0, sizeof(result));
    CHECK(airdrop_sender_session_ask_upload(&transport, &job, &result));
    CHECK(mock.inner_discover_done);
    CHECK(mock.inner_discover_ok);
    CHECK(result.ask_status == 200);
    CHECK(result.upload_status == 200);
    CHECK(strcmp(result.ask_response.receiver_computer_name, "iPhone") == 0);
}

static void test_ask_read_failures(void)
{
    static const struct {
        int recv_code;
        size_t response_len;
        airdrop_sender_failure_t expected;
    } cases[] = {
        {AIRDROP_SENDER_RECV_TIMEOUT, 0, AIRDROP_SENDER_FAILURE_ASK_TIMEOUT},
        {0, 0, AIRDROP_SENDER_FAILURE_ASK_CLOSED},
        {AIRDROP_SENDER_RECV_ERROR, 0, AIRDROP_SENDER_FAILURE_ASK_ERROR},
        {AIRDROP_SENDER_RECV_CANCELLED, 0, AIRDROP_SENDER_FAILURE_CANCELLED},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        mock_t mock;
        init_mock(&mock);
        mock.ask_response_len = cases[i].response_len;
        mock.recv_failure_code = cases[i].recv_code;
        airdrop_sender_job_t job;
        fill_job(&job);
        airdrop_sender_transport_t transport = {&mock, mock_send, mock_recv, NULL};
        airdrop_sender_result_t result;
        memset(&result, 0, sizeof(result));
        CHECK(!airdrop_sender_session_ask_upload(&transport, &job, &result));
        CHECK(result.ask_status == 0);
        CHECK(result.upload_status == 0);
        CHECK(!result.upload_complete_sent);
        CHECK(result.failure == cases[i].expected);
        CHECK(mock.send_count == 2);
    }
}

static void test_upload_read_failures(void)
{
    static const struct {
        int recv_code;
        airdrop_sender_failure_t expected;
    } cases[] = {
        {AIRDROP_SENDER_RECV_TIMEOUT, AIRDROP_SENDER_FAILURE_UPLOAD_TIMEOUT},
        {0, AIRDROP_SENDER_FAILURE_UPLOAD_CLOSED},
        {AIRDROP_SENDER_RECV_ERROR, AIRDROP_SENDER_FAILURE_UPLOAD_ERROR},
        {AIRDROP_SENDER_RECV_CANCELLED, AIRDROP_SENDER_FAILURE_CANCELLED},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        mock_t mock;
        init_mock(&mock);
        mock.upload_response_len = 0;
        mock.upload_recv_failure_code = cases[i].recv_code;
        airdrop_sender_job_t job;
        fill_job(&job);
        airdrop_sender_transport_t transport = {&mock, mock_send, mock_recv, NULL};
        airdrop_sender_result_t result;
        memset(&result, 0, sizeof(result));
        CHECK(!airdrop_sender_session_ask_upload(&transport, &job, &result));
        CHECK(result.ask_status == 200);
        CHECK(result.upload_status == 0);
        CHECK(result.upload_complete_sent);
        CHECK(result.failure == cases[i].expected);
        CHECK(mock.upload_final_sent);
    }
}

static void test_discover(void)
{
    mock_t mock;
    memset(&mock, 0, sizeof(mock));
    mock.discover_mode = true;
    static const char response[] = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
    memcpy(mock.discover_response, response, sizeof(response) - 1);
    mock.discover_response_len = sizeof(response) - 1;
    mock.recv_source = mock.discover_response;
    mock.recv_len = mock.discover_response_len;
    airdrop_sender_transport_t transport = {&mock, mock_send, mock_recv, NULL};
    unsigned status = 0;
    CHECK(airdrop_sender_session_discover(&transport, "[fe80::2]", 8770, &status));
    CHECK(status == 200);
    CHECK(mock.ask_len > 40 && memcmp(mock.ask_capture, "POST /Discover HTTP/1.1\r\n",
                                      strlen("POST /Discover HTTP/1.1\r\n")) == 0);
    CHECK(contains_bytes(mock.ask_capture, mock.ask_len, "Content-Length: 42\r\n",
                         strlen("Content-Length: 42\r\n")));
}

static void test_declined(void)
{
    mock_t mock;
    init_mock(&mock);
    // Replace the Ask response with a 403 rejection.
    static const char denied[] = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n";
    memcpy(mock.ask_response, denied, sizeof(denied) - 1);
    mock.ask_response_len = sizeof(denied) - 1;
    airdrop_sender_job_t job;
    fill_job(&job);
    airdrop_sender_transport_t transport = {&mock, mock_send, mock_recv, NULL};
    airdrop_sender_result_t result;
    memset(&result, 0, sizeof(result));
    CHECK(!airdrop_sender_session_ask_upload(&transport, &job, &result));
    CHECK(result.ask_status == 403);
    CHECK(result.upload_status == 0);
    CHECK(mock.send_count == 2);
}

static void test_cancellation(void)
{
    airdrop_sender_job_t job;
    airdrop_sender_result_t result;

    // Cancelled after both Ask request writes, before any response byte.
    mock_t mock;
    init_mock(&mock);
    mock.cancel_after_send_count = 2;
    fill_job(&job);
    airdrop_sender_transport_t transport = {
        .context = &mock,
        .send = mock_send,
        .recv = mock_recv,
        .cancelled = mock_cancelled,
    };
    memset(&result, 0, sizeof(result));
    CHECK(!airdrop_sender_session_ask_upload(&transport, &job, &result));
    CHECK(result.ask_status == 0 && result.upload_status == 0);
    CHECK(result.failure == AIRDROP_SENDER_FAILURE_CANCELLED);
    CHECK(!result.upload_complete_sent);
    CHECK(mock.send_count == 2 && mock.recv_calls == 0);

    // Cancelled after Upload request head reached the transport, before any
    // file payload chunk was sent.
    mock_t upload_cancel;
    init_mock(&upload_cancel);
    upload_cancel.cancel_after_send_count = 3;
    fill_job(&job);
    airdrop_sender_transport_t upload_transport = {
        .context = &upload_cancel,
        .send = mock_send,
        .recv = mock_recv,
        .cancelled = mock_cancelled,
    };
    memset(&result, 0, sizeof(result));
    CHECK(!airdrop_sender_session_ask_upload(&upload_transport, &job, &result));
    CHECK(result.ask_status == 200 && result.upload_status == 0);
    CHECK(result.failure == AIRDROP_SENDER_FAILURE_CANCELLED);
    CHECK(!result.upload_complete_sent);
    CHECK(!upload_cancel.upload_final_sent);

    // Cancelled right after the terminating Upload chunk was sent: the
    // receiver may already have the file, so the caller can distinguish this
    // from a pre-send cancellation via upload_complete_sent.
    mock_t final_cancel;
    init_mock(&final_cancel);
    final_cancel.cancel_after_final_send = true;
    fill_job(&job);
    airdrop_sender_transport_t final_transport = {
        .context = &final_cancel,
        .send = mock_send,
        .recv = mock_recv,
        .cancelled = mock_cancelled,
    };
    memset(&result, 0, sizeof(result));
    CHECK(!airdrop_sender_session_ask_upload(&final_transport, &job, &result));
    CHECK(result.ask_status == 200 && result.upload_status == 0);
    CHECK(result.failure == AIRDROP_SENDER_FAILURE_CANCELLED);
    CHECK(result.upload_complete_sent);
    CHECK(final_cancel.upload_final_sent);
}

static void expect_outcome(bool ok, bool cancel_requested, bool waiting_accept,
                           const airdrop_sender_result_t *result,
                           airdrop_sender_outcome_status_t status, const char *error)
{
    const airdrop_sender_outcome_t outcome =
        airdrop_sender_classify_outcome(ok, cancel_requested, waiting_accept, result);
    if (outcome.status != status || strcmp(outcome.error, error) != 0) {
        printf("FAIL outcome: got status=%d error=%s expected status=%d error=%s\n",
               (int)outcome.status, outcome.error, (int)status, error);
        ++failures;
    }
}

static void test_outcome_classification(void)
{
    airdrop_sender_result_t result;
    memset(&result, 0, sizeof(result));
    expect_outcome(true, false, false, &result, AIRDROP_SENDER_OUTCOME_COMPLETE, "");
    expect_outcome(false, true, false, NULL, AIRDROP_SENDER_OUTCOME_CANCELLED, "cancelled");
    result.failure = AIRDROP_SENDER_FAILURE_CANCELLED;
    expect_outcome(false, false, false, &result, AIRDROP_SENDER_OUTCOME_CANCELLED,
                   "cancelled");
    result.failure = AIRDROP_SENDER_FAILURE_PROGRESS_CANCELLED;
    expect_outcome(false, false, false, &result, AIRDROP_SENDER_OUTCOME_CANCELLED,
                   "cancelled");
    expect_outcome(false, false, false, NULL, AIRDROP_SENDER_OUTCOME_FAILED,
                   "connection_lost");

    memset(&result, 0, sizeof(result));
    result.ask_status = 403;
    expect_outcome(false, false, false, &result, AIRDROP_SENDER_OUTCOME_REJECTED,
                   "ask_rejected");
    memset(&result, 0, sizeof(result));
    result.failure = AIRDROP_SENDER_FAILURE_ASK_TIMEOUT;
    expect_outcome(false, false, true, &result, AIRDROP_SENDER_OUTCOME_FAILED,
                   "accept_timeout");
    result.failure = AIRDROP_SENDER_FAILURE_ASK_CLOSED;
    expect_outcome(false, false, true, &result, AIRDROP_SENDER_OUTCOME_FAILED,
                   "connection_lost");
    expect_outcome(false, false, false, &result, AIRDROP_SENDER_OUTCOME_FAILED,
                   "connection_lost");

    memset(&result, 0, sizeof(result));
    result.ask_status = 200;
    result.upload_status = 500;
    expect_outcome(false, false, false, &result, AIRDROP_SENDER_OUTCOME_FAILED,
                   "upload_failed");
    static const airdrop_sender_failure_t lost_failures[] = {
        AIRDROP_SENDER_FAILURE_UPLOAD_TIMEOUT,
        AIRDROP_SENDER_FAILURE_UPLOAD_CLOSED,
        AIRDROP_SENDER_FAILURE_UPLOAD_ERROR,
        AIRDROP_SENDER_FAILURE_RESPONSE_INVALID,
    };
    for (size_t i = 0; i < sizeof(lost_failures) / sizeof(lost_failures[0]); ++i) {
        result.upload_status = 0;
        result.upload_complete_sent = true;
        result.failure = lost_failures[i];
        expect_outcome(false, false, false, &result, AIRDROP_SENDER_OUTCOME_UNCERTAIN,
                       "upload_uncertain");
    }
    memset(&result, 0, sizeof(result));
    result.ask_status = 200;
    result.failure = AIRDROP_SENDER_FAILURE_SEND_FAILED;
    expect_outcome(false, false, false, &result, AIRDROP_SENDER_OUTCOME_FAILED,
                   "connection_lost");
    result.failure = AIRDROP_SENDER_FAILURE_UPLOAD_CLOSED;
    expect_outcome(false, false, false, &result, AIRDROP_SENDER_OUTCOME_FAILED,
                   "connection_lost");
    result.failure = AIRDROP_SENDER_FAILURE_UPLOAD_ERROR;
    expect_outcome(false, false, false, &result, AIRDROP_SENDER_OUTCOME_FAILED,
                   "connection_lost");
    result.failure = AIRDROP_SENDER_FAILURE_UPLOAD_TIMEOUT;
    expect_outcome(false, false, false, &result, AIRDROP_SENDER_OUTCOME_FAILED,
                   "upload_no_response");
}

int main(void)
{
    test_ask_upload_success();
    test_content_length_lowercase();
    test_content_length_overflow();
    test_content_length_too_large();
    test_response_read_reentrant();
    test_ask_read_failures();
    test_upload_read_failures();
    test_discover();
    test_declined();
    test_cancellation();
    test_outcome_classification();
    if (failures != 0) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("airdrop_sender_session: all checks passed\n");
    return 0;
}
