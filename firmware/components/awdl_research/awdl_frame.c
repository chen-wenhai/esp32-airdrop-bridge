#include "awdl_frame.h"

#include <string.h>

enum {
    MAC_HEADER_BYTES = 24,
    ACTION_HEADER_BYTES = 16,
    TLV_HEADER_BYTES = 3,
    TLV_SYNC_PARAMETERS = 4,
    FRAME_CONTROL_ACTION = 0xd0,
    ACTION_VERSION_1 = 0x10,
    // Offsets inside the sync parameter value.
    SYNC_NEXT_CHANNEL = 0,
    SYNC_DOWN_COUNTER = 1,
    SYNC_MASTER_CHANNEL = 3,
    SYNC_AW_PERIOD = 5,
    SYNC_ACTION_PERIOD = 7,
    SYNC_NEXT_SEQUENCE = 29,
};

static void write_le16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)(value & 0xffu);
    bytes[1] = (uint8_t)(value >> 8);
}

static void write_le32(uint8_t *bytes, uint32_t value)
{
    write_le16(bytes, (uint16_t)(value & 0xffffu));
    write_le16(bytes + 2, (uint16_t)(value >> 16));
}

size_t awdl_action_build(const awdl_action_frame_t *frame, uint8_t *buffer, size_t capacity)
{
    if (!frame || !buffer ||
        (frame->subtype != AWDL_SUBTYPE_PSF && frame->subtype != AWDL_SUBTYPE_MIF)) {
        return 0;
    }
    const size_t length = MAC_HEADER_BYTES + ACTION_HEADER_BYTES + TLV_HEADER_BYTES +
                          AWDL_SYNC_VALUE_BYTES;
    if (capacity < length) {
        return 0;
    }

    memset(buffer, 0, length);
    buffer[0] = FRAME_CONTROL_ACTION;
    memcpy(buffer + 4, frame->destination, sizeof(frame->destination));
    memcpy(buffer + 10, frame->source, sizeof(frame->source));
    memcpy(buffer + 16, frame->bssid, sizeof(frame->bssid));

    // Vendor-specific action category, Apple OUI, AWDL type, then version and
    // subtype. Byte 7 stays reserved.
    static const uint8_t signature[] = {0x7f, 0x00, 0x17, 0xf2, 0x08, ACTION_VERSION_1};
    uint8_t *body = buffer + MAC_HEADER_BYTES;
    memcpy(body, signature, sizeof(signature));
    body[6] = frame->subtype;
    write_le32(body + 8, frame->phy_tx_time);
    write_le32(body + 12, frame->target_tx_time);

    uint8_t *tlv = body + ACTION_HEADER_BYTES;
    tlv[0] = TLV_SYNC_PARAMETERS;
    write_le16(tlv + 1, AWDL_SYNC_VALUE_BYTES);
    uint8_t *value = tlv + TLV_HEADER_BYTES;
    value[SYNC_NEXT_CHANNEL] = frame->next_aw_channel;
    write_le16(value + SYNC_DOWN_COUNTER, frame->tx_down_counter);
    value[SYNC_MASTER_CHANNEL] = frame->master_channel;
    write_le16(value + SYNC_AW_PERIOD, frame->aw_period_tu);
    write_le16(value + SYNC_ACTION_PERIOD, frame->action_period_tu);
    write_le16(value + SYNC_NEXT_SEQUENCE, frame->next_aw_sequence);
    return length;
}
