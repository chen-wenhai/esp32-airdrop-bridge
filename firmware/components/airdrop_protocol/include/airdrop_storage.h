#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "psa/crypto.h"

typedef struct {
    const void *partition;
    bool started;
    bool failed;
    char name[64];
    size_t declared_size;
    size_t received;
    psa_hash_operation_t hash;
} airdrop_storage_sink_t;

// Initializes the raw storage sink and locates the dedicated appended
// "storage" data partition. No file bytes are written until a sink callback.
esp_err_t airdrop_storage_sink_init(airdrop_storage_sink_t *sink);

// airdrop_upload_sink_fn-compatible callback. AppleDouble "._*" sidecars are
// ignored. One regular main file is accepted; chunks are written immediately
// to the partition, never retained in full in RAM.
bool airdrop_storage_sink_write(void *context, const char *name,
                                size_t declared_size,
                                const uint8_t *data, size_t len);

// Verifies received length and SHA-256 against a fresh readback from flash.
// Logs STORAGE-FILE result=ok/readback=ok and sha256 on success.
esp_err_t airdrop_storage_sink_finish(airdrop_storage_sink_t *sink);
