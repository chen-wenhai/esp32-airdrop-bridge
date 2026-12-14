#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <string.h>

#include "stream_manager.h"

static void test_backpressure_and_drain(void)
{
    stream_manager_t stream;
    uint8_t buffer[5];
    uint8_t output[9];
    const uint8_t data[] = "abcdefghi";
    size_t count;

    assert(stream_manager_init(&stream, buffer, sizeof(buffer)) == STREAM_OK);
    assert(stream_manager_read(&stream, output, sizeof(output), &count) == STREAM_INVALID_STATE);
    assert(stream_manager_begin(&stream, sizeof(output)) == STREAM_OK);
    assert(stream_manager_begin(&stream, 1) == STREAM_INVALID_STATE);
    assert(stream_manager_read(&stream, output, sizeof(output), &count) == STREAM_WOULD_BLOCK);
    assert(count == 0);
    assert(stream_manager_write(&stream, data, sizeof(output), &count) == STREAM_OK);
    assert(count == sizeof(buffer));
    assert(stream_manager_write(&stream, data + 5, 4, &count) == STREAM_WOULD_BLOCK);
    assert(count == 0);
    assert(stream_manager_read(&stream, output, 3, &count) == STREAM_OK);
    assert(count == 3);
    assert(stream_manager_write(&stream, data + 5, 4, &count) == STREAM_OK);
    assert(count == 3);
    assert(stream_manager_read(&stream, output + 3, 2, &count) == STREAM_OK);
    assert(count == 2);
    assert(stream_manager_write(&stream, data + 8, 1, &count) == STREAM_OK);
    assert(count == 1);
    assert(stream_manager_finish(&stream) == STREAM_OK);
    assert(stream.progress.state == STREAM_DRAINING);
    assert(stream_manager_begin(&stream, 1) == STREAM_INVALID_STATE);
    assert(stream_manager_write(&stream, data, 1, &count) == STREAM_INVALID_STATE);
    assert(stream_manager_read(&stream, output + 5, 4, &count) == STREAM_OK);
    assert(count == 4 && memcmp(output, data, sizeof(output)) == 0);
    assert(stream_manager_read(&stream, output, sizeof(output), &count) == STREAM_END);
    assert(count == 0);
    assert(stream.progress.received == sizeof(output));
    assert(stream.progress.delivered == sizeof(output));
    assert(stream.progress.buffered == 0);
}

static void test_length_and_restart(void)
{
    stream_manager_t stream;
    uint8_t buffer[1];
    uint8_t output[2];
    const uint8_t data[] = {0x1a, 0xe5};
    size_t count;

    assert(stream_manager_init(&stream, buffer, 0) == STREAM_INVALID_ARGUMENT);
    assert(stream_manager_init(&stream, buffer, sizeof(buffer)) == STREAM_OK);
    assert(stream_manager_begin(&stream, 1) == STREAM_OK);
    assert(stream_manager_write(&stream, data, sizeof(data), &count) == STREAM_LENGTH_MISMATCH);
    assert(count == 0 && stream.progress.received == 0);
    assert(stream_manager_finish(&stream) == STREAM_LENGTH_MISMATCH);
    assert(stream_manager_read(&stream, output, sizeof(output), &count) == STREAM_CANCELLED);
    assert(stream_manager_begin(&stream, 1) == STREAM_OK);
    assert(stream_manager_write(&stream, data, 1, &count) == STREAM_OK);
    assert(stream_manager_finish(&stream) == STREAM_OK);
    assert(stream_manager_abort(&stream) == STREAM_OK);
    assert(stream_manager_abort(&stream) == STREAM_OK);
    assert(stream.progress.buffered == 0 && stream.progress.delivered == 0);
    assert(stream_manager_write(&stream, data, 1, &count) == STREAM_CANCELLED);
    assert(stream_manager_read(&stream, output, sizeof(output), &count) == STREAM_CANCELLED);
    assert(stream_manager_begin(&stream, 1) == STREAM_OK);
    assert(stream_manager_write(&stream, data + 1, 1, &count) == STREAM_OK);
    assert(stream_manager_read(&stream, output, sizeof(output), &count) == STREAM_OK);
    assert(count == 1 && output[0] == data[1]);
    assert(stream_manager_read(&stream, output, sizeof(output), &count) == STREAM_WOULD_BLOCK);
    assert(stream_manager_finish(&stream) == STREAM_OK);
    assert(stream_manager_read(&stream, output, sizeof(output), &count) == STREAM_END);
    assert(stream_manager_begin(&stream, 0) == STREAM_OK);
    assert(stream_manager_finish(&stream) == STREAM_OK);
    assert(stream_manager_read(&stream, output, sizeof(output), &count) == STREAM_END);
}

static void test_many_chunks(void)
{
    stream_manager_t stream;
    uint8_t buffer[17];
    uint8_t input[4096];
    uint8_t output[4096];
    size_t sent = 0;
    size_t received = 0;

    for (size_t index = 0; index < sizeof(input); ++index) {
        input[index] = (uint8_t)(index ^ (index >> 4));
    }
    assert(stream_manager_init(&stream, buffer, sizeof(buffer)) == STREAM_OK);
    assert(stream_manager_begin(&stream, sizeof(input)) == STREAM_OK);

    while (sent < sizeof(input)) {
        size_t remaining = sizeof(input) - sent;
        size_t request = remaining < 29 ? remaining : 29;
        size_t count;
        assert(stream_manager_write(&stream, input + sent, request, &count) == STREAM_OK);
        sent += count;
        assert(stream.progress.buffered <= sizeof(buffer));
        assert(stream_manager_read(&stream, output + received, 7, &count) == STREAM_OK);
        received += count;
    }
    assert(stream_manager_finish(&stream) == STREAM_OK);
    while (received < sizeof(output)) {
        size_t count;
        assert(stream_manager_read(&stream, output + received,
                                   sizeof(output) - received, &count) == STREAM_OK);
        received += count;
    }
    assert(stream.progress.state == STREAM_COMPLETE);
    assert(stream.progress.received == sizeof(input) && stream.progress.delivered == sizeof(output));
    assert(memcmp(input, output, sizeof(output)) == 0);
}

int main(void)
{
    test_backpressure_and_drain();
    test_length_and_restart();
    test_many_chunks();
    return 0;
}
