#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AWDL_MAX_CHANNELS 16
#define AWDL_TU_US 1024UL
#define AWDL_MIF_FRAME_MAX 512

typedef struct {
    uint8_t count;
    uint8_t encoding;
    uint8_t duplicate_count;
    uint8_t step_count;
    uint16_t fill_channel;
    uint8_t channels[AWDL_MAX_CHANNELS];
    uint8_t operating_classes[AWDL_MAX_CHANNELS];
} awdl_channel_plan_t;

typedef struct {
    uint8_t next_aw_channel;
    uint16_t tx_down_counter;
    uint8_t master_channel;
    uint8_t guard_time;
    uint16_t aw_period_tu;
    uint16_t action_frame_period_tu;
    uint16_t flags;
    uint16_t extended_aw_length_tu;
    uint16_t common_aw_length_tu;
    uint16_t remaining_aw_length_tu;
    uint8_t minimum_extension;
    uint8_t maximum_multicast_extension;
    uint8_t maximum_unicast_extension;
    uint8_t maximum_action_frame_extension;
    uint8_t sync_master[6];
    uint8_t presence_mode;
    uint16_t next_aw_sequence;
    uint16_t ap_alignment;
    bool has_embedded_plan;
    awdl_channel_plan_t embedded_plan;
} awdl_sync_t;

typedef struct {
    bool has_sync;
    bool has_plan;
    bool has_election_v2;
    bool has_version;
    uint8_t mac[6];
    uint32_t phy_tx_time;
    uint32_t target_tx_time;
    int rssi;
    uint64_t observed_us;
    awdl_sync_t sync;
    awdl_channel_plan_t plan;
    uint8_t election_master[6];
    uint8_t election_sync_master[6];
    uint32_t master_counter;
    uint32_t distance_to_master;
    uint32_t master_metric;
    uint32_t self_metric;
    uint32_t self_counter;
    uint8_t version;
    uint8_t device_class;
} awdl_peer_t;

typedef struct {
    const char *service_id;
    const char *host_name;
    uint16_t port;
} awdl_mif_service_t;

// Parses an AWDL 1.0 MIF action frame (MAC header first, no FCS).
bool awdl_parse_mif_peer(const uint8_t *frame, size_t length, int rssi,
                         uint64_t observed_us, awdl_peer_t *peer);

// A peer is usable when it supplies sync parameters, election v2, a 16-slot
// operating-class channel plan and a non-zero version/device class.
bool awdl_peer_usable(const awdl_peer_t *peer);

// Maps the peer phy_tx clock and next-AW sequence from an observation made at
// local monotonic time observed_us, then finds the next guarded window on
// `channel`. Returns false when the state is unusable or no window exists.
bool awdl_next_channel_window_us(const awdl_peer_t *peer, uint8_t channel,
                                 uint64_t now_us, uint32_t guard_us,
                                 uint64_t *scheduled_us);

// Builds a MIF action frame that echoes the peer's channel plan verbatim and
// advertises this station as a child using the peer MIF clock.
size_t awdl_build_mif_frame(uint8_t *frame, size_t capacity,
                            const uint8_t self_mac[6], const awdl_peer_t *peer,
                            uint64_t now_us, uint16_t wifi_sequence,
                            const char *name);

// Same as awdl_build_mif_frame(), optionally appending AWDL-embedded AirDrop
// service response TLVs (PTR/SRV/TXT for _airdrop._tcp.local).
size_t awdl_build_mif_frame_service(uint8_t *frame, size_t capacity,
                                    const uint8_t self_mac[6], const awdl_peer_t *peer,
                                    uint64_t now_us, uint16_t wifi_sequence,
                                    const char *name, const awdl_mif_service_t *service);

// ESP32Drop @ 92bdc122-compatible MIF builder (0BSD port). Emits the validated
// leaf election, root metric/counter echo, self TSF, ht_capabilities content 8,
// version 0x93/0x01 and three service_response TLVs whose TXT is flags=1019.
// Requires capacity >= AWDL_MIF_FRAME_MAX. service->service_id must be the
// 12-hex instance; service->port is written into the SRV record.
size_t awdl_build_mif_frame_esp32drop(uint8_t *frame, size_t capacity,
                                      const uint8_t self_mac[6], const awdl_peer_t *peer,
                                      uint64_t now_us, uint16_t wifi_sequence,
                                      const awdl_mif_service_t *service);
