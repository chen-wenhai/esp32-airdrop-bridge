#include "airdrop_forward.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdkconfig.h"
#include "airdrop_dvzip_stream.h"
#include "airdrop_forward_queue.h"
#include "airdrop_relay.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "airdrop_forward";

enum {
    FORWARD_RING_BYTES = 32768,
    FORWARD_DICT_BYTES = 32768,
    FORWARD_NO_CONSUMER_TIMEOUT_MS = 30000,
    FORWARD_NO_PROGRESS_TIMEOUT_MS = 60000,
    // The current file's metadata is published (relay set_file) first. The
    // upload stays parked there without accepting payload bytes until the
    // browser user confirms and attaches this file's download. Each file in
    // a multi-file archive gets its own countdown and confirmation.
    FORWARD_CONFIRM_TIMEOUT_MS = 120000,
    FORWARD_WAIT_SLICE_MS = 100,
};

typedef struct {
    SemaphoreHandle_t lock;
    airdrop_relay_t relay;
    uint8_t *ring;
    uint8_t *dict;
    airdrop_cpio_stream_t cpio;
    airdrop_dvzip_stream_t dvzip;
    airdrop_forward_file_table_t files;
    bool initialized;
    bool upload_active;
    bool upload_sealed;
    uint32_t upload_generation;
    TaskHandle_t producer_task;
    TaskHandle_t consumer_task;
    bool consumer_attached;
    uint32_t consumer_file_id;
    // The CPIO entry currently open between entry_begin and entry_end.
    bool entry_active;
    bool entry_is_main;
    uint32_t current_file_id;
    int64_t entry_started_us;
} forward_state_t;

static forward_state_t forward;

static void forward_lock(void)
{
    (void)xSemaphoreTake(forward.lock, portMAX_DELAY);
}

static void forward_unlock(void)
{
    (void)xSemaphoreGive(forward.lock);
}

static void forward_notify(TaskHandle_t task)
{
    if (task != NULL && task != xTaskGetCurrentTaskHandle()) {
        (void)xTaskNotifyGive(task);
    }
}

static bool relay_is_active(airdrop_relay_state_t state)
{
    return state == AIRDROP_RELAY_OPEN || state == AIRDROP_RELAY_STREAMING ||
           state == AIRDROP_RELAY_DRAINING;
}

static const char *safe_basename(const char *name)
{
    if (name == NULL) {
        return NULL;
    }
    if (name[0] == '.' && name[1] == '/') {
        name += 2;
    }
    if (name[0] == '\0' || strchr(name, '/') != NULL || strchr(name, '\\') != NULL ||
        strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return NULL;
    }
    return name;
}

static uint8_t *forward_alloc(size_t bytes)
{
#if CONFIG_SPIRAM
    if (heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) >= bytes) {
        uint8_t *memory = (uint8_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
        if (memory != NULL) {
            return memory;
        }
    }
#endif
    return (uint8_t *)malloc(bytes);
}

static void forward_free(void *memory)
{
    if (memory != NULL) {
        heap_caps_free(memory);
    }
}

static void json_safe_name(const char *name, char *out, size_t capacity)
{
    if (out == NULL || capacity == 0) {
        return;
    }
    size_t used = 0;
    if (name != NULL) {
        for (size_t index = 0; name[index] != '\0' && used + 1 < capacity; ++index) {
            const unsigned char value = (unsigned char)name[index];
            const bool safe = (value >= 'a' && value <= 'z') ||
                              (value >= 'A' && value <= 'Z') ||
                              (value >= '0' && value <= '9') ||
                              value == '.' || value == '-' || value == '_' || value == ' ';
            out[used++] = safe ? (char)value : '_';
        }
    }
    out[used] = '\0';
}

static bool json_append(char *out, size_t capacity, size_t *used, const char *format, ...)
{
    if (*used >= capacity) {
        return false;
    }
    va_list args;
    va_start(args, format);
    const int length = vsnprintf(out + *used, capacity - *used, format, args);
    va_end(args);
    if (length < 0 || (size_t)length >= capacity - *used) {
        return false;
    }
    *used += (size_t)length;
    return true;
}

bool airdrop_forward_init(void)
{
    if (forward.initialized) {
        return true;
    }
    forward.ring = forward_alloc(FORWARD_RING_BYTES);
    forward.dict = forward_alloc(FORWARD_DICT_BYTES);
    forward.lock = xSemaphoreCreateMutex();
    if (forward.ring == NULL || forward.dict == NULL || forward.lock == NULL ||
        airdrop_relay_init(&forward.relay, forward.ring, FORWARD_RING_BYTES) !=
            AIRDROP_RELAY_OK) {
        ESP_LOGE(TAG, "AIRDROP-FORWARD-INIT result=alloc_failed");
        if (forward.lock != NULL) {
            vSemaphoreDelete(forward.lock);
            forward.lock = NULL;
        }
        forward_free(forward.ring);
        forward_free(forward.dict);
        forward.ring = NULL;
        forward.dict = NULL;
        return false;
    }
    airdrop_forward_file_table_init(&forward.files);
    forward.initialized = true;
    ESP_LOGI(TAG,
             "AIRDROP-FORWARD-INIT ready=1 ring=%u dict=%u mode=bounded-ram no-storage "
             "multi_file=%u",
             (unsigned)FORWARD_RING_BYTES, (unsigned)FORWARD_DICT_BYTES,
             (unsigned)AIRDROP_FORWARD_MAX_FILES);
    return true;
}

// Waits until the browser confirms and attaches exactly this file's download.
static bool forward_wait_for_confirmation(uint32_t file_id, int64_t started_us)
{
    for (;;) {
        bool attached = false;
        bool failed = false;
        bool upload_active = false;
        forward_lock();
        const airdrop_forward_file_t *file =
            airdrop_forward_file_table_find_by_id(&forward.files, file_id);
        const bool consumer_for_file =
            forward.consumer_attached && forward.consumer_file_id == file_id;
        upload_active = forward.upload_active;
        if (file == NULL || file->state == AIRDROP_FORWARD_FILE_ABORTED ||
            file->state == AIRDROP_FORWARD_FILE_DECLINED ||
            forward.relay.state == AIRDROP_RELAY_ABORTED || !upload_active) {
            failed = true;
        } else if (consumer_for_file &&
                   file->state == AIRDROP_FORWARD_FILE_RECEIVING) {
            attached = true;
        }
        forward_unlock();
        if (attached) {
            return true;
        }
        if (failed) {
            return false;
        }
        if (esp_timer_get_time() - started_us >=
            (int64_t)FORWARD_CONFIRM_TIMEOUT_MS * 1000LL) {
            ESP_LOGW(TAG, "AIRDROP-FORWARD-CONFIRM-TIMEOUT file_id=%u reason=no_confirmation "
                          "elapsed_ms=%u",
                     (unsigned)file_id, (unsigned)FORWARD_CONFIRM_TIMEOUT_MS);
            return false;
        }
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(FORWARD_WAIT_SLICE_MS));
    }
}

static bool forward_wait_for_space(uint32_t file_id, const uint8_t *data, size_t length)
{
    size_t offset = 0;
    int64_t wait_started_us = 0;
    while (offset < length) {
        size_t written = 0;
        forward_lock();
        const airdrop_relay_result_t result = airdrop_relay_write(
            &forward.relay, data + offset, length - offset, &written);
        const airdrop_relay_state_t state = forward.relay.state;
        const bool consumer_attached = forward.consumer_attached;
        const uint32_t consumer_file_id = forward.consumer_file_id;
        TaskHandle_t consumer = consumer_attached ? forward.consumer_task : NULL;
        if (result == AIRDROP_RELAY_OK) {
            if (!airdrop_forward_file_table_add_received(&forward.files, file_id,
                                                         written)) {
                forward_unlock();
                ESP_LOGW(TAG, "AIRDROP-FORWARD-COUNT-FAIL file_id=%u written=%u",
                         (unsigned)file_id, (unsigned)written);
                return false;
            }
            if (consumer_file_id != file_id) {
                consumer = NULL;
            }
        }
        forward_unlock();

        if (result == AIRDROP_RELAY_OK) {
            offset += written;
            wait_started_us = 0;
            forward_notify(consumer);
            continue;
        }
        if (result != AIRDROP_RELAY_WOULD_BLOCK) {
            ESP_LOGW(TAG, "AIRDROP-FORWARD-WRITE-FAIL result=%d state=%s",
                     (int)result, airdrop_relay_state_name(state));
            return false;
        }
        const int64_t now_us = esp_timer_get_time();
        if (wait_started_us == 0) {
            wait_started_us = now_us;
        }
        const int64_t limit_ms = consumer_attached
                                     ? (int64_t)FORWARD_NO_PROGRESS_TIMEOUT_MS
                                     : (int64_t)FORWARD_NO_CONSUMER_TIMEOUT_MS;
        if (now_us - wait_started_us >= limit_ms * 1000LL) {
            ESP_LOGW(TAG, "AIRDROP-FORWARD-STALL reason=%s file_id=%u bytes=%u "
                          "elapsed_ms=%" PRId64,
                     consumer_attached ? "slow_consumer" : "no_consumer",
                     (unsigned)file_id, (unsigned)offset,
                     (now_us - wait_started_us) / 1000LL);
            return false;
        }
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(FORWARD_WAIT_SLICE_MS));
    }
    return true;
}

static bool forward_entry_begin(void *context, const char *name, size_t declared_size)
{
    (void)context;
    if (name == NULL || declared_size > UINT32_MAX) {
        return false;
    }
    const char *base = safe_basename(name);
    if (base == NULL) {
        ESP_LOGE(TAG, "AIRDROP-FORWARD-FILE result=reject reason=unsafe_name");
        return false;
    }

    uint32_t file_id = 0;
    uint16_t file_index = 0;
    forward_lock();
    if (!forward.upload_active || forward.entry_active) {
        forward_unlock();
        return false;
    }
    forward.entry_active = true;
    forward.entry_is_main = false;
    forward.current_file_id = 0;
    forward.entry_started_us = esp_timer_get_time();
    if (base[0] == '.' && base[1] == '_') {
        // AppleDouble metadata sidecar: not a user file, never forwarded or
        // listed in the Windows confirmation/status table.
        forward_unlock();
        ESP_LOGI(TAG, "AIRDROP-FORWARD-FILE-SKIP name=\"%s\" declared=%u reason=appledouble",
                 base, (unsigned)declared_size);
        return true;
    }
    if (strlen(base) >= sizeof(forward.relay.name)) {
        forward_unlock();
        ESP_LOGE(TAG, "AIRDROP-FORWARD-FILE result=reject reason=name_too_long");
        return false;
    }
    // Reuse the same bounded relay for each sequential file. A successful
    // prior file leaves it COMPLETE after its consumer closed; start a fresh
    // relay generation for the next file.
    if (forward.relay.state == AIRDROP_RELAY_COMPLETE ||
        forward.relay.state == AIRDROP_RELAY_ABORTED) {
        if (airdrop_relay_start_upload(&forward.relay) != AIRDROP_RELAY_OK) {
            forward_unlock();
            return false;
        }
    }
    if (forward.relay.state != AIRDROP_RELAY_OPEN || forward.relay.meta_ready ||
        airdrop_relay_set_file(&forward.relay, base, (uint32_t)declared_size) !=
            AIRDROP_RELAY_OK) {
        forward_unlock();
        ESP_LOGE(TAG, "AIRDROP-FORWARD-FILE result=reject reason=relay_state");
        return false;
    }
    airdrop_forward_file_t *file = airdrop_forward_file_table_add(
        &forward.files, base, (uint32_t)declared_size);
    if (file == NULL) {
        forward_unlock();
        ESP_LOGE(TAG, "AIRDROP-FORWARD-FILE result=reject reason=file_table_full");
        return false;
    }
    file_id = file->id;
    file_index = file->index;
    forward.current_file_id = file_id;
    forward.entry_is_main = true;
    forward_unlock();
    ESP_LOGI(TAG,
             "AIRDROP-FORWARD-FILE-START index=%u file_id=%u name=\"%s\" declared=%u ring=%u",
             (unsigned)file_index, (unsigned)file_id, base, (unsigned)declared_size,
             (unsigned)FORWARD_RING_BYTES);
    return true;
}

static bool forward_entry_end(void *context, const char *name, size_t declared_size)
{
    (void)context;
    (void)name;
    (void)declared_size;
    uint32_t file_id = 0;
    bool is_main = false;
    bool active = false;
    int64_t started_us = 0;
    forward_lock();
    active = forward.entry_active;
    is_main = forward.entry_is_main;
    file_id = forward.current_file_id;
    started_us = forward.entry_started_us;
    forward_unlock();
    if (!active) {
        return false;
    }
    if (!is_main) {
        forward_lock();
        forward.entry_active = false;
        forward.entry_is_main = false;
        forward.current_file_id = 0;
        forward_unlock();
        return true;
    }

    // All payload bytes were written to the relay; verify the byte counts and
    // mark the producer side done so the consumer can drain to END.
    bool finished = false;
    forward_lock();
    const airdrop_forward_file_t *file =
        airdrop_forward_file_table_find_by_id(&forward.files, file_id);
    const airdrop_relay_state_t relay_state = forward.relay.state;
    if (file != NULL && forward.upload_active && forward.relay.meta_ready &&
        relay_state == AIRDROP_RELAY_STREAMING &&
        forward.relay.received == (uint64_t)file->size &&
        forward.relay.declared_size == file->size && file->received == file->size &&
        airdrop_relay_finish(&forward.relay) == AIRDROP_RELAY_OK) {
        finished = true;
    }
    forward_unlock();
    if (!finished) {
        ESP_LOGE(TAG, "AIRDROP-FORWARD-FILE-FINISH-FAIL file_id=%u state=%s",
                 (unsigned)file_id, airdrop_relay_state_name(relay_state));
        forward_lock();
        forward.entry_active = false;
        forward.entry_is_main = false;
        forward.current_file_id = 0;
        forward_unlock();
        return false;
    }

    // Do not parse/publish the next archive file until this file's download
    // finished. This is what keeps the relay single-file bounded and gives
    // each Windows file its own confirmation + completion boundary.
    bool complete = false;
    int64_t drain_started_us = 0;
    for (;;) {
        airdrop_forward_file_state_t file_state = AIRDROP_FORWARD_FILE_ABORTED;
        bool upload_active = false;
        airdrop_relay_state_t state = AIRDROP_RELAY_ABORTED;
        forward_lock();
        const airdrop_forward_file_t *current =
            airdrop_forward_file_table_find_by_id(&forward.files, file_id);
        if (current != NULL) {
            file_state = current->state;
        }
        upload_active = forward.upload_active;
        state = forward.relay.state;
        forward_unlock();
        if (file_state == AIRDROP_FORWARD_FILE_COMPLETE) {
            complete = true;
            break;
        }
        if (file_state == AIRDROP_FORWARD_FILE_ABORTED ||
            file_state == AIRDROP_FORWARD_FILE_DECLINED ||
            state == AIRDROP_RELAY_ABORTED || !upload_active) {
            break;
        }
        const int64_t now_us = esp_timer_get_time();
        if (file_state == AIRDROP_FORWARD_FILE_AWAITING) {
            if (now_us - started_us >= (int64_t)FORWARD_CONFIRM_TIMEOUT_MS * 1000LL) {
                ESP_LOGW(TAG,
                         "AIRDROP-FORWARD-CONFIRM-TIMEOUT file_id=%u reason=no_confirmation "
                         "elapsed_ms=%u",
                         (unsigned)file_id, (unsigned)FORWARD_CONFIRM_TIMEOUT_MS);
                break;
            }
        } else if (file_state == AIRDROP_FORWARD_FILE_RECEIVING) {
            if (drain_started_us == 0) {
                drain_started_us = now_us;
            }
            if (now_us - drain_started_us >=
                (int64_t)FORWARD_NO_PROGRESS_TIMEOUT_MS * 1000LL) {
                ESP_LOGW(TAG,
                         "AIRDROP-FORWARD-FILE-TIMEOUT file_id=%u reason=consumer_stalled "
                         "elapsed_ms=%u",
                         (unsigned)file_id, (unsigned)FORWARD_NO_PROGRESS_TIMEOUT_MS);
                break;
            }
        } else {
            break;
        }
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(FORWARD_WAIT_SLICE_MS));
    }

    forward_lock();
    forward.entry_active = false;
    forward.entry_is_main = false;
    forward.current_file_id = 0;
    forward_unlock();
    if (complete) {
        ESP_LOGI(TAG, "AIRDROP-FORWARD-FILE-COMPLETE file_id=%u name=\"%s\" bytes=%u",
                 (unsigned)file_id, safe_basename(name) != NULL ? safe_basename(name) : "",
                 (unsigned)declared_size);
    } else {
        ESP_LOGW(TAG, "AIRDROP-FORWARD-FILE-FAIL file_id=%u name=\"%s\" result=aborted",
                 (unsigned)file_id, safe_basename(name) != NULL ? safe_basename(name) : "");
    }
    return complete;
}

static bool airdrop_forward_sink(void *context, const char *name,
                                 size_t declared_size, const uint8_t *data, size_t length)
{
    (void)context;
    (void)name;
    (void)declared_size;
    if (length == 0) {
        return true;
    }
    if (data == NULL) {
        return false;
    }
    uint32_t file_id = 0;
    bool is_main = false;
    bool entry_active = false;
    int64_t started_us = 0;
    forward_lock();
    entry_active = forward.entry_active && forward.upload_active;
    is_main = forward.entry_is_main;
    file_id = forward.current_file_id;
    started_us = forward.entry_started_us;
    forward_unlock();
    if (!entry_active) {
        return false;
    }
    if (!is_main) {
        // AppleDouble sidecar payload: consume and discard without touching
        // the relay or the Windows-visible file table.
        return true;
    }
    if (!forward_wait_for_confirmation(file_id, started_us)) {
        ESP_LOGW(TAG, "AIRDROP-FORWARD-CONFIRM-FAIL file_id=%u name=\"%s\" "
                      "result=declined_or_timeout",
                 (unsigned)file_id, safe_basename(name) != NULL ? safe_basename(name) : "");
        return false;
    }
    return forward_wait_for_space(file_id, data, length);
}

airdrop_forward_result_t airdrop_forward_upload_begin(void)
{
    if (!airdrop_forward_init()) {
        return AIRDROP_FORWARD_ERROR;
    }
    forward_lock();
    if (forward.upload_active || forward.consumer_attached) {
        forward_unlock();
        return AIRDROP_FORWARD_BUSY;
    }
    if (forward.relay.state == AIRDROP_RELAY_DRAINING) {
        // A late, unclaimed download of a small completed file must not block
        // the next upload forever.
        (void)airdrop_relay_abort(&forward.relay);
    }
    const airdrop_relay_result_t result = airdrop_relay_start_upload(&forward.relay);
    if (result != AIRDROP_RELAY_OK) {
        forward_unlock();
        return result == AIRDROP_RELAY_INVALID_STATE ? AIRDROP_FORWARD_BUSY
                                                      : AIRDROP_FORWARD_ERROR;
    }
    airdrop_forward_file_table_reset_upload(&forward.files);
    forward.upload_active = true;
    forward.upload_sealed = false;
    forward.producer_task = xTaskGetCurrentTaskHandle();
    forward.entry_active = false;
    forward.entry_is_main = false;
    forward.current_file_id = 0;
    ++forward.upload_generation;
    if (forward.upload_generation == 0) {
        forward.upload_generation = 1;
    }
    const uint32_t generation = forward.upload_generation;
    forward_unlock();

    airdrop_cpio_stream_init(&forward.cpio, airdrop_forward_sink, NULL, SIZE_MAX);
    airdrop_cpio_stream_set_entry_callbacks(&forward.cpio, forward_entry_begin,
                                           forward_entry_end, NULL);
    const airdrop_upload_result_t stream_result = airdrop_dvzip_stream_init(
        &forward.dvzip, &forward.cpio, forward.dict, FORWARD_DICT_BYTES);
    if (stream_result != AIRDROP_UPLOAD_OK) {
        airdrop_forward_upload_abort();
        return AIRDROP_FORWARD_ERROR;
    }
    ESP_LOGI(TAG, "AIRDROP-FORWARD-UPLOAD-START mode=stream generation=%u pid=%u",
             (unsigned)generation, (unsigned)(uintptr_t)xTaskGetCurrentTaskHandle());
    return AIRDROP_FORWARD_OK;
}

airdrop_upload_result_t airdrop_forward_upload_feed(const uint8_t *data, size_t length)
{
    if (!forward.initialized || !forward.upload_active || forward.upload_sealed) {
        return AIRDROP_UPLOAD_ERR_CORRUPT;
    }
    return airdrop_dvzip_stream_feed(&forward.dvzip, data, length);
}

airdrop_upload_result_t airdrop_forward_upload_seal(void)
{
    if (!forward.initialized || !forward.upload_active || forward.upload_sealed) {
        return AIRDROP_UPLOAD_ERR_CORRUPT;
    }
    const airdrop_upload_result_t result = airdrop_dvzip_stream_finish(&forward.dvzip);
    if (result != AIRDROP_UPLOAD_OK) {
        return result;
    }
    forward_lock();
    bool ok = forward.upload_active && !forward.entry_active &&
              forward.files.count != 0 &&
              forward.relay.state == AIRDROP_RELAY_COMPLETE;
    for (size_t i = 0; ok && i < forward.files.count; ++i) {
        const airdrop_forward_file_t *file = &forward.files.files[i];
        if (file->state != AIRDROP_FORWARD_FILE_COMPLETE) {
            ok = false;
        }
    }
    if (ok) {
        forward.upload_sealed = true;
    }
    forward_unlock();
    return ok ? AIRDROP_UPLOAD_OK : AIRDROP_UPLOAD_ERR_TRUNCATED;
}

bool airdrop_forward_upload_complete(void)
{
    bool ok = false;
    TaskHandle_t consumer = NULL;
    forward_lock();
    if (forward.upload_active && forward.upload_sealed && !forward.entry_active &&
        forward.files.count != 0) {
        ok = true;
        for (size_t i = 0; i < forward.files.count; ++i) {
            if (forward.files.files[i].state != AIRDROP_FORWARD_FILE_COMPLETE) {
                ok = false;
            }
        }
        if (ok) {
            forward.upload_active = false;
            forward.upload_sealed = false;
            forward.producer_task = NULL;
            consumer = forward.consumer_attached ? forward.consumer_task : NULL;
        }
    }
    forward_unlock();
    airdrop_dvzip_stream_deinit(&forward.dvzip);
    forward_notify(consumer);
    if (ok) {
        ESP_LOGI(TAG, "AIRDROP-FORWARD-UPLOAD-COMPLETE result=ok files=%u",
                 (unsigned)forward.files.count);
    }
    return ok;
}

bool airdrop_forward_upload_cancelled(void)
{
    if (!forward.initialized) {
        return false;
    }
    bool cancelled = false;
    forward_lock();
    if (forward.upload_active) {
        cancelled = forward.relay.state == AIRDROP_RELAY_ABORTED;
        if (!cancelled && forward.current_file_id != 0) {
            const airdrop_forward_file_t *file = airdrop_forward_file_table_find_by_id(
                &forward.files, forward.current_file_id);
            cancelled = file != NULL &&
                        (file->state == AIRDROP_FORWARD_FILE_ABORTED ||
                         file->state == AIRDROP_FORWARD_FILE_DECLINED);
        }
    }
    forward_unlock();
    return cancelled;
}

bool airdrop_forward_upload_semantic_complete(void)
{
    if (!forward.initialized || !forward.upload_active || forward.upload_sealed ||
        forward.entry_active) {
        return false;
    }
    if (!airdrop_dvzip_stream_complete(&forward.dvzip)) {
        return false;
    }
    bool ok = false;
    forward_lock();
    ok = forward.upload_active && !forward.entry_active && forward.files.count != 0 &&
         forward.relay.state == AIRDROP_RELAY_COMPLETE && !forward.consumer_attached;
    for (size_t i = 0; ok && i < forward.files.count; ++i) {
        if (forward.files.files[i].state != AIRDROP_FORWARD_FILE_COMPLETE) {
            ok = false;
        }
    }
    forward_unlock();
    return ok;
}

bool airdrop_forward_decline_pending(void)
{
    if (!forward.initialized) {
        return false;
    }
    TaskHandle_t producer = NULL;
    bool declined = false;
    forward_lock();
    airdrop_forward_file_t *awaiting =
        airdrop_forward_file_table_find_awaiting(&forward.files);
    if (forward.upload_active && !forward.consumer_attached && awaiting != NULL &&
        airdrop_forward_file_table_decline(&forward.files, awaiting->id)) {
        if (relay_is_active(forward.relay.state)) {
            (void)airdrop_relay_abort(&forward.relay);
        }
        producer = forward.producer_task;
        declined = true;
    }
    forward_unlock();
    forward_notify(producer);
    if (declined) {
        ESP_LOGW(TAG, "AIRDROP-FORWARD-DECLINED reason=user_declined");
    }
    return declined;
}

void airdrop_forward_upload_abort(void)
{
    TaskHandle_t consumer = NULL;
    bool had_active = false;
    size_t aborted_files = 0;
    forward_lock();
    if (relay_is_active(forward.relay.state)) {
        (void)airdrop_relay_abort(&forward.relay);
        had_active = true;
    }
    aborted_files = airdrop_forward_file_table_abort_incomplete(&forward.files);
    consumer = forward.consumer_attached ? forward.consumer_task : NULL;
    forward.upload_active = false;
    forward.upload_sealed = false;
    forward.producer_task = NULL;
    forward.entry_active = false;
    forward.entry_is_main = false;
    forward.current_file_id = 0;
    forward_unlock();
    airdrop_dvzip_stream_deinit(&forward.dvzip);
    forward_notify(consumer);
    if (had_active || aborted_files != 0) {
        ESP_LOGW(TAG, "AIRDROP-FORWARD-UPLOAD-ABORTED active=%u files_aborted=%u",
                 had_active ? 1U : 0U, (unsigned)aborted_files);
    }
}

bool airdrop_forward_http_open(int socket_fd, uint32_t file_id,
                               airdrop_forward_file_info_t *info)
{
    (void)socket_fd;
    if (info == NULL || !airdrop_forward_init()) {
        return false;
    }
    memset(info, 0, sizeof(*info));
    TaskHandle_t self = xTaskGetCurrentTaskHandle();
    TaskHandle_t producer = NULL;
    uint32_t attached_id = 0;
    uint16_t attached_index = 0;
    char attached_name[AIRDROP_FORWARD_FILE_NAME_BYTES] = "";
    uint32_t attached_size = 0;
    forward_lock();
    if (forward.consumer_attached || !forward.upload_active) {
        forward_unlock();
        return false;
    }
    airdrop_forward_file_t *file = file_id != 0
                                       ? airdrop_forward_file_table_find_by_id(
                                             &forward.files, file_id)
                                       : airdrop_forward_file_table_find_awaiting(
                                             &forward.files);
    if (file == NULL || file->state != AIRDROP_FORWARD_FILE_AWAITING ||
        !forward.relay.meta_ready ||
        strcmp(forward.relay.name, file->name) != 0 ||
        forward.relay.declared_size != file->size ||
        (forward.relay.state != AIRDROP_RELAY_STREAMING &&
         forward.relay.state != AIRDROP_RELAY_DRAINING &&
         forward.relay.state != AIRDROP_RELAY_COMPLETE) ||
        !airdrop_forward_file_table_begin_receiving(&forward.files, file->id)) {
        forward_unlock();
        return false;
    }
    forward.consumer_attached = true;
    forward.consumer_task = self;
    forward.consumer_file_id = file->id;
    attached_id = file->id;
    attached_index = file->index;
    memcpy(attached_name, file->name, sizeof(attached_name));
    attached_size = file->size;
    producer = forward.producer_task;
    forward_unlock();
    forward_notify(producer);
    memcpy(info->name, attached_name, sizeof(info->name));
    info->id = attached_id;
    info->index = attached_index;
    info->size = attached_size;
    ESP_LOGI(TAG,
             "AIRDROP-FORWARD-HTTP-ATTACH file_id=%u index=%u name=\"%s\" declared=%u",
             (unsigned)info->id, (unsigned)info->index, info->name,
             (unsigned)info->size);
    return true;
}

airdrop_forward_read_result_t airdrop_forward_http_read(uint8_t *data, size_t capacity,
                                                        size_t *read)
{
    if (data == NULL || capacity == 0 || read == NULL || !forward.initialized) {
        return AIRDROP_FORWARD_READ_ERROR;
    }
    for (;;) {
        size_t count = 0;
        TaskHandle_t producer = NULL;
        bool consumer_mine = false;
        uint32_t file_id = 0;
        airdrop_relay_result_t result = AIRDROP_RELAY_INVALID_STATE;
        forward_lock();
        consumer_mine = forward.consumer_attached &&
                        forward.consumer_task == xTaskGetCurrentTaskHandle();
        file_id = forward.consumer_file_id;
        if (consumer_mine) {
            result = airdrop_relay_read(&forward.relay, data, capacity, &count);
            if (result == AIRDROP_RELAY_OK &&
                !airdrop_forward_file_table_add_delivered(&forward.files, file_id,
                                                          count)) {
                result = AIRDROP_RELAY_INVALID_STATE;
            }
            producer = forward.producer_task;
        }
        forward_unlock();
        if (!consumer_mine) {
            *read = 0;
            return AIRDROP_FORWARD_READ_ERROR;
        }
        if (result == AIRDROP_RELAY_OK) {
            *read = count;
            forward_notify(producer);
            return AIRDROP_FORWARD_READ_DATA;
        }
        if (result == AIRDROP_RELAY_END) {
            *read = 0;
            return AIRDROP_FORWARD_READ_END;
        }
        if (result == AIRDROP_RELAY_WOULD_BLOCK) {
            (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(FORWARD_WAIT_SLICE_MS));
            continue;
        }
        *read = 0;
        return AIRDROP_FORWARD_READ_ERROR;
    }
}

void airdrop_forward_http_close(bool completed)
{
    if (!forward.initialized) {
        return;
    }
    TaskHandle_t self = xTaskGetCurrentTaskHandle();
    TaskHandle_t producer = NULL;
    bool aborted = false;
    bool file_completed = false;
    uint32_t file_id = 0;
    forward_lock();
    if (forward.consumer_attached && forward.consumer_task == self) {
        file_id = forward.consumer_file_id;
        airdrop_forward_file_t *file =
            airdrop_forward_file_table_find_by_id(&forward.files, file_id);
        const bool valid_completion =
            completed && file != NULL &&
            file->state == AIRDROP_FORWARD_FILE_RECEIVING &&
            forward.relay.state == AIRDROP_RELAY_COMPLETE &&
            file->received == (uint64_t)file->size &&
            file->delivered == (uint64_t)file->size &&
            forward.relay.received == (uint64_t)file->size &&
            forward.relay.delivered == (uint64_t)file->size;
        if (valid_completion &&
            airdrop_forward_file_table_complete(&forward.files, file_id)) {
            file_completed = true;
        } else {
            (void)airdrop_forward_file_table_abort(&forward.files, file_id);
            if (relay_is_active(forward.relay.state)) {
                (void)airdrop_relay_abort(&forward.relay);
                aborted = true;
            } else {
                aborted = true;
            }
        }
        forward.consumer_attached = false;
        forward.consumer_task = NULL;
        forward.consumer_file_id = 0;
        producer = forward.producer_task;
    }
    forward_unlock();
    forward_notify(producer);
    if (file_completed) {
        ESP_LOGI(TAG, "AIRDROP-FORWARD-HTTP-CLOSE file_id=%u result=complete",
                 (unsigned)file_id);
    } else if (aborted) {
        ESP_LOGW(TAG, "AIRDROP-FORWARD-HTTP-CLOSED file_id=%u reason=consumer_abort",
                 (unsigned)file_id);
    }
}

bool airdrop_forward_status_json(char *out, size_t capacity)
{
    if (out == NULL || capacity == 0 || !forward.initialized) {
        return false;
    }
    airdrop_relay_snapshot_t snapshot;
    airdrop_forward_file_table_t files;
    bool consumer_attached = false;
    uint32_t consumer_file_id = 0;
    uint32_t upload_generation = 0;
    bool upload_active = false;
    forward_lock();
    airdrop_relay_snapshot(&forward.relay, &snapshot);
    files = forward.files;
    consumer_attached = forward.consumer_attached;
    consumer_file_id = forward.consumer_file_id;
    upload_generation = forward.upload_generation;
    upload_active = forward.upload_active;
    forward_unlock();

    const airdrop_forward_file_t *awaiting =
        airdrop_forward_file_table_find_awaiting(&files);
    const airdrop_forward_file_t *receiving =
        airdrop_forward_file_table_find_receiving(&files);
    const bool is_awaiting = awaiting != NULL && !consumer_attached;
    const uint32_t current_file_id =
        files.count != 0 ? files.files[files.count - 1].id : 0;
    const char *state_name = airdrop_relay_state_name(snapshot.state);
    if (is_awaiting) {
        // Even a zero-byte file (relay COMPLETE immediately) is presented as
        // awaiting confirmation, matching its per-file state.
        state_name = "streaming";
    } else if (receiving != NULL) {
        state_name = "streaming";
    } else if (!upload_active && files.count != 0 && snapshot.state == AIRDROP_RELAY_COMPLETE) {
        state_name = "complete";
    }
    char safe_name[96] = "";
    if (snapshot.meta_ready) {
        json_safe_name(snapshot.name, safe_name, sizeof(safe_name));
    }

    size_t used = 0;
    if (!json_append(out, capacity, &used,
                     "{\"enabled\":true,\"mode\":\"live-stream-multifile\","
                     "\"state\":\"%s\",\"generation\":%u,\"file_id\":%u,"
                     "\"upload_active\":%s,\"available\":%s,\"name\":\"%s\","
                     "\"size\":%u,\"buffered\":%u,\"received\":%" PRIu64 ","
                     "\"delivered\":%" PRIu64 ",\"consumer\":%s,\"awaiting\":%s,"
                     "\"accept_timeout_ms\":%u,\"file_count\":%u,\"files\":[",
                     state_name, (unsigned)upload_generation,
                     (unsigned)current_file_id, upload_active ? "true" : "false",
                     snapshot.meta_ready ? "true" : "false", safe_name,
                     (unsigned)snapshot.size, (unsigned)snapshot.buffered,
                     snapshot.received, snapshot.delivered,
                     consumer_attached ? "true" : "false",
                     is_awaiting ? "true" : "false",
                     (unsigned)FORWARD_CONFIRM_TIMEOUT_MS, (unsigned)files.count)) {
        return false;
    }
    for (size_t i = 0; i < files.count; ++i) {
        const airdrop_forward_file_t *file = &files.files[i];
        char file_name[96] = "";
        json_safe_name(file->name, file_name, sizeof(file_name));
        if (!json_append(out, capacity, &used,
                         "%s{\"id\":%u,\"index\":%u,\"name\":\"%s\",\"size\":%u,"
                         "\"state\":\"%s\",\"received\":%" PRIu64 ","
                         "\"delivered\":%" PRIu64 "}",
                         i == 0 ? "" : ",", (unsigned)file->id,
                         (unsigned)file->index, file_name, (unsigned)file->size,
                         airdrop_forward_file_state_name(file->state),
                         file->received, file->delivered)) {
            return false;
        }
    }
    (void)consumer_file_id;
    if (!json_append(out, capacity, &used, "]}\n")) {
        return false;
    }
    return used < capacity;
}

bool airdrop_forward_busy(void)
{
    if (!forward.initialized) {
        return false;
    }
    forward_lock();
    const bool busy = forward.upload_active || forward.consumer_attached ||
                      relay_is_active(forward.relay.state);
    forward_unlock();
    return busy;
}
