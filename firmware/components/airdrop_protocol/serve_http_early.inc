/* ESP32Drop-compatible HTTP front end, included inside airdrop_tls.c.
 *
 * Mechanism source: s-iwaki-d/ESP32Drop @ 92bdc1221924ca522f3ccbebbd9353612ce5b2d7
 * (0BSD), src/airdrop/core/ad_serve.h and src/airdrop/port/ad_port_esp32.cpp.
 * Rewritten for our lwIP/mbedTLS/raw-storage stack; no PSRAM is required. */

/* Readable in the HTTP /Ask drain: a pending accept means sharingd has read
 * our 200 and opened /Upload on a fresh connection (ESP32Drop sv_peer_waiting). */
static bool tls_listener_backlog_ready(void)
{
    if (tls_listener_backlog_fd < 0) {
        return false;
    }
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(tls_listener_backlog_fd, &rf);
    struct timeval tv = {0, 0};
    const int ready = select(tls_listener_backlog_fd + 1, &rf, NULL, NULL, &tv);
    return ready > 0 && FD_ISSET(tls_listener_backlog_fd, &rf);
}

/* ESP32Drop ad_serve.h /Discover: answer first, then make a brief best-effort
 * drain so the close is graceful (RST can discard our queued 200). */
static uint32_t tls_discover_drain_after_response(tls_slot_t *slot, size_t already_read)
{
    uint32_t binned = already_read > UINT32_MAX ? UINT32_MAX : (uint32_t)already_read;
    const int64_t deadline_us = esp_timer_get_time() + 400000;
    while (esp_timer_get_time() < deadline_us) {
        const int r = mbedtls_ssl_read(&slot->tls.ssl, request_buffer, TLS_REQUEST_BYTES);
        if (r > 0) {
            const uint32_t n = (uint32_t)r;
            binned = UINT32_MAX - binned < n ? UINT32_MAX : binned + n;
            continue;
        }
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) {
            vTaskDelay(1);
            continue;
        }
        break;
    }
    return binned;
}

/* ESP32Drop ad_serve.h /Ask: never parse or wait for the ~129 KiB request
 * body. Answer 200 immediately, then discard body bytes until sharingd opens
 * the /Upload connection (listener backlog readable), EOF, or the 30 s cap.
 * sharingd hands the whole /Ask to one send() and only reads our 200 once the
 * send has drained; closing early with unread bytes can also turn the close
 * into a RST that destroys a 200 still queued for the next ch6 window. */
static void tls_ask_drain_until_upload(tls_slot_t *slot, size_t already_read)
{
    uint32_t binned = already_read > UINT32_MAX ? UINT32_MAX : (uint32_t)already_read;
    const int64_t started_us = esp_timer_get_time();
    const char *why = "cap";
    for (;;) {
        if (tls_listener_backlog_ready()) {
            why = "peer";
            break;
        }
        const int64_t now_us = esp_timer_get_time();
        if (now_us - started_us >= 30000000LL) {
            why = "cap";
            break;
        }
        const int r = mbedtls_ssl_read(&slot->tls.ssl, request_buffer, TLS_REQUEST_BYTES);
        if (r > 0) {
            const uint32_t n = (uint32_t)r;
            binned = UINT32_MAX - binned < n ? UINT32_MAX : binned + n;
            continue;
        }
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) {
            vTaskDelay(1);
            continue;
        }
        why = "eof";
        break;
    }
    ESP_LOGI(TAG, "AIRDROP-HTTP-ASK-DRAIN binned=%lu why=%s ms=%lld",
             (unsigned long)binned, why, (long long)((esp_timer_get_time() - started_us) / 1000));
}

static int serve_http(tls_slot_t *slot)
{
    /*
     * ESP32Drop ad_serve.h: /Discover and /Ask are answered as soon as their
     * HTTP headers are complete. Their request bodies do not influence the
     * response, and waiting for a body over this ~1 s RTT link cost a measured
     * 10,005 ms; by then sharingd had abandoned the connection. Only /Upload
     * still streams/parses its body.
     */
    const int64_t deadline_us = esp_timer_get_time() + (int64_t)TLS_REQUEST_TIMEOUT_MS * 1000;
    size_t received = 0;
    size_t header_bytes = 0;
    int status = 0;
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
            header_bytes = find_header_end(request_buffer, received);
            if (header_bytes > TLS_HEADER_LIMIT_BYTES) {
                return -1;
            }
            if (header_bytes != 0) {
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
                if (slot->probe_http_headers_us == 0) {
                    slot->probe_http_headers_us = esp_timer_get_time();
                }
#endif
                break;
            }
            if (received > TLS_HEADER_LIMIT_BYTES) {
                return -1;
            }
        } else if (status == MBEDTLS_ERR_SSL_WANT_READ || status == MBEDTLS_ERR_SSL_WANT_WRITE) {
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
                              "header=%u chunked=0 prefix_hex=%s",
                         status, (unsigned)received, (unsigned)header_bytes, preview_hex);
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
                ESP_LOGW(TAG, "AIRDROP-HTTP-PROBE-ERR status=%d received=%u header=%u "
                              "text=\"%s\"",
                         status, (unsigned)received, (unsigned)header_bytes, probe_text);
            }
#endif
            return status;
        }
    }
    if (header_bytes == 0) {
        return MBEDTLS_ERR_SSL_TIMEOUT;
    }

    const airdrop_http_route_t route =
        airdrop_http_classify_request(request_buffer, received, header_bytes);
    const bool discover = route == AIRDROP_HTTP_ROUTE_DISCOVER;
    const bool ask = route == AIRDROP_HTTP_ROUTE_ASK;
    const bool upload = route == AIRDROP_HTTP_ROUTE_UPLOAD;
#if CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE
    slot->probe_route = upload ? TLS_PROBE_ROUTE_UPLOAD
                               : (discover ? TLS_PROBE_ROUTE_DISCOVER
                                           : (ask ? TLS_PROBE_ROUTE_ASK : TLS_PROBE_ROUTE_OTHER));
    if (slot->probe_request_done_us == 0) {
        slot->probe_request_done_us = esp_timer_get_time();
    }
#endif
    size_t body_bytes = 0;
    if (!parse_content_length(request_buffer, header_bytes, &body_bytes)) {
        return -1;
    }
    const bool chunked = airdrop_has_chunked_transfer_encoding(request_buffer, header_bytes);

    if (upload) {
        char upload_transfer_id[AIRDROP_RECEIVER_SESSION_TRANSFER_ID_BYTES] = "";
        const char *transfer_id = NULL;
        if (header_value(request_buffer, header_bytes, "TransferID", upload_transfer_id,
                         sizeof(upload_transfer_id)) &&
            upload_transfer_id[0] != '\0') {
            transfer_id = upload_transfer_id;
        }
        airdrop_receiver_session_t *upload_session = NULL;
        const airdrop_receiver_session_result_t session_result =
            airdrop_receiver_session_upload_begin(
                &receiver_sessions, slot->source_ipv6, (uint64_t)esp_timer_get_time(),
                transfer_id, &upload_session);
        if (session_result != AIRDROP_RECEIVER_SESSION_OK) {
            ESP_LOGW(TAG, "AIRDROP-RECEIVER-SESSION upload-reject result=%s peer=%s",
                     airdrop_receiver_session_result_name(session_result), slot->source);
            const bool busy = session_result == AIRDROP_RECEIVER_SESSION_ERR_BUSY;
            int reject_status = 0;
            (void)send_upload_status(slot, busy ? 503 : 409,
                                     busy ? "Service Unavailable" : "Conflict",
                                     &reject_status);
            return -2;
        }
        ESP_LOGI(TAG, "AIRDROP-RECEIVER-SESSION event=upload-begin gen=%u state=%s peer=%s",
                 (unsigned)upload_session->generation,
                 airdrop_receiver_session_state_name(upload_session->state), slot->source);
        int upload_status;
#if CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_FORWARD
        upload_status = serve_upload_forward(slot, header_bytes, received, chunked, body_bytes,
                                              upload_session);
#else
        /* Unchanged verified path: streaming /Upload -> raw flash storage. */
        upload_status = serve_upload(slot, header_bytes, received, chunked, body_bytes);
#endif
        const uint64_t end_us = (uint64_t)esp_timer_get_time();
        const airdrop_receiver_session_result_t finish_result =
            upload_status == 0 ? airdrop_receiver_session_complete(upload_session, end_us)
                               : airdrop_receiver_session_abort(upload_session, end_us);
        ESP_LOGI(TAG,
                 "AIRDROP-RECEIVER-SESSION event=%s result=%s gen=%u state=%s received=%llu "
                 "peer=%s",
                 upload_status == 0 ? "complete" : "abort",
                 airdrop_receiver_session_result_name(finish_result),
                 (unsigned)upload_session->generation,
                 airdrop_receiver_session_state_name(upload_session->state),
                 (unsigned long long)upload_session->received_bytes, slot->source);
        return upload_status;
    }
    if (!discover && !ask) {
        static const uint8_t not_found[] =
            "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        const int64_t response_deadline = esp_timer_get_time() +
                                          (int64_t)TLS_RESPONSE_TIMEOUT_MS * 1000;
        (void)tls_write_all(slot, not_found, sizeof(not_found) - 1, response_deadline, &status);
        log_request_summary(request_buffer, received, header_bytes, 0, chunked);
        return -2;
    }
    airdrop_receiver_session_t *ask_session = NULL;
    if (ask) {
        char ask_transfer_id[AIRDROP_RECEIVER_SESSION_TRANSFER_ID_BYTES] = "";
        const char *transfer_id = NULL;
        if (header_value(request_buffer, header_bytes, "TransferID", ask_transfer_id,
                         sizeof(ask_transfer_id)) &&
            ask_transfer_id[0] != '\0') {
            transfer_id = ask_transfer_id;
        }
        const airdrop_receiver_session_result_t session_result =
            airdrop_receiver_session_ask_begin(&receiver_sessions, slot->source_ipv6,
                                               (uint64_t)esp_timer_get_time(), transfer_id,
                                               &ask_session);
        if (session_result != AIRDROP_RECEIVER_SESSION_OK) {
            ESP_LOGW(TAG, "AIRDROP-RECEIVER-SESSION ask-reject result=%s peer=%s",
                     airdrop_receiver_session_result_name(session_result), slot->source);
            const bool busy = session_result == AIRDROP_RECEIVER_SESSION_ERR_BUSY;
            int reject_status = 0;
            (void)send_upload_status(slot, busy ? 503 : 409,
                                     busy ? "Service Unavailable" : "Conflict",
                                     &reject_status);
            return -2;
        }
        ESP_LOGI(TAG, "AIRDROP-RECEIVER-SESSION event=ask result=ok gen=%u state=%s peer=%s",
                 (unsigned)ask_session->generation,
                 airdrop_receiver_session_state_name(ask_session->state), slot->source);
    }
    /* Contract shared with the host test: these routes never wait for a body. */
    (void)airdrop_http_responds_before_body(route);

    const size_t leftover_bytes = received > header_bytes ? received - header_bytes : 0;
    const int64_t response_deadline = esp_timer_get_time() +
                                      (int64_t)TLS_RESPONSE_TIMEOUT_MS * 1000;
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
        if (ask && ask_session != NULL) {
            const uint64_t now_us = (uint64_t)esp_timer_get_time();
            const airdrop_receiver_session_result_t abort_result =
                airdrop_receiver_session_abort(ask_session, now_us);
            ESP_LOGI(TAG,
                     "AIRDROP-RECEIVER-SESSION event=ask-response-fail result=%s gen=%u state=%s "
                     "peer=%s",
                     airdrop_receiver_session_result_name(abort_result),
                     (unsigned)ask_session->generation,
                     airdrop_receiver_session_state_name(ask_session->state), slot->source);
        }
        return status;
    }
    ESP_LOGI(TAG, "AIRDROP-HTTP-200 route=%s content_type=%s body=%u early=1 "
                  "headers=%u wire=%u leftover=%u chunked=%u",
             ask ? "/Ask" : "/Discover", content_type, (unsigned)response_body_bytes,
             (unsigned)header_bytes, (unsigned)received, (unsigned)leftover_bytes,
             chunked ? 1u : 0u);
    log_request_summary(request_buffer, received, header_bytes, 0, chunked);
    if (ask && ask_session != NULL) {
        const uint64_t now_us = (uint64_t)esp_timer_get_time();
        const airdrop_receiver_session_result_t ack_result =
            airdrop_receiver_session_ask_acknowledged(ask_session, now_us);
        ESP_LOGI(TAG, "AIRDROP-RECEIVER-SESSION event=ask-ack result=%s gen=%u state=%s peer=%s",
                 airdrop_receiver_session_result_name(ack_result),
                 (unsigned)ask_session->generation,
                 airdrop_receiver_session_state_name(ask_session->state), slot->source);
    }
    if (ask) {
        tls_ask_drain_until_upload(slot, leftover_bytes);
    } else {
        const uint32_t binned = tls_discover_drain_after_response(slot, leftover_bytes);
        ESP_LOGI(TAG, "AIRDROP-HTTP-DISCOVER-DRAIN binned=%lu", (unsigned long)binned);
    }
    return 0;
}
