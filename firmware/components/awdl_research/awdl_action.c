#include "awdl_action.h"

#include <string.h>

enum {
    MAC_HEADER_BYTES = 24,
    FRAME_CONTROL_ACTION = 0xd0,
    UNSUPPORTED_FLAGS = 0xc4, // Order, Protected Frame and More Fragments.
    FRAGMENT_NUMBER_MASK = 0x0f,
    ACTION_HEADER_BYTES = 16,
    ACTION_VERSION_1 = 0x10,
    TLV_HEADER_BYTES = 3,
    TLV_SYNC_PARAMETERS = 4,
    TLV_CHANNEL_SEQUENCE = 18,
    SYNC_FIXED_BYTES = 33,
    CHANNEL_SEQUENCE_HEADER_BYTES = 6,
    CHANNEL_ENCODING_SIMPLE = 0,
    CHANNEL_ENCODING_LEGACY = 1,
    CHANNEL_ENCODING_OPCLASS = 3,
};

static uint16_t read_le16(const uint8_t *bytes)
{
    return (uint16_t)((uint16_t)bytes[0] | (uint16_t)bytes[1] << 8);
}

static uint32_t read_le32(const uint8_t *bytes)
{
    return (uint32_t)read_le16(bytes) | (uint32_t)read_le16(bytes + 2) << 16;
}

static void read_sync_params(awdl_action_t *action, const uint8_t *value)
{
    action->next_aw_channel = value[0];
    action->tx_down_counter = read_le16(value + 1);
    action->master_channel = value[3];
    action->aw_period_tu = read_le16(value + 5);
    action->action_period_tu = read_le16(value + 7);
    action->next_aw_sequence = read_le16(value + 29);
    action->has_sync_params = true;
}

static bool read_channel_sequence(const uint8_t *value, size_t length,
                                  awdl_channel_sequence_t *sequence)
{
    if (length < CHANNEL_SEQUENCE_HEADER_BYTES) {
        return false;
    }
    unsigned count = (unsigned)value[0] + 1;
    uint8_t encoding = value[1];
    unsigned width = encoding == CHANNEL_ENCODING_SIMPLE ? 1 : 2;
    if (count > AWDL_CHANNEL_SLOTS ||
        (encoding != CHANNEL_ENCODING_SIMPLE && encoding != CHANNEL_ENCODING_LEGACY &&
         encoding != CHANNEL_ENCODING_OPCLASS) ||
        count * width > length - CHANNEL_SEQUENCE_HEADER_BYTES) {
        return false;
    }

    const uint8_t *entry = value + CHANNEL_SEQUENCE_HEADER_BYTES;
    awdl_channel_sequence_t decoded = {.count = (uint8_t)count, .encoding = encoding};
    unsigned channel_offset = encoding == CHANNEL_ENCODING_LEGACY ? 1 : 0;
    for (unsigned index = 0; index < count; ++index) {
        decoded.channels[index] = entry[channel_offset];
        entry += width;
    }
    *sequence = decoded;
    return true;
}

uint16_t awdl_channel_slot_mask(const awdl_channel_sequence_t *sequence, uint8_t channel)
{
    uint16_t mask = 0;
    for (unsigned slot = 0; slot < sequence->count; ++slot) {
        if (sequence->channels[slot] == channel) {
            mask |= (uint16_t)(1u << slot);
        }
    }
    return mask;
}

awdl_action_result_t awdl_action_parse(const uint8_t *frame, size_t length, awdl_action_t *result)
{
    // Vendor-specific action category, Apple OUI, and AWDL type.
    static const uint8_t signature[] = {0x7f, 0x00, 0x17, 0xf2, 0x08};
    if (!frame || !result || length < MAC_HEADER_BYTES + sizeof(signature) ||
        frame[0] != FRAME_CONTROL_ACTION || (frame[1] & UNSUPPORTED_FLAGS) != 0 ||
        (frame[22] & FRAGMENT_NUMBER_MASK) != 0) {
        return AWDL_ACTION_UNRELATED;
    }

    const uint8_t *body = frame + MAC_HEADER_BYTES;
    size_t body_length = length - MAC_HEADER_BYTES;
    if (memcmp(body, signature, sizeof(signature)) != 0) {
        return AWDL_ACTION_UNRELATED;
    }
    if (body_length < ACTION_HEADER_BYTES) {
        return AWDL_ACTION_MALFORMED;
    }
    uint8_t subtype = body[6];
    if (body[5] != ACTION_VERSION_1 ||
        (subtype != AWDL_SUBTYPE_PSF && subtype != AWDL_SUBTYPE_MIF)) {
        return AWDL_ACTION_UNSUPPORTED;
    }

    awdl_action_t action = {
        .subtype = subtype,
        .phy_tx_time = read_le32(body + 8),
        .target_tx_time = read_le32(body + 12),
    };
    awdl_channel_sequence_t standalone_sequence = {0};

    const uint8_t *tlv = body + ACTION_HEADER_BYTES;
    size_t remaining = body_length - ACTION_HEADER_BYTES;
    while (remaining != 0) {
        if (remaining < TLV_HEADER_BYTES) {
            return AWDL_ACTION_MALFORMED;
        }
        uint16_t value_length = read_le16(tlv + 1);
        if (value_length > remaining - TLV_HEADER_BYTES) {
            return AWDL_ACTION_MALFORMED;
        }
        if (tlv[0] == TLV_SYNC_PARAMETERS) {
            if (value_length < SYNC_FIXED_BYTES || action.has_sync_params) {
                return AWDL_ACTION_MALFORMED;
            }
            const uint8_t *value = tlv + TLV_HEADER_BYTES;
            read_sync_params(&action, value);
            if (value_length > SYNC_FIXED_BYTES) {
                read_channel_sequence(value + SYNC_FIXED_BYTES,
                                      value_length - SYNC_FIXED_BYTES,
                                      &action.channel_sequence);
            }
        } else if (tlv[0] == TLV_CHANNEL_SEQUENCE && standalone_sequence.count == 0) {
            read_channel_sequence(tlv + TLV_HEADER_BYTES, value_length, &standalone_sequence);
        }
        size_t encoded_length = TLV_HEADER_BYTES + (size_t)value_length;
        tlv += encoded_length;
        remaining -= encoded_length;
    }

    if (standalone_sequence.count != 0) {
        action.channel_sequence = standalone_sequence;
    }
    *result = action;
    return AWDL_ACTION_PARSED;
}
