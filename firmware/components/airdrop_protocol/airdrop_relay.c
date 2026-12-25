#include "airdrop_relay.h"

#include <string.h>

static size_t smaller(size_t left, size_t right)
{
    return left < right ? left : right;
}

static size_t advance(size_t position, size_t count, size_t capacity)
{
    const size_t to_end = capacity - position;
    return count < to_end ? position + count : count - to_end;
}

airdrop_relay_result_t airdrop_relay_init(airdrop_relay_t *relay, uint8_t *buffer,
                                         size_t capacity)
{
    if (relay == NULL || buffer == NULL || capacity == 0) {
        return AIRDROP_RELAY_INVALID_ARGUMENT;
    }
    memset(relay, 0, sizeof(*relay));
    relay->buffer = buffer;
    relay->capacity = capacity;
    relay->state = AIRDROP_RELAY_IDLE;
    return AIRDROP_RELAY_OK;
}

airdrop_relay_result_t airdrop_relay_start_upload(airdrop_relay_t *relay)
{
    if (relay == NULL || relay->buffer == NULL || relay->capacity == 0) {
        return AIRDROP_RELAY_INVALID_ARGUMENT;
    }
    if (relay->state == AIRDROP_RELAY_OPEN || relay->state == AIRDROP_RELAY_STREAMING ||
        relay->state == AIRDROP_RELAY_DRAINING) {
        return AIRDROP_RELAY_INVALID_STATE;
    }
    memset(relay->name, 0, sizeof(relay->name));
    relay->declared_size = 0;
    relay->read_pos = 0;
    relay->buffered = 0;
    relay->received = 0;
    relay->delivered = 0;
    relay->meta_ready = false;
    relay->producer_done = false;
    relay->state = AIRDROP_RELAY_OPEN;
    ++relay->generation;
    return AIRDROP_RELAY_OK;
}

airdrop_relay_result_t airdrop_relay_set_file(airdrop_relay_t *relay, const char *name,
                                             uint32_t declared_size)
{
    if (relay == NULL || name == NULL || declared_size == 0) {
        return AIRDROP_RELAY_INVALID_ARGUMENT;
    }
    if (relay->state != AIRDROP_RELAY_OPEN || relay->meta_ready) {
        return AIRDROP_RELAY_INVALID_STATE;
    }
    const size_t length = strlen(name);
    if (length == 0 || length >= sizeof(relay->name)) {
        return AIRDROP_RELAY_INVALID_ARGUMENT;
    }
    memset(relay->name, 0, sizeof(relay->name));
    memcpy(relay->name, name, length);
    relay->declared_size = declared_size;
    relay->meta_ready = true;
    relay->state = AIRDROP_RELAY_STREAMING;
    return AIRDROP_RELAY_OK;
}

airdrop_relay_result_t airdrop_relay_write(airdrop_relay_t *relay, const uint8_t *data,
                                          size_t length, size_t *written)
{
    if (written == NULL || relay == NULL || (length != 0 && data == NULL)) {
        return AIRDROP_RELAY_INVALID_ARGUMENT;
    }
    *written = 0;
    if (relay->state == AIRDROP_RELAY_ABORTED) {
        return AIRDROP_RELAY_ERR_ABORTED;
    }
    if (relay->state != AIRDROP_RELAY_STREAMING) {
        return AIRDROP_RELAY_INVALID_STATE;
    }
    if (length == 0) {
        return AIRDROP_RELAY_OK;
    }
    if (length > (size_t)((uint64_t)relay->declared_size - relay->received)) {
        return AIRDROP_RELAY_TOO_LARGE;
    }
    const size_t count = smaller(length, relay->capacity - relay->buffered);
    if (count == 0) {
        return AIRDROP_RELAY_WOULD_BLOCK;
    }
    const size_t write_pos =
        advance(relay->read_pos, relay->buffered, relay->capacity);
    const size_t first = smaller(count, relay->capacity - write_pos);
    memcpy(relay->buffer + write_pos, data, first);
    if (first < count) {
        memcpy(relay->buffer, data + first, count - first);
    }
    relay->buffered += count;
    relay->received += count;
    *written = count;
    return AIRDROP_RELAY_OK;
}

airdrop_relay_result_t airdrop_relay_read(airdrop_relay_t *relay, uint8_t *data,
                                         size_t capacity, size_t *read)
{
    if (read == NULL || relay == NULL || data == NULL || capacity == 0) {
        return AIRDROP_RELAY_INVALID_ARGUMENT;
    }
    *read = 0;
    if (relay->state == AIRDROP_RELAY_ABORTED) {
        return AIRDROP_RELAY_ERR_ABORTED;
    }
    if (relay->state == AIRDROP_RELAY_COMPLETE) {
        return AIRDROP_RELAY_END;
    }
    if (relay->state != AIRDROP_RELAY_STREAMING && relay->state != AIRDROP_RELAY_DRAINING) {
        return AIRDROP_RELAY_INVALID_STATE;
    }
    const size_t count = smaller(capacity, relay->buffered);
    if (count == 0) {
        return AIRDROP_RELAY_WOULD_BLOCK;
    }
    const size_t first = smaller(count, relay->capacity - relay->read_pos);
    memcpy(data, relay->buffer + relay->read_pos, first);
    if (first < count) {
        memcpy(data + first, relay->buffer, count - first);
    }
    relay->read_pos = advance(relay->read_pos, count, relay->capacity);
    relay->buffered -= count;
    relay->delivered += count;
    *read = count;
    if (relay->state == AIRDROP_RELAY_DRAINING && relay->buffered == 0) {
        relay->state = AIRDROP_RELAY_COMPLETE;
    }
    return AIRDROP_RELAY_OK;
}

airdrop_relay_result_t airdrop_relay_finish(airdrop_relay_t *relay)
{
    if (relay == NULL) {
        return AIRDROP_RELAY_INVALID_ARGUMENT;
    }
    if (relay->state != AIRDROP_RELAY_STREAMING || relay->producer_done) {
        return AIRDROP_RELAY_INVALID_STATE;
    }
    if (!relay->meta_ready || relay->received != (uint64_t)relay->declared_size) {
        return AIRDROP_RELAY_LENGTH_MISMATCH;
    }
    relay->producer_done = true;
    relay->state = relay->buffered == 0 ? AIRDROP_RELAY_COMPLETE : AIRDROP_RELAY_DRAINING;
    return AIRDROP_RELAY_OK;
}

airdrop_relay_result_t airdrop_relay_abort(airdrop_relay_t *relay)
{
    if (relay == NULL) {
        return AIRDROP_RELAY_INVALID_ARGUMENT;
    }
    if (relay->state == AIRDROP_RELAY_IDLE || relay->state == AIRDROP_RELAY_COMPLETE) {
        return AIRDROP_RELAY_OK;
    }
    relay->state = AIRDROP_RELAY_ABORTED;
    relay->read_pos = 0;
    relay->buffered = 0;
    relay->producer_done = false;
    return AIRDROP_RELAY_OK;
}

void airdrop_relay_snapshot(const airdrop_relay_t *relay,
                            airdrop_relay_snapshot_t *snapshot)
{
    if (relay == NULL || snapshot == NULL) {
        return;
    }
    memset(snapshot, 0, sizeof(*snapshot));
    memcpy(snapshot->name, relay->name, sizeof(snapshot->name));
    snapshot->size = relay->declared_size;
    snapshot->state = relay->state;
    snapshot->generation = relay->generation;
    snapshot->received = relay->received;
    snapshot->delivered = relay->delivered;
    snapshot->buffered = relay->buffered;
    snapshot->meta_ready = relay->meta_ready;
    snapshot->producer_done = relay->producer_done;
}

const char *airdrop_relay_state_name(airdrop_relay_state_t state)
{
    switch (state) {
    case AIRDROP_RELAY_IDLE:
        return "idle";
    case AIRDROP_RELAY_OPEN:
        return "open";
    case AIRDROP_RELAY_STREAMING:
        return "streaming";
    case AIRDROP_RELAY_DRAINING:
        return "draining";
    case AIRDROP_RELAY_COMPLETE:
        return "complete";
    case AIRDROP_RELAY_ABORTED:
        return "aborted";
    default:
        return "unknown";
    }
}
