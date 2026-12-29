#pragma once

#include <stdint.h>
#include "esp_err.h"

// Starts a bounded, non-connectable legacy BLE advertisement carrying the
// Apple Continuity AirDrop manufacturer data with four zero short hashes.
esp_err_t ble_airdrop_start(uint32_t duration_ms);

// Requests the bounded AirDrop wake advertisement to end early and the
// NimBLE controller/host to be released. The cleanup task performs teardown
// asynchronously (normally within ~100 ms); calling this with no active
// advertisement is a successful no-op. Intended for "peer selected", cancel
// and failure paths so BLE stops sharing the radio before AWDL transfer.
esp_err_t ble_airdrop_stop(void);
