#include "ble_airdrop.h"

#include <limits.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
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
static bool host_synced;
static bool stopping;
static bool wake_cancelled;
static uint32_t advertisement_generation;
static int64_t advertisement_deadline_us;
static SemaphoreHandle_t state_lock;
static SemaphoreHandle_t lifecycle_lock;

static int gap_event(struct ble_gap_event *event, void *context)
{
    (void)context;
    if (event->type == BLE_GAP_EVENT_ADV_COMPLETE) {
        if (state_lock != NULL) {
            xSemaphoreTake(state_lock, portMAX_DELAY);
            advertising = false;
            xSemaphoreGive(state_lock);
        }
        ESP_LOGI(TAG, "AirDrop BLE advertisement complete reason=%d",
                 event->adv_complete.reason);
    }
    return 0;
}

static int start_advertising(void)
{
    uint32_t duration_ms = 0;
    if (state_lock != NULL) {
        xSemaphoreTake(state_lock, portMAX_DELAY);
        duration_ms = advertisement_ms;
        xSemaphoreGive(state_lock);
    }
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
    result = ble_gap_adv_start(own_address_type, NULL, (int32_t)duration_ms,
                               &parameters, gap_event, NULL);
    if (result != 0) {
        ESP_LOGE(TAG, "cannot start AirDrop BLE advertisement rc=%d", result);
        return result;
    }
    bool stop_now = false;
    if (state_lock != NULL) {
        xSemaphoreTake(state_lock, portMAX_DELAY);
        if (stopping) {
            stop_now = true;
        } else {
            advertising = true;
        }
        xSemaphoreGive(state_lock);
    }
    if (stop_now) {
        // cleanup_task set stopping=true while this start was in flight. The
        // state lock closes the race: either cleanup sees advertising=true
        // and stops it, or we observe stopping here and stop it ourselves.
        (void)ble_gap_adv_stop();
        return 0;
    }
    ESP_LOGI(TAG, "advertising Apple AirDrop Everyone profile for %lu ms: "
                  "mfg_len=%u company=004c type=05 version=1 hashes=zero",
             (unsigned long)duration_ms, (unsigned)sizeof(manufacturer_data));
    return 0;
}

static void on_sync(void)
{
    bool should_advertise = false;
    if (state_lock != NULL) {
        xSemaphoreTake(state_lock, portMAX_DELAY);
        host_synced = true;
        should_advertise = host_started && !stopping && !wake_cancelled;
        xSemaphoreGive(state_lock);
    }
    if (should_advertise) {
        (void)start_advertising();
    }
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
        if (lifecycle_lock == NULL || state_lock == NULL) {
            continue;
        }
        // Serialize the whole controller teardown with ble_airdrop_start().
        // Callbacks only take state_lock (never lifecycle_lock), so waiting
        // for the NimBLE host task while holding lifecycle_lock cannot
        // deadlock. State fields themselves are guarded by state_lock.
        xSemaphoreTake(lifecycle_lock, portMAX_DELAY);
        xSemaphoreTake(state_lock, portMAX_DELAY);
        const int64_t now = esp_timer_get_time();
        if (!host_started || !host_synced || stopping ||
            now < advertisement_deadline_us) {
            xSemaphoreGive(state_lock);
            xSemaphoreGive(lifecycle_lock);
            continue;
        }
        // Re-check the deadline under the lock before committing to teardown.
        // A concurrent ble_airdrop_start() either extends it before this
        // point (so we skip cleanup) or waits until teardown completes.
        const uint32_t generation = advertisement_generation;
        stopping = true;
        const bool was_advertising = advertising;
        xSemaphoreGive(state_lock);
        if (was_advertising) {
            (void)ble_gap_adv_stop();
            xSemaphoreTake(state_lock, portMAX_DELAY);
            advertising = false;
            xSemaphoreGive(state_lock);
        }
        ESP_LOGI(TAG, "AirDrop BLE wake window elapsed, releasing controller");
        const int stop_result = nimble_port_stop();
        // The host task calls nimble_port_freertos_deinit() after run()
        // returns; give it a moment to delete itself before freeing host data.
        vTaskDelay(pdMS_TO_TICKS(100));
        const esp_err_t deinit_result = nimble_port_deinit();
        xSemaphoreTake(state_lock, portMAX_DELAY);
        host_started = false;
        host_synced = false;
        stopping = false;
        advertising = false;
        wake_cancelled = false;
        xSemaphoreGive(state_lock);
        ESP_LOGI(TAG, "AirDrop BLE cleanup stop=%d deinit=%s generation=%u",
                 stop_result, esp_err_to_name(deinit_result), (unsigned)generation);
        xSemaphoreGive(lifecycle_lock);
        vTaskDelete(NULL);
    }
}

esp_err_t ble_airdrop_start(uint32_t duration_ms)
{
    if (duration_ms == 0 || duration_ms > INT32_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (state_lock == NULL) {
        state_lock = xSemaphoreCreateMutex();
    }
    if (lifecycle_lock == NULL) {
        lifecycle_lock = xSemaphoreCreateMutex();
    }
    if (state_lock == NULL || lifecycle_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }

    for (unsigned wait = 0;; ++wait) {
        xSemaphoreTake(lifecycle_lock, portMAX_DELAY);
        xSemaphoreTake(state_lock, portMAX_DELAY);
        if (host_started && stopping) {
            // A previous cleanup is in flight. Release lifecycle_lock while
            // waiting, otherwise cleanup_task could never finish.
            xSemaphoreGive(state_lock);
            xSemaphoreGive(lifecycle_lock);
            if (wait >= 30) {
                return ESP_ERR_INVALID_STATE;
            }
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        if (host_started) {
            advertisement_ms = duration_ms;
            advertisement_deadline_us =
                esp_timer_get_time() + (int64_t)duration_ms * 1000LL;
            wake_cancelled = false;
            ++advertisement_generation;
            const bool synced = host_synced;
            const bool was_advertising = advertising;
            xSemaphoreGive(state_lock);
            if (!synced) {
                // The pending sync callback will use the updated duration.
                xSemaphoreGive(lifecycle_lock);
                return ESP_OK;
            }
            if (was_advertising) {
                (void)ble_gap_adv_stop();
                xSemaphoreTake(state_lock, portMAX_DELAY);
                advertising = false;
                xSemaphoreGive(state_lock);
            }
            const int rc = start_advertising();
            xSemaphoreGive(lifecycle_lock);
            if (rc != 0) {
                ESP_LOGW(TAG, "cannot re-trigger AirDrop BLE advertisement rc=%d", rc);
                return ESP_FAIL;
            }
            ESP_LOGI(TAG, "AirDrop BLE wake re-triggered for %lu ms",
                     (unsigned long)duration_ms);
            return ESP_OK;
        }

        advertisement_ms = duration_ms;
        advertisement_deadline_us =
            esp_timer_get_time() + (int64_t)duration_ms * 1000LL;
        ++advertisement_generation;
        const uint32_t generation = advertisement_generation;
        xSemaphoreGive(state_lock);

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
            xSemaphoreGive(lifecycle_lock);
            return result;
        }
        ble_hs_cfg.sync_cb = on_sync;
        xSemaphoreTake(state_lock, portMAX_DELAY);
        host_synced = false;
        stopping = false;
        advertising = false;
        wake_cancelled = false;
        host_started = true;
        xSemaphoreGive(state_lock);
        nimble_port_freertos_init(host_task);
        if (xTaskCreate(cleanup_task, "ble_cleanup", 2560, NULL, 2, NULL) != pdPASS) {
            // Without the cleanup task nobody would ever stop the controller,
            // leaking its internal RAM. Tear it down synchronously instead.
            ESP_LOGE(TAG, "cannot start BLE cleanup task; deinitializing NimBLE");
            xSemaphoreTake(state_lock, portMAX_DELAY);
            stopping = true;
            xSemaphoreGive(state_lock);
            const int stop_result = nimble_port_stop();
            vTaskDelay(pdMS_TO_TICKS(100));
            const esp_err_t deinit_result = nimble_port_deinit();
            xSemaphoreTake(state_lock, portMAX_DELAY);
            host_started = false;
            host_synced = false;
            stopping = false;
            advertising = false;
            wake_cancelled = false;
            xSemaphoreGive(state_lock);
            ESP_LOGE(TAG, "BLE cleanup task create failed; stop=%d deinit=%s",
                     stop_result, esp_err_to_name(deinit_result));
            xSemaphoreGive(lifecycle_lock);
            return ESP_ERR_NO_MEM;
        }
        ESP_LOGI(TAG, "AirDrop BLE wake started generation=%u", (unsigned)generation);
        xSemaphoreGive(lifecycle_lock);
        return ESP_OK;
    }
}

esp_err_t ble_airdrop_stop(void)
{
    if (state_lock == NULL || lifecycle_lock == NULL) {
        return ESP_OK;
    }
    // Serialize the request with ble_airdrop_start() and cleanup_task(), but
    // do not wait for the whole NimBLE teardown here: cleanup_task observes
    // the expired deadline and performs the stop/deinit asynchronously.
    xSemaphoreTake(lifecycle_lock, portMAX_DELAY);
    xSemaphoreTake(state_lock, portMAX_DELAY);
    if (host_started) {
        advertisement_deadline_us = 0;
        wake_cancelled = true;
    }
    xSemaphoreGive(state_lock);
    xSemaphoreGive(lifecycle_lock);
    return ESP_OK;
}
