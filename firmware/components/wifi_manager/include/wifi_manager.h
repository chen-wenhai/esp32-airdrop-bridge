#pragma once

#include <stdint.h>
#include "esp_err.h"

esp_err_t wifi_manager_start_ap(const char *ssid, const char *password, uint8_t channel);
esp_err_t wifi_manager_ap_clients(unsigned *count);
esp_err_t wifi_manager_start_passive_rx(uint8_t channel);
void wifi_manager_log_rx_counts(void);
