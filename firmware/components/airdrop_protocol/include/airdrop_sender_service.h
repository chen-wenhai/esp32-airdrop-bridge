#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

// Web-driven Sender used by the USB NCM duplex firmware. The selected local
// file is staged transiently in PSRAM (never Flash), then streamed to an
// iPhone receiver over AWDL/TLS. Only one staging or send operation is allowed
// at a time; the receiver relay is likewise gated while a send is active.
#define AIRDROP_SENDER_SERVICE_MAX_FILE_BYTES (4U * 1024U * 1024U)

bool airdrop_sender_service_init(void);

// Stage one local file from the browser. stage_write() is called in order and
// stage_finish() publishes it as ready to send. stage_abort() drops a partial
// staging buffer without disturbing a previously completed transfer.
esp_err_t airdrop_sender_service_stage_begin(uint32_t size, const char *name);
esp_err_t airdrop_sender_service_stage_write(const void *data, size_t length);
esp_err_t airdrop_sender_service_stage_finish(void);
void airdrop_sender_service_stage_abort(void);

// Start the staged file. Returns ESP_ERR_INVALID_STATE when no complete file
// is staged or another send is active, and ESP_ERR_BUSY when a receiver relay
// is using the radio/relay.
esp_err_t airdrop_sender_service_start(void);

// During SENDER_SERVICE_DISCOVERING, choose one of the complete targets listed
// in the status JSON ("targets":[{"id":..,"name":".."}]). The service task
// stops discovery and connects only to this target. Returns ESP_ERR_NOT_FOUND
// when the id is unknown/incomplete and ESP_ERR_INVALID_STATE when no send is
// discovering targets.
esp_err_t airdrop_sender_service_select_target(int target_id);

// True while staging or sending (also used to prevent a concurrent receive).
bool airdrop_sender_service_busy(void);

// Small /api/airdrop-send/status JSON payload.
bool airdrop_sender_service_status_json(char *out, size_t capacity);
