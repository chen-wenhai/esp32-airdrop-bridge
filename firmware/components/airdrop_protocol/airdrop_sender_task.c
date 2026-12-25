#include "airdrop_sender_task.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>

#include "sdkconfig.h"
#if CONFIG_BRIDGE_AIRDROP_SENDER && !CONFIG_USB_NCM_AIRDROP_RECEIVER
#include "airdrop_sender.h"
#include "airdrop_sender_peer.h"
#include "airdrop_sender_session.h"
#include "airdrop_sender_tls.h"
#if CONFIG_BRIDGE_AIRDROP_NETIF
#include "awdl_netif.h"
#endif
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "sender_hello_png.inc"

static const char *TAG = "airdrop_sender";
static portMUX_TYPE sender_lock = portMUX_INITIALIZER_UNLOCKED;
static airdrop_sender_peer_table_t peer_table;
static size_t query_cursor;
static unsigned query_tick;
static bool started;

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

// Pulled by the AWDL echo task once per synchronized window. While peers are
// incomplete, rotate over their missing records (PTR root, then SRV/TXT/AAAA
// for each discovered instance) and alternate QU (unicast response requested)
// and plain multicast queries. Mirrors the espDrop discovery ladder: the first
// query asks for a unicast PTR response, then missing records are resolved
// individually.
bool airdrop_sender_next_query(airdrop_mdns_query_request_t *request)
{
    if (!request) {
        return false;
    }
    bool have = false;
    portENTER_CRITICAL(&sender_lock);
    const size_t count = peer_table.count;
    // Once a complete receiver endpoint is available, stop browsing and
    // resolution queries so the synchronized transmit windows are reserved
    // for the Sender's TCP/TLS session.
    if (airdrop_sender_peer_select(&peer_table) != NULL) {
        portEXIT_CRITICAL(&sender_lock);
        return false;
    }
    for (size_t pass = 0; pass < AIRDROP_SENDER_MAX_PEERS && !have && count > 0; ++pass) {
        const size_t index = (query_cursor + pass) % count;
        const airdrop_sender_peer_t *peer = &peer_table.peers[index];
        bool chosen = false;
        if (!peer->has_ptr) {
            chosen = set_query(request, "_airdrop._tcp.local", 12);
        } else if (!peer->has_srv) {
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
    portEXIT_CRITICAL(&sender_lock);
    return have;
}

void airdrop_sender_observe_mdns(const airdrop_mdns_message_t *message)
{
    if (!message || !message->is_response) {
        return;
    }
    char selected_instance[AIRDROP_SENDER_NAME_BYTES] = {0};
    size_t previous_count = 0;
    portENTER_CRITICAL(&sender_lock);
    const airdrop_sender_peer_t *before = airdrop_sender_peer_select(&peer_table);
    const bool had_complete = before != NULL;
    if (before != NULL) {
        memcpy(selected_instance, before->instance, sizeof(selected_instance));
        selected_instance[sizeof(selected_instance) - 1] = '\0';
    }
    previous_count = peer_table.count;
    airdrop_sender_peer_table_add_message(&peer_table, message);
    const size_t current_count = peer_table.count;
    const airdrop_sender_peer_t *after = airdrop_sender_peer_select(&peer_table);
    const bool has_complete = after != NULL;
    char current_instance[AIRDROP_SENDER_NAME_BYTES] = {0};
    if (after != NULL) {
        memcpy(current_instance, after->instance, sizeof(current_instance));
        current_instance[sizeof(current_instance) - 1] = '\0';
    }
    portEXIT_CRITICAL(&sender_lock);
    const bool peer_changed = has_complete && (!had_complete || strcmp(selected_instance, current_instance) != 0);
    if (current_count != previous_count || peer_changed) {
        ESP_LOGI(TAG, "SENDER-MDNS-RX peers=%u complete=%d instance=%s records=%u",
                 (unsigned)current_count, has_complete ? 1 : 0,
                 has_complete ? current_instance : "-", (unsigned)message->stored_records);
    }
}

static bool wait_for_peer(airdrop_sender_peer_t *selected)
{
    // The caller (echo task) keeps issuing discovery queries while records are
    // missing; stay alive long enough for a manual iPhone AirDrop test session.
    for (unsigned attempt = 0; attempt < 1800; ++attempt) {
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
    char address_text[64] = {0};
    (void)airdrop_sender_format_ipv6_host(ipv6, address_text, sizeof(address_text));
    int scope_id = -1;
#if CONFIG_BRIDGE_AIRDROP_NETIF
    scope_id = awdl_netif_get_index();
#endif
    if (scope_id < 0) {
        ESP_LOGE(TAG, "SENDER-TCP awdl netif index unavailable");
        close(fd);
        return -1;
    }
    struct sockaddr_in6 address;
    memset(&address, 0, sizeof(address));
    address.sin6_family = AF_INET6;
    address.sin6_port = htons(port);
    // Link-local destinations require the AWDL netif scope id; without it
    // lwIP fails the connect immediately with EHOSTUNREACH.
    address.sin6_scope_id = (uint32_t)scope_id;
    memcpy(address.sin6_addr.s6_addr, ipv6, 16);
    ESP_LOGI(TAG, "SENDER-TCP connect dst=%s port=%u scope=%d link=%d ip6_state=%d", address_text,
             (unsigned)port, scope_id, awdl_netif_link_ready() ? 1 : 0, awdl_netif_ip6_state());
#if CONFIG_BRIDGE_AIRDROP_NETIF
    // Bind to our AWDL link-local address with the netif scope. Besides fixing
    // the source address, this bypasses lwIP's source-address selection for
    // this link-local-only netif.
    uint8_t local_ipv6[16];
    if (awdl_netif_local_ipv6(local_ipv6)) {
        struct sockaddr_in6 local;
        memset(&local, 0, sizeof(local));
        local.sin6_family = AF_INET6;
        local.sin6_scope_id = (uint32_t)scope_id;
        memcpy(local.sin6_addr.s6_addr, local_ipv6, 16);
        const int bind_result = bind(fd, (const struct sockaddr *)&local, sizeof(local));
        const int bind_errno = errno;
        ESP_LOGI(TAG, "SENDER-TCP bind result=%d errno=%d", bind_result, bind_result == 0 ? 0 : bind_errno);
        if (bind_result != 0) {
            close(fd);
            return -1;
        }
    }
#endif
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
    char peer_address[64] = {0};
    (void)airdrop_sender_format_ipv6_host(peer.ipv6, peer_address, sizeof(peer_address));
    ESP_LOGI(TAG, "SENDER-PEER instance=%s host=%s ipv6=%s port=%u flags=%lu", peer.instance,
             peer.host, peer_address, (unsigned)peer.port, (unsigned long)peer.flags);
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
    job.sender_computer_name = "ESP32 Bridge";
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
    query_cursor = 0;
    query_tick = 0;
    portEXIT_CRITICAL(&sender_lock);
    if (xTaskCreate(sender_task, "airdrop_sender", 8192, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "SENDER start failed");
        return;
    }
    started = true;
    ESP_LOGI(TAG, "SENDER started (ESP32 -> iPhone native AirDrop)");
}
#elif !CONFIG_USB_NCM_AIRDROP_RECEIVER
void airdrop_sender_observe_mdns(const airdrop_mdns_message_t *message)
{
    (void)message;
}
bool airdrop_sender_next_query(airdrop_mdns_query_request_t *request)
{
    (void)request;
    return false;
}
void airdrop_sender_task_start(void)
{
}
#endif
