#include "airdrop_sender_task.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>

#include "sdkconfig.h"
#if CONFIG_BRIDGE_AIRDROP_SENDER
#include "airdrop_sender.h"
#include "airdrop_sender_peer.h"
#include "airdrop_sender_session.h"
#include "airdrop_sender_tls.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "sender_hello_png.inc"

static const char *TAG = "airdrop_sender";
static portMUX_TYPE sender_lock = portMUX_INITIALIZER_UNLOCKED;
static airdrop_sender_peer_table_t peer_table;
static bool started;

void airdrop_sender_observe_mdns(const airdrop_mdns_message_t *message)
{
    if (!message || !message->is_response) {
        return;
    }
    portENTER_CRITICAL(&sender_lock);
    airdrop_sender_peer_table_add_message(&peer_table, message);
    portEXIT_CRITICAL(&sender_lock);
}

static bool wait_for_peer(airdrop_sender_peer_t *selected)
{
    for (unsigned attempt = 0; attempt < 600; ++attempt) {
        airdrop_sender_peer_t candidate;
        bool found = false;
        portENTER_CRITICAL(&sender_lock);
        const airdrop_sender_peer_t *peer = airdrop_sender_peer_select(&peer_table);
        if (peer != NULL) {
            candidate = *peer;
            found = true;
        }
        portEXIT_CRITICAL(&sender_lock);
        if (found) {
            *selected = candidate;
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return false;
}

static int connect_tcp(const uint8_t ipv6[16], uint16_t port)
{
    const int fd = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        ESP_LOGE(TAG, "SENDER-TCP socket failed errno=%d", errno);
        return -1;
    }
    (void)fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    struct sockaddr_in6 address;
    memset(&address, 0, sizeof(address));
    address.sin6_family = AF_INET6;
    address.sin6_port = htons(port);
    memcpy(address.sin6_addr.s6_addr, ipv6, 16);
    int result = connect(fd, (const struct sockaddr *)&address, sizeof(address));
    if (result != 0 && errno != EINPROGRESS) {
        ESP_LOGE(TAG, "SENDER-TCP connect failed errno=%d", errno);
        close(fd);
        return -1;
    }
    for (unsigned attempt = 0; attempt < 150; ++attempt) {
        fd_set writable;
        FD_ZERO(&writable);
        FD_SET(fd, &writable);
        struct timeval timeout = {.tv_sec = 0, .tv_usec = 100000};
        const int ready = select(fd + 1, NULL, &writable, NULL, &timeout);
        if (ready > 0 && FD_ISSET(fd, &writable)) {
            int error = 0;
            socklen_t error_len = sizeof(error);
            (void)getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &error_len);
            if (error == 0) {
                return fd;
            }
            ESP_LOGE(TAG, "SENDER-TCP connect error=%d", error);
            close(fd);
            return -1;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGE(TAG, "SENDER-TCP timeout");
    close(fd);
    return -1;
}

static void sender_task(void *argument)
{
    (void)argument;
    airdrop_sender_peer_t peer;
    if (!wait_for_peer(&peer)) {
        unsigned peers = 0;
        portENTER_CRITICAL(&sender_lock);
        peers = (unsigned)peer_table.count;
        portEXIT_CRITICAL(&sender_lock);
        ESP_LOGE(TAG, "SENDER-RESULT peer_timeout peers=%u", peers);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "SENDER-PEER instance=%s host=%s port=%u flags=%lu", peer.instance,
             peer.host, (unsigned)peer.port, (unsigned long)peer.flags);
    static uint8_t cpio[512];
    const size_t cpio_length = airdrop_sender_build_single_file_cpio(
        cpio, sizeof(cpio), "hello.png", sender_hello_png, sizeof(sender_hello_png));
    if (cpio_length == 0) {
        ESP_LOGE(TAG, "SENDER-RESULT cpio_build_failed");
        vTaskDelete(NULL);
        return;
    }
    const int fd = connect_tcp(peer.ipv6, peer.port);
    if (fd < 0) {
        ESP_LOGE(TAG, "SENDER-RESULT tcp_failed");
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "SENDER-TCP connected peer=%s port=%u", peer.host, (unsigned)peer.port);
    airdrop_sender_tls_t tls;
    if (!airdrop_sender_tls_open(&tls, fd, 12000)) {
        ESP_LOGE(TAG, "SENDER-RESULT tls_failed");
        close(fd);
        vTaskDelete(NULL);
        return;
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
    job.sender_computer_name = "s3bridge";
    job.file_name = "hello.png";
    job.file_type = "public.png";
    job.file_size = sizeof(sender_hello_png);
    job.payload = cpio;
    job.payload_bytes = cpio_length;
    esp_fill_random(job.random_transfer, sizeof(job.random_transfer));
    esp_fill_random(job.random_sender, sizeof(job.random_sender));
    airdrop_sender_result_t result;
    memset(&result, 0, sizeof(result));
    const bool ok = airdrop_sender_tls_run_session(&tls, &job, &result);
    ESP_LOGI(TAG, "SENDER-RESULT ok=%d ask=%u upload=%u transfer=%s sender=%s", ok ? 1 : 0,
             result.ask_status, result.upload_status, result.transfer_id, result.sender_id);
    airdrop_sender_tls_close(&tls);
    close(fd);
    vTaskDelete(NULL);
}

void airdrop_sender_task_start(void)
{
    if (started) {
        return;
    }
    portENTER_CRITICAL(&sender_lock);
    airdrop_sender_peer_table_reset(&peer_table);
    portEXIT_CRITICAL(&sender_lock);
    if (xTaskCreate(sender_task, "airdrop_sender", 8192, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "SENDER start failed");
        return;
    }
    started = true;
    ESP_LOGI(TAG, "SENDER started (ESP32 -> iPhone native AirDrop)");
}
#else
void airdrop_sender_observe_mdns(const airdrop_mdns_message_t *message)
{
    (void)message;
}
void airdrop_sender_task_start(void)
{
}
#endif
