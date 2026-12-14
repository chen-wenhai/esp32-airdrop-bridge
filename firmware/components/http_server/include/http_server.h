#pragma once

#include "esp_err.h"

typedef esp_err_t (*bridge_http_ap_clients_fn)(unsigned *clients);

/* Pass NULL when serving over USB. */
esp_err_t bridge_http_server_start(bridge_http_ap_clients_fn ap_clients);
