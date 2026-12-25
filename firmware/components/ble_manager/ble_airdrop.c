#include "ble_airdrop.h"

#include <limits.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

static const char *TAG = "ble_airdrop";
static uint8_t manufacturer_data[22];
static uint32_t advertisement_ms;
static bool host_started;
static bool advertising;
static volatile bool host_synced;
static volatile bool stopping;
static volatile uint32_t advertisement_generation;
static volatile int64_t advertisement_deadline_us;

static int gap_event(struct ble_gap_event *event, void *context)
{
    (void)context;
    if (event->type == BLE_GAP_EVENT_ADV_COMPLETE) {
        advertising = false;
        ESP_LOGI(TAG, "AirDrop BLE advertisement complete reason=%d",
                 event->adv_complete.reason);
    }
    return 0;
}

static int start_advertising(void)
{
    uint8_t own_address_type = 0;
    int result = ble_hs_id_infer_auto(0, &own_address_type);
    if (result != 0) {
        ESP_LOGE(TAG, "cannot infer BLE address type rc=%d", result);
        return result;
    }
    struct ble_hs_adv_fields fields;
    memset(&fields, 0, sizeof(fields));
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.mfg_data = manufacturer_data;
    fields.mfg_data_len = sizeof(manufacturer_data);
    result = ble_gap_adv_set_fields(&fields);
    if (result != 0) {
        ESP_LOGE(TAG, "cannot set AirDrop BLE fields rc=%d", result);
        return result;
    }
    struct ble_gap_adv_params parameters;
    memset(&parameters, 0, sizeof(parameters));
    parameters.conn_mode = BLE_GAP_CONN_MODE_NON;
    parameters.disc_mode = BLE_GAP_DISC_MODE_GEN;
    result = ble_gap_adv_start(own_address_type, NULL, (int32_t)advertisement_ms,
                               &parameters, gap_event, NULL);
    if (result != 0) {
        ESP_LOGE(TAG, "cannot start AirDrop BLE advertisement rc=%d", result);
        return result;
    }
    advertising = true;
    ESP_LOGI(TAG, "advertising Apple AirDrop Everyone profile for %lu ms: "
                  "mfg_len=%u company=004c type=05 version=1 hashes=zero",
             (unsigned long)advertisement_ms, (unsigned)sizeof(manufacturer_data));
    return 0;
}

static void on_sync(void)
{
    host_synced = true;
    (void)start_advertising();
}

static void host_task(void *context)
{
    (void)context;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

// The wake hint is only useful while the Sender is discovering. Once the
// advertisement window has elapsed, stop NimBLE and release the controller
// (including its internal RAM and radio time) so the Receiver has the same
// AWDL environment as in Receiver-only builds. The next Sender attempt
// re-initializes the controller on demand.
static void cleanup_task(void *context)
{
    (void)context;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(100));
        if (!host_started || !host_synced || stopping) {
            continue;
        }
        const int64_t now = esp_timer_get_time();
        if (now < advertisement_deadline_us) {
            continue;
        }
        const uint32_t generation = advertisement_generation;
        stopping = true;
        if (advertising) {
            (void)ble_gap_adv_stop();
            advertising = false;
        }
        ESP_LOGI(TAG, "AirDrop BLE wake window elapsed, releasing controller");
        const int stop_result = nimble_port_stop();
        // The host task calls nimble_port_freertos_deinit() after run()
        // returns; give it a moment to delete itself before freeing host data.
        vTaskDelay(pdMS_TO_TICKS(100));
        const esp_err_t deinit_result = nimble_port_deinit();
        host_started = false;
        host_synced = false;
        stopping = false;
        ESP_LOGI(TAG, "AirDrop BLE cleanup stop=%d deinit=%s generation=%u",
                 stop_result, esp_err_to_name(deinit_result), (unsigned)generation);
        vTaskDelete(NULL);
    }
}

esp_err_t ble_airdrop_start(uint32_t duration_ms)
{
    if (duration_ms == 0 || duration_ms > INT32_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    advertisement_ms = duration_ms;
    if (host_started) {
        if (stopping) {
            // A previous cleanup is in flight; wait briefly for it to finish
            // so the controller can be initialized cleanly again.
            for (unsigned wait = 0; wait < 30 && host_started; ++wait) {
                vTaskDelay(pdMS_TO_TICKS(50));
            }
            if (host_started) {
                return ESP_ERR_INVALID_STATE;
            }
        } else {
            advertisement_deadline_us =
                esp_timer_get_time() + (int64_t)duration_ms * 1000LL;
            ++advertisement_generation;
            if (!host_synced) {
                // The pending sync callback will use the updated duration.
                return ESP_OK;
            }
            if (advertising) {
                (void)ble_gap_adv_stop();
                advertising = false;
            }
            const int rc = start_advertising();
            if (rc != 0) {
                ESP_LOGW(TAG, "cannot re-trigger AirDrop BLE advertisement rc=%d", rc);
                return ESP_FAIL;
            }
            ESP_LOGI(TAG, "AirDrop BLE wake re-triggered for %lu ms",
                     (unsigned long)advertisement_ms);
            return ESP_OK;
        }
    }
    if (host_started) {
        return ESP_ERR_INVALID_STATE;
    }
    advertisement_deadline_us =
        esp_timer_get_time() + (int64_t)duration_ms * 1000LL;
    ++advertisement_generation;
    // Company ID 0x004c (little endian), Continuity type 0x05, body length 18,
    // eight zero bytes, version 1, four zero AirDrop short hashes and one
    // trailing zero byte: 22 bytes of manufacturer data in a legacy ADV_IND.
    memset(manufacturer_data, 0, sizeof(manufacturer_data));
    manufacturer_data[0] = 0x4c;
    manufacturer_data[1] = 0x00;
    manufacturer_data[2] = 0x05;
    manufacturer_data[3] = 0x12;
    manufacturer_data[12] = 0x01;
    esp_err_t result = nimble_port_init();
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "NimBLE initialization failed: %s", esp_err_to_name(result));
        return result;
    }
    ble_hs_cfg.sync_cb = on_sync;
    host_synced = false;
    stopping = false;
    host_started = true;
    nimble_port_freertos_init(host_task);
    if (xTaskCreate(cleanup_task, "ble_cleanup", 2560, NULL, 2, NULL) != pdPASS) {
        ESP_LOGE(TAG, "cannot start BLE cleanup task");
    }
    return ESP_OK;
}
