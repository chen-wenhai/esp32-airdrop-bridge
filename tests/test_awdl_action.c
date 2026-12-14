#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "awdl_action.h"

enum {
    ACTION_START = 24,
    TLV_START = 40,
    SYNC_VALUE_START = 43,
    SYNC_VALUE_LENGTH = 33,
};

// Synthetic frame from the published field layout. Addresses are test-only.
static const uint8_t sync_frame[] = {
    0xd0, 0, 0, 0,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    2, 0, 0, 0, 0, 1,
    2, 0, 0, 0, 0, 2,
    0, 0,
    0x7f, 0, 0x17, 0xf2, 8, 0x10, AWDL_SUBTYPE_PSF, 0,
    0x78, 0x56, 0x34, 0x92, 0x44, 0x33, 0x22, 0x81,
    4, SYNC_VALUE_LENGTH, 0,
    6, 0x34, 0x12, 44, 0, 0x40, 0, 0x6e, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 2, 0, 0, 0, 0, 2, 0, 0,
    0x21, 0xfb, 0, 0,
};

static void test_sync_frames(void)
{
    awdl_action_t action;
    assert(awdl_action_parse(sync_frame, sizeof(sync_frame), &action) == AWDL_ACTION_PARSED);
    assert(action.subtype == AWDL_SUBTYPE_PSF && action.has_sync_params);
    assert(action.phy_tx_time == UINT32_C(0x92345678));
    assert(action.target_tx_time == UINT32_C(0x81223344));
    assert(action.next_aw_channel == 6 && action.master_channel == 44);
    assert(action.tx_down_counter == 0x1234);
    assert(action.aw_period_tu == 64 && action.action_period_tu == 110);
    assert(action.next_aw_sequence == 0xfb21);

    uint8_t frame[sizeof(sync_frame) + 3];
    memcpy(frame, sync_frame, sizeof(sync_frame));
    frame[ACTION_START + 6] = AWDL_SUBTYPE_MIF;
    // An unknown zero-length TLV is skipped.
    frame[sizeof(sync_frame)] = 0x7e;
    frame[sizeof(sync_frame) + 1] = 0;
    frame[sizeof(sync_frame) + 2] = 0;
    assert(awdl_action_parse(frame, sizeof(frame), &action) == AWDL_ACTION_PARSED);
    assert(action.subtype == AWDL_SUBTYPE_MIF && action.has_sync_params);
    assert(awdl_action_parse(frame, TLV_START, &action) == AWDL_ACTION_PARSED);
    assert(action.subtype == AWDL_SUBTYPE_MIF && !action.has_sync_params);
}

static void test_unrelated_and_unsupported(void)
{
    awdl_action_t action = {.subtype = 0xff};
    uint8_t frame[sizeof(sync_frame)];
    memcpy(frame, sync_frame, sizeof(frame));

    frame[0] = 0x80;
    assert(awdl_action_parse(frame, sizeof(frame), &action) == AWDL_ACTION_UNRELATED);
    frame[0] = 0xd0;
    frame[1] = 0x40;
    assert(awdl_action_parse(frame, sizeof(frame), &action) == AWDL_ACTION_UNRELATED);
    frame[1] = 0;
    frame[22] = 1;
    assert(awdl_action_parse(frame, sizeof(frame), &action) == AWDL_ACTION_UNRELATED);
    frame[22] = 0;
    frame[ACTION_START + 3] = 0x00;
    assert(awdl_action_parse(frame, sizeof(frame), &action) == AWDL_ACTION_UNRELATED);
    frame[ACTION_START + 3] = 0xf2;
    frame[ACTION_START + 5] = 0x20;
    assert(awdl_action_parse(frame, sizeof(frame), &action) == AWDL_ACTION_UNSUPPORTED);
    frame[ACTION_START + 5] = 0x10;
    frame[ACTION_START + 6] = 1;
    assert(awdl_action_parse(frame, sizeof(frame), &action) == AWDL_ACTION_UNSUPPORTED);
    assert(action.subtype == 0xff);
}

static void test_channel_sequences(void)
{
    static const uint8_t embedded[] = {2, 1, 0, 3, 0xff, 0xff, 0x2b, 6, 0, 0, 0x1d, 44};
    static const uint8_t standalone[] = {18, 12, 0, 2, 3, 0, 3, 0xff, 0xff, 44, 0x80, 6, 0x51, 6, 0x51};
    uint8_t frame[sizeof(sync_frame) + sizeof(embedded) + sizeof(standalone)];
    awdl_action_t action;

    memcpy(frame, sync_frame, sizeof(sync_frame));
    frame[TLV_START + 1] = SYNC_VALUE_LENGTH + sizeof(embedded);
    memcpy(frame + sizeof(sync_frame), embedded, sizeof(embedded));
    assert(awdl_action_parse(frame, sizeof(frame) - sizeof(standalone), &action) == AWDL_ACTION_PARSED);
    assert(action.channel_sequence.count == 3 && action.channel_sequence.encoding == 1);
    assert(awdl_channel_slot_mask(&action.channel_sequence, 6) == 0x01);

    memcpy(frame + sizeof(sync_frame) + sizeof(embedded), standalone, sizeof(standalone));
    assert(awdl_action_parse(frame, sizeof(frame), &action) == AWDL_ACTION_PARSED);
    assert(action.channel_sequence.count == 3 && action.channel_sequence.encoding == 3);
    assert(awdl_channel_slot_mask(&action.channel_sequence, 6) == 0x06);
    assert(awdl_channel_slot_mask(&action.channel_sequence, 44) == 0x01);

    const size_t entry = sizeof(sync_frame) + sizeof(embedded) + 3;
    frame[entry] = 255; // Count plus one must fit the 16-slot buffer.
    assert(awdl_action_parse(frame, sizeof(frame), &action) == AWDL_ACTION_PARSED);
    assert(action.channel_sequence.encoding == 1);

    frame[entry] = 2;
    frame[entry + 1] = 0;
    frame[entry + 6] = 11;
    frame[entry + 7] = 0;
    frame[entry + 8] = 11;
    assert(awdl_action_parse(frame, sizeof(frame), &action) == AWDL_ACTION_PARSED);
    assert(awdl_channel_slot_mask(&action.channel_sequence, 11) == 0x05);
}

static void test_malformed(void)
{
    awdl_action_t action = {.subtype = 0xff};
    for (size_t length = 0; length < sizeof(sync_frame); ++length) {
        if (length == TLV_START) {
            continue; // Valid action header with no TLVs.
        }
        awdl_action_result_t expected = length < ACTION_START + 5
            ? AWDL_ACTION_UNRELATED : AWDL_ACTION_MALFORMED;
        assert(awdl_action_parse(sync_frame, length, &action) == expected);
    }

    uint8_t frame[sizeof(sync_frame) + 3 + SYNC_VALUE_LENGTH];
    memcpy(frame, sync_frame, sizeof(sync_frame));
    frame[TLV_START + 2] = 0xff;
    assert(awdl_action_parse(frame, sizeof(sync_frame), &action) == AWDL_ACTION_MALFORMED);
    frame[TLV_START + 2] = 0;
    frame[TLV_START + 1] = SYNC_VALUE_LENGTH - 1;
    assert(awdl_action_parse(frame, SYNC_VALUE_START + SYNC_VALUE_LENGTH - 1, &action)
           == AWDL_ACTION_MALFORMED);
    frame[TLV_START + 1] = SYNC_VALUE_LENGTH;
    memcpy(frame + sizeof(sync_frame), frame + TLV_START, 3 + SYNC_VALUE_LENGTH);
    assert(awdl_action_parse(frame, sizeof(frame), &action) == AWDL_ACTION_MALFORMED);
    assert(action.subtype == 0xff);
}

static int replay(const char *path)
{
    uint8_t frame[4096];
    FILE *file = fopen(path, "rb");
    if (!file) {
        perror("open frame");
        return 1;
    }
    size_t length = fread(frame, 1, sizeof(frame), file);
    bool complete = feof(file) && !ferror(file);
    fclose(file);
    if (!complete) {
        fputs("Cannot read frame or input is too large\n", stderr);
        return 1;
    }

    awdl_action_t action;
    awdl_action_result_t result = awdl_action_parse(frame, length, &action);
    if (result != AWDL_ACTION_PARSED) {
        fprintf(stderr, "AWDL action parse status: %d\n", (int)result);
        return 1;
    }
    printf("%s phy_tx=%u target_tx=%u\n", action.subtype == AWDL_SUBTYPE_PSF ? "PSF" : "MIF",
           (unsigned)action.phy_tx_time, (unsigned)action.target_tx_time);
    if (action.has_sync_params) {
        printf("next_channel=%u master_channel=%u aw_period=%u action_period=%u "
               "down_counter=%u next_aw=%u\n",
               (unsigned)action.next_aw_channel, (unsigned)action.master_channel,
               (unsigned)action.aw_period_tu, (unsigned)action.action_period_tu,
               (unsigned)action.tx_down_counter, (unsigned)action.next_aw_sequence);
    }
    if (action.channel_sequence.count != 0) {
        printf("channel_encoding=%u slot_count=%u channel_6_mask=0x%04x\n",
               (unsigned)action.channel_sequence.encoding, (unsigned)action.channel_sequence.count,
               (unsigned)awdl_channel_slot_mask(&action.channel_sequence, 6));
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2) {
        return replay(argv[1]);
    }
    if (argc != 1) {
        fputs("Usage: test_awdl_action [raw-frame.bin]\n", stderr);
        return 1;
    }
    test_sync_frames();
    test_unrelated_and_unsupported();
    test_channel_sequences();
    test_malformed();
    return 0;
}
