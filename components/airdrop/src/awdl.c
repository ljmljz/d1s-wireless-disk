/*
 * AWDL peer/election/sync state machine.
 * Timing and TLV layout informed by ESP32Drop (0BSD).
 */
#include "awdl.h"
#include "awdl_frame.h"
#include "awdl_window.h"
#include "awdl_ba.h"

#include <string.h>
#include <stdio.h>

#define AWDL_MAX_PEERS 8
#define AWDL_PEER_TTL_MS 120000u
#define AWDL_MIF_INTERVAL_MS 20u
#define AWDL_TXQ_MAX 16
#define AWDL_TX_FRAME_MAX 1600
#define AWDL_AMP_MAX 8
#define AWDL_RX_SLOTS 16
#define AWDL_BULK_FRAMES 6
#define AWDL_BULK_WINDOW_MS 100u

struct awdl_tx_entry {
    uint16_t len;
    uint8_t data[AWDL_TX_FRAME_MAX];
};

struct awdl_rx_slot {
    bool used;
    uint16_t seq;
    uint16_t len;
    uint8_t data[AWDL_TX_FRAME_MAX];
};

struct awdl_peer_slot {
    struct awdl_peer peer;
    uint32_t last_ms;
    bool used;
    bool saw_airdrop;
};

static struct {
    const struct awdl_radio_ops *radio;
    const struct awdl_peer_ops *peers;
    struct awdl_peer_slot slot[AWDL_MAX_PEERS];
    int count;
    bool inited;
    bool running;
    uint8_t self[AWDL_ETH_ALEN];
    uint8_t master[AWDL_ETH_ALEN];
    bool have_master;
    uint32_t metric;
    uint32_t counter;
    uint16_t aw_seq;
    uint8_t chan_seq[16];
    uint16_t ch6_mask;
    uint8_t peer_chan_seq[16];
    bool have_peer_chan;
    awdl_channel_t peer_chan;
    char service_id[32];
    awdl_channel_t chan;
    uint64_t tsf_us;
    uint32_t last_mif_ms;
    uint32_t now_ms;

    struct awdl_tx_entry txq[AWDL_TXQ_MAX];
    int txq_count;
    uint8_t tx_peer[AWDL_ETH_ALEN];
    bool tx_have_peer;
    struct awdl_ba_tx tx_ba;
    uint32_t bulk_frames;
    uint32_t bulk_window_ms;
    struct awdl_tx_stats tx_stats;

    struct awdl_rx_slot rx_slot[AWDL_RX_SLOTS];
    struct awdl_ba_session rx_ba;
    bool rx_ba_active;
} g;

static const uint8_t k_bssid[6] = AWDL_BSSID_BYTES;
static const uint8_t k_default_self[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
static const char k_default_service_id[] = "020000000001";

static int peer_find(const uint8_t addr[AWDL_ETH_ALEN])
{
    for (int i = 0; i < AWDL_MAX_PEERS; i++)
        if (g.slot[i].used && memcmp(g.slot[i].peer.addr, addr, AWDL_ETH_ALEN) == 0)
            return i;
    return -1;
}

static int peer_slot(void)
{
    for (int i = 0; i < AWDL_MAX_PEERS; i++)
        if (!g.slot[i].used)
            return i;
    int oldest = 0;
    uint32_t age = 0;
    for (int i = 0; i < AWDL_MAX_PEERS; i++) {
        uint32_t d = g.now_ms - g.slot[i].last_ms;
        if (d >= age) {
            age = d;
            oldest = i;
        }
    }
    if (g.peers && g.peers->on_peer_removed)
        g.peers->on_peer_removed(g.slot[oldest].peer.addr);
    memset(&g.slot[oldest], 0, sizeof(g.slot[oldest]));
    return oldest;
}

static struct awdl_peer_slot *peer_upsert(const uint8_t addr[AWDL_ETH_ALEN], int8_t rssi)
{
    int i = peer_find(addr);
    bool added = false;
    if (i < 0) {
        i = peer_slot();
        g.slot[i].used = true;
        memcpy(g.slot[i].peer.addr, addr, AWDL_ETH_ALEN);
        g.slot[i].peer.rssi = rssi;
        added = true;
    } else {
        int16_t avg = ((int16_t)g.slot[i].peer.rssi * 3 + rssi) / 4;
        g.slot[i].peer.rssi = (int8_t)avg;
    }
    g.slot[i].last_ms = g.now_ms;
    if (added) {
        g.count++;
        if (g.peers && g.peers->on_peer_added)
            g.peers->on_peer_added(&g.slot[i].peer);
    }
    return &g.slot[i];
}

static void set_master(const uint8_t addr[AWDL_ETH_ALEN], uint32_t metric,
                       uint32_t counter)
{
    memcpy(g.master, addr, AWDL_ETH_ALEN);
    g.metric = metric;
    g.counter = counter;
    g.have_master = true;
}

static void ensure_master(void)
{
    if (!g.have_master) {
        set_master(g.self, 60, 0);
        memset(g.chan_seq, 6, sizeof(g.chan_seq));
        g.ch6_mask = awdl_chanseq_ch6_mask(g.chan_seq);
    }
}

static bool better_master(const uint8_t addr[AWDL_ETH_ALEN], uint32_t metric,
                          uint32_t counter)
{
    if (!g.have_master)
        return true;
    if (counter != g.counter)
        return counter > g.counter;
    if (metric != g.metric)
        return metric > g.metric;
    return memcmp(addr, g.master, AWDL_ETH_ALEN) > 0;
}

/* nekodrop's peer_channel rule: slots 6,7,14,15 are the phone's own Wi-Fi;
 * 44 wins over 149 when present in the non-Wi-Fi slots. */
static awdl_channel_t peer_channel_from_seq(const uint8_t seq[16])
{
    bool names149 = false;
    if (!(seq[6] == 149 || seq[7] == 149 || seq[14] == 149 || seq[15] == 149)) {
        for (int n = 0; n < 16; n++)
            if ((n & 7) < 6 && seq[n] == 149)
                names149 = true;
    }
    bool wifi44 = seq[6] == 44 || seq[7] == 44 || seq[14] == 44 ||
                  seq[15] == 44;
    bool names44 = false;
    if (names149 ? !wifi44 : true) {
        for (int n = 0; n < 16; n++)
            if ((n & 7) < 6 && seq[n] == 44)
                names44 = true;
    }
    if (names44)
        return AWDL_CHAN_44;
    if (names149)
        return AWDL_CHAN_149;
    return AWDL_CHAN_6;
}

static void expire_peers(void)
{
    for (int i = 0; i < AWDL_MAX_PEERS; i++) {
        if (!g.slot[i].used)
            continue;
        if ((uint32_t)(g.now_ms - g.slot[i].last_ms) <= AWDL_PEER_TTL_MS)
            continue;
        if (g.peers && g.peers->on_peer_removed)
            g.peers->on_peer_removed(g.slot[i].peer.addr);
        memset(&g.slot[i], 0, sizeof(g.slot[i]));
        if (g.count > 0)
            g.count--;
    }
}

static void update_channel(void)
{
    /* Discovery/association stays on the social channel 6 like ESP32Drop (which
     * iPhone 6s interoperates with); 5 GHz/80 MHz is for the throughput phase. */
    awdl_channel_t next = AWDL_CHAN_6;
    if (next != g.chan) {
        g.chan = next;
        if (g.radio && g.radio->set_channel)
            (void)g.radio->set_channel(next);
    }
}

static void send_mif(void)
{
    if (!g.radio || !g.radio->tx_frame)
        return;
    struct awdl_mif_params p;
    memset(&p, 0, sizeof(p));
    p.src = g.self;
    p.master = g.master;
    p.instance = g.service_id[0] ? g.service_id : k_default_service_id;
    p.metric = g.metric;
    p.counter = g.counter;
    p.tsf_us = (uint32_t)g.tsf_us;
    p.aw_seq = g.aw_seq;
    p.channel = (uint8_t)(g.chan == AWDL_CHAN_6 ? 6 : (g.chan == AWDL_CHAN_44 ? 44 : 149));
    p.have_window = g.have_master;
    p.rx_now_us = (uint32_t)g.tsf_us;
    p.phase_us = (uint32_t)(g.tsf_us % (uint64_t)AWDL_AWC_US);

    uint8_t frame[AWDL_FRAME_MAX];
    size_t len = awdl_frame_build_mif(frame, sizeof(frame), &p);
    if (len)
        (void)g.radio->tx_frame(frame, (uint32_t)len);
    g.aw_seq++;
}

static bool is_ba_frame(const uint8_t *f, size_t len)
{
    return len >= 28 && f[0] == 0xd0 && f[24] == 3 &&
           (f[25] == 0 || f[25] == 1 || f[25] == 2);
}

static void rx_deliver(const uint8_t *frame, size_t len, int8_t rssi)
{
    if (g.peers && g.peers->on_frame)
        g.peers->on_frame(frame, (uint32_t)len, rssi);
}

static void rx_qos_input(const uint8_t *frame, size_t len, uint16_t seq,
                         int8_t rssi)
{
    if (!g.rx_ba_active) {
        rx_deliver(frame, len, rssi);
        return;
    }
    if (!g.rx_ba.active) {
        awdl_ba_init(&g.rx_ba, seq);
        g.rx_ba_active = true;
    }
    int16_t diff = (int16_t)(seq - g.rx_ba.next_seq);
    if (diff < 0 || diff >= AWDL_BA_WINDOW)
        return;
    if (diff == 0) {
        rx_deliver(frame, len, rssi);
        g.rx_ba.next_seq = (uint16_t)((seq + 1) & 0x0fff);
        g.rx_ba.start_seq = g.rx_ba.next_seq;
        for (;;) {
            int found = -1;
            for (int i = 0; i < AWDL_RX_SLOTS; i++) {
                if (g.rx_slot[i].used &&
                    g.rx_slot[i].seq == g.rx_ba.next_seq) {
                    found = i;
                    break;
                }
            }
            if (found < 0)
                break;
            rx_deliver(g.rx_slot[found].data, g.rx_slot[found].len, rssi);
            g.rx_slot[found].used = false;
            g.rx_ba.next_seq =
                (uint16_t)((g.rx_ba.next_seq + 1) & 0x0fff);
            g.rx_ba.start_seq = g.rx_ba.next_seq;
        }
        return;
    }
    if (len > AWDL_TX_FRAME_MAX)
        return;
    int slot = -1;
    for (int i = 0; i < AWDL_RX_SLOTS; i++) {
        if (g.rx_slot[i].used && g.rx_slot[i].seq == seq)
            return;
        if (!g.rx_slot[i].used && slot < 0)
            slot = i;
    }
    if (slot < 0)
        slot = 0;
    g.rx_slot[slot].used = true;
    g.rx_slot[slot].seq = seq;
    g.rx_slot[slot].len = (uint16_t)len;
    memcpy(g.rx_slot[slot].data, frame, len);
    g.tx_stats.rx_reordered++;
}

static int handle_ba_frame(const uint8_t *f, size_t len)
{
    uint8_t action = f[25];
    uint64_t now = g.tsf_us;
    if (action == 0) {
        struct awdl_ba_request req;
        if (!awdl_ba_parse_addba_request(f, len, g.self, &req))
            return -1;
        uint8_t resp[AWDL_BA_FRAME_LEN];
        size_t n = awdl_ba_build_addba_response(resp, sizeof(resp), &req,
                                                g.self,
                                                (uint16_t)(g.aw_seq++ & 0x0fff),
                                                false, 0);
        if (n && g.radio && g.radio->tx_frame)
            (void)g.radio->tx_frame(resp, (uint32_t)n);
        awdl_ba_init(&g.rx_ba, req.ssn);
        g.rx_ba_active = true;
        for (int i = 0; i < AWDL_RX_SLOTS; i++)
            g.rx_slot[i].used = false;
        return 0;
    }
    if (action == 1) {
        if (!g.tx_have_peer || len < AWDL_BA_FRAME_LEN)
            return 0;
        if (awdl_ba_tx_on_answer(&g.tx_ba, f, len, now) &&
            g.tx_ba.state == AWDL_BA_SETUP_PENDING) {
            if (awdl_ba_tx_confirm_setup(&g.tx_ba, now))
                g.tx_stats.addba_active++;
        }
        return 0;
    }
    if (action == 2) {
        bool peer_was_sender = false;
        uint8_t tid = 0;
        if (awdl_ba_parse_delba(f, len, g.self, &peer_was_sender, &tid)) {
            if (peer_was_sender) {
                awdl_ba_reset(&g.rx_ba);
                g.rx_ba_active = false;
                for (int i = 0; i < AWDL_RX_SLOTS; i++)
                    g.rx_slot[i].used = false;
            } else if (g.tx_have_peer) {
                (void)awdl_ba_tx_on_delba(&g.tx_ba, f, len, now);
            }
        }
        return 0;
    }
    return -1;
}

static void txq_remove(int n)
{
    if (n <= 0)
        return;
    if (n >= g.txq_count) {
        g.txq_count = 0;
        return;
    }
    memmove(&g.txq[0], &g.txq[n],
            (size_t)(g.txq_count - n) * sizeof(g.txq[0]));
    g.txq_count -= n;
}

static void awdl_tx_flush(void)
{
    if (g.txq_count <= 0)
        return;
    if (g.tx_ba.state != AWDL_BA_ACTIVE || !g.radio ||
        (!g.radio->tx_frame && !g.radio->tx_ampdu)) {
        int n = g.txq_count;
        for (int i = 0; i < n; i++) {
            if (g.radio && g.radio->tx_frame)
                (void)g.radio->tx_frame(g.txq[i].data, g.txq[i].len);
        }
        g.tx_stats.fallback_frames += (uint32_t)n;
        txq_remove(n);
        return;
    }

    uint16_t seq = g.tx_ba.next_seq;
    if (g.txq_count == 1) {
        static uint8_t qframe[AWDL_TX_FRAME_MAX + 8];
        size_t qlen = awdl_ba_build_qos_data(g.txq[0].data, g.txq[0].len,
                                             AWDL_BA_TID, seq, qframe,
                                             sizeof(qframe));
        if (qlen && g.radio->tx_frame &&
            g.radio->tx_frame(qframe, (uint32_t)qlen) == 0) {
            g.tx_ba.next_seq = (uint16_t)((seq + 1) & 0x0fff);
            g.tx_ba.last_activity_us = g.tsf_us;
            g.tx_stats.ampdu_frames++;
            txq_remove(1);
        }
        return;
    }

    if (!g.radio->tx_ampdu)
        return;
    static uint8_t qframes[AWDL_AMP_MAX][AWDL_TX_FRAME_MAX + 8];
    static uint8_t ampdu[AWDL_AMP_MAX * (AWDL_TX_FRAME_MAX + 16)];
    struct awdl_mpdu mp[AWDL_AMP_MAX];
    int count = g.txq_count < AWDL_AMP_MAX ? g.txq_count : AWDL_AMP_MAX;
    int used = 0;
    for (int i = 0; i < count; i++) {
        size_t qlen = awdl_ba_build_qos_data(
            g.txq[i].data, g.txq[i].len, AWDL_BA_TID,
            (uint16_t)((seq + i) & 0x0fff), qframes[i], sizeof(qframes[i]));
        if (!qlen)
            break;
        mp[i].data = qframes[i];
        mp[i].len = (uint16_t)qlen;
        used++;
    }
    if (used == 0)
        return;
    size_t alen = awdl_ampdu_pack(mp, used, ampdu, sizeof(ampdu));
    if (alen && g.radio->tx_ampdu(ampdu, (uint32_t)alen) == 0) {
        for (int i = 0; i < used; i++)
            g.tx_ba.next_seq =
                (uint16_t)((g.tx_ba.next_seq + 1) & 0x0fff);
        g.tx_ba.last_activity_us = g.tsf_us;
        g.tx_stats.ampdu_frames += (uint32_t)used;
        g.tx_stats.ampdu_submitted++;
        txq_remove(used);
        return;
    }
    int n = g.txq_count;
    for (int i = 0; i < n; i++) {
        if (g.radio->tx_frame)
            (void)g.radio->tx_frame(g.txq[i].data, g.txq[i].len);
    }
    g.tx_stats.fallback_frames += (uint32_t)n;
    txq_remove(n);
}

int awdl_init(const struct awdl_radio_ops *radio, const struct awdl_peer_ops *peers)
{
    memset(&g, 0, sizeof(g));
    g.radio = radio;
    g.peers = peers;
    memcpy(g.self, k_default_self, AWDL_ETH_ALEN);
    snprintf(g.service_id, sizeof(g.service_id), "%s", k_default_service_id);
    g.chan = AWDL_CHAN_6;
    g.inited = true;
    ensure_master();
    return 0;
}

int awdl_set_service_id(const char *service_id)
{
    if (!service_id || !*service_id)
        return -1;
    snprintf(g.service_id, sizeof(g.service_id), "%s", service_id);
    return 0;
}

int awdl_set_local_addr(const uint8_t addr[AWDL_ETH_ALEN])
{
    if (!addr)
        return -1;
    memcpy(g.self, addr, AWDL_ETH_ALEN);
    if (g.have_master && memcmp(g.master, k_default_self, AWDL_ETH_ALEN) == 0)
        memcpy(g.master, addr, AWDL_ETH_ALEN);
    return 0;
}

int awdl_set_peer_ops(const struct awdl_peer_ops *peers)
{
    g.peers = peers;
    return 0;
}

int awdl_start(void)
{
    if (!g.inited)
        return -1;
    if (g.radio) {
        if (g.radio->set_monitor && g.radio->set_monitor(true) != 0)
            return -1;
        if (g.radio->set_filter)
            (void)g.radio->set_filter(k_bssid);
        if (g.radio->set_channel)
            (void)g.radio->set_channel(AWDL_CHAN_6);
    }
    g.running = true;
    g.last_mif_ms = 0;
    ensure_master();
    return 0;
}

int awdl_stop(void)
{
    if (g.running && g.radio && g.radio->set_monitor)
        (void)g.radio->set_monitor(false);
    g.running = false;
    return 0;
}

int awdl_poll(void)
{
    if (!g.running)
        return -1;
    uint64_t tsf = 0;
    if (g.radio && g.radio->get_tsf && g.radio->get_tsf(&tsf) == 0)
        g.tsf_us = tsf;
    else
        g.tsf_us += 1000;
    g.now_ms = (uint32_t)(g.tsf_us / 1000u);
    ensure_master();
    update_channel();
    if (g.tx_have_peer) {
        awdl_ba_tx_tick(&g.tx_ba, g.tsf_us);
        if (awdl_ba_tx_addba_due(&g.tx_ba, g.tsf_us) &&
            g.radio && g.radio->tx_frame) {
            uint8_t req[AWDL_BA_FRAME_LEN];
            size_t n = awdl_ba_tx_build_request(&g.tx_ba, req, sizeof(req),
                                                g.tsf_us);
            if (n) {
                (void)g.radio->tx_frame(req, (uint32_t)n);
                g.tx_stats.addba_requests++;
            }
        }
        if (g.tx_ba.delba_pending) {
            uint8_t delba[AWDL_BA_DELBA_LEN];
            size_t n = awdl_ba_tx_build_delba(&g.tx_ba, delba, sizeof(delba));
            if (n && g.radio && g.radio->tx_frame) {
                int rc = g.radio->tx_frame(delba, (uint32_t)n);
                (void)awdl_ba_tx_confirm_delba(&g.tx_ba, rc == 0);
            }
        }
        awdl_tx_flush();
    }
    if (g.now_ms - g.last_mif_ms >= AWDL_MIF_INTERVAL_MS) {
        send_mif();
        g.last_mif_ms = g.now_ms;
    }
    expire_peers();
    return 0;
}

int awdl_on_rx_frame(const void *frame, uint32_t len, int8_t rssi)
{
    if (!g.inited || !frame)
        return -1;
    const uint8_t *f = frame;
    if (is_ba_frame(f, len))
        return handle_ba_frame(f, len);
    struct awdl_frame_info info;
    if (!awdl_frame_parse(frame, len, &info))
        return -1;
    if (memcmp(info.src, g.self, AWDL_ETH_ALEN) == 0)
        return 0;

    if (info.is_data) {
        if (info.is_qos)
            rx_qos_input(f, len, info.seq, rssi);
        else if (g.peers && g.peers->on_frame)
            g.peers->on_frame(frame, len, rssi);
        return 0;
    }

    struct awdl_peer_slot *slot = peer_upsert(info.src, rssi);
    slot->peer.election_metric = (uint16_t)(info.metric > 0xffff ? 0xffff : info.metric);
    slot->peer.election_counter = (uint16_t)(info.counter > 0xffff ? 0xffff : info.counter);
    if (info.has_service)
        slot->saw_airdrop = true;

    if (info.has_chanseq) {
        memcpy(g.peer_chan_seq, info.chan_seq, sizeof(g.peer_chan_seq));
        g.have_peer_chan = true;
        g.peer_chan = peer_channel_from_seq(info.chan_seq);
    }
    if (info.has_master &&
        better_master(info.master, info.metric, info.counter)) {
        set_master(info.master, info.metric, info.counter);
        if (info.has_chanseq) {
            memcpy(g.chan_seq, info.chan_seq, sizeof(g.chan_seq));
            g.ch6_mask = info.ch6_mask;
        }
    } else if (info.has_master && info.has_chanseq &&
               memcmp(info.master, g.master, AWDL_ETH_ALEN) == 0) {
        memcpy(g.chan_seq, info.chan_seq, sizeof(g.chan_seq));
        g.ch6_mask = info.ch6_mask;
    }

    if (g.peers && g.peers->on_frame)
        g.peers->on_frame(frame, len, rssi);
    return 0;
}

int awdl_get_peers(struct awdl_peer *out, int max)
{
    if (!out || max <= 0)
        return 0;
    int n = 0;
    for (int i = 0; i < AWDL_MAX_PEERS && n < max; i++)
        if (g.slot[i].used)
            out[n++] = g.slot[i].peer;
    return n;
}

int awdl_get_master(uint8_t out[AWDL_ETH_ALEN])
{
    if (!out || !g.have_master)
        return -1;
    memcpy(out, g.master, AWDL_ETH_ALEN);
    return 0;
}

bool awdl_is_synced(void)
{
    return g.have_master;
}

awdl_channel_t awdl_current_channel(void)
{
    return g.chan;
}

uint16_t awdl_current_channel_mask(void)
{
    return g.ch6_mask;
}

uint64_t awdl_tsf_us(void)
{
    return g.tsf_us;
}

int awdl_send_data(const uint8_t dst[6], const void *payload, uint32_t len)
{
    if (!g.inited || !dst || (!payload && len) ||
        len > AWDL_TX_FRAME_MAX - 40)
        return -1;
    uint8_t plain[AWDL_TX_FRAME_MAX];
    size_t n = awdl_frame_build_data(plain, sizeof(plain), g.self, dst,
                                     k_bssid, payload, len);
    if (!n)
        return -1;
    if (!g.tx_have_peer || memcmp(g.tx_peer, dst, AWDL_ETH_ALEN) != 0) {
        memcpy(g.tx_peer, dst, AWDL_ETH_ALEN);
        g.tx_have_peer = true;
        awdl_ba_tx_init(&g.tx_ba, g.self, dst, k_bssid);
        g.txq_count = 0;
        g.bulk_frames = 0;
        g.bulk_window_ms = 0;
    }
    if (g.txq_count >= AWDL_TXQ_MAX)
        return -1;
    g.txq[g.txq_count].len = (uint16_t)n;
    memcpy(g.txq[g.txq_count].data, plain, n);
    g.txq_count++;
    g.tx_stats.data_frames++;

    uint32_t now_ms = (uint32_t)(g.tsf_us / 1000u);
    if (!g.bulk_window_ms ||
        now_ms - g.bulk_window_ms > AWDL_BULK_WINDOW_MS) {
        g.bulk_window_ms = now_ms;
        g.bulk_frames = 0;
    }
    g.bulk_frames++;
    if (g.tx_ba.state == AWDL_BA_IDLE &&
        (g.bulk_frames >= AWDL_BULK_FRAMES || g.txq_count >= 4))
        awdl_ba_tx_start(&g.tx_ba, g.tsf_us);
    if (g.tx_ba.state != AWDL_BA_ACTIVE || g.txq_count >= AWDL_AMP_MAX)
        awdl_tx_flush();
    return 0;
}

int awdl_on_rx_ampdu(const void *ampdu, uint32_t len, int8_t rssi)
{
    if (!g.inited || !ampdu || !len)
        return -1;
    struct awdl_mpdu mp[AWDL_AMP_MAX];
    int n = awdl_ampdu_unpack(ampdu, len, mp, AWDL_AMP_MAX);
    if (n < 0)
        return -1;
    g.tx_stats.rx_ampdu++;
    for (int i = 0; i < n; i++)
        (void)awdl_on_rx_frame(mp[i].data, mp[i].len, rssi);
    return n;
}

void awdl_get_tx_stats(struct awdl_tx_stats *out)
{
    if (out)
        *out = g.tx_stats;
}
