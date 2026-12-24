#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    uint8_t channel;
    // "auto" selects the strongest observed valid AWDL MIF peer; otherwise a
    // colon-separated 6-byte MAC address restricts probing to that peer.
    const char *target_mac;
    uint32_t max_groups;
} awdl_echo_config_t;

typedef struct {
    unsigned groups;
    unsigned mif_ok;
    unsigned ns_ok;
    unsigned echo_ok;
    unsigned driver_failed;
    unsigned valid_mifs;
    unsigned rx_data_frames;
    unsigned rx_ipv6_frames;
    unsigned echo_replies;
    unsigned neighbor_advertisements;
    int last_error;
} awdl_echo_counts_t;

esp_err_t awdl_echo_start(const awdl_echo_config_t *config, const uint8_t self_mac[6]);

// Called from the Wi-Fi receive task for each management or data frame without
// its trailing FCS. Must be cheap: MIF parsing and data inspection only.
void awdl_echo_observe_rx(const uint8_t *frame, size_t length, int rssi, uint64_t observed_us);

// Wake the window-gated netif TX drain task (ESP32Drop cadence-style drain).
// Called by awdl_netif when lwIP queues a frame; cheap and ISR/task safe.
void awdl_echo_notify_tx_ready(void);

void awdl_echo_take_counts(awdl_echo_counts_t *counts);

// Periodic anonymous mDNS announcement, called by the ESP32Drop cadence when
// its awdl_tick says an announce may ride the MIF we just sent. Returns an
// error when advertising is disabled or the shared frame buffer is busy.
esp_err_t awdl_echo_send_announcement(void);
