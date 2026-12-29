#include "airdrop_bplist.h"

#include <string.h>

static uint64_t read_be(const uint8_t *data, size_t bytes)
{
    uint64_t value = 0;
    for (size_t i = 0; i < bytes; ++i) {
        value = (value << 8) | data[i];
    }
    return value;
}

static void write_be(airdrop_bplist_writer_t *writer, uint64_t value, size_t bytes)
{
    for (size_t i = 0; i < bytes; ++i) {
        const uint8_t byte = (uint8_t)(value >> ((bytes - 1U - i) * 8U));
        if (writer->failed) {
            return;
        }
        if (writer->length >= writer->capacity) {
            writer->failed = true;
            return;
        }
        writer->output[writer->length++] = byte;
    }
}

static void write_bytes(airdrop_bplist_writer_t *writer, const void *bytes, size_t length)
{
    if (writer->failed) {
        return;
    }
    if (length == 0) {
        return;
    }
    if (bytes == NULL || length > writer->capacity - writer->length) {
        writer->failed = true;
        return;
    }
    memcpy(writer->output + writer->length, bytes, length);
    writer->length += length;
}

static void write_byte(airdrop_bplist_writer_t *writer, uint8_t value)
{
    write_bytes(writer, &value, 1);
}

static airdrop_bplist_ref_t writer_mark(airdrop_bplist_writer_t *writer)
{
    if (writer == NULL || writer->failed ||
        writer->count >= AIRDROP_BPLIST_MAX_WRITE_OBJECTS) {
        if (writer != NULL) {
            writer->failed = true;
        }
        return AIRDROP_BPLIST_INVALID_REF;
    }
    const airdrop_bplist_ref_t index = writer->count++;
    writer->offsets[index] = writer->length;
    return index;
}

static void write_inline_uint(airdrop_bplist_writer_t *writer, uint64_t value)
{
    if (value <= UINT8_MAX) {
        write_byte(writer, 0x10);
        write_byte(writer, (uint8_t)value);
    } else if (value <= UINT16_MAX) {
        write_byte(writer, 0x11);
        write_be(writer, value, 2);
    } else if (value <= UINT32_MAX) {
        write_byte(writer, 0x12);
        write_be(writer, value, 4);
    } else {
        write_byte(writer, 0x13);
        write_be(writer, value, 8);
    }
}

static void write_count(airdrop_bplist_writer_t *writer, uint8_t base, uint64_t count)
{
    if (count < 15U) {
        write_byte(writer, (uint8_t)(base | (uint8_t)count));
    } else {
        write_byte(writer, (uint8_t)(base | 0x0fU));
        write_inline_uint(writer, count);
    }
}

static bool utf8_next(const uint8_t *input, size_t available, uint32_t *codepoint,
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
        if (available < 3 || (input[1] & 0xC0U) != 0x80U ||
            (input[2] & 0xC0U) != 0x80U ||
            (first == 0xE0U && input[1] < 0xA0U) ||
            (first == 0xEDU && input[1] >= 0xA0U)) {
            return false;
        }
        *codepoint = ((uint32_t)(first & 0x0FU) << 12) |
                     ((uint32_t)(input[1] & 0x3FU) << 6) |
                     (uint32_t)(input[2] & 0x3FU);
        *consumed = 3;
        return true;
    }
    if (first >= 0xF0U && first <= 0xF4U) {
        if (available < 4 || (input[1] & 0xC0U) != 0x80U ||
            (input[2] & 0xC0U) != 0x80U || (input[3] & 0xC0U) != 0x80U ||
            (first == 0xF0U && input[1] < 0x90U) ||
            (first == 0xF4U && input[1] >= 0x90U)) {
            return false;
        }
        *codepoint = ((uint32_t)(first & 0x07U) << 18) |
                     ((uint32_t)(input[1] & 0x3FU) << 12) |
                     ((uint32_t)(input[2] & 0x3FU) << 6) |
                     (uint32_t)(input[3] & 0x3FU);
        *consumed = 4;
        return true;
    }
    return false;
}

static void write_string_object(airdrop_bplist_writer_t *writer, const char *text)
{
    const size_t length = strlen(text);
    bool ascii = true;
    for (size_t i = 0; i < length; ++i) {
        if ((uint8_t)text[i] >= 0x80U) {
            ascii = false;
            break;
        }
    }
    if (ascii) {
        write_count(writer, 0x50U, length);
        write_bytes(writer, text, length);
        return;
    }
    uint64_t units = 0;
    for (size_t position = 0; position < length;) {
        uint32_t codepoint = 0;
        size_t consumed = 0;
        if (!utf8_next((const uint8_t *)text + position, length - position, &codepoint,
                       &consumed)) {
            writer->failed = true;
            return;
        }
        units += codepoint >= 0x10000U ? 2U : 1U;
        if (units > UINT32_MAX) {
            writer->failed = true;
            return;
        }
        position += consumed;
    }
    write_count(writer, 0x60U, units);
    for (size_t position = 0; position < length && !writer->failed;) {
        uint32_t codepoint = 0;
        size_t consumed = 0;
        (void)utf8_next((const uint8_t *)text + position, length - position, &codepoint,
                        &consumed);
        if (codepoint < 0x10000U) {
            write_be(writer, codepoint, 2);
        } else {
            const uint32_t surrogate = codepoint - 0x10000U;
            write_be(writer, 0xD800U + (surrogate >> 10), 2);
            write_be(writer, 0xDC00U + (surrogate & 0x3FFU), 2);
        }
        position += consumed;
    }
}

void airdrop_bplist_writer_init(airdrop_bplist_writer_t *writer, uint8_t *output,
                               size_t capacity)
{
    if (writer == NULL) {
        return;
    }
    memset(writer, 0, sizeof(*writer));
    writer->output = output;
    writer->capacity = capacity;
    if (output == NULL || capacity < 8U) {
        writer->failed = true;
        return;
    }
    write_bytes(writer, "bplist00", 8);
}

airdrop_bplist_ref_t airdrop_bplist_writer_add_string(airdrop_bplist_writer_t *writer,
                                                      const char *utf8)
{
    if (writer == NULL || writer->failed || utf8 == NULL) {
        if (writer != NULL) {
            writer->failed = true;
        }
        return AIRDROP_BPLIST_INVALID_REF;
    }
    const airdrop_bplist_ref_t index = writer_mark(writer);
    if (index != AIRDROP_BPLIST_INVALID_REF) {
        write_string_object(writer, utf8);
    }
    return writer->failed ? AIRDROP_BPLIST_INVALID_REF : index;
}

airdrop_bplist_ref_t airdrop_bplist_writer_add_uint(airdrop_bplist_writer_t *writer,
                                                     uint64_t value)
{
    if (writer == NULL || writer->failed) {
        if (writer != NULL) {
            writer->failed = true;
        }
        return AIRDROP_BPLIST_INVALID_REF;
    }
    const airdrop_bplist_ref_t index = writer_mark(writer);
    if (index != AIRDROP_BPLIST_INVALID_REF) {
        write_inline_uint(writer, value);
    }
    return writer->failed ? AIRDROP_BPLIST_INVALID_REF : index;
}

airdrop_bplist_ref_t airdrop_bplist_writer_add_bool(airdrop_bplist_writer_t *writer,
                                                    bool value)
{
    if (writer == NULL || writer->failed) {
        if (writer != NULL) {
            writer->failed = true;
        }
        return AIRDROP_BPLIST_INVALID_REF;
    }
    const airdrop_bplist_ref_t index = writer_mark(writer);
    if (index != AIRDROP_BPLIST_INVALID_REF) {
        write_byte(writer, value ? 0x09U : 0x08U);
    }
    return writer->failed ? AIRDROP_BPLIST_INVALID_REF : index;
}

airdrop_bplist_ref_t airdrop_bplist_writer_add_data(airdrop_bplist_writer_t *writer,
                                                    const uint8_t *data, size_t length)
{
    if (writer == NULL || writer->failed || (length != 0 && data == NULL)) {
        if (writer != NULL) {
            writer->failed = true;
        }
        return AIRDROP_BPLIST_INVALID_REF;
    }
    const airdrop_bplist_ref_t index = writer_mark(writer);
    if (index != AIRDROP_BPLIST_INVALID_REF) {
        write_count(writer, 0x40U, length);
        write_bytes(writer, data, length);
    }
    return writer->failed ? AIRDROP_BPLIST_INVALID_REF : index;
}

airdrop_bplist_ref_t airdrop_bplist_writer_add_array(airdrop_bplist_writer_t *writer,
                                                     const airdrop_bplist_ref_t *items,
                                                     size_t count)
{
    if (writer == NULL || writer->failed || (count != 0 && items == NULL) ||
        count > AIRDROP_BPLIST_MAX_WRITE_OBJECTS) {
        if (writer != NULL) {
            writer->failed = true;
        }
        return AIRDROP_BPLIST_INVALID_REF;
    }
    for (size_t i = 0; i < count; ++i) {
        if (items[i] >= writer->count || items[i] >= 256U) {
            writer->failed = true;
            return AIRDROP_BPLIST_INVALID_REF;
        }
    }
    const airdrop_bplist_ref_t index = writer_mark(writer);
    if (index != AIRDROP_BPLIST_INVALID_REF) {
        write_count(writer, 0xa0U, count);
        for (size_t i = 0; i < count; ++i) {
            write_byte(writer, (uint8_t)items[i]);
        }
    }
    return writer->failed ? AIRDROP_BPLIST_INVALID_REF : index;
}

airdrop_bplist_ref_t airdrop_bplist_writer_add_dict(airdrop_bplist_writer_t *writer,
                                                    const airdrop_bplist_ref_t *keys,
                                                    const airdrop_bplist_ref_t *values,
                                                    size_t count)
{
    if (writer == NULL || writer->failed ||
        (count != 0 && (keys == NULL || values == NULL)) ||
        count > AIRDROP_BPLIST_MAX_WRITE_OBJECTS) {
        if (writer != NULL) {
            writer->failed = true;
        }
        return AIRDROP_BPLIST_INVALID_REF;
    }
    for (size_t i = 0; i < count; ++i) {
        if (keys[i] >= writer->count || values[i] >= writer->count ||
            keys[i] >= 256U || values[i] >= 256U) {
            writer->failed = true;
            return AIRDROP_BPLIST_INVALID_REF;
        }
    }
    const airdrop_bplist_ref_t index = writer_mark(writer);
    if (index != AIRDROP_BPLIST_INVALID_REF) {
        write_count(writer, 0xd0U, count);
        for (size_t i = 0; i < count; ++i) {
            write_byte(writer, (uint8_t)keys[i]);
        }
        for (size_t i = 0; i < count; ++i) {
            write_byte(writer, (uint8_t)values[i]);
        }
    }
    return writer->failed ? AIRDROP_BPLIST_INVALID_REF : index;
}

size_t airdrop_bplist_writer_finish(airdrop_bplist_writer_t *writer,
                                    airdrop_bplist_ref_t root)
{
    if (writer == NULL || writer->failed || writer->count == 0 ||
        writer->count > 255U || root >= writer->count) {
        return 0;
    }
    const size_t offset_table = writer->length;
    size_t offset_size = 1;
    if (offset_table > 0xffffU) {
        offset_size = offset_table > UINT32_MAX ? 8U : 4U;
    } else if (offset_table > 0xffU) {
        offset_size = 2;
    }
    for (uint32_t i = 0; i < writer->count && !writer->failed; ++i) {
        write_be(writer, writer->offsets[i], offset_size);
    }
    const size_t trailer_start = writer->length;
    static const uint8_t zeros[6] = {0};
    write_bytes(writer, zeros, sizeof(zeros));
    write_byte(writer, (uint8_t)offset_size);
    write_byte(writer, 1);
    write_be(writer, writer->count, 8);
    write_be(writer, root, 8);
    write_be(writer, offset_table, 8);
    if (writer->failed || writer->length - trailer_start != 32U) {
        return 0;
    }
    return writer->length;
}

static bool object_offset(const airdrop_bplist_view_t *view, airdrop_bplist_ref_t object,
                          size_t *offset)
{
    if (view == NULL || offset == NULL || view->data == NULL ||
        view->offset_size == 0 || view->offset_size > 8U ||
        view->ref_size == 0 || view->ref_size > 8U ||
        object >= view->object_count) {
        return false;
    }
    const size_t position =
        view->offset_table + (size_t)object * (size_t)view->offset_size;
    if (position < view->offset_table ||
        position + view->offset_size > view->object_data_end) {
        return false;
    }
    const uint64_t value = read_be(view->data + position, view->offset_size);
    if (value < 8U || value >= view->offset_table) {
        return false;
    }
    *offset = (size_t)value;
    return true;
}

static bool object_start(const airdrop_bplist_view_t *view, airdrop_bplist_ref_t object,
                         size_t *position, uint8_t *marker)
{
    size_t offset = 0;
    if (!object_offset(view, object, &offset) || offset >= view->offset_table) {
        return false;
    }
    *position = offset + 1U;
    *marker = view->data[offset];
    return true;
}

static bool read_length(const airdrop_bplist_view_t *view, size_t *position,
                        uint8_t low_nibble, size_t *length)
{
    if (low_nibble < 15U) {
        *length = low_nibble;
        return true;
    }
    if (*position >= view->offset_table) {
        return false;
    }
    const uint8_t marker = view->data[*position];
    if ((marker & 0xf0U) != 0x10U) {
        return false;
    }
    const unsigned exponent = marker & 0x0fU;
    if (exponent > 3U) {
        return false;
    }
    const size_t bytes = (size_t)1U << exponent;
    if (*position + 1U + bytes > view->offset_table) {
        return false;
    }
    const uint64_t value = read_be(view->data + *position + 1U, bytes);
    if (value > (uint64_t)SIZE_MAX) {
        return false;
    }
    *length = (size_t)value;
    *position += 1U + bytes;
    return true;
}

static bool append_utf8(char *out, size_t capacity, size_t *used, uint32_t codepoint)
{
    uint8_t encoded[4];
    size_t length = 0;
    if (codepoint < 0x80U) {
        encoded[0] = (uint8_t)codepoint;
        length = 1;
    } else if (codepoint < 0x800U) {
        encoded[0] = (uint8_t)(0xc0U | (codepoint >> 6));
        encoded[1] = (uint8_t)(0x80U | (codepoint & 0x3fU));
        length = 2;
    } else if (codepoint < 0x10000U) {
        encoded[0] = (uint8_t)(0xe0U | (codepoint >> 12));
        encoded[1] = (uint8_t)(0x80U | ((codepoint >> 6) & 0x3fU));
        encoded[2] = (uint8_t)(0x80U | (codepoint & 0x3fU));
        length = 3;
    } else {
        encoded[0] = (uint8_t)(0xf0U | (codepoint >> 18));
        encoded[1] = (uint8_t)(0x80U | ((codepoint >> 12) & 0x3fU));
        encoded[2] = (uint8_t)(0x80U | ((codepoint >> 6) & 0x3fU));
        encoded[3] = (uint8_t)(0x80U | (codepoint & 0x3fU));
        length = 4;
    }
    if (*used + length + 1U > capacity) {
        return false;
    }
    memcpy(out + *used, encoded, length);
    *used += length;
    return true;
}

bool airdrop_bplist_parse(const uint8_t *data, size_t length,
                          airdrop_bplist_view_t *view)
{
    if (data == NULL || view == NULL || length < 8U + 32U ||
        memcmp(data, "bplist00", 8) != 0) {
        return false;
    }
    memset(view, 0, sizeof(*view));
    const uint8_t *trailer = data + length - 32U;
    const uint8_t offset_size = trailer[6];
    const uint8_t ref_size = trailer[7];
    const uint64_t object_count = read_be(trailer + 8, 8);
    const uint64_t top_object = read_be(trailer + 16, 8);
    const uint64_t offset_table = read_be(trailer + 24, 8);
    if (offset_size == 0 || offset_size > 8U || ref_size == 0 || ref_size > 8U ||
        object_count == 0 || object_count > AIRDROP_BPLIST_MAX_PARSE_OBJECTS ||
        top_object >= object_count || offset_table < 8U ||
        offset_table > length - 32U) {
        return false;
    }
    if ((uint64_t)object_count * (uint64_t)offset_size >
        (uint64_t)(length - 32U) - offset_table) {
        return false;
    }
    view->data = data;
    view->length = length;
    view->offset_table = (size_t)offset_table;
    view->object_data_end = length - 32U;
    view->offset_size = offset_size;
    view->ref_size = ref_size;
    view->object_count = (uint32_t)object_count;
    view->top_object = (uint32_t)top_object;
    size_t root_offset = 0;
    return object_offset(view, view->top_object, &root_offset);
}

bool airdrop_bplist_root_ref(const airdrop_bplist_view_t *view,
                             airdrop_bplist_ref_t *root)
{
    if (view == NULL || root == NULL || view->top_object >= view->object_count) {
        return false;
    }
    *root = view->top_object;
    return true;
}

bool airdrop_bplist_get_string(const airdrop_bplist_view_t *view,
                               airdrop_bplist_ref_t object, char *out,
                               size_t out_capacity, size_t *out_length)
{
    if (view == NULL || out == NULL || out_capacity == 0) {
        return false;
    }
    size_t position = 0;
    uint8_t marker = 0;
    if (!object_start(view, object, &position, &marker)) {
        return false;
    }
    const uint8_t type = marker & 0xf0U;
    if (type != 0x50U && type != 0x60U) {
        return false;
    }
    size_t units = 0;
    if (!read_length(view, &position, marker & 0x0fU, &units)) {
        return false;
    }
    const size_t unit_bytes = type == 0x50U ? 1U : 2U;
    if (units > (view->offset_table - position) / unit_bytes) {
        return false;
    }
    size_t written = 0;
    out[0] = '\0';
    if (type == 0x50U) {
        const size_t limit = units < out_capacity - 1U ? units : out_capacity - 1U;
        for (size_t i = 0; i < limit; ++i) {
            const uint8_t value = view->data[position + i];
            out[written++] = value == 0 ? '?' : (char)value;
        }
    } else {
        for (size_t i = 0; i < units; ++i) {
            const uint32_t high = ((uint32_t)view->data[position + i * 2U] << 8) |
                                  view->data[position + i * 2U + 1U];
            uint32_t codepoint = high;
            if (high >= 0xd800U && high <= 0xdbffU) {
                if (i + 1U < units) {
                    const uint32_t low =
                        ((uint32_t)view->data[position + (i + 1U) * 2U] << 8) |
                        view->data[position + (i + 1U) * 2U + 1U];
                    if (low >= 0xdc00U && low <= 0xdfffU) {
                        codepoint = 0x10000U + ((high - 0xd800U) << 10) +
                                    (low - 0xdc00U);
                        ++i;
                    } else {
                        codepoint = 0xfffdU;
                    }
                } else {
                    codepoint = 0xfffdU;
                }
            } else if (high >= 0xdc00U && high <= 0xdfffU) {
                codepoint = 0xfffdU;
            } else if (high == 0) {
                codepoint = '?';
            }
            if (codepoint == 0) {
                codepoint = '?';
            }
            if (!append_utf8(out, out_capacity, &written, codepoint)) {
                break;
            }
        }
    }
    out[written] = '\0';
    if (out_length != NULL) {
        *out_length = written;
    }
    return true;
}

bool airdrop_bplist_get_uint(const airdrop_bplist_view_t *view,
                             airdrop_bplist_ref_t object, uint64_t *value)
{
    if (view == NULL || value == NULL) {
        return false;
    }
    size_t position = 0;
    uint8_t marker = 0;
    if (!object_start(view, object, &position, &marker) || (marker & 0xf0U) != 0x10U) {
        return false;
    }
    const unsigned exponent = marker & 0x0fU;
    if (exponent > 3U) {
        return false;
    }
    const size_t bytes = (size_t)1U << exponent;
    if (position + bytes > view->offset_table) {
        return false;
    }
    *value = read_be(view->data + position, bytes);
    return true;
}

bool airdrop_bplist_get_bool(const airdrop_bplist_view_t *view,
                             airdrop_bplist_ref_t object, bool *value)
{
    if (view == NULL || value == NULL) {
        return false;
    }
    size_t position = 0;
    uint8_t marker = 0;
    if (!object_start(view, object, &position, &marker)) {
        return false;
    }
    if (marker == 0x08U) {
        *value = false;
        return true;
    }
    if (marker == 0x09U) {
        *value = true;
        return true;
    }
    return false;
}

bool airdrop_bplist_get_data(const airdrop_bplist_view_t *view,
                             airdrop_bplist_ref_t object, const uint8_t **data,
                             size_t *length)
{
    if (view == NULL || data == NULL || length == NULL) {
        return false;
    }
    size_t position = 0;
    uint8_t marker = 0;
    if (!object_start(view, object, &position, &marker) || (marker & 0xf0U) != 0x40U) {
        return false;
    }
    size_t bytes = 0;
    if (!read_length(view, &position, marker & 0x0fU, &bytes) ||
        bytes > view->offset_table - position) {
        return false;
    }
    *data = view->data + position;
    *length = bytes;
    return true;
}

static bool collection_header(const airdrop_bplist_view_t *view,
                              airdrop_bplist_ref_t object, uint8_t type,
                              size_t *count, size_t *payload_position)
{
    size_t position = 0;
    uint8_t marker = 0;
    if (!object_start(view, object, &position, &marker) || (marker & 0xf0U) != type) {
        return false;
    }
    size_t count_value = 0;
    if (!read_length(view, &position, marker & 0x0fU, &count_value) ||
        count_value > UINT32_MAX) {
        return false;
    }
    *count = count_value;
    *payload_position = position;
    return true;
}

bool airdrop_bplist_get_array(const airdrop_bplist_view_t *view,
                              airdrop_bplist_ref_t object, uint32_t *count)
{
    if (view == NULL || count == NULL) {
        return false;
    }
    size_t entries = 0;
    size_t payload = 0;
    if (!collection_header(view, object, 0xa0U, &entries, &payload) ||
        entries > (view->offset_table - payload) / view->ref_size) {
        return false;
    }
    *count = (uint32_t)entries;
    return true;
}

bool airdrop_bplist_get_array_item(const airdrop_bplist_view_t *view,
                                   airdrop_bplist_ref_t object, uint32_t index,
                                   airdrop_bplist_ref_t *item)
{
    if (view == NULL || item == NULL) {
        return false;
    }
    size_t entries = 0;
    size_t payload = 0;
    if (!collection_header(view, object, 0xa0U, &entries, &payload) ||
        entries > (view->offset_table - payload) / view->ref_size ||
        (size_t)index >= entries) {
        return false;
    }
    const size_t position = payload + (size_t)index * view->ref_size;
    if (position + view->ref_size > view->offset_table) {
        return false;
    }
    const uint64_t value = read_be(view->data + position, view->ref_size);
    if (value >= view->object_count) {
        return false;
    }
    *item = (airdrop_bplist_ref_t)value;
    return true;
}

bool airdrop_bplist_get_dict(const airdrop_bplist_view_t *view,
                             airdrop_bplist_ref_t object, uint32_t *count)
{
    if (view == NULL || count == NULL) {
        return false;
    }
    size_t entries = 0;
    size_t payload = 0;
    if (!collection_header(view, object, 0xd0U, &entries, &payload)) {
        return false;
    }
    const size_t entry_bytes = 2U * (size_t)view->ref_size;
    if (entries > (view->offset_table - payload) / entry_bytes) {
        return false;
    }
    *count = (uint32_t)entries;
    return true;
}

bool airdrop_bplist_get_dict_item(const airdrop_bplist_view_t *view,
                                  airdrop_bplist_ref_t object, uint32_t index,
                                  airdrop_bplist_ref_t *key,
                                  airdrop_bplist_ref_t *value)
{
    if (view == NULL || key == NULL || value == NULL) {
        return false;
    }
    size_t entries = 0;
    size_t payload = 0;
    if (!collection_header(view, object, 0xd0U, &entries, &payload) ||
        (size_t)index >= entries) {
        return false;
    }
    const size_t entry_bytes = 2U * (size_t)view->ref_size;
    if (entries > (view->offset_table - payload) / entry_bytes) {
        return false;
    }
    const size_t key_position = payload + (size_t)index * view->ref_size;
    const size_t value_position =
        payload + entries * view->ref_size + (size_t)index * view->ref_size;
    if (value_position + view->ref_size > view->offset_table) {
        return false;
    }
    const uint64_t key_ref = read_be(view->data + key_position, view->ref_size);
    const uint64_t value_ref = read_be(view->data + value_position, view->ref_size);
    if (key_ref >= view->object_count || value_ref >= view->object_count) {
        return false;
    }
    *key = (airdrop_bplist_ref_t)key_ref;
    *value = (airdrop_bplist_ref_t)value_ref;
    return true;
}
