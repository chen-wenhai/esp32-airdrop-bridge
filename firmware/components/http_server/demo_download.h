#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DEMO_DOWNLOAD_URI "/demo-download"
#define DEMO_DOWNLOAD_FILENAME "s3-bridge-demo.bin"

typedef bool (*demo_download_sink_t)(void *context, const uint8_t *data, size_t length);

// The sink consumes one chunk before returning. False aborts the transfer.
bool demo_download_send(demo_download_sink_t sink, void *context);
