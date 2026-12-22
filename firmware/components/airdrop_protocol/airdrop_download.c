#include "airdrop_download.h"

#include <string.h>

enum {
    META_OFFSET_MAGIC = 0,
    META_OFFSET_VERSION = 8,
    META_OFFSET_FILE_SIZE = 12,
    META_OFFSET_SHA256 = 16,
    META_OFFSET_NAME = 48,
    META_OFFSET_CRC32 = 112,
    META_OFFSET_RESERVED = 116,
};

static const uint8_t meta_magic[8] = {'S', '3', 'A', 'I', 'R', 'D', 'F', '1'};

static uint32_t read_le32(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

static void write_le32(uint8_t *data, uint32_t value)
{
    data[0] = (uint8_t)value;
    data[1] = (uint8_t)(value >> 8);
    data[2] = (uint8_t)(value >> 16);
    data[3] = (uint8_t)(value >> 24);
}

static uint32_t crc32_ieee(const uint8_t *data, size_t length)
{
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t index = 0; index < length; ++index) {
        crc ^= data[index];
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xEDB88320U & (uint32_t)-(int32_t)(crc & 1U));
        }
    }
    return ~crc;
}

static bool safe_name(const char *name)
{
    if (name == NULL || name[0] == '\0') {
        return false;
    }
    size_t length = 0;
    while (length < AIRDROP_FILE_NAME_BYTES && name[length] != '\0') {
        const char value = name[length];
        if (value == '/' || value == '\\') {
            return false;
        }
        ++length;
    }
    if (length == 0 || length >= AIRDROP_FILE_NAME_BYTES) {
        return false;
    }
    return !(length == 1 && name[0] == '.') &&
           !(length == 2 && name[0] == '.' && name[1] == '.');
}

airdrop_file_result_t airdrop_file_meta_encode(
    const airdrop_file_meta_t *meta,
    uint8_t record[AIRDROP_FILE_META_RECORD_BYTES])
{
    if (meta == NULL || record == NULL) {
        return AIRDROP_FILE_ERR_ARGUMENT;
    }
    if (!safe_name(meta->name)) {
        return AIRDROP_FILE_ERR_FORMAT;
    }
    if (meta->size == 0) {
        return AIRDROP_FILE_ERR_SIZE;
    }

    memset(record, 0, AIRDROP_FILE_META_RECORD_BYTES);
    memcpy(record + META_OFFSET_MAGIC, meta_magic, sizeof(meta_magic));
    write_le32(record + META_OFFSET_VERSION, AIRDROP_FILE_META_VERSION);
    write_le32(record + META_OFFSET_FILE_SIZE, meta->size);
    memcpy(record + META_OFFSET_SHA256, meta->sha256, AIRDROP_FILE_SHA256_BYTES);
    size_t name_length = 0;
    while (meta->name[name_length] != '\0') {
        ++name_length;
    }
    memcpy(record + META_OFFSET_NAME, meta->name, name_length);
    write_le32(record + META_OFFSET_CRC32,
               crc32_ieee(record, META_OFFSET_CRC32));
    return AIRDROP_FILE_OK;
}

airdrop_file_result_t airdrop_file_meta_decode(
    const uint8_t *record, size_t record_bytes, airdrop_file_meta_t *meta)
{
    if (record == NULL || meta == NULL) {
        return AIRDROP_FILE_ERR_ARGUMENT;
    }
    if (record_bytes < AIRDROP_FILE_META_RECORD_BYTES) {
        return AIRDROP_FILE_ERR_FORMAT;
    }
    if (memcmp(record + META_OFFSET_MAGIC, meta_magic, sizeof(meta_magic)) != 0) {
        return AIRDROP_FILE_ERR_FORMAT;
    }
    if (read_le32(record + META_OFFSET_VERSION) != AIRDROP_FILE_META_VERSION) {
        return AIRDROP_FILE_ERR_FORMAT;
    }
    const uint32_t stored_crc = read_le32(record + META_OFFSET_CRC32);
    if (crc32_ieee(record, META_OFFSET_CRC32) != stored_crc) {
        return AIRDROP_FILE_ERR_CRC;
    }
    for (size_t index = META_OFFSET_RESERVED;
         index < AIRDROP_FILE_META_RECORD_BYTES; ++index) {
        if (record[index] != 0) {
            return AIRDROP_FILE_ERR_FORMAT;
        }
    }
    const uint32_t file_size = read_le32(record + META_OFFSET_FILE_SIZE);
    if (file_size == 0) {
        return AIRDROP_FILE_ERR_SIZE;
    }

    airdrop_file_meta_t decoded;
    memset(&decoded, 0, sizeof(decoded));
    const char *stored_name = (const char *)(record + META_OFFSET_NAME);
    size_t name_length = 0;
    while (name_length < AIRDROP_FILE_NAME_BYTES &&
           stored_name[name_length] != '\0') {
        ++name_length;
    }
    if (name_length >= AIRDROP_FILE_NAME_BYTES) {
        return AIRDROP_FILE_ERR_FORMAT;
    }
    memcpy(decoded.name, stored_name, name_length + 1);
    if (!safe_name(decoded.name)) {
        return AIRDROP_FILE_ERR_FORMAT;
    }
    for (size_t index = name_length + 1; index < AIRDROP_FILE_NAME_BYTES; ++index) {
        if (record[META_OFFSET_NAME + index] != 0) {
            return AIRDROP_FILE_ERR_FORMAT;
        }
    }
    decoded.size = file_size;
    memcpy(decoded.sha256, record + META_OFFSET_SHA256,
           AIRDROP_FILE_SHA256_BYTES);
    *meta = decoded;
    return AIRDROP_FILE_OK;
}

airdrop_file_result_t airdrop_file_stream(
    const airdrop_file_meta_t *meta,
    uint8_t *scratch, size_t scratch_size,
    airdrop_file_read_fn read, void *read_context,
    airdrop_file_chunk_fn emit, void *emit_context)
{
    if (meta == NULL || meta->size == 0 || scratch == NULL ||
        scratch_size == 0 || read == NULL || emit == NULL) {
        return AIRDROP_FILE_ERR_ARGUMENT;
    }

    uint32_t offset = 0;
    while (offset < meta->size) {
        size_t length = (size_t)(meta->size - offset);
        if (length > scratch_size) {
            length = scratch_size;
        }
        if (!read(read_context, offset, scratch, length)) {
            return AIRDROP_FILE_ERR_READ;
        }
        if (!emit(emit_context, scratch, length)) {
            return AIRDROP_FILE_ERR_SINK;
        }
        offset += (uint32_t)length;
    }
    return AIRDROP_FILE_OK;
}

const char *airdrop_file_result_name(airdrop_file_result_t result)
{
    switch (result) {
    case AIRDROP_FILE_OK:
        return "ok";
    case AIRDROP_FILE_ERR_ARGUMENT:
        return "argument";
    case AIRDROP_FILE_ERR_FORMAT:
        return "format";
    case AIRDROP_FILE_ERR_CRC:
        return "crc";
    case AIRDROP_FILE_ERR_SIZE:
        return "size";
    case AIRDROP_FILE_ERR_READ:
        return "read";
    case AIRDROP_FILE_ERR_SINK:
        return "sink";
    default:
        return "unknown";
    }
}
