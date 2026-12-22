#include "airdrop_storage.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_partition.h"

static const char *TAG = "airdrop_storage";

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
    const esp_partition_t *partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "storage");
    if (partition == NULL) {
        ESP_LOGE(TAG, "STORAGE-INIT result=partition_missing label=storage");
        return ESP_ERR_NOT_FOUND;
    }
    if (partition->size < 65536U) {
        ESP_LOGE(TAG, "STORAGE-INIT result=too_small size=%u", (unsigned)partition->size);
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
        if (declared_size == 0 || declared_size > partition->size ||
            strlen(base) >= sizeof(sink->name)) {
            sink->failed = true;
            return false;
        }
        const size_t erase_bytes =
            (declared_size + partition->erase_size - 1U) &
            ~(partition->erase_size - 1U);
        if (erase_bytes == 0 || erase_bytes > partition->size ||
            esp_partition_erase_range(partition, 0, erase_bytes) != ESP_OK) {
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
        if (esp_partition_write(partition, sink->received, data, len) != ESP_OK ||
            psa_hash_update(&sink->hash, data, len) != PSA_SUCCESS) {
            ESP_LOGE(TAG, "STORAGE-FILE-WRITE failed offset=%u len=%u",
                     (unsigned)sink->received, (unsigned)len);
            sink->failed = true;
            return false;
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
    return ESP_OK;
}
