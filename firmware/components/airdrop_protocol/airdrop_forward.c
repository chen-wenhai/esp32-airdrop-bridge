#include "airdrop_forward.h"

#include <inttypes.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdkconfig.h"
#include "lwip/sockets.h"
#include "airdrop_dvzip_stream.h"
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
    // How long the upload may wait after its file metadata arrived for the
    // browser user to press "confirm receive". No file bytes are accumulated
    // during this wait: the TLS producer is parked on the first data chunk.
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
    bool initialized;
    bool upload_active;
    bool upload_sealed;
    TaskHandle_t producer_task;
    TaskHandle_t consumer_task;
    bool consumer_attached;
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

// The HTTP worker is not reading from the socket while it waits for upload
// metadata, so a browser that cancels the pending download (page closed,
// iframe removed, reload) would otherwise stay attached until the old fixed
// open timeout expired and block outgoing Sender jobs. Peek without consuming:
// 0 means FIN/orderly shutdown, a fatal error means the connection is gone,
// and EAGAIN/EWOULDBLOCK simply means the peer is still waiting for headers.
static bool forward_peer_alive(int socket_fd)
{
    if (socket_fd < 0) {
        return true;
    }
    char peek = 0;
    const int result = recv(socket_fd, &peek, 1, MSG_PEEK | MSG_DONTWAIT);
    if (result == 0) {
        return false;
    }
    if (result < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        return false;
    }
    return true;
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
    forward.initialized = true;
    ESP_LOGI(TAG, "AIRDROP-FORWARD-INIT ready=1 ring=%u dict=%u mode=bounded-ram no-storage",
             (unsigned)FORWARD_RING_BYTES, (unsigned)FORWARD_DICT_BYTES);
    return true;
}

static bool forward_wait_for_space(const uint8_t *data, size_t length)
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
        TaskHandle_t consumer = consumer_attached ? forward.consumer_task : NULL;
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
            ESP_LOGW(TAG, "AIRDROP-FORWARD-STALL reason=%s bytes=%u elapsed_ms=%" PRId64,
                     consumer_attached ? "slow_consumer" : "no_consumer",
                     (unsigned)offset, (now_us - wait_started_us) / 1000LL);
            return false;
        }
        // A notification fires when the consumer frees ring space or attaches.
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(FORWARD_WAIT_SLICE_MS));
    }
    return true;
}

// First main-file chunk: wait until the browser confirms and attaches its
// download consumer. The producer stays here without writing payload bytes,
// so a small file cannot finish (and report success to the iPhone) before the
// Windows user explicitly confirmed it. No complete file is buffered.
static bool forward_wait_for_consumer(void)
{
    const int64_t started_us = esp_timer_get_time();
    for (;;) {
        forward_lock();
        const bool consumer_attached = forward.consumer_attached;
        const airdrop_relay_state_t state = forward.relay.state;
        forward_unlock();
        if (consumer_attached) {
            return true;
        }
        if (!relay_is_active(state)) {
            return false;
        }
        if (esp_timer_get_time() - started_us >=
            (int64_t)FORWARD_CONFIRM_TIMEOUT_MS * 1000LL) {
            ESP_LOGW(TAG, "AIRDROP-FORWARD-CONFIRM-TIMEOUT reason=no_confirmation elapsed_ms=%u",
                     (unsigned)FORWARD_CONFIRM_TIMEOUT_MS);
            return false;
        }
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(FORWARD_WAIT_SLICE_MS));
    }
}

static bool airdrop_forward_sink(void *context, const char *name,
                                 size_t declared_size, const uint8_t *data, size_t length)
{
    (void)context;
    if (name == NULL || (length != 0 && data == NULL)) {
        return false;
    }
    const char *base = safe_basename(name);
    if (base == NULL) {
        ESP_LOGE(TAG, "AIRDROP-FORWARD-FILE result=reject reason=unsafe_name");
        return false;
    }
    if (base[0] == '.' && base[1] == '_') {
        // AppleDouble metadata sidecar: not the user file, never forwarded.
        return true;
    }
    if (declared_size == 0 || declared_size > UINT32_MAX ||
        strlen(base) >= sizeof(forward.relay.name)) {
        ESP_LOGE(TAG, "AIRDROP-FORWARD-FILE result=reject reason=unsupported_size_or_name");
        return false;
    }

    bool first_file = false;
    TaskHandle_t consumer = NULL;
    forward_lock();
    if (forward.relay.state == AIRDROP_RELAY_OPEN) {
        if (airdrop_relay_set_file(&forward.relay, base, (uint32_t)declared_size) !=
            AIRDROP_RELAY_OK) {
            forward_unlock();
            return false;
        }
        first_file = true;
        consumer = forward.consumer_attached ? forward.consumer_task : NULL;
    } else if (forward.relay.state == AIRDROP_RELAY_STREAMING) {
        if (strcmp(forward.relay.name, base) != 0 ||
            forward.relay.declared_size != (uint32_t)declared_size) {
            forward_unlock();
            ESP_LOGE(TAG, "AIRDROP-FORWARD-FILE result=reject reason=multiple_main_files");
            return false;
        }
    } else {
        forward_unlock();
        return false;
    }
    forward_unlock();
    if (first_file) {
        ESP_LOGI(TAG, "AIRDROP-FORWARD-FILE-START name=\"%s\" declared=%u ring=%u",
                 base, (unsigned)declared_size, (unsigned)FORWARD_RING_BYTES);
        forward_notify(consumer);
        if (!forward_wait_for_consumer()) {
            ESP_LOGW(TAG, "AIRDROP-FORWARD-CONFIRM-FAIL name=\"%s\" result=declined_or_timeout",
                     base);
            return false;
        }
        ESP_LOGI(TAG, "AIRDROP-FORWARD-CONFIRMED name=\"%s\"", base);
    }
    return forward_wait_for_space(data, length);
}

airdrop_forward_result_t airdrop_forward_upload_begin(void)
{
    if (!airdrop_forward_init()) {
        return AIRDROP_FORWARD_ERROR;
    }
    TaskHandle_t waiting_consumer = NULL;
    forward_lock();
    if (forward.upload_active) {
        forward_unlock();
        return AIRDROP_FORWARD_BUSY;
    }
    if (forward.relay.state == AIRDROP_RELAY_DRAINING && !forward.consumer_attached) {
        // A late, unclaimed download of a small completed file must not block
        // the next upload forever. Once a consumer is attached, preserve the
        // session until it finishes draining or disconnects.
        (void)airdrop_relay_abort(&forward.relay);
    }
    const airdrop_relay_result_t result = airdrop_relay_start_upload(&forward.relay);
    if (result != AIRDROP_RELAY_OK) {
        forward_unlock();
        return result == AIRDROP_RELAY_INVALID_STATE ? AIRDROP_FORWARD_BUSY
                                                      : AIRDROP_FORWARD_ERROR;
    }
    forward.upload_active = true;
    forward.upload_sealed = false;
    forward.producer_task = xTaskGetCurrentTaskHandle();
    waiting_consumer = forward.consumer_attached ? forward.consumer_task : NULL;
    forward_unlock();

    airdrop_cpio_stream_init(&forward.cpio, airdrop_forward_sink, NULL, SIZE_MAX);
    const airdrop_upload_result_t stream_result = airdrop_dvzip_stream_init(
        &forward.dvzip, &forward.cpio, forward.dict, FORWARD_DICT_BYTES);
    if (stream_result != AIRDROP_UPLOAD_OK) {
        airdrop_forward_upload_abort();
        return AIRDROP_FORWARD_ERROR;
    }
    forward_notify(waiting_consumer);
    ESP_LOGI(TAG, "AIRDROP-FORWARD-UPLOAD-START mode=stream pid=%u",
             (unsigned)(uintptr_t)xTaskGetCurrentTaskHandle());
    return AIRDROP_FORWARD_OK;
}

airdrop_upload_result_t airdrop_forward_upload_feed(const uint8_t *data, size_t length)
{
    if (!forward.upload_active || forward.upload_sealed) {
        return AIRDROP_UPLOAD_ERR_CORRUPT;
    }
    return airdrop_dvzip_stream_feed(&forward.dvzip, data, length);
}

airdrop_upload_result_t airdrop_forward_upload_seal(void)
{
    if (!forward.upload_active || forward.upload_sealed) {
        return AIRDROP_UPLOAD_ERR_CORRUPT;
    }
    const airdrop_upload_result_t result =
        airdrop_dvzip_stream_finish(&forward.dvzip);
    if (result != AIRDROP_UPLOAD_OK) {
        return result;
    }
    forward_lock();
    const airdrop_relay_state_t state = forward.relay.state;
    const bool lengths_ok = forward.relay.meta_ready && forward.relay.producer_done == false &&
                            forward.relay.received == (uint64_t)forward.relay.declared_size;
    forward_unlock();
    if (state != AIRDROP_RELAY_STREAMING || !lengths_ok) {
        return AIRDROP_UPLOAD_ERR_TRUNCATED;
    }
    forward.upload_sealed = true;
    return AIRDROP_UPLOAD_OK;
}

bool airdrop_forward_upload_complete(void)
{
    bool ok = false;
    TaskHandle_t consumer = NULL;
    forward_lock();
    if (forward.upload_active && forward.upload_sealed) {
        ok = airdrop_relay_finish(&forward.relay) == AIRDROP_RELAY_OK;
        consumer = forward.consumer_attached ? forward.consumer_task : NULL;
        forward.upload_active = false;
        forward.upload_sealed = false;
        forward.producer_task = NULL;
    }
    forward_unlock();
    airdrop_dvzip_stream_deinit(&forward.dvzip);
    forward_notify(consumer);
    if (ok) {
        ESP_LOGI(TAG, "AIRDROP-FORWARD-UPLOAD-COMPLETE result=ok");
    }
    return ok;
}

bool airdrop_forward_upload_cancelled(void)
{
    if (!forward.initialized) {
        return false;
    }
    forward_lock();
    const bool cancelled = forward.upload_active &&
                           forward.relay.state == AIRDROP_RELAY_ABORTED;
    forward_unlock();
    return cancelled;
}

bool airdrop_forward_upload_semantic_complete(void)
{
    if (!forward.initialized || !forward.upload_active || forward.upload_sealed) {
        return false;
    }
    if (!airdrop_dvzip_stream_complete(&forward.dvzip)) {
        return false;
    }
    forward_lock();
    const bool delivered = forward.relay.state == AIRDROP_RELAY_STREAMING &&
                           forward.relay.meta_ready &&
                           forward.relay.received == (uint64_t)forward.relay.declared_size;
    forward_unlock();
    return delivered;
}

bool airdrop_forward_decline_pending(void)
{
    if (!forward.initialized) {
        return false;
    }
    TaskHandle_t producer = NULL;
    bool declined = false;
    forward_lock();
    const bool awaiting = forward.upload_active && !forward.consumer_attached &&
                          forward.relay.meta_ready &&
                          (forward.relay.state == AIRDROP_RELAY_STREAMING ||
                           forward.relay.state == AIRDROP_RELAY_DRAINING);
    if (awaiting) {
        (void)airdrop_relay_abort(&forward.relay);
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
    forward_lock();
    if (forward.relay.state == AIRDROP_RELAY_OPEN ||
        forward.relay.state == AIRDROP_RELAY_STREAMING ||
        forward.relay.state == AIRDROP_RELAY_DRAINING) {
        (void)airdrop_relay_abort(&forward.relay);
        had_active = true;
    }
    consumer = forward.consumer_attached ? forward.consumer_task : NULL;
    forward.upload_active = false;
    forward.upload_sealed = false;
    forward.producer_task = NULL;
    forward_unlock();
    airdrop_dvzip_stream_deinit(&forward.dvzip);
    forward_notify(consumer);
    if (had_active) {
        ESP_LOGW(TAG, "AIRDROP-FORWARD-UPLOAD-ABORTED");
    }
}

bool airdrop_forward_http_open(int socket_fd, airdrop_forward_file_info_t *info)
{
    if (info == NULL || !airdrop_forward_init()) {
        return false;
    }
    TaskHandle_t self = xTaskGetCurrentTaskHandle();
    bool active_at_attach = false;
    uint32_t start_generation = 0;
    TaskHandle_t producer = NULL;
    forward_lock();
    if (forward.consumer_attached) {
        forward_unlock();
        return false;
    }
    forward.consumer_attached = true;
    forward.consumer_task = self;
    active_at_attach = relay_is_active(forward.relay.state);
    start_generation = forward.relay.generation;
    producer = forward.producer_task;
    forward_unlock();
    forward_notify(producer);
    ESP_LOGI(TAG, "AIRDROP-FORWARD-HTTP-ATTACH awaiting=upload fd=%d", socket_fd);

    bool ok = false;
    bool peer_closed = false;
    for (;;) {
        bool meta_ready = false;
        airdrop_relay_state_t state = AIRDROP_RELAY_IDLE;
        uint32_t generation = 0;
        char name[sizeof(info->name)];
        uint32_t size = 0;
        forward_lock();
        state = forward.relay.state;
        generation = forward.relay.generation;
        meta_ready = forward.relay.meta_ready;
        if (meta_ready) {
            memcpy(name, forward.relay.name, sizeof(name));
            size = forward.relay.declared_size;
        }
        forward_unlock();

        if ((state == AIRDROP_RELAY_STREAMING || state == AIRDROP_RELAY_DRAINING) &&
            meta_ready) {
            memcpy(info->name, name, sizeof(info->name));
            info->size = size;
            ESP_LOGI(TAG, "AIRDROP-FORWARD-HTTP-START name=\"%s\" declared=%u state=%s",
                     info->name, (unsigned)info->size, airdrop_relay_state_name(state));
            ok = true;
            break;
        }
        if (state == AIRDROP_RELAY_ABORTED || state == AIRDROP_RELAY_COMPLETE ||
            state == AIRDROP_RELAY_IDLE || state == AIRDROP_RELAY_OPEN) {
            const bool terminal = state == AIRDROP_RELAY_ABORTED ||
                                  state == AIRDROP_RELAY_COMPLETE;
            if (terminal && (active_at_attach || generation != start_generation)) {
                ESP_LOGW(TAG, "AIRDROP-FORWARD-HTTP-OPEN-FAIL state=%s generation=%u",
                         airdrop_relay_state_name(state), (unsigned)generation);
                break;
            }
        }
        if (!forward_peer_alive(socket_fd)) {
            peer_closed = true;
            ESP_LOGI(TAG, "AIRDROP-FORWARD-HTTP-OPEN-CANCELLED reason=peer_closed fd=%d",
                     socket_fd);
            break;
        }
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(200));
    }
    if (!ok) {
        bool abort_session = false;
        forward_lock();
        if (forward.consumer_attached && forward.consumer_task == self) {
            forward.consumer_attached = false;
            forward.consumer_task = NULL;
        }
        // This request was the only consumer. If an upload is active now
        // (including one that started after we attached but before metadata
        // was ready), nobody else can drain it: abort instead of leaving the
        // producer blocked on a full ring until the no-consumer timeout.
        if (relay_is_active(forward.relay.state)) {
            (void)airdrop_relay_abort(&forward.relay);
            abort_session = true;
        }
        producer = forward.producer_task;
        forward_unlock();
        forward_notify(producer);
        if (abort_session) {
            ESP_LOGW(TAG, "AIRDROP-FORWARD-HTTP-OPEN-ABORTED reason=consumer_unavailable");
        } else if (peer_closed) {
            ESP_LOGI(TAG, "AIRDROP-FORWARD-HTTP-DETACHED reason=peer_closed");
        }
    }
    return ok;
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
        forward_lock();
        const airdrop_relay_result_t result =
            airdrop_relay_read(&forward.relay, data, capacity, &count);
        producer = forward.producer_task;
        forward_unlock();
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
    forward_lock();
    if (forward.consumer_attached && forward.consumer_task == self) {
        forward.consumer_attached = false;
        forward.consumer_task = NULL;
        if (!completed && relay_is_active(forward.relay.state)) {
            (void)airdrop_relay_abort(&forward.relay);
            aborted = true;
        }
    }
    producer = forward.producer_task;
    forward_unlock();
    forward_notify(producer);
    if (aborted) {
        ESP_LOGW(TAG, "AIRDROP-FORWARD-HTTP-CLOSED reason=consumer_abort");
    }
}

bool airdrop_forward_status_json(char *out, size_t capacity)
{
    if (out == NULL || capacity == 0 || !forward.initialized) {
        return false;
    }
    airdrop_relay_snapshot_t snapshot;
    forward_lock();
    airdrop_relay_snapshot(&forward.relay, &snapshot);
    const bool consumer_attached = forward.consumer_attached;
    forward_unlock();
    const bool awaiting = snapshot.meta_ready && !consumer_attached &&
                          (snapshot.state == AIRDROP_RELAY_STREAMING ||
                           snapshot.state == AIRDROP_RELAY_DRAINING);
    char safe_name[96] = "";
    if (snapshot.meta_ready) {
        size_t used = 0;
        for (size_t index = 0; snapshot.name[index] != '\0' &&
                               used + 1 < sizeof(safe_name); ++index) {
            const unsigned char value = (unsigned char)snapshot.name[index];
            const bool safe = (value >= 'a' && value <= 'z') ||
                              (value >= 'A' && value <= 'Z') ||
                              (value >= '0' && value <= '9') ||
                              value == '.' || value == '-' || value == '_' || value == ' ';
            safe_name[used++] = safe ? (char)value : '_';
        }
        safe_name[used] = '\0';
    }
    const int length = snprintf(
        out, capacity,
        "{\"enabled\":true,\"mode\":\"live-stream\",\"state\":\"%s\","
        "\"generation\":%u,"
        "\"available\":%s,\"name\":\"%s\",\"size\":%u,"
        "\"buffered\":%u,\"received\":%" PRIu64 ",\"delivered\":%" PRIu64 ","
        "\"consumer\":%s,\"awaiting\":%s,\"accept_timeout_ms\":%u}\n",
        airdrop_relay_state_name(snapshot.state),
        (unsigned)snapshot.generation,
        snapshot.meta_ready ? "true" : "false", safe_name,
        (unsigned)snapshot.size, (unsigned)snapshot.buffered,
        snapshot.received, snapshot.delivered,
        consumer_attached ? "true" : "false",
        awaiting ? "true" : "false",
        (unsigned)FORWARD_CONFIRM_TIMEOUT_MS);
    return length > 0 && (size_t)length < capacity;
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
