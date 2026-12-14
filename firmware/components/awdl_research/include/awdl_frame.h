#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "awdl_action.h"

// Fixed part of the AWDL 1.0 sync parameter TLV value.
enum {
    AWDL_SYNC_VALUE_BYTES = 33,
    AWDL_ACTION_FRAME_MAX = 96,
};

typedef struct {
    uint8_t destination[6];
    uint8_t source[6];
    uint8_t bssid[6];
    uint32_t phy_tx_time;
    uint32_t target_tx_time;
    uint16_t tx_down_counter;
    uint16_t aw_period_tu;
    uint16_t action_period_tu;
    uint16_t next_aw_sequence;
    uint8_t subtype;
    uint8_t next_aw_channel;
    uint8_t master_channel;
} awdl_action_frame_t;

// Writes one AWDL action frame starting at the 802.11 MAC header and excluding
// the radio FCS, matching the layout awdl_action_parse() accepts. Returns the
// frame length, or 0 when the buffer is too small or the subtype is unsupported.
size_t awdl_action_build(const awdl_action_frame_t *frame, uint8_t *buffer, size_t capacity);
