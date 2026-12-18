#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "awdl_data.h"

#define AWDL_NETIF_MTU 1460
#define AWDL_NETIF_MAX_ETHERNET_BYTES (14 + AWDL_NETIF_MTU)

typedef struct {
    uint32_t tx_enqueued;
    uint32_t tx_queue_dropped;
    uint32_t tx_build_failed;
    uint32_t tx_radio_ok;
    uint32_t tx_radio_failed;
    uint32_t rx_filtered;
    uint32_t rx_queue_dropped;
    uint32_t rx_injected;
    uint32_t rx_inject_failed;
    uint32_t neighbors_added;
    uint32_t neighbors_refreshed;
    uint32_t neighbor_failed;
} awdl_netif_stats_t;

// Creates a dedicated Ethernet-shaped ESP-NETIF for AWDL and its bounded RX/TX
// queues. Must be called after esp_netif_init(); start it before awdl_echo_start
// so inbound frames can be handed to lwIP as soon as a peer appears.
esp_err_t awdl_netif_start(const uint8_t self_mac[6]);
bool awdl_netif_is_started(void);

// Non-blocking; called from the Wi-Fi receive callback for an already decoded
// AWDL data frame. Only directed IPv6/TCP packets addressed to our link-local
// address are handed to lwIP.
void awdl_netif_receive(const awdl_data_t *data);

// Called from the echo task at each synchronized channel-6 window. Drains at
// most maximum_frames frames from lwIP's bounded TX queue, wraps each one in
// AWDL and submits it to the radio. Returns the number of frames drained.
// Compiled only for CONFIG_BRIDGE_AIRDROP_NETIF_TX_BATCH.
size_t awdl_netif_flush_tx(const uint8_t self_mac[6], uint16_t *wifi_sequence,
                           uint16_t *awdl_sequence, size_t maximum_frames);

// Opens a bounded immediate-transmit window. Compiled only for
// CONFIG_BRIDGE_AIRDROP_NETIF_TX_GATED; called from the echo task at each
// synchronized channel-6 window.
void awdl_netif_open_window(uint32_t duration_ms);

awdl_netif_stats_t awdl_netif_stats(void);
