#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "psa/crypto.h"
#include "airdrop_download.h"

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

// Returns the metadata committed by the last fully verified upload. A new
// upload invalidates the record before touching file data; a fresh record is
// written only after length and readback SHA-256 checks pass.
esp_err_t airdrop_storage_get_file(airdrop_file_meta_t *out);

// Streams meta->size bytes from the raw storage data slot in bounded chunks
// through emit, recomputes SHA-256 while reading and verifies it against the
// committed metadata at the end. Returns an error if emit stops early or the
// contents no longer match. Caller should discard a partially delivered file.
esp_err_t airdrop_storage_stream_file(const airdrop_file_meta_t *meta,
                                      airdrop_file_chunk_fn emit,
                                      void *emit_context);
