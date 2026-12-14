#include "demo_download.h"

#include "stream_manager.h"

enum {
    DEMO_SIZE = 64 * 1024,
    DEMO_CHUNK_SIZE = 256,
};

bool demo_download_send(demo_download_sink_t sink, void *context)
{
    uint8_t ring[DEMO_CHUNK_SIZE];
    uint8_t chunk[DEMO_CHUNK_SIZE];
    stream_manager_t stream;

    if (stream_manager_init(&stream, ring, sizeof(ring)) != STREAM_OK ||
        stream_manager_begin(&stream, DEMO_SIZE) != STREAM_OK) {
        return false;
    }

    for (size_t offset = 0; offset < DEMO_SIZE;) {
        size_t length = DEMO_SIZE - offset;
        if (length > sizeof(chunk)) {
            length = sizeof(chunk);
        }
        for (size_t index = 0; index < length; ++index) {
            size_t position = offset + index;
            chunk[index] = (uint8_t)(position ^ (position >> 8));
        }

        size_t written;
        size_t read;
        if (stream_manager_write(&stream, chunk, length, &written) != STREAM_OK ||
            written != length ||
            stream_manager_read(&stream, chunk, sizeof(chunk), &read) != STREAM_OK ||
            read != written ||
            !sink(context, chunk, read)) {
            stream_manager_abort(&stream);
            return false;
        }
        offset += read;
    }

    return stream_manager_finish(&stream) == STREAM_OK;
}
