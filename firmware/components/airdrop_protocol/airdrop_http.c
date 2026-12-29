#include "airdrop_http.h"

#include <string.h>

static bool starts_with_case(const uint8_t *data, size_t length, const char *prefix)
{
    const size_t prefix_length = strlen(prefix);
    if (length < prefix_length) {
        return false;
    }
    for (size_t i = 0; i < prefix_length; ++i) {
        unsigned char a = data[i];
        unsigned char b = (unsigned char)prefix[i];
        if (a >= 'A' && a <= 'Z') {
            a = (unsigned char)(a + ('a' - 'A'));
        }
        if (b >= 'A' && b <= 'Z') {
            b = (unsigned char)(b + ('a' - 'A'));
        }
        if (a != b) {
            return false;
        }
    }
    return true;
}

static bool value_has_token_case_insensitive(const uint8_t *value, size_t length,
                                             const char *token)
{
    const size_t token_length = strlen(token);
    size_t position = 0;
    while (position < length) {
        while (position < length &&
               (value[position] == ' ' || value[position] == '\t' || value[position] == ',')) {
            ++position;
        }
        const size_t start = position;
        while (position < length && value[position] != ',') {
            ++position;
        }
        size_t end = position;
        while (end > start && (value[end - 1] == ' ' || value[end - 1] == '\t')) {
            --end;
        }
        if (end - start == token_length &&
            starts_with_case(value + start, end - start, token)) {
            return true;
        }
        if (position < length) {
            ++position;
        }
    }
    return false;
}

airdrop_http_route_t airdrop_http_classify_request(const uint8_t *request, size_t length,
                                                    size_t header_bytes)
{
    if (request == NULL || header_bytes == 0 || header_bytes > length) {
        return AIRDROP_HTTP_ROUTE_OTHER;
    }
    static const char discover_prefix[] = "POST /Discover HTTP/1.";
    static const char ask_prefix[] = "POST /Ask HTTP/1.";
    static const char upload_prefix[] = "POST /Upload HTTP/1.";
    if (header_bytes >= sizeof(discover_prefix) - 1 &&
        memcmp(request, discover_prefix, sizeof(discover_prefix) - 1) == 0) {
        return AIRDROP_HTTP_ROUTE_DISCOVER;
    }
    if (header_bytes >= sizeof(ask_prefix) - 1 &&
        memcmp(request, ask_prefix, sizeof(ask_prefix) - 1) == 0) {
        return AIRDROP_HTTP_ROUTE_ASK;
    }
    if (header_bytes >= sizeof(upload_prefix) - 1 &&
        memcmp(request, upload_prefix, sizeof(upload_prefix) - 1) == 0) {
        return AIRDROP_HTTP_ROUTE_UPLOAD;
    }
    return AIRDROP_HTTP_ROUTE_OTHER;
}

bool airdrop_http_responds_before_body(airdrop_http_route_t route)
{
    return route == AIRDROP_HTTP_ROUTE_DISCOVER || route == AIRDROP_HTTP_ROUTE_ASK;
}

bool airdrop_has_chunked_transfer_encoding(const uint8_t *headers, size_t header_bytes)
{
    if (headers == NULL || header_bytes == 0) {
        return false;
    }
    static const char name[] = "Transfer-Encoding:";
    const size_t name_length = sizeof(name) - 1;
    size_t offset = 0;
    while (offset + 1 < header_bytes) {
        size_t end = offset;
        while (end + 1 < header_bytes &&
               !(headers[end] == '\r' && headers[end + 1] == '\n')) {
            ++end;
        }
        if (end + 1 >= header_bytes) {
            break;
        }
        if (end - offset >= name_length &&
            starts_with_case(headers + offset, end - offset, name)) {
            const size_t value_start = offset + name_length;
            if (value_has_token_case_insensitive(headers + value_start, end - value_start,
                                                 "chunked")) {
                return true;
            }
        }
        offset = end + 2;
    }
    return false;
}

airdrop_chunk_result_t airdrop_chunked_decode(const uint8_t *wire, size_t wire_length,
                                               uint8_t *output, size_t output_capacity,
                                               size_t *decoded_length)
{
    if (wire == NULL || decoded_length == NULL || (output == NULL && output_capacity != 0)) {
        return AIRDROP_CHUNK_INVALID;
    }
    size_t position = 0;
    size_t produced = 0;
    for (;;) {
        size_t line_end = position;
        while (line_end + 1 < wire_length &&
               !(wire[line_end] == '\r' && wire[line_end + 1] == '\n')) {
            ++line_end;
        }
        if (line_end + 1 >= wire_length) {
            return AIRDROP_CHUNK_INCOMPLETE;
        }
        size_t chunk_bytes = 0;
        bool have_digit = false;
        for (size_t p = position; p < line_end; ++p) {
            const uint8_t c = wire[p];
            if (c == ';' || c == ' ' || c == '\t') {
                break;
            }
            unsigned digit;
            if (c >= '0' && c <= '9') {
                digit = (unsigned)(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                digit = (unsigned)(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                digit = (unsigned)(c - 'A' + 10);
            } else {
                return AIRDROP_CHUNK_INVALID;
            }
            if (chunk_bytes > (SIZE_MAX - digit) / 16) {
                return AIRDROP_CHUNK_INVALID;
            }
            chunk_bytes = chunk_bytes * 16 + digit;
            have_digit = true;
        }
        if (!have_digit) {
            return AIRDROP_CHUNK_INVALID;
        }
        position = line_end + 2;
        if (chunk_bytes == 0) {
            if (wire_length - position >= 2 && wire[position] == '\r' &&
                wire[position + 1] == '\n') {
                *decoded_length = produced;
                return AIRDROP_CHUNK_COMPLETE;
            }
            if (wire_length - position >= 4) {
                for (size_t end = position; end + 3 < wire_length; ++end) {
                    if (memcmp(wire + end, "\r\n\r\n", 4) == 0) {
                        *decoded_length = produced;
                        return AIRDROP_CHUNK_COMPLETE;
                    }
                }
            }
            return AIRDROP_CHUNK_INCOMPLETE;
        }
        if (chunk_bytes > output_capacity - produced) {
            return AIRDROP_CHUNK_INVALID;
        }
        if (chunk_bytes > wire_length - position) {
            return AIRDROP_CHUNK_INCOMPLETE;
        }
        if (wire_length - position - chunk_bytes < 2) {
            return AIRDROP_CHUNK_INCOMPLETE;
        }
        memcpy(output + produced, wire + position, chunk_bytes);
        produced += chunk_bytes;
        position += chunk_bytes;
        if (wire[position] != '\r' || wire[position + 1] != '\n') {
            return AIRDROP_CHUNK_INVALID;
        }
        position += 2;
    }
}
