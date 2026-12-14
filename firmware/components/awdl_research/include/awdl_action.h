#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    AWDL_SUBTYPE_PSF = 0,
    AWDL_SUBTYPE_MIF = 3,
    AWDL_CHANNEL_SLOTS = 16,
};

typedef enum {
    AWDL_ACTION_UNRELATED,
    AWDL_ACTION_PARSED,
    AWDL_ACTION_UNSUPPORTED,
    AWDL_ACTION_MALFORMED,
} awdl_action_result_t;

typedef struct {
    uint8_t channels[AWDL_CHANNEL_SLOTS];
    uint8_t count;
    uint8_t encoding;
} awdl_channel_sequence_t;

typedef struct {
    uint32_t phy_tx_time;
    uint32_t target_tx_time;
    uint16_t tx_down_counter;
    uint16_t aw_period_tu;
    uint16_t action_period_tu;
    uint16_t next_aw_sequence;
    uint8_t subtype;
    uint8_t next_aw_channel;
    uint8_t master_channel;
    bool has_sync_params;
    awdl_channel_sequence_t channel_sequence;
} awdl_action_t;

// Bit i marks slot i when it advertises the requested channel.
uint16_t awdl_channel_slot_mask(const awdl_channel_sequence_t *sequence, uint8_t channel);

// Frame starts at the 802.11 MAC header and excludes both capture metadata
// and the radio FCS. Output is written only on AWDL_ACTION_PARSED.
awdl_action_result_t awdl_action_parse(const uint8_t *frame, size_t length, awdl_action_t *result);
