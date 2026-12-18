#pragma once

#include <stdint.h>
#include "esp_err.h"

// Starts a bounded, non-connectable legacy BLE advertisement carrying the
// Apple Continuity AirDrop manufacturer data with four zero short hashes.
esp_err_t ble_airdrop_start(uint32_t duration_ms);
