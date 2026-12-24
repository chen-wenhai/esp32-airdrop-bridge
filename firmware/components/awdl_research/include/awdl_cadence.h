#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    bool started;
    bool gauge_locked;
    bool pll_locked;
    bool have_selection;
    bool have_lock;
    uint16_t ch6_mask;
    uint16_t chanseq_mask;
    int8_t ch6_slot;
    int selected_idx;
    uint8_t selected_addr[6];
    uint16_t cur_aw_seq;
    uint32_t master_counter;
    uint32_t gauge_health;
    uint32_t gauge_frames;
    uint32_t gauge_skip;
    int32_t gauge_rate_ppb;
    uint32_t pll_n;
    uint32_t pll_outliers;
    uint32_t pll_n_relock;
    float drift_ppm;
    float wander_us;
    uint32_t rx_actions;
    uint32_t rx_drops;
    uint32_t rx_psf;
    uint32_t rx_mif;
    uint32_t peers_used;
    uint32_t tick_mif;
    uint32_t tick_mif_late;
    uint32_t tick_late_us_max;
    uint32_t tick_runs;
    uint32_t tick_runs_served;
    uint32_t mif_tx_ok;
    uint32_t mif_tx_err;
    uint32_t drain_calls;
    uint32_t drain_frames;
    int32_t last_mif_err;
    int64_t next_wake_us;
    int64_t last_mif_us;
} awdl_cadence_status_t;

bool awdl_cadence_started(void);
bool awdl_cadence_ready(void);
esp_err_t awdl_cadence_start(const uint8_t own_mac[6], const char *instance);
void awdl_cadence_observe_action(const uint8_t *frame, size_t length, int rssi,
                                 uint32_t rx_ts, int64_t rx_now_us);
void awdl_cadence_notify_tx(void);
void awdl_cadence_get_status(awdl_cadence_status_t *out);
void awdl_cadence_log_status(void);
