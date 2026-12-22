#pragma once

#include <stdint.h>

// Optional unified Wi-Fi/AWDL transmit sequence allocator.
// Used only when CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE is enabled. Every
// radio data frame built by echo_task, the mDNS responder and awdl_netif then
// takes its sequence numbers from this single lock-protected source, so TX
// scheduling comparisons do not also change sequence namespaces.

void awdl_txseq_reset(uint16_t wifi_start, uint16_t awdl_start);

// Serializes sequence reservation with the radio submission so two tasks
// cannot put frames on air in a different order than the numbers they
// reserved. Used only by unified-sequence builds; callers never nest it.
void awdl_txseq_lock(void);
void awdl_txseq_unlock(void);

// Atomically reserves one Wi-Fi sequence and one AWDL sequence.
void awdl_txseq_next_pair(uint16_t *wifi_sequence, uint16_t *awdl_sequence);

// Reserves only a Wi-Fi sequence (used by MIF action frames, which carry no
// AWDL data sequence field).
uint16_t awdl_txseq_next_wifi(void);
