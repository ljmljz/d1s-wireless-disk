#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <time.h>
#include <rtthread.h>
#include <ktimer.h>
#include <finsh.h>

#include "airdrop.h"
#include "airdrop_ble.h"
#include "airdrop_mdns.h"
#include "awdl.h"
#include "awdl_frame.h"
#include "platform.h"
#include "webui.h"
#include "opendrop_server.h"
#include "storage.h"
#include "ui.h"
#include "wifi_mgmt.h"

#if defined(RTL8822CS_DRIVER)
#include "rtl8822cs_devourer.h"
#include "rtl8822cs_os.h"
#include "rtl8822cs_bt_melis.h"
#include "rtl8822cs_sdio_melis.h"
#define RTL_WIFI_CHIP_NAME        "RTL8822CS"
#define RTL_WIFI_DEFAULT_PID      0x0000
#define RTL_WIFI_DEFAULT_PID_STR  "0000"
#define RTL_WIFI_DEFAULT_BT_FW    "/mnt/D/rtl8822cs_fw.bin"
#define RTL_WIFI_BT_ROM_VERSION   0
/* Keep the shared AirDrop application logic on the selected driver's API. */
#define rtl8822cu_dev                    rtl8822cs_dev
#define rtl8822cu_dev_config             rtl8822cs_dev_config
#define rtl8822cu_dev_info               rtl8822cs_dev_info
#define rtl8822cu_dev_rx_timing          rtl8822cs_dev_rx_timing
#define rtl8822cu_dev_tx_report_stats    rtl8822cs_dev_tx_report_stats
#define rtl8822cu_dev_open               rtl8822cs_dev_open
#define rtl8822cu_dev_close              rtl8822cs_dev_close
#define rtl8822cu_dev_bind_raw           rtl8822cs_dev_bind_raw
#define rtl8822cu_dev_poll               rtl8822cs_dev_poll
#define rtl8822cu_dev_set_rx             rtl8822cs_dev_set_rx
#define rtl8822cu_dev_rx_dropped         rtl8822cs_dev_rx_dropped
#define rtl8822cu_dev_get_info           rtl8822cs_dev_get_info
#define rtl8822cu_dev_get_mac            rtl8822cs_dev_get_mac
#define rtl8822cu_dev_get_tsf            rtl8822cs_dev_get_tsf
#define rtl8822cu_dev_set_channel        rtl8822cs_dev_set_channel
#define rtl8822cu_dev_tx_frame           rtl8822cs_dev_tx_frame
#define rtl8822cu_dev_tx_frames          rtl8822cs_dev_tx_frames
#define rtl8822cu_dev_tx_inflight        rtl8822cs_dev_tx_inflight
#define rtl8822cu_dev_tx_stats           rtl8822cs_dev_tx_stats
#define rtl8822cu_dev_rx_agg_stats       rtl8822cs_dev_rx_agg_stats
#define rtl8822cu_dev_rx_timing_stats    rtl8822cs_dev_rx_timing_stats
#define rtl8822cu_dev_set_rx_data_filter rtl8822cs_dev_set_rx_data_filter
#define rtl8822cu_dev_get_cca            rtl8822cs_dev_get_cca
#define rtl8822cu_dev_set_cca            rtl8822cs_dev_set_cca
#define rtl8822cu_dev_set_tx_power_offset rtl8822cs_dev_set_tx_power_offset
#define rtl8822cu_dev_set_ack_responder  rtl8822cs_dev_set_ack_responder
#define rtl8822cu_dev_bt_coex_shared     rtl8822cs_dev_bt_coex_shared
#define rtl8822cu_dev_set_ampdu_mode     rtl8822cs_dev_set_ampdu_mode
#define rtl8822cu_dev_set_mac_loopback   rtl8822cs_dev_set_mac_loopback
#define rtl8822cu_dev_read_reg32         rtl8822cs_dev_read_reg32
#define rtl8822cu_dev_rx_err_stats       rtl8822cs_dev_rx_err_stats
#define rtl8822cu_dev_accept_block_ack   rtl8822cs_dev_accept_block_ack
#define rtl8822cu_bt_melis               rtl8822cs_bt_melis
#define rtl8822cu_bt_melis_config        rtl8822cs_bt_melis_config
#define rtl8822cu_bt_melis_open          rtl8822cs_bt_melis_open
#define rtl8822cu_bt_melis_close         rtl8822cs_bt_melis_close
#define rtl8822cu_bt_melis_fw_loaded     rtl8822cs_bt_melis_fw_loaded
#define rtl8822cu_bt_melis_fw_status     rtl8822cs_bt_melis_fw_status
#define rtl8822cu_bt_melis_hci_ops       rtl8822cs_bt_melis_hci_ops
#define rtl8822cu_usb_melis_init         rtl8822cs_sdio_melis_init
#define rtl8822cu_usb_melis_wifi_present rtl8822cs_sdio_melis_wifi_present
#define rtl8822cu_usb_melis_bt_present   rtl8822cs_sdio_melis_bt_present
#define rtl8822cu_usb_melis_reset        rtl8822cs_sdio_melis_reset
#elif defined(RTL8852CU_DRIVER)
#include "rtl8852cu_devourer.h"
#include "rtl8852cu_os.h"
#include "rtl8852cu_bt_melis.h"
#include "rtl8852cu_usb_melis.h"
#define RTL_WIFI_CHIP_NAME        "RTL8852CU"
#define RTL_WIFI_DEFAULT_PID      0xc85a
#define RTL_WIFI_DEFAULT_PID_STR  "c85a"
#define RTL_WIFI_DEFAULT_BT_FW    "/mnt/D/rtl8852cu_fw_v2.bin"
#define RTL_WIFI_BT_ROM_VERSION   0
/* Keep the shared AirDrop application logic on the selected driver's API. */
#define rtl8822cu_dev                    rtl8852cu_dev
#define rtl8822cu_dev_config             rtl8852cu_dev_config
#define rtl8822cu_dev_info               rtl8852cu_dev_info
#define rtl8822cu_dev_rx_timing          rtl8852cu_dev_rx_timing
#define rtl8822cu_dev_tx_report_stats    rtl8852cu_dev_tx_report_stats
#define rtl8822cu_dev_open               rtl8852cu_dev_open
#define rtl8822cu_dev_close              rtl8852cu_dev_close
#define rtl8822cu_dev_bind_raw           rtl8852cu_dev_bind_raw
#define rtl8822cu_dev_poll               rtl8852cu_dev_poll
#define rtl8822cu_dev_set_rx             rtl8852cu_dev_set_rx
#define rtl8822cu_dev_rx_dropped         rtl8852cu_dev_rx_dropped
#define rtl8822cu_dev_get_info           rtl8852cu_dev_get_info
#define rtl8822cu_dev_get_mac            rtl8852cu_dev_get_mac
#define rtl8822cu_dev_get_tsf            rtl8852cu_dev_get_tsf
#define rtl8822cu_dev_set_channel        rtl8852cu_dev_set_channel
#define rtl8822cu_dev_tx_frame           rtl8852cu_dev_tx_frame
#define rtl8822cu_dev_tx_frames          rtl8852cu_dev_tx_frames
#define rtl8822cu_dev_tx_inflight        rtl8852cu_dev_tx_inflight
#define rtl8822cu_dev_tx_stats           rtl8852cu_dev_tx_stats
#define rtl8822cu_dev_rx_agg_stats       rtl8852cu_dev_rx_agg_stats
#define rtl8822cu_dev_rx_timing_stats    rtl8852cu_dev_rx_timing_stats
#define rtl8822cu_dev_set_rx_data_filter rtl8852cu_dev_set_rx_data_filter
#define rtl8822cu_dev_get_cca            rtl8852cu_dev_get_cca
#define rtl8822cu_dev_set_cca            rtl8852cu_dev_set_cca
#define rtl8822cu_dev_set_tx_power_offset rtl8852cu_dev_set_tx_power_offset
#define rtl8822cu_dev_set_ack_responder  rtl8852cu_dev_set_ack_responder
#define rtl8822cu_dev_bt_coex_shared     rtl8852cu_dev_bt_coex_shared
#define rtl8822cu_dev_set_ampdu_mode     rtl8852cu_dev_set_ampdu_mode
#define rtl8822cu_dev_set_mac_loopback   rtl8852cu_dev_set_mac_loopback
#define rtl8822cu_dev_read_reg32         rtl8852cu_dev_read_reg32
#define rtl8822cu_bt_melis               rtl8852cu_bt_melis
#define rtl8822cu_bt_melis_config        rtl8852cu_bt_melis_config
#define rtl8822cu_bt_melis_open          rtl8852cu_bt_melis_open
#define rtl8822cu_bt_melis_close         rtl8852cu_bt_melis_close
#define rtl8822cu_bt_melis_fw_loaded     rtl8852cu_bt_melis_fw_loaded
#define rtl8822cu_bt_melis_fw_status     rtl8852cu_bt_melis_fw_status
#define rtl8822cu_bt_melis_hci_ops       rtl8852cu_bt_melis_hci_ops
#define rtl8822cu_usb_melis_init         rtl8852cu_usb_melis_init
#define rtl8822cu_usb_melis_wifi_present rtl8852cu_usb_melis_wifi_present
#define rtl8822cu_usb_melis_bt_present   rtl8852cu_usb_melis_bt_present
#define rtl8822cu_usb_melis_reset        rtl8852cu_usb_melis_reset
#else
#include "rtl8822cu_devourer.h"
#include "rtl8822cu_os.h"
#include "rtl8822cu_bt_melis.h"
#include "rtl8822cu_usb_melis.h"
#define RTL_WIFI_CHIP_NAME        "RTL8822CU"
#define RTL_WIFI_DEFAULT_PID      0xc82c
#define RTL_WIFI_DEFAULT_PID_STR  "c82c"
#define RTL_WIFI_DEFAULT_BT_FW    "/mnt/D/rtl8822cu_fw.bin"
#define RTL_WIFI_BT_ROM_VERSION   3
#endif
#include "awdl_bridge.h"
#include "mdns_responder.h"
#include "awdl_window.h"
#include "awdl_sched.h"
#include "awdl_ba.h"
#include "awdl_rx_reorder.h"
#include "board_led.h"
#include "bt_ble.h"

static volatile int g_stop;
static struct rt_event g_io_ready;

static void notify_io(void)
{
    rt_event_send(&g_io_ready, 1u);
}

static const char *env_get(const char *name)
{
    (void)name;
    return NULL;
}


static int webui_get_peers(struct webui_peer *out, int max)
{
    struct airdrop_mdns_peer peers[AIRDROP_MDNS_PEERS_MAX];
    int n = airdrop_mdns_get_peers(peers, AIRDROP_MDNS_PEERS_MAX);
    if (n > max)
        n = max;
    for (int i = 0; i < n; i++) {
        memcpy(out[i].addr, peers[i].addr, 6);
        snprintf(out[i].name, sizeof(out[i].name), "%s", peers[i].instance);
        out[i].port = peers[i].port ? peers[i].port : 8771;
        out[i].rssi = 0;
    }
    return n;
}

static int webui_on_send(const uint8_t peer[6], const char *name,
                         const void *data, size_t len)
{
    return airdrop_send_file(peer, platform_airdrop_port(), name, data, len);
}

static int webui_on_send_path(const uint8_t peer[6], const char *name,
                              const char *path, uint64_t size)
{
    return airdrop_send_file_path(peer, platform_airdrop_port(), name, path,
                                  size);
}

static const struct webui_callbacks k_webui_cb = {
    .get_peers = webui_get_peers,
    .on_send = webui_on_send,
    .on_send_path = webui_on_send_path,
};

static bool g_dump_rx;
static struct awdl_bridge *g_bridge;
static struct mdns_responder *g_mdns;
static struct rtl8822cu_dev *g_radio;
static const uint8_t k_awdl_self_mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
static uint64_t g_rx_data_frames, g_rx_data_bytes, g_rx_agg_frames;
static uint64_t g_rx_rate_hist[512];
static uint64_t g_rx_rate_retry_hist[512];
static uint64_t g_rx_bw_hist[4], g_rx_bw_retry_hist[4];
static uint64_t g_rx_retry_frames;
static uint64_t g_rx_retry_agg, g_rx_retry_single, g_rx_retry_amsdu;
static uint64_t g_rx_mgmt_other, g_rx_ctrl_frames;
static uint16_t g_rx_last_rate;
static uint8_t g_rx_last_bw;
static uint16_t g_ba_seq;
struct rx_ba_req_state {
    bool valid;
    uint8_t peer[6];
    uint8_t token;
    uint16_t ssn;
    uint16_t window;
};
static struct rx_ba_req_state g_rx_ba_req[AWDL_RX_REORDER_TIDS];
static uint64_t g_tx_frames, g_tx_fail;
static uint32_t g_tx_bars;
static uint64_t g_tx_qos_frames, g_tx_plain_frames, g_tx_ba_off_frames;
static uint32_t g_tx_ba_starts, g_tx_delba_idle, g_tx_delba_rx;
static uint64_t g_rx_active_until_us;
static uint64_t g_peer_rx_until_us, g_peer_rx_events, g_tx_present_us;
static uint64_t g_open_us, g_sched_open_us, g_txopen_us, g_active_ext_us, g_loop_last_us;
static bool g_rx_ba_enable = true;
static bool g_rx_amsdu_enable = true;
static bool g_rx_reorder_enable = true;
#define TX_AMPDU_MAX 64 /* match iPhone's 64-frame BlockAck window */
static bool g_tx_ampdu_enable;
static bool g_tx_ba_hw_on;
static struct awdl_ba_tx g_tx_ba;
static bool g_tx_ba_inited;
static uint8_t g_tx_ba_peer[6];
/* When a manual send (asend) is active, lock the AWDL scheduler preference to
 * that peer so stray data frames from another AWDL peer (e.g. a PC nekodrop
 * probing the board) cannot flip the TX-slot schedule to the wrong device.
 * With multiple AWDL peers, following the wrong peer's 15/16 slot map makes
 * the board transmit while the transfer target is off-channel, causing peer
 * DELBA storms and TCP resets. */
static bool g_prefer_locked;
static uint8_t g_prefer_lock_mac[6];
/* Per-action-frame AWDL scheduler dumps ([diag] seqchg/tlv4/tlv18/tlv24) are
 * extremely chatty with more than one AWDL peer (peer alternation makes every
 * action frame "changed"), and stderr to the 115200 UART blocks the main loop
 * for milliseconds per line. Keep them off the hot path by default. */
static bool g_log_diag;
static uint64_t g_rx_amsdu_frames;
static uint64_t g_rx_any_frames, g_rx_action_frames;
/* TX feedback observed on air: peer BlockAck (0x94) bitmaps show how many
 * MPDUs the receiver acknowledged per aggregate, i.e. whether the Kestrel
 * MAC actually formed A-MPDUs; plain ACKs (0xd4) indicate single MPDUs. */
static uint64_t g_rx_ba_frames, g_rx_ba_bits_sum, g_rx_ba_bits_max;
static uint64_t g_rx_ba_zero_bits, g_rx_ba_span_bits, g_rx_ba_holes_max;
uint64_t g_bridge_data_frames, g_bridge_ck_ok, g_bridge_ck_bad;
uint32_t g_bridge_ck_lastbad_seq;
uint64_t g_bridge_seq_gap_events, g_bridge_seq_dup_events;
uint32_t g_bridge_seq_next, g_bridge_seq_lastgap;
uint8_t g_bridge_seq_valid;
static uint32_t g_tx_qos_first_seq, g_tx_qos_last_seq, g_tx_qos_seq_count;
static uint32_t g_tx_qos_seq_bad;
static int32_t g_ba_ssn_behind_min = 99999, g_ba_ssn_behind_max = -99999;
static int64_t g_ba_ssn_behind_sum;
static uint64_t g_ba_ssn_deep;
static uint64_t g_rx_ack_frames;
static uint64_t g_rx_open_frames, g_rx_closed_frames, g_rx_slot_hist[16];
static uint64_t g_poll_calls, g_poll_frames, g_poll_us;
static uint32_t g_rxdma_st0, g_rxpkt0;
static int g_rxdma0_ok;
static uint64_t g_busy_until_us;
static uint64_t g_tx_us, g_tx_batches, g_txq_wait_max_us;
static uint64_t g_bridge_calls, g_bridge_ok, g_bridge_fail, g_bridge_us;
static uint64_t g_tap_poll_us, g_tap_tx_frames;
/* Per-loop main-thread profiling accumulators (printed once at upload end). */
static uint64_t g_prof_tsf_us, g_prof_sched_us, g_prof_flush_us;
static uint64_t g_prof_reorder_us, g_prof_mdns_us, g_prof_airdrop_us;
static uint64_t g_prof_webui_us;
static uint64_t g_rx_foreign;
static uint64_t host_mono_us(void);
static void tx_ba_ensure_peer(const uint8_t peer[6]);

extern volatile uint32_t lwip_ack_wnd_count;
extern volatile uint32_t lwip_ack_wnd_min;
extern volatile uint32_t lwip_ack_wnd_max;
extern volatile uint32_t lwip_ack_wnd_last;
extern volatile uint64_t lwip_ack_wnd_sum;
extern void lwip_tcp_ack_wnd_reset(void);
#if defined(RTL8852CU_DRIVER)
/* Kestrel RX parsing has no Jaguar3 descriptor-abort counters. */
static void devourer_j3_rx_parse_stats(uint64_t *bad, uint64_t *zero,
    uint64_t *bad_bytes, uint32_t *last_off, uint32_t *last_n,
    uint32_t *last_rem, uint32_t *last_dw0)
{
    if (bad) *bad = 0;
    if (zero) *zero = 0;
    if (bad_bytes) *bad_bytes = 0;
    if (last_off) *last_off = 0;
    if (last_n) *last_n = 0;
    if (last_rem) *last_rem = 0;
    if (last_dw0) *last_dw0 = 0;
}
#else
void devourer_j3_rx_parse_stats(uint64_t *bad, uint64_t *zero,
    uint64_t *bad_bytes, uint32_t *last_off, uint32_t *last_n,
    uint32_t *last_rem, uint32_t *last_dw0);
#endif
extern volatile uint32_t lwip_tcp_rx_segs;
extern volatile uint64_t lwip_tcp_rx_bytes;
extern volatile uint32_t lwip_tcp_rx_dup;
extern volatile uint32_t lwip_tcp_rx_oos;
extern volatile uint32_t lwip_tcp_rx_drop;
extern volatile uint32_t lwip_tcp_ack_delay_set;
extern volatile uint32_t lwip_tcp_ack_delay_flush;
extern volatile int lwip_tcp_ack_immediate;
extern volatile uint64_t gcm_diag_ghash_ns;
extern volatile uint64_t gcm_diag_ce_ns;
extern volatile uint64_t gcm_diag_ce_begin_ns;
extern volatile uint64_t gcm_diag_ce_finish_ns;
extern volatile uint64_t gcm_diag_ce_ip_bytes;
extern volatile uint64_t gcm_diag_ip_checks;
extern volatile uint64_t gcm_diag_ip_bad;
extern volatile uint64_t ce_diag_cfg_ns;
extern volatile uint64_t ce_diag_iv_ns;
extern volatile uint64_t ce_diag_csrc_ns;
extern volatile uint64_t ce_diag_cdst_ns;
extern volatile uint64_t ce_diag_ctask_ns;
extern volatile uint64_t ce_diag_start_ns;
extern volatile uint64_t ce_diag_wait_ns;
extern volatile uint64_t ce_diag_inv_ns;
extern volatile uint64_t ce_diag_tail_ns;
extern volatile uint64_t ce_diag_calls;
extern volatile uint64_t gcm_diag_sw_ns;
extern volatile uint64_t gcm_diag_ce_bytes;
extern volatile uint64_t gcm_diag_sw_bytes;
extern volatile uint64_t gcm_diag_updates;
extern void lwip_gcm_diag_reset(void);
extern void lwip_tcp_diag_reset(void);
extern void lwip_tcp_tx_diag(uint32_t out[12]);
extern void lwip_tcp_tx_counters(uint32_t out[8]);
extern void lwip_tcp_tx_rtt(uint32_t out[6]);
#if defined(RTL8852CU_DRIVER)
extern uint64_t g_kestrel_tx_agg_calls, g_kestrel_tx_agg_frames,
                g_kestrel_tx_agg_urbs, g_kestrel_tx_single;
#else
/* Jaguar3 has no Kestrel RX/TX descriptor diagnostic counters. */
static const uint64_t g_kestrel_tx_agg_calls = 0, g_kestrel_tx_agg_frames = 0,
                        g_kestrel_tx_agg_urbs = 0, g_kestrel_tx_single = 0;
#endif
extern uint64_t g_tx_tcp_data_frames, g_tx_tcp_rexmit_frames;
extern uint64_t g_tx_tcp_ck_ok, g_tx_tcp_ck_bad;
extern uint32_t g_tx_tcp_ck_lastbad_seq;
extern uint64_t g_tx_seq_gap_events, g_tx_seq_gap_bytes,
                g_tx_seq_dup_events;
#if defined(RTL8852CU_DRIVER)
extern uint64_t g_kestrel_tcpck_ok, g_kestrel_tcpck_bad;
extern uint32_t g_kestrel_tcpck_lastseq;
extern uint64_t g_kestrel_seq_gap_events, g_kestrel_seq_dup_events;
extern uint32_t g_kestrel_seq_next, g_kestrel_seq_lastgap;
#else
static const uint64_t g_kestrel_tcpck_ok = 0, g_kestrel_tcpck_bad = 0;
static const uint32_t g_kestrel_tcpck_lastseq = 0;
static const uint64_t g_kestrel_seq_gap_events = 0,
                        g_kestrel_seq_dup_events = 0;
#endif
extern volatile uint32_t lwip_tx_fr_seq, lwip_tx_fr_ack, lwip_tx_fr_len,
                        lwip_tx_fr_mismatch;
extern volatile uint32_t lwip_tx_retx_out, lwip_tx_retx_busy;

#define PERF_SAMPLES 64
struct perf_snap {
    unsigned long long ms;
    uint64_t open_us, sched_us, ext_us;
    uint64_t rx_frames, rx_bytes;
    uint64_t brx_calls, brx_fwd, brx_bytes, eth_frames, eth_bytes, eth_bad;
    uint64_t rx_retry, rx_seq_dup, rx_seq_gap, rx_seq_ooo;
    uint64_t tx, tx_drop, tx_coal, tx_pending;
    uint64_t tx_batches, tx_us, txq_wait_max_us;
    uint64_t poll_calls, poll_us, bridge_calls, bridge_us, tap_us;
    uint64_t usb_rx_ok, usb_rx_bytes, usb_rx_timeouts, usb_rx_errs;
    uint64_t crc_errs, icv_errs, crc_data, crc_self, crc_long, tsf_regress;
    uint64_t data_ppdu_hist[8];
    uint64_t signal_count, rssi_sum, snr_count;
    int64_t snr_sum;
    uint32_t rssi_min, rssi_max;
    int32_t snr_min, snr_max;
    uint32_t usb_rx_max_len;
    uint64_t foreign;
    unsigned wakes;
};

struct perf_sample {
    uint32_t dt_ms, open_ms, sched_ms, ext_ms;
    int16_t slots;
    uint16_t tx, drop, coal;
    uint32_t rx_frames, rx_bytes, eth_bytes, eth_frames;
    uint32_t poll_calls, wakes;
    uint8_t busy_pct;
};

#define PERF_TASKS 32
struct perf_task {
    void *tcb;
    void *entry;
    char name[RT_NAME_MAX + 1];
    uint8_t prio;
    rt_tick_t tick;
};

static struct {
    bool active;
    unsigned long long start_ms;
    unsigned long long next_sample_ms;
    int n;
    struct perf_snap start;
    struct perf_snap prev;
    struct perf_sample samples[PERF_SAMPLES];
    rt_tick_t idle_tick_start;
    rt_tick_t prev_idle_ticks;
    bool idle_tick_ok;
    struct perf_task tasks[PERF_TASKS];
    int task_n;
    uint64_t prof_start[7];
} g_perf;

static void perf_snapshot_tasks(void)
{
    g_perf.task_n = 0;
    struct rt_object_information *info =
        rt_object_get_information(RT_Object_Class_Thread);
    if (!info)
        return;
    rt_enter_critical();
    for (rt_list_t *node = info->object_list.next;
         node != &info->object_list && g_perf.task_n < PERF_TASKS;
         node = node->next) {
        struct rt_object *obj =
            rt_list_entry(node, struct rt_object, list);
        rt_thread_t t = (rt_thread_t)obj;
        struct perf_task *pt = &g_perf.tasks[g_perf.task_n++];
        memset(pt, 0, sizeof(*pt));
        pt->tcb = t;
        pt->entry = t->entry;
        pt->prio = t->current_priority;
        pt->tick = t->cputime;
        memcpy(pt->name, t->name, RT_NAME_MAX);
        pt->name[RT_NAME_MAX] = 0;
    }
    rt_exit_critical();
}

static void perf_report_tasks(void)
{
    struct rt_object_information *info =
        rt_object_get_information(RT_Object_Class_Thread);
    if (!info)
        return;
    struct perf_task extra[PERF_TASKS];
    int extra_n = 0;
    rt_tick_t total = 0;
    rt_enter_critical();
    for (rt_list_t *node = info->object_list.next;
         node != &info->object_list; node = node->next) {
        struct rt_object *obj =
            rt_list_entry(node, struct rt_object, list);
        rt_thread_t t = (rt_thread_t)obj;
        rt_tick_t base = 0;
        bool found = false;
        for (int i = 0; i < g_perf.task_n; i++) {
            if (g_perf.tasks[i].tcb == t) {
                base = g_perf.tasks[i].tick;
                found = true;
                break;
            }
        }
        if (!found && extra_n < PERF_TASKS) {
            struct perf_task *e = &extra[extra_n++];
            memset(e, 0, sizeof(*e));
            e->tcb = t;
            e->entry = t->entry;
            e->prio = t->current_priority;
            e->tick = t->cputime;
            memcpy(e->name, t->name, RT_NAME_MAX);
            e->name[RT_NAME_MAX] = 0;
            base = 0;
        }
        rt_tick_t d = t->cputime >= base ? t->cputime - base : 0;
        if (!d)
            continue;
        total += d;
        fprintf(stderr,
                "[perf] task name=%s prio=%u entry=0x%lx cpu_ms=%llu\n",
                t->name, (unsigned)t->current_priority,
                (unsigned long)(uintptr_t)t->entry,
                (unsigned long long)(d * 1000ull / RT_TICK_PER_SECOND));
    }
    rt_exit_critical();
    for (int i = 0; i < extra_n; i++) {
        struct perf_task *e = &extra[i];
        if (!e->tick)
            continue;
        fprintf(stderr,
                "[perf] task+ name=%s prio=%u entry=0x%lx cpu_ms=%llu\n",
                e->name, (unsigned)e->prio,
                (unsigned long)(uintptr_t)e->entry,
                (unsigned long long)(e->tick * 1000ull / RT_TICK_PER_SECOND));
    }
    fprintf(stderr, "[perf] task_total_ms=%llu\n",
            (unsigned long long)(total * 1000ull / RT_TICK_PER_SECOND));
}

static void perf_take(struct perf_snap *s, unsigned long long now_ms,
                      unsigned wakes)
{
    memset(s, 0, sizeof(*s));
    s->ms = now_ms;
    s->open_us = g_open_us;
    s->sched_us = g_sched_open_us;
    s->ext_us = g_active_ext_us;
    s->rx_frames = g_rx_data_frames;
    s->rx_bytes = g_rx_data_bytes;
    if (g_bridge) {
        struct awdl_bridge_rx_stats brx;
        struct awdl_bridge_tx_stats btx;
        awdl_bridge_get_rx_stats(g_bridge, &brx);
        awdl_bridge_get_tx_stats(g_bridge, &btx);
        s->brx_calls = brx.rx_calls;
        s->brx_fwd = brx.rx_forwarded;
        s->brx_bytes = brx.eth_bytes;
        s->eth_frames = brx.eth_frames;
        s->eth_bytes = brx.eth_bytes;
        s->eth_bad = brx.amsdu_bad_subframes;
        s->rx_retry = brx.rx_retry;
        s->rx_seq_dup = brx.rx_seq_dup;
        s->rx_seq_gap = brx.rx_seq_gap;
        s->rx_seq_ooo = brx.rx_seq_ooo;
        s->tx_drop = btx.dropped;
        s->tx_coal = btx.coalesced;
        s->tx_pending = btx.pending;
    }
    s->tx = g_tx_frames;
    s->tx_batches = g_tx_batches;
    s->tx_us = g_tx_us;
    s->txq_wait_max_us = g_txq_wait_max_us;
    s->poll_calls = g_poll_calls;
    s->poll_us = g_poll_us;
    s->bridge_calls = g_bridge_calls;
    s->bridge_us = g_bridge_us;
    s->tap_us = g_tap_poll_us;
    s->wakes = wakes;
    s->foreign = g_rx_foreign;
    if (g_radio) {
        struct rtl8822cu_dev_rx_timing rt;
        if (rtl8822cu_dev_rx_timing_stats(g_radio, &rt) == 0) {
            s->usb_rx_ok = rt.usb_rx_ok;
            s->usb_rx_bytes = rt.usb_rx_bytes;
            s->usb_rx_timeouts = rt.usb_rx_timeouts;
            s->usb_rx_errs = rt.usb_rx_errs;
            s->usb_rx_max_len = rt.usb_rx_max_len;
            s->crc_errs = rt.crc_errs;
            s->icv_errs = rt.icv_errs;
            s->crc_data = rt.crc_data;
            s->crc_self = rt.crc_self;
            s->crc_long = rt.crc_long;
            s->tsf_regress = rt.tsf_regress;
            memcpy(s->data_ppdu_hist, rt.data_ppdu_hist,
                   sizeof(s->data_ppdu_hist));
            s->signal_count = rt.signal_count;
            s->rssi_sum = rt.rssi_sum;
            s->snr_count = rt.snr_count;
            s->snr_sum = rt.snr_sum;
            s->rssi_min = rt.rssi_min;
            s->rssi_max = rt.rssi_max;
            s->snr_min = rt.snr_min;
            s->snr_max = rt.snr_max;
        }
    }
}

static void perf_begin(unsigned long long now_ms, unsigned wakes)
{
    memset(&g_perf, 0, sizeof(g_perf));
    g_perf.active = true;
    g_perf.start_ms = now_ms;
    g_perf.next_sample_ms = now_ms + 500;
    perf_take(&g_perf.start, now_ms, wakes);
    g_perf.prev = g_perf.start;
    g_perf.prof_start[0] = g_prof_tsf_us;
    g_perf.prof_start[1] = g_prof_sched_us;
    g_perf.prof_start[2] = g_prof_flush_us;
    g_perf.prof_start[3] = g_prof_reorder_us;
    g_perf.prof_start[4] = g_prof_mdns_us;
    g_perf.prof_start[5] = g_prof_airdrop_us;
    g_perf.prof_start[6] = g_prof_webui_us;
    g_rxdma0_ok = 0;
    if (g_radio) {
        uint32_t st = 0, pk = 0;
        if (rtl8822cu_dev_read_reg32(g_radio, 0x0288, &st) == 0 &&
            rtl8822cu_dev_read_reg32(g_radio, 0x0284, &pk) == 0) {
            g_rxdma_st0 = st;
            g_rxpkt0 = pk;
            g_rxdma0_ok = 1;
        }
    }
    lwip_tcp_ack_wnd_reset();
    lwip_tcp_diag_reset();
    lwip_gcm_diag_reset();
    memset(g_rx_rate_retry_hist, 0, sizeof(g_rx_rate_retry_hist));
    memset(g_rx_bw_hist, 0, sizeof(g_rx_bw_hist));
    memset(g_rx_bw_retry_hist, 0, sizeof(g_rx_bw_retry_hist));
    g_rx_retry_frames = 0;
    g_rx_retry_agg = 0;
    g_rx_retry_single = 0;
    g_rx_retry_amsdu = 0;
#if !defined(RTL8852CU_DRIVER)
    if (g_radio) {
        struct rtl8822cu_dev_rx_err_stats st;
        (void)rtl8822cu_dev_rx_err_stats(g_radio, &st, true);
    }
#endif
    {
        rt_thread_t idle = rt_thread_idle_gethandler();
        g_perf.idle_tick_ok = idle != RT_NULL;
        g_perf.idle_tick_start = idle ? idle->cputime : 0;
        g_perf.prev_idle_ticks = g_perf.idle_tick_start;
    }
    perf_snapshot_tasks();
}

static void perf_record(unsigned long long now_ms, unsigned wakes,
                        uint32_t now_us)
{
    if (!g_perf.active)
        return;
    struct perf_snap cur;
    perf_take(&cur, now_ms, wakes);
    unsigned long long dt_ms = now_ms - g_perf.prev.ms;
    if (dt_ms == 0)
        dt_ms = 1;
    if (g_perf.n < PERF_SAMPLES) {
        struct perf_sample *ps = &g_perf.samples[g_perf.n++];
        memset(ps, 0, sizeof(*ps));
        ps->dt_ms = (uint32_t)dt_ms;
        ps->open_ms = (uint32_t)((cur.open_us - g_perf.prev.open_us) / 1000);
        ps->sched_ms = (uint32_t)((cur.sched_us - g_perf.prev.sched_us) / 1000);
        ps->ext_ms = (uint32_t)((cur.ext_us - g_perf.prev.ext_us) / 1000);
        ps->slots = (int16_t)awdl_sched_peer_slots(now_us, awdl_sched_channel());
        ps->tx = (uint16_t)(cur.tx - g_perf.prev.tx);
        ps->drop = (uint16_t)(cur.tx_drop - g_perf.prev.tx_drop);
        ps->coal = (uint16_t)(cur.tx_coal - g_perf.prev.tx_coal);
        ps->rx_frames = (uint32_t)(cur.rx_frames - g_perf.prev.rx_frames);
        ps->rx_bytes = (uint32_t)(cur.rx_bytes - g_perf.prev.rx_bytes);
        ps->eth_bytes = (uint32_t)(cur.eth_bytes - g_perf.prev.eth_bytes);
        ps->eth_frames = (uint32_t)(cur.eth_frames - g_perf.prev.eth_frames);
        ps->poll_calls = (uint32_t)(cur.poll_calls - g_perf.prev.poll_calls);
        ps->wakes = (uint32_t)(cur.wakes - g_perf.prev.wakes);
        if (g_perf.idle_tick_ok) {
            rt_thread_t idle = rt_thread_idle_gethandler();
            rt_tick_t idle_now = idle ? idle->cputime : 0;
            rt_tick_t d_idle = idle_now >= g_perf.prev_idle_ticks ?
                idle_now - g_perf.prev_idle_ticks : 0;
            rt_tick_t total_ticks =
                (rt_tick_t)(dt_ms * RT_TICK_PER_SECOND / 1000ull);
            if (total_ticks) {
                unsigned long busy = total_ticks > d_idle ?
                    (unsigned long)(total_ticks - d_idle) * 100ul /
                    (unsigned long)total_ticks : 0;
                ps->busy_pct = (uint8_t)(busy > 100 ? 100 : busy);
            }
            g_perf.prev_idle_ticks = idle_now;
        }
    }
    g_perf.prev = cur;
}

static void perf_finish(unsigned long long now_ms, unsigned wakes,
                        uint32_t now_us)
{
    if (!g_perf.active)
        return;
    g_perf.active = false;
    struct perf_snap cur;
    perf_take(&cur, now_ms, wakes);
    unsigned long long dur_ms = now_ms - g_perf.start_ms;
    if (!dur_ms) dur_ms = 1;
    uint64_t open_ms = (cur.open_us - g_perf.start.open_us) / 1000;
    uint64_t sched_ms = (cur.sched_us - g_perf.start.sched_us) / 1000;
    uint64_t ext_ms = (cur.ext_us - g_perf.start.ext_us) / 1000;
    uint64_t rx_frames = cur.rx_frames - g_perf.start.rx_frames;
    uint64_t rx_bytes = cur.rx_bytes - g_perf.start.rx_bytes;
    uint64_t tx = cur.tx - g_perf.start.tx;
    uint64_t tx_batches = cur.tx_batches - g_perf.start.tx_batches;
    uint64_t tx_us = cur.tx_us - g_perf.start.tx_us;
    uint64_t txq_wait_max_us = cur.txq_wait_max_us;
    uint64_t drop = cur.tx_drop - g_perf.start.tx_drop;
    uint64_t coal = cur.tx_coal - g_perf.start.tx_coal;
    int slots_min = 99, slots_max = -1;
    unsigned slots_sum = 0, slots_cnt = 0;
    for (int i = 0; i < g_perf.n; i++) {
        int sl = g_perf.samples[i].slots;
        if (sl >= 0) {
            if (sl < slots_min) slots_min = sl;
            if (sl > slots_max) slots_max = sl;
            slots_sum += (unsigned)sl;
            slots_cnt++;
        }
        fprintf(stderr,
                "[perf] s%d dt=%u open=%u sched=%u ext=%u slots=%d "
                "rx=%u/%u eth=%u/%u tx=%u drop=%u coal=%u poll=%u wakes=%u "
                "busy=%u\n",
                i, g_perf.samples[i].dt_ms, g_perf.samples[i].open_ms,
                g_perf.samples[i].sched_ms, g_perf.samples[i].ext_ms,
                sl, g_perf.samples[i].rx_frames, g_perf.samples[i].rx_bytes,
                g_perf.samples[i].eth_frames, g_perf.samples[i].eth_bytes,
                g_perf.samples[i].tx, g_perf.samples[i].drop,
                g_perf.samples[i].coal, g_perf.samples[i].poll_calls,
                g_perf.samples[i].wakes, g_perf.samples[i].busy_pct);
    }
    if (slots_max < 0) slots_max = 0;
    uint64_t total_bps = dur_ms ? (rx_bytes * 1000ull) / dur_ms : 0;
    uint64_t open_bps = open_ms ? (rx_bytes * 1000ull) / open_ms : 0;
    uint64_t brx_bytes = cur.eth_bytes - g_perf.start.eth_bytes;
    uint64_t eth_frames = cur.eth_frames - g_perf.start.eth_frames;
    uint64_t eth_bad = cur.eth_bad - g_perf.start.eth_bad;
    uint64_t rx_retry = cur.rx_retry - g_perf.start.rx_retry;
    uint64_t rx_seq_dup = cur.rx_seq_dup - g_perf.start.rx_seq_dup;
    uint64_t rx_seq_gap = cur.rx_seq_gap - g_perf.start.rx_seq_gap;
    uint64_t rx_seq_ooo = cur.rx_seq_ooo - g_perf.start.rx_seq_ooo;
    uint64_t poll_calls = cur.poll_calls - g_perf.start.poll_calls;
    uint64_t poll_us = cur.poll_us - g_perf.start.poll_us;
    uint64_t bridge_us = cur.bridge_us >= g_perf.start.bridge_us ?
        cur.bridge_us - g_perf.start.bridge_us : 0;
    uint64_t tap_us = cur.tap_us >= g_perf.start.tap_us ?
        cur.tap_us - g_perf.start.tap_us : 0;
    unsigned wakes_d = cur.wakes - g_perf.start.wakes;
    uint32_t wcnt = lwip_ack_wnd_count;
    uint32_t wavg = wcnt ? (uint32_t)(lwip_ack_wnd_sum / wcnt) : 0;
    unsigned long long idle_pct = 0;
    if (g_perf.idle_tick_ok) {
        rt_thread_t idle = rt_thread_idle_gethandler();
        rt_tick_t idle_now = idle ? idle->cputime : 0;
        rt_tick_t total_ticks = (rt_tick_t)(dur_ms * RT_TICK_PER_SECOND / 1000ull);
        rt_tick_t d_idle = idle_now >= g_perf.idle_tick_start ?
            idle_now - g_perf.idle_tick_start : 0;
        if (total_ticks)
            idle_pct = (unsigned long long)d_idle * 100ull / total_ticks;
        if (idle_pct > 100)
            idle_pct = 100;
    }
    fprintf(stderr,
            "[perf] summary dur_ms=%llu idle_pct=%llu open_ms=%llu open_pct=%llu "
            "sched_pct=%llu ext_ms=%llu slots_min=%d slots_max=%d "
            "slots_avg=%u.%02u "
            "rxdata=%llu rxbytes=%llu total_MBps=%llu.%02llu "
            "open_MBps=%llu.%02llu\n",
            dur_ms, idle_pct, (unsigned long long)open_ms,
            (unsigned long long)(open_ms * 100 / dur_ms),
            (unsigned long long)(sched_ms * 100 / dur_ms),
            (unsigned long long)ext_ms, slots_min, slots_max,
            slots_cnt ? slots_sum / slots_cnt : 0,
            slots_cnt ? (slots_sum * 100u / slots_cnt) % 100u : 0,
            (unsigned long long)rx_frames, (unsigned long long)rx_bytes,
            (unsigned long long)(total_bps / 1000000),
            (unsigned long long)((total_bps % 1000000) / 10000),
            (unsigned long long)(open_bps / 1000000),
            (unsigned long long)((open_bps % 1000000) / 10000));
    fprintf(stderr,
            "[perf] net eth_frames=%llu eth_bytes=%llu eth_bad=%llu "
            "rx_retry=%llu seq_dup=%llu seq_gap=%llu seq_ooo=%llu "
            "tx=%llu tx_drop=%llu tx_coal=%llu tx_pending=%llu "
            "tx_batches=%llu tx_us=%llu txq_wait_max_us=%llu "
            "poll_calls=%llu poll_us=%llu bridge_us=%llu tap_us=%llu "
            "wakes=%u wakes_s=%llu\n",
            (unsigned long long)eth_frames, (unsigned long long)brx_bytes,
            (unsigned long long)eth_bad,
            (unsigned long long)rx_retry, (unsigned long long)rx_seq_dup,
            (unsigned long long)rx_seq_gap, (unsigned long long)rx_seq_ooo,
            (unsigned long long)tx,
            (unsigned long long)drop, (unsigned long long)coal,
            (unsigned long long)cur.tx_pending,
            (unsigned long long)tx_batches, (unsigned long long)tx_us,
            (unsigned long long)txq_wait_max_us,
            (unsigned long long)poll_calls, (unsigned long long)poll_us,
            (unsigned long long)bridge_us, (unsigned long long)tap_us,
            wakes, (unsigned long long)(wakes_d * 1000ull / dur_ms));
    fprintf(stderr,
            "[perf] tcpwnd cnt=%u avg=%u min=%u max=%u last=%u\n",
            wcnt, wavg, (unsigned)lwip_ack_wnd_min, (unsigned)lwip_ack_wnd_max,
            (unsigned)lwip_ack_wnd_last);
    fprintf(stderr,
            "[perf] tcpdiag rx_segs=%u rx_bytes=%llu dup=%u oos=%u drop=%u "
            "ack_delay=%u ack_flush=%u\n",
            (unsigned)lwip_tcp_rx_segs,
            (unsigned long long)lwip_tcp_rx_bytes,
            (unsigned)lwip_tcp_rx_dup, (unsigned)lwip_tcp_rx_oos,
            (unsigned)lwip_tcp_rx_drop,
            (unsigned)lwip_tcp_ack_delay_set,
            (unsigned)lwip_tcp_ack_delay_flush);
    fprintf(stderr,
            "[perf] main tsf_ms=%llu sched_ms=%llu flush_ms=%llu "
            "reorder_ms=%llu mdns_ms=%llu airdrop_ms=%llu webui_ms=%llu\n",
            (unsigned long long)((g_prof_tsf_us - g_perf.prof_start[0]) / 1000),
            (unsigned long long)((g_prof_sched_us - g_perf.prof_start[1]) / 1000),
            (unsigned long long)((g_prof_flush_us - g_perf.prof_start[2]) / 1000),
            (unsigned long long)((g_prof_reorder_us - g_perf.prof_start[3]) / 1000),
            (unsigned long long)((g_prof_mdns_us - g_perf.prof_start[4]) / 1000),
            (unsigned long long)((g_prof_airdrop_us - g_perf.prof_start[5]) / 1000),
            (unsigned long long)((g_prof_webui_us - g_perf.prof_start[6]) / 1000));
    uint32_t rxdma_st1 = 0, rxpkt1 = 0;
    int rxdma1_ok = g_radio &&
        rtl8822cu_dev_read_reg32(g_radio, 0x0288, &rxdma_st1) == 0 &&
        rtl8822cu_dev_read_reg32(g_radio, 0x0284, &rxpkt1) == 0;
    fprintf(stderr,
            "[perf] hw rxdma0=0x%08x rxdma1=0x%08x rxpkt0=0x%08x rxpkt1=0x%08x "
            "(ovf=%d sff_ovf=%d c2h_ovf=%d)\n",
            g_rxdma0_ok ? g_rxdma_st0 : 0xffffffffu,
            rxdma1_ok ? rxdma_st1 : 0xffffffffu,
            g_rxdma0_ok ? g_rxpkt0 : 0xffffffffu,
            rxdma1_ok ? rxpkt1 : 0xffffffffu,
            rxdma1_ok ? (int)(rxdma_st1 & 1u) : -1,
            rxdma1_ok ? (int)((rxdma_st1 >> 2) & 1u) : -1,
            rxdma1_ok ? (int)((rxdma_st1 >> 7) & 1u) : -1);
    fprintf(stderr,
            "[perf] usb rx_ok=%llu rx_bytes=%llu max_len=%u timeouts=%llu "
            "errs=%llu crc=%llu icv=%llu crc_data=%llu crc_self=%llu "
            "crc_long=%llu tsfback=%llu foreign=%llu\n",
            (unsigned long long)(cur.usb_rx_ok - g_perf.start.usb_rx_ok),
            (unsigned long long)(cur.usb_rx_bytes - g_perf.start.usb_rx_bytes),
            (unsigned)cur.usb_rx_max_len,
            (unsigned long long)(cur.usb_rx_timeouts - g_perf.start.usb_rx_timeouts),
            (unsigned long long)(cur.usb_rx_errs - g_perf.start.usb_rx_errs),
            (unsigned long long)(cur.crc_errs - g_perf.start.crc_errs),
            (unsigned long long)(cur.icv_errs - g_perf.start.icv_errs),
            (unsigned long long)(cur.crc_data - g_perf.start.crc_data),
            (unsigned long long)(cur.crc_self - g_perf.start.crc_self),
            (unsigned long long)(cur.crc_long - g_perf.start.crc_long),
            (unsigned long long)(cur.tsf_regress - g_perf.start.tsf_regress),
            (unsigned long long)(cur.foreign - g_perf.start.foreign));
#if !defined(RTL8852CU_DRIVER)
    {
        struct rtl8822cu_dev_rx_err_stats es;
        if (g_radio && rtl8822cu_dev_rx_err_stats(g_radio, &es, false) == 0) {
            fprintf(stderr,
                    "[perf] rxerr cck_ok=%u ofdm_ok=%u ht_ok=%u vht_ok=%u "
                    "cck_err=%u ofdm_err=%u ht_err=%u vht_err=%u "
                    "cck_fa=%u ofdm_fa=%u ht_fa=%u drop=%u\n",
                    (unsigned)es.cck_ok, (unsigned)es.ofdm_ok,
                    (unsigned)es.ht_ok, (unsigned)es.vht_ok,
                    (unsigned)es.cck_err, (unsigned)es.ofdm_err,
                    (unsigned)es.ht_err, (unsigned)es.vht_err,
                    (unsigned)es.cck_fa, (unsigned)es.ofdm_fa,
                    (unsigned)es.ht_fa, (unsigned)es.drop);
        }
    }
#endif
    {
        uint64_t pbad = 0, pzero = 0, pbytes = 0;
        uint32_t ploff = 0, pln = 0, plrem = 0, pldw0 = 0;
        devourer_j3_rx_parse_stats(&pbad, &pzero, &pbytes, &ploff, &pln,
                                   &plrem, &pldw0);
        fprintf(stderr,
                "[perf] rxparse bad=%llu zero=%llu bad_bytes=%llu "
                "last_off=%u last_n=%u last_rem=%u last_dw0=0x%08x\n",
                (unsigned long long)pbad, (unsigned long long)pzero,
                (unsigned long long)pbytes, ploff, pln, plrem, pldw0);
    }
    uint64_t d_ppdu[8];
    for (int i = 0; i < 8; i++)
        d_ppdu[i] = cur.data_ppdu_hist[i] - g_perf.start.data_ppdu_hist[i];
    uint64_t d_sig = cur.signal_count - g_perf.start.signal_count;
    uint64_t d_rssi = cur.rssi_sum - g_perf.start.rssi_sum;
    uint64_t d_snrc = cur.snr_count - g_perf.start.snr_count;
    int64_t d_snrs = cur.snr_sum - g_perf.start.snr_sum;
    int32_t rssi_avg = d_sig ? (int32_t)(d_rssi / d_sig) : 0;
    int32_t snr_avg = d_snrc ? (int32_t)(d_snrs / (int64_t)d_snrc) : 0;
    fprintf(stderr,
            "[perf] rxphy data_ppdu_mpdu=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu "
            "rssi_cnt=%llu avg_raw=%d range_raw=%u..%u avg_dbm=%d "
            "snr_cnt=%llu avg_raw=%d range_raw=%d..%d\n",
            (unsigned long long)d_ppdu[0], (unsigned long long)d_ppdu[1],
            (unsigned long long)d_ppdu[2], (unsigned long long)d_ppdu[3],
            (unsigned long long)d_ppdu[4], (unsigned long long)d_ppdu[5],
            (unsigned long long)d_ppdu[6], (unsigned long long)d_ppdu[7],
            (unsigned long long)d_sig, rssi_avg,
            (unsigned)cur.rssi_min, (unsigned)cur.rssi_max,
            rssi_avg - 110,
            (unsigned long long)d_snrc, snr_avg,
            (int)cur.snr_min, (int)cur.snr_max);
    fprintf(stderr,
            "[perf] gcrypto ghash_ms=%llu ce_ms=%llu sw_ms=%llu "
            "ceb_ms=%llu cef_ms=%llu ce_ip=%llu ip_chk=%llu/%llu "
            "ce_bytes=%llu sw_bytes=%llu updates=%llu\n",
            (unsigned long long)(gcm_diag_ghash_ns / 1000000ull),
            (unsigned long long)(gcm_diag_ce_ns / 1000000ull),
            (unsigned long long)(gcm_diag_sw_ns / 1000000ull),
            (unsigned long long)(gcm_diag_ce_begin_ns / 1000000ull),
            (unsigned long long)(gcm_diag_ce_finish_ns / 1000000ull),
            (unsigned long long)gcm_diag_ce_ip_bytes,
            (unsigned long long)gcm_diag_ip_bad,
            (unsigned long long)gcm_diag_ip_checks,
            (unsigned long long)gcm_diag_ce_bytes,
            (unsigned long long)gcm_diag_sw_bytes,
            (unsigned long long)gcm_diag_updates);
    fprintf(stderr,
            "[perf] ced cfg=%llu iv=%llu csrc=%llu cdst=%llu ctask=%llu "
            "start=%llu wait=%llu inv=%llu tail=%llu calls=%llu\n",
            (unsigned long long)(ce_diag_cfg_ns / 1000000ull),
            (unsigned long long)(ce_diag_iv_ns / 1000000ull),
            (unsigned long long)(ce_diag_csrc_ns / 1000000ull),
            (unsigned long long)(ce_diag_cdst_ns / 1000000ull),
            (unsigned long long)(ce_diag_ctask_ns / 1000000ull),
            (unsigned long long)(ce_diag_start_ns / 1000000ull),
            (unsigned long long)(ce_diag_wait_ns / 1000000ull),
            (unsigned long long)(ce_diag_inv_ns / 1000000ull),
            (unsigned long long)(ce_diag_tail_ns / 1000000ull),
            (unsigned long long)ce_diag_calls);
    {
        unsigned rr1 = 0, rr2 = 0;
        for (unsigned r = 1; r < 512; r++) {
            if (g_rx_rate_retry_hist[r] > g_rx_rate_retry_hist[rr1])
                rr2 = rr1, rr1 = r;
            else if (r != rr1 &&
                     g_rx_rate_retry_hist[r] > g_rx_rate_retry_hist[rr2])
                rr2 = r;
        }
        fprintf(stderr,
                "[perf] rxretry frames=%llu data=%llu rate=0x%x/0x%x "
                "bw=%llu,%llu,%llu,%llu bwr=%llu,%llu,%llu,%llu "
                "mgmt_other=%llu ctrl=%llu agg=%llu single=%llu amsdu=%llu\n",
                (unsigned long long)g_rx_retry_frames,
                (unsigned long long)rx_frames,
                rr1, rr2,
                (unsigned long long)g_rx_bw_hist[0],
                (unsigned long long)g_rx_bw_hist[1],
                (unsigned long long)g_rx_bw_hist[2],
                (unsigned long long)g_rx_bw_hist[3],
                (unsigned long long)g_rx_bw_retry_hist[0],
                (unsigned long long)g_rx_bw_retry_hist[1],
                (unsigned long long)g_rx_bw_retry_hist[2],
                (unsigned long long)g_rx_bw_retry_hist[3],
                (unsigned long long)g_rx_mgmt_other,
                (unsigned long long)g_rx_ctrl_frames,
                (unsigned long long)g_rx_retry_agg,
                (unsigned long long)g_rx_retry_single,
                (unsigned long long)g_rx_retry_amsdu);
    }
    perf_report_tasks();
}

static int spawn_pthread(pthread_t *tid, void *(*fn)(void *), void *arg,
                         size_t stack_size)
{
    pthread_attr_t attr;
    int rc = pthread_attr_init(&attr);
    if (rc != 0)
        return rc;
    rc = pthread_attr_setstacksize(&attr, stack_size);
    if (rc == 0)
        rc = pthread_create(tid, &attr, fn, arg);
    pthread_attr_destroy(&attr);
    return rc;
}

static uint64_t mono_elapsed_us(uint64_t t0, uint64_t t1)
{
    if (t1 < t0)
        return 0;
    uint64_t d = t1 - t0;
    /* ktime_get() can very rarely glitch; ignore impossible stalls so one
     * bad sample cannot wrap the diagnostic accumulators. */
    return d > 5000000ull ? 0 : d;
}

static void deliver_80211_frame(const uint8_t *f, uint32_t len)
{
    if (!g_bridge)
        return;
    uint64_t t0 = host_mono_us();
    int frc = awdl_bridge_rx_80211(g_bridge, f, len);
    uint64_t dt = mono_elapsed_us(t0, host_mono_us());
    g_bridge_calls++;
    g_bridge_us += dt;
    if (frc > 0)
        g_bridge_ok++;
    else
        g_bridge_fail++;
    static int data_dump_count;
    if (g_dump_rx && frc > 0 && data_dump_count < 20) {
        data_dump_count++;
        fprintf(stderr, "[airdropd] DATA raw rc=%d:", frc);
        for (uint32_t i = 0; i < len && i < 128; i++)
            fprintf(stderr, " %02x", f[i]);
        fprintf(stderr, "\n");
    }
}

static void reorder_emit_cb(const uint8_t *f, uint32_t len,
                            const struct awdl_rx_meta *meta, void *ctx)
{
    (void)meta;
    (void)ctx;
    deliver_80211_frame(f, len);
}

static void radio_rx_trampoline(const void *frame, uint32_t len, int8_t rssi,
                                uint32_t tsfl, uint16_t rate, uint8_t bw,
                                bool ampdu, void *ctx)
{
    (void)ctx;
    const uint8_t *f = (const uint8_t *)frame;
    const uint64_t now_rx = host_mono_us();
    g_rx_any_frames++;
    if (len >= 2) {
        unsigned ftype = f[0] & 0x0cu;
        if (ftype == 0x00u && f[0] != 0xd0)
            g_rx_mgmt_other++;
        else if (ftype == 0x04u)
            g_rx_ctrl_frames++;
        if (f[0] == 0x94u && len >= 28u) {
            unsigned bits = 0;
            for (unsigned bi = 20; bi < 28; bi++)
                bits += (unsigned)__builtin_popcount((unsigned)f[bi]);
            g_rx_ba_frames++;
            g_rx_ba_bits_sum += bits;
            if (bits > g_rx_ba_bits_max)
                g_rx_ba_bits_max = bits;
            {
                uint64_t bm = 0;
                for (unsigned bi = 0; bi < 8u; bi++)
                    bm |= (uint64_t)f[20u + bi] << (8u * bi);
                unsigned hi = 0;
                for (unsigned bi = 64; bi > 0; bi--) {
                    if (bm & (1ull << (bi - 1))) {
                        hi = bi;
                        break;
                    }
                }
                unsigned zeros = hi > bits ? hi - bits : 0;
                g_rx_ba_span_bits += hi;
                g_rx_ba_zero_bits += zeros;
                if (zeros > g_rx_ba_holes_max)
                    g_rx_ba_holes_max = zeros;
                uint32_t ssn = (uint32_t)(((uint32_t)f[18] |
                                           ((uint32_t)f[19] << 8)) >> 4) &
                               0xfffu;
                if (g_tx_qos_seq_count) {
                    int32_t behind =
                        (int32_t)((g_tx_qos_last_seq - ssn) & 0xfffu);
                    if (behind > 2048)
                        behind -= 4096;
                    if (behind < g_ba_ssn_behind_min)
                        g_ba_ssn_behind_min = behind;
                    if (behind > g_ba_ssn_behind_max)
                        g_ba_ssn_behind_max = behind;
                    g_ba_ssn_behind_sum += behind;
                    if (behind < 0 || behind > 1024)
                        g_ba_ssn_deep++;
                }
            }
        } else if (f[0] == 0xd4u) {
            g_rx_ack_frames++;
        }
    }
    if (len >= 2 && f[0] == 0xd0)
        g_rx_action_frames++;
    if (len >= 24 && memcmp(f + 4, k_awdl_self_mac, 6) == 0 &&
        !(f[10] & 1) && memcmp(f + 10, k_awdl_self_mac, 6) != 0)
    {
        g_peer_rx_until_us = now_rx + 12000;
        g_peer_rx_events++;
    }
    if (len >= 24 && memcmp(f + 10, k_awdl_self_mac, 6) != 0) {
        const uint8_t *pm = awdl_sched_peer_mac(tsfl);
        if (pm && memcmp(pm, f + 10, 6) == 0)
            g_rx_active_until_us = now_rx + 12000;
    }
    if (len >= 24 && (f[0] & 0x0c) == 0x08 &&
        memcmp(f + 4, k_awdl_self_mac, 6) == 0) {
        g_rx_last_rate = rate;
        g_rx_last_bw = bw;
        g_rx_data_frames++;
        g_rx_data_bytes += len;
        g_busy_until_us = now_rx + 250000;
        const bool amsdu = len >= 26 && (f[0] & 0x8cu) == 0x88u &&
                           (f[24] & 0x80u);
        if (amsdu)
            g_rx_amsdu_frames++;
        if (ampdu)
            g_rx_agg_frames++;
        g_rx_rate_hist[rate & 0x1ff]++;
        if (bw < 4)
            g_rx_bw_hist[bw]++;
        if (f[1] & 0x08u) {
            g_rx_retry_frames++;
            if (ampdu)
                g_rx_retry_agg++;
            else
                g_rx_retry_single++;
            if (amsdu)
                g_rx_retry_amsdu++;
            g_rx_rate_retry_hist[rate & 0x1ff]++;
            if (bw < 4)
                g_rx_bw_retry_hist[bw]++;
        }
        int slot = -1;
        if (awdl_sched_rx_window_slot(tsfl, &slot))
            g_rx_open_frames++;
        else
            g_rx_closed_frames++;
        if (slot >= 0 && slot < 16)
            g_rx_slot_hist[slot]++;
    }
    if (g_dump_rx && len >= 24 && f[0] == 0xd0) {
        fprintf(stderr,
                "[airdropd] action len=%u rssi=%d fc=%02x%02x src=%02x:%02x:%02x:%02x:%02x:%02x\n",
                len, rssi, f[0], f[1], f[10], f[11], f[12], f[13], f[14], f[15]);
    }
    if (len < 24)
        return;
    bool data = (f[0] & 0x0c) == 0x08;
    if (data) {
        if (memcmp(f + 4, k_awdl_self_mac, 6) != 0 && !(f[4] & 1)) {
            g_rx_foreign++;
            return;
        }
        if (!g_prefer_locked && memcmp(f + 4, k_awdl_self_mac, 6) == 0 &&
            memcmp(f + 10, k_awdl_self_mac, 6) != 0)
            awdl_sched_prefer(f + 10);
        /* Real AWDL data frames carry IPv6 over LLC 00:17:f2/0800. Feed them
         * to the TAP bridge; keep the legacy component path as a fallback only
         * when no L3 bridge is active. */
        if (g_bridge) {
            struct awdl_rx_meta meta = {
                .rssi = rssi,
                .tsfl = tsfl,
                .rate = rate,
                .bw = bw,
                .ampdu = ampdu,
            };
            if (!g_rx_reorder_enable ||
                !awdl_rx_reorder_process(f, len, &meta, now_rx,
                                         reorder_emit_cb, NULL))
                deliver_80211_frame(f, len);
            return;
        }
    } else {
        /* Declining ADDBA explicitly (status 37) keeps the iPhone on the
         * unaggregated single-frame path instead of retrying ADDBA forever.
         * Kestrel arms a hardware BA CAM entry via AcceptBlockAck; Jaguar3's
         * hardware ACK responder is already its hardware BlockAck responder
         * (MACID + net_type gate, no per-peer BA CAM entry; devourer
         * docs/aggregation.md), so verify that gate before accepting. */
        if (f[0] == 0xd0 && len >= AWDL_BA_FRAME_LEN && f[24] == 3 &&
            f[25] == 0) {
            struct awdl_ba_request req;
            if (awdl_ba_parse_addba_request(f, len, k_awdl_self_mac, &req)) {
                bool accept = g_rx_ba_enable && req.immediate &&
                              req.tid < AWDL_RX_REORDER_TIDS;
                uint16_t win = req.window ? req.window : AWDL_BA_WINDOW;
                int hw_ba = -1;
                bool repeat = false;
#if defined(RTL8852CU_DRIVER)
                /* The Kestrel RX BA CAM has a single macid-0 entry: taking a
                 * second TID would overwrite the TID0 agreement the iPhone's
                 * TCP ACK stream rides on. Leave other TIDs on single frames. */
                if (req.tid != 0)
                    accept = false;
                if (accept) {
                    struct rx_ba_req_state *st = &g_rx_ba_req[req.tid];
                    repeat = st->valid && st->token == req.token &&
                             st->ssn == req.ssn && st->window == win &&
                             memcmp(st->peer, req.peer, 6) == 0;
                    if (repeat) {
                        /* Retransmitted ADDBA request: answer again without
                         * reinitialising the live hardware BA CAM / reorder. */
                        hw_ba = g_radio ? 1 : 0;
                    } else {
                        /* Program the Kestrel hardware BlockAck responder/BA CAM
                         * before the ADDBA response goes out so the first A-MPDU
                         * is already answered. */
                        if (g_radio)
                            hw_ba = rtl8852cu_dev_accept_block_ack(
                                         g_radio, req.peer, req.tid, req.ssn,
                                         win) == 0 ? 1 : 0;
                        if (hw_ba != 1 ||
                            awdl_rx_reorder_addba(req.peer, req.tid, req.ssn, win,
                                                  host_mono_us()) != 0) {
                            accept = false;
                            if (g_radio)
                                (void)rtl8852cu_dev_end_block_ack(g_radio);
                            st->valid = false;
                        } else {
                            st->valid = true;
                            memcpy(st->peer, req.peer, 6);
                            st->token = req.token;
                            st->ssn = req.ssn;
                            st->window = win;
                        }
                    }
                }
#else
                /* Jaguar3: verify the existing hardware responder gate
                 * (MACID=own, net_type=AP), then register the host reorder
                 * window before sending the ADDBA response. */
                if (accept && g_radio) {
                    hw_ba = rtl8822cu_dev_accept_block_ack(
                                 g_radio, k_awdl_self_mac, req.peer, req.tid,
                                 req.ssn, win) == 0 ? 1 : 0;
                    if (hw_ba != 1)
                        accept = false;
                }
                if (accept) {
                    if (awdl_rx_reorder_addba(req.peer, req.tid, req.ssn, win,
                                              host_mono_us()) != 0)
                        accept = false;
                }
#endif
                uint16_t status = accept ? 0 : 37;
                bool allow_amsdu = accept && g_rx_amsdu_enable;
                uint8_t resp[AWDL_BA_FRAME_LEN];
                size_t rn = awdl_ba_build_addba_response(
                    resp, sizeof(resp), &req, k_awdl_self_mac,
                    (uint16_t)(g_ba_seq++ & 0x0fff), allow_amsdu, status);
                int trc = -1;
                if (rn && g_radio)
                    trc = rtl8822cu_dev_tx_frame(g_radio, resp, (uint32_t)rn);
                fprintf(stderr,
                        "[airdropd] ADDBA from %02x:%02x:%02x:%02x:%02x:%02x "
                        "tid=%u token=%u ssn=%u window=%u imm=%d amsdu=%d -> "
                        "%s(%u) resp_amsdu=%d tx=%d hw_ba=%d repeat=%d\n",
                        req.peer[0], req.peer[1], req.peer[2], req.peer[3],
                        req.peer[4], req.peer[5], req.tid, req.token, req.ssn,
                        req.window, req.immediate ? 1 : 0, req.amsdu ? 1 : 0,
                        accept ? "accepted" : "declined", status,
                        allow_amsdu ? 1 : 0, trc, hw_ba, repeat ? 1 : 0);
            }
        }
        if (f[0] == 0xd0 && len >= AWDL_BA_FRAME_LEN && f[24] == 3 &&
            f[25] == 1 && g_tx_ba_inited) {
            uint64_t tnow = host_mono_us();
            enum awdl_ba_tx_state prev = g_tx_ba.state;
            if (awdl_ba_tx_on_answer(&g_tx_ba, f, len, tnow) &&
                g_tx_ba.state == AWDL_BA_SETUP_PENDING &&
                awdl_ba_tx_confirm_setup(&g_tx_ba, tnow)) {
                fprintf(stderr,
                        "[airdropd] TX ADDBA active peer=%02x:%02x:%02x:%02x:%02x:%02x "
                        "window=%u hw_ampdu=%d\n",
                        g_tx_ba_peer[0], g_tx_ba_peer[1], g_tx_ba_peer[2],
                        g_tx_ba_peer[3], g_tx_ba_peer[4], g_tx_ba_peer[5],
                        g_tx_ba.window, g_tx_ampdu_enable ? 1 : 0);
            } else if (prev == AWDL_BA_ASKING) {
                fprintf(stderr,
                        "[airdropd] TX ADDBA answer ignored state=%d\n",
                        (int)g_tx_ba.state);
            }
        }
        if (f[0] == 0xd0 && len >= AWDL_BA_DELBA_LEN && f[24] == 3 &&
            f[25] == 2) {
            bool peer_was_sender = false;
            uint8_t tid = 0;
            if (awdl_ba_parse_delba(f, len, k_awdl_self_mac,
                                    &peer_was_sender, &tid)) {
                if (peer_was_sender) {
                    awdl_rx_reorder_delba(f + 10, tid, host_mono_us(),
                                          reorder_emit_cb, NULL);
#if defined(RTL8852CU_DRIVER)
                    if (tid < AWDL_RX_REORDER_TIDS)
                        g_rx_ba_req[tid].valid = false;
                    if (g_radio && tid == 0)
                        (void)rtl8852cu_dev_end_block_ack(g_radio);
#endif
                } else if (g_tx_ba_inited) {
                    bool had_tx_ba = awdl_ba_tx_on_delba(
                        &g_tx_ba, f, len, host_mono_us());
                    if (had_tx_ba)
                        g_tx_delba_rx++;
                    if (had_tx_ba || g_tx_ba.state == AWDL_BA_COOLDOWN)
                        fprintf(stderr,
                                "[airdropd] TX DELBA rx tid=%u matched=%d "
                                "state=%d\n", tid, had_tx_ba ? 1 : 0,
                                (int)g_tx_ba.state);
                }
            }
        }
        if (f[0] == 0x84 && len >= 20)
            awdl_rx_reorder_bar(f, len, host_mono_us(), reorder_emit_cb, NULL);
        /* Action frames: FCM36-compatible peer timing/window tracking plus
         * the legacy component peer table/permanent neighbor entry. */
        int sched_rc = awdl_sched_learn(f, len, tsfl);
        if (sched_rc && g_log_diag) {
            struct awdl_sched_peer sps[AWDL_SCHED_PEERS];
            int spn = awdl_sched_snapshot(sps, AWDL_SCHED_PEERS, tsfl);
            static uint8_t diag_mac[6];
            static uint8_t diag_root[6];
            static uint8_t diag_seq[AWDL_SCHED_SLOTS];
            static bool diag_have;
            for (int si = 0; si < spn; si++) {
                if (memcmp(sps[si].mac, f + 10, 6) != 0)
                    continue;
                bool changed = !diag_have ||
                    memcmp(diag_mac, sps[si].mac, 6) != 0 ||
                    memcmp(diag_root, sps[si].root, 6) != 0 ||
                    memcmp(diag_seq, sps[si].channels,
                           AWDL_SCHED_SLOTS) != 0;
                if (!changed)
                    break;
                memcpy(diag_mac, sps[si].mac, 6);
                memcpy(diag_root, sps[si].root, 6);
                memcpy(diag_seq, sps[si].channels, AWDL_SCHED_SLOTS);
                diag_have = true;
                int s149 = 0;
                for (int k = 0; k < AWDL_SCHED_SLOTS; k++)
                    s149 += sps[si].channels[k] == 149;
                fprintf(stderr,
                        "[diag] seqchg up=%d subtype=%u slots149=%d ctr=%u "
                        "metric=%u depth=%u root=%02x:%02x:%02x:%02x:%02x:%02x "
                        "seq=",
                        opendrop_server_upload_active() ? 1 : 0,
                        f[30], s149, sps[si].counter, sps[si].metric,
                        sps[si].depth, sps[si].root[0], sps[si].root[1],
                        sps[si].root[2], sps[si].root[3], sps[si].root[4],
                        sps[si].root[5]);
                for (int k = 0; k < AWDL_SCHED_SLOTS; k++)
                    fprintf(stderr, "%u%s", sps[si].channels[k],
                            k == 15 ? "\n" : ",");
                /* Summarize the sync/election fields that accompany this change. */
                for (size_t pos = 40; pos + 3 <= len;) {
                    uint8_t tag = f[pos];
                    size_t tlen = (size_t)f[pos + 1] | ((size_t)f[pos + 2] << 8);
                    if (tlen > len - pos - 3)
                        break;
                    const uint8_t *v = f + pos + 3;
                    if (tag == 4 && tlen >= 33) {
                        fprintf(stderr,
                                "[diag] tlv4 ch=%u down=%u mch=%u period=%u "
                                "flags=0x%x pres=%u awseq=%u emb=%u/%u",
                                v[0], (unsigned)v[1] | ((unsigned)v[2] << 8),
                                v[3], (unsigned)v[5] | ((unsigned)v[6] << 8),
                                (unsigned)v[9] | ((unsigned)v[10] << 8),
                                v[27], (unsigned)v[29] | ((unsigned)v[30] << 8),
                                tlen > 33 ? v[33] : 0,
                                tlen > 34 ? v[34] : 0);
                        if (tlen >= 57)
                            fprintf(stderr, " emb0=%02x%02x emb8=%02x%02x",
                                    v[39], v[40], v[55], v[56]);
                        fprintf(stderr, "\n");
                    } else if (tag == 18) {
                        fprintf(stderr, "[diag] tlv18 len=%u enc=%u raw=",
                                (unsigned)tlen, tlen > 1 ? v[1] : 0);
                        for (size_t k = 6; k < tlen && k < 38; k++)
                            fprintf(stderr, "%02x%s", v[k],
                                    k + 1 == tlen || k == 37 ? "\n" : "");
                    } else if (tag == 24 && tlen >= 28) {
                        fprintf(stderr,
                                "[diag] tlv24 ctr=%u depth=%u metric=%u "
                                "selfmetric=%u\n",
                                (unsigned)v[12] | ((unsigned)v[13] << 8) |
                                    ((unsigned)v[14] << 16) |
                                    ((unsigned)v[15] << 24),
                                (unsigned)v[16], 
                                (unsigned)v[20] | ((unsigned)v[21] << 8) |
                                    ((unsigned)v[22] << 16) |
                                    ((unsigned)v[23] << 24),
                                (unsigned)v[24] | ((unsigned)v[25] << 8) |
                                    ((unsigned)v[26] << 16) |
                                    ((unsigned)v[27] << 24));
                    }
                    pos += 3 + tlen;
                }
                break;
            }
        }
        struct awdl_frame_info info;
        if (awdl_frame_parse(f, len, &info)) {
            if (g_bridge)
                (void)awdl_bridge_add_neighbor(g_bridge, info.src);
            if (g_dump_rx && info.subtype == AWDL_SUBTYPE_MIF) {
                fprintf(stderr,
                        "[airdropd] MIF src=%02x:%02x:%02x:%02x:%02x:%02x dst=%02x:%02x:%02x:%02x:%02x:%02x "
                        "master=%02x:%02x:%02x:%02x:%02x:%02x metric=%u cnt=%u ch=%u sched=%d tsfl=%u chanseq=",
                        info.src[0], info.src[1], info.src[2], info.src[3],
                        info.src[4], info.src[5], info.dst[0], info.dst[1],
                        info.dst[2], info.dst[3], info.dst[4], info.dst[5],
                        info.master[0], info.master[1], info.master[2],
                        info.master[3], info.master[4], info.master[5],
                        info.metric, info.counter, info.channel, sched_rc,
                        tsfl);
                for (int i = 0; i < 16; i++)
                    fprintf(stderr, "%u%s", info.chan_seq[i],
                            i == 15 ? "\n" : ",");
                static int mif_raw_logged;
                if (mif_raw_logged < 2) {
                    mif_raw_logged++;
                    fprintf(stderr, "[airdropd] MIF raw len=%u:", len);
                    for (uint32_t i = 0; i < len; i++)
                        fprintf(stderr, " %02x", f[i]);
                    fprintf(stderr, "\n");
                }
            }
        }
    }
    (void)awdl_on_rx_frame(frame, len, rssi);
}

#define TXQ_FRAME_MAX 1600
#define TX_BATCH_MAX 32
struct txb_item {
    uint16_t len;
    uint8_t data[TXQ_FRAME_MAX];
};
static struct txb_item g_txb[TX_BATCH_MAX];
static int g_txb_n;
static uint64_t g_txb_enq_us[TX_BATCH_MAX];

/* Queue bridge output into a 16-frame batch and submit via one USB bulk-OUT
 * (rtl8822cu_dev_tx_frames -> devourer send_packets). A deeper feed lets the
 * Kestrel MAC form multi-MPDU A-MPDUs. Runs on the main thread only, avoiding
 * cross-thread USB TX and pthread cond/mutex IPC. */
static uint64_t g_txb_flushes, g_txb_flushed_frames, g_txb_flush_max;

static void bridge_tx_flush(void)
{
    if (!g_txb_n || !g_radio)
        return;
    g_txb_flushes++;
    g_txb_flushed_frames += (uint64_t)g_txb_n;
    if ((uint64_t)g_txb_n > g_txb_flush_max)
        g_txb_flush_max = (uint64_t)g_txb_n;
    const void *frames[TX_BATCH_MAX];
    uint32_t lens[TX_BATCH_MAX];
    uint64_t now = host_mono_us();
    for (int i = 0; i < g_txb_n; i++) {
        frames[i] = g_txb[i].data;
        lens[i] = g_txb[i].len;
        uint64_t wait = now >= g_txb_enq_us[i] ? now - g_txb_enq_us[i] : 0;
        if (wait > g_txq_wait_max_us)
            g_txq_wait_max_us = wait;
    }
    uint64_t t0 = host_mono_us();
    int sent = rtl8822cu_dev_tx_frames(g_radio, frames, lens, g_txb_n);
    uint64_t dt = host_mono_us() - t0;
    g_tx_us += dt;
    g_tx_batches++;
    if (sent <= 0)
        g_tx_fail += (uint64_t)g_txb_n;
    else {
        if (sent > g_txb_n)
            sent = g_txb_n;
        g_tx_frames += (uint64_t)sent;
        if (sent < g_txb_n)
            g_tx_fail += (uint64_t)(g_txb_n - sent);
    }
    g_txb_n = 0;
}

static void tx_ba_ensure_peer(const uint8_t peer[6])
{
    if (!peer || (peer[0] & 1))
        return;
    if (g_tx_ba_inited && memcmp(g_tx_ba_peer, peer, 6) == 0)
        return;
    static const uint8_t bssid[6] = AWDL_BSSID_BYTES;
    awdl_ba_tx_init(&g_tx_ba, k_awdl_self_mac, peer, bssid);
    memcpy(g_tx_ba_peer, peer, 6);
    g_tx_ba_inited = true;
}

extern int g_awdl_tx_rexmit_flag;
static uint32_t csum16_add(uint32_t sum, const uint8_t *p, uint32_t len)
{
    while (len > 1u) {
        sum += ((uint32_t)p[0] << 8) | p[1];
        p += 2;
        len -= 2u;
    }
    if (len)
        sum += (uint32_t)p[0] << 8;
    return sum;
}

static int bridge_tx(const void *frame, uint32_t len, void *ctx)
{
    (void)ctx;
    if (!g_radio || !frame || len < 24 || len > TXQ_FRAME_MAX)
        return -1;
    const uint8_t *f = (const uint8_t *)frame;
    bool copied = false;
    if (!g_prefer_locked && (f[0] & 0x0cu) == 0x08u && !(f[4] & 1u) &&
        memcmp(f + 4, k_awdl_self_mac, 6) != 0)
        awdl_sched_prefer(f + 4);
    if (g_tx_ampdu_enable && (f[0] & 0x0cu) == 0x08u && !(f[4] & 1u)) {
        bool is_locked_target = g_prefer_locked &&
            memcmp(f + 4, g_prefer_lock_mac, 6) == 0;
        bool other_peer = g_tx_ba_inited &&
            memcmp(g_tx_ba_peer, f + 4, 6) != 0;
        /* There is only one TX BA session (single peer). During a locked
         * transfer only the locked peer may own it; other unicast traffic
         * (e.g. replies to a second AWDL peer) goes out as plain data so it
         * cannot reinitialize the in-progress session every few frames.
         * Without a lock, don't preempt an established session either. */
        if (is_locked_target ||
            (!g_prefer_locked &&
             (!other_peer || g_tx_ba.state == AWDL_BA_IDLE))) {
        tx_ba_ensure_peer(f + 4);
        if (g_tx_ba_inited && memcmp(g_tx_ba_peer, f + 4, 6) == 0) {
            uint64_t tnow = host_mono_us();
            bool qos_ok = false;
            /* Write the QoS-inserted frame directly into the batch slot so
             * the 802.11 payload is not copied twice (qos_frame -> g_txb). */
            if (awdl_ba_tx_active(&g_tx_ba) && g_tx_ba_hw_on &&
                len + 2 <= TXQ_FRAME_MAX &&
                awdl_ba_tx_prepare_qos(&g_tx_ba, f, len,
                                       g_txb[g_txb_n].data, TXQ_FRAME_MAX)) {
                {
                    uint16_t seq_used = g_tx_ba.pending_seq;
                    if (g_tx_qos_seq_count &&
                        (uint16_t)((g_tx_qos_last_seq + 1u) & 0xfffu) !=
                            seq_used)
                        g_tx_qos_seq_bad++;
                    if (!g_tx_qos_seq_count)
                        g_tx_qos_first_seq = seq_used;
                    g_tx_qos_last_seq = seq_used;
                    g_tx_qos_seq_count++;
                }
                awdl_ba_tx_confirm_submission(&g_tx_ba, true, tnow);
                f = g_txb[g_txb_n].data;
                len += 2;
                qos_ok = true;
                copied = true;
                g_tx_qos_frames++;
            } else if (g_tx_ba.state == AWDL_BA_IDLE) {
                awdl_ba_tx_start(&g_tx_ba, tnow);
                g_tx_ba_starts++;
                fprintf(stderr, "[airdropd] TX BA start seq=%u\n",
                        g_tx_ba.start_seq);
            }
            if (!qos_ok) {
                g_tx_plain_frames++;
                if (awdl_ba_tx_active(&g_tx_ba) && !g_tx_ba_hw_on)
                    g_tx_ba_off_frames++;
            }
        }
        }
    }
    if (len > TXQ_FRAME_MAX)
        return -1;
    g_txb[g_txb_n].len = (uint16_t)len;
    if (!copied)
        memcpy(g_txb[g_txb_n].data, f, len);
    g_txb_enq_us[g_txb_n] = host_mono_us();
    g_txb_n++;
    if (g_txb_n == TX_BATCH_MAX)
        bridge_tx_flush();
    return 0;
}

static void mdns_peer_found(const uint8_t mac[6], const char *instance,
                            uint16_t port, void *ctx)
{
    (void)ctx;
    if (memcmp(mac, k_awdl_self_mac, 6) == 0)
        return;
    (void)airdrop_mdns_note_peer(mac, instance, port);
    if (g_bridge)
        (void)awdl_bridge_add_neighbor(g_bridge, mac);
}

struct server_thread_arg {
    struct opendrop_server *srv;
    volatile int *stop;
};
static void *opendrop_server_thread(void *arg)
{
    struct server_thread_arg *a = arg;
    while (!*(a->stop)) {
        if (a->srv->fd >= 0)
            (void)opendrop_server_poll(a->srv);
        else
            break;
        platform_sleep_ms(5);
    }
    return NULL;
}

static void usage(const char *argv0)
{
    fprintf(stderr,
        "usage: %s [options]\n"
        "  --device-name NAME   AirDrop instance name (default " RTL_WIFI_CHIP_NAME "-AirDrop)\n"
        "  --save-dir DIR       directory for received files (default ./airdrop-save)\n"
        "  --iface NAME         AWDL link-local interface name (default awdl0)\n"
        "  --web-port PORT      WebUI/API port (default 8080, 0 = disable)\n"
        "  --port PORT          AirDrop HTTPS port (default 8770, also binds 8771)\n"
        "  --max-file-mb N      per-file limit (default 256)\n"
        "  --vid HEX --pid HEX  USB VID/PID (default 0bda:" RTL_WIFI_DEFAULT_PID_STR ")\n"
        "  --channel N          initial AWDL channel 6/44/149 (default 6)\n"
        "  --pin-channel N      pin channel 6/44/149 (default 0 = follow peer)\n"
        "  --width N            initial channel width 20/40/80 (default 20)\n"
        "  --rate SPEC          devourer TX mode, e.g. 6M, MCS7, VHT1SS_MCS0\n"
        "  --retry N            hardware retry limit (default 7)\n"
        "  --skip-reset         do not libusb_reset_device on open\n"
        "  --no-radio           run protocol stack without opening the USB radio\n"
        "  --no-bt              disable " RTL_WIFI_CHIP_NAME " Bluetooth / BLE wake\n"
        "  --require-bt         fail start if Bluetooth is unavailable\n"
        "  --bt-fw PATH         " RTL_WIFI_CHIP_NAME " BT firmware path\n"
        "  --cert PATH --key PATH  TLS identity (default DIR/airdrop_{cert,key}.pem)\n"
        "  --verbose            verbose driver logging\n"
        "  --diag               short-interval throughput diagnostics\n"
        "  --no-cca             disable primary-CCA and EDCCA TX gates\n"
        "  --no-rxba            decline RX ADDBA (single-frame RX path)\n"
        "  --no-amsdu           accept RX BA but advertise no A-MSDU\n"
        "  --no-rxreorder       bypass host 802.11 RX reorder (TCP reassembles)\n"
        "  --ack-now            send TCP ACK immediately for every data segment\n"
        "  --rx-workers N       concurrent USB bulk-IN workers (1..16, default 4)\n"
        "  --rx-agg-size N      USB RX-DMA aggregation size 1..5 (default 3)\n"
        "  --rx-agg-timeout N   USB RX-DMA aggregation timeout 1..32 (default 32)\n"
        "  --rx-reorder-timeout-ms N  host RX reorder gap timeout (default 50)\n"
        "  --tx-report N        TX CCX report sampling divisor (0=off, 1..32)\n"
        "  --ack-interval-us N  minimum spacing of pure TCP ACK TX (0=off)\n"
        "  --tx-ampdu           negotiate TX Block Ack and send TCP ACKs as A-MPDUs\n"
        "  --loopback-bench N   CPU<->" RTL_WIFI_CHIP_NAME " MAC loopback throughput matrix, N s/case\n"
        "  --force-master       advertise local AWDL root with 16/16 schedule\n"
        "  --dump-rx            log received 802.11 frames\n"
        "  --no-bridge          do not create the awdl0 TAP IPv6 bridge\n"
        "  --help\n",
        argv0);
}

static uint64_t host_mono_us(void)
{
    return (uint64_t)ktime_get() / 1000ull;
}

uint64_t txdiag_now_us(void)
{
    return host_mono_us();
}

static uint64_t g_lb_rx_frames, g_lb_rx_bytes, g_lb_rx_other;
static uint32_t g_lb_rx_last_len;

static void loopback_rx_cb(const void *frame, uint32_t len, int8_t rssi,
                           uint32_t tsfl, uint16_t rate, uint8_t bw,
                           bool ampdu, void *ctx)
{
    (void)rssi; (void)tsfl; (void)rate; (void)bw; (void)ampdu; (void)ctx;
    if (len < 24)
        return;
    const uint8_t *f = (const uint8_t *)frame;
    if (memcmp(f + 10, k_awdl_self_mac, 6) == 0 &&
        memcmp(f + 16, k_awdl_self_mac, 6) == 0) {
        g_lb_rx_frames++;
        g_lb_rx_bytes += len;
        g_lb_rx_last_len = len;
    } else {
        g_lb_rx_other++;
    }
}

static int run_mac_loopback_bench(struct rtl8822cu_dev *radio, uint8_t channel,
                                  uint8_t width, const char *rate, int seconds)
{
    static const struct { int frame_size; int batch; } cases[] = {
        { 2304, 16 }, { 2304, 3 }, { 2304, 1 }, { 1500, 3 }, { 256, 3 },
    };
    static uint8_t frames[16][2304];
    static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    const uint64_t t0 = host_mono_us();
    for (unsigned i = 0; i < 16; i++) {
        uint8_t *f = frames[i];
        f[0] = 0x08;
        f[1] = 0x00;
        memcpy(f + 4, bcast, 6);
        memcpy(f + 10, k_awdl_self_mac, 6);
        memcpy(f + 16, k_awdl_self_mac, 6);
        for (unsigned k = 24; k < sizeof(frames[i]); k++)
            f[k] = (uint8_t)(k * 131u + 7u);
    }

    rtl8822cu_dev_set_rx(radio, loopback_rx_cb, NULL);
    if (rtl8822cu_dev_set_mac_loopback(radio, true) != 0) {
        fprintf(stderr, "[loopback] MAC loopback enable failed\n");
        return 1;
    }
    fprintf(stderr,
            "[loopback] start ch=%u width=%uMHz rate=%s seconds_per_case=%d "
            "cases=%u (TX/RX bypass radio, MAC direct loopback)\n",
            channel, width, rate ? rate : "?", seconds,
            (unsigned)(sizeof(cases) / sizeof(cases[0])));

    int seq = 0;
    for (unsigned ci = 0; ci < sizeof(cases) / sizeof(cases[0]); ci++) {
        const int fsize = cases[ci].frame_size;
        const int batch = cases[ci].batch;
        struct rtl8822cu_dev_rx_timing r0, r1;
        rtl8822cu_dev_rx_timing_stats(radio, &r0);
        uint64_t tx0_sub = 0, tx0_fail = 0;
        uint32_t tx0_inflight = 0;
        rtl8822cu_dev_tx_stats(radio, &tx0_sub, &tx0_fail, &tx0_inflight);
        g_lb_rx_frames = 0;
        g_lb_rx_bytes = 0;
        g_lb_rx_other = 0;
        g_lb_rx_last_len = 0;

        uint64_t start_us = host_mono_us();
        uint64_t deadline_us = start_us + (uint64_t)seconds * 1000000ull;
        uint64_t sent_frames = 0, sent_bytes = 0, failed_calls = 0;
        const void *ptrs[16];
        uint32_t lens[16];
        while (host_mono_us() < deadline_us) {
            for (int i = 0; i < batch; i++) {
                uint16_t s = (uint16_t)((seq + i) & 0x0fff);
                frames[i][22] = (uint8_t)(s << 4);
                frames[i][23] = (uint8_t)(s >> 4);
                ptrs[i] = frames[i];
                lens[i] = (uint32_t)fsize;
            }
            int n = rtl8822cu_dev_tx_frames(radio, ptrs, lens, batch);
            if (n > 0) {
                seq = (seq + n) & 0x0fff;
                sent_frames += (uint64_t)n;
                sent_bytes += (uint64_t)n * (uint64_t)fsize;
            } else {
                failed_calls++;
                usleep(200);
            }
            (void)rtl8822cu_dev_poll(radio);
        }
        uint64_t send_end_us = host_mono_us();
        uint64_t drain_end_us = send_end_us + 300000ull;
        while (host_mono_us() < drain_end_us) {
            (void)rtl8822cu_dev_poll(radio);
            platform_sleep_ms(1);
        }
        uint64_t end_us = host_mono_us();
        (void)tx0_inflight;
        uint64_t tx_sub = 0, tx_fail = 0;
        uint32_t tx_infl = 0;
        rtl8822cu_dev_tx_stats(radio, &tx_sub, &tx_fail, &tx_infl);
        rtl8822cu_dev_rx_timing_stats(radio, &r1);
        uint64_t send_us = send_end_us > start_us ? send_end_us - start_us : 1;
        uint64_t total_us = end_us > start_us ? end_us - start_us : 1;
        uint64_t tx_mbps_m = sent_bytes * 1000ull / send_us;
        uint64_t rx_mbps_m = g_lb_rx_bytes * 1000ull / send_us;
        uint64_t usb_bytes = r1.usb_rx_bytes - r0.usb_rx_bytes;
        uint64_t usb_ok = r1.usb_rx_ok - r0.usb_rx_ok;
        uint64_t usb_to = r1.usb_rx_timeouts - r0.usb_rx_timeouts;
        uint64_t usb_err = r1.usb_rx_errs - r0.usb_rx_errs;
        uint64_t crc_data = r1.crc_data - r0.crc_data;
        fprintf(stderr,
                "[loopback] case frame=%d batch=%d send_ms=%llu drain_ms=%llu\n",
                fsize, batch,
                (unsigned long long)(send_us / 1000ull),
                (unsigned long long)((end_us - send_end_us) / 1000ull));
        fprintf(stderr,
                "[loopback] tx frames=%llu bytes=%llu MBps=%llu.%03llu "
                "failed_calls=%llu tx_sub=%llu tx_fail=%llu inflight=%u\n",
                (unsigned long long)sent_frames,
                (unsigned long long)sent_bytes,
                (unsigned long long)(tx_mbps_m / 1000ull),
                (unsigned long long)(tx_mbps_m % 1000ull),
                (unsigned long long)failed_calls,
                (unsigned long long)(tx_sub - tx0_sub),
                (unsigned long long)(tx_fail - tx0_fail),
                tx_infl);
        fprintf(stderr,
                "[loopback] rx matched=%llu bytes=%llu MBps=%llu.%03llu "
                "other=%llu last_len=%u dropped=%u usb_ok=%llu usb_bytes=%llu "
                "usb_timeouts=%llu usb_errs=%llu usb_max_len=%u crc_data=%llu\n",
                (unsigned long long)g_lb_rx_frames,
                (unsigned long long)g_lb_rx_bytes,
                (unsigned long long)(rx_mbps_m / 1000ull),
                (unsigned long long)(rx_mbps_m % 1000ull),
                (unsigned long long)g_lb_rx_other,
                g_lb_rx_last_len, rtl8822cu_dev_rx_dropped(radio),
                (unsigned long long)usb_ok, (unsigned long long)usb_bytes,
                (unsigned long long)usb_to, (unsigned long long)usb_err,
                r1.usb_rx_max_len, (unsigned long long)crc_data);
    }
    (void)rtl8822cu_dev_set_mac_loopback(radio, false);
    fprintf(stderr, "[loopback] done elapsed_ms=%llu\n",
            (unsigned long long)((host_mono_us() - t0) / 1000ull));
    return 0;
}

/* Temporary finsh diagnostics for device -> iPhone send tests. */
#define ASEND_PATH_MAX 256
#define ASEND_NAME_MAX 128

struct manual_send_ctx {
    uint8_t mac[6];
    uint16_t port;
    char path[ASEND_PATH_MAX];
    char filename[ASEND_NAME_MAX];
    uint64_t size;
};

static struct manual_send_ctx g_send_ctx;
static volatile int g_send_busy;

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static int parse_mac_arg(const char *s, uint8_t out[6])
{
    int n = 0, hi = -1;
    if (!s)
        return -1;
    for (; *s; s++) {
        if (*s == ':' || *s == '-') {
            if (hi >= 0)
                return -1;
            continue;
        }
        int v = hex_nibble(*s);
        if (v < 0 || n >= 6)
            return -1;
        if (hi < 0) {
            hi = v;
        } else {
            out[n++] = (uint8_t)((hi << 4) | v);
            hi = -1;
        }
    }
    return (n == 6 && hi < 0) ? 0 : -1;
}

static void fmt_mac(const uint8_t m[6], char out[18])
{
    snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x",
             m[0], m[1], m[2], m[3], m[4], m[5]);
}

static int apeers_cmd(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    struct airdrop_mdns_peer peers[AIRDROP_MDNS_PEERS_MAX];
    int n = airdrop_mdns_get_peers(peers, AIRDROP_MDNS_PEERS_MAX);
    printf("APEERS count=%d ifindex=%u default_port=%u\n", n,
           (unsigned)platform_get_ifindex(), (unsigned)platform_airdrop_port());
    for (int i = 0; i < n; i++) {
        char mac[18];
        fmt_mac(peers[i].addr, mac);
        printf("APEER idx=%d mac=%s port=%u instance=\"%s\"\n",
               i, mac, (unsigned)peers[i].port, peers[i].instance);
    }
    return 0;
}

static int agen_cmd(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "/mnt/E/airdrop/send10m.bin";
    uint64_t total = argc > 2 ? strtoull(argv[2], NULL, 0)
                              : (10ull * 1024ull * 1024ull);
    if (!total || total > (128ull * 1024ull * 1024ull)) {
        printf("AGEN_FAIL invalid size=%llu\n", (unsigned long long)total);
        return -1;
    }
    const size_t chunk = 64 * 1024;
    uint8_t *buf = malloc(chunk);
    FILE *f = fopen(path, "wb");
    if (!buf || !f) {
        printf("AGEN_FAIL open path=%s errno=%d\n", path, (int)errno);
        if (f)
            fclose(f);
        free(buf);
        return -1;
    }
    uint32_t st = 0x9e3779b9u ^ 0x5a5a1234u;
    uint64_t left = total, done = 0;
    uint64_t t0 = platform_uptime_ms();
    int rc = 0;
    while (left) {
        size_t want = left > chunk ? chunk : (size_t)left;
        /* Incompressible deterministic payload so DVZip stores it raw. */
        for (size_t i = 0; i + 4 <= want; i += 4) {
            st ^= st << 13;
            st ^= st >> 17;
            st ^= st << 5;
            buf[i] = (uint8_t)st;
            buf[i + 1] = (uint8_t)(st >> 8);
            buf[i + 2] = (uint8_t)(st >> 16);
            buf[i + 3] = (uint8_t)(st >> 24);
        }
        uint32_t tail = st;
        for (size_t i = want & ~(size_t)3; i < want; i++) {
            tail ^= tail << 13;
            tail ^= tail >> 17;
            tail ^= tail << 5;
            buf[i] = (uint8_t)tail;
        }
        if (fwrite(buf, 1, want, f) != want) {
            rc = -1;
            break;
        }
        done += want;
        left -= want;
    }
    if (fclose(f) != 0)
        rc = -1;
    free(buf);
    uint64_t elapsed = platform_uptime_ms() - t0;
    if (rc != 0)
        printf("AGEN_FAIL path=%s wrote=%llu/%llu errno=%d\n", path,
               (unsigned long long)done, (unsigned long long)total,
               (int)errno);
    else
        printf("AGEN_OK path=%s bytes=%llu elapsed_ms=%llu\n", path,
               (unsigned long long)done, (unsigned long long)elapsed);
    return rc;
}

static void *manual_send_thread(void *arg)
{
    struct manual_send_ctx *c = arg;
    char mac[18];
    fmt_mac(c->mac, mac);
    uint64_t t0 = platform_uptime_ms();
    printf("[asend] start peer=%s port=%u file=\"%s\" size=%llu\n",
           mac, (unsigned)c->port, c->filename,
           (unsigned long long)c->size);
    int rc = airdrop_send_file_path(c->mac, c->port, c->filename,
                                    c->path, c->size);
    uint64_t elapsed = platform_uptime_ms() - t0;
    uint64_t bps = elapsed ? c->size * 1000ull / elapsed : 0;
    printf("[asend] done rc=%d peer=%s port=%u bytes=%llu elapsed_ms=%llu "
           "Bps=%llu MBps_x100=%llu\n",
           rc, mac, (unsigned)c->port, (unsigned long long)c->size,
           (unsigned long long)elapsed, (unsigned long long)bps,
           (unsigned long long)(bps * 100ull / (1024ull * 1024ull)));
    g_send_busy = 0;
    g_prefer_locked = false;
    return NULL;
}

static int asend_cmd(int argc, char **argv)
{
    if (g_send_busy) {
        printf("ASEND_BUSY\n");
        return -1;
    }
    const char *path = argc > 1 ? argv[1] : "/mnt/E/airdrop/send10m.bin";
    struct airdrop_mdns_peer peers[AIRDROP_MDNS_PEERS_MAX];
    int npeers = airdrop_mdns_get_peers(peers, AIRDROP_MDNS_PEERS_MAX);
    struct manual_send_ctx c;
    memset(&c, 0, sizeof(c));
    snprintf(c.path, sizeof(c.path), "%s", path);
    if (argc > 2) {
        if (parse_mac_arg(argv[2], c.mac) != 0) {
            printf("ASEND_FAIL invalid mac=%s\n", argv[2]);
            return -1;
        }
    } else if (npeers > 0) {
        memcpy(c.mac, peers[0].addr, 6);
    } else {
        printf("ASEND_FAIL no mDNS peers\n");
        return -1;
    }
    if (argc > 3) {
        int p = atoi(argv[3]);
        if (p <= 0 || p > 65535) {
            printf("ASEND_FAIL invalid port=%s\n", argv[3]);
            return -1;
        }
        c.port = (uint16_t)p;
    } else {
        for (int i = 0; i < npeers; i++) {
            if (memcmp(peers[i].addr, c.mac, 6) == 0 && peers[i].port) {
                c.port = peers[i].port;
                break;
            }
        }
        if (!c.port)
            c.port = platform_airdrop_port();
    }
    if (argc > 4) {
        snprintf(c.filename, sizeof(c.filename), "%s", argv[4]);
    } else {
        const char *base = strrchr(c.path, '/');
        base = (base && base[1]) ? base + 1 : c.path;
        snprintf(c.filename, sizeof(c.filename), "%s", base);
    }
    FILE *f = fopen(c.path, "rb");
    if (!f) {
        printf("ASEND_FAIL open path=%s errno=%d\n", c.path, (int)errno);
        return -1;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        printf("ASEND_FAIL seek path=%s\n", c.path);
        fclose(f);
        return -1;
    }
    long sz = ftell(f);
    fclose(f);
    if (sz <= 0) {
        printf("ASEND_FAIL size path=%s size=%ld\n", c.path, sz);
        return -1;
    }
    c.size = (uint64_t)sz;
    if (g_bridge)
        (void)awdl_bridge_add_neighbor(g_bridge, c.mac);
    memcpy(g_prefer_lock_mac, c.mac, 6);
    g_prefer_locked = true;
    awdl_sched_prefer(c.mac);
    g_send_ctx = c;
    g_send_busy = 1;
    pthread_t tid;
    pthread_attr_t attr;
    int rc = pthread_attr_init(&attr);
    if (rc == 0) {
        pthread_attr_setstacksize(&attr, 256 * 1024);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        rc = pthread_create(&tid, &attr, manual_send_thread, &g_send_ctx);
        pthread_attr_destroy(&attr);
    }
    if (rc != 0) {
        g_send_busy = 0;
        g_prefer_locked = false;
        printf("ASEND_FAIL spawn rc=%d\n", rc);
        return -1;
    }
    char mac[18];
    fmt_mac(c.mac, mac);
    printf("ASEND_ACCEPTED peer=%s port=%u file=\"%s\" size=%llu\n",
           mac, (unsigned)c.port, c.filename,
           (unsigned long long)c.size);
    return 0;
}

FINSH_FUNCTION_EXPORT_ALIAS(apeers_cmd, __cmd_apeers, list discovered AirDrop peers);
FINSH_FUNCTION_EXPORT_ALIAS(agen_cmd, __cmd_agen, generate outbound test file);
FINSH_FUNCTION_EXPORT_ALIAS(asend_cmd, __cmd_asend, send file to AirDrop peer);


int main(int argc, char **argv)
{
    struct airdrop_config cfg = {
        .device_name = RTL_WIFI_CHIP_NAME "-Drop",
#if defined(RTL8822CS_DRIVER)
        .save_dir = "/ram/airdrop",
#else
        .save_dir = "/mnt/E/airdrop",
#endif
        .max_file_mb = 4096,
        .allow_everyone = true,
        .enable_send = true,
    };
    const char *iface = "awdl0";
    const char *bt_fw = RTL_WIFI_DEFAULT_BT_FW;
    const char *cert = NULL;
    const char *key = NULL;
    uint16_t vid = 0x0bda, pid = RTL_WIFI_DEFAULT_PID;
    uint8_t channel = 6, width = 20;
    int pin_channel = 0;
    int retry = 7;
    int web_port = 8080;
    int airdrop_port = 8770;
    const char *rate = "6M";
    bool no_radio = false, no_bt = false, require_bt = false;
    bool skip_reset = false, verbose = false, dump_rx = false, diag = false;
    bool no_bridge = false, no_cca = false;
    bool no_rxba = false, no_amsdu = false, ack_now = false;
    bool no_rxreorder = false;
    bool force_master = false;
    int rx_workers = 4;
    int rx_agg_size = 0, rx_agg_timeout = 0;
    int rx_reorder_timeout_ms = 0;
    int tx_report = 0;
    int ack_interval_us = 0;
    int loopback_seconds = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        #define NEXT() (i + 1 < argc ? argv[++i] : NULL)
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            usage(argv[0]);
            return 0;
        } else if (strcmp(a, "--device-name") == 0 && NEXT()) {
            cfg.device_name = argv[i];
        } else if (strcmp(a, "--save-dir") == 0 && NEXT()) {
            cfg.save_dir = argv[i];
        } else if (strcmp(a, "--iface") == 0 && NEXT()) {
            iface = argv[i];
        } else if (strcmp(a, "--web-port") == 0 && NEXT()) {
            web_port = atoi(argv[i]);
        } else if (strcmp(a, "--port") == 0 && NEXT()) {
            airdrop_port = atoi(argv[i]);
        } else if (strcmp(a, "--max-file-mb") == 0 && NEXT()) {
            cfg.max_file_mb = (uint32_t)strtoul(argv[i], NULL, 0);
        } else if (strcmp(a, "--vid") == 0 && NEXT()) {
            vid = (uint16_t)strtoul(argv[i], NULL, 16);
        } else if (strcmp(a, "--pid") == 0 && NEXT()) {
            pid = (uint16_t)strtoul(argv[i], NULL, 16);
        } else if (strcmp(a, "--channel") == 0 && NEXT()) {
            channel = (uint8_t)strtoul(argv[i], NULL, 0);
        } else if (strcmp(a, "--pin-channel") == 0 && NEXT()) {
            pin_channel = atoi(argv[i]);
        } else if (strcmp(a, "--width") == 0 && NEXT()) {
            width = (uint8_t)strtoul(argv[i], NULL, 0);
        } else if (strcmp(a, "--rate") == 0 && NEXT()) {
            rate = argv[i];
        } else if (strcmp(a, "--retry") == 0 && NEXT()) {
            retry = atoi(argv[i]);
        } else if (strcmp(a, "--skip-reset") == 0) {
            skip_reset = true;
        } else if (strcmp(a, "--no-radio") == 0) {
            no_radio = true;
        } else if (strcmp(a, "--no-bt") == 0) {
            no_bt = true;
        } else if (strcmp(a, "--require-bt") == 0) {
            require_bt = true;
        } else if (strcmp(a, "--bt-fw") == 0 && NEXT()) {
            bt_fw = argv[i];
        } else if (strcmp(a, "--cert") == 0 && NEXT()) {
            cert = argv[i];
        } else if (strcmp(a, "--key") == 0 && NEXT()) {
            key = argv[i];
        } else if (strcmp(a, "--verbose") == 0) {
            verbose = true;
        } else if (strcmp(a, "--diag") == 0) {
            diag = true;
        } else if (strcmp(a, "--dump-rx") == 0) {
            dump_rx = true;
        } else if (strcmp(a, "--no-bridge") == 0) {
            no_bridge = true;
        } else if (strcmp(a, "--no-cca") == 0) {
            no_cca = true;
        } else if (strcmp(a, "--no-rxba") == 0) {
            no_rxba = true;
        } else if (strcmp(a, "--no-amsdu") == 0) {
            no_amsdu = true;
        } else if (strcmp(a, "--no-rxreorder") == 0) {
            no_rxreorder = true;
        } else if (strcmp(a, "--ack-now") == 0) {
            ack_now = true;
        } else if (strcmp(a, "--force-master") == 0) {
            force_master = true;
        } else if (strcmp(a, "--rx-workers") == 0 && NEXT()) {
            rx_workers = atoi(argv[i]);
            if (rx_workers < 1 || rx_workers > 16)
                rx_workers = 4;
        } else if (strcmp(a, "--rx-agg-size") == 0 && NEXT()) {
            rx_agg_size = atoi(argv[i]);
            if (rx_agg_size < 1 || rx_agg_size > 5)
                rx_agg_size = 0;
        } else if (strcmp(a, "--rx-agg-timeout") == 0 && NEXT()) {
            rx_agg_timeout = atoi(argv[i]);
            if (rx_agg_timeout < 1 || rx_agg_timeout > 0x20)
                rx_agg_timeout = 0;
        } else if (strcmp(a, "--rx-reorder-timeout-ms") == 0 && NEXT()) {
            rx_reorder_timeout_ms = atoi(argv[i]);
            if (rx_reorder_timeout_ms < 1 || rx_reorder_timeout_ms > 1000)
                rx_reorder_timeout_ms = 0;
        } else if (strcmp(a, "--tx-report") == 0 && NEXT()) {
            tx_report = atoi(argv[i]);
            if (tx_report < 1 || tx_report > 32)
                tx_report = 0;
        } else if (strcmp(a, "--ack-interval-us") == 0 && NEXT()) {
            ack_interval_us = atoi(argv[i]);
            if (ack_interval_us < 0 || ack_interval_us > 1000000)
                ack_interval_us = 0;
        } else if (strcmp(a, "--tx-ampdu") == 0) {
            g_tx_ampdu_enable = true;
        } else if (strcmp(a, "--loopback-bench") == 0 && NEXT()) {
            loopback_seconds = atoi(argv[i]);
            if (loopback_seconds < 1 || loopback_seconds > 30)
                loopback_seconds = 0;
        } else {
            fprintf(stderr, "unknown/incomplete option: %s\n", a);
            usage(argv[0]);
            return 2;
        }
        #undef NEXT
    }

    if (pin_channel != 0 && pin_channel != 6 && pin_channel != 44 &&
        pin_channel != 149) {
        fprintf(stderr, "[airdropd] invalid --pin-channel %d\n", pin_channel);
        return 2;
    }
    if (channel != 6 && channel != 44 && channel != 149) {
        fprintf(stderr, "[airdropd] invalid --channel %u (use 6/44/149)\n",
                channel);
        return 2;
    }
    if (pin_channel) {
        channel = (uint8_t)pin_channel;
        if (channel > 14)
            width = 80;
    }

    const char *rxba_env = env_get("AIRDROP_RX_BA");
    if (rxba_env)
        g_rx_ba_enable = atoi(rxba_env) != 0;
    const char *amsdu_env = env_get("AIRDROP_RX_AMSDU");
    if (amsdu_env)
        g_rx_amsdu_enable = atoi(amsdu_env) != 0;
    uint64_t reorder_timeout_ms =
        AWDL_RX_REORDER_TIMEOUT_US / 1000ull;
    const char *rto_env = env_get("AIRDROP_RX_REORDER_TIMEOUT_MS");
    if (rto_env && atoi(rto_env) >= 1)
        reorder_timeout_ms = (uint64_t)atoi(rto_env);
    if (rx_reorder_timeout_ms > 0)
        reorder_timeout_ms = (uint64_t)rx_reorder_timeout_ms;
    awdl_rx_reorder_set_timeout_us(reorder_timeout_ms * 1000ull);
    if (no_rxba)
        g_rx_ba_enable = false;
    if (no_amsdu)
        g_rx_amsdu_enable = false;
    if (no_rxreorder)
        g_rx_reorder_enable = false;
    if (ack_now)
        lwip_tcp_ack_immediate = 1;
    fprintf(stderr,
            "[airdropd] RX policy: ba=%s amsdu=%s reorder=%s ack=%s "
            "workers=%d agg=%d/%d ack_pace_us=%d timeout_ms=%llu master=%s\n",
            g_rx_ba_enable ? "accept" : "decline",
            g_rx_amsdu_enable ? "on" : "off",
            g_rx_reorder_enable ? "host" : "off",
            lwip_tcp_ack_immediate ? "immediate" : "delayed",
            rx_workers, rx_agg_size ? rx_agg_size : 3,
            rx_agg_timeout ? rx_agg_timeout : 0x20,
            ack_interval_us,
            (unsigned long long)reorder_timeout_ms,
            force_master ? "claim" : "follow");

    struct storage_config scfg = {
        .mount_point = cfg.save_dir,
        .reserve_mb = 16,
    };
    if (storage_init(&scfg) != 0) {
        fprintf(stderr, "[airdropd] cannot initialise save dir %s\n",
                cfg.save_dir);
        return 1;
    }
    (void)ui_init();
    (void)wifi_mgmt_init();

    struct rtl8822cu_dev *radio = NULL;
    struct rtl8822cu_bt_melis *bt = NULL;
    bool bt_opened_early = false;
    bool event_ready = !no_radio &&
        rt_event_init(&g_io_ready, "awdlio", RT_IPC_FLAG_FIFO) == RT_EOK;
    if (!no_radio) {
        int usb_rc = rtl8822cu_usb_melis_init();
        printf("[airdropd] " RTL_WIFI_CHIP_NAME " usb_melis_init rc=%d\n", usb_rc);
        for (int i = 0; i < 50 && !rtl8822cu_usb_melis_wifi_present(); ++i)
            rt_thread_mdelay(100);
        printf("[airdropd] usb wifi present=%d bt present=%d\n",
               rtl8822cu_usb_melis_wifi_present(),
               rtl8822cu_usb_melis_bt_present());
#if defined(RTL8852CU_DRIVER)
        /* RTL8852CU combo: the BT HCI function can sit unresponsive to HCI
         * until the composite USB device is port-reset (Linux rtw89/btusb
         * does the same before bring-up). */
        int rrc = rtl8822cu_usb_melis_reset();
        printf("[airdropd] USB composite reset rc=%d\n", rrc);
        rt_thread_mdelay(300);
#endif
        /* Bring BT up before the Kestrel WiFi init: the combo BT ROM stops
         * answering HCI control requests once WiFi powers/resets the chip. */
        if (!no_bt) {
            struct rtl8822cu_bt_melis_config bcfg;
            memset(&bcfg, 0, sizeof(bcfg));
            bcfg.rom_version = RTL_WIFI_BT_ROM_VERSION;
            bcfg.key_id = 0;
            bcfg.fw_path = bt_fw;
            char berr[256] = {0};
            bt = rtl8822cu_bt_melis_open(&bcfg, berr, sizeof(berr));
            bt_opened_early = true;
            if (!bt) {
                fprintf(stderr, "[airdropd] Bluetooth unavailable: %s\n", berr);
                if (require_bt)
                    goto fail;
            } else {
                if (!rtl8822cu_bt_melis_fw_loaded(bt))
                    fprintf(stderr,
                            "[airdropd] Bluetooth firmware download failed (rc=%d); "
                            "trying already-running controller\n",
                            rtl8822cu_bt_melis_fw_status(bt));
                else if (verbose)
                    fprintf(stderr, "[airdropd] Bluetooth firmware downloaded\n");
                airdrop_set_bt(rtl8822cu_bt_melis_hci_ops(bt));
            }
        }
        struct rtl8822cu_dev_config rcfg;
        memset(&rcfg, 0, sizeof(rcfg));
        rcfg.vid = vid;
        rcfg.pid = pid;
        rcfg.channel = channel;
        rcfg.width_mhz = width;
        rcfg.tx_mode = rate;
        rcfg.retry_limit = retry;
        rcfg.skip_reset = skip_reset;
        rcfg.enable_rx = true;
        rcfg.rx_urbs = rx_workers;
        rcfg.rx_agg_size = rx_agg_size;
        rcfg.rx_agg_timeout = rx_agg_timeout;
        rcfg.tx_report = tx_report;
        rcfg.rx_keep_corrupted = loopback_seconds > 0;
        rcfg.rx_notify = event_ready ? notify_io : NULL;
#if defined(RTL8852CU_DRIVER)
        rcfg.log_level = 2; /* Info: print Kestrel die-id/FW/PHY bring-up */
#else
        rcfg.log_level = env_get("AIRDROP_DRIVER_LOG") ? 2 : 3;
#endif
        char err[256] = {0};
        if (verbose)
            fprintf(stderr, "[airdropd] opening " RTL_WIFI_CHIP_NAME " radio...\n");
        radio = rtl8822cu_dev_open(&rcfg, err, sizeof(err));
        if (!radio) {
            fprintf(stderr, "[airdropd] radio open failed: %s\n", err);
            return 1;
        }
        if (verbose)
            fprintf(stderr, "[airdropd] radio opened\n");
        if (rtl8822cu_dev_bind_raw(radio) != 0) {
            fprintf(stderr, "[airdropd] failed to bind raw AWDL backend\n");
            rtl8822cu_dev_close(radio);
            return 1;
        }
        g_radio = radio;
        rtl8822cu_dev_set_rx(radio, radio_rx_trampoline, NULL);
        rtl8822cu_dev_set_rx_data_filter(radio, k_awdl_self_mac);
#if defined(RTL8852CU_DRIVER)
        if (rtl8822cu_dev_set_ack_responder(radio, k_awdl_self_mac) == 0) {
            fprintf(stderr, "[airdropd] hardware ACK responder armed\n");
        } else {
            static const uint8_t awdl_bssid[6] = AWDL_BSSID_BYTES;
            if (rtl8852cu_dev_set_station_identity(
                    radio, k_awdl_self_mac, awdl_bssid) == 0)
                fprintf(stderr,
                        "[airdropd] Kestrel station identity armed "
                        "(hardware ACK + RX BlockAck)\n");
            else
                fprintf(stderr,
                        "[airdropd] hardware ACK responder unavailable\n");
        }
#else
        if (rtl8822cu_dev_set_ack_responder(radio, k_awdl_self_mac) == 0)
            fprintf(stderr, "[airdropd] hardware ACK responder armed\n");
        else
            fprintf(stderr, "[airdropd] hardware ACK responder unavailable\n");
#endif
#if defined(RTL8852CU_DRIVER)
        rtl8852cu_dev_log_rx_path(radio);
        rtl8852cu_dev_log_cam(radio);
#endif
        {
            bool cca_p = false, cca_e = false;
            if (rtl8822cu_dev_get_cca(radio, &cca_p, &cca_e) == 0) {
                fprintf(stderr,
                        "[airdropd] CCA gates primary=%s edcca=%s\n",
                        cca_p ? "OFF" : "on", cca_e ? "OFF" : "on");
                const char *cca_env = env_get("AIRDROP_CCA");
                if (no_cca || (cca_env && atoi(cca_env) == 0)) {
                    if (rtl8822cu_dev_set_cca(radio, true, true) == 0)
                        fprintf(stderr, "[airdropd] CCA gates disabled\n");
                } else if (!cca_env || atoi(cca_env) != 0) {
                    if (cca_p || cca_e) {
                        if (rtl8822cu_dev_set_cca(radio, false, false) == 0)
                            fprintf(stderr, "[airdropd] CCA gates enabled\n");
                    }
                }
            } else {
                fprintf(stderr, "[airdropd] CCA gate read unavailable\n");
            }
            const char *pwr_env = env_get("AIRDROP_TX_POWER_QDB");
            if (pwr_env) {
                int qdb = atoi(pwr_env);
                int applied = rtl8822cu_dev_set_tx_power_offset(radio, qdb);
                fprintf(stderr, "[airdropd] TX power offset %d qdB -> %d qdB\n",
                        qdb, applied);
            }
        }
        struct rtl8822cu_dev_info info;
        memset(&info, 0, sizeof(info));
        if (verbose)
            fprintf(stderr, "[airdropd] querying radio info...\n");
        if (rtl8822cu_dev_get_info(radio, &info) == 0) {
            fprintf(stderr,
                    "[airdropd] radio: %s (%s) ch=%u/%uMHz rx=%d\n",
                    info.chip_name, info.marketing_names,
                    info.channel, info.width_mhz,
                    info.rx_running ? 1 : 0);
        }
    } else {
        fprintf(stderr, "[airdropd] running without radio (--no-radio)\n");
    }

    if (loopback_seconds > 0 && radio) {
        int brc = run_mac_loopback_bench(radio, channel, width, rate,
                                         loopback_seconds);
        g_radio = NULL;
        rtl8822cu_dev_close(radio);
        return brc;
    }

    if (!no_bt && !bt_opened_early) {
        struct rtl8822cu_bt_melis_config bcfg;
        memset(&bcfg, 0, sizeof(bcfg));
        bcfg.rom_version = RTL_WIFI_BT_ROM_VERSION;
        bcfg.key_id = 0;
        bcfg.fw_path = bt_fw;
        char berr[256] = {0};
        bt = rtl8822cu_bt_melis_open(&bcfg, berr, sizeof(berr));
        if (!bt) {
            fprintf(stderr, "[airdropd] Bluetooth unavailable: %s\n", berr);
            if (require_bt)
                goto fail;
        } else {
            if (!rtl8822cu_bt_melis_fw_loaded(bt))
                fprintf(stderr,
                        "[airdropd] Bluetooth firmware download failed (rc=%d); "
                        "trying already-running controller\n",
                        rtl8822cu_bt_melis_fw_status(bt));
            else if (verbose)
                fprintf(stderr, "[airdropd] Bluetooth firmware downloaded\n");
            airdrop_set_bt(rtl8822cu_bt_melis_hci_ops(bt));
        }
    }

    g_dump_rx = dump_rx;
    cfg.port = (uint16_t)airdrop_port;

    /* Bring up awdl0 TAP (needs CAP_NET_ADMIN / root) for genuine IPv6/TCP/TLS
     * AirDrop transport. */
    if (!no_bridge && !no_radio) {
        static const uint8_t bssid[6] = AWDL_BSSID_BYTES;
        struct awdl_bridge_config bcfg;
        bcfg.ifname = iface;
        bcfg.tx_notify = event_ready ? notify_io : NULL;
        memcpy(bcfg.self_mac, k_awdl_self_mac, 6);
        memcpy(bcfg.bssid, bssid, 6);
        char berr[256] = {0};
        g_bridge = awdl_bridge_open(&bcfg, berr, sizeof(berr));
        if (g_bridge) {
            platform_set_ifindex((uint32_t)awdl_bridge_ifindex(g_bridge));
            awdl_bridge_set_ack_interval_us(g_bridge,
                                            (uint32_t)ack_interval_us);
            const uint8_t *ip6 = awdl_bridge_ipv6(g_bridge);
            fprintf(stderr,
                    "[airdropd] L3 bridge %s ifindex=%d ipv6=fe80::%02x%02x:%02x%02x:%02x%02x:%02x%02x\n",
                    iface, awdl_bridge_ifindex(g_bridge),
                    ip6[8], ip6[9], ip6[10], ip6[11], ip6[12], ip6[13],
                    ip6[14], ip6[15]);
        } else {
            fprintf(stderr,
                    "[airdropd] TAP bridge %s unavailable: %s (needs CAP_NET_ADMIN; "
                    "run sudo scripts/install-udev.sh after building)\n",
                    iface, berr);
        }
    }

    platform_set_paths(cfg.save_dir, iface);
    if (cert || key)
        platform_set_identity(cert, key);
    platform_set_airdrop_port((uint16_t)airdrop_port);
    const struct opendrop_transport_ops *transport = platform_airdrop_transport();
    if (transport)
        (void)airdrop_set_transport(transport);

    airdrop_set_verbose(verbose);
    if (airdrop_init(&cfg) != 0) {
        fprintf(stderr, "[airdropd] airdrop_init failed\n");
        goto fail;
    }
    {
        char sid[32];
        snprintf(sid, sizeof(sid), "%02x%02x%02x%02x%02x%02x",
                 k_awdl_self_mac[0], k_awdl_self_mac[1], k_awdl_self_mac[2],
                 k_awdl_self_mac[3], k_awdl_self_mac[4], k_awdl_self_mac[5]);
        (void)awdl_set_service_id(sid);
        if (awdl_sched_init(k_awdl_self_mac, sid, channel) != 0) {
            fprintf(stderr, "[airdropd] AWDL scheduler init failed (channel %u)\n",
                    channel);
            goto fail;
        }
        awdl_sched_set_width(width);
        awdl_sched_set_force_master(force_master);
    }
    if (airdrop_start() != 0) {
        fprintf(stderr, "[airdropd] airdrop_start failed\n");
        goto fail;
    }
    fprintf(stderr, "[airdropd] airdrop_start ok: state=%d ble_phase=%d ble_ready=%d\n",
            (int)airdrop_state(), (int)airdrop_ble_phase(),
            airdrop_ble_is_ready() ? 1 : 0);
    if (g_bridge) {
        char merr[256] = {0};
        char service_id[32];
        snprintf(service_id, sizeof(service_id),
                 "%02x%02x%02x%02x%02x%02x",
                 k_awdl_self_mac[0], k_awdl_self_mac[1], k_awdl_self_mac[2],
                 k_awdl_self_mac[3], k_awdl_self_mac[4], k_awdl_self_mac[5]);
        g_mdns = mdns_responder_start(awdl_bridge_ifindex(g_bridge),
                                      (uint16_t)airdrop_port,
                                      awdl_bridge_ipv6(g_bridge),
                                      service_id, cfg.device_name,
                                      mdns_peer_found, NULL,
                                      merr, sizeof(merr));
        if (g_mdns)
            fprintf(stderr,
                    "[airdropd] mDNS responder on ff02::fb:5353 service_id=%s name=\"%s\"\n",
                    service_id, cfg.device_name);
        else
            fprintf(stderr, "[airdropd] mDNS responder unavailable: %s\n", merr);
    }
    opendrop_server_set_verbose(verbose);
    if (bt) {
        uint8_t bd[6];
        if (bt_ble_read_bd_addr(bd) == 0)
            fprintf(stderr, "[airdropd] BLE ready: bd_addr=%02x:%02x:%02x:%02x:%02x:%02x\n",
                    bd[0], bd[1], bd[2], bd[3], bd[4], bd[5]);
        else
            fprintf(stderr, "[airdropd] BLE controller did not answer Read BD_ADDR\n");
    }

    (void)webui_init(&k_webui_cb);
    struct webui_server web = { .fd = -1, .port = 0 };
    if (web_port > 0) {
        if (webui_server_start(&web, (uint16_t)web_port) != 0)
            fprintf(stderr, "[airdropd] WebUI could not bind port %d\n", web_port);
        else
            fprintf(stderr, "[airdropd] WebUI: http://0.0.0.0:%u/\n",
                    webui_server_port(&web));
    }
    struct opendrop_server drop = { .fd = -1, .port = 0 };
    struct opendrop_server drop2 = { .fd = -1, .port = 0 };
    struct opendrop_server_config srv;
    platform_airdrop_server_config(&srv);
    {
        uint64_t mb = cfg.max_file_mb ? cfg.max_file_mb : 256;
        uint64_t cap = (mb + 64ull) * 1024ull * 1024ull;
        if (cap > (uint64_t)SIZE_MAX)
            cap = (uint64_t)SIZE_MAX;
        srv.max_request = (size_t)cap;
    }
    if (opendrop_server_start(&drop, &srv) != 0)
        fprintf(stderr, "[airdropd] AirDrop HTTPS server could not bind port %u\n",
                srv.port);
    else
        fprintf(stderr, "[airdropd] AirDrop receiver on :%u (%s)\n",
                opendrop_server_port(&drop),
                srv.enable_tls ? "TLS" : "plain TCP");
    /* iOS sharingd has been observed dialing 8770 while newer/OpenDrop stacks
     * use 8771; bind both with the same callbacks. */
    if (srv.port != 8771) {
        struct opendrop_server_config srv2 = srv;
        srv2.port = 8771;
        if (opendrop_server_start(&drop2, &srv2) == 0)
            fprintf(stderr, "[airdropd] AirDrop receiver also on :8771 (%s)\n",
                    srv.enable_tls ? "TLS" : "plain TCP");
    }

    pthread_t srv_tid, srv_tid2;
    struct server_thread_arg srv_arg = { .srv = &drop, .stop = &g_stop };
    struct server_thread_arg srv_arg2 = { .srv = &drop2, .stop = &g_stop };
    int srv_thread_started = 0, srv2_thread_started = 0;
    if (drop.fd >= 0) {
        srv_thread_started = spawn_pthread(&srv_tid, opendrop_server_thread,
                                           &srv_arg, 128 * 1024) == 0;
        if (!srv_thread_started)
            opendrop_server_stop(&drop);
    }
    if (drop2.fd >= 0) {
        srv2_thread_started = spawn_pthread(&srv_tid2, opendrop_server_thread,
                                            &srv_arg2, 128 * 1024) == 0;
        if (!srv2_thread_started)
            opendrop_server_stop(&drop2);
    }
    fprintf(stderr, "[airdropd] started: name=\"%s\" save=%s tx=batch%d servers=%d\n",
            cfg.device_name, cfg.save_dir, TX_BATCH_MAX,
            srv_thread_started + srv2_thread_started);
    unsigned long long stats_interval_ms = 5000;
    const char *sme = env_get("AIRDROP_STATS_MS");
    if (sme && atoi(sme) >= 100)
        stats_interval_ms = (unsigned long long)atoi(sme);
    unsigned long long next_report = platform_uptime_ms() + stats_interval_ms;
    unsigned wakes = 0;
    uint64_t last_tsf_poll = host_mono_us();
    uint32_t now_us = 0;
    uint32_t mif_tx_count = 0;
    bool last_open = false;
    bool was_tx_open = false;
    uint8_t current_channel = channel;
    uint8_t current_width = width;
    uint8_t pending_channel = 0;
    uint32_t pending_since = 0;
    unsigned long long upload_started_ms = 0;
    unsigned long long upload_live_next_ms = 0;
    unsigned long long upload_watch_next_ms = 0;
    bool upload_retuned = false;
    unsigned upload_retry_bad_samples = 0;
    bool live_prev_valid = false;
    struct awdl_bridge_rx_stats live_prev_brx;
    struct rtl8822cu_dev_rx_timing live_prev_rt;
    uint64_t live_prev_rx_frames = 0, live_prev_rx_bytes = 0;
    uint64_t live_prev_eth = 0, live_prev_eth_bytes = 0;
    uint64_t live_prev_tx = 0;
    uint64_t watch_prev_retry = 0, watch_prev_calls = 0;
    while (!g_stop) {
        int upload_active = opendrop_server_upload_active();
        static unsigned hk_phase;
        /* During an RX upload the loop runs ~1 kHz; polling mDNS/WebUI/legacy
         * AWDL on every pass cost ~200 ms CPU.  A 4 ms cadence is ample for
         * discovery/UI and leaves the single core to RX/TLS. */
        bool hk_slow = upload_active && ((hk_phase++ & 3u) != 0);
        if (radio) {
            uint64_t poll_t0 = host_mono_us();
            int poll_frames = rtl8822cu_dev_poll(radio);
            g_poll_calls++;
            if (poll_frames > 0)
                g_poll_frames += (uint64_t)poll_frames;
            uint64_t poll_end_us = host_mono_us();
            g_poll_us += mono_elapsed_us(poll_t0, poll_end_us);
            if (g_bridge) {
                uint64_t fl0 = host_mono_us();
                awdl_bridge_rx_flush(g_bridge, poll_end_us);
                g_prof_flush_us += mono_elapsed_us(fl0, host_mono_us());
            }
            uint64_t tsf = 0;
            /* raw_get_tsf caches the hardware TSF read for 50 ms and
             * extrapolates with the host monotonic clock; resync often so the
             * scheduling clock stays in the RX-descriptor TSF domain. */
            uint64_t tsf_poll = host_mono_us();
            if (rtl8822cu_dev_get_tsf(radio, &tsf) == 0)
                now_us = (uint32_t)tsf;
            else
                now_us += (uint32_t)(tsf_poll - last_tsf_poll);
            g_prof_tsf_us += mono_elapsed_us(tsf_poll, host_mono_us());
            last_tsf_poll = tsf_poll;
            /* NekoDrop channel policy: start on 6, read the peer's channel
             * sequence (TLV18) and follow its 5 GHz AWDL channel 44/149.
             * --pin-channel keeps a fixed channel instead. */
            if (!pin_channel) {
                uint8_t pch = awdl_sched_peer_channel(now_us);
                if (pch && pch != current_channel) {
                    if (pch != pending_channel) {
                        pending_channel = pch;
                        pending_since = now_us;
                    } else if ((uint32_t)(now_us - pending_since) >= 500000u) {
                        uint8_t hop_width = pch > 14 ? 80 : 20;
                        if (rtl8822cu_dev_set_channel(radio, pch, hop_width) == 0) {
                            awdl_sched_set_channel(pch);
                            awdl_sched_set_width(hop_width);
                            current_channel = pch;
                            current_width = hop_width;
                            pending_channel = 0;
                            last_open = false;
                            fprintf(stderr,
                                    "[airdropd] AWDL channel -> %u/%uMHz (peer TLV18)\n",
                                    pch, hop_width);
                        } else {
                            pending_since = now_us;
                        }
                    }
                } else {
                    pending_channel = 0;
                }
            }
            uint8_t mif[512];
            uint64_t sch0 = host_mono_us();
            size_t mlen = awdl_sched_step(now_us, mif, sizeof(mif));
            g_prof_sched_us += mono_elapsed_us(sch0, host_mono_us());
            if (mlen && rtl8822cu_dev_tx_frame(radio, mif, (uint32_t)mlen) == 0)
                mif_tx_count++;
            uint64_t mono_now = host_mono_us();
            bool sched_open = awdl_sched_window_open(now_us);
            bool sched_tx_open = awdl_sched_tx_window_open(now_us);
            /* FCM363: an iPhone receiving from us advertises only a few ch149
             * slots but stays on channel and ACKs within ~0.4 ms while it is
             * present; once it leaves, its ACKs/BA stop.  Extend TX for the
             * 12 ms peer-RX window during an active upload only. */
            bool tx_present = g_peer_rx_until_us > mono_now &&
                              g_tx_ba_inited &&
                              g_tx_ba.state == AWDL_BA_ACTIVE;
            bool tx_open = sched_tx_open; /* isolate exp280 phase test */
            if (g_tx_ba_inited) {
                uint64_t tnow = host_mono_us();
                enum awdl_ba_tx_state ba_prev = g_tx_ba.state;
                awdl_ba_tx_tick(&g_tx_ba, tnow);
                if (ba_prev == AWDL_BA_ACTIVE &&
                    g_tx_ba.state == AWDL_BA_COOLDOWN &&
                    g_tx_ba.delba_pending) {
                    g_tx_delba_idle++;
                    fprintf(stderr,
                            "[airdropd] TX BA idle timeout -> DELBA\n");
                }
                bool want_hw = g_tx_ampdu_enable &&
                               awdl_ba_tx_active(&g_tx_ba);
                if (want_hw != g_tx_ba_hw_on) {
                    if (rtl8822cu_dev_set_ampdu_mode(radio, want_hw,
                                                     TX_AMPDU_MAX, false) == 0) {
                        g_tx_ba_hw_on = want_hw;
                        fprintf(stderr, "[airdropd] TX A-MPDU hw %s\n",
                                want_hw ? "on" : "off");
                    }
                }
                if (tx_open && awdl_ba_tx_addba_due(&g_tx_ba, tnow)) {
                    uint8_t req[AWDL_BA_FRAME_LEN];
                    size_t rn = awdl_ba_tx_build_request(
                        &g_tx_ba, req, sizeof(req), tnow);
                    if (rn) {
                        int rrc = rtl8822cu_dev_tx_frame(radio, req,
                                                         (uint32_t)rn);
                        if (g_tx_ba.asks == 1)
                            fprintf(stderr,
                                    "[airdropd] TX ADDBA req token=%u "
                                    "seq=%u tx=%d\n",
                                    g_tx_ba.token, g_tx_ba.start_seq, rrc);
                    }
                }
                if (tx_open && g_tx_ba.delba_pending) {
                    uint8_t delba[AWDL_BA_DELBA_LEN];
                    size_t dn = awdl_ba_tx_build_delba(&g_tx_ba, delba,
                                                       sizeof(delba));
                    if (dn) {
                        int drc = rtl8822cu_dev_tx_frame(radio, delba,
                                                         (uint32_t)dn);
                        (void)awdl_ba_tx_confirm_delba(&g_tx_ba, drc == 0);
                        fprintf(stderr,
                                "[airdropd] TX DELBA tx rc=%d\n", drc);
                    }
                }
                if (tx_open && awdl_ba_tx_bar_due(&g_tx_ba, tnow)) {
                    uint8_t bar[AWDL_BA_BAR_LEN];
                    size_t bn = awdl_ba_tx_build_bar(&g_tx_ba, bar,
                                                     sizeof(bar), tnow);
                    if (bn) {
                        int brc = rtl8822cu_dev_tx_frame(radio, bar,
                                                         (uint32_t)bn);
                        if (brc == 0)
                            g_tx_bars++;
                    }
                }
            }
            bool open = sched_open;
            if (!open && g_rx_active_until_us > mono_now)
                open = true;
            if (g_loop_last_us && mono_now > g_loop_last_us) {
                uint64_t dt = mono_now - g_loop_last_us;
                if (sched_open)
                    g_sched_open_us += dt;
                if (open && !sched_open)
                    g_active_ext_us += dt;
                if (open)
                    g_open_us += dt;
                if (tx_open)
                    g_txopen_us += dt;
                if (tx_present && !sched_tx_open)
                    g_tx_present_us += dt;
            }
            g_loop_last_us = mono_now;
            if (open != last_open) {
                if (verbose)
                    fprintf(stderr, "[airdropd] AWDL window %s peer=%s now=%u\n",
                            open ? "open" : "closed",
                            awdl_sched_has_peer(now_us) ? "yes" : "no",
                            now_us);
                last_open = open;
            }
            if (g_mdns && open && !hk_slow) {
                uint64_t md0 = host_mono_us();
                (void)mdns_responder_poll(g_mdns);
                g_prof_mdns_us += mono_elapsed_us(md0, host_mono_us());
            }
            /* Transmit TCP ACKs only inside the predicted on-channel window.
             * The RX-active extension can outlive the peer's slot; submitting
             * ACKs there exhausts the retry limit and triggers TCP RTOs. */
            if (g_bridge && tx_open) {
                if (!was_tx_open)
                    awdl_bridge_replay_ack(g_bridge, bridge_tx, radio);
                uint64_t tap_t0 = host_mono_us();
                int tap_sent = awdl_bridge_poll_tap(g_bridge, bridge_tx, radio);
                bridge_tx_flush();
                g_tap_poll_us += mono_elapsed_us(tap_t0, host_mono_us());
                if (tap_sent > 0)
                    g_tap_tx_frames += (uint64_t)tap_sent;
            }
            was_tx_open = tx_open;
        } else if (g_mdns && !hk_slow) {
            uint64_t md0 = host_mono_us();
            (void)mdns_responder_poll(g_mdns);
            g_prof_mdns_us += mono_elapsed_us(md0, host_mono_us());
        }
        {
            uint64_t ro0 = host_mono_us();
            awdl_rx_reorder_flush(ro0, reorder_emit_cb, NULL);
            g_prof_reorder_us += mono_elapsed_us(ro0, host_mono_us());
        }
        if (!hk_slow) {
            uint64_t ap0 = host_mono_us();
            (void)airdrop_poll();
            g_prof_airdrop_us += mono_elapsed_us(ap0, host_mono_us());
        }
        if (web.fd >= 0 && !hk_slow) {
            uint64_t wb0 = host_mono_us();
            (void)webui_server_poll(&web);
            g_prof_webui_us += mono_elapsed_us(wb0, host_mono_us());
        }
        unsigned long long now = platform_uptime_ms();
        static int was_upload_active;
        if (upload_active && !was_upload_active) {
            perf_begin(now, wakes);
            if (g_bridge)
                awdl_bridge_reset_seq_diag(g_bridge);
            next_report = now + stats_interval_ms;
            upload_started_ms = now;
            upload_live_next_ms = now + 5000;
            upload_watch_next_ms = now + 1000;
            upload_retuned = false;
            upload_retry_bad_samples = 0;
            live_prev_valid = true;
            live_prev_rx_frames = g_rx_data_frames;
            live_prev_rx_bytes = g_rx_data_bytes;
            live_prev_tx = g_tx_frames;
            memset(&live_prev_brx, 0, sizeof(live_prev_brx));
            if (g_bridge)
                awdl_bridge_get_rx_stats(g_bridge, &live_prev_brx);
            live_prev_eth = live_prev_brx.eth_frames;
            live_prev_eth_bytes = live_prev_brx.eth_bytes;
            watch_prev_calls = live_prev_brx.rx_calls;
            watch_prev_retry = live_prev_brx.rx_retry;
            memset(&live_prev_rt, 0, sizeof(live_prev_rt));
            if (g_radio)
                (void)rtl8822cu_dev_rx_timing_stats(g_radio, &live_prev_rt);
        }
        if (upload_active) {
            unsigned long long sample_interval = 500;
            if (now >= g_perf.next_sample_ms) {
                perf_record(now, wakes, now_us);
                g_perf.next_sample_ms = now + sample_interval;
            }
            if (g_bridge && g_radio && !upload_retuned &&
                now >= upload_watch_next_ms) {
                upload_watch_next_ms = now + 1000;
                struct awdl_bridge_rx_stats wb;
                awdl_bridge_get_rx_stats(g_bridge, &wb);
                uint64_t dc = wb.rx_calls - watch_prev_calls;
                uint64_t dr = wb.rx_retry - watch_prev_retry;
                watch_prev_calls = wb.rx_calls;
                watch_prev_retry = wb.rx_retry;
                /* A brief 8-frame retry burst at a slot edge used to trigger a
                 * full retune mid-upload and abort a healthy transfer.  Only
                 * treat it as a real PHY/retry storm after two consecutive
                 * one-second samples with a meaningful frame count (>=64) and
                 * >=80% retries. */
                if (dc >= 64 && dr * 100 >= dc * 80)
                    upload_retry_bad_samples++;
                else
                    upload_retry_bad_samples = 0;
                if (now - upload_started_ms >= 5000 && !upload_retuned &&
                    upload_retry_bad_samples >= 2) {
                    int rrc = rtl8822cu_dev_set_channel(
                        radio, current_channel, current_width);
                    upload_retuned = true;
                    fprintf(stderr,
                            "[recover] upload retry storm calls+%llu/retry+%llu "
                            "bad_samples=%u -> retune ch%u/%uMHz rc=%d\n",
                            (unsigned long long)dc, (unsigned long long)dr,
                            upload_retry_bad_samples,
                            (unsigned)current_channel,
                            (unsigned)current_width, rrc);
                    last_open = false;
                    was_tx_open = false;
                }
            }
            if (live_prev_valid && now >= upload_live_next_ms) {
                upload_live_next_ms = now + 5000;
                struct awdl_bridge_rx_stats lb;
                memset(&lb, 0, sizeof(lb));
                if (g_bridge)
                    awdl_bridge_get_rx_stats(g_bridge, &lb);
                struct rtl8822cu_dev_rx_timing lrt;
                memset(&lrt, 0, sizeof(lrt));
                if (g_radio)
                    (void)rtl8822cu_dev_rx_timing_stats(g_radio, &lrt);
                uint64_t dr = lb.rx_retry - live_prev_brx.rx_retry;
                uint64_t dc = lb.rx_calls - live_prev_brx.rx_calls;
                unsigned lr1 = 0, lr2 = 0;
                for (unsigned r = 1; r < 512; r++) {
                    if (g_rx_rate_hist[r] > g_rx_rate_hist[lr1])
                        lr2 = lr1, lr1 = r;
                    else if (r != lr1 &&
                             g_rx_rate_hist[r] > g_rx_rate_hist[lr2])
                        lr2 = r;
                }
                int coex = -1;
#if defined(RTL8852CU_DRIVER)
                if (g_radio)
                    coex = rtl8822cu_dev_bt_coex_shared(g_radio);
#endif
                fprintf(stderr,
                        "[upload] t=%llums rx=+%llu/%lluB eth=+%llu/%lluB "
                        "brx=+%llu retry=+%llu/%llu "
                        "tx=+%llu rate=0x%x/0x%x bw=%u retry_frames=%llu/%llu "
                        "ppdu=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu "
                        "coex=%d\n",
                        now - upload_started_ms,
                        (unsigned long long)(g_rx_data_frames - live_prev_rx_frames),
                        (unsigned long long)(g_rx_data_bytes - live_prev_rx_bytes),
                        (unsigned long long)(lb.eth_frames - live_prev_eth),
                        (unsigned long long)(lb.eth_bytes - live_prev_eth_bytes),
                        (unsigned long long)dc,
                        (unsigned long long)dr,
                        (unsigned long long)dc,
                        (unsigned long long)(g_tx_frames - live_prev_tx),
                        lr1, lr2, g_rx_last_bw,
                        (unsigned long long)g_rx_retry_frames,
                        (unsigned long long)g_rx_data_frames,
                        (unsigned long long)(lrt.data_ppdu_hist[0] - live_prev_rt.data_ppdu_hist[0]),
                        (unsigned long long)(lrt.data_ppdu_hist[1] - live_prev_rt.data_ppdu_hist[1]),
                        (unsigned long long)(lrt.data_ppdu_hist[2] - live_prev_rt.data_ppdu_hist[2]),
                        (unsigned long long)(lrt.data_ppdu_hist[3] - live_prev_rt.data_ppdu_hist[3]),
                        (unsigned long long)(lrt.data_ppdu_hist[4] - live_prev_rt.data_ppdu_hist[4]),
                        (unsigned long long)(lrt.data_ppdu_hist[5] - live_prev_rt.data_ppdu_hist[5]),
                        (unsigned long long)(lrt.data_ppdu_hist[6] - live_prev_rt.data_ppdu_hist[6]),
                        (unsigned long long)(lrt.data_ppdu_hist[7] - live_prev_rt.data_ppdu_hist[7]),
                        coex);
                live_prev_brx = lb;
                live_prev_rt = lrt;
                live_prev_rx_frames = g_rx_data_frames;
                live_prev_rx_bytes = g_rx_data_bytes;
                live_prev_eth = lb.eth_frames;
                live_prev_eth_bytes = lb.eth_bytes;
                live_prev_tx = g_tx_frames;
            }
        }
        if (was_upload_active && !upload_active) {
            perf_finish(now, wakes, now_us);
            next_report = now;
            live_prev_valid = false;
        }
        was_upload_active = upload_active;
        {
            static unsigned long long next_tdiag_ms;
            if (now >= next_tdiag_ms) {
                next_tdiag_ms = now + 1000;
                uint32_t td[12], tc[8], rt[6];
                lwip_tcp_tx_diag(td);
                lwip_tcp_tx_counters(tc);
                lwip_tcp_tx_rtt(rt);
                if (td[0] || td[7]) {
                    struct awdl_bridge_tx_stats btx;
                    memset(&btx, 0, sizeof(btx));
                    if (g_bridge)
                        awdl_bridge_get_tx_stats(g_bridge, &btx);
                    fprintf(stderr,
                            "[airdropd] t1 cwnd=%u ssth=%u wnd=%u infl=%u uns=%u "
                            "sbuf=%u fl=%x acks=%u acked=%u dupacks=%u rtos=%u "
                            "fr=%u shr=%u maxcw=%u rtt=%u/%u/%u n=%u drop=%llu "
                            "pend=%llu txb=%d agg=%llu/%llu/%llu sgl=%llu "
                            "flsh=%llu/%llu/%llu txfail=%llu "
                            "tcpdata=%llu tcprx=%llu ckok=%llu ckbad=%llu "
                            "ckseq=%u seqgap=%llu/%llu seqdup=%llu "
                            "bdat=%llu bck=%llu/%llu bckseq=%u "
                            "kck=%llu/%llu kckseq=%u bseqgap=%llu bseqdup=%llu "
                            "kseqgap=%llu kseqdup=%llu "
                            "frseq=%u fra=%u frlen=%u frmis=%u retxout=%u "
                            "retxbusy=%u linkretx=%llu baw=%u\n",
                            (unsigned)td[1], (unsigned)td[8],
                            (unsigned)td[2], (unsigned)td[0],
                            (unsigned)td[7], (unsigned)td[3],
                            (unsigned)td[11],
                            (unsigned)tc[0], (unsigned)tc[1],
                            (unsigned)tc[2], (unsigned)tc[3],
                            (unsigned)tc[4], (unsigned)tc[6],
                            (unsigned)tc[5],
                            (unsigned)rt[0], (unsigned)rt[1], (unsigned)rt[2],
                            (unsigned)rt[3],
                            (unsigned long long)btx.dropped,
                            (unsigned long long)btx.pending, g_txb_n,
                            (unsigned long long)g_kestrel_tx_agg_calls,
                            (unsigned long long)g_kestrel_tx_agg_frames,
                            (unsigned long long)g_kestrel_tx_agg_urbs,
                            (unsigned long long)g_kestrel_tx_single,
                            (unsigned long long)g_txb_flushes,
                            (unsigned long long)g_txb_flushed_frames,
                            (unsigned long long)g_txb_flush_max,
                            (unsigned long long)g_tx_fail,
                            (unsigned long long)g_tx_tcp_data_frames,
                            (unsigned long long)g_tx_tcp_rexmit_frames,
                            (unsigned long long)g_tx_tcp_ck_ok,
                            (unsigned long long)g_tx_tcp_ck_bad,
                            (unsigned)g_tx_tcp_ck_lastbad_seq,
                            (unsigned long long)g_tx_seq_gap_events,
                            (unsigned long long)g_tx_seq_gap_bytes,
                            (unsigned long long)g_tx_seq_dup_events,
                            (unsigned long long)g_bridge_data_frames,
                            (unsigned long long)g_bridge_ck_ok,
                            (unsigned long long)g_bridge_ck_bad,
                            (unsigned)g_bridge_ck_lastbad_seq,
                            (unsigned long long)g_kestrel_tcpck_ok,
                            (unsigned long long)g_kestrel_tcpck_bad,
                            (unsigned)g_kestrel_tcpck_lastseq,
                            (unsigned long long)g_bridge_seq_gap_events,
                            (unsigned long long)g_bridge_seq_dup_events,
                            (unsigned long long)g_kestrel_seq_gap_events,
                            (unsigned long long)g_kestrel_seq_dup_events,
                            (unsigned)lwip_tx_fr_seq, (unsigned)lwip_tx_fr_ack,
                            (unsigned)lwip_tx_fr_len,
                            (unsigned)lwip_tx_fr_mismatch,
                            (unsigned)lwip_tx_retx_out,
                            (unsigned)lwip_tx_retx_busy,
                            (unsigned long long)g_tx_tcp_rexmit_frames,
                            (unsigned)g_tx_ba.window);
                }
            }
        }
        if (now >= next_report && !upload_active) {
            next_report = now + stats_interval_ms;
            struct airdrop_stats st;
            airdrop_get_stats(&st);
            if (g_bridge)
                awdl_bridge_report_tx(g_bridge);
            if (verbose || st.peers_seen || st.transfers_ok ||
                st.transfers_failed || radio) {
                fprintf(stderr,
                        "[airdropd] peers=%u ok=%u fail=%u announced=%lluB sent=%u "
                        "sched_peer=%d open=%d mif_tx=%u "
                        "ble=%d rxany=%llu rxact=%llu tx=%llu txfail=%llu rxdrop=%u wakes=%u\n",
                        st.peers_seen, st.transfers_ok, st.transfers_failed,
                        (unsigned long long)st.bytes_received,
                        st.transfers_sent,
                        radio && awdl_sched_has_peer(now_us) ? 1 : 0,
                        last_open ? 1 : 0, mif_tx_count,
                        (int)airdrop_ble_phase(),
                        (unsigned long long)g_rx_any_frames,
                        (unsigned long long)g_rx_action_frames,
                        (unsigned long long)g_tx_frames, (unsigned long long)g_tx_fail,
                        radio ? rtl8822cu_dev_rx_dropped(radio) : 0, wakes);
                if ((verbose || diag) && radio) {
                    static struct rtl8822cu_dev_rx_timing prev_rt;
                    static bool have_prev_rt;
                    static uint64_t prev_poll_calls, prev_poll_frames, prev_poll_us;
                    static uint64_t prev_bridge_calls, prev_bridge_ok, prev_bridge_fail;
                    static uint64_t prev_bridge_us, prev_tap_us, prev_tap_tx;
                    static struct awdl_bridge_rx_stats prev_brx;
                    static struct rtl8822cu_dev_tx_report_stats prev_txr;
                    static unsigned long long prev_report_ms;
                    unsigned long long dt_ms = prev_report_ms ?
                        now - prev_report_ms : stats_interval_ms;
                    if (!dt_ms)
                        dt_ms = 1;
                    prev_report_ms = now;
                    unsigned r1 = 0, r2 = 0;
                    for (unsigned r = 1; r < 512; r++) {
                        if (g_rx_rate_hist[r] > g_rx_rate_hist[r1]) {
                            r2 = r1;
                            r1 = r;
                        } else if (r != r1 &&
                                   g_rx_rate_hist[r] > g_rx_rate_hist[r2]) {
                            r2 = r;
                        }
                    }
                    fprintf(stderr,
                            "[airdropd] AWDL ch=%u pinned=%d rxdata=%llu agg=%llu "
                            "rxbytes=%llu rate=0x%x/0x%x bw=%u tx=%llu fail=%llu "
                            "openms=%llu schedms=%llu txopenms=%llu extms=%llu "
                            "presms=%llu rxev=%llu sbusy=%d dt=%llums\n",
                            current_channel, pin_channel,
                            (unsigned long long)g_rx_data_frames,
                            (unsigned long long)g_rx_agg_frames,
                            (unsigned long long)g_rx_data_bytes,
                            r1, r2, g_rx_last_bw,
                            (unsigned long long)g_tx_frames,
                            (unsigned long long)g_tx_fail,
                            (unsigned long long)(g_open_us / 1000ull),
                            (unsigned long long)(g_sched_open_us / 1000ull),
                            (unsigned long long)(g_txopen_us / 1000ull),
                            (unsigned long long)(g_active_ext_us / 1000ull),
                            (unsigned long long)(g_tx_present_us / 1000ull),
                            (unsigned long long)g_peer_rx_events,
                            (int)g_send_busy,
                            (unsigned long long)dt_ms);
                    uint64_t txsub = 0, txfail = 0;
                    uint32_t txinfl = 0;
                    (void)rtl8822cu_dev_tx_stats(g_radio, &txsub, &txfail,
                                                 &txinfl);
                    fprintf(stderr,
                            "[airdropd] txstats submitted=%llu failed=%llu "
                            "inflight=%u txbars=%u qos=%llu plain=%llu "
                            "baoff=%llu bast=%u barx=%u baidle=%u state=%d "
                            "ba_rx=%llu ba_bits_avg_x10=%llu ba_bits_max=%llu "
                            "ack_rx=%llu ba_span=%llu ba_holes=%llu "
                            "ba_holes_max=%llu qcnt=%u qbad=%u "
                            "bssn=%d/%d/%d bdeep=%llu\n",
                            (unsigned long long)txsub,
                            (unsigned long long)txfail, txinfl,
                            (unsigned)g_tx_bars,
                            (unsigned long long)g_tx_qos_frames,
                            (unsigned long long)g_tx_plain_frames,
                            (unsigned long long)g_tx_ba_off_frames,
                            (unsigned)g_tx_ba_starts, (unsigned)g_tx_delba_rx,
                            (unsigned)g_tx_delba_idle, (int)g_tx_ba.state,
                            (unsigned long long)g_rx_ba_frames,
                            (unsigned long long)(g_rx_ba_frames
                                ? g_rx_ba_bits_sum * 10ull / g_rx_ba_frames : 0),
                            (unsigned long long)g_rx_ba_bits_max,
                            (unsigned long long)g_rx_ack_frames,
                            (unsigned long long)g_rx_ba_span_bits,
                            (unsigned long long)g_rx_ba_zero_bits,
                            (unsigned long long)g_rx_ba_holes_max,
                            (unsigned)g_tx_qos_seq_count,
                            (unsigned)g_tx_qos_seq_bad,
                            (int)(g_rx_ba_frames && g_ba_ssn_behind_min != 99999
                                      ? g_ba_ssn_behind_min : 0),
                            (int)(g_rx_ba_frames && g_ba_ssn_behind_max != -99999
                                      ? g_ba_ssn_behind_max : 0),
                            (int)(g_rx_ba_frames
                                      ? g_ba_ssn_behind_sum /
                                            (int64_t)g_rx_ba_frames
                                      : 0),
                            (unsigned long long)g_ba_ssn_deep);
                    {
                        uint32_t td[12], tc[8];
                        lwip_tcp_tx_diag(td);
                        lwip_tcp_tx_counters(tc);
                        if (td[0] || td[7])
                            fprintf(stderr,
                                    "[airdropd] tcptx inflight=%u unsent=%u "
                                    "cwnd=%u wnd=%u sbuf=%u mss=%u nrtx=%u "
                                    "state=%u ssth=%u rto=%u dup=%u fl=%x "
                                    "acks=%u acked=%u dupacks=%u rtos=%u "
                                    "fr=%u maxcwnd=%u shrink=%u\n",
                                    (unsigned)td[0], (unsigned)td[7],
                                    (unsigned)td[1], (unsigned)td[2],
                                    (unsigned)td[3], (unsigned)td[4],
                                    (unsigned)td[5], (unsigned)td[6],
                                    (unsigned)td[8], (unsigned)td[9],
                                    (unsigned)td[10], (unsigned)td[11],
                                    (unsigned)tc[0], (unsigned)tc[1],
                                    (unsigned)tc[2], (unsigned)tc[3],
                                    (unsigned)tc[4], (unsigned)tc[5],
                                    (unsigned)tc[6]);
                    }
                    struct rtl8822cu_dev_tx_report_stats txr;
                    if (rtl8822cu_dev_tx_report_stats(g_radio, &txr) == 0) {
                        unsigned rr1 = 0, rr2 = 0;
                        for (unsigned r = 1; r < 128; r++) {
                            if (txr.final_rate_hist[r] > txr.final_rate_hist[rr1]) {
                                rr2 = rr1;
                                rr1 = r;
                            } else if (r != rr1 &&
                                       txr.final_rate_hist[r] > txr.final_rate_hist[rr2]) {
                                rr2 = r;
                            }
                        }
                        uint64_t dr = txr.reports - prev_txr.reports;
                        uint64_t drs = txr.retries_sum - prev_txr.retries_sum;
                        uint64_t dlc = txr.lat_count - prev_txr.lat_count;
                        uint64_t dls = txr.lat_sum_us - prev_txr.lat_sum_us;
                        unsigned drr = 0;
                        uint64_t drn = 0;
                        for (unsigned r = 1; r < 128; r++) {
                            uint64_t n = txr.drop_rate_hist[r] -
                                         prev_txr.drop_rate_hist[r];
                            if (n > drn) { drn = n; drr = r; }
                        }
                        fprintf(stderr,
                                "[airdropd] txrep reports=%llu ok=%llu drop=%llu "
                                "ok_br=%llu drop_br=%llu ok_sg=%llu drop_sg=%llu "
                                "retries_avg=%llu retries_max=%llu rate=0x%x/0x%x "
                                "r1=%llu r2=%llu ok35=%llu drop35=%llu "
                                "ok4=%llu drop4=%llu drop_rate=0x%x:%llu "
                                "lat_cnt=%llu lat_avg_us=%llu "
                                "lat_max_us=%llu lhist=%llu,%llu,%llu,%llu,%llu\n",
                                (unsigned long long)dr,
                                (unsigned long long)(txr.ok - prev_txr.ok),
                                (unsigned long long)(txr.drop - prev_txr.drop),
                                (unsigned long long)(txr.ok_bridge - prev_txr.ok_bridge),
                                (unsigned long long)(txr.drop_bridge - prev_txr.drop_bridge),
                                (unsigned long long)(txr.ok_single - prev_txr.ok_single),
                                (unsigned long long)(txr.drop_single - prev_txr.drop_single),
                                (unsigned long long)(dr ? drs / dr : 0),
                                (unsigned long long)txr.retries_max,
                                rr1, rr2,
                                (unsigned long long)txr.final_rate_hist[rr1],
                                (unsigned long long)txr.final_rate_hist[rr2],
                                (unsigned long long)(txr.ok_rate_hist[0x35] -
                                                      prev_txr.ok_rate_hist[0x35]),
                                (unsigned long long)(txr.drop_rate_hist[0x35] -
                                                      prev_txr.drop_rate_hist[0x35]),
                                (unsigned long long)(txr.ok_rate_hist[0x4] -
                                                      prev_txr.ok_rate_hist[0x4]),
                                (unsigned long long)(txr.drop_rate_hist[0x4] -
                                                      prev_txr.drop_rate_hist[0x4]),
                                drr, (unsigned long long)drn,
                                (unsigned long long)dlc,
                                (unsigned long long)(dlc ? dls / dlc : 0),
                                (unsigned long long)txr.lat_max_us,
                                (unsigned long long)(txr.lat_hist[0] - prev_txr.lat_hist[0]),
                                (unsigned long long)(txr.lat_hist[1] - prev_txr.lat_hist[1]),
                                (unsigned long long)(txr.lat_hist[2] - prev_txr.lat_hist[2]),
                                (unsigned long long)(txr.lat_hist[3] - prev_txr.lat_hist[3]),
                                (unsigned long long)(txr.lat_hist[4] - prev_txr.lat_hist[4]));
                        prev_txr = txr;
                    }
                    if (g_bridge) {
                        struct awdl_bridge_rx_stats brx;
                        awdl_bridge_get_rx_stats(g_bridge, &brx);
                        fprintf(stderr,
                                "[airdropd] brx calls=%llu fwd=%llu eth=%llu "
                                "bytes=%llu amsdu=%llu subs=%llu badsub=%llu "
                                "retry=%llu seqdup=%llu seqgap=%llu seqqoo=%llu "
                                "join_segs=%llu join_pkts=%llu join_joined=%llu "
                                "join_direct=%llu join_closed=%llu join_full=%llu "
                                "join_forced=%llu\n",
                                (unsigned long long)(brx.rx_calls - prev_brx.rx_calls),
                                (unsigned long long)(brx.rx_forwarded - prev_brx.rx_forwarded),
                                (unsigned long long)(brx.eth_frames - prev_brx.eth_frames),
                                (unsigned long long)(brx.eth_bytes - prev_brx.eth_bytes),
                                (unsigned long long)(brx.amsdu_frames - prev_brx.amsdu_frames),
                                (unsigned long long)(brx.amsdu_subframes - prev_brx.amsdu_subframes),
                                (unsigned long long)(brx.amsdu_bad_subframes - prev_brx.amsdu_bad_subframes),
                                (unsigned long long)(brx.rx_retry - prev_brx.rx_retry),
                                (unsigned long long)(brx.rx_seq_dup - prev_brx.rx_seq_dup),
                                (unsigned long long)(brx.rx_seq_gap - prev_brx.rx_seq_gap),
                                (unsigned long long)(brx.rx_seq_ooo - prev_brx.rx_seq_ooo),
                                (unsigned long long)(brx.join_segments - prev_brx.join_segments),
                                (unsigned long long)(brx.join_packets - prev_brx.join_packets),
                                (unsigned long long)(brx.join_joined - prev_brx.join_joined),
                                (unsigned long long)(brx.join_direct - prev_brx.join_direct),
                                (unsigned long long)(brx.join_flush_closed - prev_brx.join_flush_closed),
                                (unsigned long long)(brx.join_flush_full - prev_brx.join_flush_full),
                                (unsigned long long)(brx.join_flush_forced - prev_brx.join_flush_forced));
                        prev_brx = brx;
                    }
                    struct awdl_rx_reorder_stats rs;
                    awdl_rx_reorder_get_stats(&rs);
                    fprintf(stderr,
                            "[airdropd] rxreorder recv=%llu delivered=%llu "
                            "buffered=%llu dup=%llu timeouts=%llu missing=%llu "
                            "maxgap=%u late=%llu resync=%llu maxdepth=%u "
                            "gaphist=%u,%u,%u,%u,%u,%u,%u\n",
                            (unsigned long long)rs.received,
                            (unsigned long long)rs.delivered,
                            (unsigned long long)rs.buffered,
                            (unsigned long long)rs.duplicates,
                            (unsigned long long)rs.timeouts,
                            (unsigned long long)rs.missing, rs.max_gap,
                            (unsigned long long)rs.late,
                            (unsigned long long)rs.resyncs, rs.max_depth,
                            rs.gap_hist[0], rs.gap_hist[1], rs.gap_hist[2],
                            rs.gap_hist[3], rs.gap_hist[4], rs.gap_hist[5],
                            rs.gap_hist[6]);
                    if (rs.received) {
                        fprintf(stderr, "[airdropd] rxreorder tids=");
                        for (int ti = 0; ti < 8; ti++) {
                            if (rs.tid_recv[ti] || rs.tid_timeouts[ti])
                                fprintf(stderr, "%s%d:%llu/%llu", ti ? "," : "",
                                        ti, (unsigned long long)rs.tid_recv[ti],
                                        (unsigned long long)rs.tid_timeouts[ti]);
                        }
                        fprintf(stderr, " sessions=%u", (unsigned)rs.session_count);
                        for (unsigned si = 0; si < rs.session_count && si < AWDL_RX_REORDER_TIDS; si++)
                            fprintf(stderr, " %02x:%02x:%02x:%02x:%02x:%02x/t%u",
                                    rs.session_peer[si][0], rs.session_peer[si][1],
                                    rs.session_peer[si][2], rs.session_peer[si][3],
                                    rs.session_peer[si][4], rs.session_peer[si][5],
                                    (unsigned)rs.session_tid[si]);
                        fprintf(stderr, "\n");
                    }
                    uint64_t ragg = 0, rpaggr = 0, rppdu = 0;
                    uint32_t rrun = 0;
                    (void)rtl8822cu_dev_rx_agg_stats(g_radio, &ragg, &rpaggr,
                                                     &rppdu, &rrun);
                    fprintf(stderr,
                            "[airdropd] rxagg frames=%llu paggr=%llu ppdus=%llu "
                            "maxrun=%u amsdu=%llu\n",
                            (unsigned long long)ragg,
                            (unsigned long long)rpaggr,
                            (unsigned long long)rppdu, rrun,
                            (unsigned long long)g_rx_amsdu_frames);
                    fprintf(stderr,
                            "[airdropd] rx_open=%llu rx_closed=%llu slots=",
                            (unsigned long long)g_rx_open_frames,
                            (unsigned long long)g_rx_closed_frames);
                    for (int si = 0; si < 16; si++)
                        fprintf(stderr, "%llu%s", (unsigned long long)g_rx_slot_hist[si],
                                si == 15 ? "\n" : ",");
                    struct rtl8822cu_dev_rx_timing rt;
                    if (rtl8822cu_dev_rx_timing_stats(g_radio, &rt) == 0) {
                        uint64_t d_poll_frames = rt.poll_frames - prev_rt.poll_frames;
                        uint64_t d_poll_delay = rt.poll_delay_sum_us - prev_rt.poll_delay_sum_us;
                        uint64_t d_data = rt.data_frames - prev_rt.data_frames;
                        uint64_t d_bytes = rt.data_bytes - prev_rt.data_bytes;
                        uint64_t d_gaps = rt.gap_count - prev_rt.gap_count;
                        uint64_t d_gap_sum = rt.gap_total_us - prev_rt.gap_total_us;
                        uint64_t d_tsf_gaps = rt.tsf_gap_count - prev_rt.tsf_gap_count;
                        uint64_t d_tsf_sum = rt.tsf_gap_total_us - prev_rt.tsf_gap_total_us;
                        uint64_t d_bridge = g_bridge_calls - prev_bridge_calls;
                        uint64_t d_bridge_ok = g_bridge_ok - prev_bridge_ok;
                        uint64_t d_bridge_fail = g_bridge_fail - prev_bridge_fail;
                        uint64_t d_bridge_us = g_bridge_us >= prev_bridge_us ?
                            g_bridge_us - prev_bridge_us : 0;
                        uint64_t poll_avg = d_poll_frames ?
                            d_poll_delay / d_poll_frames : 0;
                        uint64_t bridge_avg = d_bridge ?
                            d_bridge_us / d_bridge : 0;
                        uint64_t gap_avg = d_gaps ? d_gap_sum / d_gaps : 0;
                        uint64_t tsf_gap_avg = d_tsf_gaps ?
                            d_tsf_sum / d_tsf_gaps : 0;
                        fprintf(stderr,
                                "[airdropd] seg dt=%llums poll_calls=%llu "
                                "poll_frames=%llu poll_us=%llu rxq_wait_avg_us=%llu "
                                "rxq_wait_max=%llu bridge=%llu ok=%llu fail=%llu "
                                "b_us=%llu b_avg_us=%llu tap_us=%llu tap_tx=%llu\n",
                                (unsigned long long)dt_ms,
                                (unsigned long long)(g_poll_calls - prev_poll_calls),
                                (unsigned long long)d_poll_frames,
                                (unsigned long long)(g_poll_us - prev_poll_us),
                                (unsigned long long)poll_avg,
                                (unsigned long long)rt.poll_delay_max_us,
                                (unsigned long long)d_bridge,
                                (unsigned long long)d_bridge_ok,
                                (unsigned long long)d_bridge_fail,
                                (unsigned long long)d_bridge_us,
                                (unsigned long long)bridge_avg,
                                (unsigned long long)(g_tap_poll_us - prev_tap_us),
                                (unsigned long long)(g_tap_tx_frames - prev_tap_tx));
                        fprintf(stderr,
                                "[airdropd] rxseg data=%llu bytes=%llu "
                                "gaps=%llu gap_avg_us=%llu gap_max=%llu hist="
                                "%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
                                (unsigned long long)d_data,
                                (unsigned long long)d_bytes,
                                (unsigned long long)d_gaps,
                                (unsigned long long)gap_avg,
                                (unsigned long long)rt.gap_max_us,
                                (unsigned long long)(rt.gap_hist[0] - prev_rt.gap_hist[0]),
                                (unsigned long long)(rt.gap_hist[1] - prev_rt.gap_hist[1]),
                                (unsigned long long)(rt.gap_hist[2] - prev_rt.gap_hist[2]),
                                (unsigned long long)(rt.gap_hist[3] - prev_rt.gap_hist[3]),
                                (unsigned long long)(rt.gap_hist[4] - prev_rt.gap_hist[4]),
                                (unsigned long long)(rt.gap_hist[5] - prev_rt.gap_hist[5]),
                                (unsigned long long)(rt.gap_hist[6] - prev_rt.gap_hist[6]),
                                (unsigned long long)(rt.gap_hist[7] - prev_rt.gap_hist[7]));
                        fprintf(stderr,
                                "[airdropd] rxseg_tsf gaps=%llu gap_avg_us=%llu "
                                "gap_max=%llu hist="
                                "%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
                                (unsigned long long)d_tsf_gaps,
                                (unsigned long long)tsf_gap_avg,
                                (unsigned long long)rt.tsf_gap_max_us,
                                (unsigned long long)(rt.tsf_gap_hist[0] - prev_rt.tsf_gap_hist[0]),
                                (unsigned long long)(rt.tsf_gap_hist[1] - prev_rt.tsf_gap_hist[1]),
                                (unsigned long long)(rt.tsf_gap_hist[2] - prev_rt.tsf_gap_hist[2]),
                                (unsigned long long)(rt.tsf_gap_hist[3] - prev_rt.tsf_gap_hist[3]),
                                (unsigned long long)(rt.tsf_gap_hist[4] - prev_rt.tsf_gap_hist[4]),
                                (unsigned long long)(rt.tsf_gap_hist[5] - prev_rt.tsf_gap_hist[5]),
                                (unsigned long long)(rt.tsf_gap_hist[6] - prev_rt.tsf_gap_hist[6]),
                                (unsigned long long)(rt.tsf_gap_hist[7] - prev_rt.tsf_gap_hist[7]));
                        prev_rt = rt;
                        have_prev_rt = true;
                    }
                    prev_poll_calls = g_poll_calls;
                    prev_poll_frames = g_poll_frames;
                    prev_poll_us = g_poll_us;
                    prev_bridge_calls = g_bridge_calls;
                    prev_bridge_ok = g_bridge_ok;
                    prev_bridge_fail = g_bridge_fail;
                    prev_bridge_us = g_bridge_us;
                    prev_tap_us = g_tap_poll_us;
                    prev_tap_tx = g_tap_tx_frames;
                    struct awdl_sched_peer ps[AWDL_SCHED_PEERS];
                    int pn = awdl_sched_snapshot(ps, AWDL_SCHED_PEERS, now_us);
                    for (int pi = 0; pi < pn; pi++) {
                        int n149 = 0;
                        for (int si = 0; si < 16; si++)
                            if (ps[pi].channels[si] == 149)
                                n149++;
                        fprintf(stderr,
                                "[airdropd] peer %02x:%02x:%02x:%02x:%02x:%02x "
                                "root=%02x:%02x:%02x:%02x:%02x:%02x depth=%u "
                                "ctr=%u metric=%u slots149=%d ch0=%u ch1=%u "
                                "ch8=%u ch9=%u seq=",
                                ps[pi].mac[0], ps[pi].mac[1], ps[pi].mac[2],
                                ps[pi].mac[3], ps[pi].mac[4], ps[pi].mac[5],
                                ps[pi].root[0], ps[pi].root[1], ps[pi].root[2],
                                ps[pi].root[3], ps[pi].root[4], ps[pi].root[5],
                                ps[pi].depth, ps[pi].counter, ps[pi].metric,
                                n149, ps[pi].channels[0], ps[pi].channels[1],
                                ps[pi].channels[8], ps[pi].channels[9]);
                        for (int si = 0; si < 16; si++)
                            fprintf(stderr, "%u%s", ps[pi].channels[si],
                                    si == 15 ? "\n" : ",");
                    }
                }
            }
        }
        /* Coalesce RX batches and lwIP output, including TCP ACKs. One tick is
         * only an idle fallback for MIF, channel scheduling and housekeeping;
         * rx_notify/tx_notify wake the loop promptly. Do NOT busy-spin on the
         * single-core D1s: it starves the RX/TX/TLS/SD threads. */
        if (event_ready) {
            rt_uint32_t bits;
            if (rt_event_recv(&g_io_ready, 1u, RT_EVENT_FLAG_OR | RT_EVENT_FLAG_CLEAR,
                              1, &bits) == RT_EOK)
                wakes++;
        } else {
            platform_sleep_ms(1);
        }
    }

    fprintf(stderr, "[airdropd] shutting down\n");
    airdrop_stop();
    if (g_mdns) {
        mdns_responder_stop(g_mdns);
        g_mdns = NULL;
    }
    if (web.fd >= 0)
        webui_server_stop(&web);
    if (drop.fd >= 0)
        opendrop_server_stop(&drop);
    if (drop2.fd >= 0)
        opendrop_server_stop(&drop2);
    if (srv_thread_started)
        pthread_join(srv_tid, NULL);
    if (srv2_thread_started)
        pthread_join(srv_tid2, NULL);
    if (g_bridge) {
        awdl_bridge_close(g_bridge);
        g_bridge = NULL;
    }
    if (bt)
        rtl8822cu_bt_melis_close(bt);
    if (radio)
        rtl8822cu_dev_close(radio);
    return 0;

fail:
    if (g_mdns) {
        mdns_responder_stop(g_mdns);
        g_mdns = NULL;
    }
    if (g_bridge) {
        awdl_bridge_close(g_bridge);
        g_bridge = NULL;
    }
    if (bt)
        rtl8822cu_bt_melis_close(bt);
    if (radio)
        rtl8822cu_dev_close(radio);
    return 1;
}

static void led_heartbeat(void *arg)
{
    (void)arg;
    board_led_init();
    for (;;) {
        board_led_set(1);
        rt_thread_mdelay(100);
        board_led_set(0);
        rt_thread_mdelay(900);
    }
}

extern void airdrop_run(void);

static void airdrop_main(void *arg)
{
    (void)arg;
    airdrop_run();
    for (;;)
        rt_thread_mdelay(1000);
}

int app_entry(void *param)
{
    (void)param;
    rt_thread_t led = rt_thread_create("led", led_heartbeat, NULL, 2048, 20, 10);
    if (led)
        rt_thread_startup(led);
    rt_thread_t app = rt_thread_create("airdropd", airdrop_main, NULL,
                                       262144, 15, 10);
    if (app)
        rt_thread_startup(app);
    return 0;
}
