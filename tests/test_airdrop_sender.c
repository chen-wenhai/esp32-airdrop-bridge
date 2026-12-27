#include "airdrop_sender.h"
#include "airdrop_upload.h"

#include <stdio.h>
#include <string.h>

#include "sender_ask_response_fixture.inc"

static int failures;

#define CHECK(condition)                                                                         \
    do {                                                                                         \
        if (!(condition)) {                                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                          \
            ++failures;                                                                          \
        }                                                                                        \
    } while (0)

static bool contains(const uint8_t *haystack, size_t haystack_len, const char *needle)
{
    const size_t needle_len = strlen(needle);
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

static void test_ids(void)
{
    uint8_t uuid_bytes[16];
    for (unsigned i = 0; i < 16; ++i) {
        uuid_bytes[i] = (uint8_t)i;
    }
    char uuid[37];
    airdrop_sender_format_transfer_id(uuid, uuid_bytes);
    CHECK(strcmp(uuid, "00010203-0405-4607-8809-0A0B0C0D0E0F") == 0);

    const uint8_t id_bytes[6] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab};
    char sender_id[13];
    airdrop_sender_format_sender_id(sender_id, id_bytes);
    CHECK(strcmp(sender_id, "0123456789ab") == 0);
}

static void test_file_name_sanitize(void)
{
    char output[AIRDROP_SENDER_FILE_NAME_BYTES];
    static const char utf8_name[] =
        "\xE6\xB5\x8B\xE8\xAF\x95\xE6\x96\x87\xE4\xBB\xB6\xF0\x9F\x93\x84.txt";
    static const char utf8_input[] =
        "\xE6\x8A\xA5\xE5\x91\x8A/2026:\xE6\x9C\x80\xE7\xBB\x88?.txt";
    static const char utf8_expected[] =
        "\xE6\x8A\xA5\xE5\x91\x8A_2026_\xE6\x9C\x80\xE7\xBB\x88_.txt";
    static const char c1_input[] = "a\x01" "b\xC2\x85" "c.txt";
    static const char invalid_input[] = "bad\xFF" "name.txt";

    airdrop_sender_sanitize_file_name(utf8_name, output, sizeof(output));
    CHECK(strcmp(output, utf8_name) == 0);

    airdrop_sender_sanitize_file_name(utf8_input, output, sizeof(output));
    CHECK(strcmp(output, utf8_expected) == 0);

    airdrop_sender_sanitize_file_name(c1_input, output, sizeof(output));
    CHECK(strcmp(output, "a_b_c.txt") == 0);

    airdrop_sender_sanitize_file_name(invalid_input, output, sizeof(output));
    CHECK(strcmp(output, "bad_name.txt") == 0);

    airdrop_sender_sanitize_file_name("...", output, sizeof(output));
    CHECK(strcmp(output, "airdrop-file.bin") == 0);
    airdrop_sender_sanitize_file_name(NULL, output, sizeof(output));
    CHECK(strcmp(output, "airdrop-file.bin") == 0);

    // 100 three-byte UTF-8 characters + ".txt" must truncate at a valid
    // codepoint boundary when only 255 bytes fit.
    char long_input[400];
    static const char chinese_char[] = "\xE4\xB8\xAD";
    for (size_t i = 0; i < 100; ++i) {
        memcpy(long_input + i * 3, chinese_char, 3);
    }
    memcpy(long_input + 300, ".txt", 5);
    airdrop_sender_sanitize_file_name(long_input, output, sizeof(output));
    CHECK(strlen(output) == 255);
    CHECK(memcmp(output + 252, chinese_char, 3) == 0);
}

static void test_discover_body(void)
{
    uint8_t body[64];
    const size_t length = airdrop_sender_build_discover_body(body, sizeof(body));
    CHECK(length == 42);
    CHECK(memcmp(body, "bplist00", 8) == 0);
    CHECK(airdrop_sender_build_discover_body(body, 16) == 0);
}

static void test_ask_body(void)
{
    uint8_t body[2048];
    const size_t length = airdrop_sender_build_ask_body(
        body, sizeof(body), "hello.jpg", "public.jpeg", 445, "s3bridge", "0123456789ab",
        "1BE2D7FB-3F6E-4ED3-AF50-0D778B3A674A");
    CHECK(length > 200 && length < sizeof(body));
    CHECK(memcmp(body, "bplist00", 8) == 0);
    CHECK(contains(body, length, "BundleID"));
    CHECK(contains(body, length, "com.apple.finder"));
    CHECK(contains(body, length, "ConvertMediaFormats"));
    CHECK(contains(body, length, "Files"));
    CHECK(contains(body, length, "FileBomPath"));
    CHECK(contains(body, length, "./hello.jpg"));
    CHECK(contains(body, length, "FileIsDirectory"));
    CHECK(contains(body, length, "FileName"));
    CHECK(contains(body, length, "hello.jpg"));
    CHECK(contains(body, length, "FileSize"));
    CHECK(contains(body, length, "FileType"));
    CHECK(contains(body, length, "public.jpeg"));
    CHECK(contains(body, length, "SenderComputerName"));
    CHECK(contains(body, length, "s3bridge"));
    CHECK(contains(body, length, "SenderID"));
    CHECK(contains(body, length, "0123456789ab"));
    CHECK(contains(body, length, "SenderModelName"));
    CHECK(contains(body, length, "ESP32-S3"));
    CHECK(contains(body, length, "TransferID"));
    CHECK(contains(body, length, "1BE2D7FB-3F6E-4ED3-AF50-0D778B3A674A"));
    CHECK(contains(body, length, "TransferType"));
    CHECK(contains(body, length, "files"));
    CHECK(contains(body, length, "id"));

    // Trailer: last 32 bytes contain offset_size, ref_size, num_objects, top, offset_table.
    const uint8_t *trailer = body + length - 32;
    CHECK(trailer[6] == 1 || trailer[6] == 2);
    CHECK(trailer[7] == 1);
    CHECK(trailer[31] == length - 32 - 1 - 1 || trailer[31] > 0);
    CHECK(airdrop_sender_build_ask_body(body, sizeof(body), "", "public.jpeg", 1, "s3bridge",
                                        "0123456789ab", "UUID") == 0);
    CHECK(airdrop_sender_build_ask_body(body, 16, "hello.jpg", "public.jpeg", 1, "s3bridge",
                                        "0123456789ab", "UUID") == 0);

    FILE *dump = fopen("sender_ask_body.bin", "wb");
    if (dump != NULL) {
        (void)fwrite(body, 1, length, dump);
        fclose(dump);
    }
}

static void test_heads(void)
{
    uint8_t head[512];
    size_t length = airdrop_sender_build_discover_head(head, sizeof(head), "[fe80::1]", 8770, 42);
    CHECK(length > 0);
    CHECK(contains(head, length, "POST /Discover HTTP/1.1\r\n"));
    CHECK(contains(head, length, "Host: [fe80::1]:8770\r\n"));
    CHECK(contains(head, length, "Content-Length: 42\r\n"));
    CHECK(contains(head, length, "User-Agent: AirDrop/1.0\r\n"));

    length = airdrop_sender_build_ask_head(head, sizeof(head), "192.168.1.5", 8771, 512);
    CHECK(length > 0);
    CHECK(contains(head, length, "POST /Ask HTTP/1.1\r\n"));
    CHECK(contains(head, length, "Host: 192.168.1.5:8771\r\n"));
    CHECK(contains(head, length, "Content-Type: application/octet-stream\r\n"));
    CHECK(contains(head, length, "Content-Length: 512\r\n"));

    length = airdrop_sender_build_upload_head(head, sizeof(head), 1234, "psn-token", "push-token",
                                              "1BE2D7FB-3F6E-4ED3-AF50-0D778B3A674A");
    CHECK(length > 0);
    CHECK(contains(head, length, "POST /Upload HTTP/1.1\r\n"));
    CHECK(contains(head, length, "User-Agent: AirDrop/1.0\r\n"));
    CHECK(contains(head, length, "TotalBytes: 1234\r\n"));
    CHECK(contains(head, length, "Content-Type: application/x-dvzip\r\n"));
    CHECK(contains(head, length, "SenderPseudonym: psn-token\r\n"));
    CHECK(contains(head, length, "SenderPushToken: push-token\r\n"));
    CHECK(contains(head, length, "TransferID: 1BE2D7FB-3F6E-4ED3-AF50-0D778B3A674A\r\n"));
    CHECK(contains(head, length, "Transfer-Encoding: chunked\r\n"));
    CHECK(airdrop_sender_build_upload_head(head, sizeof(head), 0, "psn", "tok", "UUID") == 0);
}

static void test_ask_body_utf8(void)
{
    static const char utf8_name[] =
        "\xE6\xB5\x8B\xE8\xAF\x95\xE6\x96\x87\xE4\xBB\xB6\xF0\x9F\x93\x84.txt";
    uint8_t body[2048];
    const size_t length = airdrop_sender_build_ask_body(
        body, sizeof(body), utf8_name, "public.plain-text", 123, "ESP32 Bridge",
        "0123456789ab", "1BE2D7FB-3F6E-4ED3-AF50-0D778B3A674A");
    CHECK(length > 300 && length < sizeof(body));
    CHECK(memcmp(body, "bplist00", 8) == 0);
    CHECK(!contains(body, length, utf8_name));

    FILE *dump = fopen("sender_ask_body_utf8.bin", "wb");
    if (dump != NULL) {
        (void)fwrite(body, 1, length, dump);
        fclose(dump);
    }
}

static void test_framing_and_status(void)
{
    uint8_t output[128];
    const uint8_t data[] = "hello";
    size_t length = airdrop_sender_frame_chunk(output, sizeof(output), data, 5);
    CHECK(length == 10);
    CHECK(memcmp(output, "5\r\nhello\r\n", 10) == 0);
    length = airdrop_sender_append_final_chunk(output, sizeof(output));
    CHECK(length == 5 && memcmp(output, "0\r\n\r\n", 5) == 0);

    const uint8_t payload[] = {1, 2, 3, 4, 5};
    length = airdrop_sender_wrap_dvzip_stored(output, sizeof(output), payload, 5);
    CHECK(length == 9);
    CHECK(output[0] == 0x80 && output[1] == 0 && output[2] == 0 && output[3] == 5);
    CHECK(memcmp(output + 4, payload, 5) == 0);

    static const char ok[] = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
    CHECK(airdrop_sender_parse_http_status((const uint8_t *)ok, sizeof(ok) - 1) == 200);
    static const char declined[] = "HTTP/1.1 406 Not Acceptable\r\n\r\n";
    CHECK(airdrop_sender_parse_http_status((const uint8_t *)declined, sizeof(declined) - 1) == 406);
    static const char invalid[] = "not http";
    CHECK(airdrop_sender_parse_http_status((const uint8_t *)invalid, sizeof(invalid) - 1) == 0);
    CHECK(airdrop_sender_parse_http_status((const uint8_t *)ok, 8) == 0);
}

static void test_state_machine(void)
{
    airdrop_sender_state_t state = AIRDROP_SENDER_IDLE;
    state = airdrop_sender_advance(state, AIRDROP_SENDER_EVENT_PEER_FOUND);
    CHECK(state == AIRDROP_SENDER_PEER_SELECTED);
    state = airdrop_sender_advance(state, AIRDROP_SENDER_EVENT_TLS_READY);
    CHECK(state == AIRDROP_SENDER_TLS_CONNECTED);
    state = airdrop_sender_advance(state, AIRDROP_SENDER_EVENT_DISCOVER_200);
    CHECK(state == AIRDROP_SENDER_DISCOVER_SENT);
    state = airdrop_sender_advance(state, AIRDROP_SENDER_EVENT_ASK_SENT);
    CHECK(state == AIRDROP_SENDER_ASK_SENT);
    state = airdrop_sender_advance(state, AIRDROP_SENDER_EVENT_ASK_200);
    CHECK(state == AIRDROP_SENDER_ACCEPTED);
    state = airdrop_sender_advance(state, AIRDROP_SENDER_EVENT_ASK_ACCEPTED_BY_USER);
    CHECK(state == AIRDROP_SENDER_UPLOADING);
    state = airdrop_sender_advance(state, AIRDROP_SENDER_EVENT_UPLOAD_200);
    CHECK(state == AIRDROP_SENDER_COMPLETE);
    CHECK(airdrop_sender_advance(state, AIRDROP_SENDER_EVENT_ERROR) == AIRDROP_SENDER_COMPLETE);

    // Optional Discover: TLS -> Ask directly.
    state = AIRDROP_SENDER_TLS_CONNECTED;
    state = airdrop_sender_advance(state, AIRDROP_SENDER_EVENT_ASK_SENT);
    CHECK(state == AIRDROP_SENDER_ASK_SENT);
    CHECK(airdrop_sender_advance(state, AIRDROP_SENDER_EVENT_DECLINED) == AIRDROP_SENDER_FAILED);
    CHECK(airdrop_sender_advance(AIRDROP_SENDER_IDLE, AIRDROP_SENDER_EVENT_TLS_READY) ==
          AIRDROP_SENDER_IDLE);
    CHECK(strcmp(airdrop_sender_state_name(AIRDROP_SENDER_ACCEPTED), "accepted") == 0);
}

static void test_ask_response_parse(void)
{
    airdrop_sender_ask_response_t response;
    CHECK(airdrop_sender_parse_ask_response(fixture_ask_response,
                                            sizeof(fixture_ask_response), &response));
    CHECK(strcmp(response.receiver_computer_name, "iPhone") == 0);
    CHECK(strcmp(response.ids_session_id, "12345678-1234-1234-1234-123456789ABC") == 0);
    CHECK(strcmp(response.receiver_pseudonym, "pseudonym-value-123") == 0);
    CHECK(strcmp(response.receiver_push_token, "push-token-value-456") == 0);
    CHECK(response.has_receiver_pseudonym);
    CHECK(response.has_receiver_push_token);

    CHECK(!airdrop_sender_parse_ask_response(fixture_ask_response, 20, &response));
    uint8_t corrupt[sizeof(fixture_ask_response)];
    memcpy(corrupt, fixture_ask_response, sizeof(corrupt));
    corrupt[0] = 'x';
    CHECK(!airdrop_sender_parse_ask_response(corrupt, sizeof(corrupt), &response));
    CHECK(!airdrop_sender_parse_ask_response(NULL, 0, &response));
}

static void test_cpio_build(void)
{
    static const uint8_t payload[] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
    uint8_t cpio[512];
    const size_t length = airdrop_sender_build_single_file_cpio(cpio, sizeof(cpio), "hello.png",
                                                                payload, sizeof(payload));
    CHECK(length > 150);
    airdrop_upload_file_t files[AIRDROP_UPLOAD_MAX_FILES];
    size_t count = 0;
    CHECK(airdrop_cpio_extract(cpio, length, files, AIRDROP_UPLOAD_MAX_FILES, &count) ==
          AIRDROP_UPLOAD_OK);
    CHECK(count == 1);
    if (count == 1) {
        CHECK(strcmp(files[0].name, "hello.png") == 0);
        CHECK(files[0].size == sizeof(payload));
        CHECK(memcmp(files[0].data, payload, sizeof(payload)) == 0);
    }
    CHECK(airdrop_sender_build_single_file_cpio(cpio, 32, "hello.png", payload,
                                                sizeof(payload)) == 0);
}

int main(void)
{
    test_ids();
    test_file_name_sanitize();
    test_discover_body();
    test_ask_body();
    test_ask_body_utf8();
    test_heads();
    test_framing_and_status();
    test_state_machine();
    test_ask_response_parse();
    test_cpio_build();
    if (failures != 0) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("airdrop_sender: all checks passed\n");
    return 0;
}
