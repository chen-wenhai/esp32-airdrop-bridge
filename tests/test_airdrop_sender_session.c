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
    unsigned recv_chunk_limit;
    bool discover_mode;
} mock_t;

static bool mock_send(void *context, const uint8_t *data, size_t length)
{
    mock_t *mock = context;
    ++mock->send_count;
    if (mock->discover_mode) {
        if (length > sizeof(mock->ask_capture) - mock->ask_len) {
            return false;
        }
        memcpy(mock->ask_capture + mock->ask_len, data, length);
        mock->ask_len += length;
        return true;
    }
    if (mock->send_count == 1 || mock->send_count == 2) {
        if (length > sizeof(mock->ask_capture) - mock->ask_len) {
            return false;
        }
        memcpy(mock->ask_capture + mock->ask_len, data, length);
        mock->ask_len += length;
        if (mock->send_count == 2) {
            mock->recv_source = mock->ask_response;
            mock->recv_len = mock->ask_response_len;
            mock->recv_pos = 0;
        }
        return true;
    }
    if (length > sizeof(mock->upload_capture) - mock->upload_len) {
        return false;
    }
    memcpy(mock->upload_capture + mock->upload_len, data, length);
    mock->upload_len += length;
    if (mock->send_count == 7) {
        mock->recv_source = mock->upload_response;
        mock->recv_len = mock->upload_response_len;
        mock->recv_pos = 0;
    }
    return true;
}

static int mock_recv(void *context, uint8_t *data, size_t length)
{
    mock_t *mock = context;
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
    CHECK(strcmp(result.transfer_id, "00010203-0405-4607-8809-0A0B0C0D0E0F") == 0);
    CHECK(strcmp(result.sender_id, "0123456789ab") == 0);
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
        // Chunk size line e.g. "116\r\n" then 4-byte dvzip header.
        const uint8_t *crlf = NULL;
        for (size_t i = 0; i + 1 < remaining; ++i) {
            if (body[i] == '\r' && body[i + 1] == '\n') {
                crlf = body + i;
                break;
            }
        }
        CHECK(crlf != NULL && crlf - body >= 2 && crlf - body <= 6);
        if (crlf != NULL) {
            const uint8_t *dvzip = crlf + 2;
            CHECK((dvzip[0] & 0x80) != 0);
            const size_t dvzip_len = ((size_t)(dvzip[0] & 0x7f) << 24) |
                                     ((size_t)dvzip[1] << 16) | ((size_t)dvzip[2] << 8) |
                                     dvzip[3];
            CHECK(dvzip_len == sizeof(fixture_cpio) + 4);
        }
    }
    CHECK(mock.send_count == 7);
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
    airdrop_sender_transport_t transport = {&mock, mock_send, mock_recv};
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
    airdrop_sender_transport_t transport = {&mock, mock_send, mock_recv};
    airdrop_sender_result_t result;
    memset(&result, 0, sizeof(result));
    CHECK(!airdrop_sender_session_ask_upload(&transport, &job, &result));
    CHECK(result.ask_status == 403);
    CHECK(result.upload_status == 0);
    CHECK(mock.send_count == 2);
}

int main(void)
{
    test_ask_upload_success();
    test_discover();
    test_declined();
    if (failures != 0) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("airdrop_sender_session: all checks passed\n");
    return 0;
}
