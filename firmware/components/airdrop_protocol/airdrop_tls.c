#include "airdrop_tls.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdkconfig.h"
#include "airdrop_http.h"
#include "airdrop_receiver_session.h"
#include "airdrop_sender.h"
#if CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_STORAGE
#include "airdrop_storage.h"
#endif
#include "airdrop_upload.h"
#if CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_FORWARD
#include "airdrop_chunk_stream.h"
#include "airdrop_forward.h"
#if CONFIG_BRIDGE_AIRDROP_SENDER && CONFIG_USB_NCM_AIRDROP_RECEIVER
#include "airdrop_sender_service.h"
#endif
#endif
#include "ask_response.inc"
#include "discover_response.inc"
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
#include "awdl_tls_trace.h"
#endif
#if CONFIG_BRIDGE_AIRDROP_TLS_DUAL_SLOT
#include "r6_tls_scheduler.h"
#endif
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/pk.h"
#if CONFIG_BRIDGE_AIRDROP_UPLOAD_CAPTURE || CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_VERIFY
#include "psa/crypto.h"
#endif
#include "mbedtls/ssl.h"
#include "mbedtls/ssl_cache.h"
#include "mbedtls/version.h"
#include "mbedtls/x509_crt.h"

extern const unsigned char s3bridge_lab_cert_pem_start[] asm("_binary_s3bridge_lab_cert_pem_start");
extern const unsigned char s3bridge_lab_cert_pem_end[] asm("_binary_s3bridge_lab_cert_pem_end");
extern const unsigned char s3bridge_lab_key_pem_start[] asm("_binary_s3bridge_lab_key_pem_start");
extern const unsigned char s3bridge_lab_key_pem_end[] asm("_binary_s3bridge_lab_key_pem_end");

enum {
#if CONFIG_BRIDGE_AIRDROP_TLS_SINGLE_ACTIVE_PREEMPT
    /* ESP32Drop's listener measured a 17,348-byte peak and allocates 32,768. */
    TLS_TASK_STACK_BYTES = 32768,
#else
    TLS_TASK_STACK_BYTES = 16384,
#endif
    TLS_REQUEST_BYTES = 16384,
    TLS_HEADER_LIMIT_BYTES = 4096,
#if CONFIG_BRIDGE_AIRDROP_TLS_SINGLE_ACTIVE_PREEMPT
    /* ESP32Drop ad_port_esp32.cpp: handshake deadline 15 s. */
    TLS_HANDSHAKE_TIMEOUT_MS = 15000,
#else
    TLS_HANDSHAKE_TIMEOUT_MS = 8000,
#endif
#if CONFIG_BRIDGE_AIRDROP_TLS_RACING_SHORT_HTTP_TIMEOUT
    TLS_REQUEST_TIMEOUT_MS = 2500,
#else
    /* ESP32Drop ad_serve.h: the FIRST HTTP request gets a 10 s budget. */
    TLS_REQUEST_TIMEOUT_MS = 10000,
#endif
    TLS_RESPONSE_TIMEOUT_MS = 20000,
    /* A large AirDrop photo over the ~28 KB/s AWDL link needs well over
     * 30 seconds (observed 857,538 wire bytes before the old cap); keep a
     * five-minute safety ceiling for PSRAM-backed uploads. */
    TLS_UPLOAD_TIMEOUT_MS = 300000,
    TLS_UPLOAD_MAX_BODY_BYTES = 65536,
    /* PSRAM-backed workspace used when 8MB octal PSRAM is available. The
     * encoded body ceiling is intentionally generous; actual decoded output
     * is still bounded by TLS_STREAM_MAX_OUTPUT_BYTES and the raw partition. */
    TLS_UPLOAD_PSRAM_BODY_BYTES = 4 * 1024 * 1024,
    /* Compact workspace must fit one contiguous block: 16,384 + 32,768 =
     * 49,152 B, below the measured 53,248 B largest block during a live TLS
     * upload. The 64 KiB demo body is ~5.9 KiB compressed. */
    TLS_UPLOAD_COMPACT_BODY_BYTES = 16384,
    TLS_UPLOAD_MAX_CPIO_BYTES = 65536,
    TLS_MAX_CONNECTIONS = 64,
    TLS_DECODED_BODY_BYTES = 8192,
#if CONFIG_BRIDGE_AIRDROP_TLS_DUAL_SLOT
    TLS_DUAL_SLOT_HEAP_RESERVE = 32768,
    TLS_DUAL_UPLOAD_WORKSPACE_RESERVE = 57344,
    TLS_DUAL_SAFETY_MARGIN = 16384,
    TLS_DUAL_LARGEST_BLOCK_MIN = 32768,
    TLS_SLOT_STATUS_EVICTED = -4095,
    TLS_SLOT_STATUS_SHUTDOWN = -4096,
#endif
};

static const char *TAG = "airdrop_tls";
static uint16_t listener_port;
static bool listener_started;
static airdrop_receiver_session_table_t receiver_sessions;
/* Readable in the HTTP /Ask drain: a pending accept means sharingd has read
 * our 200 and opened /Upload on a fresh connection (ESP32Drop sv_peer_waiting). */
static int tls_listener_backlog_fd = -1;
#if CONFIG_SPIRAM
/* HTTP/TLS control buffers are only touched by the listener task via CPU
 * loads/stores (mbedtls_ssl_read copies plaintext into the caller buffer).
 * Keeping 16 KiB + 8 KiB in internal BSS reduced the largest internal block
 * from 59 KiB to 43 KiB after PSRAM+TLS16K. Move both to PSRAM so discovery/
 * handshake paths retain their original internal-RAM headroom. */
static uint8_t *request_buffer;
static uint8_t *decoded_body;
#else
static uint8_t request_buffer[TLS_REQUEST_BYTES];
static uint8_t decoded_body[TLS_DECODED_BODY_BYTES];
#endif
#if CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_VERIFY || CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_STORAGE
enum {
    TLS_STREAM_DICT_BYTES = 32768,
    /* Streamed CPIO output goes straight to raw flash, so this is a policy
     * ceiling rather than a RAM buffer size. 8 MiB fits inside the 12 MiB
     * large-file storage partition (minus its 4 KiB catalog sector). */
    TLS_STREAM_MAX_OUTPUT_BYTES = 8 * 1024 * 1024,
};
#endif
#if CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_VERIFY
typedef struct {
    bool active;
    char name[AIRDROP_UPLOAD_NAME_BYTES];
    size_t declared_size;
    size_t received;
    psa_hash_operation_t hash;
} upload_stream_verify_state_t;
static upload_stream_verify_state_t upload_stream_verify;

static void upload_stream_verify_file_finish(void)
{
    upload_stream_verify_state_t *state = &upload_stream_verify;
    if (!state->active) {
        return;
    }
    uint8_t digest[32] = {0};
    size_t digest_length = 0;
    const psa_status_t hash_status =
        psa_hash_finish(&state->hash, digest, sizeof(digest), &digest_length);
    char digest_hex[65] = "unavailable";
    if (hash_status == PSA_SUCCESS && digest_length == sizeof(digest)) {
        static const char digits[] = "0123456789abcdef";
        for (size_t i = 0; i < sizeof(digest); ++i) {
            digest_hex[i * 2] = digits[digest[i] >> 4];
            digest_hex[i * 2 + 1] = digits[digest[i] & 0x0f];
        }
        digest_hex[64] = '\0';
    }
    ESP_LOGI(TAG, "UPLOAD-STREAM-FILE name=\"%s\" declared=%u received=%u sha256=%s hash_status=%d",
             state->name, (unsigned)state->declared_size, (unsigned)state->received,
             digest_hex, (int)hash_status);
    state->active = false;
}

static bool upload_stream_verify_sink(void *context, const char *name,
                                       size_t declared_size,
                                       const uint8_t *data, size_t len)
{
    upload_stream_verify_state_t *state = context;
    if (state == NULL || name == NULL || (len != 0 && data == NULL)) {
        return false;
    }
    if (!state->active || strcmp(state->name, name) != 0 ||
        state->declared_size != declared_size) {
        upload_stream_verify_file_finish();
        const size_t name_length = strlen(name);
        if (name_length >= sizeof(state->name)) {
            return false;
        }
        memcpy(state->name, name, name_length + 1);
        state->declared_size = declared_size;
        state->received = 0;
        memset(&state->hash, 0, sizeof(state->hash));
        if (psa_crypto_init() != PSA_SUCCESS ||
            psa_hash_setup(&state->hash, PSA_ALG_SHA_256) != PSA_SUCCESS) {
            return false;
        }
        state->active = true;
    }
    if (len != 0 && psa_hash_update(&state->hash, data, len) != PSA_SUCCESS) {
        return false;
    }
    state->received += len;
    return true;
}
#endif

typedef struct {
    mbedtls_x509_crt certificate;
    mbedtls_pk_context private_key;
    mbedtls_ssl_config config;
    mbedtls_ssl_context ssl;
    mbedtls_net_context net;
} tls_session_t;

#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
enum {
    TLS_DIAG_LAST_RECORDS = 4,
};

typedef enum {
    TLS_DIAG_PHASE_HANDSHAKE = 0,
    TLS_DIAG_PHASE_HTTP_WAIT,
    TLS_DIAG_PHASE_UPLOAD,
    TLS_DIAG_PHASE_DONE,
} tls_diag_phase_t;

typedef struct {
    tls_diag_phase_t phase;
    int64_t start_us;
    int64_t handshake_done_us;
    uint32_t tx_calls;
    uint32_t rx_calls;
    size_t tx_bytes;
    size_t rx_bytes;
    int64_t last_tx_us;
    int64_t last_rx_us;
    uint8_t tx_types[TLS_DIAG_LAST_RECORDS];
    uint8_t rx_types[TLS_DIAG_LAST_RECORDS];
    uint16_t tx_lengths[TLS_DIAG_LAST_RECORDS];
    uint16_t rx_lengths[TLS_DIAG_LAST_RECORDS];
    uint8_t tx_records;
    uint8_t rx_records;
} tls_failure_diag_t;
#endif

typedef struct {
    tls_session_t tls;
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
    tls_failure_diag_t diag;
#endif
    int fd;
    unsigned connection;
    unsigned source_port;
    char source[INET6_ADDRSTRLEN];
    uint8_t source_ipv6[16];
    unsigned slot_index;
    bool tls_connected;
    int last_status;
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    int64_t probe_accept_us;
    int64_t probe_first_rx_us;
    int64_t probe_first_tx_us;
    int64_t probe_handshake_done_us;
    int64_t probe_request_done_us;
    int64_t probe_response_us;
    int64_t probe_close_us;
    int64_t probe_http_first_byte_us;
    int64_t probe_http_headers_us;
    int64_t probe_response_attempt_us;
    int probe_response_status;
    uint32_t probe_tx_calls;
    uint32_t probe_rx_calls;
    uint8_t probe_route;
#endif
} tls_slot_t;

#if CONFIG_BRIDGE_AIRDROP_TLS_DUAL_SLOT
static tls_slot_t tls_slots[R6_TLS_SCHED_SLOTS];
static r6_tls_sched_t tls_scheduler;
static mbedtls_x509_crt tls_shared_certificate;
static mbedtls_pk_context tls_shared_private_key;
static mbedtls_ssl_config tls_shared_config;
static mbedtls_ssl_cache_context tls_shared_session_cache;
static bool tls_shared_ready;
static bool tls_scheduler_ready;
static int tls_dual_listener = -1;
static struct sockaddr_in6 tls_pending_source;
static unsigned tls_next_connection;
#if CONFIG_BRIDGE_AIRDROP_TLS_RACING_ACCEPT
enum {
    TLS_PENDING_MAX = 8,
    TLS_PENDING_STALE_US = 2000000,
};
typedef struct {
    int fd;
    struct sockaddr_in6 source;
    uint64_t born_us;
} tls_pending_conn_t;
static tls_pending_conn_t tls_pending[TLS_PENDING_MAX];
#endif
#else
static tls_slot_t single_slot;
#endif

#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
enum {
    TLS_PROBE_ROUTE_NONE = 0,
    TLS_PROBE_ROUTE_DISCOVER = 1,
    TLS_PROBE_ROUTE_ASK = 2,
    TLS_PROBE_ROUTE_UPLOAD = 3,
    TLS_PROBE_ROUTE_OTHER = 4,
};

static const char *tls_probe_route_name(uint8_t route)
{
    switch (route) {
    case TLS_PROBE_ROUTE_DISCOVER:
        return "discover";
    case TLS_PROBE_ROUTE_ASK:
        return "ask";
    case TLS_PROBE_ROUTE_UPLOAD:
        return "upload";
    case TLS_PROBE_ROUTE_OTHER:
        return "other";
    case TLS_PROBE_ROUTE_NONE:
    default:
        return "none";
    }
}

static int64_t tls_probe_delta_ms(int64_t end_us, int64_t start_us)
{
    return (start_us > 0 && end_us >= start_us) ? (end_us - start_us) / 1000 : -1;
}

static void tls_probe_log(tls_slot_t *slot, const char *reason, int status, bool tls_connected)
{
    const int64_t now_us = esp_timer_get_time();
    if (slot->probe_close_us == 0) {
        slot->probe_close_us = now_us;
    }
    ESP_LOGI(TAG,
             "AIRDROP-UI-LATENCY slot=%u conn=%u port=%u route=%s accept_us=%lld first_rx_us=%lld "
             "first_tx_us=%lld hs_done_us=%lld req_done_us=%lld resp_us=%lld close_us=%lld "
             "first_byte_us=%lld headers_us=%lld resp_attempt_us=%lld resp_status=%d "
             "accept_to_rx_ms=%lld rx_to_hs_ms=%lld hs_to_req_ms=%lld req_to_resp_ms=%lld "
             "accept_to_resp_ms=%lld accept_to_byte_ms=%lld byte_to_headers_ms=%lld "
             "tx_calls=%lu rx_calls=%lu tls=%u status=%d reason=%s",
             slot->slot_index, slot->connection, slot->source_port,
             tls_probe_route_name(slot->probe_route),
             (long long)slot->probe_accept_us, (long long)slot->probe_first_rx_us,
             (long long)slot->probe_first_tx_us, (long long)slot->probe_handshake_done_us,
             (long long)slot->probe_request_done_us, (long long)slot->probe_response_us,
             (long long)slot->probe_close_us,
             (long long)slot->probe_http_first_byte_us,
             (long long)slot->probe_http_headers_us,
             (long long)slot->probe_response_attempt_us, slot->probe_response_status,
             (long long)tls_probe_delta_ms(slot->probe_first_rx_us, slot->probe_accept_us),
             (long long)tls_probe_delta_ms(slot->probe_handshake_done_us, slot->probe_first_rx_us),
             (long long)tls_probe_delta_ms(slot->probe_request_done_us,
                                           slot->probe_handshake_done_us),
             (long long)tls_probe_delta_ms(slot->probe_response_us,
                                           slot->probe_request_done_us),
             (long long)tls_probe_delta_ms(slot->probe_response_us, slot->probe_accept_us),
             (long long)tls_probe_delta_ms(slot->probe_http_first_byte_us,
                                           slot->probe_accept_us),
             (long long)tls_probe_delta_ms(slot->probe_http_headers_us,
                                           slot->probe_http_first_byte_us),
             (unsigned long)slot->probe_tx_calls, (unsigned long)slot->probe_rx_calls,
             tls_connected ? 1u : 0u, status, reason);
}
#endif

#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
static void tls_diag_reset(tls_failure_diag_t *diag)
{
    memset(diag, 0, sizeof(*diag));
    diag->phase = TLS_DIAG_PHASE_HANDSHAKE;
    diag->start_us = esp_timer_get_time();
    diag->handshake_done_us = 0;
    diag->last_tx_us = 0;
    diag->last_rx_us = 0;
}

static const char *tls_diag_phase_name(tls_diag_phase_t phase)
{
    switch (phase) {
    case TLS_DIAG_PHASE_HANDSHAKE:
        return "handshake";
    case TLS_DIAG_PHASE_HTTP_WAIT:
        return "http_wait";
    case TLS_DIAG_PHASE_UPLOAD:
        return "upload";
    case TLS_DIAG_PHASE_DONE:
        return "done";
    default:
        return "unknown";
    }
}

static void tls_diag_record(uint8_t *types, uint16_t *lengths, uint8_t *count,
                            const unsigned char *data, size_t length)
{
    if (length == 0 || data == NULL) {
        return;
    }
    const uint8_t type = data[0];
    const uint16_t recorded_length = length > UINT16_MAX ? UINT16_MAX : (uint16_t)length;
    uint8_t index = *count;
    if (index >= TLS_DIAG_LAST_RECORDS) {
        memmove(types, types + 1, TLS_DIAG_LAST_RECORDS - 1);
        memmove(lengths, lengths + 1,
                (TLS_DIAG_LAST_RECORDS - 1) * sizeof(lengths[0]));
        index = TLS_DIAG_LAST_RECORDS - 1;
    } else {
        ++(*count);
    }
    types[index] = type;
    lengths[index] = recorded_length;
}
#endif

static int tls_bio_send(void *context, const unsigned char *data, size_t length)
{
    tls_slot_t *slot = context;
    const int result = mbedtls_net_send(&slot->tls.net, data, length);
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    if (result > 0) {
        if (slot->probe_first_tx_us == 0) {
            slot->probe_first_tx_us = esp_timer_get_time();
        }
        ++slot->probe_tx_calls;
    }
#endif
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
    if (result > 0) {
        ++slot->diag.tx_calls;
        slot->diag.tx_bytes += (size_t)result;
        slot->diag.last_tx_us = esp_timer_get_time();
        tls_diag_record(slot->diag.tx_types, slot->diag.tx_lengths,
                        &slot->diag.tx_records, data, (size_t)result);
    }
#endif
    return result;
}

static int tls_bio_recv(void *context, unsigned char *data, size_t length)
{
    tls_slot_t *slot = context;
    const int result = mbedtls_net_recv(&slot->tls.net, data, length);
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    if (result > 0) {
        if (slot->probe_first_rx_us == 0) {
            slot->probe_first_rx_us = esp_timer_get_time();
        }
        ++slot->probe_rx_calls;
    }
#endif
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
    if (result > 0) {
        ++slot->diag.rx_calls;
        slot->diag.rx_bytes += (size_t)result;
        slot->diag.last_rx_us = esp_timer_get_time();
        tls_diag_record(slot->diag.rx_types, slot->diag.rx_lengths,
                        &slot->diag.rx_records, data, (size_t)result);
    }
#endif
    return result;
}

#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
static void tls_diag_format_records(char *out, size_t out_size,
                                    const uint8_t *types, const uint16_t *lengths,
                                    uint8_t count)
{
    if (out_size == 0) {
        return;
    }
    if (count == 0) {
        snprintf(out, out_size, "none");
        return;
    }
    size_t used = 0;
    for (uint8_t index = 0; index < count && used < out_size; ++index) {
        const int written = snprintf(out + used, out_size - used, "%s%02x:%u",
                                     index == 0 ? "" : ",", types[index],
                                     (unsigned)lengths[index]);
        if (written <= 0 || (size_t)written >= out_size - used) {
            break;
        }
        used += (size_t)written;
    }
}

static void tls_diag_log_failure(const tls_slot_t *slot, int status, bool tls_connected)
{
    const tls_failure_diag_t *diag = &slot->diag;
    const int64_t now_us = esp_timer_get_time();
    const int64_t duration_ms = (now_us - diag->start_us) / 1000;
    const int64_t handshake_ms = diag->handshake_done_us > 0
                                     ? (diag->handshake_done_us - diag->start_us) / 1000
                                     : duration_ms;
    const int64_t http_ms = diag->handshake_done_us > 0
                                ? (now_us - diag->handshake_done_us) / 1000
                                : 0;
    const long long tx_age_ms = diag->last_tx_us > 0
                                    ? (now_us - diag->last_tx_us) / 1000
                                    : -1;
    const long long rx_age_ms = diag->last_rx_us > 0
                                    ? (now_us - diag->last_rx_us) / 1000
                                    : -1;
    char tx_records[64];
    char rx_records[64];
    tls_diag_format_records(tx_records, sizeof(tx_records), diag->tx_types,
                            diag->tx_lengths, diag->tx_records);
    tls_diag_format_records(rx_records, sizeof(rx_records), diag->rx_types,
                            diag->rx_lengths, diag->rx_records);
    ESP_LOGW(TAG,
             "AIRDROP-TLS-FAIL-SUMMARY slot=%u conn=%u port=%u tls=%u status=%d stage=%s "
             "dur_ms=%lld hs_ms=%lld http_ms=%lld tx=%u/%u rx=%u/%u "
             "tx_age_ms=%lld rx_age_ms=%lld last_tx=%s last_rx=%s",
             slot->slot_index, slot->connection, slot->source_port, tls_connected ? 1u : 0u,
             status, tls_diag_phase_name(diag->phase),
             (long long)duration_ms, (long long)handshake_ms, (long long)http_ms,
             (unsigned)diag->tx_calls, (unsigned)diag->tx_bytes,
             (unsigned)diag->rx_calls, (unsigned)diag->rx_bytes,
             tx_age_ms, rx_age_ms, tx_records, rx_records);
}
#endif

static size_t find_header_end(const uint8_t *data, size_t length)
{
    for (size_t i = 0; i + 3 < length; ++i) {
        if (memcmp(data + i, "\r\n\r\n", 4) == 0) {
            return i + 4;
        }
    }
    return 0;
}

static bool starts_with_case(const uint8_t *data, size_t length, const char *prefix)
{
    const size_t prefix_length = strlen(prefix);
    if (length < prefix_length) {
        return false;
    }
    for (size_t i = 0; i < prefix_length; ++i) {
        unsigned char a = data[i];
        unsigned char b = (unsigned char)prefix[i];
        if (a >= 'A' && a <= 'Z') {
            a = (unsigned char)(a + ('a' - 'A'));
        }
        if (b >= 'A' && b <= 'Z') {
            b = (unsigned char)(b + ('a' - 'A'));
        }
        if (a != b) {
            return false;
        }
    }
    return true;
}

static bool parse_content_length(const uint8_t *headers, size_t header_bytes, size_t *length_out)
{
    *length_out = 0;
    size_t offset = 0;
    while (offset < header_bytes) {
        size_t end = offset;
        while (end + 1 < header_bytes && !(headers[end] == '\r' && headers[end + 1] == '\n')) {
            ++end;
        }
        if (starts_with_case(headers + offset, end - offset, "Content-Length:")) {
            size_t p = offset + strlen("Content-Length:");
            while (p < end && (headers[p] == ' ' || headers[p] == '\t')) {
                ++p;
            }
            if (p == end) {
                return false;
            }
            size_t value = 0;
            for (; p < end; ++p) {
                if (headers[p] < '0' || headers[p] > '9') {
                    return false;
                }
                if (value > (SIZE_MAX - (size_t)(headers[p] - '0')) / 10) {
                    return false;
                }
                value = value * 10 + (size_t)(headers[p] - '0');
            }
            *length_out = value;
            return true;
        }
        if (end + 1 >= header_bytes) {
            break;
        }
        offset = end + 2;
    }
    return true;
}

static void tls_pump_other_slots(tls_slot_t *slot)
{
#if CONFIG_BRIDGE_AIRDROP_TLS_DUAL_SLOT
    if (tls_scheduler_ready && slot->slot_index < R6_TLS_SCHED_SLOTS) {
        (void)r6_tls_sched_pump_others(&tls_scheduler, slot->slot_index,
                                       (uint64_t)esp_timer_get_time());
    }
#else
    (void)slot;
#endif
}

static void tls_poll_delay(void)
{
#if CONFIG_BRIDGE_AIRDROP_TLS_SHORT_REQUEST_POLL
    vTaskDelay(1);
#else
    vTaskDelay(pdMS_TO_TICKS(10));
#endif
}

static void tls_slot_yield(tls_slot_t *slot)
{
    tls_pump_other_slots(slot);
    tls_poll_delay();
}

static void tls_write_wait_yield(tls_slot_t *slot)
{
    tls_pump_other_slots(slot);
    /* Preserve the original write-retry cadence (always 10 ms). */
    vTaskDelay(pdMS_TO_TICKS(10));
}

static bool tls_write_all(tls_slot_t *slot, const uint8_t *bytes, size_t length,
                          int64_t deadline_us, int *status)
{
    size_t written = 0;
    while (written < length && esp_timer_get_time() < deadline_us) {
        *status = mbedtls_ssl_write(&slot->tls.ssl, bytes + written, length - written);
        if (*status > 0) {
            written += (size_t)*status;
        } else if (*status == MBEDTLS_ERR_SSL_WANT_READ || *status == MBEDTLS_ERR_SSL_WANT_WRITE) {
            tls_write_wait_yield(slot);
        } else {
            return false;
        }
    }
    if (written != length) {
        *status = MBEDTLS_ERR_SSL_TIMEOUT;
        return false;
    }
    return true;
}

static void log_request_summary(const uint8_t *request, size_t received, size_t header_bytes,
                                size_t body_bytes, bool chunked)
{
    char header_line[512];
    size_t written = 0;
    const size_t limit = header_bytes < sizeof(header_line) - 1 ? header_bytes : sizeof(header_line) - 1;
    for (size_t i = 0; i < limit; ++i) {
        const uint8_t c = request[i];
        if (c == '\r' || c == '\n') {
            if (written == 0 || header_line[written - 1] != '|') {
                header_line[written++] = '|';
            }
        } else if (c >= 0x20 && c < 0x7f) {
            header_line[written++] = (char)c;
        } else {
            header_line[written++] = '.';
        }
    }
    header_line[written] = '\0';
    char body_prefix[65];
    const size_t prefix_bytes = body_bytes < 32 ? body_bytes : 32;
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < prefix_bytes; ++i) {
        body_prefix[i * 2] = hex[decoded_body[i] >> 4];
        body_prefix[i * 2 + 1] = hex[decoded_body[i] & 0x0f];
    }
    body_prefix[prefix_bytes * 2] = '\0';
    ESP_LOGI(TAG, "AIRDROP-HTTP-REQUEST wire_bytes=%u header=%u chunked=%u body=%u "
                  "body_prefix=%s decrypted_request=\"%s\"",
             (unsigned)received, (unsigned)header_bytes, chunked ? 1u : 0u,
             (unsigned)body_bytes, body_prefix, header_line);
}

static bool header_value(const uint8_t *headers, size_t header_bytes, const char *name,
                         char *out, size_t out_cap)
{
    const size_t name_length = strlen(name);
    if (!headers || !name || !out || out_cap == 0) {
        return false;
    }
    out[0] = '\0';
    size_t offset = 0;
    while (offset < header_bytes) {
        size_t end = offset;
        while (end + 1 < header_bytes && !(headers[end] == '\r' && headers[end + 1] == '\n')) {
            ++end;
        }
        if (end > offset + name_length && starts_with_case(headers + offset, end - offset, name) &&
            headers[offset + name_length] == ':') {
            size_t value_start = offset + name_length + 1;
            while (value_start < end && (headers[value_start] == ' ' || headers[value_start] == '\t')) {
                ++value_start;
            }
            size_t value_end = end;
            while (value_end > value_start &&
                   (headers[value_end - 1] == ' ' || headers[value_end - 1] == '\t')) {
                --value_end;
            }
            const size_t length = value_end - value_start;
            const size_t copied = length < out_cap - 1 ? length : out_cap - 1;
            memcpy(out, headers + value_start, copied);
            out[copied] = '\0';
            return true;
        }
        if (end + 1 >= header_bytes) {
            break;
        }
        offset = end + 2;
    }
    return false;
}

static bool value_equals_case_insensitive(const char *value, const char *expected)
{
    return starts_with_case((const uint8_t *)value, strlen(value), expected) &&
           strlen(value) == strlen(expected);
}

#if !CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_FORWARD
static bool content_type_supported(const char *content_type)
{
    while (*content_type == ' ' || *content_type == '\t') {
        ++content_type;
    }
    size_t length = 0;
    while (content_type[length] != '\0' && content_type[length] != ';' &&
           content_type[length] != ' ' && content_type[length] != '\t') {
        ++length;
    }
    return (length == strlen("application/x-dvzip") &&
            starts_with_case((const uint8_t *)content_type, length, "application/x-dvzip")) ||
           (length == strlen("application/x-cpio") &&
            starts_with_case((const uint8_t *)content_type, length, "application/x-cpio"));
}
#endif

typedef enum {
    UPLOAD_CHUNK_SIZE = 0,
    UPLOAD_CHUNK_DATA,
    UPLOAD_CHUNK_DATA_CRLF,
    UPLOAD_CHUNK_TRAILER,
    UPLOAD_CHUNK_DONE,
    UPLOAD_CHUNK_ERROR,
} upload_chunk_phase_t;

typedef struct {
    upload_chunk_phase_t phase;
    char line[40];
    size_t line_length;
    size_t remaining;
    size_t crlf_position;
} upload_chunk_state_t;

#if !CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_FORWARD
// Streaming HTTP chunked decoder for /Upload: feeds arbitrary TLS read slices
// into the bounded decoded-body buffer. Never treats a malformed size line as
// the terminating zero chunk.
static bool upload_chunk_feed(upload_chunk_state_t *state, const uint8_t *data, size_t length,
                              uint8_t *output, size_t output_capacity, size_t *produced)
{
    size_t position = 0;
    while (position < length && state->phase != UPLOAD_CHUNK_DONE) {
        switch (state->phase) {
        case UPLOAD_CHUNK_SIZE:
        case UPLOAD_CHUNK_TRAILER: {
            const uint8_t c = data[position++];
            if (state->line_length >= sizeof(state->line) - 1) {
                state->phase = UPLOAD_CHUNK_ERROR;
                return false;
            }
            state->line[state->line_length++] = (char)c;
            if (c != '\n') {
                break;
            }
            size_t line_length = state->line_length;
            if (line_length > 0 && state->line[line_length - 1] == '\n') {
                --line_length;
            }
            if (line_length > 0 && state->line[line_length - 1] == '\r') {
                --line_length;
            }
            if (state->phase == UPLOAD_CHUNK_TRAILER) {
                state->line_length = 0;
                if (line_length == 0) {
                    state->phase = UPLOAD_CHUNK_DONE;
                }
                break;
            }
            size_t chunk_bytes = 0;
            bool have_digit = false;
            for (size_t i = 0; i < line_length; ++i) {
                const char h = state->line[i];
                if (h == ';' || h == ' ' || h == '\t') {
                    break;
                }
                unsigned digit;
                if (h >= '0' && h <= '9') {
                    digit = (unsigned)(h - '0');
                } else if (h >= 'a' && h <= 'f') {
                    digit = (unsigned)(h - 'a' + 10);
                } else if (h >= 'A' && h <= 'F') {
                    digit = (unsigned)(h - 'A' + 10);
                } else {
                    state->phase = UPLOAD_CHUNK_ERROR;
                    return false;
                }
                if (chunk_bytes > (SIZE_MAX - digit) / 16) {
                    state->phase = UPLOAD_CHUNK_ERROR;
                    return false;
                }
                chunk_bytes = chunk_bytes * 16 + digit;
                have_digit = true;
            }
            state->line_length = 0;
            if (!have_digit) {
                state->phase = UPLOAD_CHUNK_ERROR;
                return false;
            }
            if (chunk_bytes == 0) {
                state->phase = UPLOAD_CHUNK_TRAILER;
            } else {
                state->remaining = chunk_bytes;
                state->phase = UPLOAD_CHUNK_DATA;
            }
            break;
        }
        case UPLOAD_CHUNK_DATA: {
            size_t take = length - position;
            if (take > state->remaining) {
                take = state->remaining;
            }
            if (take > output_capacity - *produced) {
                state->phase = UPLOAD_CHUNK_ERROR;
                return false;
            }
            memcpy(output + *produced, data + position, take);
            *produced += take;
            position += take;
            state->remaining -= take;
            if (state->remaining == 0) {
                state->phase = UPLOAD_CHUNK_DATA_CRLF;
                state->crlf_position = 0;
            }
            break;
        }
        case UPLOAD_CHUNK_DATA_CRLF: {
            const uint8_t expected = state->crlf_position == 0 ? '\r' : '\n';
            if (data[position++] != expected) {
                state->phase = UPLOAD_CHUNK_ERROR;
                return false;
            }
            ++state->crlf_position;
            if (state->crlf_position == 2) {
                state->phase = UPLOAD_CHUNK_SIZE;
                state->line_length = 0;
            }
            break;
        }
        case UPLOAD_CHUNK_DONE:
        case UPLOAD_CHUNK_ERROR:
        default:
            break;
        }
    }
    return state->phase != UPLOAD_CHUNK_ERROR;
}
#endif

static bool send_upload_status(tls_slot_t *slot, int code, const char *reason, int *status)
{
    char response[128];
    const int length = snprintf(response, sizeof(response),
                                "HTTP/1.1 %d %s\r\nContent-Length: 0\r\n"
                                "Connection: close\r\n\r\n", code, reason);
    if (length <= 0 || (size_t)length >= sizeof(response)) {
        return false;
    }
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    slot->probe_response_attempt_us = esp_timer_get_time();
#endif
    const bool sent = tls_write_all(slot, (const uint8_t *)response, (size_t)length,
                                    esp_timer_get_time() +
                                        (int64_t)TLS_RESPONSE_TIMEOUT_MS * 1000,
                                    status);
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    slot->probe_response_status = status != NULL ? *status : 0;
    if (sent && slot->probe_response_us == 0) {
        slot->probe_response_us = esp_timer_get_time();
    }
#endif
    return sent;
}

#if !CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_FORWARD
static int serve_upload(tls_slot_t *slot, size_t header_bytes, size_t received, bool chunked,
                        size_t content_length)
{
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    slot->probe_route = TLS_PROBE_ROUTE_UPLOAD;
#endif
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
    slot->diag.phase = TLS_DIAG_PHASE_UPLOAD;
#endif
    int status = 0;
    char content_type[64] = "";
    char expect[32] = "";
    (void)header_value(request_buffer, header_bytes, "Content-Type", content_type,
                       sizeof(content_type));
    (void)header_value(request_buffer, header_bytes, "Expect", expect, sizeof(expect));
    if (!content_type_supported(content_type)) {
        ESP_LOGW(TAG, "AIRDROP-UPLOAD-UNSUPPORTED content_type=\"%s\"", content_type);
        (void)send_upload_status(slot, 406, "Not Acceptable", &status);
        return -2;
    }
#if CONFIG_BRIDGE_AIRDROP_TLS_DUAL_SLOT
    if (tls_scheduler_ready &&
        !r6_tls_sched_begin_upload(&tls_scheduler, slot->slot_index,
                                   (uint64_t)esp_timer_get_time())) {
        ESP_LOGW(TAG, "AIRDROP-UPLOAD-SLOT-RESERVE-FAIL slot=%u", slot->slot_index);
        (void)send_upload_status(slot, 503, "Service Unavailable", &status);
        return -1;
    }
#endif
    if (value_equals_case_insensitive(expect, "100-continue")) {
        static const uint8_t continue_response[] = "HTTP/1.1 100 Continue\r\n\r\n";
        if (!tls_write_all(slot, continue_response, sizeof(continue_response) - 1,
                           esp_timer_get_time() + (int64_t)TLS_RESPONSE_TIMEOUT_MS * 1000,
                           &status)) {
            return status;
        }
        ESP_LOGI(TAG, "AIRDROP-UPLOAD-CONTINUE sent=1");
    }
    size_t body_capacity = TLS_UPLOAD_MAX_BODY_BYTES;
    uint8_t *body = NULL;
#if CONFIG_SPIRAM
    {
        const size_t psram_largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
        const size_t psram_request = TLS_UPLOAD_PSRAM_BODY_BYTES + TLS_STREAM_DICT_BYTES;
        if (psram_largest >= psram_request) {
            body = (uint8_t *)heap_caps_malloc(psram_request, MALLOC_CAP_SPIRAM);
        }
        if (body != NULL) {
            body_capacity = TLS_UPLOAD_PSRAM_BODY_BYTES;
            ESP_LOGI(TAG, "AIRDROP-UPLOAD-WORKSPACE mode=psram body_limit=%u dict=%u "
                          "free_psram=%u largest_psram=%u largest_internal=%u",
                     (unsigned)body_capacity, (unsigned)TLS_STREAM_DICT_BYTES,
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                     (unsigned)psram_largest,
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL |
                                                                MALLOC_CAP_8BIT));
        } else {
            ESP_LOGW(TAG, "AIRDROP-UPLOAD-WORKSPACE mode=psram-unavailable "
                          "request=%u largest_psram=%u -> internal fallback",
                     (unsigned)psram_request, (unsigned)psram_largest);
        }
    }
#endif
    if (body == NULL) {
#if CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_VERIFY || CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_STORAGE
#if CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_STORAGE
    // USB + Wi-Fi combined builds can leave less contiguous internal RAM than
    // the full 64 KiB body + 32 KiB dictionary workspace. Fall back to a
    // smaller encoded-body window instead of failing every upload allocation.
    const size_t full_workspace = TLS_UPLOAD_MAX_BODY_BYTES + TLS_STREAM_DICT_BYTES;
    if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) <
        full_workspace) {
        body_capacity = TLS_UPLOAD_COMPACT_BODY_BYTES;
        ESP_LOGW(TAG,
                 "AIRDROP-UPLOAD-WORKSPACE mode=compact body_limit=%u dict=%u free=%u largest=%u",
                 (unsigned)body_capacity, (unsigned)TLS_STREAM_DICT_BYTES,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL |
                                                            MALLOC_CAP_8BIT));
    }
#endif
    /* One contiguous workspace sized for the compact profile (49,152 B).
     * Splitting body/dict into two mallocs did not help: the allocator had
     * 53,248 B in its largest block and no second block large enough for the
     * 32 KiB dict after the 24 KiB body was carved out. */
    const size_t body_request_bytes = body_capacity + TLS_STREAM_DICT_BYTES;
#else
    const size_t body_request_bytes = body_capacity;
#endif
    body = malloc(body_request_bytes);
    if (!body) {
        ESP_LOGW(TAG, "AIRDROP-UPLOAD-ALLOC-FAIL what=body requested=%u free=%u largest=%u",
                 (unsigned)body_request_bytes,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
        (void)send_upload_status(slot, 500, "Internal Server Error", &status);
        return -1;
    }
    }
    const int64_t deadline_us = esp_timer_get_time() + (int64_t)TLS_UPLOAD_TIMEOUT_MS * 1000;
    upload_chunk_state_t chunk_state = {0};
    chunk_state.phase = UPLOAD_CHUNK_SIZE;
    size_t body_bytes = 0;
    bool complete = false;
    size_t wire_bytes = received - header_bytes;
    const uint8_t *initial = request_buffer + header_bytes;
    if (chunked) {
        if (!upload_chunk_feed(&chunk_state, initial, wire_bytes, body,
                               body_capacity, &body_bytes)) {
            heap_caps_free(body);
            (void)send_upload_status(slot, 400, "Bad Request", &status);
            return -2;
        }
        complete = chunk_state.phase == UPLOAD_CHUNK_DONE;
    } else {
        if (content_length > body_capacity) {
            heap_caps_free(body);
            (void)send_upload_status(slot, 413, "Payload Too Large", &status);
            return -2;
        }
        size_t take = wire_bytes < content_length ? wire_bytes : content_length;
        memcpy(body, initial, take);
        body_bytes = take;
        complete = body_bytes == content_length;
    }
    uint8_t rx[1024];
    while (!complete && esp_timer_get_time() < deadline_us) {
        status = mbedtls_ssl_read(&slot->tls.ssl, rx, sizeof(rx));
        if (status > 0) {
            wire_bytes += (size_t)status;
            if (chunked) {
                if (!upload_chunk_feed(&chunk_state, rx, (size_t)status, body,
                                       body_capacity, &body_bytes)) {
                    heap_caps_free(body);
                (void)send_upload_status(slot, 413, "Payload Too Large", &status);
                    return -2;
                }
                complete = chunk_state.phase == UPLOAD_CHUNK_DONE;
            } else {
                size_t take = (size_t)status;
                if (body_bytes + take > content_length) {
                    take = content_length - body_bytes;
                }
                if (body_bytes + take > body_capacity) {
                    heap_caps_free(body);
                    (void)send_upload_status(slot, 413, "Payload Too Large", &status);
                    return -2;
                }
                memcpy(body + body_bytes, rx, take);
                body_bytes += take;
                complete = body_bytes == content_length;
            }
        } else if (status == MBEDTLS_ERR_SSL_WANT_READ || status == MBEDTLS_ERR_SSL_WANT_WRITE) {
            // Non-blocking socket: pump the other slot when enabled, then
            // yield one tick (short poll) or a 10 ms slice.
            tls_slot_yield(slot);
        } else {
            ESP_LOGW(TAG, "AIRDROP-UPLOAD-READ-ERR status=%d wire=%u body=%u "
                          "phase=%d remaining=%u complete=%u",
                     status, (unsigned)wire_bytes, (unsigned)body_bytes,
                     (int)chunk_state.phase, (unsigned)chunk_state.remaining,
                     complete ? 1u : 0u);
            heap_caps_free(body);
            return status;
        }
    }
    if (!complete) {
        ESP_LOGW(TAG, "AIRDROP-UPLOAD-TIMEOUT wire=%u body=%u chunk_phase=%d",
                 (unsigned)wire_bytes, (unsigned)body_bytes, (int)chunk_state.phase);
        heap_caps_free(body);
        (void)send_upload_status(slot, 408, "Request Timeout", &status);
        return MBEDTLS_ERR_SSL_TIMEOUT;
    }
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    if (slot->probe_request_done_us == 0) {
        slot->probe_request_done_us = esp_timer_get_time();
    }
#endif
    ESP_LOGI(TAG, "AIRDROP-UPLOAD-BODY content_type=\"%s\" chunked=%u wire=%u body=%u",
             content_type, chunked ? 1u : 0u, (unsigned)wire_bytes, (unsigned)body_bytes);
#if CONFIG_BRIDGE_AIRDROP_UPLOAD_CAPTURE
    {
        uint8_t digest[32] = {0};
        size_t digest_length = 0;
        char digest_hex[65];
        static const char digest_digits[] = "0123456789abcdef";
        if (psa_crypto_init() == PSA_SUCCESS &&
            psa_hash_compute(PSA_ALG_SHA_256, body, body_bytes, digest,
                             sizeof(digest), &digest_length) == PSA_SUCCESS &&
            digest_length == sizeof(digest)) {
            for (size_t i = 0; i < sizeof(digest); ++i) {
                digest_hex[i * 2] = digest_digits[digest[i] >> 4];
                digest_hex[i * 2 + 1] = digest_digits[digest[i] & 0x0f];
            }
            digest_hex[64] = '\0';
            ESP_LOGI(TAG, "UPLOAD_CAPTURE_BEGIN codec=hex wire=%u bytes=%u sha256=%s",
                     (unsigned)wire_bytes, (unsigned)body_bytes, digest_hex);
            for (size_t offset = 0; offset < body_bytes; offset += 128U) {
                const size_t chunk = body_bytes - offset < 128U ? body_bytes - offset : 128U;
                char chunk_hex[257];
                for (size_t i = 0; i < chunk; ++i) {
                    chunk_hex[i * 2] = digest_digits[body[offset + i] >> 4];
                    chunk_hex[i * 2 + 1] = digest_digits[body[offset + i] & 0x0f];
                }
                chunk_hex[chunk * 2] = '\0';
                ESP_LOGI(TAG, "UPLOAD_CAPTURE_DATA offset=%u bytes=%u hex=%s",
                         (unsigned)offset, (unsigned)chunk, chunk_hex);
            }
            ESP_LOGI(TAG, "UPLOAD_CAPTURE_END bytes=%u sha256=%s",
                     (unsigned)body_bytes, digest_hex);
        } else {
            ESP_LOGW(TAG, "UPLOAD_CAPTURE_FAIL reason=sha256_init_or_update");
        }
    }
#endif
#if CONFIG_BRIDGE_AIRDROP_UPLOAD_BODY_DIAGNOSTICS
    {
        static const char hex_digits[] = "0123456789abcdef";
        char body_prefix_hex[129];
        const size_t preview_bytes = body_bytes < 64 ? body_bytes : 64;
        for (size_t i = 0; i < preview_bytes; ++i) {
            body_prefix_hex[i * 2] = hex_digits[body[i] >> 4];
            body_prefix_hex[i * 2 + 1] = hex_digits[body[i] & 0x0f];
        }
        body_prefix_hex[preview_bytes * 2] = '\0';
        ESP_LOGI(TAG, "AIRDROP-UPLOAD-BODY-PREFIX bytes=%u prefix_hex=%s",
                 (unsigned)preview_bytes, body_prefix_hex);
    }
#endif

#if CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_STORAGE
    if (starts_with_case((const uint8_t *)content_type, strlen(content_type),
                         "application/x-dvzip")) {
        airdrop_storage_sink_t *storage =
            (airdrop_storage_sink_t *)malloc(sizeof(*storage));
        airdrop_cpio_stream_t *stream_state =
            (airdrop_cpio_stream_t *)malloc(sizeof(*stream_state));
        uint8_t *stream_dict = body + body_capacity;
        int upload_result = -2;
        if (storage == NULL || stream_state == NULL) {
            ESP_LOGE(TAG, "AIRDROP-UPLOAD-STORAGE result=alloc_failed");
        } else if (airdrop_storage_sink_init(storage) != ESP_OK) {
            ESP_LOGE(TAG, "AIRDROP-UPLOAD-STORAGE result=init_failed");
        } else {
            airdrop_cpio_stream_init(stream_state, airdrop_storage_sink_write,
                                     storage, TLS_STREAM_MAX_OUTPUT_BYTES);
            ESP_LOGI(TAG, "AIRDROP-UPLOAD-STORAGE-START input=%u dict=%u output_limit=%u",
                     (unsigned)body_bytes, (unsigned)TLS_STREAM_DICT_BYTES,
                     (unsigned)TLS_STREAM_MAX_OUTPUT_BYTES);
            const airdrop_upload_result_t stream_result =
                airdrop_dvzip_stream_to_cpio(body, body_bytes, stream_dict,
                                             TLS_STREAM_DICT_BYTES, stream_state);
            const esp_err_t storage_result = airdrop_storage_sink_finish(storage);
            ESP_LOGI(TAG, "AIRDROP-UPLOAD-STORAGE-RESULT stream=%s storage=%s files=%u bytes=%u",
                     airdrop_upload_result_name(stream_result),
                     esp_err_to_name(storage_result),
                     (unsigned)stream_state->file_count,
                     (unsigned)stream_state->total_output);
            if (stream_result == AIRDROP_UPLOAD_OK && storage_result == ESP_OK &&
                stream_state->file_count != 0) {
                if (send_upload_status(slot, 200, "OK", &status)) {
                    ESP_LOGI(TAG, "AIRDROP-UPLOAD-STORAGE-OK files=%u bytes=%u",
                             (unsigned)stream_state->file_count,
                             (unsigned)stream_state->total_output);
                    upload_result = 0;
                } else {
                    upload_result = status;
                }
            } else {
                (void)send_upload_status(slot, 400, "Bad Request", &status);
            }
        }
        free(storage);
        free(stream_state);
        heap_caps_free(body);
        return upload_result;
    }
    (void)send_upload_status(slot, 406, "Not Acceptable", &status);
    heap_caps_free(body);
    return -2;
#endif

#if CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_VERIFY
    if (starts_with_case((const uint8_t *)content_type, strlen(content_type),
                         "application/x-dvzip")) {
        airdrop_cpio_stream_t *stream_state =
            (airdrop_cpio_stream_t *)malloc(sizeof(*stream_state));
        uint8_t *stream_dict = body + body_capacity;
        if (stream_state == NULL) {
            ESP_LOGW(TAG, "AIRDROP-UPLOAD-STREAM-RESULT result=alloc_failed stage=cpio_state");
        } else {
            memset(&upload_stream_verify, 0, sizeof(upload_stream_verify));
            airdrop_cpio_stream_init(stream_state, upload_stream_verify_sink,
                                     &upload_stream_verify,
                                     TLS_STREAM_MAX_OUTPUT_BYTES);
            ESP_LOGI(TAG, "AIRDROP-UPLOAD-STREAM-START input=%u dict=%u output_limit=%u",
                     (unsigned)body_bytes, (unsigned)TLS_STREAM_DICT_BYTES,
                     (unsigned)TLS_STREAM_MAX_OUTPUT_BYTES);
            const airdrop_upload_result_t stream_result =
                airdrop_dvzip_stream_to_cpio(body, body_bytes, stream_dict,
                                             TLS_STREAM_DICT_BYTES, stream_state);
            upload_stream_verify_file_finish();
            ESP_LOGI(TAG, "AIRDROP-UPLOAD-STREAM-RESULT result=%s files=%u bytes=%u",
                     airdrop_upload_result_name(stream_result),
                     (unsigned)stream_state->file_count,
                     (unsigned)stream_state->total_output);
            free(stream_state);
        }
    }
#endif

    uint8_t *cpio_scratch = malloc(TLS_UPLOAD_MAX_CPIO_BYTES);
    size_t cpio_capacity = TLS_UPLOAD_MAX_CPIO_BYTES;
    bool cpio_scratch_allocated = cpio_scratch != NULL;
    if (!cpio_scratch) {
        ESP_LOGW(TAG, "AIRDROP-UPLOAD-ALLOC-FALLBACK what=cpio requested=%u free=%u largest=%u",
                 (unsigned)TLS_UPLOAD_MAX_CPIO_BYTES,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
        cpio_capacity = 32768;
        cpio_scratch = malloc(cpio_capacity);
        cpio_scratch_allocated = cpio_scratch != NULL;
    }
    if (!cpio_scratch) {
        ESP_LOGW(TAG, "AIRDROP-UPLOAD-ALLOC-FALLBACK what=cpio_static capacity=%u free=%u largest=%u",
                 (unsigned)TLS_DECODED_BODY_BYTES,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
        cpio_capacity = TLS_DECODED_BODY_BYTES;
        cpio_scratch = decoded_body;
    }
    ESP_LOGI(TAG, "AIRDROP-UPLOAD-DECODE-START content_type=\"%s\" input=%u scratch=%u allocated=%u",
             content_type, (unsigned)body_bytes, (unsigned)cpio_capacity,
             cpio_scratch_allocated ? 1u : 0u);
#if CONFIG_BRIDGE_AIRDROP_UPLOAD_BODY_DIAGNOSTICS
    if (starts_with_case((const uint8_t *)content_type, strlen(content_type),
                         "application/x-dvzip")) {
        size_t probe_cpio_len = 0;
        const airdrop_upload_result_t probe_result = airdrop_dvzip_decode(
            body, body_bytes, cpio_scratch, cpio_capacity, &probe_cpio_len, NULL);
        ESP_LOGI(TAG, "AIRDROP-UPLOAD-DVZIP-PROBE result=%s cpio_bytes=%u",
                 airdrop_upload_result_name(probe_result), (unsigned)probe_cpio_len);
    }
#endif
#if CONFIG_BRIDGE_AIRDROP_UPLOAD_TINFL_LOWLEVEL
    if (starts_with_case((const uint8_t *)content_type, strlen(content_type),
                         "application/x-dvzip")) {
        const airdrop_upload_result_t diag_result = airdrop_upload_diagnose_tinfl(
            body, body_bytes, cpio_scratch, cpio_capacity);
        ESP_LOGI(TAG, "AIRDROP-UPLOAD-TINFL-DIAG-DONE result=%s",
                 airdrop_upload_result_name(diag_result));
    }
#endif
    airdrop_upload_file_t files[AIRDROP_UPLOAD_MAX_FILES];
    size_t file_count = 0;
    const airdrop_upload_result_t decoded = airdrop_upload_decode(
        content_type, body, body_bytes, cpio_scratch, cpio_capacity,
        files, AIRDROP_UPLOAD_MAX_FILES, &file_count, NULL);
    ESP_LOGI(TAG, "AIRDROP-UPLOAD-DECODED result=%s files=%u",
             airdrop_upload_result_name(decoded), (unsigned)file_count);
    int result = 0;
    if (decoded == AIRDROP_UPLOAD_OK && file_count > 0) {
        for (size_t i = 0; i < file_count; ++i) {
            ESP_LOGI(TAG, "AIRDROP-UPLOAD-FILE index=%u name=\"%s\" bytes=%u",
                     (unsigned)i, files[i].name, (unsigned)files[i].size);
        }
        if (send_upload_status(slot, 200, "OK", &status)) {
            ESP_LOGI(TAG, "AIRDROP-UPLOAD-OK files=%u bytes=%u", (unsigned)file_count,
                     (unsigned)body_bytes);
        } else {
            result = status;
        }
    } else {
        ESP_LOGW(TAG, "AIRDROP-UPLOAD-REJECT reason=%s result=%d",
                 airdrop_upload_result_name(decoded), (int)decoded);
        (void)send_upload_status(slot, decoded == AIRDROP_UPLOAD_ERR_TOO_LARGE ? 413 : 400,
                                 decoded == AIRDROP_UPLOAD_ERR_TOO_LARGE ? "Payload Too Large"
                                                                         : "Bad Request",
                                 &status);
        result = -2;
    }
    if (cpio_scratch_allocated) {
        free(cpio_scratch);
    }
    heap_caps_free(body);
    return result;
}
#endif

#if 0 /* Pre-ESP32Drop body-waiting implementation, kept only for diff history. */
static int serve_http_legacy(tls_slot_t *slot)
{
    const int64_t deadline_us = esp_timer_get_time() + (int64_t)TLS_REQUEST_TIMEOUT_MS * 1000;
    size_t received = 0;
    size_t header_bytes = 0;
    size_t body_bytes = 0;
    bool chunked = false;
    bool body_complete = false;
    int status = 0;
#if CONFIG_BRIDGE_AIRDROP_ASK_STAGE_LOGS
    int64_t ask_header_time_us = -1;
    int64_t ask_body_time_us = -1;
    int64_t ask_plist_time_us = -1;
    int64_t ask_response_time_us = -1;
    size_t ask_wire_body_bytes = 0;
    size_t ask_plist_bytes = 0;
    bool ask_plist_ok = false;
#endif
    while (esp_timer_get_time() < deadline_us && received < TLS_REQUEST_BYTES) {
        status = mbedtls_ssl_read(&slot->tls.ssl, request_buffer + received,
                                  TLS_REQUEST_BYTES - received);
        if (status > 0) {
            received += (size_t)status;
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
            if (slot->probe_http_first_byte_us == 0) {
                slot->probe_http_first_byte_us = esp_timer_get_time();
            }
#endif
            if (header_bytes == 0) {
                header_bytes = find_header_end(request_buffer, received);
                if (header_bytes > TLS_HEADER_LIMIT_BYTES) {
                    return -1;
                }
                if (header_bytes == 0 && received > TLS_HEADER_LIMIT_BYTES) {
                    return -1;
                }
                if (header_bytes != 0) {
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
                    if (slot->probe_http_headers_us == 0) {
                        slot->probe_http_headers_us = esp_timer_get_time();
                    }
                    if (slot->probe_route == TLS_PROBE_ROUTE_NONE) {
                        static const char probe_discover_prefix[] = "POST /Discover HTTP/1.";
                        static const char probe_ask_prefix[] = "POST /Ask HTTP/1.";
                        static const char probe_upload_prefix[] = "POST /Upload HTTP/1.";
                        if (received >= sizeof(probe_discover_prefix) - 1 &&
                            memcmp(request_buffer, probe_discover_prefix,
                                   sizeof(probe_discover_prefix) - 1) == 0) {
                            slot->probe_route = TLS_PROBE_ROUTE_DISCOVER;
                        } else if (received >= sizeof(probe_ask_prefix) - 1 &&
                                   memcmp(request_buffer, probe_ask_prefix,
                                          sizeof(probe_ask_prefix) - 1) == 0) {
                            slot->probe_route = TLS_PROBE_ROUTE_ASK;
                        } else if (received >= sizeof(probe_upload_prefix) - 1 &&
                                   memcmp(request_buffer, probe_upload_prefix,
                                          sizeof(probe_upload_prefix) - 1) == 0) {
                            slot->probe_route = TLS_PROBE_ROUTE_UPLOAD;
                        } else {
                            slot->probe_route = TLS_PROBE_ROUTE_OTHER;
                        }
                    }
#endif
                    chunked = airdrop_has_chunked_transfer_encoding(request_buffer, header_bytes);
                    if (!parse_content_length(request_buffer, header_bytes, &body_bytes)) {
                        return -1;
                    }
#if CONFIG_BRIDGE_AIRDROP_ASK_STAGE_LOGS
                    static const char ask_header_prefix[] = "POST /Ask HTTP/1.";
                    if (received >= sizeof(ask_header_prefix) - 1 &&
                        memcmp(request_buffer, ask_header_prefix,
                               sizeof(ask_header_prefix) - 1) == 0) {
                        ask_header_time_us = esp_timer_get_time();
                    }
#endif
                    static const char upload_prefix[] = "POST /Upload HTTP/1.";
                    if (received >= sizeof(upload_prefix) - 1 &&
                        memcmp(request_buffer, upload_prefix, sizeof(upload_prefix) - 1) == 0) {
                        return serve_upload(slot, header_bytes, received, chunked, body_bytes);
                    }
                    if (!chunked && body_bytes > TLS_REQUEST_BYTES - header_bytes) {
                        return -1;
                    }
                    decoded_body[0] = 0;
                }
            }
            if (header_bytes != 0 && !body_complete) {
                if (chunked) {
                    const airdrop_chunk_result_t chunk_result = airdrop_chunked_decode(
                        request_buffer + header_bytes, received - header_bytes, decoded_body,
                        TLS_DECODED_BODY_BYTES, &body_bytes);
                    if (chunk_result == AIRDROP_CHUNK_INVALID) {
                        return -1;
                    }
                    body_complete = chunk_result == AIRDROP_CHUNK_COMPLETE;
                } else if (received >= header_bytes + body_bytes) {
                    if (body_bytes != 0 && body_bytes <= TLS_DECODED_BODY_BYTES) {
                        memcpy(decoded_body, request_buffer + header_bytes, body_bytes);
                    }
                    body_complete = true;
                }
            }
            if (header_bytes != 0 && body_complete) {
                break;
            }
        } else if (status == MBEDTLS_ERR_SSL_WANT_READ || status == MBEDTLS_ERR_SSL_WANT_WRITE) {
            // Pump the other TLS slot (dual mode) and yield one tick/slice so
            // the reply is produced as soon as request records arrive.
            tls_slot_yield(slot);
        } else {
#if CONFIG_BRIDGE_AIRDROP_TLS_READ_DIAGNOSTICS
            if (received > 0 || status != MBEDTLS_ERR_SSL_WANT_READ) {
                char preview_hex[97];
                const size_t preview_bytes = received < 48 ? received : 48;
                static const char digits[] = "0123456789abcdef";
                for (size_t i = 0; i < preview_bytes; ++i) {
                    preview_hex[i * 2] = digits[request_buffer[i] >> 4];
                    preview_hex[i * 2 + 1] = digits[request_buffer[i] & 0x0f];
                }
                preview_hex[preview_bytes * 2] = '\0';
                ESP_LOGW(TAG, "AIRDROP-HTTP-READ-ERR direction=rx status=%d received=%u "
                              "header=%u chunked=%u prefix_hex=%s",
                         status, (unsigned)received, (unsigned)header_bytes,
                         chunked ? 1u : 0u, preview_hex);
            }
#endif
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
            if (received > 0) {
                char probe_text[201];
                const size_t probe_bytes = received < 200 ? received : 200;
                for (size_t i = 0; i < probe_bytes; ++i) {
                    const uint8_t byte = request_buffer[i];
                    probe_text[i] = (byte >= 0x20 && byte <= 0x7e) ? (char)byte : '|';
                }
                probe_text[probe_bytes] = '\0';
                ESP_LOGW(TAG, "AIRDROP-HTTP-PROBE-ERR status=%d received=%u header=%u chunked=%u "
                              "text=\"%s\"",
                         status, (unsigned)received, (unsigned)header_bytes,
                         chunked ? 1u : 0u, probe_text);
            }
#endif
            return status;
        }
    }
    if (header_bytes == 0 || !body_complete) {
        return MBEDTLS_ERR_SSL_TIMEOUT;
    }
    static const char discover_prefix[] = "POST /Discover HTTP/1.";
    static const char ask_prefix[] = "POST /Ask HTTP/1.";
    const bool discover = received >= sizeof(discover_prefix) - 1 &&
                          memcmp(request_buffer, discover_prefix, sizeof(discover_prefix) - 1) == 0;
    const bool ask = received >= sizeof(ask_prefix) - 1 &&
                     memcmp(request_buffer, ask_prefix, sizeof(ask_prefix) - 1) == 0;
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    slot->probe_route = ask ? TLS_PROBE_ROUTE_ASK : TLS_PROBE_ROUTE_DISCOVER;
    if (!discover && !ask) {
        slot->probe_route = TLS_PROBE_ROUTE_OTHER;
    }
    if (slot->probe_request_done_us == 0) {
        slot->probe_request_done_us = esp_timer_get_time();
    }
#endif
#if CONFIG_BRIDGE_AIRDROP_ASK_STAGE_LOGS
    if (ask) {
        ask_body_time_us = esp_timer_get_time();
        ask_wire_body_bytes = received - header_bytes;
        ask_plist_bytes = body_bytes;
        airdrop_sender_ask_response_t parsed_probe;
        ask_plist_ok = airdrop_sender_parse_ask_response(
            decoded_body, ask_plist_bytes, &parsed_probe);
        ask_plist_time_us = esp_timer_get_time();
    }
#endif
    const int64_t response_deadline = esp_timer_get_time() + (int64_t)TLS_RESPONSE_TIMEOUT_MS * 1000;
    if (!discover && !ask) {
        static const uint8_t not_found[] =
            "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        (void)tls_write_all(slot, not_found, sizeof(not_found) - 1, response_deadline, &status);
        log_request_summary(request_buffer, received, header_bytes, body_bytes, chunked);
        return -2;
    }
    const char *content_type = ask ? "application/x-apple-plist" : "application/octet-stream";
    const uint8_t *response_body = ask ? airdrop_ask_response : airdrop_discover_response;
    const size_t response_body_bytes = ask ? sizeof(airdrop_ask_response)
                                           : sizeof(airdrop_discover_response);
    char head[192];
    const int head_length = snprintf(head, sizeof(head),
                                     "HTTP/1.1 200 OK\r\nContent-Length: %u\r\n"
                                     "Content-Type: %s\r\n"
                                     "Connection: close\r\n\r\n",
                                     (unsigned)response_body_bytes, content_type);
    if (head_length <= 0 || (size_t)head_length >= sizeof(head)) {
        return status;
    }
#if CONFIG_BRIDGE_AIRDROP_HTTP_SINGLE_RECORD_WRITE
    uint8_t combined_response[384];
    const size_t combined_bytes = (size_t)head_length + response_body_bytes;
    if (combined_bytes > sizeof(combined_response)) {
        return MBEDTLS_ERR_SSL_BUFFER_TOO_SMALL;
    }
    memcpy(combined_response, head, (size_t)head_length);
    memcpy(combined_response + head_length, response_body, response_body_bytes);
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    slot->probe_response_attempt_us = esp_timer_get_time();
#endif
    const bool response_sent =
        tls_write_all(slot, combined_response, combined_bytes, response_deadline, &status);
#else
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    slot->probe_response_attempt_us = esp_timer_get_time();
#endif
    const bool response_sent =
        tls_write_all(slot, (const uint8_t *)head, (size_t)head_length, response_deadline, &status) &&
        tls_write_all(slot, response_body, response_body_bytes, response_deadline, &status);
#endif
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    slot->probe_response_status = status;
    if (response_sent && slot->probe_response_us == 0) {
        slot->probe_response_us = esp_timer_get_time();
    }
#endif
    if (!response_sent) {
        return status;
    }
#if CONFIG_BRIDGE_AIRDROP_ASK_STAGE_LOGS
    if (ask) {
        ask_response_time_us = esp_timer_get_time();
        // Emitted only after the response has been handed to TLS/lwIP so the
        // UART output cannot occupy the AWDL reply window. Stage 5 (TCP ACK)
        // is intentionally not logged here: mbedTLS exposes no ACK callback;
        // it is established offline from the RX ACK in the TLS trace.
        ESP_LOGI(TAG, "ASK_HEADER_RECEIVED route=/Ask header=%u chunked=%u t_us=%lld",
                 (unsigned)header_bytes, chunked ? 1u : 0u, (long long)ask_header_time_us);
        ESP_LOGI(TAG, "ASK_BODY_COMPLETE wire=%u decoded=%u chunked=%u t_us=%lld",
                 (unsigned)ask_wire_body_bytes, (unsigned)ask_plist_bytes,
                 chunked ? 1u : 0u, (long long)ask_body_time_us);
        ESP_LOGI(TAG, "ASK_PLIST_DECODED valid=%u parser=airdrop_sender_parse_ask_response "
                      "bytes=%u t_us=%lld",
                 ask_plist_ok ? 1u : 0u, (unsigned)ask_plist_bytes,
                 (long long)ask_plist_time_us);
        ESP_LOGI(TAG, "ASK_RESPONSE_SENT route=/Ask status=200 body=%u t_us=%lld",
                 (unsigned)(sizeof(airdrop_ask_response)),
                 (long long)ask_response_time_us);
    }
#endif
    ESP_LOGI(TAG, "AIRDROP-HTTP-200 route=%s content_type=%s body=%u",
             ask ? "/Ask" : "/Discover", content_type, (unsigned)response_body_bytes);
    log_request_summary(request_buffer, received, header_bytes, body_bytes, chunked);
    return 0;
}
#endif /* legacy body-waiting implementation */

/* New ESP32Drop-compatible header-first /Discover + /Ask and unchanged
 * streaming /Upload path. The opt-in product forward path replaces only
 * /Upload handling with a truly incremental no-storage relay. */
#if CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_FORWARD
#include "serve_upload_forward.inc"
#endif
#include "serve_http_early.inc"

#if !CONFIG_BRIDGE_AIRDROP_TLS_DUAL_SLOT
static void handle_connection(int client_fd, const struct sockaddr_in6 *source, unsigned number)
{
    tls_slot_t *slot = &single_slot;
    memset(slot, 0, sizeof(*slot));
    slot->slot_index = 0;
    slot->connection = number;
    slot->fd = client_fd;
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    slot->probe_accept_us = esp_timer_get_time();
#endif
    slot->source_port = (unsigned)ntohs(source->sin6_port);
    (void)inet6_ntoa_r(source->sin6_addr, slot->source, sizeof(slot->source));
    memcpy(slot->source_ipv6, source->sin6_addr.s6_addr, sizeof(slot->source_ipv6));
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
    tls_diag_reset(&slot->diag);
#endif
    (void)fcntl(client_fd, F_SETFL, fcntl(client_fd, F_GETFL, 0) | O_NONBLOCK);
    const int no_delay = 1;
    (void)setsockopt(client_fd, IPPROTO_TCP, TCP_NODELAY, &no_delay, sizeof(no_delay));
    mbedtls_x509_crt_init(&slot->tls.certificate);
    mbedtls_pk_init(&slot->tls.private_key);
    mbedtls_ssl_config_init(&slot->tls.config);
    mbedtls_ssl_init(&slot->tls.ssl);
    mbedtls_net_init(&slot->tls.net);
    slot->tls.net.fd = client_fd;

    int status = 0;
    status = mbedtls_x509_crt_parse(
        &slot->tls.certificate, s3bridge_lab_cert_pem_start,
        (size_t)(s3bridge_lab_cert_pem_end - s3bridge_lab_cert_pem_start));
    if (status == 0) {
        status = mbedtls_pk_parse_key(
            &slot->tls.private_key, s3bridge_lab_key_pem_start,
            (size_t)(s3bridge_lab_key_pem_end - s3bridge_lab_key_pem_start), NULL, 0);
    }
    if (status == 0) {
        status = mbedtls_ssl_config_defaults(
            &slot->tls.config, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM,
            MBEDTLS_SSL_PRESET_DEFAULT);
    }
    if (status == 0) {
        mbedtls_ssl_conf_authmode(&slot->tls.config, MBEDTLS_SSL_VERIFY_NONE);
#if CONFIG_BRIDGE_AIRDROP_TLS_FORCE_P256
        static const uint16_t lab_p256_only_groups[] = {
            MBEDTLS_SSL_IANA_TLS_GROUP_SECP256R1,
            MBEDTLS_SSL_IANA_TLS_GROUP_NONE,
        };
        mbedtls_ssl_conf_groups(&slot->tls.config, lab_p256_only_groups);
#endif
#if defined(MBEDTLS_SSL_PROTO_TLS1_2)
        mbedtls_ssl_conf_min_tls_version(&slot->tls.config, MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_max_tls_version(&slot->tls.config, MBEDTLS_SSL_VERSION_TLS1_2);
#endif
        status = mbedtls_ssl_conf_own_cert(&slot->tls.config, &slot->tls.certificate,
                                           &slot->tls.private_key);
    }
    if (status == 0) {
        status = mbedtls_ssl_setup(&slot->tls.ssl, &slot->tls.config);
    }
    if (status == 0) {
#if defined(MBEDTLS_SSL_VARIABLE_BUFFER_LENGTH)
        (void)mbedtls_ssl_set_mtu(&slot->tls.ssl, 1460);
#endif
        mbedtls_ssl_set_bio(&slot->tls.ssl, slot, tls_bio_send, tls_bio_recv, NULL);
        const int64_t deadline_us = esp_timer_get_time() +
                                    (int64_t)TLS_HANDSHAKE_TIMEOUT_MS * 1000;
        do {
            status = mbedtls_ssl_handshake(&slot->tls.ssl);
            if (status == MBEDTLS_ERR_SSL_WANT_READ || status == MBEDTLS_ERR_SSL_WANT_WRITE) {
                tls_poll_delay();
            }
        } while ((status == MBEDTLS_ERR_SSL_WANT_READ ||
                  status == MBEDTLS_ERR_SSL_WANT_WRITE) && esp_timer_get_time() < deadline_us);
        if ((status == MBEDTLS_ERR_SSL_WANT_READ || status == MBEDTLS_ERR_SSL_WANT_WRITE) &&
            esp_timer_get_time() >= deadline_us) {
            status = MBEDTLS_ERR_SSL_TIMEOUT;
        }
    }
    const bool tls_connected = status == 0;
    slot->tls_connected = tls_connected;
    slot->last_status = status;
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    slot->probe_handshake_done_us = esp_timer_get_time();
#endif
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
    slot->diag.handshake_done_us = esp_timer_get_time();
    if (tls_connected) {
        slot->diag.phase = TLS_DIAG_PHASE_HTTP_WAIT;
    }
#endif
    if (tls_connected) {
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
        awdl_tls_trace_record_tls_connected((uint64_t)esp_timer_get_time());
#endif
        const mbedtls_x509_crt *peer_cert = mbedtls_ssl_get_peer_cert(&slot->tls.ssl);
        const size_t peer_cert_bytes = peer_cert ? peer_cert->raw.len : 0;
        ESP_LOGI(TAG, "AIRDROP-TLS-CONNECTED connection=%u version=%s cipher=%s "
                      "peer_cert_bytes=%u lab_self_signed=1",
                 number, mbedtls_ssl_get_version(&slot->tls.ssl),
                 mbedtls_ssl_get_ciphersuite(&slot->tls.ssl), (unsigned)peer_cert_bytes);
        status = serve_http(slot);
        slot->last_status = status;
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
        if (status == 0) {
            slot->diag.phase = TLS_DIAG_PHASE_DONE;
        }
#endif
        const int close_status = mbedtls_ssl_close_notify(&slot->tls.ssl);
        ESP_LOGI(TAG, "AIRDROP-TLS-END connection=%u http_status=%d notify=%d",
                 number, status, close_status);
    }
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
    awdl_tls_trace_record_tls_result((uint64_t)esp_timer_get_time(), status, tls_connected);
#endif
    ESP_LOGW(TAG, "AIRDROP-TLS-RESULT connection=%u source=%s port=%u tls=%u status=%d",
             number, slot->source, slot->source_port, tls_connected ? 1u : 0u, status);
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
    if (!tls_connected || status != 0) {
        tls_diag_log_failure(slot, status, tls_connected);
    }
#endif
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
    awdl_tls_trace_dump(number, status, tls_connected);
#endif
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    tls_probe_log(slot,
                  tls_connected ? (status == 0 ? "http_done" : "http_error")
                                : (status == MBEDTLS_ERR_SSL_TIMEOUT ? "handshake_timeout"
                                                                     : "handshake_error"),
                  status, tls_connected);
#endif
    mbedtls_ssl_free(&slot->tls.ssl);
    mbedtls_ssl_config_free(&slot->tls.config);
    mbedtls_pk_free(&slot->tls.private_key);
    mbedtls_x509_crt_free(&slot->tls.certificate);
    slot->tls.net.fd = -1;
}
#endif

#if CONFIG_BRIDGE_AIRDROP_TLS_SINGLE_ACTIVE_PREEMPT
static bool dual_slot_setup(void *context, unsigned slot_index, int conn_id);
static r6_tls_hs_result_t dual_handshake_step(void *context, unsigned slot_index);
static void dual_slot_close(void *context, unsigned slot_index, int conn_id,
                            r6_tls_close_reason_t reason);
/*
 * ESP32Drop ad_port_esp32.cpp tcp_listen_task(): a non-blocking select()
 * loop over up to 12 concurrently pending sockets. Every accepted fd stays
 * pending until select() says it is readable and MSG_PEEK sees a complete
 * stream (a real ClientHello rather than an idle racing socket). The NEWEST
 * readable fd is adopted. A live handshake is preempted only when it has been
 * silent for >1.2 s and the waiting candidate is newer. After one handshake
 * succeeds every other racing connection is culled before HTTP is served.
 *
 * Our earlier single-active loop preempted on ANY readable pending socket and
 * expired pending fds after two seconds; both behaviours are removed here.
 */
enum {
    PREEMPT_PENDING_MAX = 12,
    PREEMPT_ACTIVE_SILENCE_US = CONFIG_BRIDGE_AIRDROP_TLS_PREEMPT_SILENCE_MS * 1000,
    PREEMPT_SELECT_TICK_US = 100000,
};
typedef struct {
    int fd;
    struct sockaddr_in6 source;
    uint64_t born_us;
    uint64_t order;
} preempt_pending_t;
static preempt_pending_t preempt_pending[PREEMPT_PENDING_MAX];
static bool preempt_pending_ready;
static uint64_t preempt_order_counter;
static uint32_t preempt_stats_accepted;
static uint32_t preempt_stats_eof_reaped;
static uint32_t preempt_stats_evicted;
static uint32_t preempt_stats_adopted;
static uint32_t preempt_stats_preempted;
static uint32_t preempt_stats_culled;

static void preempt_init(void)
{
    if (preempt_pending_ready) return;
    for (unsigned i = 0; i < PREEMPT_PENDING_MAX; ++i) preempt_pending[i].fd = -1;
    preempt_pending_ready = true;
}

/* Drain lwIP's accept backlog without ever blocking the radio-side cadence.
 * Silent sockets are NOT expired here: only EOF/error reaps them, exactly as
 * upstream's select loop does. */
static void preempt_drain(int listener, uint64_t now)
{
    for (;;) {
        struct sockaddr_in6 src = {0};
        socklen_t len = sizeof(src);
        const int fd = accept(listener, (struct sockaddr *)&src, &len);
        if (fd < 0) break;
        const int one = 1;
        (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        const int flags = fcntl(fd, F_GETFL, 0);
        if (flags >= 0) {
            (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        }
        unsigned use = PREEMPT_PENDING_MAX;
        for (unsigned i = 0; i < PREEMPT_PENDING_MAX; ++i) {
            if (preempt_pending[i].fd < 0) { use = i; break; }
        }
        if (use == PREEMPT_PENDING_MAX) {
            /* Upstream evicts the oldest non-active entry when the table is
             * full. The active socket is not in this table at all. */
            unsigned old = 0;
            for (unsigned i = 1; i < PREEMPT_PENDING_MAX; ++i) {
                if (preempt_pending[i].order < preempt_pending[old].order) old = i;
            }
            const uint64_t age_ms = (now - preempt_pending[old].born_us) / 1000;
            close(preempt_pending[old].fd);
            preempt_stats_evicted++;
            ESP_LOGW(TAG, "AIRDROP-TLS-PENDING-EVICT fd=%d age_ms=%lu evicted=%lu",
                     preempt_pending[old].fd, (unsigned long)age_ms,
                     (unsigned long)preempt_stats_evicted);
            use = old;
        }
        preempt_pending[use].fd = fd;
        preempt_pending[use].source = src;
        preempt_pending[use].born_us = now;
        preempt_pending[use].order = ++preempt_order_counter;
        preempt_stats_accepted++;
    }
}

static void preempt_close_all_pending(void)
{
    for (unsigned i = 0; i < PREEMPT_PENDING_MAX; ++i) {
        if (preempt_pending[i].fd >= 0) {
            close(preempt_pending[i].fd);
            preempt_pending[i].fd = -1;
            preempt_stats_culled++;
        }
    }
}

static void single_active_listener_loop(int listener)
{
    preempt_init();
    tls_listener_backlog_fd = listener;
    tls_slot_t *slot = &tls_slots[0];
    int active_fd = -1;
    uint64_t active_order = 0;
    uint64_t handshake_started_us = 0;
    uint64_t last_activity_us = 0;
    ESP_LOGI(TAG, "AIRDROP-TLS-SELECT mode=upstream-racing pending_max=%u "
                  "preempt_silence_ms=%u handshake_timeout_ms=%u",
             (unsigned)PREEMPT_PENDING_MAX, (unsigned)(PREEMPT_ACTIVE_SILENCE_US / 1000),
             (unsigned)TLS_HANDSHAKE_TIMEOUT_MS);
    for (;;) {
        uint64_t now = (uint64_t)esp_timer_get_time();
        preempt_drain(listener, now);

        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(listener, &read_fds);
        int max_fd = listener;
        for (unsigned i = 0; i < PREEMPT_PENDING_MAX; ++i) {
            const int fd = preempt_pending[i].fd;
            if (fd >= 0) {
                FD_SET(fd, &read_fds);
                if (fd > max_fd) max_fd = fd;
            }
        }
        if (active_fd >= 0) {
            FD_SET(active_fd, &read_fds);
            if (active_fd > max_fd) max_fd = active_fd;
        }
        struct timeval timeout = {
            .tv_sec = 0,
            .tv_usec = PREEMPT_SELECT_TICK_US,
        };
        const int ready = select(max_fd + 1, &read_fds, NULL, NULL, &timeout);
        now = (uint64_t)esp_timer_get_time();
        if (ready < 0) {
            if (errno != EINTR) {
                ESP_LOGW(TAG, "AIRDROP-TLS-SELECT-ERR errno=%d", errno);
                vTaskDelay(1);
            }
            continue;
        }

        /* Reap only pending sockets select() marked readable, and only when
         * MSG_PEEK says EOF/error. An idle pending fd is left alone. */
        int candidate = -1;
        uint64_t candidate_order = 0;
        for (unsigned i = 0; i < PREEMPT_PENDING_MAX; ++i) {
            const int fd = preempt_pending[i].fd;
            if (fd < 0 || !FD_ISSET(fd, &read_fds)) continue;
            unsigned char byte;
            const int peek = recv(fd, &byte, 1, MSG_PEEK);
            if (peek <= 0) {
                if (peek == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                    close(fd);
                    preempt_pending[i].fd = -1;
                    preempt_stats_eof_reaped++;
                }
                continue;
            }
            if (candidate < 0 || preempt_pending[i].order > candidate_order) {
                candidate = (int)i;
                candidate_order = preempt_pending[i].order;
            }
        }
        if (active_fd >= 0 && FD_ISSET(active_fd, &read_fds)) {
            last_activity_us = now;
        }

        bool adopt = false;
        if (active_fd < 0 && candidate >= 0) {
            adopt = true;
        } else if (active_fd >= 0 && candidate >= 0 &&
                   preempt_pending[candidate].order > active_order &&
                   now - last_activity_us > PREEMPT_ACTIVE_SILENCE_US) {
            ESP_LOGI(TAG, "AIRDROP-TLS-PREEMPT old_fd=%d new_fd=%d silent_ms=%lu "
                          "preempted=%lu",
                     active_fd, preempt_pending[candidate].fd,
                     (unsigned long)((now - last_activity_us) / 1000),
                     (unsigned long)(preempt_stats_preempted + 1));
            dual_slot_close(NULL, 0, active_fd, R6_CLOSE_HANDSHAKE_ERROR);
            active_fd = -1;
            active_order = 0;
            preempt_stats_preempted++;
            adopt = true;
        }

        if (adopt) {
            preempt_pending_t *entry = &preempt_pending[candidate];
            const int fd = entry->fd;
            const uint64_t born_us = entry->born_us;
            entry->fd = -1;
            tls_pending_source = entry->source;
            if (dual_slot_setup(NULL, 0, fd)) {
                active_fd = fd;
                active_order = candidate_order;
                handshake_started_us = now;
                last_activity_us = now;
                preempt_stats_adopted++;
                unsigned pending_live = 0;
                for (unsigned i = 0; i < PREEMPT_PENDING_MAX; ++i) {
                    if (preempt_pending[i].fd >= 0) pending_live++;
                }
                ESP_LOGI(TAG, "AIRDROP-TLS-ADOPT fd=%d age_ms=%lu pending=%u accepted=%lu "
                              "adopted=%lu eof_reaped=%lu evicted=%lu",
                         fd, (unsigned long)((now - born_us) / 1000),
                         pending_live, (unsigned long)preempt_stats_accepted,
                         (unsigned long)preempt_stats_adopted,
                         (unsigned long)preempt_stats_eof_reaped,
                         (unsigned long)preempt_stats_evicted);
            } else {
                dual_slot_close(NULL, 0, fd, R6_CLOSE_SETUP_FAILED);
            }
        }

        if (active_fd < 0) {
            continue;
        }
        const r6_tls_hs_result_t hs = dual_handshake_step(NULL, 0);
        if (hs == R6_HS_DONE) {
            /* Upstream culls sharingd's other parallel racing connections as
             * soon as one handshake is committed, freeing their heap/socket
             * slots before the HTTP phase. */
            preempt_close_all_pending();
            const int status = serve_http(slot);
            slot->last_status = status;
            dual_slot_close(NULL, 0, active_fd,
                            status == 0 ? R6_CLOSE_HTTP_DONE : R6_CLOSE_HTTP_ERROR);
            active_fd = -1;
            active_order = 0;
        } else if (hs != R6_HS_WANT_READ && hs != R6_HS_WANT_WRITE) {
            dual_slot_close(NULL, 0, active_fd, R6_CLOSE_HANDSHAKE_ERROR);
            active_fd = -1;
            active_order = 0;
        } else if (now - handshake_started_us >
                   (uint64_t)TLS_HANDSHAKE_TIMEOUT_MS * 1000) {
            ESP_LOGI(TAG, "AIRDROP-TLS-HS-DEADLINE fd=%d dur_ms=%lu",
                     active_fd, (unsigned long)((now - handshake_started_us) / 1000));
            dual_slot_close(NULL, 0, active_fd, R6_CLOSE_HANDSHAKE_TIMEOUT);
            active_fd = -1;
            active_order = 0;
        }
    }
}
#endif

#if !CONFIG_BRIDGE_AIRDROP_TLS_DUAL_SLOT
static void listener_task(void *argument)
{
    (void)argument;
    const int listener = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    if (listener < 0) {
        ESP_LOGE(TAG, "socket(AF_INET6,SOCK_STREAM) failed");
        vTaskDelete(NULL);
        return;
    }
    const int enabled = 1;
    (void)setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled));
    (void)setsockopt(listener, IPPROTO_IPV6, IPV6_V6ONLY, &enabled, sizeof(enabled));
    const struct sockaddr_in6 address = {
        .sin6_family = AF_INET6,
        .sin6_port = htons(listener_port),
        .sin6_addr = IN6ADDR_ANY_INIT,
    };
    if (bind(listener, (const struct sockaddr *)&address, sizeof(address)) != 0 ||
        listen(listener, 12) != 0) {
        ESP_LOGE(TAG, "listen port=%u failed errno=%d", (unsigned)listener_port, errno);
        close(listener);
        vTaskDelete(NULL);
        return;
    }
    tls_listener_backlog_fd = listener;
    ESP_LOGW(TAG, "AIRDROP-TLS-LISTEN ready port=%u identity=lab-self-signed-invalid "
                  "profile=anonymous-discover-only",
             (unsigned)listener_port);
    ESP_LOGI(TAG, "TLS_CONFIG IN_CONTENT_LEN=%d OUT_CONTENT_LEN=%d "
                  "IN_CONFIG=%d OUT_CONFIG=%d FREERTOS_HZ=%d",
             (int)MBEDTLS_SSL_IN_CONTENT_LEN, (int)MBEDTLS_SSL_OUT_CONTENT_LEN,
             (int)CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN,
             (int)CONFIG_MBEDTLS_SSL_OUT_CONTENT_LEN, (int)CONFIG_FREERTOS_HZ);
    for (unsigned connection = 1; connection <= TLS_MAX_CONNECTIONS; ++connection) {
        struct sockaddr_in6 source = {0};
        socklen_t source_bytes = sizeof(source);
        const int client = accept(listener, (struct sockaddr *)&source, &source_bytes);
        if (client < 0) {
            ESP_LOGW(TAG, "accept failed errno=%d", errno);
            vTaskDelay(pdMS_TO_TICKS(100));
            --connection;
            continue;
        }
        handle_connection(client, &source, connection);
        close(client);
    }
    ESP_LOGW(TAG, "connection budget exhausted");
    close(listener);
    vTaskDelete(NULL);
}
#else
static bool dual_shared_tls_init(void)
{
    if (tls_shared_ready) {
        return true;
    }
#if CONFIG_BRIDGE_AIRDROP_TLS_RACING_ACCEPT
    for (unsigned i = 0; i < TLS_PENDING_MAX; ++i) {
        tls_pending[i].fd = -1;
    }
#endif
    mbedtls_x509_crt_init(&tls_shared_certificate);
    mbedtls_pk_init(&tls_shared_private_key);
    mbedtls_ssl_config_init(&tls_shared_config);
    mbedtls_ssl_cache_init(&tls_shared_session_cache);
    mbedtls_ssl_cache_set_max_entries(&tls_shared_session_cache, 4);
    int status = mbedtls_x509_crt_parse(
        &tls_shared_certificate, s3bridge_lab_cert_pem_start,
        (size_t)(s3bridge_lab_cert_pem_end - s3bridge_lab_cert_pem_start));
    if (status == 0) {
        status = mbedtls_pk_parse_key(
            &tls_shared_private_key, s3bridge_lab_key_pem_start,
            (size_t)(s3bridge_lab_key_pem_end - s3bridge_lab_key_pem_start), NULL, 0);
    }
    if (status == 0) {
        status = mbedtls_ssl_config_defaults(
            &tls_shared_config, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM,
            MBEDTLS_SSL_PRESET_DEFAULT);
    }
    if (status == 0) {
        mbedtls_ssl_conf_authmode(&tls_shared_config, MBEDTLS_SSL_VERIFY_NONE);
#if CONFIG_BRIDGE_AIRDROP_TLS_FORCE_P256
        static const uint16_t lab_p256_only_groups[] = {
            MBEDTLS_SSL_IANA_TLS_GROUP_SECP256R1,
            MBEDTLS_SSL_IANA_TLS_GROUP_NONE,
        };
        mbedtls_ssl_conf_groups(&tls_shared_config, lab_p256_only_groups);
#endif
#if defined(MBEDTLS_SSL_PROTO_TLS1_2)
        mbedtls_ssl_conf_min_tls_version(&tls_shared_config, MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_max_tls_version(&tls_shared_config, MBEDTLS_SSL_VERSION_TLS1_2);
#endif
        status = mbedtls_ssl_conf_own_cert(&tls_shared_config, &tls_shared_certificate,
                                           &tls_shared_private_key);
    }
    if (status == 0) {
        /* ESP32Drop: sharingd's follow-up connections resume from a bounded
         * four-entry server session cache instead of repeating the full
         * certificate flight on every retry. */
        mbedtls_ssl_conf_session_cache(&tls_shared_config, &tls_shared_session_cache,
                                       mbedtls_ssl_cache_get, mbedtls_ssl_cache_set);
    }
#if CONFIG_BRIDGE_AIRDROP_TLS_SINGLE_ACTIVE_PREEMPT
    if (status == 0) {
        /* ESP32Drop allocates ONE mbedTLS SSL context once and reuses its
         * ~34 KiB I/O buffers via mbedtls_ssl_session_reset() for every
         * adopted connection. */
        mbedtls_ssl_context *shared_ssl = &tls_slots[0].tls.ssl;
        mbedtls_net_context *shared_net = &tls_slots[0].tls.net;
        mbedtls_ssl_init(shared_ssl);
        mbedtls_net_init(shared_net);
        shared_net->fd = -1;
        status = mbedtls_ssl_setup(shared_ssl, &tls_shared_config);
    }
#endif
    if (status != 0) {
        ESP_LOGE(TAG, "TLS-SHARED-CONFIG-FAIL status=%d", status);
        return false;
    }
    tls_shared_ready = true;
    ESP_LOGI(TAG, "TLS-SHARED-CONFIG ready=1 session_slots=%u auth=ecdsa-p256 "
                  "session_cache=4",
             (unsigned)R6_TLS_SCHED_SLOTS);
    return true;
}

static bool dual_memory_can_admit(void *context)
{
    (void)context;
    if (r6_tls_sched_active_slots(&tls_scheduler) == 0) {
        return true;
    }
    const size_t free_bytes =
        heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const size_t largest_bytes =
        heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const bool ok = free_bytes >=
                        (size_t)(TLS_DUAL_SLOT_HEAP_RESERVE + TLS_DUAL_UPLOAD_WORKSPACE_RESERVE +
                                 TLS_DUAL_SAFETY_MARGIN) &&
                    largest_bytes >= (size_t)TLS_DUAL_LARGEST_BLOCK_MIN;
    return ok;
}

#if CONFIG_BRIDGE_AIRDROP_TLS_RACING_ACCEPT
static void tls_pending_reap(uint64_t now_us)
{
    for (unsigned i = 0; i < TLS_PENDING_MAX; ++i) {
        if (tls_pending[i].fd < 0) {
            continue;
        }
        unsigned char byte;
        const int peek = recv(tls_pending[i].fd, &byte, 1, MSG_PEEK);
        const bool dead = peek == 0 ||
                          (peek < 0 && errno != EAGAIN && errno != EWOULDBLOCK);
        const bool stale = now_us - tls_pending[i].born_us > TLS_PENDING_STALE_US;
        if (dead || stale) {
            close(tls_pending[i].fd);
            tls_pending[i].fd = -1;
        }
    }
}

static int dual_accept_conn(void *context)
{
    (void)context;
    const uint64_t now_us = (uint64_t)esp_timer_get_time();
    tls_pending_reap(now_us);
    for (;;) {
        struct sockaddr_in6 source = {0};
        socklen_t source_bytes = sizeof(source);
        const int client = accept(tls_dual_listener, (struct sockaddr *)&source, &source_bytes);
        if (client < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                ESP_LOGW(TAG, "TLS-SLOT-ACCEPT-ERR errno=%d", errno);
                return -1;
            }
            break;
        }
        unsigned int slot = TLS_PENDING_MAX;
        for (unsigned i = 0; i < TLS_PENDING_MAX; ++i) {
            if (tls_pending[i].fd < 0) {
                slot = i;
                break;
            }
        }
        if (slot == TLS_PENDING_MAX) {
            unsigned oldest = 0;
            for (unsigned i = 1; i < TLS_PENDING_MAX; ++i) {
                if (tls_pending[i].born_us < tls_pending[oldest].born_us) {
                    oldest = i;
                }
            }
            close(tls_pending[oldest].fd);
            slot = oldest;
        }
        tls_pending[slot].fd = client;
        tls_pending[slot].source = source;
        tls_pending[slot].born_us = (uint64_t)esp_timer_get_time();
    }
    int chosen = -1;
    uint64_t chosen_born = 0;
    for (unsigned i = 0; i < TLS_PENDING_MAX; ++i) {
        if (tls_pending[i].fd < 0) {
            continue;
        }
        unsigned char byte;
        const int peek = recv(tls_pending[i].fd, &byte, 1, MSG_PEEK);
        if (peek > 0 && (chosen < 0 || tls_pending[i].born_us >= chosen_born)) {
            chosen = (int)i;
            chosen_born = tls_pending[i].born_us;
        }
    }
    if (chosen < 0) {
        return 0;   // Keep waiting; silent sockets do not consume a TLS slot.
    }
    const int client = tls_pending[chosen].fd;
    tls_pending_source = tls_pending[chosen].source;
    tls_pending[chosen].fd = -1;
    return client;
}
#else
static int dual_accept_conn(void *context)
{
    (void)context;
    struct sockaddr_in6 source = {0};
    socklen_t source_bytes = sizeof(source);
    const int client = accept(tls_dual_listener, (struct sockaddr *)&source, &source_bytes);
    if (client < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return 0;
        }
        ESP_LOGW(TAG, "TLS-SLOT-ACCEPT-ERR errno=%d", errno);
        return -1;
    }
    tls_pending_source = source;
    return client;
}
#endif

static bool dual_slot_setup(void *context, unsigned slot_index, int conn_id)
{
    (void)context;
    tls_slot_t *slot = &tls_slots[slot_index];
#if CONFIG_BRIDGE_AIRDROP_TLS_SINGLE_ACTIVE_PREEMPT
    /* Keep the one shared SSL context (and its I/O buffers) alive. Only the
     * per-connection bookkeeping in tls_slot_t is cleared. */
    const mbedtls_ssl_context saved_ssl = slot->tls.ssl;
    const mbedtls_net_context saved_net = slot->tls.net;
#endif
    memset(slot, 0, sizeof(*slot));
#if CONFIG_BRIDGE_AIRDROP_TLS_SINGLE_ACTIVE_PREEMPT
    slot->tls.ssl = saved_ssl;
    slot->tls.net = saved_net;
#endif
    slot->slot_index = slot_index;
    slot->connection = ++tls_next_connection;
    slot->fd = conn_id;
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    slot->probe_accept_us = esp_timer_get_time();
#endif
    slot->source_port = (unsigned)ntohs(tls_pending_source.sin6_port);
    (void)inet6_ntoa_r(tls_pending_source.sin6_addr, slot->source, sizeof(slot->source));
    memcpy(slot->source_ipv6, tls_pending_source.sin6_addr.s6_addr,
           sizeof(slot->source_ipv6));
    (void)fcntl(conn_id, F_SETFL, fcntl(conn_id, F_GETFL, 0) | O_NONBLOCK);
    const int no_delay = 1;
    (void)setsockopt(conn_id, IPPROTO_TCP, TCP_NODELAY, &no_delay, sizeof(no_delay));
#if CONFIG_BRIDGE_AIRDROP_TLS_SINGLE_ACTIVE_PREEMPT
    slot->tls.net.fd = conn_id;
    int status = mbedtls_ssl_session_reset(&slot->tls.ssl);
    if (status == 0) {
        mbedtls_ssl_set_bio(&slot->tls.ssl, slot, tls_bio_send, tls_bio_recv, NULL);
    }
#else
    mbedtls_ssl_init(&slot->tls.ssl);
    mbedtls_net_init(&slot->tls.net);
    slot->tls.net.fd = conn_id;
#endif
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
    tls_diag_reset(&slot->diag);
#endif
#if !CONFIG_BRIDGE_AIRDROP_TLS_SINGLE_ACTIVE_PREEMPT
    int status = mbedtls_ssl_setup(&slot->tls.ssl, &tls_shared_config);
    if (status == 0) {
#if defined(MBEDTLS_SSL_VARIABLE_BUFFER_LENGTH)
        (void)mbedtls_ssl_set_mtu(&slot->tls.ssl, 1460);
#endif
        mbedtls_ssl_set_bio(&slot->tls.ssl, slot, tls_bio_send, tls_bio_recv, NULL);
    }
#endif
    slot->last_status = status;
    if (status != 0) {
        ESP_LOGE(TAG, "TLS-SLOT-SETUP-FAIL slot=%u status=%d free=%u largest=%u",
                 slot_index, status,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL |
                                                              MALLOC_CAP_8BIT));
        return false;
    }
    return true;
}

static r6_tls_hs_result_t dual_handshake_step(void *context, unsigned slot_index)
{
    (void)context;
    tls_slot_t *slot = &tls_slots[slot_index];
    const int status = mbedtls_ssl_handshake(&slot->tls.ssl);
    slot->last_status = status;
    if (status == 0) {
        slot->tls_connected = true;
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
        slot->probe_handshake_done_us = esp_timer_get_time();
#endif
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
        slot->diag.handshake_done_us = esp_timer_get_time();
        slot->diag.phase = TLS_DIAG_PHASE_HTTP_WAIT;
#endif
        const mbedtls_x509_crt *peer_cert = mbedtls_ssl_get_peer_cert(&slot->tls.ssl);
        const size_t peer_cert_bytes = peer_cert ? peer_cert->raw.len : 0;
        ESP_LOGI(TAG, "AIRDROP-TLS-CONNECTED slot=%u connection=%u version=%s cipher=%s "
                      "peer_cert_bytes=%u lab_self_signed=1",
                 slot_index, slot->connection, mbedtls_ssl_get_version(&slot->tls.ssl),
                 mbedtls_ssl_get_ciphersuite(&slot->tls.ssl), (unsigned)peer_cert_bytes);
        return R6_HS_DONE;
    }
    if (status == MBEDTLS_ERR_SSL_WANT_READ) {
        return R6_HS_WANT_READ;
    }
    if (status == MBEDTLS_ERR_SSL_WANT_WRITE) {
        return R6_HS_WANT_WRITE;
    }
    return R6_HS_ERROR;
}

static bool dual_http_start(void *context, unsigned slot_index)
{
    (void)context;
    (void)slot_index;
    return true;
}

static r6_tls_http_result_t dual_http_step(void *context, unsigned slot_index)
{
    (void)context;
    tls_slot_t *slot = &tls_slots[slot_index];
    const int status = serve_http(slot);
    slot->last_status = status;
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
    if (status == 0) {
        slot->diag.phase = TLS_DIAG_PHASE_DONE;
    }
#endif
    return status == 0 ? R6_HTTP_DONE : R6_HTTP_ERROR;
}

static const char *dual_close_reason_name(r6_tls_close_reason_t reason)
{
    switch (reason) {
    case R6_CLOSE_HTTP_DONE:
        return "http_done";
    case R6_CLOSE_HTTP_ERROR:
        return "http_error";
    case R6_CLOSE_SETUP_FAILED:
        return "setup_failed";
    case R6_CLOSE_HANDSHAKE_TIMEOUT:
        return "handshake_timeout";
    case R6_CLOSE_HANDSHAKE_ERROR:
        return "handshake_error";
    case R6_CLOSE_READY_TIMEOUT:
        return "ready_timeout";
    case R6_CLOSE_EVICTED_UPLOAD:
        return "evicted_upload";
    case R6_CLOSE_SHUTDOWN:
        return "shutdown";
    default:
        return "unknown";
    }
}

static void dual_slot_close(void *context, unsigned slot_index, int conn_id,
                            r6_tls_close_reason_t reason)
{
    (void)context;
    tls_slot_t *slot = &tls_slots[slot_index];
    int status = slot->last_status;
    bool tls_connected = slot->tls_connected;
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
    bool emit_summary = false;
#endif
    int close_status = 0;

    switch (reason) {
    case R6_CLOSE_HTTP_DONE:
        status = 0;
        tls_connected = true;
        close_status = mbedtls_ssl_close_notify(&slot->tls.ssl);
        ESP_LOGI(TAG, "AIRDROP-TLS-END slot=%u connection=%u http_status=%d notify=%d",
                 slot_index, slot->connection, status, close_status);
        break;
    case R6_CLOSE_HTTP_ERROR:
        if (status == 0) {
            status = -1;
        }
        close_status = mbedtls_ssl_close_notify(&slot->tls.ssl);
        ESP_LOGI(TAG, "AIRDROP-TLS-END slot=%u connection=%u http_status=%d notify=%d",
                 slot_index, slot->connection, status, close_status);
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
        emit_summary = true;
#endif
        break;
    case R6_CLOSE_SETUP_FAILED:
        tls_connected = false;
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
        emit_summary = true;
#endif
        break;
    case R6_CLOSE_HANDSHAKE_TIMEOUT:
        tls_connected = false;
        status = MBEDTLS_ERR_SSL_TIMEOUT;
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
        emit_summary = true;
#endif
        break;
    case R6_CLOSE_HANDSHAKE_ERROR:
        tls_connected = false;
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
        emit_summary = true;
#endif
        break;
    case R6_CLOSE_READY_TIMEOUT:
        status = MBEDTLS_ERR_SSL_TIMEOUT;
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
        emit_summary = true;
#endif
        break;
    case R6_CLOSE_EVICTED_UPLOAD:
        status = TLS_SLOT_STATUS_EVICTED;
        break;
    case R6_CLOSE_SHUTDOWN:
        status = TLS_SLOT_STATUS_SHUTDOWN;
        break;
    default:
        break;
    }

    ESP_LOGW(TAG,
             "AIRDROP-TLS-RESULT slot=%u connection=%u source=%s port=%u tls=%u status=%d "
             "reason=%s",
             slot_index, slot->connection, slot->source, slot->source_port,
             tls_connected ? 1u : 0u, status, dual_close_reason_name(reason));
#if CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY
    if (emit_summary && (!tls_connected || status != 0)) {
        tls_diag_log_failure(slot, status, tls_connected);
    }
#endif
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    tls_probe_log(slot, dual_close_reason_name(reason), status, tls_connected);
#endif
#if !CONFIG_BRIDGE_AIRDROP_TLS_SINGLE_ACTIVE_PREEMPT
    mbedtls_ssl_free(&slot->tls.ssl);
#endif
    slot->tls.net.fd = -1;
    if (conn_id > 0) {
        close(conn_id);
    }
    slot->fd = 0;
}

static void dual_on_event(void *context, unsigned slot_index, int conn_id,
                          r6_tls_event_t event, uint64_t now_us)
{
    (void)context;
    (void)conn_id;
    (void)now_us;
    if (slot_index >= R6_TLS_SCHED_SLOTS) {
        return;
    }
    tls_slot_t *slot = &tls_slots[slot_index];
    if (event == R6_EV_HANDSHAKE_TIMEOUT || event == R6_EV_READY_TIMEOUT) {
        slot->last_status = MBEDTLS_ERR_SSL_TIMEOUT;
    }
}

static const r6_tls_sched_ops_t dual_ops = {
    .ctx = NULL,
    .memory_can_admit = dual_memory_can_admit,
    .accept_conn = dual_accept_conn,
    .slot_setup = dual_slot_setup,
    .slot_close = dual_slot_close,
    .handshake_step = dual_handshake_step,
    .http_start = dual_http_start,
    .http_step = dual_http_step,
    .on_event = dual_on_event,
};

static void listener_task(void *argument)
{
    (void)argument;
    const int listener = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    if (listener < 0) {
        ESP_LOGE(TAG, "socket(AF_INET6,SOCK_STREAM) failed");
        vTaskDelete(NULL);
        return;
    }
    const int enabled = 1;
    (void)setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled));
    (void)setsockopt(listener, IPPROTO_IPV6, IPV6_V6ONLY, &enabled, sizeof(enabled));
    const struct sockaddr_in6 address = {
        .sin6_family = AF_INET6,
        .sin6_port = htons(listener_port),
        .sin6_addr = IN6ADDR_ANY_INIT,
    };
    if (bind(listener, (const struct sockaddr *)&address, sizeof(address)) != 0 ||
        listen(listener, 12) != 0) {
        ESP_LOGE(TAG, "listen port=%u failed errno=%d", (unsigned)listener_port, errno);
        close(listener);
        vTaskDelete(NULL);
        return;
    }
    (void)fcntl(listener, F_SETFL, fcntl(listener, F_GETFL, 0) | O_NONBLOCK);
    tls_listener_backlog_fd = listener;
    if (!dual_shared_tls_init()) {
        close(listener);
        vTaskDelete(NULL);
        return;
    }
    tls_dual_listener = listener;
#if CONFIG_BRIDGE_AIRDROP_TLS_SINGLE_ACTIVE_PREEMPT
    ESP_LOGW(TAG, "AIRDROP-TLS-LISTEN mode=single-active-preempt ready port=%u",
             (unsigned)listener_port);
    single_active_listener_loop(listener);
    return;
#endif
    if (!r6_tls_sched_init(&tls_scheduler, &dual_ops,
                           (uint64_t)TLS_HANDSHAKE_TIMEOUT_MS * 1000,
                           (uint64_t)TLS_REQUEST_TIMEOUT_MS * 1000)) {
        ESP_LOGE(TAG, "TLS-SLOT-SCHED-INIT failed");
        close(listener);
        tls_dual_listener = -1;
        vTaskDelete(NULL);
        return;
    }
    tls_scheduler_ready = true;
    ESP_LOGW(TAG, "AIRDROP-TLS-LISTEN mode=dual-slot ready port=%u identity=lab-self-signed-invalid "
                  "profile=anonymous-lab",
             (unsigned)listener_port);
    ESP_LOGI(TAG, "TLS_CONFIG mode=dual-slot IN_CONTENT_LEN=%d OUT_CONTENT_LEN=%d "
                  "IN_CONFIG=%d OUT_CONFIG=%d FREERTOS_HZ=%d reserve=%u",
             (int)MBEDTLS_SSL_IN_CONTENT_LEN, (int)MBEDTLS_SSL_OUT_CONTENT_LEN,
             (int)CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN,
             (int)CONFIG_MBEDTLS_SSL_OUT_CONTENT_LEN, (int)CONFIG_FREERTOS_HZ,
             (unsigned)(TLS_DUAL_SLOT_HEAP_RESERVE + TLS_DUAL_UPLOAD_WORKSPACE_RESERVE +
                        TLS_DUAL_SAFETY_MARGIN));
    for (;;) {
        const uint64_t now_us = (uint64_t)esp_timer_get_time();
        const size_t changes = r6_tls_sched_poll(&tls_scheduler, now_us);
        if (changes == 0) {
            vTaskDelay(1);
        }
    }
}
#endif

esp_err_t airdrop_tls_listener_start(uint16_t port)
{
    if (port == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (listener_started) {
        return ESP_ERR_INVALID_STATE;
    }
#if CONFIG_SPIRAM
    /* Keep the 16 KiB request buffer and 8 KiB legacy decoded-body buffer
     * outside internal RAM. They are CPU-only buffers, never DMA targets. */
    request_buffer = (uint8_t *)heap_caps_malloc(TLS_REQUEST_BYTES, MALLOC_CAP_SPIRAM);
    decoded_body = (uint8_t *)heap_caps_malloc(TLS_DECODED_BODY_BYTES, MALLOC_CAP_SPIRAM);
    bool control_psram = request_buffer != NULL && decoded_body != NULL;
    if (!control_psram) {
        if (request_buffer == NULL) {
            request_buffer = (uint8_t *)heap_caps_malloc(TLS_REQUEST_BYTES,
                                                          MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        }
        if (decoded_body == NULL) {
            decoded_body = (uint8_t *)heap_caps_malloc(TLS_DECODED_BODY_BYTES,
                                                       MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        }
    }
    if (request_buffer == NULL || decoded_body == NULL) {
        ESP_LOGE(TAG, "TLS-CONTROL-BUFFERS allocation failed request=%p decoded=%p",
                 (void *)request_buffer, (void *)decoded_body);
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "TLS-CONTROL-BUFFERS location=%s request=%u decoded=%u",
             control_psram ? "psram" : "internal-fallback",
             (unsigned)TLS_REQUEST_BYTES, (unsigned)TLS_DECODED_BODY_BYTES);
#endif
    listener_port = port;
    airdrop_receiver_session_table_init(&receiver_sessions);
#if CONFIG_BRIDGE_AIRDROP_TLS_TRACE
    awdl_tls_trace_reset();
#endif
    if (xTaskCreate(listener_task, "airdrop_tls", TLS_TASK_STACK_BYTES, NULL, 6, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    listener_started = true;
    return ESP_OK;
}
