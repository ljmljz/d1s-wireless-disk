/*
 * Single-channel AWDL peer timing and FCM36-compatible MIF scheduling.
 * Wire/timing logic adapted from FCM36/RW610 wireless_disk (MIT, Copyright
 * (c) 2026 MIRO) and its awdl_window/awdl_frame references.
 */
#include "awdl_sched.h"

#include <stdio.h>
#include <string.h>

#define SCHED_STALE_US 2000000u
#define SCHED_AW_US (16 * 1024)
#define SCHED_AWC_US (64 * SCHED_AW_US)
#define SCHED_MIF_MAX 512

#define HAS_SYNC 1
#define HAS_CHANNELS 2
#define HAS_VERSION 4
#define HAS_ELECTION 8

enum {
    TLV_SYNC = 4,
    TLV_ELECTION = 5,
    TLV_HT = 7,
    TLV_ARPA = 16,
    TLV_CHAN_SEQ = 18,
    TLV_VERSION = 21,
    TLV_ELECTION_V2 = 24,
};

static const uint8_t k_network[6] = {0, 0x25, 0, 0xff, 0x94, 0x73};
static const uint8_t k_vendor[6] = {127, 0, 0x17, 0xf2, 8, 0x10};
static const uint8_t k_apple_vendor[4] = {0x7f, 0x00, 0x17, 0xf2};
static const uint8_t k_bssid[6] = {0, 0x25, 0, 0xff, 0x94, 0x73};
#define AIRDROP_FLAGS_TXT "flags=1019"
#define AIRDROP_FLAGS_TXT_LEN (sizeof(AIRDROP_FLAGS_TXT) - 1u)

struct sched_state {
    uint8_t local[6];
    uint8_t channel;
    uint8_t width;
    uint8_t depth;
    char instance[13];
    struct awdl_sched_peer peers[AWDL_SCHED_PEERS];
    uint16_t seq;
    bool have_preferred;
    uint8_t preferred[6];
    uint32_t last_slot;
    uint32_t last_mif_us;
    uint32_t mif_count;
    uint32_t last_peer_mif;
    bool have_last_mif;
    bool force_master;
    bool mif_fast;
};

static struct sched_state g;

static uint16_t get16(const uint8_t *v)
{
    return (uint16_t)(v[0] | ((uint16_t)v[1] << 8));
}

static uint32_t get32(const uint8_t *v)
{
    return (uint32_t)get16(v) | ((uint32_t)get16(v + 2) << 16);
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static bool unicast(const uint8_t p[6])
{
    return !(p[0] & 1) && (p[0] | p[1] | p[2] | p[3] | p[4] | p[5]);
}

static bool peer_complete(const struct awdl_sched_peer *p)
{
    return (p->parts & 7u) == 7u && unicast(p->root);
}

static bool peer_current(const struct awdl_sched_peer *p, uint32_t now)
{
    int32_t sync_age = (int32_t)(now - p->seen);
    int32_t seq_age = (int32_t)(now - p->sequence_seen);
    return peer_complete(p) && sync_age >= -200000 &&
           sync_age < (int32_t)SCHED_STALE_US &&
           seq_age >= -200000 && seq_age < (int32_t)SCHED_STALE_US;
}

static int parse_channels(uint8_t out[AWDL_SCHED_SLOTS], const uint8_t *p,
                          size_t n)
{
    if (n < 6 || p[0] != 15 || p[2] != 0 || p[3] != 3 || get16(p + 4) != 65535)
        return 0;
    unsigned mode = p[1];
    unsigned width = mode == 0 ? 1 : 2;
    if ((mode != 0 && mode != 1 && mode != 3) || n < 6 + 16 * width)
        return 0;
    for (unsigned i = 0; i < AWDL_SCHED_SLOTS; i++) {
        const uint8_t *v = p + 6 + width * i;
        unsigned ch = v[mode == 1];
        if (ch == 255) {
            if (width == 2 && (v[0] != 255 || v[1] != 255))
                return 0;
            ch = 0;
        }
        if (ch > 233)
            return 0;
        if (mode == 3 && ch &&
            ((ch <= 14 && (v[1] < 81 || v[1] > 84)) ||
             (ch > 14 && (v[1] < 115 || v[1] > 137))))
            return 0;
        out[i] = (uint8_t)ch;
    }
    return 1;
}

static int decode_parts(const uint8_t *f, size_t n, struct awdl_sched_peer *peer)
{
    if (!f || !peer || n < 40 || f[0] != 0xd0 || (f[1] & 0xc7u) ||
        (f[22] & 15u) || !unicast(f + 10) || memcmp(f + 16, k_network, 6) ||
        memcmp(f + 24, k_vendor, 6) || (f[30] != 0 && f[30] != 3))
        return 0;
    struct awdl_sched_peer temp;
    memset(&temp, 0, sizeof(temp));
    memcpy(temp.mac, f + 10, 6);
    temp.subtype = f[30];
    temp.phy_tx = get32(f + 32);
    temp.target_tx = get32(f + 36);
    unsigned have_sync = 0, have_channels = 0, have_v2 = 0, have_sequence = 0;
    size_t pos = 40;
    while (n - pos >= 3) {
        unsigned type = f[pos];
        unsigned size = get16(f + pos + 1);
        pos += 3;
        if (size > n - pos)
            return 0;
        const uint8_t *v = f + pos;
        if (type == TLV_SYNC) {
            if (have_sync++ || size < 31)
                return 0;
            temp.down = get16(v + 1);
            temp.period = get16(v + 5);
            temp.aw = get16(v + 29);
            if (temp.period < 8 || temp.period > 64 ||
                temp.down > 4u * temp.period)
                return 0;
            temp.source_channel = v[3];
            if (!unicast(v + 21))
                return 0;
            if (!have_v2)
                memcpy(temp.root, v + 21, 6);
            if (!have_sequence && size > 33) {
                have_channels =
                    parse_channels(temp.channels, v + 33, size - 33) ||
                    parse_channels(temp.channels, v + 32, size - 32);
            }
        } else if (type == TLV_CHAN_SEQ) {
            if (have_sequence++ ||
                !parse_channels(temp.channels, v, size))
                return 0;
            have_channels = 1;
        } else if (type == TLV_VERSION) {
            if (size != 2 || temp.revision || !v[0])
                return 0;
            temp.revision = v[0];
        } else if (type == 12 && size >= 5) {
            if (v[2] >= 'A' && v[2] <= 'Z' && v[3] >= 'A' && v[3] <= 'Z' &&
                !(v[2] == 'X' && v[3] == '0')) {
                temp.country[0] = v[2];
                temp.country[1] = v[3];
            }
        } else if (type == TLV_ELECTION_V2) {
            if (have_v2++ || size < 40 || get32(v + 16) > 15 ||
                !unicast(v) || !unicast(v + 6))
                return 0;
            memcpy(temp.root, v, 6);
            memcpy(temp.sync, v + 6, 6);
            temp.counter = get32(v + 12);
            temp.depth = (uint8_t)get32(v + 16);
            temp.metric = get32(v + 20);
        }
        pos += size;
    }
    while (pos < n)
        if (f[pos++])
            return 0;
    if (!have_sync && !have_channels)
        return 0;
    temp.parts = (uint8_t)((have_sync ? HAS_SYNC : 0) |
                           (have_channels ? HAS_CHANNELS : 0) |
                           (temp.revision ? HAS_VERSION : 0) |
                           (have_v2 ? HAS_ELECTION : 0));
    *peer = temp;
    return 1;
}

static void copy_peer(struct awdl_sched_peer *dst,
                      const struct awdl_sched_peer *src)
{
    *dst = *src;
}

int awdl_sched_init(const uint8_t local_mac[6], const char *instance,
                    uint8_t channel)
{
    if (!local_mac || !instance || strlen(instance) < 12)
        return -1;
    if (channel != 6 && channel != 44 && channel != 149)
        return -1;
    memset(&g, 0, sizeof(g));
    memcpy(g.local, local_mac, 6);
    memcpy(g.instance, instance, 12);
    g.instance[12] = 0;
    g.channel = channel;
    g.width = channel > 14 ? 20 : 20;
    g.depth = 1;
    g.last_slot = UINT32_MAX;
    return 0;
}

int awdl_sched_learn(const uint8_t *frame, size_t len, uint32_t now_us)
{
    struct awdl_sched_peer fresh;
    if (!decode_parts(frame, len, &fresh) ||
        memcmp(g.local, fresh.mac, 6) == 0)
        return 0;
    {
        static int dbg_delay_n;
        if (dbg_delay_n < 4 && (fresh.parts & HAS_SYNC)) {
            uint32_t d = fresh.phy_tx - fresh.target_tx;
            fprintf(stderr, "[sched] mif phy=%u tgt=%u delay=%u seen=%u "
                    "aw=%u down=%u period=%u\n",
                    fresh.phy_tx, fresh.target_tx, d, now_us,
                    fresh.aw, fresh.down, fresh.period);
            dbg_delay_n++;
        }
    }
    struct awdl_sched_peer *target = NULL;
    bool same = false;
    for (unsigned i = 0; i < AWDL_SCHED_PEERS; i++) {
        struct awdl_sched_peer *p = &g.peers[i];
        if (p->parts && memcmp(p->mac, fresh.mac, 6) == 0) {
            same = now_us - p->updated < SCHED_STALE_US;
            target = p;
            break;
        }
    }
    unsigned received = fresh.parts;
    if (!target) {
        for (unsigned i = 0; i < AWDL_SCHED_PEERS; i++) {
            if (!g.peers[i].parts) {
                target = &g.peers[i];
                break;
            }
        }
    }
    if (!target) {
        target = &g.peers[0];
        for (unsigned i = 1; i < AWDL_SCHED_PEERS; i++) {
            if (now_us - g.peers[i].updated > now_us - target->updated)
                target = &g.peers[i];
        }
    }
    if (same) {
        if (!(fresh.parts & HAS_CHANNELS) && (target->parts & HAS_CHANNELS) &&
            now_us - target->sequence_seen < SCHED_STALE_US) {
            memcpy(fresh.channels, target->channels, AWDL_SCHED_SLOTS);
            fresh.parts |= HAS_CHANNELS;
            fresh.sequence_seen = target->sequence_seen;
        }
        if (!(fresh.parts & HAS_SYNC) && (target->parts & HAS_SYNC) &&
            now_us - target->seen < SCHED_STALE_US) {
            fresh.parts |= HAS_SYNC;
            fresh.seen = target->seen;
            fresh.aw = target->aw;
            fresh.period = target->period;
            fresh.down = target->down;
            fresh.source_channel = target->source_channel;
            if (!(fresh.parts & HAS_ELECTION))
                memcpy(fresh.root, target->root, 6);
        }
        if (!fresh.revision)
            fresh.revision = target->revision;
        if (!fresh.country[0])
            memcpy(fresh.country, target->country, 2);
        if (!(fresh.parts & HAS_ELECTION) && (target->parts & HAS_ELECTION) &&
            memcmp(fresh.root, target->root, 6) == 0) {
            memcpy(fresh.sync, target->sync, 6);
            fresh.counter = target->counter;
            fresh.metric = target->metric;
            fresh.depth = target->depth;
            fresh.parts |= HAS_ELECTION;
        }
    }
    if (received & HAS_SYNC)
        fresh.seen = now_us;
    if (received & HAS_CHANNELS)
        fresh.sequence_seen = now_us;
    if (fresh.revision)
        fresh.parts |= HAS_VERSION;
    fresh.updated = now_us;
    copy_peer(target, &fresh);
    if (peer_complete(&fresh))
        g.last_peer_mif = now_us;
    return peer_complete(&fresh) ? 1 : 2;
}

static bool better(const struct awdl_sched_peer *p,
                   const struct awdl_sched_peer *previous)
{
    if (p->counter != previous->counter)
        return p->counter > previous->counter;
    if (p->metric != previous->metric)
        return p->metric > previous->metric;
    int cmp = memcmp(p->root, previous->root, 6);
    if (cmp)
        return cmp > 0;
    return p->depth < previous->depth;
}

static const struct awdl_sched_peer *best_peer(uint32_t now)
{
    if (g.have_preferred) {
        for (unsigned i = 0; i < AWDL_SCHED_PEERS; i++) {
            struct awdl_sched_peer *p = &g.peers[i];
            if (peer_current(p, now) &&
                memcmp(p->mac, g.preferred, 6) == 0)
                return p;
        }
    }
    const struct awdl_sched_peer *best = NULL;
    for (unsigned i = 0; i < AWDL_SCHED_PEERS; i++) {
        struct awdl_sched_peer *p = &g.peers[i];
        if (!peer_current(p, now) || p->depth >= 8 ||
            memcmp(p->root, g.local, 6) == 0 ||
            memcmp(p->sync, g.local, 6) == 0)
            continue;
        if (!best || better(p, best))
            best = p;
    }
    return best;
}

/* Phy TX happens later than the target TX timestamp by this delay; the FCM363
 * phase estimator subtracts it so slot boundaries stay aligned to the peer's
 * real on-air clock instead of our receive timestamp. */
static uint32_t peer_link_delay(const struct awdl_sched_peer *p)
{
    /* FCM363 awdl_sync_wire_phase: the peer's sync counter/deadline is
     * stamped at its target_tx; the frame actually hit the air at phy_tx
     * (later by the medium-access delay).  Our p->seen is the RX-descriptor
     * hardware timestamp taken at phy_tx (+ propagation), so delay is
     * phy_tx - target_tx.  Reject absurd values from a malformed frame. */
    uint32_t d = p->phy_tx - p->target_tx;
    if (d > 4u * 16384u)
        return 0;
    return d;
}

static bool peer_window(const struct awdl_sched_peer *p, unsigned ch,
                        uint32_t now, uint32_t start_guard_us,
                        uint32_t end_guard_us)
{
    if (!peer_current(p, now) || !p->period || !ch)
        return false;
    uint32_t duration = (uint32_t)p->period * 4096u;
    uint32_t elapsed = now - p->seen + (4u * p->period - p->down) * 1024u +
                       peer_link_delay(p);
    unsigned slot = (p->aw / 4u + elapsed / duration) & 15u;
    unsigned into = elapsed % duration;
    if (p->channels[slot] != ch)
        return false;
    if (into < start_guard_us && p->channels[(slot + 15u) & 15u] != ch)
        return false;
    if (duration - into < end_guard_us &&
        p->channels[(slot + 1u) & 15u] != ch)
        return false;
    return true;
}

static bool seq_names(const uint8_t seq[AWDL_SCHED_SLOTS], unsigned ch,
                      bool wifi_too)
{
    if (!wifi_too &&
        (seq[6] == ch || seq[7] == ch || seq[14] == ch || seq[15] == ch))
        return false;
    for (unsigned n = 0; n < AWDL_SCHED_SLOTS; n++)
        if ((n & 7) < 6 && seq[n] == ch)
            return true;
    return false;
}

static uint8_t peer_channel_from_seq(const uint8_t seq[AWDL_SCHED_SLOTS])
{
    bool names149 = seq_names(seq, 149, false);
    if (seq_names(seq, 44, !names149))
        return 44;
    return names149 ? 149 : 0;
}

static void peer_phase(const struct awdl_sched_peer *p, uint32_t *phase_out)
{
    uint32_t anchor = p->seen - (64u - p->down) * 1024u - peer_link_delay(p);
    *phase_out = anchor - (p->aw & 60u) * 16384u;
}

bool awdl_sched_window_open(uint32_t now_us)
{
    const struct awdl_sched_peer *p = best_peer(now_us);
    if (!p)
        return false;
    return peer_window(p, g.channel, now_us, 3000u, 4000u);
}

/* Combined RX-open + current-slot query for the per-frame RX statistics path:
 * one best_peer() lookup instead of three. */
bool awdl_sched_rx_window_slot(uint32_t now_us, int *slot_out)
{
    const struct awdl_sched_peer *p = best_peer(now_us);
    if (slot_out)
        *slot_out = -1;
    if (!p)
        return false;
    if (slot_out && p->period) {
        uint32_t duration = (uint32_t)p->period * 4096u;
        uint32_t elapsed = now_us - p->seen +
                           (4u * p->period - p->down) * 1024u;
        *slot_out = (int)((p->aw / 4u + elapsed / duration) & 15u);
    }
    return peer_window(p, g.channel, now_us, 3000u, 4000u);
}

bool awdl_sched_tx_window_open(uint32_t now_us)
{
    const struct awdl_sched_peer *p = best_peer(now_us);
    if (!p)
        return false;
    /* TX end guard: the Kestrel MAC silently gives up on frames still in
     * its queue when the peer leaves the channel (TCP sees unexplained
     * holes). 4 ms was far too short with a multi-URB USB pipeline; match
     * BK's strict-window guard (13.5 ms end, 2 ms lead) for the larger
     * in-flight window used here. */
    return peer_window(p, g.channel, now_us, 1500u, 15000u);
}

void awdl_sched_set_mif_fast(bool fast)
{
    g.mif_fast = fast;
}

int awdl_sched_rx_slot(uint32_t now_us)
{
    const struct awdl_sched_peer *p = best_peer(now_us);
    if (!p || !p->period)
        return -1;
    uint32_t duration = (uint32_t)p->period * 4096u;
    uint32_t elapsed = now_us - p->seen + (4u * p->period - p->down) * 1024u;
    return (int)((p->aw / 4u + elapsed / duration) & 15u);
}

int awdl_sched_peer_slots(uint32_t now_us, uint8_t ch)
{
    const struct awdl_sched_peer *p = best_peer(now_us);
    if (!p)
        return -1;
    int n = 0;
    for (int i = 0; i < AWDL_SCHED_SLOTS; i++)
        if (p->channels[i] == ch)
            n++;
    return n;
}

bool awdl_sched_has_peer(uint32_t now_us)
{
    return best_peer(now_us) != NULL;
}

const uint8_t *awdl_sched_peer_mac(uint32_t now_us)
{
    const struct awdl_sched_peer *p = best_peer(now_us);
    return p ? p->mac : NULL;
}

uint8_t awdl_sched_channel(void)
{
    return g.channel;
}

void awdl_sched_set_channel(uint8_t channel)
{
    if (channel != 6 && channel != 44 && channel != 149)
        return;
    g.channel = channel;
    g.last_slot = UINT32_MAX;
}

void awdl_sched_set_width(uint8_t width_mhz)
{
    if (width_mhz != 20 && width_mhz != 40 && width_mhz != 80)
        return;
    g.width = width_mhz;
}

void awdl_sched_set_force_master(bool force)
{
    g.force_master = force;
}

uint8_t awdl_sched_peer_channel(uint32_t now_us)
{
    const struct awdl_sched_peer *p = best_peer(now_us);
    if (!p)
        return 0;
    return peer_channel_from_seq(p->channels);
}

void awdl_sched_prefer(const uint8_t mac[6])
{
    if (!mac || (mac[0] & 1) || memcmp(mac, g.local, 6) == 0)
        return;
    memcpy(g.preferred, mac, 6);
    g.have_preferred = true;
}

int awdl_sched_snapshot(struct awdl_sched_peer *out, int max, uint32_t now_us)
{
    if (!out || max <= 0)
        return 0;
    int n = 0;
    for (unsigned i = 0; i < AWDL_SCHED_PEERS && n < max; i++) {
        if (peer_current(&g.peers[i], now_us))
            out[n++] = g.peers[i];
    }
    return n;
}

struct mif_params {
    const uint8_t *src;
    const uint8_t *master;
    const char *instance;
    uint32_t tsf_us;
    uint32_t metric;
    uint32_t master_counter;
    bool self_master;
    bool have_window;
    uint32_t rx_now_us;
    uint32_t phase_us;
    uint16_t cur_aw_seq;
    bool standard_timing;
    uint8_t channel;
    bool vht20;
    bool wide80;
    uint16_t ht_capabilities;
    char country[2];
};

static size_t build_mif(uint8_t *b, size_t cap, const struct mif_params *m)
{
    if (cap < SCHED_MIF_MAX)
        return 0;
    uint8_t channel = m->channel ? m->channel : 44;
    if (channel != 6 && channel != 44 && channel != 149)
        return 0;
    bool wide80 = m->wide80 && channel > 14;
    uint8_t opclass = channel == 6 ? 81 : wide80 ? 128 : (channel == 44 ? 115 : 124);
    size_t p = 0;
    b[p++] = 0xd0; b[p++] = 0; b[p++] = 0; b[p++] = 0;
    memset(&b[p], 0xff, 6); p += 6;
    memcpy(&b[p], m->src, 6); p += 6;
    memcpy(&b[p], k_bssid, 6); p += 6;
    b[p++] = 0; b[p++] = 0;
    memcpy(&b[p], k_apple_vendor, 4); p += 4;
    b[p++] = 0x08; b[p++] = 0x10; b[p++] = 0x03; b[p++] = 0x00;
    put32le(&b[p], m->tsf_us); p += 4;
    put32le(&b[p], m->tsf_us); p += 4;
    const size_t sync_off = p;
    b[p++] = 0x04; b[p++] = 0x49; b[p++] = 0x00;
    b[p++] = channel;
    b[p++] = 0; b[p++] = 0;
    b[p++] = channel;
    b[p++] = 0;
    b[p++] = 0x10; b[p++] = 0x00;
    b[p++] = 0x6e; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x18;
    b[p++] = 0x10; b[p++] = 0x00;
    b[p++] = 0x10; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = 0x03; b[p++] = 0x03; b[p++] = 0x03; b[p++] = 0x03;
    memcpy(&b[p], m->master, 6); p += 6;
    b[p++] = 0x04;
    b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00;
    /* Match the FCM36/RW610 MIF fields: a leaf still advertises the current
     * channel available in all 16 slots in both the TLV4 embedded sequence and
     * TLV18.  Keep our 80 MHz opclass (128) when wide80 is active. */
    b[p++] = 0x0f; b[p++] = 0x03; b[p++] = 0x00; b[p++] = 0x03;
    b[p++] = 0xff; b[p++] = 0xff;
    for (int i = 0; i < 16; i++) {
        b[p++] = channel;
        b[p++] = opclass;
    }
    b[p++] = 0x00; b[p++] = 0x00;
    uint32_t el_metric = m->metric ? m->metric : 60;
    uint32_t el_counter = m->master_counter;
    uint32_t self_metric = m->self_master ? el_metric : 60;
    b[p++] = 0x05; b[p++] = 0x15; b[p++] = 0x00;
    b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = (uint8_t)(m->self_master ? 0x00 : 0x01);
    b[p++] = 0x00;
    memcpy(&b[p], m->master, 6); p += 6;
    put32le(&b[p], el_metric); p += 4;
    put32le(&b[p], self_metric); p += 4;
    b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = 0x12; b[p++] = 0x29; b[p++] = 0x00;
    b[p++] = 0x0f; b[p++] = 0x03; b[p++] = 0x00; b[p++] = 0x03;
    b[p++] = 0xff; b[p++] = 0xff;
    for (int i = 0; i < 16; i++) {
        b[p++] = channel;
        b[p++] = opclass;
    }
    b[p++] = 0x00; b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = 0x18; b[p++] = 0x28; b[p++] = 0x00;
    memcpy(&b[p], m->master, 6); p += 6;
    memcpy(&b[p], m->master, 6); p += 6;
    put32le(&b[p], el_counter); p += 4;
    b[p++] = (uint8_t)(m->self_master ? 0x00 : 0x01);
    b[p++] = 0; b[p++] = 0; b[p++] = 0;
    put32le(&b[p], el_metric); p += 4;
    put32le(&b[p], self_metric); p += 4;
    memset(&b[p], 0, 4); p += 4;
    memset(&b[p], 0, 4); p += 4;
    put32le(&b[p], m->self_master ? el_counter : 0); p += 4;
    b[p++] = 0x06; b[p++] = 0x09; b[p++] = 0x00;
    memset(&b[p], 0, 9); p += 9;
    b[p++] = 0x02; b[p++] = 0x18; b[p++] = 0x00;
    b[p++] = 0x03; b[p++] = 0x00;
    b[p++] = 0xc0; b[p++] = 0x07;
    b[p++] = 0x0c;
    b[p++] = 0x0f; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = 0x0c; memcpy(&b[p], m->instance, 12); p += 12;
    b[p++] = 0xc0; b[p++] = 0x00;
    b[p++] = 0x02; b[p++] = 0x2b; b[p++] = 0x00;
    b[p++] = 0x10; b[p++] = 0x00;
    b[p++] = 0x0c; memcpy(&b[p], m->instance, 12); p += 12;
    b[p++] = 0xc0; b[p++] = 0x07;
    b[p++] = 0x21;
    b[p++] = 0x15; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = 0x22; b[p++] = 0x42;
    b[p++] = 0x0c; memcpy(&b[p], m->instance, 12); p += 12;
    b[p++] = 0xc0; b[p++] = 0x0c;
    b[p++] = 0x02;
    b[p++] = (uint8_t)(23 + AIRDROP_FLAGS_TXT_LEN);
    b[p++] = 0x00;
    b[p++] = 0x10; b[p++] = 0x00;
    b[p++] = 0x0c; memcpy(&b[p], m->instance, 12); p += 12;
    b[p++] = 0xc0; b[p++] = 0x07;
    b[p++] = 0x10;
    b[p++] = (uint8_t)(1 + AIRDROP_FLAGS_TXT_LEN);
    b[p++] = 0x00;
    b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = (uint8_t)AIRDROP_FLAGS_TXT_LEN;
    memcpy(&b[p], AIRDROP_FLAGS_TXT, AIRDROP_FLAGS_TXT_LEN);
    p += AIRDROP_FLAGS_TXT_LEN;
    if (wide80) {
        /* OWL/nekodrop 80 MHz form: HT caps 0x11EE (40 MHz + SGI20/40),
         * A-MPDU params 0x1B, and both MCS streams 0-7.  The old 9-byte
         * 0x016F variant made the TLV length odd and left the VHT path
         * inconsistent with what iOS expects from an Apple peer. */
        static const uint8_t ht80[] = {
            0x00, 0x00, 0xee, 0x11, 0x1b, 0xff, 0xff, 0x00
        };
        b[p++] = 0x07;
        b[p++] = (uint8_t)sizeof(ht80);
        b[p++] = 0x00;
        memcpy(&b[p], ht80, sizeof(ht80)); p += sizeof(ht80);
    } else {
        b[p++] = 0x07; b[p++] = 0x08; b[p++] = 0x00;
        b[p++] = 0x00; b[p++] = 0x00;
        uint16_t ht_caps = m->ht_capabilities ? m->ht_capabilities : 0x000c;
        ht_caps &= (uint16_t)~((1u << 1) | (1u << 6) | (1u << 12));
        b[p++] = (uint8_t)ht_caps; b[p++] = (uint8_t)(ht_caps >> 8);
        b[p++] = 0x1b;
        b[p++] = 0xff;
        b[p++] = 0x00; b[p++] = 0x00;
    }
    if (m->vht20 && channel > 14) {
        /* FCM36/RW610 places the VHT capabilities TLV after HT capabilities
         * and before ARPA, with info 0x03800020 (1 MiB A-MPDU, SGI80, no
         * RX-LDPC claim).  Keep our 2SS MCS0-9 maps for the RTL8852CU link. */
        static const uint8_t vht20[] = {
            0xbf, 12, 0x00, 0x00, 0x80, 0x03, 0xfc, 0xff,
            0, 0, 0xfc, 0xff, 0, 0
        };
        static const uint8_t vht80[] = {
            0xbf, 12, 0x20, 0x00, 0x80, 0x03, 0xfa, 0xff,
            0, 0, 0xfa, 0xff, 0, 0
        };
        const uint8_t *vht = wide80 ? vht80 : vht20;
        b[p++] = 17; b[p++] = 14; b[p++] = 0;
        memcpy(b + p, vht, 14); p += 14;
    }
    size_t hn = strlen(m->instance);
    if (hn > 20)
        hn = 20;
    uint16_t arpa_len = (uint16_t)(1 + 1 + hn + 2);
    b[p++] = 0x10;
    b[p++] = (uint8_t)(arpa_len & 0xff);
    b[p++] = (uint8_t)((arpa_len >> 8) & 0xff);
    b[p++] = 0x03;
    b[p++] = (uint8_t)hn;
    memcpy(&b[p], m->instance, hn); p += hn;
    b[p++] = 0xc0; b[p++] = 0x0c;
    b[p++] = 0x0c; b[p++] = 0x0f; b[p++] = 0x00;
    b[p++] = 0x24; b[p++] = 0x8f;
    b[p++] = m->country[0] ? m->country[0] : 'U';
    b[p++] = m->country[1] ? m->country[1] : 'S';
    b[p++] = 0x00;
    b[p++] = channel == 6 ? 1 : channel == 44 ? 2 : 4;
    b[p++] = 0;
    memcpy(&b[p], m->src, 6); p += 6;
    b[p++] = 0x00; b[p++] = 0x00;
    b[p++] = 0x15; b[p++] = 0x02; b[p++] = 0x00;
    b[p++] = 0x93;
    b[p++] = 0x01;
    if (m->have_window) {
        uint32_t rx_now = m->rx_now_us;
        int64_t position =
            (((int64_t)rx_now - (int64_t)m->phase_us) % SCHED_AWC_US +
             SCHED_AWC_US) % SCHED_AWC_US;
        int64_t rem_us = SCHED_AW_US - (position % SCHED_AW_US);
        uint16_t rem_tu = (uint16_t)(rem_us / 1024);
        if (rem_tu > 16)
            rem_tu = 16;
        put16(&b[sync_off + 18], rem_tu);
        put16(&b[sync_off + 32], m->cur_aw_seq);
        if (m->standard_timing) {
            uint16_t down = (uint16_t)(
                (4 * SCHED_AW_US - position % (4 * SCHED_AW_US) + 1024 - 1) /
                1024);
            int delta = (int)(position / SCHED_AW_US) -
                        (int)(m->cur_aw_seq & 63);
            if (delta > 32)
                delta -= 64;
            else if (delta < -32)
                delta += 64;
            uint16_t counter = (uint16_t)(m->cur_aw_seq + delta);
            uint16_t remaining = down > 48 ? (uint16_t)(down - 48) : 0;
            b[sync_off + 4] = (uint8_t)down;
            b[sync_off + 5] = (uint8_t)(down >> 8);
            b[sync_off + 18] = (uint8_t)remaining;
            b[sync_off + 19] = (uint8_t)(remaining >> 8);
            put16(&b[sync_off + 32], counter);
            put16(&b[sync_off + 34], counter);
        }
    }
    return p;
}

size_t awdl_sched_step(uint32_t now_us, uint8_t *out, size_t cap)
{
    if (!out || cap < SCHED_MIF_MAX)
        return 0;
    const struct awdl_sched_peer *picked = best_peer(now_us);
    uint32_t phase = 0;
    bool post = false;
    struct mif_params m;
    memset(&m, 0, sizeof(m));
    m.src = g.local;
    m.instance = g.instance;
    m.tsf_us = now_us;
    m.have_window = true;
    m.rx_now_us = now_us;
    m.standard_timing = true;
    m.channel = g.channel;
    m.vht20 = true;
    m.wide80 = g.width >= 80;
    m.ht_capabilities = 0x002c;
    m.country[0] = picked && picked->country[0] ? (char)picked->country[0] : 'U';
    m.country[1] = picked && picked->country[0] ? (char)picked->country[1] : 'S';

    if (picked && picked->period == 16) {
        peer_phase(picked, &phase);
        uint32_t elapsed = now_us - phase;
        unsigned slot = (elapsed >> 16) & 15u;
        uint16_t awseq = (uint16_t)((picked->aw & 0xffc0u) +
                                    (elapsed >> 14));
        uint32_t epoch = (uint32_t)((uint16_t)awseq) >> 2;
        bool open = picked->channels[slot] == g.channel &&
                    (elapsed & 65535u) < 60000u;
        post = open && epoch != g.last_slot;
        if (post)
            g.last_slot = epoch;
        if (g.force_master) {
            m.master = g.local;
            m.metric = 0xffffu;
            m.master_counter = picked->counter + 1u;
            m.self_master = true;
        } else {
            m.master = picked->root;
            m.metric = picked->metric;
            m.master_counter = picked->counter;
            m.self_master = false;
        }
        m.phase_us = phase;
        m.cur_aw_seq = awseq;
    } else if (!picked) {
        if (!g.have_last_mif || now_us - g.last_mif_us >= 256000u)
            post = true;
        m.master = g.local;
        m.metric = g.force_master ? 0xffffu : 60u;
        m.master_counter = now_us / 1048576u;
        m.self_master = true;
        m.phase_us = 0;
        m.cur_aw_seq = (uint16_t)(now_us >> 14);
    }
    /* Idle: keep MIF rate at 2/s.  Each MIF is a broadcast action frame on
     * the MGMT queue; at 10/s the Kestrel MGMT bulk-OUT endpoint runs out of
     * WD/PLE pages after ~1500 frames and every later TX fails (-116).
     * During an active transfer send a MIF at the start of every open peer
     * slot (like FCM363): Apple AWDL narrows our slots or tears down BA when
     * MIFs are sparse. */
    if (post && g.have_last_mif && now_us - g.last_mif_us < 500000u)
        post = false;
    if (!post)
        return 0;
    size_t len = build_mif(out, cap, &m);
    if (len) {
        g.last_mif_us = now_us;
        g.have_last_mif = true;
        g.mif_count++;
        g.seq++;
    }
    return len;
}
