#include "ble_airdrop.h"

#include <limits.h>
#include <string.h>

#include "esp_log.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

static const char *TAG = "ble_airdrop";
static uint8_t manufacturer_data[22];
static uint32_t advertisement_ms;
static bool host_started;
static bool advertising;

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
    (void)start_advertising();
}

static void host_task(void *context)
{
    (void)context;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t ble_airdrop_start(uint32_t duration_ms)
{
    if (duration_ms == 0 || duration_ms > INT32_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (host_started) {
        return ESP_ERR_INVALID_STATE;
    }
    // Company ID 0x004c (little endian), Continuity type 0x05, body length 18,
    // eight zero bytes, version 1, four zero AirDrop short hashes and one
    // trailing zero byte: 22 bytes of manufacturer data in a legacy ADV_IND.
    memset(manufacturer_data, 0, sizeof(manufacturer_data));
    manufacturer_data[0] = 0x4c;
    manufacturer_data[1] = 0x00;
    manufacturer_data[2] = 0x05;
    manufacturer_data[3] = 0x12;
    manufacturer_data[12] = 0x01;
    advertisement_ms = duration_ms;
    esp_err_t result = nimble_port_init();
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "NimBLE initialization failed: %s", esp_err_to_name(result));
        return result;
    }
    ble_hs_cfg.sync_cb = on_sync;
    nimble_port_freertos_init(host_task);
    host_started = true;
    return ESP_OK;
}
