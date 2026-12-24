#include "airdrop_storage.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_partition.h"

static const char *TAG = "airdrop_storage";

enum {
    STORAGE_DOWNLOAD_CHUNK_BYTES = 1024,
};

static const esp_partition_t *find_storage_partition(void)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                    ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "storage");
}

static size_t metadata_offset(const esp_partition_t *partition)
{
    return (size_t)partition->size - (size_t)partition->erase_size;
}

static const char *safe_basename(const char *name)
{
    if (name == NULL) {
        return NULL;
    }
    if (name[0] == '.' && name[1] == '/') {
        name += 2;
    }
    if (name[0] == '\0' || strchr(name, '/') != NULL || strchr(name, '\\') != NULL ||
        strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return NULL;
    }
    return name;
}

static void digest_hex(const uint8_t digest[32], char out[65])
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < 32; ++i) {
        out[i * 2] = digits[digest[i] >> 4];
        out[i * 2 + 1] = digits[digest[i] & 0x0f];
    }
    out[64] = '\0';
}

esp_err_t airdrop_storage_sink_init(airdrop_storage_sink_t *sink)
{
    if (sink == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(sink, 0, sizeof(*sink));
    const esp_partition_t *partition = find_storage_partition();
    if (partition == NULL) {
        ESP_LOGE(TAG, "STORAGE-INIT result=partition_missing label=storage");
        return ESP_ERR_NOT_FOUND;
    }
    if (partition->size < 65536U || partition->erase_size == 0 ||
        partition->size <= partition->erase_size ||
        (partition->size % partition->erase_size) != 0) {
        ESP_LOGE(TAG, "STORAGE-INIT result=invalid_geometry size=%u erase=%u",
                 (unsigned)partition->size, (unsigned)partition->erase_size);
        return ESP_ERR_INVALID_SIZE;
    }
    sink->partition = partition;
    ESP_LOGI(TAG, "STORAGE-INIT result=ok label=%s offset=0x%lx size=%u sector=%u",
             partition->label, (unsigned long)partition->address,
             (unsigned)partition->size, (unsigned)partition->erase_size);
    return ESP_OK;
}

bool airdrop_storage_sink_write(void *context, const char *name,
                                size_t declared_size,
                                const uint8_t *data, size_t len)
{
    airdrop_storage_sink_t *sink = context;
    if (sink == NULL || sink->failed || sink->partition == NULL || name == NULL ||
        (len != 0 && data == NULL)) {
        return false;
    }
    const char *base = safe_basename(name);
    if (base == NULL) {
        ESP_LOGE(TAG, "STORAGE-FILE result=reject reason=unsafe_name");
        sink->failed = true;
        return false;
    }
    if (base[0] == '.' && base[1] == '_') {
        // AppleDouble metadata sidecar: do not persist and do not claim as user file.
        return true;
    }
    const esp_partition_t *partition = (const esp_partition_t *)sink->partition;
    if (!sink->started) {
        const size_t data_capacity = metadata_offset(partition);
        if (declared_size == 0 || declared_size > data_capacity ||
            strlen(base) >= sizeof(sink->name)) {
            sink->failed = true;
            return false;
        }
        const size_t erase_bytes =
            (declared_size + partition->erase_size - 1U) &
            ~(partition->erase_size - 1U);
        if (erase_bytes == 0 || erase_bytes > data_capacity) {
            ESP_LOGE(TAG, "STORAGE-FILE result=reject reason=overlaps_metadata declared=%u",
                     (unsigned)declared_size);
            sink->failed = true;
            return false;
        }
        // Invalidate any prior catalog before touching the data slot so a
        // failed or in-progress upload can never be advertised as downloadable.
        if (esp_partition_erase_range(partition, data_capacity,
                                      partition->erase_size) != ESP_OK) {
            ESP_LOGE(TAG, "STORAGE-META result=erase_failed stage=invalidate");
            sink->failed = true;
            return false;
        }
        ESP_LOGI(TAG, "STORAGE-META result=invalidated offset=0x%x size=%u",
                 (unsigned)data_capacity, (unsigned)partition->erase_size);
        if (esp_partition_erase_range(partition, 0, erase_bytes) != ESP_OK) {
            ESP_LOGE(TAG, "STORAGE-FILE result=erase_failed bytes=%u", (unsigned)erase_bytes);
            sink->failed = true;
            return false;
        }
        memset(sink->name, 0, sizeof(sink->name));
        memcpy(sink->name, base, strlen(base));
        sink->declared_size = declared_size;
        sink->received = 0;
        memset(&sink->hash, 0, sizeof(sink->hash));
        if (psa_crypto_init() != PSA_SUCCESS ||
            psa_hash_setup(&sink->hash, PSA_ALG_SHA_256) != PSA_SUCCESS) {
            sink->failed = true;
            return false;
        }
        sink->started = true;
        ESP_LOGI(TAG, "STORAGE-FILE-START name=\"%s\" declared=%u erase=%u",
                 sink->name, (unsigned)declared_size, (unsigned)erase_bytes);
    } else if (strcmp(sink->name, base) != 0) {
        ESP_LOGE(TAG, "STORAGE-FILE result=reject reason=multiple_main_files");
        sink->failed = true;
        return false;
    }
    if (len > sink->declared_size - sink->received) {
        sink->failed = true;
        return false;
    }
    if (len != 0) {
        /* The upload workspace now lives in PSRAM. Copy each slice through a
         * small internal-RAM bounce buffer before the flash write and hash
         * update so neither driver depends on PSRAM DMA/access semantics. */
        uint8_t scratch[512];
        size_t offset = 0;
        while (offset < len) {
            const size_t chunk = len - offset < sizeof(scratch)
                                     ? len - offset : sizeof(scratch);
            memcpy(scratch, data + offset, chunk);
            if (esp_partition_write(partition, sink->received + offset, scratch, chunk) !=
                    ESP_OK ||
                psa_hash_update(&sink->hash, scratch, chunk) != PSA_SUCCESS) {
                ESP_LOGE(TAG, "STORAGE-FILE-WRITE failed offset=%u len=%u",
                         (unsigned)(sink->received + offset), (unsigned)chunk);
                sink->failed = true;
                return false;
            }
            offset += chunk;
        }
    }
    sink->received += len;
    return true;
}

esp_err_t airdrop_storage_sink_finish(airdrop_storage_sink_t *sink)
{
    if (sink == NULL || sink->failed || !sink->started || sink->partition == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    const esp_partition_t *partition = (const esp_partition_t *)sink->partition;
    uint8_t write_digest[32] = {0};
    size_t digest_length = 0;
    if (psa_hash_finish(&sink->hash, write_digest, sizeof(write_digest),
                        &digest_length) != PSA_SUCCESS ||
        digest_length != sizeof(write_digest)) {
        return ESP_FAIL;
    }
    if (sink->received != sink->declared_size) {
        ESP_LOGW(TAG, "STORAGE-FILE result=length_mismatch name=\"%s\" declared=%u received=%u",
                 sink->name, (unsigned)sink->declared_size, (unsigned)sink->received);
        return ESP_ERR_INVALID_SIZE;
    }
    psa_hash_operation_t read_hash;
    memset(&read_hash, 0, sizeof(read_hash));
    if (psa_hash_setup(&read_hash, PSA_ALG_SHA_256) != PSA_SUCCESS) {
        return ESP_FAIL;
    }
    uint8_t buffer[256];
    size_t offset = 0;
    while (offset < sink->received) {
        const size_t chunk = sink->received - offset < sizeof(buffer)
                                 ? sink->received - offset : sizeof(buffer);
        if (esp_partition_read(partition, offset, buffer, chunk) != ESP_OK ||
            psa_hash_update(&read_hash, buffer, chunk) != PSA_SUCCESS) {
            (void)psa_hash_abort(&read_hash);
            return ESP_FAIL;
        }
        offset += chunk;
    }
    uint8_t read_digest[32] = {0};
    digest_length = 0;
    if (psa_hash_finish(&read_hash, read_digest, sizeof(read_digest),
                        &digest_length) != PSA_SUCCESS ||
        digest_length != sizeof(read_digest) ||
        memcmp(write_digest, read_digest, sizeof(write_digest)) != 0) {
        ESP_LOGE(TAG, "STORAGE-FILE result=readback_hash_mismatch name=\"%s\"",
                 sink->name);
        return ESP_ERR_INVALID_CRC;
    }
    char hex[65];
    digest_hex(read_digest, hex);
    ESP_LOGI(TAG, "STORAGE-FILE result=ok name=\"%s\" bytes=%u sha256=%s readback=ok",
             sink->name, (unsigned)sink->received, hex);
    if (sink->received > UINT32_MAX) {
        return ESP_ERR_INVALID_SIZE;
    }

    // Publish the small catalog record only after data length/hash checks.
    airdrop_file_meta_t meta;
    memset(&meta, 0, sizeof(meta));
    const size_t name_length = strlen(sink->name);
    if (name_length >= sizeof(meta.name)) {
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(meta.name, sink->name, name_length + 1);
    meta.size = (uint32_t)sink->received;
    memcpy(meta.sha256, read_digest, sizeof(meta.sha256));
    uint8_t record[AIRDROP_FILE_META_RECORD_BYTES];
    if (airdrop_file_meta_encode(&meta, record) != AIRDROP_FILE_OK) {
        ESP_LOGE(TAG, "STORAGE-META result=encode_failed name=\"%s\"", sink->name);
        return ESP_FAIL;
    }
    const size_t meta_offset = metadata_offset(partition);
    if (esp_partition_write(partition, meta_offset, record, sizeof(record)) != ESP_OK) {
        (void)esp_partition_erase_range(partition, meta_offset, partition->erase_size);
        ESP_LOGE(TAG, "STORAGE-META result=write_failed offset=0x%x",
                 (unsigned)meta_offset);
        return ESP_FAIL;
    }
    uint8_t record_readback[AIRDROP_FILE_META_RECORD_BYTES];
    if (esp_partition_read(partition, meta_offset, record_readback,
                           sizeof(record_readback)) != ESP_OK ||
        memcmp(record, record_readback, sizeof(record)) != 0) {
        (void)esp_partition_erase_range(partition, meta_offset, partition->erase_size);
        ESP_LOGE(TAG, "STORAGE-META result=readback_failed offset=0x%x",
                 (unsigned)meta_offset);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "STORAGE-META result=ok name=\"%s\" bytes=%u sha256=%s offset=0x%x",
             meta.name, (unsigned)meta.size, hex, (unsigned)meta_offset);
    return ESP_OK;
}

esp_err_t airdrop_storage_get_file(airdrop_file_meta_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const esp_partition_t *partition = find_storage_partition();
    if (partition == NULL || partition->erase_size == 0 ||
        partition->size <= partition->erase_size) {
        return ESP_ERR_NOT_FOUND;
    }
    const size_t meta_offset = metadata_offset(partition);
    uint8_t record[AIRDROP_FILE_META_RECORD_BYTES];
    if (esp_partition_read(partition, meta_offset, record, sizeof(record)) != ESP_OK) {
        return ESP_FAIL;
    }
    airdrop_file_meta_t meta;
    if (airdrop_file_meta_decode(record, sizeof(record), &meta) != AIRDROP_FILE_OK) {
        return ESP_ERR_NOT_FOUND;
    }
    if (meta.size > meta_offset) {
        ESP_LOGW(TAG, "STORAGE-CATALOG result=reject reason=size_exceeds_data_slot size=%u",
                 (unsigned)meta.size);
        return ESP_ERR_INVALID_SIZE;
    }
    *out = meta;
    return ESP_OK;
}

typedef struct {
    const esp_partition_t *partition;
    psa_hash_operation_t *hash;
    size_t data_limit;
} storage_read_context_t;

static bool storage_read_block(void *context, uint32_t offset,
                               uint8_t *out, size_t length)
{
    storage_read_context_t *read = context;
    if (offset > read->data_limit || length > read->data_limit - offset) {
        return false;
    }
    return esp_partition_read(read->partition, offset, out, length) == ESP_OK &&
           psa_hash_update(read->hash, out, length) == PSA_SUCCESS;
}

esp_err_t airdrop_storage_stream_file(const airdrop_file_meta_t *meta,
                                      airdrop_file_chunk_fn emit,
                                      void *emit_context)
{
    if (meta == NULL || emit == NULL || meta->size == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    const esp_partition_t *partition = find_storage_partition();
    if (partition == NULL || partition->erase_size == 0 ||
        partition->size <= partition->erase_size) {
        return ESP_ERR_NOT_FOUND;
    }
    const size_t data_limit = metadata_offset(partition);
    if (meta->size > data_limit) {
        return ESP_ERR_INVALID_SIZE;
    }
    psa_hash_operation_t hash;
    memset(&hash, 0, sizeof(hash));
    if (psa_crypto_init() != PSA_SUCCESS ||
        psa_hash_setup(&hash, PSA_ALG_SHA_256) != PSA_SUCCESS) {
        ESP_LOGE(TAG, "STORAGE-DOWNLOAD result=hash_init_failed name=\"%s\"", meta->name);
        return ESP_FAIL;
    }
    storage_read_context_t context = {
        .partition = partition,
        .hash = &hash,
        .data_limit = data_limit,
    };
    uint8_t scratch[STORAGE_DOWNLOAD_CHUNK_BYTES];
    const airdrop_file_result_t streamed =
        airdrop_file_stream(meta, scratch, sizeof(scratch),
                            storage_read_block, &context, emit, emit_context);
    if (streamed != AIRDROP_FILE_OK) {
        (void)psa_hash_abort(&hash);
        ESP_LOGW(TAG, "STORAGE-DOWNLOAD result=%s name=\"%s\" bytes=%u",
                 airdrop_file_result_name(streamed), meta->name,
                 (unsigned)meta->size);
        return streamed == AIRDROP_FILE_ERR_SINK ? ESP_ERR_INVALID_RESPONSE : ESP_FAIL;
    }
    uint8_t digest[32] = {0};
    size_t digest_length = 0;
    if (psa_hash_finish(&hash, digest, sizeof(digest), &digest_length) != PSA_SUCCESS ||
        digest_length != sizeof(digest) ||
        memcmp(digest, meta->sha256, sizeof(digest)) != 0) {
        ESP_LOGE(TAG, "STORAGE-DOWNLOAD result=sha256_mismatch name=\"%s\" bytes=%u",
                 meta->name, (unsigned)meta->size);
        return ESP_ERR_INVALID_CRC;
    }
    char hex[65];
    digest_hex(digest, hex);
    ESP_LOGI(TAG, "STORAGE-DOWNLOAD result=ok name=\"%s\" bytes=%u sha256=%s",
             meta->name, (unsigned)meta->size, hex);
    return ESP_OK;
}
