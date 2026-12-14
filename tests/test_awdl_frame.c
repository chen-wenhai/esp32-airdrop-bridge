#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <string.h>

#include "awdl_action.h"
#include "awdl_frame.h"

enum {
    MAC_HEADER_BYTES = 24,
    ACTION_HEADER_BYTES = 16,
    TLV_HEADER_BYTES = 3,
};

static const awdl_action_frame_t sample = {
    .destination = {0x02, 0, 0, 0, 0, 0x11},
    .source = {0x02, 0, 0, 0, 0, 0x22},
    .bssid = {0x02, 0, 0, 0, 0, 0x22},
    .phy_tx_time = UINT32_C(0x92345678),
    .target_tx_time = UINT32_C(0x81223344),
    .tx_down_counter = 0x1234,
    .aw_period_tu = 64,
    .action_period_tu = 110,
    .next_aw_sequence = 0xfb21,
    .subtype = AWDL_SUBTYPE_PSF,
    .next_aw_channel = 6,
    .master_channel = 6,
};

static void test_round_trip(void)
{
    uint8_t buffer[AWDL_ACTION_FRAME_MAX];
    const size_t length = awdl_action_build(&sample, buffer, sizeof(buffer));
    assert(length == 76);

    // The builder emits exactly the layout the receiver-side parser accepts.
    awdl_action_t action;
    assert(awdl_action_parse(buffer, length, &action) == AWDL_ACTION_PARSED);
    assert(action.subtype == AWDL_SUBTYPE_PSF && action.has_sync_params);
    assert(action.phy_tx_time == sample.phy_tx_time);
    assert(action.target_tx_time == sample.target_tx_time);
    assert(action.tx_down_counter == sample.tx_down_counter);
    assert(action.aw_period_tu == sample.aw_period_tu);
    assert(action.action_period_tu == sample.action_period_tu);
    assert(action.next_aw_sequence == sample.next_aw_sequence);
    assert(action.next_aw_channel == sample.next_aw_channel);
    assert(action.master_channel == sample.master_channel);
    assert(action.channel_sequence.count == 0);

    awdl_action_frame_t mif = sample;
    mif.subtype = AWDL_SUBTYPE_MIF;
    assert(awdl_action_build(&mif, buffer, sizeof(buffer)) == length);
    assert(awdl_action_parse(buffer, length, &action) == AWDL_ACTION_PARSED);
    assert(action.subtype == AWDL_SUBTYPE_MIF);
}

static void test_rejects(void)
{
    uint8_t buffer[AWDL_ACTION_FRAME_MAX];

    // One byte short of the fixed frame length.
    assert(awdl_action_build(&sample, buffer, 75) == 0);
    assert(awdl_action_build(&sample, buffer, 76) == 76);
    assert(awdl_action_build(NULL, buffer, sizeof(buffer)) == 0);
    assert(awdl_action_build(&sample, NULL, sizeof(buffer)) == 0);

    awdl_action_frame_t unsupported = sample;
    unsupported.subtype = 1;
    assert(awdl_action_build(&unsupported, buffer, sizeof(buffer)) == 0);
}

static void test_header_fields(void)
{
    uint8_t buffer[AWDL_ACTION_FRAME_MAX];
    const size_t length = awdl_action_build(&sample, buffer, sizeof(buffer));
    assert(length != 0);

    // Action frame control with both DS bits clear, and no protected flag.
    assert(buffer[0] == 0xd0 && buffer[1] == 0);
    assert(memcmp(buffer + 4, sample.destination, 6) == 0);
    assert(memcmp(buffer + 10, sample.source, 6) == 0);
    assert(memcmp(buffer + 16, sample.bssid, 6) == 0);
    // Sequence control, QoS control, and HT control stay zero.
    assert(buffer[22] == 0 && buffer[23] == 0);
    // Trailing FCS is not part of the frame.
    assert(length == MAC_HEADER_BYTES + ACTION_HEADER_BYTES + 3 + AWDL_SYNC_VALUE_BYTES);
}

int main(void)
{
    test_round_trip();
    test_rejects();
    test_header_fields();
    return 0;
}
