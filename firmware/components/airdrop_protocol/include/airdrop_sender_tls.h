#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "airdrop_sender_session.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"

// ESP32 Sender TLS 1.2 client transport (Everyone-mode lab profile): presents
// no client certificate and does not verify the receiver's self-signed
// certificate, mirroring espDrop/OpenDrop's anonymous lab behaviour. This is
// not Contacts Only / Apple identity authentication.

typedef struct {
    mbedtls_net_context net;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config config;
    bool initialized;
    // One absolute deadline shared by all recv() calls while assembling an
    // HTTP response. A successful send() starts/restarts that window; the
    // session finishes sending a request before it reads the response.
    int64_t response_deadline_us;
    bool response_deadline_active;
    // Optional service cancellation hook observed during handshake, write and
    // response-read loops.
    airdrop_sender_cancel_fn cancelled;
    void *cancel_context;
} airdrop_sender_tls_t;

// Performs the TLS 1.2 handshake on an already-connected socket fd (e.g. the
// lwIP IPv6 socket connected to the receiver's AWDL link-local address/port).
bool airdrop_sender_tls_open(airdrop_sender_tls_t *client, int fd, uint32_t timeout_ms);
// Same handshake with a cooperative cancellation callback. Returns false when
// cancelled or timed out; the caller can inspect its own cancellation flag to
// distinguish the two cases.
bool airdrop_sender_tls_open_cancellable(airdrop_sender_tls_t *client, int fd,
                                         uint32_t timeout_ms,
                                         airdrop_sender_cancel_fn cancelled,
                                         void *cancel_context);

void airdrop_sender_tls_close(airdrop_sender_tls_t *client);

// Transport callbacks suitable for airdrop_sender_session_*().
airdrop_sender_transport_t airdrop_sender_tls_transport(airdrop_sender_tls_t *client);

// Convenience: runs Ask -> Upload over the open TLS client.
bool airdrop_sender_tls_run_session(airdrop_sender_tls_t *client, const airdrop_sender_job_t *job,
                                    airdrop_sender_result_t *result);
