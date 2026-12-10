#include "ble_manager.h"

#include "esp_check.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static const char *TAG = "ble_manager";
static const char device_name[] = "C3-Bridge-Lab";
static uint8_t address_type;

// c3a10001-48bd-4e7c-a994-2f7eca0b8c10 and ...0002, in NimBLE byte order.
static const ble_uuid128_t service_uuid =
    BLE_UUID128_INIT(0x10, 0x8c, 0x0b, 0xca, 0x7e, 0x2f, 0x94, 0xa9,
                     0x7c, 0x4e, 0xbd, 0x48, 0x01, 0x00, 0xa1, 0xc3);
static const ble_uuid128_t status_uuid =
    BLE_UUID128_INIT(0x10, 0x8c, 0x0b, 0xca, 0x7e, 0x2f, 0x94, 0xa9,
                     0x7c, 0x4e, 0xbd, 0x48, 0x02, 0x00, 0xa1, 0xc3);

static int read_status(uint16_t conn_handle, uint16_t attr_handle,
                       struct ble_gatt_access_ctxt *context, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    const char status[] = "C3 BLE lab";
    if (os_mbuf_append(context->om, status, sizeof(status) - 1) != 0) {
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    return 0;
}

static const struct ble_gatt_chr_def characteristics[] = {
    {
        .uuid = &status_uuid.u,
        .access_cb = read_status,
        .flags = BLE_GATT_CHR_F_READ,
    },
    {0},
};

static const struct ble_gatt_svc_def services[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &service_uuid.u,
        .characteristics = characteristics,
    },
    {0},
};

static void start_advertising(void);

static int on_gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            ESP_LOGI(TAG, "GATT client connected");
        } else {
            ESP_LOGW(TAG, "connection failed: %d", event->connect.status);
            start_advertising();
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "GATT client disconnected: %d", event->disconnect.reason);
        start_advertising();
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        start_advertising();
        break;
    default:
        break;
    }
    return 0;
}

static void start_advertising(void)
{
    const struct ble_hs_adv_fields fields = {
        .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .name = (const uint8_t *)device_name,
        .name_len = sizeof(device_name) - 1,
        .name_is_complete = 1,
    };
    const struct ble_gap_adv_params params = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
    };

    int result = ble_gap_adv_set_fields(&fields);
    if (result == 0) {
        result = ble_gap_adv_start(address_type, NULL, BLE_HS_FOREVER,
                                   &params, on_gap_event, NULL);
    }
    if (result == 0) {
        ESP_LOGI(TAG, "advertising as %s", device_name);
    } else {
        ESP_LOGE(TAG, "advertising failed: %d", result);
    }
}

static void on_host_sync(void)
{
    int result = ble_hs_id_infer_auto(0, &address_type);
    if (result == 0) {
        start_advertising();
    } else {
        ESP_LOGE(TAG, "BLE identity selection failed: %d", result);
    }
}

static void on_host_reset(int reason)
{
    ESP_LOGW(TAG, "NimBLE host reset: %d", reason);
}

static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t ble_manager_start(void)
{
    ESP_RETURN_ON_ERROR(nimble_port_init(), TAG, "NimBLE initialization failed");
    ble_hs_cfg.reset_cb = on_host_reset;
    ble_hs_cfg.sync_cb = on_host_sync;
    ble_svc_gap_init();
    ble_svc_gatt_init();

    int result = ble_svc_gap_device_name_set(device_name);
    if (result == 0) {
        result = ble_gatts_count_cfg(services);
    }
    if (result == 0) {
        result = ble_gatts_add_svcs(services);
    }
    ESP_RETURN_ON_FALSE(result == 0, ESP_FAIL, TAG, "GATT setup failed: %d", result);

    nimble_port_freertos_init(host_task);
    return ESP_OK;
}
