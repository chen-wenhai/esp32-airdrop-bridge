/* Product-direction /Upload path: TLS plaintext -> HTTP chunked decoder ->
 * incremental dvzip/tinfl -> incremental ODC CPIO -> fixed-size relay.
 * No encoded body-sized buffer and no raw storage writes are used. Included
 * inside airdrop_tls.c while CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_FORWARD=y. */

typedef struct {
    uint64_t bytes;
    bool forward_failed;
    airdrop_upload_result_t forward_result;
    airdrop_receiver_session_t *session;
} forward_upload_emit_t;

#if CONFIG_BRIDGE_AIRDROP_UPLOAD_BODY_DIAGNOSTICS
// Error-path-only bounded dump of the exact decoded HTTP body slice that made
// the streaming dvzip/CPIO decoder fail. This is compiled only for diagnostic
// builds; normal product builds emit no hex body data.
static void forward_log_failed_input(const uint8_t *data, size_t length)
{
    if (data == NULL || length == 0) {
        return;
    }
    static const char digits[] = "0123456789abcdef";
    const size_t preview = length < 2048U ? length : 2048U;
    ESP_LOGW(TAG, "AIRDROP-FORWARD-FEED-INPUT-BEGIN bytes=%u total=%u",
             (unsigned)preview, (unsigned)length);
    for (size_t offset = 0; offset < preview; offset += 128U) {
        const size_t chunk = preview - offset < 128U ? preview - offset : 128U;
        char hex[257];
        for (size_t i = 0; i < chunk; ++i) {
            hex[i * 2] = digits[data[offset + i] >> 4];
            hex[i * 2 + 1] = digits[data[offset + i] & 0x0f];
        }
        hex[chunk * 2] = '\0';
        ESP_LOGW(TAG, "AIRDROP-FORWARD-FEED-INPUT offset=%u bytes=%u hex=%s",
                 (unsigned)offset, (unsigned)chunk, hex);
    }
    ESP_LOGW(TAG, "AIRDROP-FORWARD-FEED-INPUT-END");
}
#endif

static bool forward_upload_emit(void *context, const uint8_t *data, size_t length)
{
    forward_upload_emit_t *emit = (forward_upload_emit_t *)context;
    emit->bytes += length;
    const airdrop_upload_result_t result = airdrop_forward_upload_feed(data, length);
    if (result != AIRDROP_UPLOAD_OK) {
#if CONFIG_BRIDGE_AIRDROP_UPLOAD_BODY_DIAGNOSTICS
        if (!emit->forward_failed) {
            forward_log_failed_input(data, length);
        }
#endif
        emit->forward_failed = true;
        emit->forward_result = result;
        ESP_LOGW(TAG, "AIRDROP-FORWARD-FEED-FAIL result=%s bytes=%llu",
                 airdrop_upload_result_name(result),
                 (unsigned long long)emit->bytes);
        return false;
    }
    if (emit->session != NULL) {
        (void)airdrop_receiver_session_add_received(emit->session, length,
                                                    (uint64_t)esp_timer_get_time());
    }
    return true;
}

static int serve_upload_forward_fail(tls_slot_t *slot, const char *reason,
                                     int code, const char *phrase, int *status)
{
    airdrop_forward_upload_abort();
    ESP_LOGW(TAG, "AIRDROP-UPLOAD-FORWARD-FAIL reason=%s", reason);
    (void)send_upload_status(slot, code, phrase, status);
    return -2;
}

static int serve_upload_forward(tls_slot_t *slot, size_t header_bytes,
                                size_t received, bool chunked, size_t content_length,
                                airdrop_receiver_session_t *session)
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
    if (!starts_with_case((const uint8_t *)content_type, strlen(content_type),
                          "application/x-dvzip")) {
        ESP_LOGW(TAG, "AIRDROP-UPLOAD-UNSUPPORTED content_type=\"%s\"", content_type);
        (void)send_upload_status(slot, 406, "Not Acceptable", &status);
        return -2;
    }
#if CONFIG_BRIDGE_AIRDROP_SENDER && CONFIG_USB_NCM_AIRDROP_RECEIVER
    // The iPhone may open /Upload on its own. Do not let it race a browser
    // Sender for the half-duplex radio; the page only opens the confirmation
    // prompt while no send is active, so a busy device must reject early.
    if (airdrop_sender_service_busy()) {
        ESP_LOGW(TAG, "AIRDROP-UPLOAD-SENDER-BUSY");
        (void)send_upload_status(slot, 503, "Service Unavailable", &status);
        return -1;
    }
#endif
#if CONFIG_BRIDGE_AIRDROP_TLS_DUAL_SLOT
    if (tls_scheduler_ready &&
        !r6_tls_sched_begin_upload(&tls_scheduler, slot->slot_index,
                                   (uint64_t)esp_timer_get_time())) {
        ESP_LOGW(TAG, "AIRDROP-UPLOAD-SLOT-RESERVE-FAIL slot=%u", slot->slot_index);
        (void)send_upload_status(slot, 503, "Service Unavailable", &status);
        return -1;
    }
#endif
#if CONFIG_BRIDGE_AIRDROP_SENDER && CONFIG_USB_NCM_AIRDROP_RECEIVER
    // Re-check and claim the relay atomically with respect to Sender start;
    // the fast check above only avoids reserving the upload slot unnecessarily.
    const airdrop_forward_result_t begin = airdrop_sender_service_receive_begin();
#else
    const airdrop_forward_result_t begin = airdrop_forward_upload_begin();
#endif
    if (begin != AIRDROP_FORWARD_OK) {
        ESP_LOGW(TAG, "AIRDROP-UPLOAD-FORWARD-BEGIN-FAIL result=%d", (int)begin);
        (void)send_upload_status(slot, begin == AIRDROP_FORWARD_BUSY ? 503 : 500,
                                 begin == AIRDROP_FORWARD_BUSY ? "Service Unavailable"
                                                               : "Internal Server Error",
                                 &status);
        return -1;
    }
    if (value_equals_case_insensitive(expect, "100-continue")) {
        static const uint8_t continue_response[] = "HTTP/1.1 100 Continue\r\n\r\n";
        if (!tls_write_all(slot, continue_response, sizeof(continue_response) - 1,
                           esp_timer_get_time() + (int64_t)TLS_RESPONSE_TIMEOUT_MS * 1000,
                           &status)) {
            airdrop_forward_upload_abort();
            return status;
        }
        ESP_LOGI(TAG, "AIRDROP-UPLOAD-CONTINUE sent=1 mode=forward");
    }

    forward_upload_emit_t emit = {0};
    emit.session = session;
    airdrop_chunk_stream_t chunk_state;
    airdrop_chunk_stream_init(&chunk_state);
    size_t body_bytes = 0;
    size_t wire_bytes = received > header_bytes ? received - header_bytes : 0;
    const size_t initial_wire = wire_bytes;
    const uint8_t *initial = request_buffer + header_bytes;
    bool complete = false;
    if (chunked) {
        if (initial_wire != 0 &&
            !airdrop_chunk_stream_feed(&chunk_state, initial, initial_wire,
                                       forward_upload_emit, &emit)) {
            const bool forward_failed = emit.forward_failed;
            ESP_LOGW(TAG, "AIRDROP-UPLOAD-CHUNK-FAIL reason=%s forward=%u",
                     forward_failed ? "forward_feed" : "chunk_format",
                     forward_failed ? 1u : 0u);
            return serve_upload_forward_fail(
                slot, forward_failed ? "initial_forward_feed" : "initial_chunk_format",
                forward_failed ? 500 : 400,
                forward_failed ? "Internal Server Error" : "Bad Request", &status);
        }
        complete = airdrop_chunk_stream_done(&chunk_state);
    } else {
        const size_t take = initial_wire < content_length ? initial_wire : content_length;
        if (take != 0 &&
            !forward_upload_emit(&emit, initial, take)) {
            return serve_upload_forward_fail(slot, "initial_forward_feed", 500,
                                              "Internal Server Error", &status);
        }
        body_bytes = take;
        complete = body_bytes == content_length;
    }
    if (!complete && airdrop_forward_upload_semantic_complete()) {
        ESP_LOGI(TAG, "AIRDROP-UPLOAD-ARCHIVE-COMPLETE wire=%u decoded=%llu "
                      "missing_chunk_terminator=1",
                 (unsigned)wire_bytes, (unsigned long long)emit.bytes);
        complete = true;
    }

    uint8_t rx[2048];
    const int64_t deadline_us = esp_timer_get_time() +
                                (int64_t)TLS_UPLOAD_TIMEOUT_MS * 1000;
    while (!complete && esp_timer_get_time() < deadline_us) {
        status = mbedtls_ssl_read(&slot->tls.ssl, rx, sizeof(rx));
        if (status > 0) {
            wire_bytes += (size_t)status;
            if (chunked) {
                if (!airdrop_chunk_stream_feed(&chunk_state, rx, (size_t)status,
                                               forward_upload_emit, &emit)) {
                    const bool forward_failed = emit.forward_failed;
                    ESP_LOGW(TAG, "AIRDROP-UPLOAD-CHUNK-FAIL reason=%s forward=%u "
                                  "wire=%u body=%llu",
                             forward_failed ? "forward_feed" : "chunk_format",
                             forward_failed ? 1u : 0u, (unsigned)wire_bytes,
                             (unsigned long long)emit.bytes);
                    return serve_upload_forward_fail(
                        slot, forward_failed ? "forward_feed" : "chunk_format",
                        forward_failed ? 500 : 400,
                        forward_failed ? "Internal Server Error" : "Bad Request", &status);
                }
                complete = airdrop_chunk_stream_done(&chunk_state);
            } else {
                size_t take = (size_t)status;
                if (body_bytes + take > content_length) {
                    take = content_length - body_bytes;
                }
                if (take != 0) {
                    if (!forward_upload_emit(&emit, rx, take)) {
                        return serve_upload_forward_fail(slot, "forward_feed", 500,
                                                          "Internal Server Error", &status);
                    }
                }
                body_bytes += take;
                complete = body_bytes == content_length;
            }
            if (!complete && airdrop_forward_upload_semantic_complete()) {
                ESP_LOGI(TAG, "AIRDROP-UPLOAD-ARCHIVE-COMPLETE wire=%u decoded=%llu "
                              "missing_chunk_terminator=1",
                         (unsigned)wire_bytes, (unsigned long long)emit.bytes);
                complete = true;
            }
        } else if (status == MBEDTLS_ERR_SSL_WANT_READ ||
                   status == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (airdrop_forward_upload_cancelled()) {
                ESP_LOGW(TAG, "AIRDROP-UPLOAD-CANCELLED reason=consumer_disconnect "
                              "wire=%u body=%llu",
                         (unsigned)wire_bytes, (unsigned long long)emit.bytes);
                return serve_upload_forward_fail(slot, "consumer_cancelled", 410,
                                                 "Gone", &status);
            }
            tls_slot_yield(slot);
        } else {
            ESP_LOGW(TAG, "AIRDROP-UPLOAD-READ-ERR status=%d wire=%u body=%llu mode=forward",
                     status, (unsigned)wire_bytes, (unsigned long long)emit.bytes);
            airdrop_forward_upload_abort();
            return status;
        }
    }
    if (!complete) {
        ESP_LOGW(TAG, "AIRDROP-UPLOAD-TIMEOUT wire=%u body=%llu mode=forward",
                 (unsigned)wire_bytes, (unsigned long long)emit.bytes);
        return serve_upload_forward_fail(slot, "read_timeout", 408, "Request Timeout",
                                         &status);
    }
    ESP_LOGI(TAG, "AIRDROP-UPLOAD-BODY-COMPLETE chunked=%u wire=%u decoded=%llu",
             chunked ? 1u : 0u, (unsigned)wire_bytes, (unsigned long long)emit.bytes);
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    if (slot->probe_request_done_us == 0) {
        slot->probe_request_done_us = esp_timer_get_time();
    }
#endif
    const uint64_t body_decoded = chunked ? emit.bytes : (uint64_t)body_bytes;
    ESP_LOGI(TAG, "AIRDROP-UPLOAD-BODY content_type=\"%s\" chunked=%u wire=%u body=%llu "
                  "mode=forward",
             content_type, chunked ? 1u : 0u, (unsigned)wire_bytes,
             (unsigned long long)body_decoded);
    const airdrop_upload_result_t seal = airdrop_forward_upload_seal();
    if (seal != AIRDROP_UPLOAD_OK) {
        ESP_LOGW(TAG, "AIRDROP-UPLOAD-FORWARD-SEAL-FAIL result=%s",
                 airdrop_upload_result_name(seal));
        return serve_upload_forward_fail(slot, "stream_incomplete", 400, "Bad Request",
                                         &status);
    }
    if (!airdrop_forward_upload_complete()) {
        return serve_upload_forward_fail(slot, "relay_complete_failed", 500,
                                         "Internal Server Error", &status);
    }
    if (!send_upload_status(slot, 200, "OK", &status)) {
        airdrop_forward_upload_abort();
        return status;
    }
    ESP_LOGI(TAG, "AIRDROP-UPLOAD-FORWARD-OK mode=forward decoded_bytes=%llu",
             (unsigned long long)body_decoded);
    return 0;
}
