#include "airdrop_sender_tls.h"

#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "airdrop_sender_tls";
#define SENDER_TLS_WRITE_SLICE_BYTES 2048U
#define SENDER_TLS_RESPONSE_TIMEOUT_US 45000000LL

static bool tls_cancelled(const airdrop_sender_tls_t *client)
{
    return client != NULL && client->cancelled != NULL &&
           client->cancelled(client->cancel_context);
}

static bool tls_send_all(void *context, const uint8_t *data, size_t length)
{
    airdrop_sender_tls_t *client = context;
    if (!client || !client->initialized) {
        return false;
    }
    const int64_t deadline = esp_timer_get_time() + 20000000LL;
    size_t written = 0;
    while (written < length && esp_timer_get_time() < deadline) {
        if (tls_cancelled(client)) {
            ESP_LOGI(TAG, "SENDER-TLS-WRITE-CANCELLED written=%u/%u", (unsigned)written,
                     (unsigned)length);
            return false;
        }
        // Keep each TLS record small, matching the reference Sender's 2 KiB
        // upload writes over the shared AWDL link.
        size_t part = length - written;
        if (part > SENDER_TLS_WRITE_SLICE_BYTES) {
            part = SENDER_TLS_WRITE_SLICE_BYTES;
        }
        const int status = mbedtls_ssl_write(&client->ssl, data + written, part);
        if (status > 0) {
            written += (size_t)status;
        } else if (status == MBEDTLS_ERR_SSL_WANT_READ || status == MBEDTLS_ERR_SSL_WANT_WRITE) {
            // CONFIG_FREERTOS_HZ=1000: one tick keeps WANT_READ/WANT_WRITE
            // latency at ~1 ms instead of 10 ms without busy-spinning.
            vTaskDelay(1);
        } else {
            ESP_LOGW(TAG, "SENDER-TLS-WRITE-FAIL status=-0x%04X written=%u/%u",
                     (unsigned)(-status), (unsigned)written, (unsigned)length);
            return false;
        }
    }
    if (written != length) {
        ESP_LOGW(TAG, "SENDER-TLS-WRITE-TIMEOUT written=%u/%u",
                 (unsigned)written, (unsigned)length);
        return false;
    }
    // Start/restart the response window once the request bytes have been
    // handed to TLS. All recv() calls for the following HTTP response share
    // this absolute deadline instead of extending it on every partial read.
    client->response_deadline_us = esp_timer_get_time() + SENDER_TLS_RESPONSE_TIMEOUT_US;
    client->response_deadline_active = true;
    return true;
}

static int tls_recv_some(void *context, uint8_t *data, size_t length)
{
    airdrop_sender_tls_t *client = context;
    if (!client || !client->initialized || !data || length == 0) {
        return AIRDROP_SENDER_RECV_ERROR;
    }
    // Keep one absolute deadline across every partial read of this HTTP
    // response. Resetting 45 seconds on each recv() would let a slow peer
    // extend the total wait indefinitely.
    if (!client->response_deadline_active) {
        client->response_deadline_us = esp_timer_get_time() + SENDER_TLS_RESPONSE_TIMEOUT_US;
        client->response_deadline_active = true;
    }
    while (esp_timer_get_time() < client->response_deadline_us) {
        if (tls_cancelled(client)) {
            client->response_deadline_active = false;
            ESP_LOGI(TAG, "SENDER-TLS-READ-CANCELLED");
            return AIRDROP_SENDER_RECV_CANCELLED;
        }
        const int status = mbedtls_ssl_read(&client->ssl, data, length);
        if (status > 0) {
            return status;
        }
        if (status == MBEDTLS_ERR_SSL_WANT_READ || status == MBEDTLS_ERR_SSL_WANT_WRITE) {
            vTaskDelay(1);
            continue;
        }
        if (status == 0 || status == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
            ESP_LOGI(TAG, "SENDER-TLS-READ-CLOSED status=%d", status);
            client->response_deadline_active = false;
            return 0;
        }
        ESP_LOGW(TAG, "SENDER-TLS-READ-FAIL status=-0x%04X", (unsigned)(-status));
        client->response_deadline_active = false;
        return AIRDROP_SENDER_RECV_ERROR;
    }
    client->response_deadline_active = false;
    ESP_LOGW(TAG, "SENDER-TLS-READ-TIMEOUT");
    return AIRDROP_SENDER_RECV_TIMEOUT;
}

bool airdrop_sender_tls_open_cancellable(airdrop_sender_tls_t *client, int fd,
                                         uint32_t timeout_ms,
                                         airdrop_sender_cancel_fn cancelled,
                                         void *cancel_context)
{
    if (!client || fd < 0) {
        return false;
    }
    memset(client, 0, sizeof(*client));
    mbedtls_net_init(&client->net);
    mbedtls_ssl_init(&client->ssl);
    mbedtls_ssl_config_init(&client->config);
    client->net.fd = fd;
    client->cancelled = cancelled;
    client->cancel_context = cancel_context;

    int status = mbedtls_ssl_config_defaults(&client->config, MBEDTLS_SSL_IS_CLIENT,
                                             MBEDTLS_SSL_TRANSPORT_STREAM,
                                             MBEDTLS_SSL_PRESET_DEFAULT);
    if (status == 0) {
        mbedtls_ssl_conf_authmode(&client->config, MBEDTLS_SSL_VERIFY_NONE);
#if defined(MBEDTLS_SSL_PROTO_TLS1_2)
        mbedtls_ssl_conf_min_tls_version(&client->config, MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_max_tls_version(&client->config, MBEDTLS_SSL_VERSION_TLS1_2);
#endif
        status = mbedtls_ssl_setup(&client->ssl, &client->config);
    }
    if (status == 0) {
        mbedtls_ssl_set_bio(&client->ssl, &client->net, mbedtls_net_send, mbedtls_net_recv, NULL);
        const int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
        bool was_cancelled = false;
        do {
            if (tls_cancelled(client)) {
                was_cancelled = true;
                break;
            }
            status = mbedtls_ssl_handshake(&client->ssl);
            if (status == MBEDTLS_ERR_SSL_WANT_READ || status == MBEDTLS_ERR_SSL_WANT_WRITE) {
                vTaskDelay(1);
            }
        } while ((status == MBEDTLS_ERR_SSL_WANT_READ || status == MBEDTLS_ERR_SSL_WANT_WRITE) &&
                 esp_timer_get_time() < deadline);
        if (was_cancelled) {
            ESP_LOGI(TAG, "SENDER-TLS handshake cancelled");
            status = MBEDTLS_ERR_SSL_TIMEOUT;
        } else if (status == MBEDTLS_ERR_SSL_WANT_READ || status == MBEDTLS_ERR_SSL_WANT_WRITE) {
            status = MBEDTLS_ERR_SSL_TIMEOUT;
        }
    }
    if (status != 0) {
        ESP_LOGE(TAG, "SENDER-TLS handshake failed status=-0x%04X", (unsigned)(-status));
        mbedtls_ssl_free(&client->ssl);
        mbedtls_ssl_config_free(&client->config);
        mbedtls_net_free(&client->net);
        return false;
    }
    client->initialized = true;
    return true;
}

bool airdrop_sender_tls_open(airdrop_sender_tls_t *client, int fd, uint32_t timeout_ms)
{
    return airdrop_sender_tls_open_cancellable(client, fd, timeout_ms, NULL, NULL);
}

void airdrop_sender_tls_close(airdrop_sender_tls_t *client)
{
    if (!client) {
        return;
    }
    if (client->initialized) {
        (void)mbedtls_ssl_close_notify(&client->ssl);
    }
    mbedtls_ssl_free(&client->ssl);
    mbedtls_ssl_config_free(&client->config);
    mbedtls_net_free(&client->net);
    client->initialized = false;
    client->response_deadline_us = 0;
    client->response_deadline_active = false;
    client->cancelled = NULL;
    client->cancel_context = NULL;
}

static bool tls_transport_cancelled(void *context)
{
    return tls_cancelled((const airdrop_sender_tls_t *)context);
}

airdrop_sender_transport_t airdrop_sender_tls_transport(airdrop_sender_tls_t *client)
{
    airdrop_sender_transport_t transport = {
        .context = client,
        .send = tls_send_all,
        .recv = tls_recv_some,
        .cancelled = tls_transport_cancelled,
    };
    return transport;
}

bool airdrop_sender_tls_run_session(airdrop_sender_tls_t *client, const airdrop_sender_job_t *job,
                                    airdrop_sender_result_t *result)
{
    if (!client || !client->initialized) {
        return false;
    }
    const airdrop_sender_transport_t transport = airdrop_sender_tls_transport(client);
    return airdrop_sender_session_ask_upload(&transport, job, result);
}
