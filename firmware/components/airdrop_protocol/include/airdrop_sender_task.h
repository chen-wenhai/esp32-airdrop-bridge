#pragma once

#include "airdrop_advert.h"

// Minimal ESP32 Sender lab task (ESP32 -> iPhone): waits for mDNS responses
// collected by awdl_echo (observe hook), selects a complete _airdrop._tcp
// receiver endpoint, connects a TCP socket over the existing AWDL netif,
// performs the mbedTLS client handshake and runs Ask -> Upload with a tiny
// embedded PNG payload. Enabled only by CONFIG_BRIDGE_AIRDROP_SENDER.

void airdrop_sender_task_start(void);

// Called from awdl_echo's mDNS receive path for every parsed response message.
void airdrop_sender_observe_mdns(const airdrop_mdns_message_t *message);
