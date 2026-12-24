/*
 * ESP32Drop pure-C AWDL timing core adapter.
 *
 * The vendored headers under esp32drop_core/ are the upstream 0BSD timing
 * implementation: PSF mesh gauge, global window PLL, master election,
 * chanseq-derived ch6 mask and the 15 ms awdl_tick cadence.  This file only
 * shuttles raw action frames from the Wi-Fi callback into that core and runs
 * its single-threaded state machine in one task.
 *
 * Stage 1 is observation-only (shadow cadence): the core locks, elects and
 * ticks but does not transmit yet, so its predictions can be compared with
 * the existing working echo windows on real hardware.
 */
#include "sdkconfig.h"

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "awdl_cadence.h"
#include "awdl_echo.h"
#include "awdl_netif.h"
#include "awdl_txseq.h"

#include "esp32drop_core/awdl_frame.h"
#include "esp32drop_core/awdl_gauge.h"
#include "esp32drop_core/awdl_peer.h"
#include "esp32drop_core/awdl_select.h"
#include "esp32drop_core/awdl_src.h"
#include "esp32drop_core/awdl_elect.h"
#include "esp32drop_core/awdl_tick.h"

static const char *TAG = "awdl_cadence";

enum {
    CAD_RING_SLOTS = 16,
    CAD_SNAP_LEN = 512,
    CAD_TASK_STACK = 5120,
    CAD_TASK_PRIORITY = 6,
    CAD_ELECT_PERIOD_US = 50000,
    CAD_COAST_MAX_US = 20000000,
};

typedef struct {
    uint16_t length;
    int8_t rssi;
    uint32_t rx_ts;
    int64_t rx_now_us;
    uint8_t data[CAD_SNAP_LEN];
} cad_raw_t;

static cad_raw_t *cad_ring;
static volatile uint32_t cad_ring_head;
static volatile uint32_t cad_ring_tail;
static volatile uint32_t cad_ring_drops;
static TaskHandle_t cad_task_handle;
static volatile bool cad_started;
static char cad_instance[13];

/* All of these fields are owned by cadence_task after init. */
static uint8_t cad_own_mac[6];
static struct AwdlPeerTable cad_peers;
static struct AwdlSrcTable cad_srcs;
static ga_t cad_gauge;
static struct AwdlPll cad_pll;
static struct AwdlTick cad_tick;
static struct AwdlWinState cad_win;
static struct Selection cad_sel;
static uint8_t cad_win_state;
static bool cad_have_sel;
static volatile uint32_t cad_ts_off32;

/* Published snapshot consumed by status/log code. */
static portMUX_TYPE cad_pub_mux = portMUX_INITIALIZER_UNLOCKED;
static awdl_cadence_status_t cad_pub;

static esp_err_t cad_send_mif(void)
{
    if (cad_sel.idx < 0 || cad_instance[0] == '\0') {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t frame[AWDL_MIF_MAX];
    struct AwdlMifParams m;
    memset(&m, 0, sizeof(m));
    const int64_t now_us = esp_timer_get_time();
    m.src = cad_own_mac;
    m.master = cad_sel.addr;
    m.instance = cad_instance;
    m.tsf_us = (uint32_t)now_us;
    m.metric = cad_sel.metric;
    m.master_counter = cad_sel.master_counter;
    m.have_window = true;
    m.rx_now_us = (uint32_t)(now_us - (int64_t)cad_ts_off32);
    m.phase_us = (uint32_t)cad_sel.mean;
    m.cur_aw_seq = cad_sel.cur_aw_seq;
    const size_t length = awdl_build_mif(frame, sizeof(frame), &m);
    if (length == 0 || length > sizeof(frame)) {
        return ESP_ERR_INVALID_SIZE;
    }
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
    awdl_txseq_lock();
    const uint16_t wifi_sequence = awdl_txseq_next_wifi();
#else
    static uint16_t legacy_wifi_sequence;
    const uint16_t wifi_sequence = legacy_wifi_sequence++;
#endif
    frame[22] = (uint8_t)(wifi_sequence & 0xffu);
    frame[23] = (uint8_t)(wifi_sequence >> 8);
    const esp_err_t result = esp_wifi_80211_tx(WIFI_IF_STA, frame, (int)length, false);
#if CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE
    awdl_txseq_unlock();
#endif
    return result;
}

static struct AwdlPeer *cad_master_row(const uint8_t *addr)
{
    return awdl_peer_row(&cad_peers, addr);
}

static struct AwdlSrc *cad_src_row(const uint8_t *mac, uint32_t now_ms)
{
    return awdl_src_row(&cad_srcs, mac, now_ms);
}

static void cad_update_chanseq(const uint8_t *src, const uint8_t slot[16])
{
    struct AwdlPeer *m = cad_master_row(src);
    memcpy(m->chseq, slot, 16);
    m->have_chseq = true;
}

static bool cad_handle_sync(const struct AwdlActionHdr *h,
                            const struct AwdlSyncParams *sy,
                            uint32_t rx_ts, int64_t rx_now_us,
                            uint32_t *skip_counter, uint32_t *gauge_counter)
{
    const uint8_t *master = sy->master;
    int64_t offset = (int64_t)((rx_ts - h->phy_tx) & (uint32_t)(AWC_US - 1));
    const uint16_t aw_seq_raw = sy->aw_seq;
    const int si = (h->subtype == AWDL_SUBTYPE_PSF) ? 0
                 : ((h->subtype == AWDL_SUBTYPE_MIF) ? 1 : -1);
    const uint32_t now_ms = (uint32_t)(rx_now_us / 1000);

    struct AwdlPeer *m = cad_master_row(master);
    if (m->last_ms != 0) {
        const uint32_t gap = now_ms - m->last_ms;
        if (gap > m->gap_max) {
            m->gap_max = gap;
        }
        m->gap_sum += gap;
        m->gap_n++;
    }
    m->last_ms = now_ms;
    m->last_aw_seq = sy->aw_seq;
    m->last_aw_ts = rx_ts;
    m->frames++;
    m->off[m->pos] = offset;
    m->pos = (uint8_t)((m->pos + 1) % 16);
    if (m->n < 16) {
        m->n++;
    }

    struct AwdlSrc *sp = cad_src_row(h->src, now_ms);
    sp->last_ms = now_ms;

    /* Upstream feeds only PSF into the gauge.  In this isolated lab the iPhone
     * emits MIF and PSF with the same phy_tx/aw_seq timing (upstream measured
     * a -9 us MIF-vs-PSF bias) but PSF is sparse: only 2 PSFs in the first 5 s
     * after the share sheet opens, versus dozens of MIFs.  Feed both valid
     * sync subtypes so the gauge/PLL can lock during the first connection
     * instead of 10-15 s later; no other timing constant changes. */
    if (si < 0) {
        return false;
    }

    const uint32_t gph = ga_on_frame(&cad_gauge, h->src, rx_ts, h->phy_tx,
                                     aw_seq_raw);
    if (gph == GA_NONE) {
        (*skip_counter)++;
        (*gauge_counter)++;
        return false;
    }
    offset = (int64_t)gph;
    double innovation = 0.0;
    const int pll_result = awdl_pll_feed(&cad_pll, offset, rx_ts, &innovation);
    if (pll_result != AWDL_PLL_SEEDED) {
        awdl_src_add(sp, innovation);
    }
    (*gauge_counter)++;
    return true;
}

static void cad_handle_election(const struct AwdlElection *e, uint32_t now_ms)
{
    (void)now_ms;
    struct AwdlPeer *m = cad_master_row(e->master);
    if (e->have_counter) {
        m->master_counter = e->counter;
    }
    if (e->metric != 0) {
        m->metric = e->metric;
    }
    m->have_election = true;
}

static void cad_process_action(const cad_raw_t *raw, uint32_t *psf, uint32_t *mif,
                               uint32_t *skip_counter, uint32_t *gauge_counter)
{
    struct AwdlActionHdr h;
    if (!awdl_parse_action(raw->data, raw->length, &h)) {
        return;
    }
    if (memcmp(h.src, cad_own_mac, 6) == 0) {
        return;
    }
    cad_ts_off32 = (uint32_t)(raw->rx_now_us - (int64_t)raw->rx_ts);
    if (h.subtype == AWDL_SUBTYPE_PSF) {
        (*psf)++;
    } else if (h.subtype == AWDL_SUBTYPE_MIF) {
        (*mif)++;
    }

    const uint8_t *cur = h.tlv;
    struct AwdlTlv t;
    while (awdl_tlv_next(&cur, h.tlv_end, &t)) {
        switch (t.tag) {
        case TLV_SYNC_PARAMS: {
            struct AwdlSyncParams sy;
            if (awdl_parse_sync(&t, &sy)) {
                (void)cad_handle_sync(&h, &sy, raw->rx_ts, raw->rx_now_us,
                                      skip_counter, gauge_counter);
            }
            break;
        }
        case TLV_ELECTION_PARAMS: {
            struct AwdlElection e;
            if (awdl_parse_election_v1(&t, &e)) {
                cad_handle_election(&e, (uint32_t)(raw->rx_now_us / 1000));
            }
            break;
        }
        case TLV_ELECTION_V2: {
            struct AwdlElection e;
            if (awdl_parse_election_v2(&t, &e)) {
                cad_handle_election(&e, (uint32_t)(raw->rx_now_us / 1000));
            }
            break;
        }
        case TLV_CHAN_SEQ: {
            struct AwdlChanSeq cs;
            if (awdl_parse_chanseq(&t, &cs)) {
                cad_update_chanseq(h.src, cs.slot);
            }
            break;
        }
        default:
            break;
        }
    }
}

static void cad_elect_and_publish(uint32_t rx_now, awdl_cadence_status_t *st)
{
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    struct ElectCand cnd[AWDL_PEERS];
    memset(cnd, 0, sizeof(cnd));
    for (int i = 0; i < AWDL_PEERS; ++i) {
        const struct AwdlPeer *p = &cad_peers.row[i];
        cnd[i].used = p->used;
        memcpy(cnd[i].addr, p->addr, 6);
        cnd[i].n = p->n;
        cnd[i].metric = p->metric;
        cnd[i].last_ms = p->last_ms;
        cnd[i].gap_avg = p->gap_n ? (p->gap_sum / p->gap_n) : 0xffffffffu;
        float mean = 0.0f;
        float stdev = 0.0f;
        phase_stats_raw(p->off, p->n, &mean, &stdev);
        cnd[i].stdev = stdev;
        cnd[i].untrusted = ga_rebase_of(&cad_gauge, p->addr) >= 4;
    }
    const struct ElectResult er = elect_choose(cnd, AWDL_PEERS, now_ms,
                                               cad_own_mac, cad_sel.addr,
                                               cad_have_sel);
    struct Selection s = cad_sel;
    if (er.chosen >= 0) {
        const struct AwdlPeer *row = &cad_peers.row[er.chosen];
        memcpy(cad_sel.addr, row->addr, 6);
        cad_have_sel = true;
        s.idx = er.chosen;
        s.count = er.count;
        memcpy(s.addr, row->addr, 6);
        s.metric = row->metric;
        s.master_counter = row->master_counter;
        s.have_election = row->have_election;
        s.wander = (float)cad_pll.wander;
        s.resid_rms = (float)sqrt(cad_pll.resid);
        s.drift_ppm = (float)(cad_pll.freq * 1e6);
        s.pll_n = cad_pll.n;
        double predicted = cad_pll.phase +
            cad_pll.freq * (double)(uint32_t)(rx_now - cad_pll.tlast);
        predicted = fmod(predicted, (double)AWC_US);
        if (predicted < 0.0) {
            predicted += AWC_US;
        }
        s.mean = (float)predicted;
        s.cur_aw_seq = (uint16_t)(row->last_aw_seq +
            (uint32_t)(rx_now - row->last_aw_ts) / (uint32_t)AW_US);

        const uint16_t mask = row->have_chseq
            ? awdl_chanseq_mask_of(row->chseq, PROBE_CHANNEL) : 0;
        struct AwdlWinState nw = cad_win;
        nw.phase = cad_pll.phase;
        nw.freq = cad_pll.freq;
        nw.tlast = cad_pll.tlast;
        nw.have_lock = true;
        nw.meas_mask = 0;
        nw.chanseq_mask = mask;
        if (mask != 0) {
            nw.ch6_mask = mask;
            nw.ch6_slot = (int8_t)awdl_chanseq_first_of(row->chseq, PROBE_CHANNEL);
            nw.lock_rx = rx_now;
        } else {
            nw.ch6_mask = 0;
            nw.ch6_slot = AWDL_SLOT_NONE;
        }
        cad_win_state = awdl_winstate_next(cad_win_state, mask != 0, mask,
                                           rx_now, nw.lock_rx, CAD_COAST_MAX_US);
        nw.state = cad_win_state;
        cad_win = nw;
    } else {
        cad_win_state = awdl_winstate_next(cad_win_state, false,
                                           cad_win.ch6_mask, rx_now,
                                           cad_win.lock_rx, CAD_COAST_MAX_US);
        cad_win.state = cad_win_state;
        cad_win.have_lock = false;
    }
    cad_sel = s;
    st->have_selection = (er.chosen >= 0);
    st->selected_idx = s.idx;
    memcpy(st->selected_addr, s.addr, 6);
    st->cur_aw_seq = s.cur_aw_seq;
    st->master_counter = s.master_counter;
    st->have_lock = cad_win.have_lock && cad_win.ch6_mask != 0;
    st->ch6_mask = cad_win.ch6_mask;
    st->chanseq_mask = cad_win.chanseq_mask;
    st->ch6_slot = cad_win.ch6_slot;
    st->pll_locked = awdl_pll_locked(&cad_pll);
    st->pll_n = cad_pll.n;
    st->pll_outliers = cad_pll.n_out;
    st->pll_n_relock = cad_pll.n_relock;
    st->drift_ppm = (float)(cad_pll.freq * 1e6);
    st->wander_us = (float)cad_pll.wander;
}

static void cad_task(void *arg)
{
    (void)arg;
    int64_t last_logged_run = -1;
    uint16_t cad_wifi_seq = 0;
    uint16_t cad_awdl_seq = 0;
    for (;;) {
        bool did_work = false;
        while (cad_ring_tail != cad_ring_head) {
            const uint32_t tail = cad_ring_tail;
            cad_raw_t *raw = &cad_ring[tail];
            struct AwdlWinState win_snap;
            struct Selection sel_snap;
            (void)win_snap;
            (void)sel_snap;
            awdl_cadence_status_t st;
            awdl_cadence_get_status(&st);
            cad_process_action(raw, &st.rx_psf, &st.rx_mif,
                               &st.gauge_skip, &st.gauge_frames);
            st.rx_actions++;
            cad_ring_tail = (tail + 1) % CAD_RING_SLOTS;
            did_work = true;
            portENTER_CRITICAL(&cad_pub_mux);
            cad_pub = st;
            portEXIT_CRITICAL(&cad_pub_mux);
        }

        const int64_t now_us = esp_timer_get_time();
        const uint32_t rx_now = (uint32_t)(now_us - (int64_t)cad_ts_off32);
        awdl_cadence_status_t st;
        awdl_cadence_get_status(&st);
        st.gauge_locked = cad_gauge.locked;
        st.pll_locked = awdl_pll_locked(&cad_pll);

        if (awdl_tick_elect_due(&cad_tick, now_us)) {
            cad_elect_and_publish(rx_now, &st);
        }

        struct AwdlTickIn in;
        memset(&in, 0, sizeof(in));
        in.now_us = now_us;
        in.have_lock = cad_win.have_lock;
        in.ch6_mask = cad_win.ch6_mask;
        in.master_ok = st.have_selection && st.pll_locked && st.gauge_locked;
        if (cad_win.have_lock) {
            struct AwdlPll p;
            awdl_pll_init(&p);
            p.phase = cad_win.phase;
            p.freq = cad_win.freq;
            p.tlast = cad_win.tlast;
            in.phase_us = awdl_pll_cycle_phase(&p, rx_now);
        }
        struct AwdlTickOut out;
        awdl_tick_step(&cad_tick, &in, &out);
        if (out.do_mif) {
            st.tick_mif++;
            st.last_mif_us = now_us;
            const esp_err_t mif_result = cad_send_mif();
            if (mif_result == ESP_OK) {
                st.mif_tx_ok++;
            } else {
                st.mif_tx_err++;
                st.last_mif_err = (int32_t)mif_result;
            }
            if (cad_tick.run_open_us != last_logged_run) {
                last_logged_run = cad_tick.run_open_us;
                ESP_LOGI(TAG, "AWDL-CADENCE-MIF actual_us=%" PRId64
                              " run_open_us=%" PRId64 " late_us=%" PRId64
                              " mask=0x%04x sel_idx=%d seq=%u n_mif=%lu late=%lu "
                              "served=%lu/%lu tx=%s",
                         now_us, cad_tick.run_open_us, now_us - cad_tick.run_open_us,
                         (unsigned)cad_win.ch6_mask, cad_sel.idx,
                         (unsigned)cad_sel.cur_aw_seq,
                         (unsigned long)cad_tick.n_mif,
                         (unsigned long)cad_tick.n_mif_late,
                         (unsigned long)cad_tick.win_served,
                         (unsigned long)cad_tick.win_total,
                         esp_err_to_name(mif_result));
            } else if (mif_result != ESP_OK) {
                ESP_LOGW(TAG, "AWDL-CADENCE-MIF-ERR result=%s",
                         esp_err_to_name(mif_result));
            }
        }
        if (out.do_announce) {
            const esp_err_t announce_result = awdl_echo_send_announcement();
            if (announce_result != ESP_OK) {
                ESP_LOGW(TAG, "AWDL-CADENCE-ANNOUNCE err=%s",
                         esp_err_to_name(announce_result));
            }
        }
        if (out.drain_max != 0) {
            size_t budget = out.drain_max;
            while (budget > 0 && esp_timer_get_time() < out.drain_until_us) {
                const size_t flushed = awdl_netif_flush_tx(cad_own_mac, &cad_wifi_seq,
                                                           &cad_awdl_seq, 1);
                if (flushed == 0) {
                    break;
                }
                st.drain_frames += (uint32_t)flushed;
                st.drain_calls++;
                budget -= flushed;
            }
        }
        st.gauge_locked = cad_gauge.locked;
        st.gauge_health = (uint32_t)ga_health(&cad_gauge);
        st.gauge_rate_ppb = cad_gauge.c_rate;
        st.tick_mif_late = cad_tick.n_mif_late;
        st.tick_late_us_max = cad_tick.late_wake_us_max;
        st.tick_runs = cad_tick.win_total;
        st.tick_runs_served = cad_tick.win_served;
        st.next_wake_us = out.next_wake_us;
        st.peers_used = 0;
        for (int i = 0; i < AWDL_PEERS; ++i) {
            if (cad_peers.row[i].used) {
                st.peers_used++;
            }
        }
        st.pll_locked = awdl_pll_locked(&cad_pll);
        st.pll_n = cad_pll.n;
        st.pll_outliers = cad_pll.n_out;
        st.pll_n_relock = cad_pll.n_relock;
        st.wander_us = (float)cad_pll.wander;
        st.drift_ppm = (float)(cad_pll.freq * 1e6);
        portENTER_CRITICAL(&cad_pub_mux);
        cad_pub = st;
        portEXIT_CRITICAL(&cad_pub_mux);

        int64_t sleep_us = out.next_wake_us - esp_timer_get_time();
        if (sleep_us > 20000) {
            sleep_us = 20000;
        }
        if (sleep_us < 1000) {
            sleep_us = 1000;
        }
        TickType_t ticks = (TickType_t)((sleep_us + 999) / 1000);
        if (!did_work) {
            ulTaskNotifyTake(pdTRUE, ticks);
        } else {
            ulTaskNotifyTake(pdTRUE, 1);
        }
    }
}

bool awdl_cadence_started(void)
{
    return cad_started;
}

bool awdl_cadence_ready(void)
{
    awdl_cadence_status_t st;
    awdl_cadence_get_status(&st);
    return st.started && st.have_selection && st.have_lock &&
           st.pll_locked && st.gauge_locked;
}

esp_err_t awdl_cadence_start(const uint8_t own_mac[6], const char *instance)
{
    if (cad_started) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!own_mac || !instance || strlen(instance) != 12) {
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(cad_own_mac, own_mac, 6);
    memcpy(cad_instance, instance, 12);
    cad_instance[12] = '\0';
    cad_ring = (cad_raw_t *)heap_caps_malloc(sizeof(cad_raw_t) * CAD_RING_SLOTS,
                                             MALLOC_CAP_SPIRAM);
    if (cad_ring == NULL) {
        cad_ring = (cad_raw_t *)heap_caps_malloc(sizeof(cad_raw_t) * CAD_RING_SLOTS,
                                                 MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (cad_ring == NULL) {
        return ESP_ERR_NO_MEM;
    }
    awdl_peer_table_init(&cad_peers);
    awdl_src_table_init(&cad_srcs);
    ga_reset(&cad_gauge);
    awdl_pll_init(&cad_pll);
    awdl_winstate_init(&cad_win);
    awdl_tick_init(&cad_tick, NULL);
    memset(&cad_sel, 0, sizeof(cad_sel));
    cad_sel.idx = -1;
    cad_win_state = AWDL_WS_VOID;
    cad_have_sel = false;
    memset(&cad_pub, 0, sizeof(cad_pub));
    cad_pub.started = true;
    cad_pub.selected_idx = -1;
    cad_ts_off32 = (uint32_t)esp_timer_get_time();
    cad_started = true;
    if (xTaskCreate(cad_task, "awdl_cadence", CAD_TASK_STACK, NULL,
                    CAD_TASK_PRIORITY, &cad_task_handle) != pdPASS) {
        cad_started = false;
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "AWDL-CADENCE-V2 ready mode=hybrid-fallback mif_period_us=%u elect_period_us=%u "
                  "instance=%s",
             (unsigned)cad_tick.cfg.mif_period_us, (unsigned)cad_tick.cfg.elect_period_us,
             cad_instance);
    return ESP_OK;
}

void awdl_cadence_notify_tx(void)
{
    if (cad_task_handle) {
        xTaskNotifyGive(cad_task_handle);
    }
}

void awdl_cadence_observe_action(const uint8_t *frame, size_t length, int rssi,
                                 uint32_t rx_ts, int64_t rx_now_us)
{
    if (!cad_started || !frame || length < AWDL_ACTION_HDR_LEN ||
        frame[0] != 0xd0 ||
        memcmp(&frame[24], APPLE_VENDOR, 4) != 0) {
        return;
    }
    const uint32_t head = cad_ring_head;
    const uint32_t next = (head + 1) % CAD_RING_SLOTS;
    if (next == cad_ring_tail) {
        cad_ring_drops++;
        return;
    }
    cad_raw_t *slot = &cad_ring[head];
    slot->length = (uint16_t)(length > CAD_SNAP_LEN ? CAD_SNAP_LEN : length);
    slot->rssi = (int8_t)rssi;
    slot->rx_ts = rx_ts;
    slot->rx_now_us = rx_now_us;
    memcpy(slot->data, frame, slot->length);
    __sync_synchronize();
    cad_ring_head = next;
    if (cad_task_handle) {
        xTaskNotifyGive(cad_task_handle);
    }
}

void awdl_cadence_get_status(awdl_cadence_status_t *out)
{
    if (!out) {
        return;
    }
    portENTER_CRITICAL(&cad_pub_mux);
    *out = cad_pub;
    portEXIT_CRITICAL(&cad_pub_mux);
    out->rx_drops = cad_ring_drops;
    out->gauge_locked = cad_gauge.locked;
}

void awdl_cadence_log_status(void)
{
    awdl_cadence_status_t st;
    awdl_cadence_get_status(&st);
    ESP_LOGI(TAG, "AWDL-CADENCE-V2 status started=%u gauge_locked=%u health=%lu "
                  "gauge_frames=%lu skip=%lu rate_ppb=%ld pll_locked=%u pll_n=%lu "
                  "pll_out=%lu relock=%lu wander=%.1fus drift=%.1fppm "
                  "sel_idx=%d master=%02x:%02x:%02x:%02x:%02x:%02x seq=%u mcnt=%lu "
                  "have_lock=%u mask=0x%04x slot=%d peers=%lu "
                  "rx_actions=%lu drops=%lu psf=%lu mif=%lu "
                  "tick_mif=%lu late=%lu late_max_us=%lu served=%lu/%lu "
                  "mif_ok=%lu mif_err=%lu last_err=%ld drain=%lu/%lu",
             st.started ? 1u : 0u, st.gauge_locked ? 1u : 0u,
             (unsigned long)st.gauge_health, (unsigned long)st.gauge_frames,
             (unsigned long)st.gauge_skip, (long)st.gauge_rate_ppb,
             st.pll_locked ? 1u : 0u, (unsigned long)st.pll_n,
             (unsigned long)st.pll_outliers, (unsigned long)st.pll_n_relock,
             (double)st.wander_us, (double)st.drift_ppm, st.selected_idx,
             st.selected_addr[0], st.selected_addr[1], st.selected_addr[2],
             st.selected_addr[3], st.selected_addr[4], st.selected_addr[5],
             (unsigned)st.cur_aw_seq, (unsigned long)st.master_counter,
             st.have_lock ? 1u : 0u, (unsigned)st.ch6_mask, (int)st.ch6_slot,
             (unsigned long)st.peers_used, (unsigned long)st.rx_actions,
             (unsigned long)st.rx_drops, (unsigned long)st.rx_psf,
             (unsigned long)st.rx_mif, (unsigned long)st.tick_mif,
             (unsigned long)st.tick_mif_late, (unsigned long)st.tick_late_us_max,
             (unsigned long)st.tick_runs_served, (unsigned long)st.tick_runs,
             (unsigned long)st.mif_tx_ok, (unsigned long)st.mif_tx_err,
             (long)st.last_mif_err, (unsigned long)st.drain_frames,
             (unsigned long)st.drain_calls);
}
