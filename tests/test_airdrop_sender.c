#include "airdrop_sender.h"
#include "airdrop_bplist.h"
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
    CHECK(airdrop_sender_build_discover_body(body, 41) == 0);
    CHECK(airdrop_sender_build_discover_body(NULL, sizeof(body)) == 0);
    FILE *dump = fopen("sender_discover_body.bin", "wb");
    CHECK(dump != NULL);
    if (dump != NULL) {
        CHECK(fwrite(body, 1, length, dump) == length);
        fclose(dump);
    }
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

static bool dump_file(const char *name, const uint8_t *data, size_t length)
{
    FILE *dump = fopen(name, "wb");
    if (dump == NULL) {
        return false;
    }
    const bool ok = fwrite(data, 1, length, dump) == length;
    fclose(dump);
    return ok;
}

static void test_ask_body_boundaries(void)
{
    static uint8_t body[4096];
    static const char sender_id[] = "0123456789ab";
    static const char transfer_id[] = "1BE2D7FB-3F6E-4ED3-AF50-0D778B3A674A";

    char name13[14];
    memset(name13, 'a', 13);
    name13[13] = '\0';
    char name255[256];
    memset(name255, 'b', 255);
    name255[255] = '\0';
    char utf16_15[64];
    size_t position = 0;
    for (unsigned i = 0; i < 11; ++i) {
        memcpy(utf16_15 + position, "\xE4\xB8\xAD", 3);
        position += 3;
    }
    memcpy(utf16_15 + position, ".txt", 5);
    char utf16_emoji[64];
    position = 0;
    for (unsigned i = 0; i < 8; ++i) {
        memcpy(utf16_emoji + position, "\xF0\x9F\x93\x84", 4);
        position += 4;
    }
    memcpy(utf16_emoji + position, ".txt", 5);
    char long_sender[261];
    memset(long_sender, 'S', 260);
    long_sender[260] = '\0';

    const struct {
        const char *dump_name;
        const char *file_name;
        const char *file_type;
        uint64_t file_size;
        const char *sender_name;
    } cases[] = {
        {"sender_ask_body_boundary13.bin", name13, "public.jpeg", 255, "s3bridge"},
        {"sender_ask_body_boundary255.bin", name255, "public.data", 65536, "ESP32 Bridge"},
        {"sender_ask_body_utf16_15.bin", utf16_15, "public.plain-text", 256, "ESP32 Bridge"},
        {"sender_ask_body_utf16_emoji.bin", utf16_emoji, "public.plain-text", 0, "ESP32 Bridge"},
        {"sender_ask_body_uint64.bin", "big.bin", "public.data", UINT64_C(4294967296), long_sender},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const size_t length = airdrop_sender_build_ask_body(
            body, sizeof(body), cases[i].file_name, cases[i].file_type, cases[i].file_size,
            cases[i].sender_name, sender_id, transfer_id);
        CHECK(length > 0 && length < sizeof(body));
        if (length != 0) {
            CHECK(dump_file(cases[i].dump_name, body, length));
        }
    }

    // The builder must succeed at the exact capacity and fail one byte short.
    const size_t full_length = airdrop_sender_build_ask_body(
        body, sizeof(body), name255, "public.data", 65536, "ESP32 Bridge", sender_id, transfer_id);
    CHECK(full_length > 0);
    static uint8_t exact[4096];
    CHECK(airdrop_sender_build_ask_body(exact, full_length, name255, "public.data", 65536,
                                        "ESP32 Bridge", sender_id, transfer_id) == full_length);
    CHECK(memcmp(exact, body, full_length) == 0);
    CHECK(airdrop_sender_build_ask_body(exact, full_length - 1, name255, "public.data", 65536,
                                        "ESP32 Bridge", sender_id, transfer_id) == 0);
    CHECK(airdrop_sender_build_ask_body(exact, 0, name255, "public.data", 65536,
                                        "ESP32 Bridge", sender_id, transfer_id) == 0);
    CHECK(airdrop_sender_build_ask_body(NULL, full_length, name255, "public.data", 65536,
                                        "ESP32 Bridge", sender_id, transfer_id) == 0);
    char too_long[300];
    memset(too_long, 'x', 299);
    too_long[299] = '\0';
    CHECK(airdrop_sender_build_ask_body(body, sizeof(body), too_long, "public.data", 1,
                                        "ESP32 Bridge", sender_id, transfer_id) == 0);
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

static void test_ask_response_utf16_strings(void)
{
    static const char computer_name[] = "\xE6\xB5\x8B\xE8\xAF\x95\xF0\x9F\x93\x84";
    static const char session_id[] = "\xE4\xBC\x9A\xE8\xAF\x9D-123";
    static const char pseudonym[] = "\xE5\x81\x87\xE5\x90\x8D\xE7\xA7\xB0-\xF0\x9F\x94\x91";
    static const char push_token[] = "\xE6\x8E\xA8\xE9\x80\x81-token-\xE4\xB8\xAD";
    static uint8_t plist[2048];
    airdrop_bplist_writer_t writer;
    airdrop_bplist_writer_init(&writer, plist, sizeof(plist));
    const airdrop_bplist_ref_t k_name =
        airdrop_bplist_writer_add_string(&writer, "ReceiverComputerName");
    const airdrop_bplist_ref_t v_name =
        airdrop_bplist_writer_add_string(&writer, computer_name);
    const airdrop_bplist_ref_t k_session =
        airdrop_bplist_writer_add_string(&writer, "IDSSessionID");
    const airdrop_bplist_ref_t v_session =
        airdrop_bplist_writer_add_string(&writer, session_id);
    const airdrop_bplist_ref_t k_pseudonym =
        airdrop_bplist_writer_add_string(&writer, "ReceiverPseudonym");
    const airdrop_bplist_ref_t v_pseudonym =
        airdrop_bplist_writer_add_string(&writer, pseudonym);
    const airdrop_bplist_ref_t k_token =
        airdrop_bplist_writer_add_string(&writer, "ReceiverPushToken");
    const airdrop_bplist_ref_t v_token =
        airdrop_bplist_writer_add_string(&writer, push_token);
    const airdrop_bplist_ref_t keys[4] = {k_name, k_session, k_pseudonym, k_token};
    const airdrop_bplist_ref_t values[4] = {v_name, v_session, v_pseudonym, v_token};
    const airdrop_bplist_ref_t root =
        airdrop_bplist_writer_add_dict(&writer, keys, values, 4);
    const size_t length = airdrop_bplist_writer_finish(&writer, root);
    CHECK(length > 100 && length < sizeof(plist));
    airdrop_sender_ask_response_t response;
    CHECK(airdrop_sender_parse_ask_response(plist, length, &response));
    CHECK(strcmp(response.receiver_computer_name, computer_name) == 0);
    CHECK(strcmp(response.ids_session_id, session_id) == 0);
    CHECK(strcmp(response.receiver_pseudonym, pseudonym) == 0);
    CHECK(strcmp(response.receiver_push_token, push_token) == 0);
    CHECK(response.has_receiver_pseudonym && response.has_receiver_push_token);
    // Truncated UTF-16 payload is still rejected.
    CHECK(!airdrop_sender_parse_ask_response(plist, length - 1, &response));
}

static uint64_t read_be64_local(const uint8_t *data)
{
    uint64_t value = 0;
    for (size_t i = 0; i < 8; ++i) {
        value = (value << 8) | data[i];
    }
    return value;
}

static size_t find_bytes(const uint8_t *data, size_t length, const char *needle)
{
    const size_t needle_length = strlen(needle);
    if (needle_length == 0 || needle_length > length) {
        return SIZE_MAX;
    }
    for (size_t i = 0; i + needle_length <= length; ++i) {
        if (memcmp(data + i, needle, needle_length) == 0) {
            return i;
        }
    }
    return SIZE_MAX;
}

static void expect_parse_failed(const uint8_t *data, size_t length)
{
    airdrop_sender_ask_response_t response;
    memset(&response, 0, sizeof(response));
    if (airdrop_sender_parse_ask_response(data, length, &response)) {
        printf("FAIL expected malformed plist rejection at length=%u\n", (unsigned)length);
        ++failures;
    }
}

static void test_ask_response_malformed(void)
{
    const uint8_t *base = fixture_ask_response;
    const size_t length = sizeof(fixture_ask_response);
    uint8_t mutated[sizeof(fixture_ask_response)];
    airdrop_sender_ask_response_t response;

    // Layout of the Python-generated fixture: one root dict with six key/value
    // references, 13 objects, one-byte offsets and one-byte references.
    CHECK(length == 262);
    const uint8_t *trailer = base + length - 32;
    CHECK(trailer[6] == 1 && trailer[7] == 1);
    const size_t object_count = (size_t)read_be64_local(trailer + 8);
    const size_t top_object = (size_t)read_be64_local(trailer + 16);
    const size_t offset_table = (size_t)read_be64_local(trailer + 24);
    CHECK(object_count == 13 && top_object == 0 && offset_table == 217);
    const size_t root_offset = base[offset_table + top_object];
    CHECK(root_offset == 8 && base[root_offset] == 0xd6);

    CHECK(!airdrop_sender_parse_ask_response(NULL, 0, &response));
    CHECK(!airdrop_sender_parse_ask_response(base, length, NULL));
    for (size_t cut = 0; cut < length; ++cut) {
        expect_parse_failed(base, cut);
    }

    // Bad offset/reference sizes and trailer counts.
    memcpy(mutated, base, length);
    mutated[length - 32 + 6] = 0;
    expect_parse_failed(mutated, length);
    memcpy(mutated, base, length);
    mutated[length - 32 + 6] = 9;
    expect_parse_failed(mutated, length);
    memcpy(mutated, base, length);
    mutated[length - 32 + 7] = 0;
    expect_parse_failed(mutated, length);
    memcpy(mutated, base, length);
    mutated[length - 32 + 7] = 9;
    expect_parse_failed(mutated, length);
    memcpy(mutated, base, length);
    memset(mutated + length - 32 + 8, 0, 8);
    expect_parse_failed(mutated, length);
    memcpy(mutated, base, length);
    memset(mutated + length - 32 + 8, 0, 8);
    mutated[length - 32 + 14] = 0x10;
    mutated[length - 32 + 15] = 0x01;
    expect_parse_failed(mutated, length);
    memcpy(mutated, base, length);
    memset(mutated + length - 32 + 16, 0, 8);
    mutated[length - 32 + 23] = (uint8_t)object_count;
    expect_parse_failed(mutated, length);
    memcpy(mutated, base, length);
    memset(mutated + length - 32 + 24, 0, 8);
    mutated[length - 32 + 31] = 7;
    expect_parse_failed(mutated, length);
    memcpy(mutated, base, length);
    memset(mutated + length - 32 + 24, 0, 8);
    mutated[length - 32 + 31] = (uint8_t)(offset_table + 1);
    expect_parse_failed(mutated, length);

    // Root offset out of bounds, wrong root type, and invalid dict count/length.
    memcpy(mutated, base, length);
    mutated[offset_table + top_object] = (uint8_t)offset_table;
    expect_parse_failed(mutated, length);
    memcpy(mutated, base, length);
    mutated[root_offset] = 0x50;
    expect_parse_failed(mutated, length);
    memcpy(mutated, base, length);
    mutated[root_offset] = 0xdf;
    expect_parse_failed(mutated, length);
    memcpy(mutated, base, length);
    mutated[root_offset] = 0xd9;
    expect_parse_failed(mutated, length);

    // Out-of-range dict key/value references and a non-string key object are
    // malformed, not unknown keys.
    memcpy(mutated, base, length);
    mutated[root_offset + 1] = (uint8_t)object_count;
    expect_parse_failed(mutated, length);
    memcpy(mutated, base, length);
    mutated[root_offset + 1 + 6] = (uint8_t)object_count;
    expect_parse_failed(mutated, length);
    memcpy(mutated, base, length);
    mutated[root_offset + 1] = 8; // Numeric integer object, not a string key.
    expect_parse_failed(mutated, length);

    // A valid non-string value for a known key is ignored per the API contract.
    memcpy(mutated, base, length);
    mutated[root_offset + 1 + 6 + 2] = 8; // ReceiverComputerName -> Numeric object.
    memset(&response, 0, sizeof(response));
    CHECK(airdrop_sender_parse_ask_response(mutated, length, &response));
    CHECK(response.receiver_computer_name[0] == '\0');
    CHECK(strcmp(response.receiver_pseudonym, "pseudonym-value-123") == 0);
    CHECK(response.has_receiver_pseudonym && response.has_receiver_push_token);

    // Missing optional-required string fields keep parse success but clear flags.
    memcpy(mutated, base, length);
    size_t key_position = find_bytes(mutated, length, "ReceiverPseudonym");
    CHECK(key_position != SIZE_MAX);
    if (key_position != SIZE_MAX) {
        mutated[key_position + 8] = 'X';
    }
    key_position = find_bytes(mutated, length, "ReceiverPushToken");
    CHECK(key_position != SIZE_MAX);
    if (key_position != SIZE_MAX) {
        mutated[key_position + 8] = 'X';
    }
    memset(&response, 0, sizeof(response));
    CHECK(airdrop_sender_parse_ask_response(mutated, length, &response));
    CHECK(strcmp(response.receiver_computer_name, "iPhone") == 0);
    CHECK(!response.has_receiver_pseudonym && !response.has_receiver_push_token);

    // An empty value string is present but does not satisfy the non-empty flag.
    memcpy(mutated, base, length);
    size_t name_position = find_bytes(mutated, length, "iPhone");
    CHECK(name_position != SIZE_MAX && mutated[name_position - 1] == 0x56);
    if (name_position != SIZE_MAX) {
        mutated[name_position - 1] = 0x50;
    }
    memset(&response, 0, sizeof(response));
    CHECK(airdrop_sender_parse_ask_response(mutated, length, &response));
    CHECK(response.receiver_computer_name[0] == '\0');
    CHECK(response.has_receiver_pseudonym && response.has_receiver_push_token);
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
    test_ask_body_boundaries();
    test_heads();
    test_framing_and_status();
    test_state_machine();
    test_ask_response_parse();
    test_ask_response_utf16_strings();
    test_ask_response_malformed();
    test_cpio_build();
    if (failures != 0) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("airdrop_sender: all checks passed\n");
    return 0;
}
