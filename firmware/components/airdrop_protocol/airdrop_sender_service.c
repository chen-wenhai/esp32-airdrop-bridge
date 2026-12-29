#include "sdkconfig.h"

#if CONFIG_BRIDGE_AIRDROP_SENDER && CONFIG_USB_NCM_AIRDROP_RECEIVER

#include "airdrop_sender_service.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>

#include "airdrop_forward.h"
#include "airdrop_sender.h"
#include "airdrop_uti.h"
#include "airdrop_sender_peer.h"
#include "airdrop_sender_session.h"
#include "airdrop_sender_tls.h"
#include "awdl_netif.h"
#include "ble_airdrop.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#define SENDER_PEER_TIMEOUT_MS 60000U
#define SENDER_CONNECT_CANCELLED (-2)

static const char *TAG = "airdrop_sender";

typedef enum {
    SENDER_SERVICE_IDLE = 0,
    SENDER_SERVICE_STAGING,
    SENDER_SERVICE_STAGED,
    SENDER_SERVICE_DISCOVERING,
    SENDER_SERVICE_PEER_FOUND,
    SENDER_SERVICE_CONNECTING,
    SENDER_SERVICE_TLS_HANDSHAKE,
    SENDER_SERVICE_WAITING_ACCEPT,
    SENDER_SERVICE_UPLOADING,
    SENDER_SERVICE_COMPLETE,
    SENDER_SERVICE_FAILED,
    SENDER_SERVICE_REJECTED,
    SENDER_SERVICE_CANCELLED,
    SENDER_SERVICE_UNCERTAIN,
} sender_service_state_t;

static SemaphoreHandle_t service_lock;
static TaskHandle_t service_task;
static portMUX_TYPE peer_lock = portMUX_INITIALIZER_UNLOCKED;
static airdrop_sender_peer_table_t peer_table;
static size_t query_cursor;
static unsigned query_tick;
static volatile bool discovery_active;
static bool target_selected;
static airdrop_sender_peer_t selected_target_peer;

static sender_service_state_t service_state = SENDER_SERVICE_IDLE;
static uint8_t *staged_file;
static uint32_t staged_size;
static uint32_t staged_written;
static char staged_name[AIRDROP_SENDER_FILE_NAME_BYTES];
static uint32_t generation;
static uint64_t sent_bytes;
static char error_code[40];
static bool cancel_requested;

static bool service_cancel_callback(void *context)
{
    (void)context;
    if (service_lock == NULL) {
        return false;
    }
    xSemaphoreTake(service_lock, portMAX_DELAY);
    const bool cancelled = cancel_requested;
    xSemaphoreGive(service_lock);
    return cancelled;
}

static const char *state_name(sender_service_state_t state)
{
    switch (state) {
    case SENDER_SERVICE_IDLE:
        return "idle";
    case SENDER_SERVICE_STAGING:
        return "staging";
    case SENDER_SERVICE_STAGED:
        return "staged";
    case SENDER_SERVICE_DISCOVERING:
        return "discovering";
    case SENDER_SERVICE_PEER_FOUND:
        return "peer_found";
    case SENDER_SERVICE_CONNECTING:
        return "connecting";
    case SENDER_SERVICE_TLS_HANDSHAKE:
        return "tls_handshake";
    case SENDER_SERVICE_WAITING_ACCEPT:
        return "waiting_accept";
    case SENDER_SERVICE_UPLOADING:
        return "uploading";
    case SENDER_SERVICE_COMPLETE:
        return "complete";
    case SENDER_SERVICE_FAILED:
        return "failed";
    case SENDER_SERVICE_REJECTED:
        return "rejected";
    case SENDER_SERVICE_CANCELLED:
        return "cancelled";
    case SENDER_SERVICE_UNCERTAIN:
        return "uncertain";
    default:
        return "unknown";
    }
}

static bool state_is_busy(sender_service_state_t state)
{
    return state == SENDER_SERVICE_STAGING || state == SENDER_SERVICE_DISCOVERING ||
           state == SENDER_SERVICE_PEER_FOUND || state == SENDER_SERVICE_CONNECTING ||
           state == SENDER_SERVICE_TLS_HANDSHAKE || state == SENDER_SERVICE_WAITING_ACCEPT ||
           state == SENDER_SERVICE_UPLOADING;
}

static bool state_can_replace_file(sender_service_state_t state)
{
    return state == SENDER_SERVICE_IDLE || state == SENDER_SERVICE_STAGED ||
           state == SENDER_SERVICE_COMPLETE || state == SENDER_SERVICE_FAILED ||
           state == SENDER_SERVICE_REJECTED || state == SENDER_SERVICE_CANCELLED ||
           state == SENDER_SERVICE_UNCERTAIN;
}

static void set_state(sender_service_state_t state, const char *error)
{
    if (service_lock == NULL) {
        return;
    }
    xSemaphoreTake(service_lock, portMAX_DELAY);
    service_state = state;
    if (error != NULL) {
        snprintf(error_code, sizeof(error_code), "%s", error);
    }
    xSemaphoreGive(service_lock);
}

static bool set_query(airdrop_mdns_query_request_t *request, const char *name, uint16_t type)
{
    const size_t length = strlen(name);
    if (length == 0 || length >= sizeof(request->name)) {
        return false;
    }
    memcpy(request->name, name, length + 1);
    request->type = type;
    request->unicast_response = false;
    return true;
}

bool airdrop_sender_next_query(airdrop_mdns_query_request_t *request)
{
    if (!request || !discovery_active) {
        return false;
    }
    bool have = false;
    portENTER_CRITICAL(&peer_lock);
    if (!discovery_active) {
        portEXIT_CRITICAL(&peer_lock);
        return false;
    }
    const size_t count = peer_table.count;
    if (airdrop_sender_peer_select(&peer_table) != NULL) {
        portEXIT_CRITICAL(&peer_lock);
        return false;
    }
    for (size_t pass = 0; pass < AIRDROP_SENDER_MAX_PEERS && !have && count > 0; ++pass) {
        const size_t index = (query_cursor + pass) % count;
        const airdrop_sender_peer_t *peer = &peer_table.peers[index];
        bool chosen = false;
        if (!peer->has_ptr) {
            chosen = set_query(request, "_airdrop._tcp.local", 12);
        } else if (!peer->has_srv || peer->port == 0) {
            // peer_complete() also rejects port 0. Re-query the SRV record
            // instead of stopping all queries once every flag is set.
            chosen = set_query(request, peer->instance, 33);
        } else if (!peer->has_txt) {
            chosen = set_query(request, peer->instance, 16);
        } else if (!peer->has_aaaa) {
            chosen = set_query(request, peer->host, 28);
        }
        if (chosen) {
            query_cursor = (index + 1) % count;
            have = true;
        }
    }
    if (!have && count == 0) {
        have = set_query(request, "_airdrop._tcp.local", 12);
    }
    if (have) {
        request->unicast_response = query_tick < 4U ? true : ((query_tick & 1U) == 0U);
    }
    ++query_tick;
    portEXIT_CRITICAL(&peer_lock);
    return have;
}

void airdrop_sender_observe_mdns(const airdrop_mdns_message_t *message)
{
    if (!message || !message->is_response || !discovery_active) {
        return;
    }
    char selected[AIRDROP_SENDER_NAME_BYTES] = {0};
    char current[AIRDROP_SENDER_NAME_BYTES] = {0};
    bool had_complete = false;
    bool has_complete = false;
    size_t previous_count = 0;
    size_t current_count = 0;
    portENTER_CRITICAL(&peer_lock);
    if (!discovery_active) {
        portEXIT_CRITICAL(&peer_lock);
        return;
    }
    const airdrop_sender_peer_t *before = airdrop_sender_peer_select(&peer_table);
    if (before != NULL) {
        had_complete = true;
        memcpy(selected, before->instance, sizeof(selected));
        selected[sizeof(selected) - 1] = '\0';
    }
    previous_count = peer_table.count;
    airdrop_sender_peer_table_add_message(&peer_table, message);
    current_count = peer_table.count;
    const airdrop_sender_peer_t *after = airdrop_sender_peer_select(&peer_table);
    if (after != NULL) {
        has_complete = true;
        memcpy(current, after->instance, sizeof(current));
        current[sizeof(current) - 1] = '\0';
    }
    portEXIT_CRITICAL(&peer_lock);
    if (current_count != previous_count || (has_complete && (!had_complete || strcmp(selected, current) != 0))) {
        ESP_LOGI(TAG, "SENDER-MDNS-RX peers=%u complete=%d instance=%s",
                 (unsigned)current_count, has_complete ? 1 : 0,
                 has_complete ? current : "-");
    }
}

static void stop_discovery(void)
{
    portENTER_CRITICAL(&peer_lock);
    discovery_active = false;
    portEXIT_CRITICAL(&peer_lock);
}

// Runs only on the service task after it has stopped using its local
// file_data pointer. Releases the PSRAM staging buffer and publishes the
// explicit cancelled terminal state.
static void discard_staged_after_cancel(void)
{
    stop_discovery();
    (void)ble_airdrop_stop();
    uint8_t *old = NULL;
    xSemaphoreTake(service_lock, portMAX_DELAY);
    old = staged_file;
    staged_file = NULL;
    staged_size = 0;
    staged_written = 0;
    staged_name[0] = '\0';
    sent_bytes = 0;
    snprintf(error_code, sizeof(error_code), "%s", "cancelled");
    service_state = SENDER_SERVICE_CANCELLED;
    cancel_requested = false;
    xSemaphoreGive(service_lock);
    if (old != NULL) {
        heap_caps_free(old);
    }
    ESP_LOGW(TAG, "SENDER-RESULT ok=0 error=cancelled");
    ESP_LOGI(TAG, "SENDER-CANCEL cleaned socket/tls/staged_psram");
}

static void begin_discovery(void)
{
    portENTER_CRITICAL(&peer_lock);
    airdrop_sender_peer_table_reset(&peer_table);
    target_selected = false;
    memset(&selected_target_peer, 0, sizeof(selected_target_peer));
    query_cursor = 0;
    query_tick = 0;
    discovery_active = true;
    portEXIT_CRITICAL(&peer_lock);
}

// Keeps mDNS discovery running while the browser lists complete targets and
// waits for the user to pick one. Nothing is connected until the user selects.
static bool wait_for_selected_peer(airdrop_sender_peer_t *selected)
{
    for (unsigned attempt = 0; attempt < SENDER_PEER_TIMEOUT_MS / 100U; ++attempt) {
        if (service_cancel_callback(NULL)) {
            return false;
        }
        bool chosen = false;
        portENTER_CRITICAL(&peer_lock);
        if (target_selected) {
            *selected = selected_target_peer;
            chosen = true;
        }
        portEXIT_CRITICAL(&peer_lock);
        if (chosen) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return false;
}

static int connect_tcp(const uint8_t ipv6[16], uint16_t port)
{
    if (service_cancel_callback(NULL)) {
        return SENDER_CONNECT_CANCELLED;
    }
    const int fd = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        ESP_LOGE(TAG, "SENDER-TCP socket failed errno=%d", errno);
        return -1;
    }
    const int no_delay = 1;
    if (setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &no_delay, sizeof(no_delay)) != 0) {
        ESP_LOGE(TAG, "SENDER-TCP TCP_NODELAY failed errno=%d", errno);
        close(fd);
        return -1;
    }
    const int socket_flags = fcntl(fd, F_GETFL, 0);
    if (socket_flags < 0) {
        ESP_LOGE(TAG, "SENDER-TCP F_GETFL failed errno=%d", errno);
        close(fd);
        return -1;
    }
    if (fcntl(fd, F_SETFL, socket_flags | O_NONBLOCK) < 0) {
        ESP_LOGE(TAG, "SENDER-TCP F_SETFL failed errno=%d", errno);
        close(fd);
        return -1;
    }
    char address_text[64] = {0};
    (void)airdrop_sender_format_ipv6_host(ipv6, address_text, sizeof(address_text));
    const int scope_id = awdl_netif_get_index();
    if (scope_id < 0) {
        ESP_LOGE(TAG, "SENDER-TCP awdl netif index unavailable");
        close(fd);
        return -1;
    }
    struct sockaddr_in6 address;
    memset(&address, 0, sizeof(address));
    address.sin6_family = AF_INET6;
    address.sin6_port = htons(port);
    address.sin6_scope_id = (uint32_t)scope_id;
    memcpy(address.sin6_addr.s6_addr, ipv6, 16);
    ESP_LOGI(TAG, "SENDER-TCP connect dst=%s port=%u scope=%d link=%d ip6_state=%d", address_text,
             (unsigned)port, scope_id, awdl_netif_link_ready() ? 1 : 0, awdl_netif_ip6_state());
    uint8_t local_ipv6[16];
    if (awdl_netif_local_ipv6(local_ipv6)) {
        struct sockaddr_in6 local;
        memset(&local, 0, sizeof(local));
        local.sin6_family = AF_INET6;
        local.sin6_scope_id = (uint32_t)scope_id;
        memcpy(local.sin6_addr.s6_addr, local_ipv6, 16);
        const int bind_result = bind(fd, (const struct sockaddr *)&local, sizeof(local));
        ESP_LOGI(TAG, "SENDER-TCP bind result=%d errno=%d", bind_result,
                 bind_result == 0 ? 0 : errno);
        if (bind_result != 0) {
            close(fd);
            return -1;
        }
    }
    const int result = connect(fd, (const struct sockaddr *)&address, sizeof(address));
    if (result == 0) {
        return fd;
    }
    if (errno != EINPROGRESS) {
        ESP_LOGE(TAG, "SENDER-TCP connect failed errno=%d", errno);
        close(fd);
        return -1;
    }
    const int64_t deadline_us = esp_timer_get_time() + 15000000LL;
    while (esp_timer_get_time() < deadline_us) {
        if (service_cancel_callback(NULL)) {
            ESP_LOGI(TAG, "SENDER-TCP cancelled");
            close(fd);
            return SENDER_CONNECT_CANCELLED;
        }
        fd_set writable;
        FD_ZERO(&writable);
        FD_SET(fd, &writable);
        const int64_t remaining_us = deadline_us - esp_timer_get_time();
        const int64_t slice_us = remaining_us < 100000LL ? remaining_us : 100000LL;
        struct timeval timeout = {
            .tv_sec = (time_t)(slice_us / 1000000LL),
            .tv_usec = (suseconds_t)(slice_us % 1000000LL),
        };
        const int ready = select(fd + 1, NULL, &writable, NULL, &timeout);
        if (ready > 0 && FD_ISSET(fd, &writable)) {
            int error = 0;
            socklen_t error_length = sizeof(error);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &error_length) != 0) {
                ESP_LOGE(TAG, "SENDER-TCP SO_ERROR query failed errno=%d", errno);
                close(fd);
                return -1;
            }
            if (error_length != sizeof(error)) {
                ESP_LOGE(TAG, "SENDER-TCP SO_ERROR unexpected length=%u",
                         (unsigned)error_length);
                close(fd);
                return -1;
            }
            if (error == 0) {
                if (service_cancel_callback(NULL)) {
                    close(fd);
                    return SENDER_CONNECT_CANCELLED;
                }
                return fd;
            }
            ESP_LOGE(TAG, "SENDER-TCP connect error=%d", error);
            close(fd);
            return -1;
        }
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            ESP_LOGE(TAG, "SENDER-TCP select failed errno=%d", errno);
            close(fd);
            return -1;
        }
    }
    ESP_LOGE(TAG, "SENDER-TCP timeout");
    close(fd);
    return -1;
}

static bool report_progress(void *context, airdrop_sender_progress_event_t event,
                            uint64_t done, uint64_t total)
{
    (void)context;
    if (service_lock == NULL) {
        return false;
    }
    bool upload_begin = false;
    bool upload_bytes_done = false;
    xSemaphoreTake(service_lock, portMAX_DELAY);
    if (cancel_requested) {
        xSemaphoreGive(service_lock);
        return false;
    }
    if (event == AIRDROP_SENDER_PROGRESS_ASK_WAIT) {
        service_state = SENDER_SERVICE_WAITING_ACCEPT;
        sent_bytes = 0;
    } else if (event == AIRDROP_SENDER_PROGRESS_UPLOAD_BEGIN) {
        service_state = SENDER_SERVICE_UPLOADING;
        sent_bytes = 0;
        upload_begin = true;
    } else if (event == AIRDROP_SENDER_PROGRESS_UPLOAD_BYTES) {
        sent_bytes = done;
        upload_bytes_done = total != 0 && done == total;
    }
    xSemaphoreGive(service_lock);
    if (upload_begin) {
        // Single low-overhead boundary log used by tools/analyze_sender_perf.py
        // to measure pure Upload time (excludes BLE, discovery, TCP/TLS and
        // the iPhone user-accept wait). Not emitted per chunk.
        ESP_LOGI(TAG, "SENDER-UPLOAD-BEGIN bytes=%llu", (unsigned long long)total);
    } else if (upload_bytes_done) {
        // Emitted once when the last original file byte has been handed to
        // the chunked/dvzip writer, before TRAILER/final chunk/response wait.
        ESP_LOGI(TAG, "SENDER-UPLOAD-SENT bytes=%llu", (unsigned long long)done);
    }
    return true;
}

static void sender_service_task(void *argument)
{
    (void)argument;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (service_cancel_callback(NULL)) {
            discard_staged_after_cancel();
            continue;
        }
        char name[AIRDROP_SENDER_FILE_NAME_BYTES];
        uint8_t *file_data = NULL;
        uint32_t file_size = 0;
        xSemaphoreTake(service_lock, portMAX_DELAY);
        if (service_state == SENDER_SERVICE_DISCOVERING && staged_file != NULL && staged_size != 0) {
            memcpy(name, staged_name, sizeof(name));
            file_data = staged_file;
            file_size = staged_size;
        }
        xSemaphoreGive(service_lock);
        if (file_data == NULL) {
            set_state(SENDER_SERVICE_FAILED, "no_file");
            stop_discovery();
            continue;
        }
        ESP_LOGI(TAG, "SENDER-START name=\"%s\" size=%u type=%s max=%u", name, (unsigned)file_size,
                 airdrop_uti_for_file_name(name), (unsigned)AIRDROP_SENDER_SERVICE_MAX_FILE_BYTES);
        const esp_err_t wake_result = ble_airdrop_start(CONFIG_BRIDGE_BLE_AIRDROP_DURATION_MS);
        if (wake_result != ESP_OK) {
            ESP_LOGW(TAG, "SENDER-BLE wake trigger result=%s", esp_err_to_name(wake_result));
        }
        airdrop_sender_peer_t peer;
        if (!wait_for_selected_peer(&peer)) {
            if (service_cancel_callback(NULL)) {
                discard_staged_after_cancel();
                continue;
            }
            // No further BLE wake is useful after discovery failed/timed out;
            // release the controller/radio before returning to idle.
            (void)ble_airdrop_stop();
            bool had_candidates = false;
            portENTER_CRITICAL(&peer_lock);
            for (size_t i = 0; i < peer_table.count; ++i) {
                if (airdrop_sender_peer_complete(&peer_table.peers[i])) {
                    had_candidates = true;
                    break;
                }
            }
            portEXIT_CRITICAL(&peer_lock);
            stop_discovery();
            const char *failure = had_candidates ? "target_timeout" : "peer_timeout";
            ESP_LOGE(TAG, "SENDER-RESULT ok=0 error=%s", failure);
            set_state(SENDER_SERVICE_FAILED, failure);
            continue;
        }
        if (service_cancel_callback(NULL)) {
            discard_staged_after_cancel();
            continue;
        }
        // The target is chosen and mDNS discovery is complete; BLE wake is no
        // longer needed. Release the NimBLE controller early so it stops
        // sharing radio time with TCP/TLS/AWDL and the upcoming Upload.
        const esp_err_t ble_stop_result = ble_airdrop_stop();
        ESP_LOGI(TAG, "SENDER-BLE stop after_peer=1 result=%s",
                 esp_err_to_name(ble_stop_result));
        stop_discovery();
        set_state(SENDER_SERVICE_PEER_FOUND, NULL);
        char peer_address[64] = {0};
        (void)airdrop_sender_format_ipv6_host(peer.ipv6, peer_address, sizeof(peer_address));
        ESP_LOGI(TAG, "SENDER-PEER instance=%s host=%s ipv6=%s port=%u flags=%lu", peer.instance,
                 peer.host, peer_address, (unsigned)peer.port, (unsigned long)peer.flags);
        set_state(SENDER_SERVICE_CONNECTING, NULL);
        const int fd = connect_tcp(peer.ipv6, peer.port);
        if (fd == SENDER_CONNECT_CANCELLED || service_cancel_callback(NULL)) {
            if (fd >= 0) {
                close(fd);
            }
            discard_staged_after_cancel();
            continue;
        }
        if (fd < 0) {
            ESP_LOGE(TAG, "SENDER-RESULT ok=0 error=tcp_failed");
            set_state(SENDER_SERVICE_FAILED, "tcp_failed");
            continue;
        }
        ESP_LOGI(TAG, "SENDER-TCP connected peer=%s port=%u", peer.host, (unsigned)peer.port);
        set_state(SENDER_SERVICE_TLS_HANDSHAKE, NULL);
        static airdrop_sender_tls_t tls;
        if (!airdrop_sender_tls_open_cancellable(&tls, fd, 12000, service_cancel_callback, NULL)) {
            if (service_cancel_callback(NULL)) {
                discard_staged_after_cancel();
                continue;
            }
            ESP_LOGE(TAG, "SENDER-RESULT ok=0 error=tls_failed");
            set_state(SENDER_SERVICE_FAILED, "tls_failed");
            continue;
        }
        ESP_LOGI(TAG, "SENDER-TLS connected");
        char host[64];
        if (airdrop_sender_format_ipv6_host(peer.ipv6, host, sizeof(host)) == 0) {
            memcpy(host, peer.host, sizeof(host));
            host[sizeof(host) - 1] = '\0';
        }
        airdrop_sender_job_t job;
        memset(&job, 0, sizeof(job));
        job.host = host;
        job.port = peer.port;
        job.sender_computer_name = "ESP32 Bridge";
        job.file_name = name;
        job.file_type = airdrop_uti_for_file_name(name);
        job.file_size = file_size;
        job.payload = NULL;
        job.payload_bytes = 0;
        esp_fill_random(job.random_transfer, sizeof(job.random_transfer));
        esp_fill_random(job.random_sender, sizeof(job.random_sender));
        airdrop_sender_result_t result;
        memset(&result, 0, sizeof(result));
        const airdrop_sender_transport_t transport = airdrop_sender_tls_transport(&tls);
        const bool ok = airdrop_sender_session_ask_upload_file(
            &transport, &job, file_data, file_size, report_progress, NULL, &result);
        ESP_LOGI(TAG,
                 "SENDER-RESULT ok=%d ask=%u upload=%u failure=%d transfer=%s sender=%s",
                 ok ? 1 : 0, result.ask_status, result.upload_status, (int)result.failure,
                 result.transfer_id, result.sender_id);
        // Closing TLS frees the mbedTLS contexts and the socket fd before any
        // cancellation cleanup releases the staged PSRAM buffer.
        airdrop_sender_tls_close(&tls);
        if (ok) {
            xSemaphoreTake(service_lock, portMAX_DELAY);
            sent_bytes = file_size;
            error_code[0] = '\0';
            cancel_requested = false;
            service_state = SENDER_SERVICE_COMPLETE;
            xSemaphoreGive(service_lock);
            continue;
        }
        bool was_waiting_accept = false;
        xSemaphoreTake(service_lock, portMAX_DELAY);
        was_waiting_accept = service_state == SENDER_SERVICE_WAITING_ACCEPT;
        xSemaphoreGive(service_lock);
        const airdrop_sender_outcome_t outcome = airdrop_sender_classify_outcome(
            false, service_cancel_callback(NULL), was_waiting_accept, &result);
        if (outcome.status == AIRDROP_SENDER_OUTCOME_CANCELLED) {
            discard_staged_after_cancel();
            continue;
        }
        sender_service_state_t next_state = SENDER_SERVICE_FAILED;
        if (outcome.status == AIRDROP_SENDER_OUTCOME_REJECTED) {
            next_state = SENDER_SERVICE_REJECTED;
        } else if (outcome.status == AIRDROP_SENDER_OUTCOME_UNCERTAIN) {
            next_state = SENDER_SERVICE_UNCERTAIN;
        }
        xSemaphoreTake(service_lock, portMAX_DELAY);
        snprintf(error_code, sizeof(error_code), "%s", outcome.error);
        service_state = next_state;
        cancel_requested = false;
        xSemaphoreGive(service_lock);
        ESP_LOGE(TAG, "SENDER-RESULT ok=0 error=%s state=%s", outcome.error,
                 state_name(next_state));
        continue;

    }
}

bool airdrop_sender_service_init(void)
{
    if (service_lock != NULL) {
        return true;
    }
    service_lock = xSemaphoreCreateMutex();
    if (service_lock == NULL) {
        return false;
    }
    if (xTaskCreate(sender_service_task, "airdrop_sender", 8192, NULL, 5, &service_task) != pdPASS) {
        vSemaphoreDelete(service_lock);
        service_lock = NULL;
        return false;
    }
    service_state = SENDER_SERVICE_IDLE;
    cancel_requested = false;
    return true;
}

esp_err_t airdrop_sender_service_stage_begin(uint32_t size, const char *name)
{
    if (service_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (size == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (size > AIRDROP_SENDER_SERVICE_MAX_FILE_BYTES) {
        return ESP_ERR_INVALID_SIZE;
    }
    char safe[AIRDROP_SENDER_FILE_NAME_BYTES];
    airdrop_sender_sanitize_file_name(name, safe, sizeof(safe));
    // Check replaceability before touching the heap: a busy sender must not
    // report no_memory (or cause fragmentation) just because it tried to
    // allocate a file buffer while it could not accept one.
    xSemaphoreTake(service_lock, portMAX_DELAY);
    const bool initially_replaceable = state_can_replace_file(service_state);
    const sender_service_state_t initial_state = service_state;
    const uint8_t *initial_file = staged_file;
    const unsigned initial_generation = generation;
    xSemaphoreGive(service_lock);
    if (!initially_replaceable) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t *buffer = (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buffer == NULL && size <= 65536U) {
        buffer = (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (buffer == NULL) {
        ESP_LOGW(TAG, "SENDER-STAGE no memory size=%u", (unsigned)size);
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreTake(service_lock, portMAX_DELAY);
    if (service_state != initial_state || staged_file != initial_file ||
        generation != initial_generation || !state_can_replace_file(service_state)) {
        xSemaphoreGive(service_lock);
        heap_caps_free(buffer);
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t *old = staged_file;
    staged_file = buffer;
    staged_size = size;
    staged_written = 0;
    memcpy(staged_name, safe, sizeof(staged_name));
    sent_bytes = 0;
    error_code[0] = '\0';
    cancel_requested = false;
    service_state = SENDER_SERVICE_STAGING;
    xSemaphoreGive(service_lock);
    if (old != NULL) {
        heap_caps_free(old);
    }
    ESP_LOGI(TAG, "SENDER-STAGE begin name=\"%s\" size=%u type=%s", safe, (unsigned)size,
             airdrop_uti_for_file_name(safe));
    return ESP_OK;
}

esp_err_t airdrop_sender_service_stage_write(const void *data, size_t length)
{
    if (service_lock == NULL || data == NULL || length == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(service_lock, portMAX_DELAY);
    esp_err_t result = ESP_OK;
    if (service_state != SENDER_SERVICE_STAGING || staged_file == NULL ||
        length > (size_t)staged_size - staged_written) {
        result = ESP_ERR_INVALID_STATE;
    } else {
        memcpy(staged_file + staged_written, data, length);
        staged_written += (uint32_t)length;
    }
    xSemaphoreGive(service_lock);
    return result;
}

esp_err_t airdrop_sender_service_stage_finish(void)
{
    if (service_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(service_lock, portMAX_DELAY);
    esp_err_t result = ESP_ERR_INVALID_STATE;
    if (service_state == SENDER_SERVICE_STAGING && staged_file != NULL &&
        staged_written == staged_size) {
        service_state = SENDER_SERVICE_STAGED;
        result = ESP_OK;
    }
    xSemaphoreGive(service_lock);
    if (result == ESP_OK) {
        ESP_LOGI(TAG, "SENDER-STAGE ready name=\"%s\" size=%u", staged_name, (unsigned)staged_size);
    }
    return result;
}

void airdrop_sender_service_stage_abort(void)
{
    if (service_lock == NULL) {
        return;
    }
    uint8_t *old = NULL;
    xSemaphoreTake(service_lock, portMAX_DELAY);
    if (service_state == SENDER_SERVICE_STAGING) {
        old = staged_file;
        staged_file = NULL;
        staged_size = 0;
        staged_written = 0;
        cancel_requested = false;
        service_state = SENDER_SERVICE_IDLE;
    }
    xSemaphoreGive(service_lock);
    if (old != NULL) {
        heap_caps_free(old);
        ESP_LOGW(TAG, "SENDER-STAGE aborted");
    }
}

esp_err_t airdrop_sender_service_start(void)
{
    if (service_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(service_lock, portMAX_DELAY);
    esp_err_t result = ESP_OK;
    // Keep the forward-relay check under service_lock. Inbound /Upload uses
    // the matching receive_begin() guard below (service_lock -> forward lock),
    // so the two directions cannot both pass their admission checks.
    if (airdrop_forward_busy()) {
        result = ESP_ERR_INVALID_STATE;
    } else if (!(service_state == SENDER_SERVICE_STAGED ||
                 service_state == SENDER_SERVICE_COMPLETE ||
                 service_state == SENDER_SERVICE_FAILED ||
                 service_state == SENDER_SERVICE_REJECTED ||
                 service_state == SENDER_SERVICE_CANCELLED ||
                 service_state == SENDER_SERVICE_UNCERTAIN) ||
               staged_file == NULL || staged_size == 0) {
        result = ESP_ERR_INVALID_STATE;
    } else {
        ++generation;
        sent_bytes = 0;
        error_code[0] = '\0';
        cancel_requested = false;
        service_state = SENDER_SERVICE_DISCOVERING;
    }
    xSemaphoreGive(service_lock);
    if (result == ESP_OK) {
        begin_discovery();
        ESP_LOGI(TAG, "SENDER-JOB start generation=%u", (unsigned)generation);
        xTaskNotifyGive(service_task);
    }
    return result;
}

airdrop_forward_result_t airdrop_sender_service_receive_begin(void)
{
    if (service_lock == NULL) {
        return airdrop_forward_upload_begin();
    }
    // Serialize admission with airdrop_sender_service_start(). The forward
    // relay never takes service_lock, so service_lock -> forward lock is a
    // consistent lock order for both directions.
    xSemaphoreTake(service_lock, portMAX_DELAY);
    airdrop_forward_result_t result;
    if (state_is_busy(service_state)) {
        result = AIRDROP_FORWARD_BUSY;
    } else {
        result = airdrop_forward_upload_begin();
    }
    xSemaphoreGive(service_lock);
    return result;
}

esp_err_t airdrop_sender_service_select_target(int target_id)
{
    if (service_lock == NULL || target_id < 0) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(service_lock, portMAX_DELAY);
    const bool discovering =
        service_state == SENDER_SERVICE_DISCOVERING && !cancel_requested;
    xSemaphoreGive(service_lock);
    if (!discovering) {
        return ESP_ERR_INVALID_STATE;
    }
    bool ok = false;
    char instance[AIRDROP_SENDER_NAME_BYTES] = {0};
    portENTER_CRITICAL(&peer_lock);
    if (discovery_active && (size_t)target_id < peer_table.count &&
        airdrop_sender_peer_complete(&peer_table.peers[target_id])) {
        selected_target_peer = peer_table.peers[target_id];
        target_selected = true;
        memcpy(instance, selected_target_peer.instance, sizeof(instance));
        instance[sizeof(instance) - 1] = '\0';
        ok = true;
    }
    portEXIT_CRITICAL(&peer_lock);
    if (!ok) {
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "SENDER-TARGET selected id=%d instance=%s", target_id, instance);
    return ESP_OK;
}

esp_err_t airdrop_sender_service_cancel(void)
{
    if (service_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(service_lock, portMAX_DELAY);
    const sender_service_state_t state = service_state;
    const bool active = state == SENDER_SERVICE_DISCOVERING ||
                        state == SENDER_SERVICE_PEER_FOUND ||
                        state == SENDER_SERVICE_CONNECTING ||
                        state == SENDER_SERVICE_TLS_HANDSHAKE ||
                        state == SENDER_SERVICE_WAITING_ACCEPT ||
                        state == SENDER_SERVICE_UPLOADING;
    esp_err_t result = ESP_ERR_INVALID_STATE;
    if (active) {
        cancel_requested = true;
        result = ESP_OK;
    }
    xSemaphoreGive(service_lock);
    if (result == ESP_OK) {
        ESP_LOGW(TAG, "SENDER-CANCEL requested state=%s", state_name(state));
    }
    return result;
}

bool airdrop_sender_service_busy(void)
{
    if (service_lock == NULL) {
        return false;
    }
    xSemaphoreTake(service_lock, portMAX_DELAY);
    const bool busy = state_is_busy(service_state);
    xSemaphoreGive(service_lock);
    return busy;
}

bool airdrop_sender_service_status_json(char *out, size_t capacity)
{
    if (out == NULL || capacity == 0) {
        return false;
    }
    if (service_lock == NULL) {
        const int idle = snprintf(out, capacity,
                                  "{\"enabled\":true,\"state\":\"idle\",\"generation\":0,"
                                  "\"cancelling\":false,\"name\":\"\",\"size\":0,\"sent\":0,\"total\":0,"
                                  "\"max_bytes\":%u,\"error\":\"\",\"targets\":[],"
                                  "\"target_timeout_ms\":%u}\n",
                                  (unsigned)AIRDROP_SENDER_SERVICE_MAX_FILE_BYTES,
                                  (unsigned)SENDER_PEER_TIMEOUT_MS);
        return idle > 0 && (size_t)idle < capacity;
    }
    xSemaphoreTake(service_lock, portMAX_DELAY);
    const sender_service_state_t state = service_state;
    const unsigned saved_generation = generation;
    const uint32_t saved_size = staged_size;
    const uint64_t saved_sent = sent_bytes;
    const bool saved_cancelling = cancel_requested;
    char saved_name[AIRDROP_SENDER_FILE_NAME_BYTES];
    char saved_error[40];
    memcpy(saved_name, staged_name, sizeof(saved_name));
    memcpy(saved_error, error_code, sizeof(saved_error));
    xSemaphoreGive(service_lock);

    airdrop_sender_peer_table_t snapshot;
    memset(&snapshot, 0, sizeof(snapshot));
    if (state == SENDER_SERVICE_DISCOVERING) {
        portENTER_CRITICAL(&peer_lock);
        snapshot = peer_table;
        portEXIT_CRITICAL(&peer_lock);
    }
    int written = snprintf(
        out, capacity,
        "{\"enabled\":true,\"state\":\"%s\",\"cancelling\":%s,\"generation\":%u,\"name\":\"%s\","
        "\"size\":%u,\"sent\":%llu,\"total\":%u,\"max_bytes\":%u,\"error\":\"%s\","
        "\"targets\":[",
        state_name(state), saved_cancelling ? "true" : "false",
        saved_generation, saved_name, (unsigned)saved_size,
        (unsigned long long)saved_sent, (unsigned)saved_size,
        (unsigned)AIRDROP_SENDER_SERVICE_MAX_FILE_BYTES, saved_error);
    if (written <= 0 || (size_t)written >= capacity) {
        return false;
    }
    size_t used = (size_t)written;
    bool first = true;
    for (size_t i = 0; i < snapshot.count; ++i) {
        const airdrop_sender_peer_t *peer = &snapshot.peers[i];
        if (!airdrop_sender_peer_complete(peer)) {
            continue;
        }
        char display[64];
        size_t display_length = 0;
        const char *suffix = strstr(peer->instance, "._airdrop");
        const size_t source_limit = suffix != NULL ? (size_t)(suffix - peer->instance)
                                                   : strlen(peer->instance);
        for (size_t c = 0; c < source_limit && display_length + 1 < sizeof(display); ++c) {
            const unsigned char value = (unsigned char)peer->instance[c];
            const bool safe = (value >= 'a' && value <= 'z') ||
                              (value >= 'A' && value <= 'Z') ||
                              (value >= '0' && value <= '9') ||
                              value == '.' || value == '-' || value == '_' || value == ' ';
            display[display_length++] = safe ? (char)value : '_';
        }
        display[display_length] = '\0';
        if (display_length == 0) {
            snprintf(display, sizeof(display), "receiver-%u", (unsigned)i);
        }
        const int appended = snprintf(out + used, capacity - used,
                                      "%s{\"id\":%u,\"name\":\"%s\"}",
                                      first ? "" : ",", (unsigned)i, display);
        if (appended <= 0 || (size_t)appended >= capacity - used) {
            return false;
        }
        used += (size_t)appended;
        first = false;
    }
    const int tail = snprintf(out + used, capacity - used,
                              "],\"target_timeout_ms\":%u}\n",
                              (unsigned)SENDER_PEER_TIMEOUT_MS);
    return tail > 0 && (size_t)tail < capacity - used;
}

#endif
