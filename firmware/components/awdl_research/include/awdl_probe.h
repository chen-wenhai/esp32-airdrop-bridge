#pragma once

#include <stdint.h>

#include "esp_err.h"

typedef struct {
    // Address the probe frames are sent to. Broadcast reaches any listener.
    uint8_t destination[6];
    // Local interface address echoed into the source and BSSID slots.
    uint8_t local_mac[6];
    uint32_t period_ms;
    uint8_t channel;
} awdl_probe_config_t;

typedef struct {
    unsigned built;
    unsigned sent;
    unsigned failed;
    // Last non-OK driver result, so a rejected frame is visible on the console.
    int last_error;
    uint32_t last_phy_tx_time;
} awdl_probe_counts_t;

// Requires an initialized Wi-Fi driver in station or AP mode; the caller owns
// mode, channel, and promiscuous setup. Sends one AWDL PSF per period.
esp_err_t awdl_probe_start(const awdl_probe_config_t *config);

// Returns the delta since the previous call and resets the counters.
void awdl_probe_take_counts(awdl_probe_counts_t *counts);
