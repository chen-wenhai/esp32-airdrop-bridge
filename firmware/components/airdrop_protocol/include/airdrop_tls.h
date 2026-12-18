#pragma once

#include <stdint.h>

#include "esp_err.h"

// Starts a bounded, single-connection-at-a-time TLS listener on the dedicated
// AWDL netif's IPv6 link-local address. The lab certificate is self-signed and
// is not an Apple identity. Only an anonymous /Discover exchange is supported;
// /Ask, /Upload and file writes are intentionally absent.
esp_err_t airdrop_tls_listener_start(uint16_t port);
