#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    AIRDROP_CHUNK_INVALID = -1,
    AIRDROP_CHUNK_INCOMPLETE = 0,
    AIRDROP_CHUNK_COMPLETE = 1,
} airdrop_chunk_result_t;

typedef enum {
    AIRDROP_HTTP_ROUTE_OTHER = 0,
    AIRDROP_HTTP_ROUTE_DISCOVER,
    AIRDROP_HTTP_ROUTE_ASK,
    AIRDROP_HTTP_ROUTE_UPLOAD,
} airdrop_http_route_t;

// Classifies a request once its complete HTTP header block is available.
// Mirrors ESP32Drop ad_serve.h's request-line dispatch for the three AirDrop
// POST routes. /Discover and /Ask are answered from headers alone; /Upload
// still streams and decodes its body.
airdrop_http_route_t airdrop_http_classify_request(const uint8_t *request, size_t length,
                                                    size_t header_bytes);

// True for the routes ESP32Drop answers immediately after headers: the
// response does not depend on the request body, which is drained afterwards.
bool airdrop_http_responds_before_body(airdrop_http_route_t route);

// Returns true when the HTTP headers contain a Transfer-Encoding line whose
// comma-separated value list includes the case-insensitive token "chunked".
bool airdrop_has_chunked_transfer_encoding(const uint8_t *headers, size_t header_bytes);

// Decodes an HTTP/1.1 chunked request body into output. The caller may pass a
// growing prefix of the wire bytes on every call. COMPLETE is returned only
// after the terminating zero-length chunk (and optional trailers) is present.
// INVALID is returned for malformed input, an overflowing chunk size, or a
// decoded body larger than output_capacity. decoded_length is written only on
// COMPLETE; output may contain partial decoded bytes after INCOMPLETE or INVALID.
airdrop_chunk_result_t airdrop_chunked_decode(const uint8_t *wire, size_t wire_length,
                                               uint8_t *output, size_t output_capacity,
                                               size_t *decoded_length);
