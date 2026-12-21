#include "airdrop_upload.h"

#include <string.h>

#ifdef ESP_PLATFORM
#include "miniz.h"
#endif

#define ODC_HEADER_BYTES 76U
#define ODC_MAGIC "070707"
#define ODC_MODE_OFFSET 18U
#define ODC_MODE_LENGTH 6U
#define ODC_NAMESIZE_OFFSET 59U
#define ODC_NAMESIZE_LENGTH 6U
#define ODC_FILESIZE_OFFSET 65U
#define ODC_FILESIZE_LENGTH 11U
#define ODC_MODE_TYPE_MASK 0170000U
#define ODC_MODE_DIRECTORY 0040000U
#define ODC_MODE_REGULAR 0100000U

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static bool parse_octal(const uint8_t *field, size_t length, uint32_t *value)
{
    uint32_t result = 0;
    bool have_digit = false;
    for (size_t i = 0; i < length; ++i) {
        const uint8_t c = field[i];
        if (c == ' ' || c == '\0') {
            continue;
        }
        if (c < '0' || c > '7') {
            return false;
        }
        if (result > (UINT32_MAX - (uint32_t)(c - '0')) / 8U) {
            return false;
        }
        result = result * 8U + (uint32_t)(c - '0');
        have_digit = true;
    }
    if (!have_digit) {
        return false;
    }
    *value = result;
    return true;
}

bool airdrop_upload_inflate_default(const uint8_t *in, size_t in_len,
                                    uint8_t *out, size_t out_cap, size_t *out_len)
{
#ifdef ESP_PLATFORM
    if (in == NULL || out == NULL || out_len == NULL || in_len == 0 || out_cap == 0) {
        return false;
    }
    const size_t produced = tinfl_decompress_mem_to_mem(
        out, out_cap, in, in_len, TINFL_FLAG_PARSE_ZLIB_HEADER);
    if (produced == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) {
        return false;
    }
    *out_len = produced;
    return true;
#else
    (void)in;
    (void)in_len;
    (void)out;
    (void)out_cap;
    (void)out_len;
    return false;
#endif
}

airdrop_upload_result_t airdrop_dvzip_decode(const uint8_t *in, size_t in_len,
                                             uint8_t *out, size_t out_cap,
                                             size_t *out_len,
                                             airdrop_inflate_fn inflate)
{
    if (in == NULL || out == NULL || out_len == NULL || in_len == 0) {
        return AIRDROP_UPLOAD_ERR_CORRUPT;
    }
    if (inflate == NULL) {
        inflate = airdrop_upload_inflate_default;
    }
    size_t position = 0;
    size_t produced = 0;
    while (position < in_len) {
        if (in_len - position < 4U) {
            return AIRDROP_UPLOAD_ERR_TRUNCATED;
        }
        const uint32_t header = read_be32(in + position);
        position += 4U;
        const bool stored = (header & UINT32_C(0x80000000)) != 0;
        const size_t block_len = (size_t)(header & UINT32_C(0x7fffffff));
        if (block_len == 0) {
            // Empty block: end of dvzip payload. Any remaining bytes are ignored
            // only when zero-filled padding; treat non-empty trailing data as error.
            for (size_t i = position; i < in_len; ++i) {
                if (in[i] != 0) {
                    return AIRDROP_UPLOAD_ERR_CORRUPT;
                }
            }
            *out_len = produced;
            return AIRDROP_UPLOAD_OK;
        }
        if (block_len > in_len - position) {
            return AIRDROP_UPLOAD_ERR_TRUNCATED;
        }
        const uint8_t *payload = in + position;
        position += block_len;
        if (stored) {
            if (block_len > out_cap - produced) {
                return AIRDROP_UPLOAD_ERR_TOO_LARGE;
            }
            memcpy(out + produced, payload, block_len);
            produced += block_len;
        } else {
            if (produced >= out_cap) {
                return AIRDROP_UPLOAD_ERR_TOO_LARGE;
            }
            size_t inflated = 0;
            if (!inflate(payload, block_len, out + produced, out_cap - produced, &inflated)) {
                return AIRDROP_UPLOAD_ERR_CORRUPT;
            }
            if (inflated > out_cap - produced) {
                return AIRDROP_UPLOAD_ERR_TOO_LARGE;
            }
            produced += inflated;
        }
    }
    *out_len = produced;
    return AIRDROP_UPLOAD_OK;
}

static bool name_equals(const uint8_t *name, size_t length, const char *literal)
{
    const size_t literal_length = strlen(literal);
    return length == literal_length && memcmp(name, literal, length) == 0;
}

airdrop_upload_result_t airdrop_cpio_extract(const uint8_t *cpio, size_t cpio_len,
                                             airdrop_upload_file_t *files,
                                             size_t max_files, size_t *file_count)
{
    if (cpio == NULL || files == NULL || file_count == NULL || cpio_len == 0) {
        return AIRDROP_UPLOAD_ERR_CORRUPT;
    }
    *file_count = 0;
    size_t position = 0;
    bool saw_trailer = false;
    while (position < cpio_len) {
        if (cpio_len - position < ODC_HEADER_BYTES) {
            return AIRDROP_UPLOAD_ERR_TRUNCATED;
        }
        const uint8_t *header = cpio + position;
        if (memcmp(header, ODC_MAGIC, sizeof(ODC_MAGIC) - 1) != 0) {
            return AIRDROP_UPLOAD_ERR_CORRUPT;
        }
        uint32_t mode = 0;
        uint32_t namesize = 0;
        uint32_t filesize = 0;
        if (!parse_octal(header + ODC_MODE_OFFSET, ODC_MODE_LENGTH, &mode) ||
            !parse_octal(header + ODC_NAMESIZE_OFFSET, ODC_NAMESIZE_LENGTH, &namesize) ||
            !parse_octal(header + ODC_FILESIZE_OFFSET, ODC_FILESIZE_LENGTH, &filesize) ||
            namesize == 0) {
            return AIRDROP_UPLOAD_ERR_CORRUPT;
        }
        position += ODC_HEADER_BYTES;
        if ((size_t)namesize > cpio_len - position) {
            return AIRDROP_UPLOAD_ERR_TRUNCATED;
        }
        const uint8_t *name_bytes = cpio + position;
        size_t name_length = namesize;
        while (name_length > 0 && name_bytes[name_length - 1] == '\0') {
            --name_length;
        }
        position += namesize;
        if ((size_t)filesize > cpio_len - position) {
            return AIRDROP_UPLOAD_ERR_TRUNCATED;
        }
        const uint8_t *data = cpio + position;
        position += filesize;

        if (name_equals(name_bytes, name_length, "TRAILER!!!")) {
            saw_trailer = true;
            break;
        }
        const uint32_t type = mode & ODC_MODE_TYPE_MASK;
        if (type == ODC_MODE_DIRECTORY || type != ODC_MODE_REGULAR ||
            name_equals(name_bytes, name_length, ".") ||
            name_equals(name_bytes, name_length, "..") || name_length == 0) {
            continue;
        }
        if (*file_count >= max_files) {
            return AIRDROP_UPLOAD_ERR_TOO_LARGE;
        }
        airdrop_upload_file_t *file = &files[*file_count];
        memset(file, 0, sizeof(*file));
        const size_t copied = name_length < sizeof(file->name) - 1
                                  ? name_length : sizeof(file->name) - 1;
        memcpy(file->name, name_bytes, copied);
        file->name[copied] = '\0';
        file->data = data;
        file->size = filesize;
        ++(*file_count);
    }
    if (!saw_trailer) {
        return AIRDROP_UPLOAD_ERR_TRUNCATED;
    }
    return AIRDROP_UPLOAD_OK;
}

static bool content_type_is(const char *content_type, const char *expected)
{
    if (content_type == NULL) {
        return false;
    }
    while (*content_type == ' ' || *content_type == '\t') {
        ++content_type;
    }
    size_t length = 0;
    while (content_type[length] != '\0' && content_type[length] != ';' &&
           content_type[length] != ' ' && content_type[length] != '\t') {
        ++length;
    }
    const size_t expected_length = strlen(expected);
    if (length != expected_length) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        unsigned char a = (unsigned char)content_type[i];
        unsigned char b = (unsigned char)expected[i];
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

airdrop_upload_result_t airdrop_upload_decode(const char *content_type,
                                              const uint8_t *body, size_t body_len,
                                              uint8_t *cpio_scratch, size_t cpio_capacity,
                                              airdrop_upload_file_t *files, size_t max_files,
                                              size_t *file_count,
                                              airdrop_inflate_fn inflate)
{
    if (body == NULL || files == NULL || file_count == NULL || body_len == 0) {
        return AIRDROP_UPLOAD_ERR_CORRUPT;
    }
    if (content_type_is(content_type, "application/x-dvzip")) {
        if (cpio_scratch == NULL || cpio_capacity == 0) {
            return AIRDROP_UPLOAD_ERR_TOO_LARGE;
        }
        size_t cpio_len = 0;
        const airdrop_upload_result_t decoded = airdrop_dvzip_decode(
            body, body_len, cpio_scratch, cpio_capacity, &cpio_len, inflate);
        if (decoded != AIRDROP_UPLOAD_OK) {
            return decoded;
        }
        return airdrop_cpio_extract(cpio_scratch, cpio_len, files, max_files, file_count);
    }
    if (content_type_is(content_type, "application/x-cpio")) {
        return airdrop_cpio_extract(body, body_len, files, max_files, file_count);
    }
    return AIRDROP_UPLOAD_ERR_UNSUPPORTED;
}

const char *airdrop_upload_result_name(airdrop_upload_result_t result)
{
    switch (result) {
    case AIRDROP_UPLOAD_OK:
        return "ok";
    case AIRDROP_UPLOAD_ERR_TRUNCATED:
        return "truncated";
    case AIRDROP_UPLOAD_ERR_CORRUPT:
        return "corrupt";
    case AIRDROP_UPLOAD_ERR_TOO_LARGE:
        return "too_large";
    case AIRDROP_UPLOAD_ERR_UNSUPPORTED:
        return "unsupported";
    default:
        return "unknown";
    }
}
