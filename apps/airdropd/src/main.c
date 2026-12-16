#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <time.h>
#include <rtthread.h>

#include "airdrop.h"
#include "airdrop_mdns.h"
#include "awdl.h"
#include "awdl_frame.h"
#include "platform.h"
#include "webui.h"
#include "opendrop_server.h"
#include "storage.h"
#include "ui.h"
#include "wifi_mgmt.h"

#include "rtl8822cu_devourer.h"
#include "awdl_bridge.h"
#include "mdns_responder.h"
#include "awdl_window.h"
#include "awdl_sched.h"
#include "awdl_ba.h"
#include "awdl_rx_reorder.h"
#include "rtl8822cu_os.h"
#include "rtl8822cu_bt_melis.h"
#include "rtl8822cu_usb_melis.h"
#include "board_led.h"
#include "bt_ble.h"

static volatile int g_stop;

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
static uint64_t g_rx_rate_hist[256];
static uint16_t g_rx_last_rate;
static uint8_t g_rx_last_bw;
static uint16_t g_ba_seq;
static uint64_t g_tx_frames, g_tx_fail, g_tx_us, g_tx_calls;
static uint64_t g_tx_coalesced;
static unsigned g_ack_coalesce_min = 0;
static unsigned g_tx_inflight_limit = 8;
static uint64_t g_tx_coalesce_wait_us = 0;
static uint64_t g_rx_active_until_us;
static uint64_t g_busy_until_us;
static uint64_t g_open_us, g_loop_last_us;
static bool g_rx_ba_enable = true;
static bool g_rx_amsdu_enable = true;
static uint64_t g_rx_amsdu_frames;
static uint64_t g_rx_open_frames, g_rx_closed_frames, g_rx_slot_hist[16];
static uint64_t g_poll_calls, g_poll_frames, g_poll_us;
static uint64_t g_bridge_calls, g_bridge_ok, g_bridge_fail, g_bridge_us;
static uint64_t g_tap_poll_us, g_tap_tx_frames;
static uint64_t g_txq_wait_sum_us, g_txq_wait_max_us, g_txq_wait_count;
static uint64_t host_mono_us(void);

static void deliver_80211_frame(const uint8_t *f, uint32_t len)
{
    if (!g_bridge)
        return;
    uint64_t t0 = host_mono_us();
    int frc = awdl_bridge_rx_80211(g_bridge, f, len);
    uint64_t dt = host_mono_us() - t0;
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
    if (len >= 24 && memcmp(f + 10, k_awdl_self_mac, 6) != 0) {
        const uint8_t *pm = awdl_sched_peer_mac(tsfl);
        if (pm && memcmp(pm, f + 10, 6) == 0)
            g_rx_active_until_us = host_mono_us() + 3000;
    }
    if (len >= 24 && (f[0] & 0x0c) == 0x08 &&
        memcmp(f + 4, k_awdl_self_mac, 6) == 0) {
        g_rx_last_rate = rate;
        g_rx_last_bw = bw;
        g_rx_data_frames++;
        g_rx_data_bytes += len;
        g_busy_until_us = host_mono_us() + 150000;
        if (len >= 26 && (f[0] & 0x8cu) == 0x88u && (f[24] & 0x80u))
            g_rx_amsdu_frames++;
        if (ampdu)
            g_rx_agg_frames++;
        g_rx_rate_hist[rate & 0xff]++;
        if (awdl_sched_window_open(tsfl))
            g_rx_open_frames++;
        else
            g_rx_closed_frames++;
        int slot = awdl_sched_rx_slot(tsfl);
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
        if (memcmp(f + 4, k_awdl_self_mac, 6) == 0 &&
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
            if (!awdl_rx_reorder_process(f, len, &meta, host_mono_us(),
                                         reorder_emit_cb, NULL))
                deliver_80211_frame(f, len);
            return;
        }
    } else {
        /* Declining ADDBA explicitly (status 37) keeps the iPhone on the
         * unaggregated single-frame path instead of retrying ADDBA forever.
         * Hardware RX Block Ack is not available in this devourer backend. */
        if (f[0] == 0xd0 && len >= AWDL_BA_FRAME_LEN && f[24] == 3 &&
            f[25] == 0) {
            struct awdl_ba_request req;
            if (awdl_ba_parse_addba_request(f, len, k_awdl_self_mac, &req)) {
                bool accept = g_rx_ba_enable && req.immediate &&
                              req.tid < AWDL_RX_REORDER_TIDS;
                uint16_t status = accept ? 0 : 37;
                bool allow_amsdu = accept && g_rx_amsdu_enable;
                uint8_t resp[AWDL_BA_FRAME_LEN];
                size_t rn = awdl_ba_build_addba_response(
                    resp, sizeof(resp), &req, k_awdl_self_mac,
                    (uint16_t)(g_ba_seq++ & 0x0fff), allow_amsdu, status);
                int trc = -1;
                if (rn && g_radio)
                    trc = rtl8822cu_dev_tx_frame(g_radio, resp, (uint32_t)rn);
                if (accept) {
                    uint16_t win = req.window ? req.window : AWDL_BA_WINDOW;
                    if (awdl_rx_reorder_addba(req.peer, req.tid, req.ssn, win,
                                              host_mono_us()) != 0)
                        accept = false;
                }
                fprintf(stderr,
                        "[airdropd] ADDBA from %02x:%02x:%02x:%02x:%02x:%02x "
                        "tid=%u window=%u imm=%d amsdu=%d -> %s(%u) "
                        "resp_amsdu=%d tx=%d\n",
                        req.peer[0], req.peer[1], req.peer[2], req.peer[3],
                        req.peer[4], req.peer[5], req.tid, req.window,
                        req.immediate ? 1 : 0, req.amsdu ? 1 : 0,
                        accept ? "accepted" : "declined", status,
                        allow_amsdu ? 1 : 0, trc);
            }
        }
        if (f[0] == 0xd0 && len >= AWDL_BA_DELBA_LEN && f[24] == 3 &&
            f[25] == 2) {
            bool peer_was_sender = false;
            uint8_t tid = 0;
            if (awdl_ba_parse_delba(f, len, k_awdl_self_mac,
                                    &peer_was_sender, &tid) &&
                peer_was_sender)
                awdl_rx_reorder_delba(f + 10, tid, host_mono_us(),
                                      reorder_emit_cb, NULL);
        }
        if (f[0] == 0x84 && len >= 20)
            awdl_rx_reorder_bar(f, len, host_mono_us(), reorder_emit_cb, NULL);
        /* Action frames: FCM36-compatible peer timing/window tracking plus
         * the legacy component peer table/permanent neighbor entry. */
        int sched_rc = awdl_sched_learn(f, len, tsfl);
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

#define TXQ_MAX 64
#define TXQ_FRAME_MAX 1600
#define TX_WORKERS 1
struct txq_item {
    uint16_t len;
    uint8_t data[TXQ_FRAME_MAX];
    bool superseded;
    bool pure_ack;
    uint64_t flow;
    uint32_t ack;
    uint64_t enq_us;
};
static struct txq_item g_txq[TXQ_MAX];
static unsigned g_txq_head, g_txq_count;
static pthread_mutex_t g_tx_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_tx_cv = PTHREAD_COND_INITIALIZER;
static bool g_tx_window_open;
static bool g_tx_stop;
static pthread_t g_tx_threads[TX_WORKERS];
static int g_tx_threads_started;

static bool tx_pure_tcp_ack(const uint8_t *f, uint32_t len, uint64_t *flow,
                            uint32_t *ack)
{
    if (len < 40 + 40 + 20 || f[38] != 0x86 || f[39] != 0xdd)
        return false;
    const uint8_t *ip6 = f + 40;
    if ((ip6[0] >> 4) != 6 || ip6[6] != 6)
        return false;
    uint16_t plen = (uint16_t)((ip6[4] << 8) | ip6[5]);
    const uint8_t *tcp = ip6 + 40;
    if (plen < 20 || (uint32_t)(tcp - f) + plen > len)
        return false;
    unsigned off = (unsigned)(tcp[12] >> 4) * 4u;
    uint8_t flags = tcp[13];
    if (off < 20 || off > plen || plen != off || !(flags & 0x10) ||
        (flags & 0x07))
        return false;
    *ack = ((uint32_t)tcp[8] << 24) | ((uint32_t)tcp[9] << 16) |
           ((uint32_t)tcp[10] << 8) | tcp[11];
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < 16; i++) {
        h ^= ip6[8 + i];
        h *= 1099511628211ull;
        h ^= ip6[24 + i];
        h *= 1099511628211ull;
    }
    for (int i = 0; i < 4; i++) {
        h ^= tcp[i];
        h *= 1099511628211ull;
    }
    *flow = h;
    return true;
}

static int bridge_tx(const void *frame, uint32_t len, void *ctx)
{
    (void)ctx;
    if (!g_radio || !frame || len < 24 || len > TXQ_FRAME_MAX)
        return -1;
    const uint8_t *f = frame;
    uint64_t flow = 0;
    uint32_t ack = 0;
    bool pure_ack = tx_pure_tcp_ack(f, len, &flow, &ack);
    pthread_mutex_lock(&g_tx_mu);
    if (g_txq_count >= TXQ_MAX) {
        g_tx_fail++;
        pthread_mutex_unlock(&g_tx_mu);
        return -1;
    }
    if (pure_ack && g_ack_coalesce_min) {
        unsigned live = 0;
        for (unsigned i = 0; i < g_txq_count; i++) {
            unsigned j = (g_txq_head + i) % TXQ_MAX;
            struct txq_item *old = &g_txq[j];
            if (old->superseded || !old->pure_ack || old->flow != flow)
                continue;
            if ((int32_t)(ack - old->ack) >= 0)
                live++;
        }
        if (live >= g_ack_coalesce_min) {
            for (unsigned i = 0; i < g_txq_count; i++) {
                unsigned j = (g_txq_head + i) % TXQ_MAX;
                struct txq_item *old = &g_txq[j];
                if (old->superseded || !old->pure_ack || old->flow != flow)
                    continue;
                if ((int32_t)(ack - old->ack) >= 0) {
                    old->superseded = true;
                    g_tx_coalesced++;
                }
            }
        }
    }
    unsigned idx = (g_txq_head + g_txq_count) % TXQ_MAX;
    memcpy(g_txq[idx].data, frame, len);
    g_txq[idx].len = (uint16_t)len;
    g_txq[idx].superseded = false;
    g_txq[idx].pure_ack = pure_ack;
    g_txq[idx].flow = flow;
    g_txq[idx].ack = ack;
    g_txq[idx].enq_us = host_mono_us();
    g_txq_count++;
    pthread_cond_signal(&g_tx_cv);
    pthread_mutex_unlock(&g_tx_mu);
    return 0;
}

static void *tx_worker(void *arg)
{
    (void)arg;
    while (1) {
        struct txq_item batch[3];
        int n = 0;
        pthread_mutex_lock(&g_tx_mu);
        while (!g_tx_stop &&
               (!g_tx_window_open || g_txq_count == 0))
            pthread_cond_wait(&g_tx_cv, &g_tx_mu);
        if (g_tx_stop) {
            pthread_mutex_unlock(&g_tx_mu);
            break;
        }
        while (!g_tx_stop && g_tx_window_open && g_txq_count < 3)
            break;
        if (g_tx_stop || !g_tx_window_open) {
            pthread_mutex_unlock(&g_tx_mu);
            if (g_tx_stop)
                break;
            continue;
        }
        if (g_tx_inflight_limit) {
            uint32_t inflight = 0;
            if (rtl8822cu_dev_tx_inflight(g_radio, &inflight) == 0 &&
                inflight >= g_tx_inflight_limit) {
                pthread_mutex_unlock(&g_tx_mu);
                platform_sleep_ms(1);
                continue;
            }
        }
        while (n < 3 && g_txq_count > 0) {
            struct txq_item *it = &g_txq[g_txq_head];
            g_txq_head = (g_txq_head + 1) % TXQ_MAX;
            g_txq_count--;
            if (it->superseded)
                continue;
            uint64_t now = host_mono_us();
            uint64_t wait = now >= it->enq_us ? now - it->enq_us : 0;
            g_txq_wait_sum_us += wait;
            if (wait > g_txq_wait_max_us)
                g_txq_wait_max_us = wait;
            g_txq_wait_count++;
            batch[n++] = *it;
        }
        pthread_mutex_unlock(&g_tx_mu);
        if (!n)
            continue;
        const void *frames[3];
        uint32_t lens[3];
        for (int i = 0; i < n; i++) {
            frames[i] = batch[i].data;
            lens[i] = batch[i].len;
        }
        uint64_t t0 = host_mono_us();
        int sent = rtl8822cu_dev_tx_frames(g_radio, frames, lens, n);
        uint64_t dt = host_mono_us() - t0;
        pthread_mutex_lock(&g_tx_mu);
        g_tx_us += dt;
        g_tx_calls++;
        if (sent <= 0) {
            g_tx_fail += (uint64_t)n;
        } else {
            if (sent > n)
                sent = n;
            g_tx_frames += (uint64_t)sent;
            if (sent < n)
                g_tx_fail += (uint64_t)(n - sent);
        }
        pthread_mutex_unlock(&g_tx_mu);
    }
    return NULL;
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
        "  --device-name NAME   AirDrop instance name (default RTL8822CU-AirDrop)\n"
        "  --save-dir DIR       directory for received files (default ./airdrop-save)\n"
        "  --iface NAME         AWDL link-local interface name (default awdl0)\n"
        "  --web-port PORT      WebUI/API port (default 8080, 0 = disable)\n"
        "  --port PORT          AirDrop HTTPS port (default 8770, also binds 8771)\n"
        "  --max-file-mb N      per-file limit (default 256)\n"
        "  --vid HEX --pid HEX  USB VID/PID (default 0bda:c82c)\n"
        "  --channel N          initial AWDL channel 6/44/149 (default 6)\n"
        "  --pin-channel N      pin channel 6/44/149 (default 0 = follow peer)\n"
        "  --width N            initial channel width 20/40/80 (default 20)\n"
        "  --rate SPEC          devourer TX mode, e.g. 6M, MCS7, VHT1SS_MCS0\n"
        "  --retry N            hardware retry limit (default 7)\n"
        "  --skip-reset         do not libusb_reset_device on open\n"
        "  --no-radio           run protocol stack without opening the USB radio\n"
        "  --no-bt              disable RTL8822CU Bluetooth / BLE wake\n"
        "  --require-bt         fail start if Bluetooth is unavailable\n"
        "  --bt-fw PATH         RTL8822CU BT firmware path\n"
        "  --cert PATH --key PATH  TLS identity (default DIR/airdrop_{cert,key}.pem)\n"
        "  --verbose            verbose driver logging\n"
        "  --dump-rx            log received 802.11 frames\n"
        "  --no-bridge          do not create the awdl0 TAP IPv6 bridge\n"
        "  --help\n",
        argv0);
}

static uint64_t host_mono_us(void)
{
    return (uint64_t)rt_tick_get() * (1000000ull / RT_TICK_PER_SECOND);
}


int main(int argc, char **argv)
{
    struct airdrop_config cfg = {
        .device_name = "RTL8822CU-Drop",
        .save_dir = "/mnt/E/airdrop",
        .max_file_mb = 4096,
        .allow_everyone = true,
        .enable_send = true,
    };
    const char *iface = "awdl0";
    const char *bt_fw = "/mnt/D/rtl8822cu_fw.bin";
    const char *cert = NULL;
    const char *key = NULL;
    uint16_t vid = 0x0bda, pid = 0xc82c;
    uint8_t channel = 6, width = 20;
    int pin_channel = 0;
    int retry = 7;
    int web_port = 8080;
    int airdrop_port = 8770;
    const char *rate = "6M";
    bool no_radio = false, no_bt = false, require_bt = false;
    bool skip_reset = false, verbose = false, dump_rx = false;
    bool no_bridge = false;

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
        } else if (strcmp(a, "--dump-rx") == 0) {
            dump_rx = true;
        } else if (strcmp(a, "--no-bridge") == 0) {
            no_bridge = true;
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
    const char *rto_env = env_get("AIRDROP_RX_REORDER_TIMEOUT_MS");
    if (rto_env && atoi(rto_env) >= 1)
        awdl_rx_reorder_set_timeout_us((uint64_t)atoi(rto_env) * 1000ull);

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
    if (!no_radio) {
        int usb_rc = rtl8822cu_usb_melis_init();
        printf("[airdropd] rtl8822cu_usb_melis_init rc=%d\n", usb_rc);
        for (int i = 0; i < 50 && !rtl8822cu_usb_melis_wifi_present(); ++i)
            rt_thread_mdelay(100);
        printf("[airdropd] usb wifi present=%d bt present=%d\n",
               rtl8822cu_usb_melis_wifi_present(),
               rtl8822cu_usb_melis_bt_present());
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
        rcfg.log_level = env_get("AIRDROP_DRIVER_LOG") ? 2 : 3;
        char err[256] = {0};
        if (verbose)
            fprintf(stderr, "[airdropd] opening RTL8822CU radio...\n");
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
        if (rtl8822cu_dev_set_ack_responder(radio, k_awdl_self_mac) == 0)
            fprintf(stderr, "[airdropd] hardware ACK responder armed\n");
        else
            fprintf(stderr, "[airdropd] hardware ACK responder unavailable\n");
        {
            bool cca_p = false, cca_e = false;
            if (rtl8822cu_dev_get_cca(radio, &cca_p, &cca_e) == 0) {
                fprintf(stderr,
                        "[airdropd] CCA gates primary=%s edcca=%s\n",
                        cca_p ? "OFF" : "on", cca_e ? "OFF" : "on");
                const char *cca_env = env_get("AIRDROP_CCA");
                if (!cca_env || atoi(cca_env) != 0) {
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

    struct rtl8822cu_bt_melis *bt = NULL;
    if (!no_bt) {
        struct rtl8822cu_bt_melis_config bcfg;
        memset(&bcfg, 0, sizeof(bcfg));
        bcfg.rom_version = 3;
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
        memcpy(bcfg.self_mac, k_awdl_self_mac, 6);
        memcpy(bcfg.bssid, bssid, 6);
        char berr[256] = {0};
        g_bridge = awdl_bridge_open(&bcfg, berr, sizeof(berr));
        if (g_bridge) {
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
    }
    if (airdrop_start() != 0) {
        fprintf(stderr, "[airdropd] airdrop_start failed\n");
        goto fail;
    }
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

    fprintf(stderr, "[airdropd] started: name=\"%s\" save=%s\n",
            cfg.device_name, cfg.save_dir);

    pthread_t srv_tid, srv_tid2;
    struct server_thread_arg srv_arg = { .srv = &drop, .stop = &g_stop };
    struct server_thread_arg srv_arg2 = { .srv = &drop2, .stop = &g_stop };
    int srv_thread_started = 0, srv2_thread_started = 0;
    if (drop.fd >= 0 &&
        pthread_create(&srv_tid, NULL, opendrop_server_thread, &srv_arg) == 0)
        srv_thread_started = 1;
    if (drop2.fd >= 0 &&
        pthread_create(&srv_tid2, NULL, opendrop_server_thread, &srv_arg2) == 0)
        srv2_thread_started = 1;

    unsigned long long stats_interval_ms = 5000;
    const char *sme = env_get("AIRDROP_STATS_MS");
    if (sme && atoi(sme) >= 100)
        stats_interval_ms = (unsigned long long)atoi(sme);
    unsigned long long next_report = platform_uptime_ms() + stats_interval_ms;
    uint32_t fallback_us = 0;
    uint32_t now_us = 0;
    uint32_t mif_tx_count = 0;
    bool last_open = false;
    uint8_t current_channel = channel;
    uint8_t current_width = width;
    uint8_t pending_channel = 0;
    uint32_t pending_since = 0;
    if (radio) {
        g_tx_stop = false;
        const char *cme = env_get("AIRDROP_ACK_COALESCE_MIN");
        if (cme)
            g_ack_coalesce_min = (unsigned)atoi(cme);
        const char *ife = env_get("AIRDROP_TX_INFLIGHT");
        if (ife)
            g_tx_inflight_limit = (unsigned)atoi(ife);
        const char *cue = env_get("AIRDROP_TX_COALESCE_US");
        if (cue)
            g_tx_coalesce_wait_us = (uint64_t)strtoul(cue, NULL, 0);
        int want_workers = 1;
        const char *wenv = env_get("AIRDROP_TX_WORKERS");
        if (wenv && atoi(wenv) > 0)
            want_workers = atoi(wenv);
        if (want_workers > TX_WORKERS)
            want_workers = TX_WORKERS;
        for (int i = 0; i < want_workers; i++) {
            if (pthread_create(&g_tx_threads[i], NULL, tx_worker, NULL) == 0)
                g_tx_threads_started++;
        }
    }
    while (!g_stop) {
        if (radio) {
            uint64_t poll_t0 = host_mono_us();
            int poll_frames = rtl8822cu_dev_poll(radio);
            g_poll_calls++;
            if (poll_frames > 0)
                g_poll_frames += (uint64_t)poll_frames;
            g_poll_us += host_mono_us() - poll_t0;
            uint64_t tsf = 0;
            /* raw_get_tsf caches the hardware TSF read for 50 ms and
             * extrapolates with the host monotonic clock; resync often so the
             * scheduling clock stays in the RX-descriptor TSF domain. */
            if (rtl8822cu_dev_get_tsf(radio, &tsf) == 0)
                now_us = (uint32_t)tsf;
            else {
                fallback_us += 3000;
                now_us = fallback_us;
            }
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
            size_t mlen = awdl_sched_step(now_us, mif, sizeof(mif));
            if (mlen) {
                if (rtl8822cu_dev_tx_frame(radio, mif, (uint32_t)mlen) == 0)
                    mif_tx_count++;
            }
            uint64_t mono_now = host_mono_us();
            bool open = awdl_sched_window_open(now_us);
            if (!open && g_rx_active_until_us > mono_now)
                open = true;
            if (g_loop_last_us && mono_now > g_loop_last_us && open)
                g_open_us += mono_now - g_loop_last_us;
            g_loop_last_us = mono_now;
            if (open != last_open) {
                if (verbose)
                    fprintf(stderr, "[airdropd] AWDL window %s peer=%s now=%u\n",
                            open ? "open" : "closed",
                            awdl_sched_has_peer(now_us) ? "yes" : "no",
                            now_us);
                last_open = open;
            }
            if (g_mdns && open)
                (void)mdns_responder_poll(g_mdns);
            pthread_mutex_lock(&g_tx_mu);
            if (open != g_tx_window_open) {
                g_tx_window_open = open;
                if (open)
                    pthread_cond_broadcast(&g_tx_cv);
            }
            pthread_mutex_unlock(&g_tx_mu);
            if (g_bridge && open) {
                uint64_t tap_t0 = host_mono_us();
                int tap_sent = awdl_bridge_poll_tap(g_bridge, bridge_tx, radio);
                g_tap_poll_us += host_mono_us() - tap_t0;
                if (tap_sent > 0)
                    g_tap_tx_frames += (uint64_t)tap_sent;
            }
        } else if (g_mdns) {
            (void)mdns_responder_poll(g_mdns);
        }
        awdl_rx_reorder_flush(host_mono_us(), reorder_emit_cb, NULL);
        (void)airdrop_poll();
        if (web.fd >= 0)
            (void)webui_server_poll(&web);
        unsigned long long now = platform_uptime_ms();
        if (now >= next_report) {
            next_report = now + stats_interval_ms;
            struct airdrop_stats st;
            airdrop_get_stats(&st);
            if (verbose || st.peers_seen || st.transfers_ok ||
                st.transfers_failed || radio) {
                fprintf(stderr,
                        "[airdropd] peers=%u ok=%u fail=%u rx=%lluB sent=%u "
                        "sched_peer=%d open=%d mif_tx=%u\n",
                        st.peers_seen, st.transfers_ok, st.transfers_failed,
                        (unsigned long long)st.bytes_received,
                        st.transfers_sent,
                        radio && awdl_sched_has_peer(now_us) ? 1 : 0,
                        last_open ? 1 : 0, mif_tx_count);
                if (verbose && radio) {
                    static struct rtl8822cu_dev_rx_timing prev_rt;
                    static bool have_prev_rt;
                    static uint64_t prev_poll_calls, prev_poll_frames, prev_poll_us;
                    static uint64_t prev_bridge_calls, prev_bridge_ok, prev_bridge_fail;
                    static uint64_t prev_bridge_us, prev_tap_us, prev_tap_tx;
                    static uint64_t prev_txqw_sum, prev_txqw_max, prev_txqw_n;
                    static unsigned long long prev_report_ms;
                    unsigned long long dt_ms = prev_report_ms ?
                        now - prev_report_ms : stats_interval_ms;
                    if (!dt_ms)
                        dt_ms = 1;
                    prev_report_ms = now;
                    unsigned r1 = 0, r2 = 0;
                    for (unsigned r = 1; r < 256; r++) {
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
                            "txavg=%.1fus txcallavg=%.1fus txcalls=%llu txbatch=%.2f "
                            "coalesced=%llu openms=%llu\n",
                            current_channel, pin_channel,
                            (unsigned long long)g_rx_data_frames,
                            (unsigned long long)g_rx_agg_frames,
                            (unsigned long long)g_rx_data_bytes,
                            r1, r2, g_rx_last_bw,
                            (unsigned long long)g_tx_frames,
                            (unsigned long long)g_tx_fail,
                            g_tx_frames ?
                                (double)g_tx_us / (double)g_tx_frames : 0.0,
                            g_tx_calls ?
                                (double)g_tx_us / (double)g_tx_calls : 0.0,
                            (unsigned long long)g_tx_calls,
                            g_tx_calls ?
                                (double)g_tx_frames / (double)g_tx_calls : 0.0,
                            (unsigned long long)g_tx_coalesced,
                            (unsigned long long)(g_open_us / 1000ull));
                    uint64_t txsub = 0, txfail = 0;
                    uint32_t txinfl = 0;
                    (void)rtl8822cu_dev_tx_stats(g_radio, &txsub, &txfail,
                                                 &txinfl);
                    fprintf(stderr,
                            "[airdropd] txstats submitted=%llu failed=%llu "
                            "inflight=%u\n",
                            (unsigned long long)txsub,
                            (unsigned long long)txfail, txinfl);
                    struct awdl_rx_reorder_stats rs;
                    awdl_rx_reorder_get_stats(&rs);
                    fprintf(stderr,
                            "[airdropd] rxreorder recv=%llu delivered=%llu "
                            "buffered=%llu dup=%llu timeouts=%llu resync=%llu "
                            "maxdepth=%u\n",
                            (unsigned long long)rs.received,
                            (unsigned long long)rs.delivered,
                            (unsigned long long)rs.buffered,
                            (unsigned long long)rs.duplicates,
                            (unsigned long long)rs.timeouts,
                            (unsigned long long)rs.resyncs, rs.max_depth);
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
                        uint64_t d_bridge_us = g_bridge_us - prev_bridge_us;
                        uint64_t d_txqw_n = g_txq_wait_count - prev_txqw_n;
                        uint64_t d_txqw_sum = g_txq_wait_sum_us - prev_txqw_sum;
                        double poll_avg = d_poll_frames ?
                            (double)d_poll_delay / (double)d_poll_frames : 0.0;
                        double bridge_avg = d_bridge ?
                            (double)d_bridge_us / (double)d_bridge : 0.0;
                        double txq_avg = d_txqw_n ?
                            (double)d_txqw_sum / (double)d_txqw_n : 0.0;
                        double gap_avg = d_gaps ?
                            (double)d_gap_sum / (double)d_gaps : 0.0;
                        double tsf_gap_avg = d_tsf_gaps ?
                            (double)d_tsf_sum / (double)d_tsf_gaps : 0.0;
                        fprintf(stderr,
                                "[airdropd] seg dt=%llums poll_calls=%llu "
                                "poll_frames=%llu poll_us=%llu rxq_wait_avg=%.1fus "
                                "rxq_wait_max=%llu bridge=%llu ok=%llu fail=%llu "
                                "b_us=%llu b_avg=%.1fus tap_us=%llu tap_tx=%llu "
                                "txqw_avg=%.1fus txqw_max=%llu\n",
                                (unsigned long long)dt_ms,
                                (unsigned long long)(g_poll_calls - prev_poll_calls),
                                (unsigned long long)d_poll_frames,
                                (unsigned long long)(g_poll_us - prev_poll_us),
                                poll_avg,
                                (unsigned long long)rt.poll_delay_max_us,
                                (unsigned long long)d_bridge,
                                (unsigned long long)d_bridge_ok,
                                (unsigned long long)d_bridge_fail,
                                (unsigned long long)d_bridge_us, bridge_avg,
                                (unsigned long long)(g_tap_poll_us - prev_tap_us),
                                (unsigned long long)(g_tap_tx_frames - prev_tap_tx),
                                txq_avg,
                                (unsigned long long)g_txq_wait_max_us);
                        fprintf(stderr,
                                "[airdropd] rxseg data=%llu bytes=%llu rate=%.2fMB/s "
                                "gaps=%llu gap_avg=%.1fus gap_max=%llu hist="
                                "%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
                                (unsigned long long)d_data,
                                (unsigned long long)d_bytes,
                                dt_ms ? (double)d_bytes / ((double)dt_ms * 1000.0) : 0.0,
                                (unsigned long long)d_gaps, gap_avg,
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
                                "[airdropd] rxseg_tsf gaps=%llu gap_avg=%.1fus "
                                "gap_max=%llu hist="
                                "%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
                                (unsigned long long)d_tsf_gaps, tsf_gap_avg,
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
                    prev_txqw_n = g_txq_wait_count;
                    prev_txqw_sum = g_txq_wait_sum_us;
                    prev_txqw_max = g_txq_wait_max_us;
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
        if (host_mono_us() >= g_busy_until_us) {
            platform_sleep_ms(1);
        } else {
            rt_thread_yield();
        }
    }

    fprintf(stderr, "[airdropd] shutting down\n");
    pthread_mutex_lock(&g_tx_mu);
    g_tx_stop = true;
    g_tx_window_open = false;
    pthread_cond_broadcast(&g_tx_cv);
    pthread_mutex_unlock(&g_tx_mu);
    for (int i = 0; i < g_tx_threads_started; i++)
        pthread_join(g_tx_threads[i], NULL);
    g_tx_threads_started = 0;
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
