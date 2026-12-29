#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

typedef esp_err_t (*bridge_http_ap_clients_fn)(unsigned *clients);

#define BRIDGE_HTTP_AIRDROP_PATH "/airdrop-download"
#define BRIDGE_HTTP_AIRDROP_STATUS_PATH "/api/airdrop"
#define BRIDGE_HTTP_AIRDROP_LIVE_PATH "/airdrop-live"
#define BRIDGE_HTTP_AIRDROP_LIVE_STATUS_PATH "/api/airdrop-live"
#define BRIDGE_HTTP_AIRDROP_LIVE_DECLINE_PATH "/api/airdrop-live/decline"
#define BRIDGE_HTTP_FILE_NAME_BYTES 64
#define BRIDGE_HTTP_SHA256_BYTES 32

typedef struct {
    char name[BRIDGE_HTTP_FILE_NAME_BYTES];
    uint32_t size;
    uint8_t sha256[BRIDGE_HTTP_SHA256_BYTES];
} bridge_http_airdrop_info_t;

typedef bool (*bridge_http_send_chunk_fn)(void *context, const uint8_t *data,
                                         size_t length);
typedef bool (*bridge_http_airdrop_info_fn)(void *context,
                                            bridge_http_airdrop_info_t *info);
typedef bool (*bridge_http_airdrop_send_fn)(void *context,
                                            bridge_http_send_chunk_fn send,
                                            void *send_context);

// Optional bounded download provider. get_info() reports the file currently
// eligible for download; send() must stream exactly that file's bytes and only
// return true once the whole file has been emitted and verified.
typedef struct {
    void *context;
    bridge_http_airdrop_info_fn get_info;
    bridge_http_airdrop_send_fn send;
} bridge_http_airdrop_provider_t;

// Optional live (no-storage) relay provider used by GET /airdrop-live.
// open() attaches the single consumer for file_id (0 = earliest awaiting file,
// used by legacy single-file requests) and returns that file's metadata.
// send() forwards bounded chunks until that file completes. close() detaches;
// completed=false must cancel the current file's in-flight producer.
// status_json() produces the bounded /api/airdrop-live status payload,
// including per-file entries for multi-file archives.
typedef bool (*bridge_http_airdrop_live_open_fn)(
    void *context, int socket_fd, uint32_t file_id, bridge_http_airdrop_info_t *info);
typedef bool (*bridge_http_airdrop_live_send_fn)(
    void *context, bridge_http_send_chunk_fn send, void *send_context);
typedef void (*bridge_http_airdrop_live_close_fn)(void *context, bool completed);
typedef bool (*bridge_http_airdrop_live_status_fn)(
    void *context, char *output, size_t capacity);
typedef bool (*bridge_http_airdrop_live_decline_fn)(void *context);

typedef struct {
    void *context;
    bridge_http_airdrop_live_open_fn open;
    bridge_http_airdrop_live_send_fn send;
    bridge_http_airdrop_live_close_fn close;
    bridge_http_airdrop_live_status_fn status_json;
    bridge_http_airdrop_live_decline_fn decline;
} bridge_http_airdrop_live_provider_t;

/* Pass NULL when serving over USB. */
esp_err_t bridge_http_server_start(bridge_http_ap_clients_fn ap_clients);

// Same server, plus GET /api/airdrop and GET /airdrop-download backed by the
// supplied provider. Without a provider both routes report "unavailable".
esp_err_t bridge_http_server_start_with_airdrop(
    bridge_http_ap_clients_fn ap_clients,
    const bridge_http_airdrop_provider_t *airdrop);

// Same server with optional stored-file and live-relay providers. Either
// provider may be NULL. The live provider enables /airdrop-live and
// /api/airdrop-live; the stored provider keeps the legacy /airdrop-download.
esp_err_t bridge_http_server_start_with_providers(
    bridge_http_ap_clients_fn ap_clients,
    const bridge_http_airdrop_provider_t *airdrop,
    const bridge_http_airdrop_live_provider_t *live);
