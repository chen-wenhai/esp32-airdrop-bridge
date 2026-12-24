#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <string.h>

#include "awdl_link.h"

static const uint8_t peer_mac[6] = {0x52, 0xf4, 0x36, 0xb8, 0xfd, 0xf5};
static const uint8_t self_mac[6] = {0xf8, 0x5b, 0x1b, 0x92, 0x0e, 0x78};
static const uint8_t master_mac[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55};

static awdl_peer_t make_peer(void)
{
    awdl_peer_t peer;
    memset(&peer, 0, sizeof(peer));
    memcpy(peer.mac, peer_mac, 6);
    peer.observed_us = 10000000;
    peer.phy_tx_time = 0x12345678;
    peer.rssi = -55;
    peer.has_sync = true;
    peer.has_plan = true;
    peer.has_election_v2 = true;
    peer.has_version = true;
    peer.version = 0xa0;
    peer.device_class = 1;
    peer.sync.aw_period_tu = 16;
    peer.sync.action_frame_period_tu = 110;
    peer.sync.presence_mode = 4;
    peer.sync.master_channel = 6;
    peer.sync.next_aw_channel = 6;
    peer.sync.tx_down_counter = 32;
    peer.sync.next_aw_sequence = 0x0104;
    memcpy(peer.election_master, master_mac, 6);
    peer.master_counter = 1234;
    peer.distance_to_master = 1;
    peer.master_metric = 510;
    peer.self_metric = 510;
    peer.self_counter = 7;
    peer.plan.count = 16;
    peer.plan.encoding = 3;
    peer.plan.duplicate_count = 1;
    peer.plan.step_count = 2;
    peer.plan.fill_channel = 6;
    static const uint8_t channels[16] = {44, 44, 44, 0, 0, 0, 0, 0, 6, 44, 44, 0, 0, 0, 0, 0};
    memcpy(peer.plan.channels, channels, 16);
    for (unsigned i = 0; i < 16; ++i) {
        peer.plan.operating_classes[i] = (uint8_t)(0x80 + i);
    }
    return peer;
}

static void test_schedule(void)
{
    awdl_peer_t peer = make_peer();
    assert(awdl_peer_usable(&peer));
    uint64_t scheduled = 0;
    // Reference 9,967,232 us. Slot 8 is channel 6; first window starts at
    // current_start + 7 * 65,536 us = 10,425,984 us, plus 4,000 us guard.
    assert(awdl_next_channel_window_us(&peer, 6, 10000000, 4000, &scheduled));
    assert(scheduled == 10429984);
    // Still inside the same window before the guard deadline.
    assert(awdl_next_channel_window_us(&peer, 6, 10426000, 4000, &scheduled));
    assert(scheduled == 10429984);
    // Past that guarded instant, the same slot is only reachable one full
    // extended-AW cycle (16 slots) later.
    assert(awdl_next_channel_window_us(&peer, 6, 10430000, 4000, &scheduled));
    assert(scheduled == 11478560);
    // No channel-7 slot in the peer's advertised plan.
    assert(!awdl_next_channel_window_us(&peer, 7, 10000000, 4000, &scheduled));
    // Guard must leave room inside one extended AW period.
    assert(!awdl_next_channel_window_us(&peer, 6, 10000000, 65536, &scheduled));
    // State observed later than now is unusable for scheduling.
    assert(!awdl_next_channel_window_us(&peer, 6, 9000000, 4000, &scheduled));
    assert(!awdl_next_channel_window_us(NULL, 6, 10000000, 4000, &scheduled));
    assert(!awdl_next_channel_window_us(&peer, 6, 10000000, 4000, NULL));

    peer.sync.presence_mode = 0;
    assert(!awdl_peer_usable(&peer));
    assert(!awdl_next_channel_window_us(&peer, 6, 10000000, 4000, &scheduled));
}

static void test_mif_round_trip(void)
{
    awdl_peer_t peer = make_peer();
    uint8_t frame[AWDL_MIF_FRAME_MAX];
    const uint64_t now = 10429984;
    const size_t length = awdl_build_mif_frame(frame, sizeof(frame), self_mac, &peer, now,
                                               0x321, "s3-bridge");
    assert(length == 292);

    assert(frame[0] == 0xd0 && frame[1] == 0);
    static const uint8_t bcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    assert(memcmp(frame + 4, bcast, 6) == 0);
    assert(memcmp(frame + 10, self_mac, 6) == 0);
    static const uint8_t bssid[6] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};
    assert(memcmp(frame + 16, bssid, 6) == 0);
    assert(frame[22] == 0x10 && frame[23] == 0x32); // 0x321 << 4 little endian.
    static const uint8_t action[7] = {0x7f, 0x00, 0x17, 0xf2, 0x08, 0x10, 0x03};
    assert(memcmp(frame + 24, action, 7) == 0);
    const uint32_t expected_peer_now = (uint32_t)(peer.phy_tx_time + (now - peer.observed_us));
    assert((uint32_t)((uint32_t)frame[32] | ((uint32_t)frame[33] << 8) |
                      ((uint32_t)frame[34] << 16) | ((uint32_t)frame[35] << 24)) == expected_peer_now);
    assert(memcmp(frame + 36, frame + 32, 4) == 0);
    // First TLV is sync parameters (type 4) with 73-byte value.
    assert(frame[40] == 4 && frame[41] == 73 && frame[42] == 0);
    // Embedded and standalone channel plans must both be copied verbatim.
    assert(frame[43 + 33 + 1] == 3 && frame[43 + 33] == 15);
    assert(frame[43 + 33 + 6 + 8 * 2] == 6);

    awdl_peer_t parsed;
    assert(awdl_parse_mif_peer(frame, length, -30, now, &parsed));
    assert(awdl_peer_usable(&parsed));
    assert(memcmp(parsed.mac, self_mac, 6) == 0);
    assert(parsed.phy_tx_time == expected_peer_now && parsed.target_tx_time == expected_peer_now);
    assert(parsed.rssi == -30 && parsed.observed_us == now);
    assert(parsed.version == 0xa0 && parsed.device_class == 1);
    assert(memcmp(parsed.election_master, master_mac, 6) == 0);
    assert(memcmp(parsed.election_sync_master, peer_mac, 6) == 0);
    assert(parsed.master_counter == 1234 && parsed.master_metric == 510);
    assert(parsed.distance_to_master == 2);
    assert(parsed.self_metric == 60 && parsed.self_counter == 0);
    assert(parsed.has_sync && parsed.has_plan && parsed.has_election_v2 && parsed.has_version);
    assert(parsed.plan.count == 16 && parsed.plan.encoding == 3);
    assert(parsed.plan.duplicate_count == 1 && parsed.plan.step_count == 2);
    assert(parsed.plan.fill_channel == 6);
    assert(memcmp(parsed.plan.channels, peer.plan.channels, 16) == 0);
    assert(memcmp(parsed.plan.operating_classes, peer.plan.operating_classes, 16) == 0);
    // The echoed plan round-trips through both TLVs.
    assert(parsed.sync.has_embedded_plan);
    assert(memcmp(parsed.sync.embedded_plan.channels, peer.plan.channels, 16) == 0);
    // Sync state at `now`: 451 elapsed TU, 3 within a 64-TU EAW.
    assert(parsed.sync.tx_down_counter == 61);
    assert(parsed.sync.aw_period_tu == 16 && parsed.sync.action_frame_period_tu == 110);
    assert(parsed.sync.presence_mode == 4 && parsed.sync.master_channel == 6);
    assert(parsed.sync.next_aw_sequence == 0x0120);

    // The received MIF is itself usable as a peer observation. At `now` it is
    // 3 TU (3,072 us) into its EAW and already inside the channel-6 slot, so
    // the next guarded instant is now - 3,072 + 4,000 = now + 928 us.
    uint64_t next = 0;
    assert(awdl_next_channel_window_us(&parsed, 6, now, 4000, &next));
    assert(next == now + 928);
    // After that guarded instant the slot is only reachable next EAW:
    // (now - 3072) + 16 * 65536 + 4000.
    assert(awdl_next_channel_window_us(&parsed, 6, now + 1000, 4000, &next));
    assert(next == now + 1049504);
}

static void test_mif_rejects(void)
{
    awdl_peer_t peer = make_peer();
    uint8_t frame[AWDL_MIF_FRAME_MAX];
    const uint64_t now = 10429984;
    const size_t length = awdl_build_mif_frame(frame, sizeof(frame), self_mac, &peer, now, 1, "s3-bridge");
    assert(length == 292);
    assert(awdl_build_mif_frame(frame, length - 1, self_mac, &peer, now, 1, "s3-bridge") == 0);
    assert(awdl_build_mif_frame(NULL, sizeof(frame), self_mac, &peer, now, 1, "s3-bridge") == 0);
    assert(awdl_build_mif_frame(frame, sizeof(frame), self_mac, &peer, now, 1, "") == 0);
    assert(awdl_build_mif_frame(frame, sizeof(frame), self_mac, &peer, peer.observed_us - 1, 1, "s3-bridge") == 0);
    peer.sync.presence_mode = 0;
    assert(awdl_build_mif_frame(frame, sizeof(frame), self_mac, &peer, now, 1, "s3-bridge") == 0);

    peer = make_peer();
    assert(awdl_build_mif_frame(frame, sizeof(frame), self_mac, &peer, now, 1, "s3-bridge") == length);
    awdl_peer_t parsed;
    assert(!awdl_parse_mif_peer(frame, 39, -30, now, &parsed));
    frame[0] = 0x80;
    assert(!awdl_parse_mif_peer(frame, length, -30, now, &parsed));
    frame[0] = 0xd0;
    frame[42] = 0x7f; // First TLV value length now exceeds the frame.
    assert(!awdl_parse_mif_peer(frame, length, -30, now, &parsed));
    frame[42] = 0;
    frame[16] = 0;
    frame[17] ^= 0xff;
    assert(!awdl_parse_mif_peer(frame, length, -30, now, &parsed));
}

static void test_mif_airdrop_service(void)
{
    awdl_peer_t peer = make_peer();
    uint8_t frame[AWDL_MIF_FRAME_MAX];
    const awdl_mif_service_t service = {
        .service_id = "f85b1b920e78",
        .host_name = "s3bridge",
        .port = 8771,
    };
    const size_t length = awdl_build_mif_frame_service(
        frame, sizeof(frame), self_mac, &peer, 10429984, 1, "s3-bridge", &service);
    assert(length == 387); // 292-byte base MIF + 87 + 8-byte host name.

    // Service response TLVs start after the version TLV.
    size_t pos = 292;
    // PTR: type 2 TLV, value length 24, owner _airdrop._tcp.local (c0 07),
    // record type 12, data length 15, instance [len=12][hex id][c0 00].
    assert(frame[pos] == 2 && frame[pos + 1] == 24 && frame[pos + 2] == 0);
    assert(frame[pos + 3] == 3 && frame[pos + 4] == 0); // owner length + 1.
    assert(frame[pos + 5] == 0xc0 && frame[pos + 6] == 0x07);
    assert(frame[pos + 7] == 12);
    assert(frame[pos + 8] == 15 && frame[pos + 9] == 0);
    assert(frame[pos + 12] == 0x0c);
    assert(memcmp(frame + pos + 13, service.service_id, 12) == 0);
    assert(frame[pos + 25] == 0xc0 && frame[pos + 26] == 0x00);
    pos += 27;

    // SRV: value length 39, owner is the instance name, record type 33,
    // priority/weight zero, port 8771, target s3bridge + pointer c0 0c.
    assert(frame[pos] == 2 && frame[pos + 1] == 39 && frame[pos + 2] == 0);
    assert(frame[pos + 3] == 16 && frame[pos + 4] == 0);
    assert(frame[pos + 5] == 0x0c && memcmp(frame + pos + 6, service.service_id, 12) == 0);
    assert(frame[pos + 18] == 0xc0 && frame[pos + 19] == 0x07);
    assert(frame[pos + 20] == 33);
    assert(frame[pos + 21] == 17 && frame[pos + 22] == 0);
    const size_t srv = pos + 25;
    assert(frame[srv] == 0 && frame[srv + 1] == 0 && frame[srv + 2] == 0 && frame[srv + 3] == 0);
    assert(frame[srv + 4] == 0x22 && frame[srv + 5] == 0x43);
    assert(frame[srv + 6] == 8 && memcmp(frame + srv + 7, "s3bridge", 8) == 0);
    assert(frame[srv + 15] == 0xc0 && frame[srv + 16] == 0x0c);
    pos += 42;

    // TXT: value length 23, record type 16, one empty string.
    assert(frame[pos] == 2 && frame[pos + 1] == 23 && frame[pos + 2] == 0);
    assert(frame[pos + 3] == 16 && frame[pos + 4] == 0);
    assert(frame[pos + 5] == 0x0c && memcmp(frame + pos + 6, service.service_id, 12) == 0);
    assert(frame[pos + 18] == 0xc0 && frame[pos + 19] == 0x07);
    assert(frame[pos + 20] == 16);
    assert(frame[pos + 21] == 1 && frame[pos + 22] == 0);
    assert(frame[pos + 25] == 0);
    pos += 26;
    assert(pos == length);

    // The parser still accepts the MIF as a valid peer observation.
    awdl_peer_t parsed;
    assert(awdl_parse_mif_peer(frame, length, -30, 10429984, &parsed));
    assert(awdl_peer_usable(&parsed));

    assert(awdl_build_mif_frame_service(frame, length - 1, self_mac, &peer, 10429984, 1,
                                        "s3-bridge", &service) == 0);
    awdl_mif_service_t bad = service;
    bad.port = 0;
    assert(awdl_build_mif_frame_service(frame, sizeof(frame), self_mac, &peer, 10429984, 1,
                                        "s3-bridge", &bad) == 0);
    bad = service;
    bad.service_id = "short";
    assert(awdl_build_mif_frame_service(frame, sizeof(frame), self_mac, &peer, 10429984, 1,
                                        "s3-bridge", &bad) == 0);
    bad = service;
    bad.host_name = "bad host";
    assert(awdl_build_mif_frame_service(frame, sizeof(frame), self_mac, &peer, 10429984, 1,
                                        "s3-bridge", &bad) == 0);
}

static void test_mif_esp32drop_layout(void)
{
    awdl_peer_t peer = make_peer();
    uint8_t frame[AWDL_MIF_FRAME_MAX];
    const awdl_mif_service_t service = {
        .service_id = "f85b1b920e78",
        .host_name = "s3bridge",
        .port = 8770,
    };
    const uint64_t now = 10429984;
    const size_t length = awdl_build_mif_frame_esp32drop(
        frame, sizeof(frame), self_mac, &peer, now, 0x321, &service);
    assert(length == 401);
    assert(frame[22] == 0x10 && frame[23] == 0x32);
    assert(frame[0] == 0xd0);
    assert(memcmp(frame + 10, self_mac, 6) == 0);
    // phy_tx / target_tx are OUR clock at submission, not the peer's clock.
    const uint32_t own_tsf = (uint32_t)now;
    assert((uint32_t)frame[32] == (own_tsf & 0xff));
    assert((uint32_t)frame[33] == ((own_tsf >> 8) & 0xff));
    assert((uint32_t)frame[34] == ((own_tsf >> 16) & 0xff));
    assert((uint32_t)frame[35] == ((own_tsf >> 24) & 0xff));
    assert(memcmp(frame + 32, frame + 36, 4) == 0);

    // Walk every TLV: the chain must be self-consistent and end at length.
    size_t pos = 40;
    unsigned service_records = 0;
    bool saw_txt_flags = false;
    bool saw_srv_port = false;
    while (pos < length) {
        assert(pos + 3 <= length);
        const uint8_t type = frame[pos];
        const uint16_t value_len = (uint16_t)(frame[pos + 1] | (frame[pos + 2] << 8));
        assert(pos + 3 + value_len <= length);
        if (type == 2) {
            service_records++;
            if (value_len == 33) {
                assert(memcmp(frame + pos + 3 + value_len - 10, "flags=1019", 10) == 0);
                saw_txt_flags = true;
            }
            if (value_len == 43) {
                /* value = name_len(2) + owner(15) + type(1) + data_len(2)
                 * + class(2) + priority(2) + weight(2) + port(2) + target(15). */
                assert(frame[pos + 3 + 26] == 0x22);
                assert(frame[pos + 3 + 27] == 0x42);
                saw_srv_port = true;
            }
        }
        pos += 3 + value_len;
    }
    assert(pos == length);
    assert(service_records == 3 && saw_txt_flags && saw_srv_port);

    awdl_peer_t parsed;
    assert(awdl_parse_mif_peer(frame, length, -30, now, &parsed));
    assert(awdl_peer_usable(&parsed));
    assert(parsed.version == 0x93 && parsed.device_class == 1);
    assert(memcmp(parsed.election_master, master_mac, 6) == 0);
    assert(memcmp(parsed.election_sync_master, master_mac, 6) == 0);
    assert(parsed.distance_to_master == 1);
    assert(parsed.master_counter == 1234 && parsed.master_metric == 510);
    assert(parsed.self_metric == 60 && parsed.self_counter == 0);
    assert(parsed.has_sync && parsed.has_plan && parsed.has_election_v2 && parsed.has_version);
    assert(parsed.phy_tx_time == own_tsf && parsed.target_tx_time == own_tsf);

    // Capacity floor, null arguments and invalid service identity are refused.
    assert(awdl_build_mif_frame_esp32drop(frame, 511, self_mac, &peer, now, 1, &service) == 0);
    assert(awdl_build_mif_frame_esp32drop(NULL, sizeof(frame), self_mac, &peer, now, 1,
                                          &service) == 0);
    assert(awdl_build_mif_frame_esp32drop(frame, sizeof(frame), self_mac, &peer,
                                          peer.observed_us - 1, 1, &service) == 0);
    awdl_mif_service_t bad = service;
    bad.port = 0;
    assert(awdl_build_mif_frame_esp32drop(frame, sizeof(frame), self_mac, &peer, now, 1,
                                          &bad) == 0);
    bad = service;
    bad.service_id = "short";
    assert(awdl_build_mif_frame_esp32drop(frame, sizeof(frame), self_mac, &peer, now, 1,
                                          &bad) == 0);
}

int main(void)
{
    test_schedule();
    test_mif_round_trip();
    test_mif_rejects();
    test_mif_airdrop_service();
    test_mif_esp32drop_layout();
    return 0;
}
