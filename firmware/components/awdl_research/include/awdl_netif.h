#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "awdl_data.h"
#include "sdkconfig.h"

/* Upstream ESP32Drop caps our TX link MTU at the IPv6 minimum 1280, giving a
 * TCP MSS of 1220 and a raw frame of at most 1320 bytes (well below the
 * driver's silent 1500-byte raw-frame ceiling). Peer RX frames may still be
 * up to 1500 IPv6 bytes, so the frame storage is sized for RX, not TX. */
#if CONFIG_BRIDGE_AIRDROP_NETIF_RX_NDP_MTU
#define AWDL_NETIF_MTU 1280
#define AWDL_NETIF_RX_MTU 1500
#else
#define AWDL_NETIF_MTU 1460
#define AWDL_NETIF_RX_MTU AWDL_NETIF_MTU
#endif
#define AWDL_NETIF_MAX_ETHERNET_BYTES (14 + AWDL_NETIF_RX_MTU)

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
    uint32_t tx_done_ok;
    uint32_t tx_done_failed;
    uint32_t tx_retry_queued;
    uint32_t tx_retry_exhausted;
    uint32_t tx_retry_dropped;
    uint32_t tx_multicast_dropped;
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

// E8 same-window post-flight experiment: called by echo_task at the start of
// each synchronized window with the absolute esp_timer deadline of the usable
// send interval. Compiled only with
// CONFIG_BRIDGE_AIRDROP_NETIF_TX_SAME_WINDOW_POST_FLIGHT.
void awdl_netif_set_window_until_us(uint64_t until_us);

awdl_netif_stats_t awdl_netif_stats(void);

// Returns the lwIP interface index of the AWDL netif (used as sin6_scope_id
// for link-local destinations), or -1 when the netif is not ready.
int awdl_netif_get_index(void);

// Copies the AWDL netif's own link-local IPv6 address (network byte order).
bool awdl_netif_local_ipv6(uint8_t address[16]);

// Diagnostics for the AWDL lwIP netif: link/up state and the DAD state of the
// link-local address (0 invalid, 1 tentative, 2 preferred, 3 deprecated).
bool awdl_netif_link_ready(void);
int awdl_netif_ip6_state(void);

// Pre-populates the lwIP ND6 neighbor cache for a link-local peer learned from
// an inbound AWDL frame (for example a receiver's mDNS response). This lets the
// Sender TCP client connect before any inbound TCP exists. Non-link-local
// addresses are ignored.
void awdl_netif_learn_neighbor(const uint8_t ipv6[16], const uint8_t mac[6]);
