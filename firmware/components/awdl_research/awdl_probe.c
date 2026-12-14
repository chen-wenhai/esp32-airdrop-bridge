#include "awdl_probe.h"

#include <string.h>

#include "awdl_frame.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "awdl_probe";

enum {
    // ESP-IDF rejects raw frames outside 24 to 1500 bytes.
    PROBE_FRAME_MIN = 24,
    PROBE_TASK_STACK = 3072,
    PROBE_TASK_PRIORITY = 4,
    PROBE_MIN_PERIOD_MS = 10,
};

static portMUX_TYPE probe_lock = portMUX_INITIALIZER_UNLOCKED;
static awdl_probe_counts_t probe_counts;
static awdl_probe_config_t probe_config;

static void record_result(esp_err_t result, uint32_t phy_tx_time)
{
    portENTER_CRITICAL(&probe_lock);
    ++probe_counts.built;
    if (result == ESP_OK) {
        ++probe_counts.sent;
        probe_counts.last_phy_tx_time = phy_tx_time;
    } else {
        ++probe_counts.failed;
        probe_counts.last_error = (int)result;
    }
    portEXIT_CRITICAL(&probe_lock);
}

static void send_probe(uint16_t sequence, uint32_t phy_tx_time)
{
    uint8_t buffer[AWDL_ACTION_FRAME_MAX];
    awdl_action_frame_t action;
    memset(&action, 0, sizeof(action));
    // The action frame echoes the local interface address in both the source
    // and BSSID slots; the destination is caller supplied.
    memcpy(action.source, probe_config.local_mac, sizeof(action.source));
    memcpy(action.bssid, probe_config.local_mac, sizeof(action.bssid));
    memcpy(action.destination, probe_config.destination, sizeof(action.destination));
    action.phy_tx_time = phy_tx_time;
    action.target_tx_time = phy_tx_time;
    action.tx_down_counter = sequence;
    action.aw_period_tu = 16;
    action.action_period_tu = 110;
    action.next_aw_sequence = sequence;
    action.subtype = AWDL_SUBTYPE_PSF;
    action.next_aw_channel = probe_config.channel;
    action.master_channel = probe_config.channel;

    const size_t length = awdl_action_build(&action, buffer, sizeof(buffer));
    if (length < PROBE_FRAME_MIN) {
        record_result(ESP_ERR_INVALID_SIZE, phy_tx_time);
        return;
    }
    // A station that never connected may pass either sequence setting. Keep the
    // driver sequence enabled so the call stays valid after any future join.
    record_result(esp_wifi_80211_tx(WIFI_IF_STA, buffer, (int)length, true), phy_tx_time);
}

static void probe_task(void *argument)
{
    (void)argument;
    uint16_t sequence = 0;
    while (true) {
        send_probe(sequence, (uint32_t)esp_timer_get_time());
        ++sequence;
        vTaskDelay(pdMS_TO_TICKS(probe_config.period_ms));
    }
}

esp_err_t awdl_probe_start(const awdl_probe_config_t *config)
{
    if (!config || config->period_ms == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    probe_config = *config;
    if (probe_config.period_ms < PROBE_MIN_PERIOD_MS) {
        probe_config.period_ms = PROBE_MIN_PERIOD_MS;
    }
    const BaseType_t created = xTaskCreate(probe_task, "awdl_probe", PROBE_TASK_STACK,
                                           NULL, PROBE_TASK_PRIORITY, NULL);
    if (created != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "probe period=%u ms channel=%u", (unsigned)probe_config.period_ms,
             (unsigned)probe_config.channel);
    return ESP_OK;
}

void awdl_probe_take_counts(awdl_probe_counts_t *counts)
{
    portENTER_CRITICAL(&probe_lock);
    *counts = probe_counts;
    probe_counts = (awdl_probe_counts_t){0};
    portEXIT_CRITICAL(&probe_lock);
}
