#include "awdl_link.h"

#include <string.h>

enum {
    MAC_HEADER_BYTES = 24,
    ACTION_HEADER_BYTES = 16,
    TLV_HEADER_BYTES = 3,
    SYNC_FIXED_BYTES = 33,
    ELECTION_V1_BYTES = 21,
    ELECTION_V2_BYTES = 40,
    VERSION_BYTES = 2,
    METRIC_INITIAL = 60,
    DEFAULT_ACTION_PERIOD_TU = 110,
    MIF_NAME_MAX = 32,
};

static const uint8_t awdl_bssid[6] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)le16(p) | ((uint32_t)le16(p + 2) << 16);
}

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    put_le16(p, (uint16_t)(v & 0xffff));
    put_le16(p + 2, (uint16_t)(v >> 16));
}

static bool mac_nonzero(const uint8_t mac[6])
{
    for (unsigned i = 0; i < 6; ++i) {
        if (mac[i] != 0) {
            return true;
        }
    }
    return false;
}

static bool parse_plan(const uint8_t *value, size_t length, awdl_channel_plan_t *plan)
{
    if (!value || !plan || length < 6) {
        return false;
    }
    const unsigned count = (unsigned)value[0] + 1U;
    const uint8_t encoding = value[1];
    const size_t width = encoding == 0 ? 1 : (encoding == 1 || encoding == 3) ? 2 : 0;
    if (count == 0 || count > AWDL_MAX_CHANNELS || width == 0 ||
        length < 6 + count * width) {
        return false;
    }
    memset(plan, 0, sizeof(*plan));
    plan->count = (uint8_t)count;
    plan->encoding = encoding;
    plan->duplicate_count = value[2];
    plan->step_count = value[3];
    plan->fill_channel = le16(value + 4);
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t *entry = value + 6 + i * width;
        plan->channels[i] = entry[0];
        if (encoding == 3) {
            plan->operating_classes[i] = entry[1];
        }
    }
    return true;
}

static bool parse_sync(const uint8_t *value, size_t length, awdl_sync_t *sync)
{
    if (!value || !sync || length < SYNC_FIXED_BYTES) {
        return false;
    }
    memset(sync, 0, sizeof(*sync));
    sync->next_aw_channel = value[0];
    sync->tx_down_counter = le16(value + 1);
    sync->master_channel = value[3];
    sync->guard_time = value[4];
    sync->aw_period_tu = le16(value + 5);
    sync->action_frame_period_tu = le16(value + 7);
    sync->flags = le16(value + 9);
    sync->extended_aw_length_tu = le16(value + 11);
    sync->common_aw_length_tu = le16(value + 13);
    sync->remaining_aw_length_tu = le16(value + 15);
    sync->minimum_extension = value[17];
    sync->maximum_multicast_extension = value[18];
    sync->maximum_unicast_extension = value[19];
    sync->maximum_action_frame_extension = value[20];
    memcpy(sync->sync_master, value + 21, 6);
    sync->presence_mode = value[27];
    sync->next_aw_sequence = le16(value + 29);
    sync->ap_alignment = le16(value + 31);
    if (length > SYNC_FIXED_BYTES) {
        if (!parse_plan(value + SYNC_FIXED_BYTES, length - SYNC_FIXED_BYTES,
                        &sync->embedded_plan)) {
            return false;
        }
        sync->has_embedded_plan = true;
    }
    return true;
}

bool awdl_parse_mif_peer(const uint8_t *frame, size_t length, int rssi,
                         uint64_t observed_us, awdl_peer_t *peer)
{
    if (!frame || !peer || length < MAC_HEADER_BYTES + ACTION_HEADER_BYTES) {
        return false;
    }
    static const uint8_t signature[7] = {0x7f, 0x00, 0x17, 0xf2, 0x08, 0x10, 0x03};
    if (frame[0] != 0xd0 || (frame[1] & 0xc4) != 0 ||
        memcmp(frame + 16, awdl_bssid, sizeof(awdl_bssid)) != 0 ||
        memcmp(frame + MAC_HEADER_BYTES, signature, sizeof(signature)) != 0) {
        return false;
    }
    memset(peer, 0, sizeof(*peer));
    memcpy(peer->mac, frame + 10, 6);
    peer->phy_tx_time = le32(frame + MAC_HEADER_BYTES + 8);
    peer->target_tx_time = le32(frame + MAC_HEADER_BYTES + 12);
    peer->rssi = rssi;
    peer->observed_us = observed_us;

    bool has_standalone_plan = false;
    awdl_channel_plan_t standalone_plan;
    size_t offset = MAC_HEADER_BYTES + ACTION_HEADER_BYTES;
    while (offset < length) {
        if (length - offset < TLV_HEADER_BYTES) {
            return false;
        }
        const uint8_t type = frame[offset];
        const uint16_t value_length = le16(frame + offset + 1);
        if (value_length > length - offset - TLV_HEADER_BYTES) {
            return false;
        }
        const uint8_t *value = frame + offset + TLV_HEADER_BYTES;
        if (type == 4) {
            if (!parse_sync(value, value_length, &peer->sync)) {
                return false;
            }
            peer->has_sync = true;
        } else if (type == 18) {
            if (!parse_plan(value, value_length, &standalone_plan)) {
                return false;
            }
            has_standalone_plan = true;
        } else if (type == 24) {
            if (value_length < ELECTION_V2_BYTES) {
                return false;
            }
            memcpy(peer->election_master, value, 6);
            memcpy(peer->election_sync_master, value + 6, 6);
            peer->master_counter = le32(value + 12);
            peer->distance_to_master = le32(value + 16);
            peer->master_metric = le32(value + 20);
            peer->self_metric = le32(value + 24);
            peer->self_counter = le32(value + 36);
            peer->has_election_v2 = true;
        } else if (type == 21) {
            if (value_length < VERSION_BYTES) {
                return false;
            }
            peer->version = value[0];
            peer->device_class = value[1];
            peer->has_version = true;
        }
        offset += TLV_HEADER_BYTES + value_length;
    }

    if (has_standalone_plan) {
        peer->plan = standalone_plan;
        peer->has_plan = true;
    } else if (peer->has_sync && peer->sync.has_embedded_plan) {
        peer->plan = peer->sync.embedded_plan;
        peer->has_plan = true;
    }
    return peer->has_sync;
}

bool awdl_peer_usable(const awdl_peer_t *peer)
{
    if (!peer || !peer->has_sync || !peer->has_plan || !peer->has_election_v2 ||
        !peer->has_version) {
        return false;
    }
    const awdl_sync_t *sync = &peer->sync;
    if (peer->version == 0 || peer->device_class == 0 ||
        sync->aw_period_tu == 0 || sync->presence_mode == 0 ||
        sync->presence_mode > AWDL_MAX_CHANNELS ||
        !mac_nonzero(peer->election_master) || !mac_nonzero(peer->mac)) {
        return false;
    }
    return peer->plan.count == AWDL_MAX_CHANNELS && peer->plan.encoding == 3;
}

static bool sync_reference(const awdl_peer_t *peer, uint64_t *reference_us)
{
    if (!awdl_peer_usable(peer) || !reference_us) {
        return false;
    }
    const uint32_t eaw_period_tu = (uint32_t)peer->sync.aw_period_tu * peer->sync.presence_mode;
    if (eaw_period_tu == 0) {
        return false;
    }
    const uint32_t down = (uint32_t)peer->sync.tx_down_counter % eaw_period_tu;
    const uint32_t elapsed_tu = down == 0 ? 0 : eaw_period_tu - down;
    const uint64_t elapsed_us = (uint64_t)elapsed_tu * AWDL_TU_US;
    if (peer->observed_us < elapsed_us) {
        return false;
    }
    *reference_us = peer->observed_us - elapsed_us;
    return true;
}

bool awdl_next_channel_window_us(const awdl_peer_t *peer, uint8_t channel,
                                 uint64_t now_us, uint32_t guard_us,
                                 uint64_t *scheduled_us)
{
    if (!peer || !scheduled_us || channel == 0 || !awdl_peer_usable(peer)) {
        return false;
    }
    uint64_t reference = 0;
    if (!sync_reference(peer, &reference) || now_us < reference) {
        return false;
    }
    const uint64_t eaw_us = (uint64_t)peer->sync.aw_period_tu * peer->sync.presence_mode *
                            AWDL_TU_US;
    if (eaw_us == 0 || guard_us >= eaw_us) {
        return false;
    }
    const uint64_t elapsed_eaws = (now_us - reference) / eaw_us;
    const uint64_t current_start = reference + elapsed_eaws * eaw_us;
    const uint16_t mask = (uint16_t)~(peer->sync.presence_mode - 1U);
    const uint64_t sequence_base = (peer->sync.next_aw_sequence & mask) / peer->sync.presence_mode;
    for (uint64_t offset = 0; offset <= peer->plan.count; ++offset) {
        const size_t index = (size_t)((sequence_base + elapsed_eaws + offset) % peer->plan.count);
        if (peer->plan.channels[index] != channel) {
            continue;
        }
        const uint64_t candidate = current_start + offset * eaw_us + guard_us;
        if (candidate >= now_us) {
            *scheduled_us = candidate;
            return true;
        }
    }
    return false;
}

static uint8_t *append_tlv(uint8_t *cursor, uint8_t type, uint16_t length)
{
    cursor[0] = type;
    put_le16(cursor + 1, length);
    memset(cursor + TLV_HEADER_BYTES, 0, length);
    return cursor + TLV_HEADER_BYTES;
}

static void write_channel_plan(uint8_t *value, const awdl_channel_plan_t *plan)
{
    value[0] = (uint8_t)(plan->count - 1U);
    value[1] = plan->encoding;
    value[2] = plan->duplicate_count;
    value[3] = plan->step_count;
    put_le16(value + 4, plan->fill_channel);
    for (unsigned i = 0; i < plan->count; ++i) {
        value[6 + i * 2] = plan->channels[i];
        value[7 + i * 2] = plan->operating_classes[i];
    }
}

// AWDL service-response TLV type 2: DNS-style owner name, record type,
// class/flags zero, then record data.
static uint8_t *append_service_record(uint8_t *cursor, const uint8_t *owner,
                                      size_t owner_length, uint8_t record_type,
                                      const uint8_t *data, size_t data_length)
{
    const uint16_t value_length = (uint16_t)(2 + owner_length + 1 + 2 + 2 + data_length);
    uint8_t *value = append_tlv(cursor, 2, value_length);
    put_le16(value, (uint16_t)(owner_length + 1));
    memcpy(value + 2, owner, owner_length);
    value[2 + owner_length] = record_type;
    put_le16(value + 3 + owner_length, (uint16_t)data_length);
    put_le16(value + 5 + owner_length, 0);
    memcpy(value + 7 + owner_length, data, data_length);
    return cursor + TLV_HEADER_BYTES + value_length;
}

static bool service_label_valid(const char *label, size_t minimum, size_t maximum)
{
    if (!label) {
        return false;
    }
    const size_t length = strlen(label);
    if (length < minimum || length > maximum) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        const char c = label[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-')) {
            return false;
        }
    }
    return true;
}

size_t awdl_build_mif_frame_service(uint8_t *frame, size_t capacity,
                                    const uint8_t self_mac[6], const awdl_peer_t *peer,
                                    uint64_t now_us, uint16_t wifi_sequence,
                                    const char *name, const awdl_mif_service_t *service)
{
    if (!frame || !self_mac || !peer || !name || !awdl_peer_usable(peer) || now_us < peer->observed_us) {
        return 0;
    }
    size_t name_length = 0;
    while (name_length < MIF_NAME_MAX && name[name_length] != '\0') {
        ++name_length;
    }
    if (name_length == 0 || name_length > 31) {
        return 0;
    }
    size_t service_bytes = 0;
    size_t host_name_length = 0;
    if (service) {
        if (!service_label_valid(service->service_id, 12, 12) ||
            !service_label_valid(service->host_name, 1, 31) || service->port == 0) {
            return 0;
        }
        host_name_length = strlen(service->host_name);
        service_bytes = 87 + host_name_length;
    }
    uint64_t reference = 0;
    if (!sync_reference(peer, &reference) || now_us < reference) {
        return 0;
    }

    // Sync(73) + election v1(21) + channel(41) + election v2(40) + service(11)
    // + HT(9) + ARPA(4+name) + data path(15) + version(2), each with 3-byte TLV.
    const size_t required = MAC_HEADER_BYTES + ACTION_HEADER_BYTES +
                            (3 + 73) + (3 + ELECTION_V1_BYTES) + (3 + 41) +
                            (3 + ELECTION_V2_BYTES) + (3 + 11) + (3 + 9) +
                            (3 + 4 + name_length) + (3 + 15) + (3 + VERSION_BYTES) +
                            service_bytes;
    if (capacity < required || required > AWDL_MIF_FRAME_MAX) {
        return 0;
    }
    memset(frame, 0, required);

    frame[0] = 0xd0;
    memset(frame + 4, 0xff, 6);
    memcpy(frame + 10, self_mac, 6);
    memcpy(frame + 16, awdl_bssid, sizeof(awdl_bssid));
    put_le16(frame + 22, (uint16_t)((wifi_sequence & 0x0fff) << 4));

    uint8_t *action = frame + MAC_HEADER_BYTES;
    action[0] = 127;
    action[1] = 0x00;
    action[2] = 0x17;
    action[3] = 0xf2;
    action[4] = 8;
    action[5] = 0x10;
    action[6] = 3; // MIF.
    const uint32_t peer_now = peer->phy_tx_time + (uint32_t)(now_us - peer->observed_us);
    put_le32(action + 8, peer_now);
    put_le32(action + 12, peer_now);

    const uint32_t eaw_period_tu = (uint32_t)peer->sync.aw_period_tu * peer->sync.presence_mode;
    const uint64_t elapsed_tu = (now_us - reference) / AWDL_TU_US;
    const uint32_t phase_tu = (uint32_t)(elapsed_tu % eaw_period_tu);
    const uint16_t tx_down_tu = (uint16_t)(eaw_period_tu - phase_tu);
    const uint32_t elapsed_eaws = (uint32_t)(elapsed_tu / eaw_period_tu);
    const uint16_t mask = (uint16_t)~(peer->sync.presence_mode - 1U);
    const uint16_t sequence_base = (uint16_t)(peer->sync.next_aw_sequence & mask);
    const uint16_t current_aw = (uint16_t)(sequence_base + elapsed_eaws * peer->sync.presence_mode +
                                           phase_tu / peer->sync.aw_period_tu);
    const uint8_t channel = peer->sync.master_channel ? peer->sync.master_channel : 6;
    const uint16_t action_period = peer->sync.action_frame_period_tu
                                       ? peer->sync.action_frame_period_tu : DEFAULT_ACTION_PERIOD_TU;
    const uint8_t mode_delta = (uint8_t)(peer->sync.presence_mode - 1U);

    uint8_t *cursor = action + ACTION_HEADER_BYTES;
    uint8_t *value = append_tlv(cursor, 4, 73);
    value[0] = channel;
    put_le16(value + 1, tx_down_tu);
    value[3] = channel;
    value[4] = 0;
    put_le16(value + 5, peer->sync.aw_period_tu);
    put_le16(value + 7, action_period);
    put_le16(value + 9, 0x1800);
    put_le16(value + 11, peer->sync.aw_period_tu);
    put_le16(value + 13, peer->sync.aw_period_tu);
    const uint32_t elapsed_current_eaw = eaw_period_tu - tx_down_tu;
    put_le16(value + 15, elapsed_current_eaw < peer->sync.aw_period_tu
                             ? (uint16_t)(peer->sync.aw_period_tu - elapsed_current_eaw) : 0);
    value[17] = mode_delta;
    value[18] = mode_delta;
    value[19] = mode_delta;
    value[20] = mode_delta;
    memcpy(value + 21, peer->election_master, 6);
    value[27] = peer->sync.presence_mode;
    put_le16(value + 29, current_aw);
    put_le16(value + 31, current_aw);
    write_channel_plan(value + 33, &peer->plan);
    cursor += 3 + 73;

    const uint32_t distance = peer->distance_to_master + 1U;
    value = append_tlv(cursor, 5, ELECTION_V1_BYTES);
    value[3] = (uint8_t)(distance > 255 ? 255 : distance);
    memcpy(value + 5, peer->election_master, 6);
    put_le32(value + 11, peer->master_metric);
    put_le32(value + 15, METRIC_INITIAL);
    cursor += 3 + ELECTION_V1_BYTES;

    value = append_tlv(cursor, 18, 41);
    write_channel_plan(value, &peer->plan);
    cursor += 3 + 41;

    value = append_tlv(cursor, 24, ELECTION_V2_BYTES);
    memcpy(value, peer->election_master, 6);
    memcpy(value + 6, peer->mac, 6);
    put_le32(value + 12, peer->master_counter);
    put_le32(value + 16, distance);
    put_le32(value + 20, peer->master_metric);
    put_le32(value + 24, METRIC_INITIAL);
    put_le32(value + 36, 0);
    cursor += 3 + ELECTION_V2_BYTES;

    value = append_tlv(cursor, 6, 11);
    (void)value;
    cursor += 3 + 11;

    value = append_tlv(cursor, 7, 9);
    value[2] = 0x6f;
    value[4] = 0x1f;
    value[5] = 0xff;
    value[6] = 0xff;
    cursor += 3 + 9;

    value = append_tlv(cursor, 16, (uint16_t)(4 + name_length));
    value[0] = 3;
    value[1] = (uint8_t)name_length;
    memcpy(value + 2, name, name_length);
    value[2 + name_length] = 0xc0;
    value[3 + name_length] = 0x0c;
    cursor += 3 + 4 + name_length;

    value = append_tlv(cursor, 12, 15);
    put_le16(value, 0x8f24);
    value[2] = 'X';
    value[3] = '0';
    put_le16(value + 5, 1);
    memcpy(value + 7, self_mac, 6);
    put_le16(value + 13, 0);
    cursor += 3 + 15;

    value = append_tlv(cursor, 21, VERSION_BYTES);
    value[0] = 0xa0;
    value[1] = 1;
    cursor += 3 + VERSION_BYTES;

    if (service) {
        static const uint8_t owner[] = {0xc0, 0x07}; // _airdrop._tcp.local.
        uint8_t instance[15];
        instance[0] = 12;
        memcpy(instance + 1, service->service_id, 12);
        instance[13] = 0xc0;
        instance[14] = 0x07;
        uint8_t ptr_data[15];
        memcpy(ptr_data, instance, sizeof(ptr_data));
        ptr_data[14] = 0x00;
        cursor = append_service_record(cursor, owner, sizeof(owner), 12, ptr_data,
                                       sizeof(ptr_data));

        uint8_t srv_data[9 + 31];
        memset(srv_data, 0, sizeof(srv_data));
        srv_data[4] = (uint8_t)(service->port >> 8);
        srv_data[5] = (uint8_t)service->port;
        srv_data[6] = (uint8_t)host_name_length;
        memcpy(srv_data + 7, service->host_name, host_name_length);
        srv_data[7 + host_name_length] = 0xc0;
        srv_data[8 + host_name_length] = 0x0c;
        cursor = append_service_record(cursor, instance, sizeof(instance), 33, srv_data,
                                       7 + host_name_length + 2);

        static const uint8_t empty_txt[] = {0};
        cursor = append_service_record(cursor, instance, sizeof(instance), 16, empty_txt,
                                       sizeof(empty_txt));
    }
    return (size_t)(cursor - frame);
}

size_t awdl_build_mif_frame(uint8_t *frame, size_t capacity,
                            const uint8_t self_mac[6], const awdl_peer_t *peer,
                            uint64_t now_us, uint16_t wifi_sequence,
                            const char *name)
{
    return awdl_build_mif_frame_service(frame, capacity, self_mac, peer, now_us,
                                        wifi_sequence, name, NULL);
}

/*
 * Byte-for-byte MIF layout ported from ESP32Drop @ 92bdc122
 * (ESP32Drop/src/awdl/core/awdl_frame.h awdl_build_mif, 0BSD).
 *
 * Why this is a separate builder instead of tweaking the historical one:
 *   - the action frame's service_response TLVs must carry the same
 *     `flags=1019` TXT as mDNS (PTR TLV len 24, SRV 43, TXT 33);
 *   - we must advertise as a LEAF (distance_to_master = 1) under the real
 *     elected root, echoing root metric/counter with weak self_metric 60;
 *   - phy_tx/target_tx are OUR clock at submission, not the peer's clock;
 *   - ht_capabilities content is 8 bytes, version is 0x93/0x01.
 * The historical builder stays untouched for its existing host tests.
 *
 * Two deliberate integration differences:
 *   - SRV port comes from service->port (our listener is configured separately
 *     from upstream's hard-coded 8770; the new overlay sets it to 8770).
 *   - seq_ctrl is filled from wifi_sequence for our raw-TX allocator.
 * The two live timing fields are filled from the peer sync schedule exactly
 * where upstream's builder writes remaining_aw_length and next_aw_seq.
 */
size_t awdl_build_mif_frame_esp32drop(uint8_t *frame, size_t capacity,
                                      const uint8_t self_mac[6], const awdl_peer_t *peer,
                                      uint64_t now_us, uint16_t wifi_sequence,
                                      const awdl_mif_service_t *service)
{
    if (!frame || !self_mac || !peer || capacity < AWDL_MIF_FRAME_MAX ||
        !awdl_peer_usable(peer) || now_us < peer->observed_us) {
        return 0;
    }
    char instance_buf[13];
    const char *instance = NULL;
    uint16_t service_port = 8770;
    if (service) {
        if (!service_label_valid(service->service_id, 12, 12) || service->port == 0) {
            return 0;
        }
        instance = service->service_id;
        service_port = service->port;
    } else {
        static const char hex[] = "0123456789abcdef";
        for (unsigned i = 0; i < 6; ++i) {
            instance_buf[i * 2] = hex[self_mac[i] >> 4];
            instance_buf[i * 2 + 1] = hex[self_mac[i] & 0x0f];
        }
        instance_buf[12] = '\0';
        instance = instance_buf;
    }
    uint8_t master[6];
    memcpy(master, peer->election_master, sizeof(master));
    if (!mac_nonzero(master) || memcmp(master, self_mac, 6) == 0) {
        memcpy(master, peer->mac, sizeof(master));
    }
    const uint32_t root_metric = peer->master_metric ? peer->master_metric : METRIC_INITIAL;
    const uint32_t root_counter = peer->master_counter;
    const uint32_t tsf_us = (uint32_t)now_us;
    const uint8_t self_metric = 0x3c;

    uint8_t *b = frame;
    size_t p = 0;
    b[p++] = 0xd0; b[p++] = 0x00; b[p++] = 0x00; b[p++] = 0x00;
    memset(&b[p], 0xff, 6); p += 6;
    memcpy(&b[p], self_mac, 6); p += 6;
    memcpy(&b[p], awdl_bssid, 6); p += 6;
    b[p++] = 0x00; b[p++] = 0x00;
    const uint8_t *apple_vendor = (const uint8_t *)"\x7f\x00\x17\xf2";
    memcpy(&b[p], apple_vendor, 4); p += 4;
    b[p++] = 0x08; b[p++] = 0x10; b[p++] = 0x03; b[p++] = 0x00;
    put_le32(&b[p], tsf_us); p += 4;
    put_le32(&b[p], tsf_us); p += 4;

    const size_t sync_off = p;
    b[p++] = 0x04; b[p++] = 0x49; b[p++] = 0x00;
    b[p++] = 0x06; b[p++] = 0x00; b[p++] = 0x00; b[p++] = 0x06;
    b[p++] = 0x00; b[p++] = 0x10; b[p++] = 0x00; b[p++] = 0x6e;
    b[p++] = 0x00; b[p++] = 0x00; b[p++] = 0x18; b[p++] = 0x10;
    b[p++] = 0x00; b[p++] = 0x10; b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x03; b[p++] = 0x03; b[p++] = 0x03;
    b[p++] = 0x03; memcpy(&b[p], master, 6); p += 6; b[p++] = 0x04;
    b[p++] = 0x00; b[p++] = 0x00; b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x0f; b[p++] = 0x03; b[p++] = 0x00;
    b[p++] = 0x03; b[p++] = 0xff; b[p++] = 0xff;
    for (int i = 0; i < 16; ++i) { b[p++] = 0x06; b[p++] = 0x51; }
    b[p++] = 0x00; b[p++] = 0x00;

    b[p++] = 0x05; b[p++] = 0x15; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00; b[p++] = 0x00; b[p++] = 0x01;
    b[p++] = 0x00; memcpy(&b[p], master, 6); p += 6;
    put_le32(&b[p], root_metric); p += 4;
    b[p++] = self_metric; b[p++] = 0x00; b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00;

    b[p++] = 0x12; b[p++] = 0x29; b[p++] = 0x00;
    b[p++] = 0x0f; b[p++] = 0x03; b[p++] = 0x00; b[p++] = 0x03;
    b[p++] = 0xff; b[p++] = 0xff;
    for (int i = 0; i < 16; ++i) { b[p++] = 0x06; b[p++] = 0x51; }
    b[p++] = 0x00; b[p++] = 0x00; b[p++] = 0x00;

    b[p++] = 0x18; b[p++] = 0x28; b[p++] = 0x00;
    memcpy(&b[p], master, 6); p += 6;
    memcpy(&b[p], master, 6); p += 6;
    put_le32(&b[p], root_counter); p += 4;
    put_le32(&b[p], 1); p += 4;
    put_le32(&b[p], root_metric); p += 4;
    put_le32(&b[p], self_metric); p += 4;
    memset(&b[p], 0, 12); p += 12;

    b[p++] = 0x06; b[p++] = 0x09; b[p++] = 0x00;
    memset(&b[p], 0, 9); p += 9;

    b[p++] = 0x02; b[p++] = 0x18; b[p++] = 0x00;
    b[p++] = 0x03; b[p++] = 0x00; b[p++] = 0xc0; b[p++] = 0x07;
    b[p++] = 0x0c; b[p++] = 0x0f; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = 0x0c; memcpy(&b[p], instance, 12); p += 12;
    b[p++] = 0xc0; b[p++] = 0x00;

    b[p++] = 0x02; b[p++] = 0x2b; b[p++] = 0x00;
    b[p++] = 0x10; b[p++] = 0x00;
    b[p++] = 0x0c; memcpy(&b[p], instance, 12); p += 12;
    b[p++] = 0xc0; b[p++] = 0x07;
    b[p++] = 0x21; b[p++] = 0x15; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = (uint8_t)(service_port >> 8); b[p++] = (uint8_t)(service_port & 0xff);
    b[p++] = 0x0c; memcpy(&b[p], instance, 12); p += 12;
    b[p++] = 0xc0; b[p++] = 0x0c;

    b[p++] = 0x02; b[p++] = 0x21; b[p++] = 0x00;
    b[p++] = 0x10; b[p++] = 0x00;
    b[p++] = 0x0c; memcpy(&b[p], instance, 12); p += 12;
    b[p++] = 0xc0; b[p++] = 0x07;
    b[p++] = 0x10; b[p++] = 0x0b; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = 0x0a; memcpy(&b[p], "flags=1019", 10); p += 10;

    b[p++] = 0x07; b[p++] = 0x08; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00; b[p++] = 0xce; b[p++] = 0x11;
    b[p++] = 0x1b; b[p++] = 0xff; b[p++] = 0x00; b[p++] = 0x00;

    const size_t hn = 12;
    const uint16_t arpa_len = (uint16_t)(1 + 1 + hn + 2);
    b[p++] = 0x10; b[p++] = arpa_len & 0xff; b[p++] = (arpa_len >> 8) & 0xff;
    b[p++] = 0x03; b[p++] = (uint8_t)hn;
    memcpy(&b[p], instance, hn); p += hn;
    b[p++] = 0xc0; b[p++] = 0x0c;

    b[p++] = 0x0c; b[p++] = 0x0f; b[p++] = 0x00;
    b[p++] = 0x24; b[p++] = 0x8f; b[p++] = 'X'; b[p++] = '0'; b[p++] = 0x00;
    b[p++] = 0x01; b[p++] = 0x00;
    memcpy(&b[p], self_mac, 6); p += 6;
    b[p++] = 0x00; b[p++] = 0x00;

    b[p++] = 0x15; b[p++] = 0x02; b[p++] = 0x00;
    b[p++] = 0x93; b[p++] = 0x01;
    if (p != 401) {
        return 0;
    }
    /* seq_ctrl for our unified raw-TX sequence allocator. */
    put_le16(&b[22], (uint16_t)((wifi_sequence & 0x0fff) << 4));

    /* Live timing fields from the peer schedule (same offsets upstream uses). */
    uint64_t reference = 0;
    if (sync_reference(peer, &reference) && now_us >= reference) {
        const uint32_t eaw_period_tu =
            (uint32_t)peer->sync.aw_period_tu * peer->sync.presence_mode;
        if (eaw_period_tu != 0) {
            const uint64_t elapsed_tu = (now_us - reference) / AWDL_TU_US;
            const uint32_t phase_tu = (uint32_t)(elapsed_tu % eaw_period_tu);
            const uint32_t tx_down_tu = (uint16_t)(eaw_period_tu - phase_tu);
            const uint32_t elapsed_eaws = (uint32_t)(elapsed_tu / eaw_period_tu);
            const uint16_t mask = (uint16_t)~(peer->sync.presence_mode - 1U);
            const uint16_t sequence_base =
                (uint16_t)(peer->sync.next_aw_sequence & mask);
            const uint16_t current_aw =
                (uint16_t)(sequence_base + elapsed_eaws * peer->sync.presence_mode +
                           phase_tu / peer->sync.aw_period_tu);
            const uint32_t elapsed_current_eaw = eaw_period_tu - tx_down_tu;
            const uint16_t remaining =
                elapsed_current_eaw < peer->sync.aw_period_tu
                    ? (uint16_t)(peer->sync.aw_period_tu - elapsed_current_eaw)
                    : 0;
            b[sync_off + 18] = (uint8_t)(remaining & 0xff);
            b[sync_off + 19] = (uint8_t)(remaining >> 8);
            b[sync_off + 32] = (uint8_t)(current_aw & 0xff);
            b[sync_off + 33] = (uint8_t)(current_aw >> 8);
        }
    }
    return p;
}
