#include "airdrop_upload.h"

#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "miniz.h"
#if CONFIG_BRIDGE_AIRDROP_UPLOAD_BODY_DIAGNOSTICS || CONFIG_BRIDGE_AIRDROP_UPLOAD_TINFL_LOWLEVEL
#include "esp_log.h"
#endif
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
#if defined(ESP_PLATFORM) && CONFIG_BRIDGE_AIRDROP_UPLOAD_BODY_DIAGNOSTICS
    unsigned diagnostic_block = 0;
#endif
    while (position < in_len) {
        if (in_len - position < 4U) {
            return AIRDROP_UPLOAD_ERR_TRUNCATED;
        }
        const uint32_t header = read_be32(in + position);
        position += 4U;
        const bool stored = (header & UINT32_C(0x80000000)) != 0;
        const size_t block_len = (size_t)(header & UINT32_C(0x7fffffff));
#if defined(ESP_PLATFORM) && CONFIG_BRIDGE_AIRDROP_UPLOAD_BODY_DIAGNOSTICS
        ESP_LOGI("airdrop_upload", "DVZIP-BLOCK index=%u stored=%u block_len=%u position=%u "
                 "produced=%u capacity=%u", diagnostic_block, stored ? 1u : 0u,
                 (unsigned)block_len, (unsigned)position, (unsigned)produced,
                 (unsigned)out_cap);
        ++diagnostic_block;
#endif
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
#if defined(ESP_PLATFORM) && CONFIG_BRIDGE_AIRDROP_UPLOAD_BODY_DIAGNOSTICS
                ESP_LOGW("airdrop_upload", "DVZIP-INFLATE-FAIL position=%u block_len=%u "
                         "output_offset=%u output_capacity=%u", (unsigned)position,
                         (unsigned)block_len, (unsigned)produced,
                         (unsigned)(out_cap - produced));
#endif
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

// Relative-path policy for regular entries: optional single leading "./",
// then one or more non-empty path segments; no "."/".." segments, backslash,
// embedded NUL, empty segment or trailing slash. length includes raw name bytes
// (NULs are rejected). Safe nested paths occur in real iPhone multi-file
// archives that wrap items in "./NSIRD_.../NAME".
static bool odc_relative_path_is_safe(const uint8_t *name, size_t length,
                                      size_t *basename_offset)
{
    if (name == NULL || length == 0 || memchr(name, '\0', length) != NULL) {
        return false;
    }
    size_t offset = 0;
    if (length >= 2 && name[0] == '.' && name[1] == '/') {
        offset = 2;
    }
    if (offset >= length) {
        return false;
    }
    size_t segment_start = offset;
    for (size_t i = offset; i < length; ++i) {
        if (name[i] == '\\') {
            return false;
        }
        if (name[i] != '/') {
            continue;
        }
        const size_t segment_length = i - segment_start;
        if (segment_length == 0 ||
            (segment_length == 1 && name[segment_start] == '.') ||
            (segment_length == 2 && name[segment_start] == '.' &&
             name[segment_start + 1] == '.')) {
            return false;
        }
        segment_start = i + 1;
    }
    const size_t final_length = length - segment_start;
    if (final_length == 0 ||
        (final_length == 1 && name[segment_start] == '.') ||
        (final_length == 2 && name[segment_start] == '.' &&
         name[segment_start + 1] == '.')) {
        return false;
    }
    if (basename_offset != NULL) {
        *basename_offset = segment_start;
    }
    return true;
}

static bool odc_name_is_safe(const uint8_t *name, size_t length)
{
    return name != NULL && length != 0 && length < AIRDROP_UPLOAD_NAME_BYTES &&
           odc_relative_path_is_safe(name, length, NULL);
}

const char *airdrop_upload_safe_basename(const char *name)
{
    if (name == NULL) {
        return NULL;
    }
    const size_t length = strlen(name);
    size_t offset = 0;
    if (length == 0 || length >= AIRDROP_UPLOAD_NAME_BYTES ||
        !odc_relative_path_is_safe((const uint8_t *)name, length, &offset)) {
        return NULL;
    }
    return name + offset;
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
        if (!odc_name_is_safe(name_bytes, name_length)) {
            return AIRDROP_UPLOAD_ERR_CORRUPT;
        }
        if (*file_count >= max_files) {
            return AIRDROP_UPLOAD_ERR_TOO_LARGE;
        }
        airdrop_upload_file_t *file = &files[*file_count];
        memset(file, 0, sizeof(*file));
        memcpy(file->name, name_bytes, name_length);
        file->name[name_length] = '\0';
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

#if defined(ESP_PLATFORM) && CONFIG_BRIDGE_AIRDROP_UPLOAD_TINFL_LOWLEVEL
static const char *tinfl_status_diag_name(tinfl_status status)
{
    switch (status) {
    case TINFL_STATUS_DONE:
        return "DONE";
    case TINFL_STATUS_FAILED:
        return "FAILED";
    case TINFL_STATUS_ADLER32_MISMATCH:
        return "ADLER32_MISMATCH";
    case TINFL_STATUS_NEEDS_MORE_INPUT:
        return "NEEDS_MORE_INPUT";
    case TINFL_STATUS_HAS_MORE_OUTPUT:
        return "HAS_MORE_OUTPUT";
    case TINFL_STATUS_BAD_PARAM:
        return "BAD_PARAM";
    default:
        return "UNKNOWN";
    }
}

airdrop_upload_result_t airdrop_upload_diagnose_tinfl(
    const uint8_t *body, size_t body_len, uint8_t *out, size_t out_cap)
{
    if (body == NULL || body_len == 0 || out == NULL || out_cap == 0) {
        return AIRDROP_UPLOAD_ERR_CORRUPT;
    }
    // Diagnostics must not take ~10 KiB of BSS away from the normal TLS
    // handshake/link margin. Allocate the low-level decompressor only while
    // this Upload diagnostic probe is running, then release it on every path.
    tinfl_decompressor *diagnostic_decompressor =
        (tinfl_decompressor *)malloc(sizeof(*diagnostic_decompressor));
    if (diagnostic_decompressor == NULL) {
        ESP_LOGW("airdrop_upload", "TINFL_DIAG_ALLOC_FAIL reason=decompressor");
        return AIRDROP_UPLOAD_ERR_CORRUPT;
    }
    airdrop_upload_result_t result = AIRDROP_UPLOAD_ERR_CORRUPT;
    size_t position = 0;
    size_t produced = 0;
    unsigned block_index = 0;
    while (position < body_len) {
        if (body_len - position < 4U) {
            ESP_LOGW("airdrop_upload", "TINFL_DIAG_FRAME_ERROR index=%u offset=%u reason=short_header remaining=%u",
                     block_index, (unsigned)position,
                     (unsigned)(body_len - position));
            result = AIRDROP_UPLOAD_ERR_TRUNCATED;
            goto done;
        }
        const uint32_t header = read_be32(body + position);
        position += 4U;
        const bool stored = (header & UINT32_C(0x80000000)) != 0;
        const size_t block_len = (size_t)(header & UINT32_C(0x7fffffff));
        if (block_len == 0) {
            ESP_LOGI("airdrop_upload", "TINFL_DIAG_TERMINATOR index=%u offset=%u output_total=%u input_remaining=%u",
                     block_index, (unsigned)(position - 4U), (unsigned)produced,
                     (unsigned)(body_len - position));
            result = AIRDROP_UPLOAD_OK;
            goto done;
        }
        if (block_len > body_len - position) {
            ESP_LOGW("airdrop_upload", "TINFL_DIAG_FRAME_ERROR index=%u offset=%u reason=truncated_block compressed_len=%u remaining=%u",
                     block_index, (unsigned)(position - 4U), (unsigned)block_len,
                     (unsigned)(body_len - position));
            result = AIRDROP_UPLOAD_ERR_TRUNCATED;
            goto done;
        }
        if (stored) {
            const size_t output_remaining = out_cap - produced;
            const bool fits = block_len <= output_remaining;
            ESP_LOGI("airdrop_upload", "TINFL_DIAG block_index=%u block_offset=%u stored=1 compressed_len=%u "
                     "input_consumed=%u input_remaining=0 output_offset=%u output_capacity=%u "
                     "output_produced=%u tinfl_status=n/a final_status=%s",
                     block_index, (unsigned)(position - 4U), (unsigned)block_len,
                     (unsigned)block_len, (unsigned)produced,
                     (unsigned)output_remaining, (unsigned)block_len,
                     fits ? "OK" : "TOO_LARGE");
            if (!fits) {
                result = AIRDROP_UPLOAD_ERR_TOO_LARGE;
                goto done;
            }
            memcpy(out + produced, body + position, block_len);
            produced += block_len;
        } else {
            const size_t output_remaining = out_cap - produced;
            size_t input_size = block_len;
            size_t output_size = output_remaining;
            tinfl_init(diagnostic_decompressor);
            const tinfl_status status = tinfl_decompress(
                diagnostic_decompressor, body + position, &input_size,
                out + produced, out + produced, &output_size,
                TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
            const char *final_status = status == TINFL_STATUS_DONE ? "OK" :
                (status == TINFL_STATUS_HAS_MORE_OUTPUT ? "TOO_LARGE" : "CORRUPT");
            ESP_LOGI("airdrop_upload", "TINFL_DIAG block_index=%u block_offset=%u stored=0 compressed_len=%u "
                     "input_consumed=%u input_remaining=%u output_offset=%u output_capacity=%u "
                     "output_produced=%u tinfl_status=%d(%s) adler32=0x%08lx final_status=%s",
                     block_index, (unsigned)(position - 4U), (unsigned)block_len,
                     (unsigned)input_size,
                     (unsigned)(block_len >= input_size ? block_len - input_size : 0),
                     (unsigned)produced, (unsigned)output_remaining, (unsigned)output_size,
                     (int)status, tinfl_status_diag_name(status),
                     (unsigned long)tinfl_get_adler32(diagnostic_decompressor), final_status);
            if (status != TINFL_STATUS_DONE) {
                result = status == TINFL_STATUS_HAS_MORE_OUTPUT
                    ? AIRDROP_UPLOAD_ERR_TOO_LARGE : AIRDROP_UPLOAD_ERR_CORRUPT;
                goto done;
            }
            produced += output_size;
        }
        position += block_len;
        ++block_index;
    }
    ESP_LOGW("airdrop_upload", "TINFL_DIAG_FRAME_ERROR index=%u offset=%u reason=missing_terminator output_total=%u",
             block_index, (unsigned)position, (unsigned)produced);
done:
    free(diagnostic_decompressor);
    return result;
}
#endif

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
    case AIRDROP_UPLOAD_ERR_SINK:
        return "sink_failed";
    case AIRDROP_UPLOAD_ERR_ALLOC:
        return "alloc_failed";
    default:
        return "unknown";
    }
}

enum {
    CPIO_STREAM_HEADER = 0,
    CPIO_STREAM_NAME,
    CPIO_STREAM_DATA,
    CPIO_STREAM_DONE,
    CPIO_STREAM_ERROR,
};

void airdrop_cpio_stream_init(airdrop_cpio_stream_t *stream,
                              airdrop_upload_sink_fn sink, void *sink_context,
                              size_t max_output_bytes)
{
    if (!stream) {
        return;
    }
    memset(stream, 0, sizeof(*stream));
    stream->sink = sink;
    stream->sink_context = sink_context;
    stream->max_output = max_output_bytes;
    stream->max_files = AIRDROP_UPLOAD_MAX_FILES;
    stream->phase = CPIO_STREAM_HEADER;
}

void airdrop_cpio_stream_set_entry_callbacks(airdrop_cpio_stream_t *stream,
                                            airdrop_cpio_entry_fn begin,
                                            airdrop_cpio_entry_fn end,
                                            void *entry_context)
{
    if (stream == NULL) {
        return;
    }
    stream->entry_begin = begin;
    stream->entry_end = end;
    stream->entry_context = entry_context;
}

static airdrop_upload_result_t cpio_stream_entry_end(airdrop_cpio_stream_t *stream)
{
    if (!stream->entry_open) {
        return AIRDROP_UPLOAD_OK;
    }
    stream->entry_open = false;
    if (stream->entry_end != NULL && stream->file_count > 0) {
        const airdrop_upload_stream_file_t *file = &stream->files[stream->file_count - 1];
        if (!stream->entry_end(stream->entry_context, file->name, file->size)) {
            stream->phase = CPIO_STREAM_ERROR;
            return AIRDROP_UPLOAD_ERR_SINK;
        }
    }
    return AIRDROP_UPLOAD_OK;
}

static airdrop_upload_result_t cpio_stream_finish_entry(airdrop_cpio_stream_t *stream)
{
    if (stream->trailer) {
        stream->phase = CPIO_STREAM_DONE;
    } else {
        stream->header_used = 0;
        stream->phase = CPIO_STREAM_HEADER;
    }
    return AIRDROP_UPLOAD_OK;
}

airdrop_upload_result_t airdrop_cpio_stream_feed(airdrop_cpio_stream_t *stream,
                                                 const uint8_t *data, size_t length)
{
    if (!stream || (length != 0 && data == NULL)) {
        return AIRDROP_UPLOAD_ERR_CORRUPT;
    }
    if (stream->phase == CPIO_STREAM_ERROR) {
        return AIRDROP_UPLOAD_ERR_CORRUPT;
    }
    size_t offset = 0;
    while (offset < length && stream->phase != CPIO_STREAM_DONE) {
        const size_t available = length - offset;
        if (stream->phase == CPIO_STREAM_HEADER) {
            const size_t need = ODC_HEADER_BYTES - stream->header_used;
            const size_t take = available < need ? available : need;
            memcpy(stream->header + stream->header_used, data + offset, take);
            stream->header_used += take;
            stream->position += take;
            offset += take;
            if (stream->header_used == ODC_HEADER_BYTES) {
                if (memcmp(stream->header, ODC_MAGIC, sizeof(ODC_MAGIC) - 1) != 0 ||
                    !parse_octal(stream->header + ODC_MODE_OFFSET, ODC_MODE_LENGTH,
                                 &stream->mode) ||
                    !parse_octal(stream->header + ODC_NAMESIZE_OFFSET,
                                 ODC_NAMESIZE_LENGTH, &stream->namesize) ||
                    !parse_octal(stream->header + ODC_FILESIZE_OFFSET,
                                 ODC_FILESIZE_LENGTH, &stream->filesize) ||
                    stream->namesize == 0) {
                    stream->phase = CPIO_STREAM_ERROR;
                    return AIRDROP_UPLOAD_ERR_CORRUPT;
                }
                stream->phase = CPIO_STREAM_NAME;
                stream->name_remaining = stream->namesize;
                stream->name_used = 0;
                stream->regular = false;
                stream->trailer = false;
            }
        } else if (stream->phase == CPIO_STREAM_NAME) {
            const size_t take = available < stream->name_remaining
                                    ? available : stream->name_remaining;
            if (stream->name_used + take > sizeof(stream->name)) {
                stream->phase = CPIO_STREAM_ERROR;
                return AIRDROP_UPLOAD_ERR_CORRUPT;
            }
            memcpy(stream->name + stream->name_used, data + offset, take);
            stream->name_used += take;
            stream->name_remaining -= take;
            stream->position += take;
            offset += take;
            if (stream->name_remaining == 0) {
                while (stream->name_used > 0 &&
                       stream->name[stream->name_used - 1] == '\0') {
                    --stream->name_used;
                }
                if (stream->name_used >= sizeof(stream->name)) {
                    stream->phase = CPIO_STREAM_ERROR;
                    return AIRDROP_UPLOAD_ERR_CORRUPT;
                }
                stream->name[stream->name_used] = '\0';
                const size_t name_length = stream->name_used;
                stream->trailer =
                    name_length == strlen("TRAILER!!!") &&
                    memcmp(stream->name, "TRAILER!!!", name_length) == 0;
                const uint32_t type = stream->mode & ODC_MODE_TYPE_MASK;
                stream->regular = !stream->trailer && type == ODC_MODE_REGULAR &&
                    name_length != 0 &&
                    !(name_length == 1 && stream->name[0] == '.') &&
                    !(name_length == 2 && stream->name[0] == '.' &&
                      stream->name[1] == '.');
                if (stream->regular) {
                    if (!odc_name_is_safe((const uint8_t *)stream->name, name_length)) {
                        stream->phase = CPIO_STREAM_ERROR;
                        return AIRDROP_UPLOAD_ERR_CORRUPT;
                    }
                    if (stream->file_count >= stream->max_files) {
                        stream->phase = CPIO_STREAM_ERROR;
                        return AIRDROP_UPLOAD_ERR_TOO_LARGE;
                    }
                    airdrop_upload_stream_file_t *file =
                        &stream->files[stream->file_count];
                    memset(file, 0, sizeof(*file));
                    memcpy(file->name, stream->name, name_length);
                    file->name[name_length] = '\0';
                    file->size = (size_t)stream->filesize;
                    ++stream->file_count;
                    if (stream->entry_begin != NULL) {
                        if (!stream->entry_begin(stream->entry_context, file->name,
                                                 file->size)) {
                            stream->phase = CPIO_STREAM_ERROR;
                            return AIRDROP_UPLOAD_ERR_SINK;
                        }
                    }
                    stream->entry_open = true;
                }
                stream->data_remaining = (size_t)stream->filesize;
                if (stream->regular && stream->data_remaining == 0) {
                    const airdrop_upload_result_t end_result =
                        cpio_stream_entry_end(stream);
                    if (end_result != AIRDROP_UPLOAD_OK) {
                        return end_result;
                    }
                    const airdrop_upload_result_t entry_result =
                        cpio_stream_finish_entry(stream);
                    if (entry_result != AIRDROP_UPLOAD_OK) {
                        return entry_result;
                    }
                } else {
                    stream->phase = CPIO_STREAM_DATA;
                }
            }
        } else if (stream->phase == CPIO_STREAM_DATA) {
            if (stream->data_remaining == 0) {
                const airdrop_upload_result_t entry_result = cpio_stream_finish_entry(stream);
                if (entry_result != AIRDROP_UPLOAD_OK) {
                    return entry_result;
                }
                continue;
            }
            const size_t take = available < stream->data_remaining
                                    ? available : stream->data_remaining;
            if (stream->regular && !stream->trailer) {
                if (take > stream->max_output - stream->total_output) {
                    stream->phase = CPIO_STREAM_ERROR;
                    return AIRDROP_UPLOAD_ERR_TOO_LARGE;
                }
                if (take != 0 && stream->sink != NULL &&
                    !stream->sink(stream->sink_context,
                                  stream->files[stream->file_count - 1].name,
                                  stream->files[stream->file_count - 1].size,
                                  data + offset, take)) {
                    stream->phase = CPIO_STREAM_ERROR;
                    return AIRDROP_UPLOAD_ERR_SINK;
                }
                stream->total_output += take;
            }
            stream->data_remaining -= take;
            stream->position += take;
            offset += take;
            if (stream->data_remaining == 0) {
                if (stream->regular) {
                    const airdrop_upload_result_t end_result =
                        cpio_stream_entry_end(stream);
                    if (end_result != AIRDROP_UPLOAD_OK) {
                        return end_result;
                    }
                }
                const airdrop_upload_result_t entry_result = cpio_stream_finish_entry(stream);
                if (entry_result != AIRDROP_UPLOAD_OK) {
                    return entry_result;
                }
            }
        } else {
            break;
        }
    }
    return AIRDROP_UPLOAD_OK;
}

airdrop_upload_result_t airdrop_cpio_stream_finish(const airdrop_cpio_stream_t *stream)
{
    if (!stream) {
        return AIRDROP_UPLOAD_ERR_CORRUPT;
    }
    if (stream->phase == CPIO_STREAM_DONE ||
        (stream->phase == CPIO_STREAM_DATA && stream->data_remaining == 0 &&
         stream->trailer)) {
        return AIRDROP_UPLOAD_OK;
    }
    return stream->phase == CPIO_STREAM_ERROR
               ? AIRDROP_UPLOAD_ERR_CORRUPT : AIRDROP_UPLOAD_ERR_TRUNCATED;
}

#if defined(ESP_PLATFORM)
airdrop_upload_result_t airdrop_dvzip_stream_to_cpio(
    const uint8_t *body, size_t body_len, uint8_t *dict, size_t dict_size,
    airdrop_cpio_stream_t *cpio)
{
    if (body == NULL || body_len == 0 || dict == NULL || cpio == NULL ||
        dict_size < TINFL_LZ_DICT_SIZE ||
        (dict_size & (dict_size - 1U)) != 0 || ((uintptr_t)dict & 3U) != 0) {
        return AIRDROP_UPLOAD_ERR_CORRUPT;
    }
    tinfl_decompressor *decomp =
        (tinfl_decompressor *)malloc(sizeof(*decomp));
    if (decomp == NULL) {
        return AIRDROP_UPLOAD_ERR_ALLOC;
    }
    airdrop_upload_result_t result = AIRDROP_UPLOAD_ERR_CORRUPT;
    size_t position = 0;
    while (position < body_len) {
        if (body_len - position < 4U) {
            result = AIRDROP_UPLOAD_ERR_TRUNCATED;
            goto done;
        }
        const uint32_t header = read_be32(body + position);
        position += 4U;
        const bool stored = (header & UINT32_C(0x80000000)) != 0;
        const size_t block_len = (size_t)(header & UINT32_C(0x7fffffff));
        if (block_len == 0) {
            position = body_len;
            break;
        }
        if (block_len > body_len - position) {
            result = AIRDROP_UPLOAD_ERR_TRUNCATED;
            goto done;
        }
        const uint8_t *payload = body + position;
        if (stored) {
            size_t consumed = 0;
            while (consumed < block_len) {
                const size_t take = block_len - consumed;
                const airdrop_upload_result_t feed =
                    airdrop_cpio_stream_feed(cpio, payload + consumed, take);
                if (feed != AIRDROP_UPLOAD_OK) {
                    result = feed;
                    goto done;
                }
                consumed += take;
            }
        } else {
            tinfl_init(decomp);
            size_t input_consumed = 0;
            size_t dict_offset = 0;
            for (;;) {
                size_t input_size = block_len - input_consumed;
                size_t output_size = dict_size - dict_offset;
                const tinfl_status status = tinfl_decompress(
                    decomp, payload + input_consumed, &input_size, dict,
                    dict + dict_offset, &output_size,
                    TINFL_FLAG_PARSE_ZLIB_HEADER);
                input_consumed += input_size;
                if (output_size != 0) {
                    const airdrop_upload_result_t feed = airdrop_cpio_stream_feed(
                        cpio, dict + dict_offset, output_size);
                    if (feed != AIRDROP_UPLOAD_OK) {
                        result = feed;
                        goto done;
                    }
                }
                dict_offset = (dict_offset + output_size) & (dict_size - 1U);
                if (status == TINFL_STATUS_DONE) {
                    break;
                }
                if (status == TINFL_STATUS_HAS_MORE_OUTPUT) {
                    if (output_size == 0) {
                        result = AIRDROP_UPLOAD_ERR_CORRUPT;
                        goto done;
                    }
                    continue;
                }
                result = status == TINFL_STATUS_NEEDS_MORE_INPUT
                             ? AIRDROP_UPLOAD_ERR_TRUNCATED
                             : AIRDROP_UPLOAD_ERR_CORRUPT;
                goto done;
            }
            if (input_consumed != block_len) {
                result = AIRDROP_UPLOAD_ERR_CORRUPT;
                goto done;
            }
        }
        position += block_len;
    }
    result = airdrop_cpio_stream_finish(cpio);
done:
    free(decomp);
    return result;
}
#endif
