#include "airdrop_sender.h"

#include "airdrop_bplist.h"

#include <stdio.h>
#include <string.h>

static bool utf8_decode_one(const uint8_t *input, size_t available, uint32_t *codepoint,
                            size_t *consumed)
{
    if (input == NULL || available == 0 || codepoint == NULL || consumed == NULL) {
        return false;
    }
    const uint8_t first = input[0];
    if (first < 0x80U) {
        *codepoint = first;
        *consumed = 1;
        return true;
    }
    if (first >= 0xC2U && first <= 0xDFU) {
        if (available < 2 || (input[1] & 0xC0U) != 0x80U) {
            return false;
        }
        *codepoint = ((uint32_t)(first & 0x1FU) << 6) | (uint32_t)(input[1] & 0x3FU);
        *consumed = 2;
        return true;
    }
    if (first >= 0xE0U && first <= 0xEFU) {
        if (available < 3 || (input[1] & 0xC0U) != 0x80U || (input[2] & 0xC0U) != 0x80U ||
            (first == 0xE0U && input[1] < 0xA0U) || (first == 0xEDU && input[1] >= 0xA0U)) {
            return false;
        }
        *codepoint = ((uint32_t)(first & 0x0FU) << 12) |
                     ((uint32_t)(input[1] & 0x3FU) << 6) | (uint32_t)(input[2] & 0x3FU);
        *consumed = 3;
        return true;
    }
    if (first >= 0xF0U && first <= 0xF4U) {
        if (available < 4 || (input[1] & 0xC0U) != 0x80U ||
            (input[2] & 0xC0U) != 0x80U || (input[3] & 0xC0U) != 0x80U ||
            (first == 0xF0U && input[1] < 0x90U) || (first == 0xF4U && input[1] >= 0x90U)) {
            return false;
        }
        *codepoint = ((uint32_t)(first & 0x07U) << 18) |
                     ((uint32_t)(input[1] & 0x3FU) << 12) |
                     ((uint32_t)(input[2] & 0x3FU) << 6) | (uint32_t)(input[3] & 0x3FU);
        *consumed = 4;
        return true;
    }
    return false;
}

static bool ascii_name_char_allowed(uint32_t value)
{
    return (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z') ||
           (value >= '0' && value <= '9') || value == '.' || value == '-' || value == '_' ||
           value == ' ';
}

void airdrop_sender_sanitize_file_name(const char *input, char *output, size_t capacity)
{
    if (output == NULL || capacity == 0) {
        return;
    }
    const uint8_t *bytes = (const uint8_t *)(input != NULL ? input : "");
    const size_t input_length = strlen((const char *)bytes);
    size_t length = 0;
    size_t position = 0;
    while (position < input_length) {
        uint32_t codepoint = 0;
        size_t consumed = 0;
        if (!utf8_decode_one(bytes + position, input_length - position, &codepoint, &consumed)) {
            // Invalid byte: replace one byte at a time so subsequent valid
            // UTF-8 sequences in the same input still survive.
            consumed = 1;
            if (length + 1 >= capacity) {
                break;
            }
            output[length++] = '_';
            position += consumed;
            continue;
        }
        if (codepoint < 0x20U || (codepoint >= 0x7FU && codepoint <= 0x9FU)) {
            if (length + 1 >= capacity) {
                break;
            }
            output[length++] = '_';
        } else if (codepoint < 0x80U) {
            if (length + 1 >= capacity) {
                break;
            }
            output[length++] = ascii_name_char_allowed(codepoint) ? (char)codepoint : '_';
        } else {
            if (length + consumed >= capacity) {
                break;
            }
            memcpy(output + length, bytes + position, consumed);
            length += consumed;
        }
        position += consumed;
    }
    while (length > 0 && output[length - 1] == '.') {
        --length;
    }
    if (length == 0) {
        static const char fallback[] = "airdrop-file.bin";
        for (size_t i = 0; fallback[i] != '\0' && length + 1 < capacity; ++i) {
            output[length++] = fallback[i];
        }
    }
    output[length] = '\0';
}

void airdrop_sender_format_transfer_id(char output[37], const uint8_t random_bytes[16])
{
    uint8_t uuid[16];
    memcpy(uuid, random_bytes, sizeof(uuid));
    uuid[6] = (uint8_t)((uuid[6] & 0x0fU) | 0x40U);
    uuid[8] = (uint8_t)((uuid[8] & 0x3fU) | 0x80U);
    (void)snprintf(output, 37, "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-"
                                "%02X%02X%02X%02X%02X%02X",
                   uuid[0], uuid[1], uuid[2], uuid[3], uuid[4], uuid[5], uuid[6], uuid[7],
                   uuid[8], uuid[9], uuid[10], uuid[11], uuid[12], uuid[13], uuid[14],
                   uuid[15]);
}

void airdrop_sender_format_sender_id(char output[13], const uint8_t random_bytes[6])
{
    (void)snprintf(output, 13, "%02x%02x%02x%02x%02x%02x", random_bytes[0], random_bytes[1],
                   random_bytes[2], random_bytes[3], random_bytes[4], random_bytes[5]);
}

size_t airdrop_sender_build_discover_body(uint8_t *output, size_t capacity)
{
    static const uint8_t empty_plist[] = {
        0x62, 0x70, 0x6c, 0x69, 0x73, 0x74, 0x30, 0x30, 0xd0, 0x08, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09,
    };
    if (!output || capacity < sizeof(empty_plist)) {
        return 0;
    }
    memcpy(output, empty_plist, sizeof(empty_plist));
    return sizeof(empty_plist);
}

size_t airdrop_sender_build_ask_body(uint8_t *output, size_t capacity,
                                     const char *file_name, const char *file_type,
                                     uint64_t file_size, const char *sender_computer_name,
                                     const char *sender_id, const char *transfer_id)
{
    if (!output || !file_name || !file_type || !sender_computer_name || !sender_id ||
        !transfer_id || file_name[0] == '\0' || file_type[0] == '\0' ||
        sender_computer_name[0] == '\0' || sender_id[0] == '\0' || transfer_id[0] == '\0') {
        return 0;
    }
    char bom_path[3U + AIRDROP_SENDER_FILE_NAME_BYTES];
    const int bom_length = snprintf(bom_path, sizeof(bom_path), "./%s", file_name);
    if (bom_length <= 0 || (size_t)bom_length >= sizeof(bom_path)) {
        return 0;
    }
    airdrop_bplist_writer_t w;
    airdrop_bplist_writer_init(&w, output, capacity);

    const airdrop_bplist_ref_t key_bundle = airdrop_bplist_writer_add_string(&w, "BundleID");
    const airdrop_bplist_ref_t val_bundle =
        airdrop_bplist_writer_add_string(&w, "com.apple.finder");
    const airdrop_bplist_ref_t key_convert =
        airdrop_bplist_writer_add_string(&w, "ConvertMediaFormats");
    const airdrop_bplist_ref_t val_false = airdrop_bplist_writer_add_bool(&w, false);
    const airdrop_bplist_ref_t key_files = airdrop_bplist_writer_add_string(&w, "Files");
    const airdrop_bplist_ref_t key_bom_path =
        airdrop_bplist_writer_add_string(&w, "FileBomPath");
    const airdrop_bplist_ref_t key_is_dir =
        airdrop_bplist_writer_add_string(&w, "FileIsDirectory");
    const airdrop_bplist_ref_t key_name = airdrop_bplist_writer_add_string(&w, "FileName");
    const airdrop_bplist_ref_t key_size = airdrop_bplist_writer_add_string(&w, "FileSize");
    const airdrop_bplist_ref_t key_type = airdrop_bplist_writer_add_string(&w, "FileType");
    const airdrop_bplist_ref_t key_sender_name =
        airdrop_bplist_writer_add_string(&w, "SenderComputerName");
    const airdrop_bplist_ref_t key_sender_id =
        airdrop_bplist_writer_add_string(&w, "SenderID");
    const airdrop_bplist_ref_t key_sender_model =
        airdrop_bplist_writer_add_string(&w, "SenderModelName");
    const airdrop_bplist_ref_t key_transfer_id =
        airdrop_bplist_writer_add_string(&w, "TransferID");
    const airdrop_bplist_ref_t key_transfer_type =
        airdrop_bplist_writer_add_string(&w, "TransferType");
    const airdrop_bplist_ref_t key_id = airdrop_bplist_writer_add_string(&w, "id");
    const airdrop_bplist_ref_t key_files_inner =
        airdrop_bplist_writer_add_string(&w, "files");

    const airdrop_bplist_ref_t val_bom_path =
        airdrop_bplist_writer_add_string(&w, bom_path);
    const airdrop_bplist_ref_t val_name = airdrop_bplist_writer_add_string(&w, file_name);
    const airdrop_bplist_ref_t val_size = airdrop_bplist_writer_add_uint(&w, file_size);
    const airdrop_bplist_ref_t val_type = airdrop_bplist_writer_add_string(&w, file_type);
    const airdrop_bplist_ref_t val_sender_name =
        airdrop_bplist_writer_add_string(&w, sender_computer_name);
    const airdrop_bplist_ref_t val_sender_id =
        airdrop_bplist_writer_add_string(&w, sender_id);
    const airdrop_bplist_ref_t val_sender_model =
        airdrop_bplist_writer_add_string(&w, "ESP32-S3");
    const airdrop_bplist_ref_t val_transfer_uuid =
        airdrop_bplist_writer_add_string(&w, transfer_id);
    const airdrop_bplist_ref_t val_empty_dict =
        airdrop_bplist_writer_add_dict(&w, NULL, NULL, 0);

    const airdrop_bplist_ref_t file_keys[6] = {
        key_convert, key_bom_path, key_is_dir, key_name, key_size, key_type};
    const airdrop_bplist_ref_t file_vals[6] = {
        val_false, val_bom_path, val_false, val_name, val_size, val_type};
    const airdrop_bplist_ref_t file_dict =
        airdrop_bplist_writer_add_dict(&w, file_keys, file_vals, 6);
    const airdrop_bplist_ref_t files_array =
        airdrop_bplist_writer_add_array(&w, &file_dict, 1);
    const airdrop_bplist_ref_t transfer_id_dict =
        airdrop_bplist_writer_add_dict(&w, &key_id, &val_transfer_uuid, 1);
    const airdrop_bplist_ref_t transfer_type_dict =
        airdrop_bplist_writer_add_dict(&w, &key_files_inner, &val_empty_dict, 1);

    const airdrop_bplist_ref_t root_keys[8] = {
        key_bundle, key_convert, key_files, key_sender_name,
        key_sender_id, key_sender_model, key_transfer_id,
        key_transfer_type};
    const airdrop_bplist_ref_t root_vals[8] = {
        val_bundle, val_false, files_array, val_sender_name,
        val_sender_id, val_sender_model, transfer_id_dict,
        transfer_type_dict};
    const airdrop_bplist_ref_t root =
        airdrop_bplist_writer_add_dict(&w, root_keys, root_vals, 8);
    return airdrop_bplist_writer_finish(&w, root);
}

size_t airdrop_sender_build_discover_head(uint8_t *output, size_t capacity,
                                          const char *host, uint16_t port, size_t body_bytes)
{
    if (!output || !host || host[0] == '\0' || port == 0) {
        return 0;
    }
    const int length = snprintf((char *)output, capacity,
                                "POST /Discover HTTP/1.1\r\n"
                                "Host: %s:%u\r\n"
                                "Content-Type: application/x-apple-plist\r\n"
                                "Content-Length: %u\r\n"
                                "Connection: keep-alive\r\n"
                                "Accept: */*\r\n"
                                "User-Agent: AirDrop/1.0\r\n"
                                "Accept-Language: en-us\r\n"
                                "Accept-Encoding: br, gzip, deflate\r\n\r\n",
                                host, (unsigned)port, (unsigned)body_bytes);
    if (length <= 0 || (size_t)length >= capacity) {
        return 0;
    }
    return (size_t)length;
}

size_t airdrop_sender_build_ask_head(uint8_t *output, size_t capacity,
                                     const char *host, uint16_t port, size_t body_bytes)
{
    if (!output || !host || host[0] == '\0' || port == 0) {
        return 0;
    }
    const int length = snprintf((char *)output, capacity,
                                "POST /Ask HTTP/1.1\r\n"
                                "Host: %s:%u\r\n"
                                "Content-Type: application/octet-stream\r\n"
                                "Connection: keep-alive\r\n"
                                "Accept: */*\r\n"
                                "User-Agent: AirDrop/1.0\r\n"
                                "Accept-Language: en-us\r\n"
                                "Accept-Encoding: br, gzip, deflate\r\n"
                                "Content-Length: %u\r\n\r\n",
                                host, (unsigned)port, (unsigned)body_bytes);
    if (length <= 0 || (size_t)length >= capacity) {
        return 0;
    }
    return (size_t)length;
}

size_t airdrop_sender_build_upload_head(uint8_t *output, size_t capacity,
                                        size_t total_bytes, const char *sender_pseudonym,
                                        const char *sender_push_token, const char *transfer_id)
{
    if (!output || total_bytes == 0 || !sender_pseudonym || sender_pseudonym[0] == '\0' ||
        !sender_push_token || sender_push_token[0] == '\0' || !transfer_id ||
        transfer_id[0] == '\0') {
        return 0;
    }
    const int length = snprintf((char *)output, capacity,
                                "POST /Upload HTTP/1.1\r\n"
                                "User-Agent: AirDrop/1.0\r\n"
                                "TotalBytes: %u\r\n"
                                "Content-Type: application/x-dvzip\r\n"
                                "SenderPseudonym: %s\r\n"
                                "SenderPushToken: %s\r\n"
                                "TransferID: %s\r\n"
                                "Connection: keep-alive\r\n"
                                "Transfer-Encoding: chunked\r\n\r\n",
                                (unsigned)total_bytes, sender_pseudonym, sender_push_token,
                                transfer_id);
    if (length <= 0 || (size_t)length >= capacity) {
        return 0;
    }
    return (size_t)length;
}

size_t airdrop_sender_frame_chunk(uint8_t *output, size_t capacity,
                                  const uint8_t *data, size_t data_bytes)
{
    if (!output || !data || data_bytes == 0) {
        return 0;
    }
    char prefix[24];
    static const char hex_digits[] = "0123456789abcdef";
    size_t prefix_length = 0;
    size_t remaining = data_bytes;
    char reversed[16];
    size_t digit_count = 0;
    do {
        reversed[digit_count++] = hex_digits[remaining & 0x0fU];
        remaining >>= 4;
    } while (remaining != 0);
    while (digit_count > 0) {
        prefix[prefix_length++] = reversed[--digit_count];
    }
    prefix[prefix_length++] = '\r';
    prefix[prefix_length++] = '\n';
    const size_t total = (size_t)prefix_length + data_bytes + 2;
    if (total > capacity) {
        return 0;
    }
    memcpy(output, prefix, (size_t)prefix_length);
    memcpy(output + prefix_length, data, data_bytes);
    output[prefix_length + data_bytes] = '\r';
    output[prefix_length + data_bytes + 1] = '\n';
    return total;
}

size_t airdrop_sender_append_final_chunk(uint8_t *output, size_t capacity)
{
    static const uint8_t final_chunk[] = "0\r\n\r\n";
    if (!output || capacity < sizeof(final_chunk) - 1) {
        return 0;
    }
    memcpy(output, final_chunk, sizeof(final_chunk) - 1);
    return sizeof(final_chunk) - 1;
}

size_t airdrop_sender_wrap_dvzip_stored(uint8_t *output, size_t capacity,
                                        const uint8_t *payload, size_t payload_bytes)
{
    if (!output || !payload || payload_bytes == 0 || payload_bytes > UINT32_C(0x7fffffff) ||
        capacity < 4 + payload_bytes) {
        return 0;
    }
    const uint32_t header = UINT32_C(0x80000000) | (uint32_t)payload_bytes;
    output[0] = (uint8_t)(header >> 24);
    output[1] = (uint8_t)(header >> 16);
    output[2] = (uint8_t)(header >> 8);
    output[3] = (uint8_t)header;
    memcpy(output + 4, payload, payload_bytes);
    return 4 + payload_bytes;
}

size_t airdrop_sender_build_cpio_header(uint8_t *output, size_t capacity, const char *name,
                                        unsigned mode, size_t data_bytes, unsigned inode)
{
    if (!output || !name || name[0] == '\0') {
        return 0;
    }
    const size_t name_length = strlen(name);
    const size_t namesize = name_length + 1;
    char header[80];
    const int header_length = snprintf(header, sizeof(header),
                                       "070707000000%06o%06o000000000000000001000000"
                                       "00000000000%06o%011o",
                                       inode & 0777777U, mode & 0777777U,
                                       (unsigned)namesize, (unsigned)data_bytes);
    if (header_length != 76) {
        return 0;
    }
    if (name_length > 0777777U) {
        return 0;
    }
#if SIZE_MAX > 0xffffffffU
    if (data_bytes > 077777777777U) {
        return 0;
    }
#endif
    const size_t total = 76U + namesize;
    if (total > capacity) {
        return 0;
    }
    memcpy(output, header, 76);
    memcpy(output + 76, name, name_length);
    output[76 + name_length] = '\0';
    return total;
}

static size_t append_odc_entry(uint8_t *output, size_t capacity, size_t position,
                               const char *name, unsigned mode, const uint8_t *data,
                               size_t data_bytes, unsigned inode)
{
    const size_t header_length =
        airdrop_sender_build_cpio_header(output + position, capacity - position, name, mode,
                                         data_bytes, inode);
    if (header_length == 0) {
        return 0;
    }
    position += header_length;
    if (data_bytes != 0) {
        if (data_bytes > capacity - position) {
            return 0;
        }
        memcpy(output + position, data, data_bytes);
        position += data_bytes;
    }
    return position;
}

size_t airdrop_sender_build_single_file_cpio(uint8_t *output, size_t capacity,
                                             const char *file_name, const uint8_t *data,
                                             size_t data_bytes)
{
    if (!output || !file_name || file_name[0] == '\0' || (data_bytes != 0 && !data)) {
        return 0;
    }
    size_t position = append_odc_entry(output, capacity, 0, ".", 0040755U, NULL, 0, 1);
    if (position == 0) {
        return 0;
    }
    position = append_odc_entry(output, capacity, position, file_name, 0100644U, data,
                                data_bytes, 2);
    if (position == 0) {
        return 0;
    }
    return append_odc_entry(output, capacity, position, "TRAILER!!!", 0, NULL, 0, 0);
}

unsigned airdrop_sender_parse_http_status(const uint8_t *response, size_t length)
{
    if (!response || length < 12 || memcmp(response, "HTTP/", 5) != 0) {
        return 0;
    }
    size_t position = 5;
    while (position < length && response[position] != ' ') {
        ++position;
    }
    while (position < length && response[position] == ' ') {
        ++position;
    }
    if (position + 3 > length || response[position] < '1' || response[position] > '5' ||
        response[position + 1] < '0' || response[position + 1] > '9' ||
        response[position + 2] < '0' || response[position + 2] > '9') {
        return 0;
    }
    return (unsigned)(response[position] - '0') * 100U +
           (unsigned)(response[position + 1] - '0') * 10U +
           (unsigned)(response[position + 2] - '0');
}

bool airdrop_sender_parse_ask_response(const uint8_t *plist, size_t length,
                                       airdrop_sender_ask_response_t *out)
{
    if (plist == NULL || out == NULL) {
        return false;
    }
    airdrop_bplist_view_t view;
    if (!airdrop_bplist_parse(plist, length, &view)) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    airdrop_bplist_ref_t root = AIRDROP_BPLIST_INVALID_REF;
    if (!airdrop_bplist_root_ref(&view, &root)) {
        return false;
    }
    uint32_t count = 0;
    if (!airdrop_bplist_get_dict(&view, root, &count) || count > 64U) {
        return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        airdrop_bplist_ref_t key_ref = AIRDROP_BPLIST_INVALID_REF;
        airdrop_bplist_ref_t value_ref = AIRDROP_BPLIST_INVALID_REF;
        if (!airdrop_bplist_get_dict_item(&view, root, i, &key_ref, &value_ref)) {
            return false;
        }
        char key[32] = "";
        size_t key_length = 0;
        if (!airdrop_bplist_get_string(&view, key_ref, key, sizeof(key), &key_length)) {
            return false;
        }
        char *target = NULL;
        size_t target_capacity = 0;
        if (strcmp(key, "ReceiverComputerName") == 0) {
            target = out->receiver_computer_name;
            target_capacity = sizeof(out->receiver_computer_name);
        } else if (strcmp(key, "IDSSessionID") == 0) {
            target = out->ids_session_id;
            target_capacity = sizeof(out->ids_session_id);
        } else if (strcmp(key, "ReceiverPseudonym") == 0) {
            target = out->receiver_pseudonym;
            target_capacity = sizeof(out->receiver_pseudonym);
        } else if (strcmp(key, "ReceiverPushToken") == 0) {
            target = out->receiver_push_token;
            target_capacity = sizeof(out->receiver_push_token);
        }
        if (target == NULL) {
            continue;
        }
        size_t value_length = 0;
        if (!airdrop_bplist_get_string(&view, value_ref, target, target_capacity,
                                       &value_length)) {
            target[0] = '\0';
            continue;
        }
        if (target == out->receiver_pseudonym && target[0] != '\0') {
            out->has_receiver_pseudonym = true;
        }
        if (target == out->receiver_push_token && target[0] != '\0') {
            out->has_receiver_push_token = true;
        }
    }
    return true;
}

airdrop_sender_state_t airdrop_sender_advance(airdrop_sender_state_t state,
                                              airdrop_sender_event_t event)
{
    if (event == AIRDROP_SENDER_EVENT_ERROR) {
        return state == AIRDROP_SENDER_COMPLETE ? state : AIRDROP_SENDER_FAILED;
    }
    if (event == AIRDROP_SENDER_EVENT_DECLINED) {
        return state == AIRDROP_SENDER_COMPLETE ? state : AIRDROP_SENDER_FAILED;
    }
    switch (state) {
    case AIRDROP_SENDER_IDLE:
        return event == AIRDROP_SENDER_EVENT_PEER_FOUND ? AIRDROP_SENDER_PEER_SELECTED : state;
    case AIRDROP_SENDER_PEER_SELECTED:
        return event == AIRDROP_SENDER_EVENT_TLS_READY ? AIRDROP_SENDER_TLS_CONNECTED : state;
    case AIRDROP_SENDER_TLS_CONNECTED:
        if (event == AIRDROP_SENDER_EVENT_DISCOVER_200) {
            return AIRDROP_SENDER_DISCOVER_SENT;
        }
        return event == AIRDROP_SENDER_EVENT_ASK_SENT ? AIRDROP_SENDER_ASK_SENT : state;
    case AIRDROP_SENDER_DISCOVER_SENT:
        return event == AIRDROP_SENDER_EVENT_ASK_SENT ? AIRDROP_SENDER_ASK_SENT : state;
    case AIRDROP_SENDER_ASK_SENT:
        return event == AIRDROP_SENDER_EVENT_ASK_200 ? AIRDROP_SENDER_ACCEPTED : state;
    case AIRDROP_SENDER_ACCEPTED:
        if (event == AIRDROP_SENDER_EVENT_ASK_ACCEPTED_BY_USER) {
            return AIRDROP_SENDER_UPLOADING;
        }
        return event == AIRDROP_SENDER_EVENT_UPLOAD_200 ? AIRDROP_SENDER_COMPLETE : state;
    case AIRDROP_SENDER_UPLOADING:
        return event == AIRDROP_SENDER_EVENT_UPLOAD_200 ? AIRDROP_SENDER_COMPLETE : state;
    default:
        return state;
    }
}

const char *airdrop_sender_state_name(airdrop_sender_state_t state)
{
    switch (state) {
    case AIRDROP_SENDER_IDLE:
        return "idle";
    case AIRDROP_SENDER_DISCOVERING:
        return "discovering";
    case AIRDROP_SENDER_PEER_SELECTED:
        return "peer_selected";
    case AIRDROP_SENDER_TLS_CONNECTED:
        return "tls_connected";
    case AIRDROP_SENDER_DISCOVER_SENT:
        return "discover_sent";
    case AIRDROP_SENDER_ASK_READY:
        return "ask_ready";
    case AIRDROP_SENDER_ASK_SENT:
        return "ask_sent";
    case AIRDROP_SENDER_ACCEPTED:
        return "accepted";
    case AIRDROP_SENDER_UPLOADING:
        return "uploading";
    case AIRDROP_SENDER_COMPLETE:
        return "complete";
    case AIRDROP_SENDER_FAILED:
        return "failed";
    default:
        return "unknown";
    }
}
