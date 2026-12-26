#include "awdl_bridge.h"
#include "awdl_tcp_join.h"
#include "airdrop_fast_copy.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <rtthread.h>
#include <ktimer.h>

#include "lwip/opt.h"
#include "lwip/netif.h"
#include "lwip/netifapi.h"
#include "lwip/tcpip.h"
#include "lwip/pbuf.h"
#include "lwip/ip6_addr.h"
#include "lwip/etharp.h"
#include "lwip/prot/ethernet.h"
#include "netif/ethernet.h"

#define AWDL_LLC_OUI_0 0x00
#define AWDL_LLC_OUI_1 0x17
#define AWDL_LLC_OUI_2 0xf2
#define AWDL_LLC_PID_HI 0x08
#define AWDL_LLC_PID_LO 0x00
#define AWDL_DATA_HEAD 0x0403
#define AWDL_TAP_MTU 1500
#define AWDL_BRIDGE_MAX_FRAME 12800
#define AWDL_TXQ_SIZE 4096
#define AWDL_TXQ_FRAME 1600
/* Deep TX feed for Kestrel A-MPDU formation: hold/batch TCP data until
 * this many frames are queued or the oldest frame ages out, then drain a
 * whole batch into bridge_tx/send_packets. */
#define AWDL_TX_FEED_TARGET 18
#define AWDL_TX_FEED_HOLD_US 3000
#define AWDL_TX_FEED_DRAIN 32

struct tx_slot {
    uint64_t queued_us;
    uint16_t len;
    bool tcp_ack;
    bool tcp_data;
    bool tcp_rexmit;
    uint32_t ack_hash;
    uint32_t tcp_ack_num;
    struct pbuf *pbuf;   /* referenced IPv6/raw pbuf for zero-copy queue */
    uint8_t dmac[6];
    uint16_t ethertype;
    uint8_t pbuf_off;    /* 0 = IPv6 payload pbuf, 14 = raw Ethernet pbuf */
    uint8_t data[160];   /* copied small frames (ACKs/mDNS/ND) only */
};

struct awdl_bridge {
    struct netif netif;
    uint8_t self_mac[6];
    uint8_t bssid[6];
    uint8_t ipv6[16];
    uint16_t seq;
    uint16_t awdl_seq;
    rt_mutex_t lock;
    struct tx_slot txq[AWDL_TXQ_SIZE];
    int tx_head;
    int tx_count;
    void (*tx_notify)(void);
    unsigned dropped;
    uint64_t coalesced;
    uint32_t tcp_ack_wnd_count;
    uint16_t tcp_ack_wnd_min;
    uint16_t tcp_ack_wnd_max;
    uint16_t tcp_ack_wnd_last;
    bool synack_seen;
    uint8_t synack_ws;
    uint16_t synack_wnd;
    bool synack_sack;
    uint64_t sack_ack_segs;
    uint64_t sack_blocks;
    uint64_t max_wait_us;
    uint64_t tx_sent_total;
    uint64_t tx_sent_cum;
    uint64_t tx_wait_sum_us;
    uint64_t tx_wait_count;
    uint64_t tx_wait_hist[5];
    uint64_t small_wait_sum_us;
    uint64_t small_wait_max_us;
    uint64_t small_count;
    uint64_t rx_last_eth_us;
    uint64_t ackgen_sum_us;
    uint64_t ackgen_max_us;
    uint64_t ackgen_count;
    uint64_t last_ack_tx_us;
    uint64_t last_pure_ack_tx_us;
    uint32_t ack_interval_us;
    uint64_t ack_paced_skips;
    uint64_t ack2rx_sum_us;
    uint64_t ack2rx_max_us;
    uint64_t ack2rx_count;
    uint8_t last_ack_eth[160];
    uint16_t last_ack_eth_len;
    uint8_t ack_replay_count;
    uint64_t last_ack_eth_us;
    int ifindex;
    struct awdl_bridge_rx_stats rx_stats;
    uint16_t seen_seq[64];
    uint8_t seen_seq_valid[64];
    uint32_t seen_seq_pos;
    uint16_t last_seq[16];
    uint8_t last_seq_valid[16];
    unsigned seq_diag_printed;
    struct awdl_tcp_join join;
};

void awdl_bridge_reset_seq_diag(struct awdl_bridge *b)
{
    if (b)
        b->seq_diag_printed = 0;
}

static void set_err(char *err, size_t cap, const char *msg)
{
    if (err && cap)
        snprintf(err, cap, "%s", msg ? msg : "error");
}

void awdl_bridge_mac_to_linklocal(const uint8_t mac[6], uint8_t ip6[16])
{
    memset(ip6, 0, 16);
    ip6[0] = 0xfe;
    ip6[1] = 0x80;
    ip6[8] = (uint8_t)(mac[0] ^ 0x02);
    ip6[9] = mac[1];
    ip6[10] = mac[2];
    ip6[11] = 0xff;
    ip6[12] = 0xfe;
    ip6[13] = mac[3];
    ip6[14] = mac[4];
    ip6[15] = mac[5];
}

bool awdl_bridge_linklocal_to_mac(const uint8_t ip6[16], uint8_t mac[6])
{
    if (ip6[0] != 0xfe || ip6[1] != 0x80 ||
        ip6[11] != 0xff || ip6[12] != 0xfe)
        return false;
    mac[0] = (uint8_t)(ip6[8] ^ 0x02);
    mac[1] = ip6[9];
    mac[2] = ip6[10];
    mac[3] = ip6[13];
    mac[4] = ip6[14];
    mac[5] = ip6[15];
    return true;
}

static uint16_t rd16le(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}
static uint16_t rd16be(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}
static void wr16le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static void wr16be(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

size_t awdl_bridge_encode_data(const uint8_t *eth, size_t eth_len,
                               const uint8_t self_mac[6],
                               const uint8_t bssid[6], uint16_t seq,
                               uint8_t *out, size_t cap)
{
    if (!eth || !self_mac || !bssid || !out || eth_len < 14)
        return 0;
    size_t plen = eth_len - 14;
    size_t total = 24 + 8 + 8 + plen;
    if (total > cap)
        return 0;
    uint8_t *p = out;
    memset(p, 0, 24);
    p[0] = 0x08;
    p[1] = 0x00;
    memcpy(&p[4], eth, 6);
    memcpy(&p[10], self_mac, 6);
    memcpy(&p[16], bssid, 6);
    wr16le(&p[22], (uint16_t)((seq & 0x0fff) << 4));
    p += 24;
    p[0] = 0xaa; p[1] = 0xaa; p[2] = 0x03;
    p[3] = AWDL_LLC_OUI_0; p[4] = AWDL_LLC_OUI_1; p[5] = AWDL_LLC_OUI_2;
    p[6] = AWDL_LLC_PID_HI; p[7] = AWDL_LLC_PID_LO;
    p += 8;
    wr16le(&p[0], AWDL_DATA_HEAD);
    wr16le(&p[2], seq);
    wr16le(&p[4], 0);
    memcpy(&p[6], &eth[12], 2);
    p += 8;
    memcpy(p, &eth[14], plen);
    return total;
}

static size_t awdl_bridge_encode_pbuf(const uint8_t dmac[6],
                                      uint16_t ethertype, struct pbuf *pb,
                                      uint8_t pbuf_off, size_t eth_len,
                                      const uint8_t self_mac[6],
                                      const uint8_t bssid[6], uint16_t seq,
                                      uint8_t *out, size_t cap)
{
    if (!dmac || !pb || !self_mac || !bssid || !out || eth_len < 14)
        return 0;
    size_t plen = eth_len - 14;
    size_t total = 24 + 8 + 8 + plen;
    if (total > cap)
        return 0;
    uint8_t *p = out;
    memset(p, 0, 24);
    p[0] = 0x08;
    p[1] = 0x00;
    memcpy(&p[4], dmac, 6);
    memcpy(&p[10], self_mac, 6);
    memcpy(&p[16], bssid, 6);
    wr16le(&p[22], (uint16_t)((seq & 0x0fff) << 4));
    p += 24;
    p[0] = 0xaa; p[1] = 0xaa; p[2] = 0x03;
    p[3] = AWDL_LLC_OUI_0; p[4] = AWDL_LLC_OUI_1; p[5] = AWDL_LLC_OUI_2;
    p[6] = AWDL_LLC_PID_HI; p[7] = AWDL_LLC_PID_LO;
    p += 8;
    wr16le(&p[0], AWDL_DATA_HEAD);
    wr16le(&p[2], seq);
    wr16le(&p[4], 0);
    p[6] = (uint8_t)(ethertype >> 8);
    p[7] = (uint8_t)(ethertype & 0xff);
    p += 8;
    if (pbuf_copy_partial(pb, p, (u16_t)plen, pbuf_off) != (u16_t)plen)
        return 0;
    return total;
}

static void unwrap_awdl_llc(const uint8_t **pp, size_t *lenp)
{
    const uint8_t *p = *pp;
    size_t len = *lenp;
    if (len >= 16 && p[0] == 0xaa && p[1] == 0xaa && p[2] == 0x03 &&
        p[3] == 0x00 && p[4] == 0x00 && p[5] == 0x00) {
        uint16_t inner = (uint16_t)((p[6] << 8) | p[7]);
        if (inner >= 16 && inner < 0x0600 && (size_t)8 + inner <= len) {
            size_t skip = 0;
            if (p[8] == 0xaa && p[9] == 0xaa && p[10] == 0x03)
                skip = 8;
            else if (inner >= 30 && p[22] == 0xaa && p[23] == 0xaa &&
                     p[24] == 0x03)
                skip = 22;
            if (skip) {
                size_t keep = (size_t)inner - (skip - 8);
                size_t avail = len - skip;
                if (avail > keep)
                    avail = keep;
                p += skip;
                len = avail;
            }
        }
    }
    *pp = p;
    *lenp = len;
}

/* Parse the Ethernet header and return a pointer to the IPv6/IPv4 body in
 * place, avoiding a full payload copy before the TCP join buffer. */
static int parse_awdl_payload_parts(const uint8_t *payload, size_t len,
                                    const uint8_t dst[6], const uint8_t src[6],
                                    uint8_t hdr[14], const uint8_t **body,
                                    size_t *body_len)
{
    if (!payload || len < 16 || !hdr || !body || !body_len)
        return 0;
    unwrap_awdl_llc(&payload, &len);
    if (len < 16)
        return -1;
    if (payload[0] != 0xaa || payload[1] != 0xaa || payload[2] != 0x03 ||
        payload[3] != AWDL_LLC_OUI_0 || payload[4] != AWDL_LLC_OUI_1 ||
        payload[5] != AWDL_LLC_OUI_2 || payload[6] != AWDL_LLC_PID_HI ||
        payload[7] != AWDL_LLC_PID_LO)
        return -1;
    uint16_t ethertype = rd16be(&payload[8 + 6]);
    size_t plen = len - 16;
    memcpy(hdr, dst, 6);
    memcpy(hdr + 6, src, 6);
    wr16be(hdr + 12, ethertype);
    *body = payload + 16;
    *body_len = plen;
    return (int)(14 + plen);
}

static int decode_awdl_payload(const uint8_t *payload, size_t len,
                               const uint8_t dst[6], const uint8_t src[6],
                               uint8_t *eth, size_t eth_cap)
{
    if (!payload || len < 16 || !eth || eth_cap < 14)
        return 0;
    uint8_t hdr[14];
    const uint8_t *body = NULL;
    size_t body_len = 0;
    int n = parse_awdl_payload_parts(payload, len, dst, src, hdr, &body,
                                     &body_len);
    if (n <= 0)
        return n;
    if ((size_t)n > eth_cap)
        return -1;
    memcpy(eth, hdr, 14);
    memcpy(eth + 14, body, body_len);
    return n;
}

int awdl_bridge_decode_data(const uint8_t *frame, uint32_t len,
                            uint8_t *eth, size_t eth_cap)
{
    if (!frame || len < 24 + 16 || !eth)
        return -1;
    if ((frame[0] & 0x0c) != 0x08)
        return -1;
    size_t hdr = 24;
    if (frame[0] & 0x80) {
        hdr += 2;
        if (frame[1] & 0x80)
            hdr += 4;
    }
    if (len < hdr + 16)
        return -1;
    return decode_awdl_payload(frame + hdr, len - hdr, &frame[4], &frame[10],
                               eth, eth_cap);
}

static uint32_t rd32be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* Pure TCP ACK (no payload, ACK flag only) on IPv6. A newer cumulative ACK
 * for the same flow supersedes an older queued one, so coalesce them even
 * when the queue has room: this cuts the half-duplex TX ACK rate (and thus
 * collisions with incoming A-MPDUs) while preserving duplicate ACKs. */
static bool awdl_is_pure_tcp_ack(const uint8_t *eth, uint16_t len,
                                 uint32_t *hash, uint32_t *ack_num)
{
    if (!eth || len < 14 + 40 + 20 || len > 160)
        return false;
    if (eth[12] != 0x86 || eth[13] != 0xdd)
        return false;
    const uint8_t *ip6 = eth + 14;
    if ((ip6[0] >> 4) != 6 || ip6[6] != 6)
        return false;
    uint32_t plen = ((uint32_t)ip6[4] << 8) | ip6[5];
    if (plen + 40u != (uint32_t)len - 14u)
        return false;
    const uint8_t *tcp = ip6 + 40;
    uint32_t doff = (uint32_t)(tcp[12] >> 4) * 4u;
    if (doff < 20 || doff != plen)
        return false;
    if ((tcp[13] & 0x3fu) != 0x10u)
        return false;
    uint32_t h = 2166136261u;
    for (int i = 8; i < 40; i++) {
        h ^= ip6[i];
        h *= 16777619u;
    }
    for (int i = 0; i < 4; i++) {
        h ^= tcp[i];
        h *= 16777619u;
    }
    if (hash)
        *hash = h;
    if (ack_num)
        *ack_num = rd32be(tcp + 8);
    return true;
}

struct awdl_tcp_info {
    uint8_t flags;
    uint16_t wnd;
    uint8_t ws;
    bool has_ws;
    bool sack_perm;
    uint8_t sack_blocks;
};

static bool awdl_tcp_info_parse(const uint8_t *eth, uint16_t len,
                                struct awdl_tcp_info *ti)
{
    if (!eth || !ti || len < 14 + 40 + 20 || len > 160)
        return false;
    if (eth[12] != 0x86 || eth[13] != 0xdd)
        return false;
    const uint8_t *ip6 = eth + 14;
    if ((ip6[0] >> 4) != 6 || ip6[6] != 6)
        return false;
    uint32_t plen = ((uint32_t)ip6[4] << 8) | ip6[5];
    if (plen + 40u != (uint32_t)len - 14u)
        return false;
    const uint8_t *tcp = ip6 + 40;
    uint32_t doff = (uint32_t)(tcp[12] >> 4) * 4u;
    if (doff < 20 || doff > plen)
        return false;
    memset(ti, 0, sizeof(*ti));
    ti->flags = tcp[13];
    ti->wnd = rd16be(tcp + 14);
    for (uint32_t i = 20; i < doff; ) {
        uint8_t kind = tcp[i];
        if (kind == 0)
            break;
        if (kind == 1) {
            i++;
            continue;
        }
        if (i + 1 >= doff)
            break;
        uint8_t olen = tcp[i + 1];
        if (olen < 2 || i + olen > doff)
            break;
        if (kind == 3 && olen == 3) {
            ti->ws = tcp[i + 2];
            ti->has_ws = true;
        } else if (kind == 4 && olen == 2) {
            ti->sack_perm = true;
        } else if (kind == 5 && olen >= 10 && ((olen - 2) % 8) == 0) {
            ti->sack_blocks = (uint8_t)((olen - 2) / 8);
        }
        i += olen;
    }
    return true;
}

static bool awdl_is_tcp_data_prefix(const uint8_t *h, uint32_t hlen,
                                   uint32_t total)
{
    if (!h || hlen < 14u + 40u + 20u)
        return false;
    if (h[12] != 0x86 || h[13] != 0xdd)
        return false;
    const uint8_t *ip6 = h + 14;
    if ((ip6[0] >> 4) != 6 || ip6[6] != 6)
        return false;
    uint32_t plen = ((uint32_t)ip6[4] << 8) | ip6[5];
    if (plen + 40u + 14u != total)
        return false;
    const uint8_t *tcp = ip6 + 40;
    uint32_t doff = (uint32_t)(tcp[12] >> 4) * 4u;
    if (doff < 20u || doff > plen)
        return false;
    return plen > doff;
}

uint64_t g_tx_tcp_data_frames, g_tx_tcp_rexmit_frames;
uint64_t g_tx_tcp_ck_ok, g_tx_tcp_ck_bad;
uint32_t g_tx_tcp_ck_lastbad_seq;
uint64_t g_tx_seq_gap_events, g_tx_seq_gap_bytes, g_tx_seq_dup_events;
uint32_t g_tcp_emit_next;
uint8_t g_tcp_emit_valid;
int g_awdl_tx_rexmit_flag;
static uint32_t g_tcp_tx_max_end;
/* Pace host submissions into the Kestrel USB/MAC pipeline so a fast TLS
 * producer cannot queue more than the 15 ms window-end guard can drain. */
#define AWDL_TX_PACE_BPS   (200u * 1000u * 1000u)
#define AWDL_TX_PACE_BURST (1024u * 1024u)
/* Bound the host bridge queue for TCP data. When full, return ERR_MEM so
 * lwIP keeps the segment in its unsent queue and retries on the next ACK,
 * preventing a fast TLS producer from overrunning Kestrel's USB/MAC queue. */
#define AWDL_TX_DATA_SOFT_MAX 30
static uint64_t g_tcp_tx_last_us;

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

static bool awdl_tcp_seq_prefix(const uint8_t *h, uint32_t hlen,
                                uint32_t total, uint32_t *seq, uint32_t *dlen)
{
    if (!h || hlen < 14u + 40u + 20u || total < 14u + 40u + 20u)
        return false;
    if (h[12] != 0x86 || h[13] != 0xdd)
        return false;
    const uint8_t *ip6 = h + 14;
    if ((ip6[0] >> 4) != 6 || ip6[6] != 6)
        return false;
    uint32_t plen = ((uint32_t)ip6[4] << 8) | ip6[5];
    if (plen + 40u + 14u != total)
        return false;
    const uint8_t *tcp = ip6 + 40;
    uint32_t doff = (uint32_t)(tcp[12] >> 4) * 4u;
    if (doff < 20u || doff > plen)
        return false;
    *seq = ((uint32_t)tcp[4] << 24) | ((uint32_t)tcp[5] << 16) |
           ((uint32_t)tcp[6] << 8) | tcp[7];
    *dlen = plen - doff;
    return true;
}

static err_t awdl_tx_submit(struct awdl_bridge *b, const uint8_t *prefix,
                            uint16_t total, struct pbuf *p,
                            const uint8_t dmac[6], uint16_t ethertype,
                            uint8_t pbuf_off, bool small_copy, bool have_tcp,
                            const struct awdl_tcp_info *ti, bool tcp_ack,
                            uint32_t ack_hash, uint32_t ack_num,
                            bool tcp_data, bool tcp_rexmit)
{
    if (b->lock)
        rt_mutex_take(b->lock, RT_WAITING_FOREVER);
    uint64_t now_us = (uint64_t)ktime_get() / 1000;
    if (have_tcp) {
        if ((ti->flags & 0x02) != 0) {
            b->synack_seen = true;
            b->synack_ws = ti->has_ws ? ti->ws : 0xff;
            b->synack_wnd = ti->wnd;
            b->synack_sack = ti->sack_perm;
        }
        if (tcp_ack) {
            if (!b->tcp_ack_wnd_count || ti->wnd < b->tcp_ack_wnd_min)
                b->tcp_ack_wnd_min = ti->wnd;
            if (ti->wnd > b->tcp_ack_wnd_max)
                b->tcp_ack_wnd_max = ti->wnd;
            b->tcp_ack_wnd_last = ti->wnd;
            b->tcp_ack_wnd_count++;
            if (ti->sack_blocks) {
                b->sack_ack_segs++;
                b->sack_blocks += ti->sack_blocks;
            }
        }
    }
    if (small_copy) {
        uint64_t last = __atomic_load_n(&b->rx_last_eth_us, __ATOMIC_RELAXED);
        uint64_t d = now_us >= last ? now_us - last : 0;
        b->ackgen_sum_us += d;
        b->ackgen_count++;
        if (d > b->ackgen_max_us)
            b->ackgen_max_us = d;
    }
    /* Fold a newer cumulative ACK for the same flow onto an already queued
     * pure ACK.  Only merge strictly advancing ACK numbers so duplicate ACKs
     * (needed for fast retransmit) stay distinct. */
    if (tcp_ack && b->tx_count > 0) {
        for (int i = 0; i < b->tx_count; i++) {
            int idx = (b->tx_head + i) % AWDL_TXQ_SIZE;
            if (b->txq[idx].tcp_ack && b->txq[idx].ack_hash == ack_hash &&
                (int32_t)(ack_num - b->txq[idx].tcp_ack_num) > 0) {
                b->txq[idx].len = total;
                memcpy(b->txq[idx].data, prefix, total);
                b->txq[idx].tcp_ack_num = ack_num;
                b->coalesced++;
                if (b->lock)
                    rt_mutex_release(b->lock);
                if (b->tx_notify)
                    b->tx_notify();
                return ERR_OK;
            }
        }
    }
    int idx;
    if (b->tx_count >= AWDL_TXQ_SIZE) {
        idx = -1;
        if (tcp_ack) {
            for (int i = 0; i < b->tx_count; i++) {
                int cand = (b->tx_head + i) % AWDL_TXQ_SIZE;
                if (b->txq[cand].tcp_ack) {
                    idx = cand;
                    break;
                }
            }
        }
        if (idx < 0) {
            b->dropped++;
            if (b->lock)
                rt_mutex_release(b->lock);
            return ERR_MEM;
        }
        b->coalesced++;
    } else {
        idx = (b->tx_head + b->tx_count) % AWDL_TXQ_SIZE;
        b->tx_count++;
    }
    b->txq[idx].len = total;
    b->txq[idx].queued_us = now_us;
    b->txq[idx].tcp_ack = tcp_ack;
    b->txq[idx].tcp_data = tcp_data;
    b->txq[idx].tcp_rexmit = tcp_rexmit;
    b->txq[idx].ack_hash = ack_hash;
    b->txq[idx].tcp_ack_num = tcp_ack ? ack_num : 0;
    b->txq[idx].ethertype = ethertype;
    b->txq[idx].pbuf_off = pbuf_off;
    if (small_copy) {
        b->txq[idx].pbuf = NULL;
        memcpy(b->txq[idx].data, prefix, total);
    } else {
        memcpy(b->txq[idx].dmac, dmac, 6);
        pbuf_ref(p);
        b->txq[idx].pbuf = p;
    }
    if (b->lock)
        rt_mutex_release(b->lock);
    /* Batch TCP data: hold the wakeup until ~9 MPDUs are queued so the main
     * loop feeds one 9-MPDU USB burst instead of waking after 1-2 frames.
     * Pure ACKs and non-TCP traffic (mDNS/ND) still wake immediately. */
    if (b->tx_notify && (!tcp_data || b->tx_count >= AWDL_TX_FEED_TARGET))
        b->tx_notify();
    return ERR_OK;
}

static err_t awdl_tx_frame(struct awdl_bridge *b, const uint8_t *prefix,
                           uint32_t plen, uint16_t total, struct pbuf *p,
                           const uint8_t dmac[6], uint16_t ethertype,
                           uint8_t pbuf_off, bool small_copy)
{
    uint32_t ack_hash = 0, ack_num = 0;
    bool tcp_ack = false;
    struct awdl_tcp_info ti;
    memset(&ti, 0, sizeof(ti));
    bool have_tcp = false;
    if (small_copy) {
        have_tcp = awdl_tcp_info_parse(prefix, total, &ti);
        tcp_ack = awdl_is_pure_tcp_ack(prefix, total, &ack_hash, &ack_num);
    }
    bool tcp_data = !tcp_ack && awdl_is_tcp_data_prefix(prefix, plen, total);
    if (tcp_data) {
        if (b->lock)
            rt_mutex_take(b->lock, RT_WAITING_FOREVER);
        bool full = b->tx_count >= AWDL_TX_DATA_SOFT_MAX;
        if (b->lock)
            rt_mutex_release(b->lock);
        if (full)
            return ERR_MEM;
    }
    bool tcp_rexmit = false;
    if (tcp_data) {
        uint32_t qseq = 0, qlen = 0;
        if (awdl_tcp_seq_prefix(prefix, plen, total, &qseq, &qlen)) {
            if (!g_tcp_tx_max_end ||
                (int32_t)(qseq - g_tcp_tx_max_end) > 0x20000000 ||
                (int32_t)(g_tcp_tx_max_end - qseq) > 0x40000000) {
                g_tcp_tx_max_end = 0;
            }
            g_tx_tcp_data_frames++;
            if (g_tcp_emit_valid) {
                if (qseq == g_tcp_emit_next) {
                    /* contiguous */
                } else if ((int32_t)(qseq - g_tcp_emit_next) > 0) {
                    g_tx_seq_gap_events++;
                    g_tx_seq_gap_bytes += (uint32_t)(qseq - g_tcp_emit_next);
                } else {
                    g_tx_seq_dup_events++;
                }
            }
            if (!g_tcp_emit_valid ||
                (int32_t)(qseq + qlen - g_tcp_emit_next) > 0) {
                g_tcp_emit_next = qseq + qlen;
                g_tcp_emit_valid = 1;
            }
            if (g_tcp_tx_max_end &&
                (int32_t)(qseq - g_tcp_tx_max_end) < 0) {
                g_tx_tcp_rexmit_frames++;
                tcp_rexmit = true;
            }
            if (!g_tcp_tx_max_end ||
                (int32_t)(qseq + qlen - g_tcp_tx_max_end) > 0) {
                g_tcp_tx_max_end = qseq + qlen;
            }
        }
    }
    return awdl_tx_submit(b, prefix, total, p, dmac, ethertype, pbuf_off,
                          small_copy, have_tcp, &ti, tcp_ack, ack_hash,
                          ack_num, tcp_data, tcp_rexmit);
}

static err_t awdl_linkoutput(struct netif *netif, struct pbuf *p)
{
    struct awdl_bridge *b = (struct awdl_bridge *)netif->state;
    if (!b || !p || p->tot_len < 14 || p->tot_len > AWDL_TXQ_FRAME)
        return ERR_VAL;
    uint8_t prefix[160];
    uint32_t plen = p->tot_len < sizeof(prefix) ? p->tot_len
                                                : (uint32_t)sizeof(prefix);
    pbuf_copy_partial(p, prefix, (u16_t)plen, 0);
    uint16_t ethertype = (uint16_t)((prefix[12] << 8) | prefix[13]);
    return awdl_tx_frame(b, prefix, plen, p->tot_len, p, prefix, ethertype,
                         14, p->tot_len <= sizeof(prefix));
}

static err_t awdl_linkoutput_ip6(struct netif *netif, struct pbuf *p,
                                 const uint8_t dmac[6])
{
    struct awdl_bridge *b = (struct awdl_bridge *)netif->state;
    uint16_t total = (uint16_t)(14 + p->tot_len);
    if (!b || !p || total > AWDL_TXQ_FRAME)
        return ERR_VAL;
    uint8_t prefix[160];
    memcpy(prefix, dmac, 6);
    memcpy(prefix + 6, b->self_mac, 6);
    prefix[12] = 0x86;
    prefix[13] = 0xdd;
    uint32_t plen = total < sizeof(prefix) ? total : (uint32_t)sizeof(prefix);
    if (plen > 14)
        pbuf_copy_partial(p, prefix + 14, (u16_t)(plen - 14), 0);
    return awdl_tx_frame(b, prefix, plen, total, p, dmac, 0x86dd, 0,
                         total <= sizeof(prefix));
}

static err_t awdl_output_ip6(struct netif *netif, struct pbuf *p,
                             const ip6_addr_t *ipaddr)
{
    uint8_t ip6[16];
    uint8_t dmac[6];
    memcpy(ip6, ipaddr, 16);
    if (ip6[0] == 0xff) {
        dmac[0] = 0x33;
        dmac[1] = 0x33;
        dmac[2] = ip6[12];
        dmac[3] = ip6[13];
        dmac[4] = ip6[14];
        dmac[5] = ip6[15];
    } else if (!awdl_bridge_linklocal_to_mac(ip6, dmac)) {
        dmac[0] = 0x33;
        dmac[1] = 0x33;
        dmac[2] = ip6[12];
        dmac[3] = ip6[13];
        dmac[4] = ip6[14];
        dmac[5] = ip6[15];
    }
    return awdl_linkoutput_ip6(netif, p, dmac);
}

static err_t awdl_netif_init(struct netif *netif)
{
    struct awdl_bridge *b = (struct awdl_bridge *)netif->state;
    netif->name[0] = 'a';
    netif->name[1] = 'w';
    netif->output = etharp_output;
    netif->output_ip6 = awdl_output_ip6;
    netif->linkoutput = awdl_linkoutput;
    netif->hwaddr_len = 6;
    memcpy(netif->hwaddr, b->self_mac, 6);
    netif->mtu = AWDL_TAP_MTU;
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP |
                   NETIF_FLAG_LINK_UP | NETIF_FLAG_UP;
    {
        ip6_addr_t ip6;
        memset(&ip6, 0, sizeof(ip6));
        memcpy(&ip6, b->ipv6, 16);
        netif_ip6_addr_set(netif, 0, &ip6);
        netif_ip6_addr_set_state(netif, 0, IP6_ADDR_PREFERRED);
    }
    return ERR_OK;
}

extern int lwip_system_init(void);

struct awdl_bridge *awdl_bridge_open(const struct awdl_bridge_config *cfg,
                                     char *err, size_t err_cap)
{
    if (!cfg || !cfg->self_mac)
        return NULL;
    struct awdl_bridge *b = calloc(1, sizeof(*b));
    if (!b) {
        set_err(err, err_cap, "out of memory");
        return NULL;
    }
    memcpy(b->self_mac, cfg->self_mac, 6);
    awdl_tcp_join_init(&b->join);
    b->tx_notify = cfg->tx_notify;
    if (cfg->bssid && cfg->bssid[0] | cfg->bssid[1] | cfg->bssid[2] |
        cfg->bssid[3] | cfg->bssid[4] | cfg->bssid[5])
        memcpy(b->bssid, cfg->bssid, 6);
    else {
        static const uint8_t bssid[6] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};
        memcpy(b->bssid, bssid, 6);
    }
    awdl_bridge_mac_to_linklocal(b->self_mac, b->ipv6);
    b->lock = rt_mutex_create("awdltx", RT_IPC_FLAG_FIFO);
    if (!b->lock) {
        set_err(err, err_cap, "cannot allocate AWDL queue lock");
        free(b);
        return NULL;
    }
    (void)lwip_system_init();
    err_t rc = netifapi_netif_add(&b->netif, NULL, NULL, NULL, b,
                                  awdl_netif_init, tcpip_input);
    if (rc != ERR_OK) {
        char msg[64];
        snprintf(msg, sizeof(msg), "netif_add failed %d", (int)rc);
        set_err(err, err_cap, msg);
        rt_mutex_delete(b->lock);
        free(b);
        return NULL;
    }
    b->ifindex = netif_get_index(&b->netif);
    (void)netifapi_netif_set_default(&b->netif);
    (void)netifapi_netif_set_link_up(&b->netif);
    (void)netifapi_netif_set_up(&b->netif);
    return b;
}

void awdl_bridge_close(struct awdl_bridge *b)
{
    if (!b)
        return;
    for (int i = 0; i < b->tx_count; i++) {
        int idx = (b->tx_head + i) % AWDL_TXQ_SIZE;
        if (b->txq[idx].pbuf) {
            pbuf_free(b->txq[idx].pbuf);
            b->txq[idx].pbuf = NULL;
        }
    }
    (void)netifapi_netif_set_down(&b->netif);
    (void)netifapi_netif_remove(&b->netif);
    if (b->lock)
        rt_mutex_delete(b->lock);
    awdl_tcp_join_reset(&b->join);
    free(b);
}

int awdl_bridge_fd(const struct awdl_bridge *b) { (void)b; return -1; }
int awdl_bridge_ifindex(const struct awdl_bridge *b)
{
    return b ? b->ifindex : 0;
}
const uint8_t *awdl_bridge_self_mac(const struct awdl_bridge *b)
{
    return b ? b->self_mac : NULL;
}
const uint8_t *awdl_bridge_ipv6(const struct awdl_bridge *b)
{
    return b ? b->ipv6 : NULL;
}

static int bridge_deliver_pbuf(struct awdl_bridge *b, struct pbuf *p,
                               size_t n)
{
    if (b->netif.input(p, &b->netif) != ERR_OK) {
        pbuf_free(p);
        return 0;
    }
    b->rx_stats.eth_frames++;
    b->rx_stats.eth_bytes += n;
    uint64_t now = (uint64_t)ktime_get() / 1000;
    __atomic_store_n(&b->rx_last_eth_us, now, __ATOMIC_RELAXED);
    uint64_t ack_t = b->last_ack_tx_us;
    if (ack_t) {
        uint64_t d = now >= ack_t ? now - ack_t : 0;
        b->ack2rx_sum_us += d;
        b->ack2rx_count++;
        if (d > b->ack2rx_max_us)
            b->ack2rx_max_us = d;
        b->last_ack_tx_us = 0;
    }
    return 1;
}

static int bridge_emit_eth(struct awdl_bridge *b, const uint8_t *eth, size_t n)
{
    if (!b || !eth || n < 14)
        return 0;
    if (eth[12] != 0x86 || eth[13] != 0xdd)
        return 0;
    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)n, PBUF_POOL);
    if (!p)
        return 0;
    pbuf_take(p, eth, (u16_t)n);
    return bridge_deliver_pbuf(b, p, n);
}

/* Hand over a pbuf chain already filled in place by awdl_tcp_join_finish(). */
static int bridge_emit_pbuf(struct awdl_bridge *b, struct pbuf *p, size_t n)
{
    if (!b || !p || n < 14) {
        if (p)
            pbuf_free(p);
        return 0;
    }
    const uint8_t *eth;
    uint8_t eth_copy[14];
    if (p->len >= 14 && p->payload) {
        eth = (const uint8_t *)p->payload;
    } else {
        pbuf_copy_partial(p, eth_copy, sizeof(eth_copy), 0);
        eth = eth_copy;
    }
    if (eth[12] != 0x86 || eth[13] != 0xdd) {
        pbuf_free(p);
        return 0;
    }
    return bridge_deliver_pbuf(b, p, n);
}

static void bridge_flush_join(struct awdl_bridge *b, uint64_t now_us)
{
    int n = 0;
    struct pbuf *p = awdl_tcp_join_finish(&b->join, now_us, 0, 0, &n);
    if (p)
        (void)bridge_emit_pbuf(b, p, (size_t)n);
}

static int bridge_feed_parts(struct awdl_bridge *b, const uint8_t hdr[14],
                             const uint8_t *body, size_t body_len)
{
    if (!b || !hdr || !body)
        return 0;
    if (hdr[12] != 0x86 || hdr[13] != 0xdd)
        return 0;
    uint64_t now = (uint64_t)ktime_get() / 1000;
    for (;;) {
        enum awdl_tcp_join_result rc =
            awdl_tcp_join_offer_parts(&b->join, hdr, body, body_len, now);
        if (rc == AWDL_TCP_JOIN_QUEUED) {
            if (b->join.closed) {
                bridge_flush_join(b, now);
                return 1;
            }
            return 1;
        }
        if (rc == AWDL_TCP_JOIN_RETRY) {
            bridge_flush_join(b, now);
            continue;
        }
        if (b->join.len)
            bridge_flush_join(b, now);
        static uint8_t eth[AWDL_BRIDGE_MAX_FRAME];
        size_t n = 14u + body_len;
        if (n > sizeof(eth))
            return 0;
        memcpy(eth, hdr, 14);
        airdrop_fast_copy(eth + 14, body, body_len);
        return bridge_emit_eth(b, eth, n);
    }
}

void awdl_bridge_rx_flush(struct awdl_bridge *b, uint64_t now_us)
{
    if (!b || !b->join.len)
        return;
    bridge_flush_join(b, now_us);
}

int awdl_bridge_rx_80211(struct awdl_bridge *b, const uint8_t *frame,
                         uint32_t len)
{
    if (!b || !frame || len < 24)
        return 0;
    b->rx_stats.rx_calls++;
    if ((frame[0] & 0x0c) != 0x08)
        return 0;
    uint16_t fc = (uint16_t)(frame[0] | (frame[1] << 8));
    uint16_t qosc = 0;
    size_t hdr = 24;
    bool qos = (fc & 0x0080) != 0;
    if (qos) {
        hdr = 26;
        if (fc & 0x8000)
            hdr += 4;
    }
    if (len < hdr + 16)
        return 0;
    qosc = rd16le(&frame[24]);
    if (memcmp(frame + 4, b->self_mac, 6) == 0 &&
        (frame[1] & 0x03u) == 0) {
        if (frame[1] & 0x08)
            b->rx_stats.rx_retry++;
        uint16_t seqno = (uint16_t)(rd16le(&frame[22]) >> 4);
        uint8_t tid = qos ? (uint8_t)(frame[24] & 0x0fu) : 0;
        uint16_t key = (uint16_t)((seqno << 4) | tid);
        bool dup = false;
        /* Only retry frames can duplicate an earlier sequence number; skip
         * the 64-entry diagnostic scan on ordinary frames. */
        if (frame[1] & 0x08) {
            for (unsigned i = 0; i < 64; i++) {
                if (b->seen_seq_valid[i] && b->seen_seq[i] == key) {
                    dup = true;
                    break;
                }
            }
        }
        if (dup)
            b->rx_stats.rx_seq_dup++;
        b->seen_seq[b->seen_seq_pos] = key;
        b->seen_seq_valid[b->seen_seq_pos] = 1;
        b->seen_seq_pos = (b->seen_seq_pos + 1) & 63u;
        if (tid < 16) {
            if (b->last_seq_valid[tid]) {
                uint16_t d = (uint16_t)((seqno - b->last_seq[tid]) & 0x0fffu);
                if (d > 0 && d < 2048) {
                    if (d > 1) {
                        b->rx_stats.rx_seq_gap += (uint64_t)(d - 1);
                        if (0 && b->seq_diag_printed < 80) {
                            b->seq_diag_printed++;
                            fprintf(stderr,
                                    "[seqdiag] gap seq=%u last=%u d=%u tid=%u "
                                    "qos=%d retry=%d fc=%02x%02x len=%u\n",
                                    (unsigned)seqno,
                                    (unsigned)b->last_seq[tid], (unsigned)d,
                                    (unsigned)tid, qos ? 1 : 0,
                                    (frame[1] & 0x08) ? 1 : 0,
                                    frame[0], frame[1], (unsigned)len);
                        }
                    }
                    b->last_seq[tid] = seqno;
                } else {
                    b->rx_stats.rx_seq_ooo++;
                    if (0 && b->seq_diag_printed < 80) {
                        b->seq_diag_printed++;
                        fprintf(stderr,
                                "[seqdiag] ooo seq=%u last=%u d=%u tid=%u "
                                "qos=%d retry=%d fc=%02x%02x len=%u\n",
                                (unsigned)seqno,
                                (unsigned)b->last_seq[tid], (unsigned)d,
                                (unsigned)tid, qos ? 1 : 0,
                                (frame[1] & 0x08) ? 1 : 0,
                                frame[0], frame[1], (unsigned)len);
                    }
                }
            } else {
                b->last_seq_valid[tid] = 1;
                b->last_seq[tid] = seqno;
            }
        }
    }
    const uint8_t *dst = &frame[4];
    const uint8_t *src = &frame[10];
    const uint8_t *payload = frame + hdr;
    size_t plen = len - hdr;
    uint8_t eth14[14];
    const uint8_t *body = NULL;
    size_t body_len = 0;
    int forwarded = 0;
    if (qos && (qosc & 0x0080)) {
        b->rx_stats.amsdu_frames++;
        size_t off = 0;
        while (off + 14 <= plen) {
            const uint8_t *da = payload + off;
            const uint8_t *sa = payload + off + 6;
            uint16_t sublen = rd16be(payload + off + 12);
            if (sublen == 0 || sublen > plen - off - 14)
                break;
            b->rx_stats.amsdu_subframes++;
            int n = parse_awdl_payload_parts(payload + off + 14, sublen,
                                             da, sa, eth14, &body, &body_len);
            if (n > 0 && bridge_feed_parts(b, eth14, body, body_len))
                forwarded = 1;
            else
                b->rx_stats.amsdu_bad_subframes++;
            size_t step = (14u + sublen + 3u) & ~(size_t)3u;
            if (step > plen - off)
                break;
            off += step;
        }
        if (forwarded)
            b->rx_stats.rx_forwarded++;
        return forwarded;
    }
    int n = parse_awdl_payload_parts(payload, plen, dst, src, eth14,
                                     &body, &body_len);
    if (n <= 0)
        return 0;
    if (!bridge_feed_parts(b, eth14, body, body_len))
        return 0;
    b->rx_stats.rx_forwarded++;
    return 1;
}

void awdl_bridge_get_rx_stats(const struct awdl_bridge *b,
                              struct awdl_bridge_rx_stats *out)
{
    if (!b || !out)
        return;
    *out = b->rx_stats;
    out->join_offered = b->join.stats.offered;
    out->join_segments = b->join.stats.segments;
    out->join_packets = b->join.stats.packets;
    out->join_joined = b->join.stats.joined_segments;
    out->join_direct = b->join.stats.direct;
    out->join_flush_closed = b->join.stats.flush_closed;
    out->join_flush_full = b->join.stats.flush_full;
    out->join_flush_forced = b->join.stats.flush_forced;
}

void awdl_bridge_get_tx_stats(const struct awdl_bridge *b,
                              struct awdl_bridge_tx_stats *out)
{
    if (!b || !out)
        return;
    out->sent = b->tx_sent_cum;
    out->dropped = b->dropped;
    out->coalesced = b->coalesced;
    out->pending = (uint64_t)b->tx_count;
}

int awdl_bridge_poll_tap(struct awdl_bridge *b, awdl_bridge_tx_cb tx,
                         void *ctx)
{
    if (!b || !tx)
        return 0;
    int sent = 0;
    static uint64_t pace_last_us;
    static int64_t pace_tokens;
    uint8_t eth[160];
    uint8_t frame[AWDL_TXQ_FRAME + 64];
    /* Hold a shallow TCP-data backlog briefly so lwIP can enqueue the rest
     * of the current TLS record; avoids flushing 1-2 frame USB URBs. */
    if (b->lock)
        rt_mutex_take(b->lock, RT_WAITING_FOREVER);
    if (b->tx_count > 0 && b->tx_count < AWDL_TX_FEED_TARGET &&
        b->txq[b->tx_head].tcp_data) {
        uint64_t tnow = (uint64_t)ktime_get() / 1000;
        uint64_t qu = b->txq[b->tx_head].queued_us;
        uint64_t age = tnow >= qu ? tnow - qu : 0;
        if (age < AWDL_TX_FEED_HOLD_US) {
            if (b->lock)
                rt_mutex_release(b->lock);
            return 0;
        }
    }
    if (b->lock)
        rt_mutex_release(b->lock);
    /* Feed up to one full TX batch (32 frames) so the async bulk-OUT ring
     * and Kestrel MAC receive enough back-to-back MPDUs to form A-MPDUs
     * instead of 1-MPDU aggregates. */
    for (int i = 0; i < AWDL_TX_FEED_DRAIN; i++) {
        uint16_t len = 0;
        if (b->lock)
            rt_mutex_take(b->lock, RT_WAITING_FOREVER);
        if (b->tx_count <= 0) {
            if (b->lock)
                rt_mutex_release(b->lock);
            break;
        }
        uint64_t now_us = (uint64_t)ktime_get() / 1000;
        if (!pace_last_us) {
            pace_tokens = AWDL_TX_PACE_BURST;
        } else if (now_us > pace_last_us) {
            uint64_t dt = now_us - pace_last_us;
            if (dt > 1000000u)
                dt = 1000000u;
            pace_tokens += (int64_t)(dt * AWDL_TX_PACE_BPS / 1000000ull);
            if (pace_tokens > AWDL_TX_PACE_BURST)
                pace_tokens = AWDL_TX_PACE_BURST;
        }
        pace_last_us = now_us;
        bool is_tcp_ack = b->txq[b->tx_head].tcp_ack;
        if (b->ack_interval_us && is_tcp_ack &&
            b->last_pure_ack_tx_us &&
            now_us >= b->last_pure_ack_tx_us &&
            now_us - b->last_pure_ack_tx_us < b->ack_interval_us) {
            b->ack_paced_skips++;
            if (b->lock)
                rt_mutex_release(b->lock);
            break;
        }
        uint64_t queued_us = b->txq[b->tx_head].queued_us;
        uint64_t wait = now_us >= queued_us ? now_us - queued_us : 0;
        if (wait > b->max_wait_us)
            b->max_wait_us = wait;
        b->tx_wait_sum_us += wait;
        b->tx_wait_count++;
        unsigned wb = wait <= 1000 ? 0 : wait <= 5000 ? 1 :
                      wait <= 20000 ? 2 : wait <= 65000 ? 3 : 4;
        b->tx_wait_hist[wb]++;
        if (b->txq[b->tx_head].len <= 160) {
            b->small_count++;
            b->small_wait_sum_us += wait;
            if (wait > b->small_wait_max_us)
                b->small_wait_max_us = wait;
        }
        len = b->txq[b->tx_head].len;
        if (pace_tokens < (int64_t)len) {
            if (b->lock)
                rt_mutex_release(b->lock);
            break;
        }
        pace_tokens -= (int64_t)len;
        g_awdl_tx_rexmit_flag = b->txq[b->tx_head].tcp_rexmit ? 1 : 0;
        const int hidx = b->tx_head;
        struct pbuf *pb = b->txq[hidx].pbuf;
        uint8_t dmac[6];
        uint16_t ethertype = b->txq[hidx].ethertype;
        uint8_t pbuf_off = b->txq[hidx].pbuf_off;
        if (pb)
            memcpy(dmac, b->txq[hidx].dmac, 6);
        else if (len <= sizeof(eth))
            memcpy(eth, b->txq[hidx].data, len);
        b->tx_head = (b->tx_head + 1) % AWDL_TXQ_SIZE;
        b->tx_count--;
        if (b->lock)
            rt_mutex_release(b->lock);
        uint16_t seq = (uint16_t)(b->awdl_seq++ & 0x0fff);
        size_t flen = 0;
        if (pb) {
            if (ethertype == 0x86dd)
                flen = awdl_bridge_encode_pbuf(dmac, ethertype, pb, pbuf_off,
                                               len, b->self_mac, b->bssid, seq,
                                               frame, sizeof(frame));
            pbuf_free(pb);
            if (!flen)
                continue;
        } else {
            if (len < 14 || eth[12] != 0x86 || eth[13] != 0xdd)
                continue;
            flen = awdl_bridge_encode_data(eth, len, b->self_mac,
                                           b->bssid, seq, frame,
                                           sizeof(frame));
        }
        if (!flen || tx(frame, (uint32_t)flen, ctx) != 0)
            break;
        if (len <= 160)
            b->last_ack_tx_us = (uint64_t)ktime_get() / 1000;
        if (is_tcp_ack) {
            b->last_pure_ack_tx_us = now_us;
            if (len <= sizeof(b->last_ack_eth)) {
                memcpy(b->last_ack_eth, eth, len);
                b->last_ack_eth_len = len;
                b->ack_replay_count = 0;
                b->last_ack_eth_us = now_us;
            }
        }
        b->tx_sent_total++;
        b->tx_sent_cum++;
        sent++;
    }
    if (sent == AWDL_TX_FEED_DRAIN && b->tx_notify) {
        rt_mutex_take(b->lock, RT_WAITING_FOREVER);
        bool pending = b->tx_count != 0;
        rt_mutex_release(b->lock);
        if (pending)
            b->tx_notify();
    }
    return sent;
}

void awdl_bridge_replay_ack(struct awdl_bridge *b, awdl_bridge_tx_cb tx,
                            void *ctx)
{
    if (!b || !tx || b->last_ack_eth_len < 14)
        return;
    uint64_t now_us = (uint64_t)ktime_get() / 1000;
    if (b->ack_replay_count >= 3 ||
        now_us < b->last_ack_eth_us ||
        now_us - b->last_ack_eth_us < 20000 ||
        now_us - b->last_ack_eth_us > 1500000)
        return;
    if (b->lock)
        rt_mutex_take(b->lock, RT_WAITING_FOREVER);
    if (b->tx_count > 0) {
        if (b->lock)
            rt_mutex_release(b->lock);
        return;
    }
    uint16_t len = b->last_ack_eth_len;
    uint8_t eth[160];
    memcpy(eth, b->last_ack_eth, len);
    b->ack_replay_count++;
    b->last_ack_eth_us = now_us;
    if (b->lock)
        rt_mutex_release(b->lock);
    uint8_t frame[192];
    uint16_t seq = (uint16_t)(b->awdl_seq++ & 0x0fff);
    size_t flen = awdl_bridge_encode_data(eth, len, b->self_mac, b->bssid,
                                          seq, frame, sizeof(frame));
    if (flen)
        (void)tx(frame, (uint32_t)flen, ctx);
}

void awdl_bridge_set_ack_interval_us(struct awdl_bridge *b, uint32_t interval_us)
{
    if (!b)
        return;
    if (b->lock)
        rt_mutex_take(b->lock, RT_WAITING_FOREVER);
    b->ack_interval_us = interval_us;
    if (b->lock)
        rt_mutex_release(b->lock);
}

void awdl_bridge_report_tx(struct awdl_bridge *b)
{
    rt_mutex_take(b->lock, RT_WAITING_FOREVER);
    unsigned dropped = b->dropped;
    unsigned pending = b->tx_count;
    uint64_t coalesced = b->coalesced;
    uint64_t wait = b->max_wait_us;
    uint64_t sent = b->tx_sent_total;
    uint64_t wsum = b->tx_wait_sum_us;
    uint64_t wcnt = b->tx_wait_count;
    uint64_t wh0 = b->tx_wait_hist[0], wh1 = b->tx_wait_hist[1];
    uint64_t wh2 = b->tx_wait_hist[2], wh3 = b->tx_wait_hist[3];
    uint64_t wh4 = b->tx_wait_hist[4];
    uint64_t ssum = b->small_wait_sum_us;
    uint64_t smax = b->small_wait_max_us;
    uint64_t scnt = b->small_count;
    uint64_t agcnt = b->ackgen_count;
    uint64_t agsum = b->ackgen_sum_us;
    uint64_t agmax = b->ackgen_max_us;
    uint64_t a2rcnt = b->ack2rx_count;
    uint64_t a2rsum = b->ack2rx_sum_us;
    uint64_t a2rmax = b->ack2rx_max_us;
    uint64_t paced = b->ack_paced_skips;
    bool syn_seen = b->synack_seen;
    uint8_t syn_ws = b->synack_ws;
    uint16_t syn_wnd = b->synack_wnd;
    bool syn_sack = b->synack_sack;
    uint64_t sack_segs = b->sack_ack_segs;
    uint64_t sack_blocks = b->sack_blocks;
    uint32_t wnd_cnt = b->tcp_ack_wnd_count;
    uint16_t wnd_min = b->tcp_ack_wnd_min;
    uint16_t wnd_max = b->tcp_ack_wnd_max;
    uint16_t wnd_last = b->tcp_ack_wnd_last;
    b->max_wait_us = 0;
    b->tx_sent_total = 0;
    b->tx_wait_sum_us = 0;
    b->tx_wait_count = 0;
    memset(b->tx_wait_hist, 0, sizeof(b->tx_wait_hist));
    b->small_wait_sum_us = 0;
    b->small_wait_max_us = 0;
    b->small_count = 0;
    b->ackgen_count = 0;
    b->ackgen_sum_us = 0;
    b->ackgen_max_us = 0;
    b->ack2rx_count = 0;
    b->ack2rx_sum_us = 0;
    b->ack2rx_max_us = 0;
    b->ack_paced_skips = 0;
    rt_mutex_release(b->lock);
    if (wait || pending || sent || wcnt)
        fprintf(stderr,
                "[awdl] pending=%u drops=%u coal=%llu max_queue_us=%llu sent=%llu "
                "wait_cnt=%llu wait_avg_us=%llu small=%llu small_avg_us=%llu "
                "small_max_us=%llu hist=%llu,%llu,%llu,%llu,%llu "
                "ackgen_cnt=%llu ackgen_avg_us=%llu ackgen_max_us=%llu "
                "paced=%llu\n",
                pending, dropped, (unsigned long long)coalesced,
                (unsigned long long)wait,
                (unsigned long long)sent, (unsigned long long)wcnt,
                (unsigned long long)(wcnt ? wsum / wcnt : 0),
                (unsigned long long)scnt,
                (unsigned long long)(scnt ? ssum / scnt : 0),
                (unsigned long long)smax,
                (unsigned long long)wh0, (unsigned long long)wh1,
                (unsigned long long)wh2, (unsigned long long)wh3,
                (unsigned long long)wh4,
                (unsigned long long)agcnt,
                (unsigned long long)(agcnt ? agsum / agcnt : 0),
                (unsigned long long)agmax,
                (unsigned long long)paced);
    if (a2rcnt)
        fprintf(stderr,
                "[awdl] ack2rx_cnt=%llu ack2rx_avg_us=%llu ack2rx_max_us=%llu\n",
                (unsigned long long)a2rcnt,
                (unsigned long long)(a2rsum / a2rcnt),
                (unsigned long long)a2rmax);
    if (syn_seen || wnd_cnt)
        fprintf(stderr,
                "[awdl] tcp syn_seen=%d ws=%u syn_wnd=%u sack_perm=%d "
                "ack_wnd_cnt=%u min=%u max=%u last=%u sack_acks=%llu "
                "sack_blocks=%llu\n",
                syn_seen ? 1 : 0, (unsigned)syn_ws, (unsigned)syn_wnd,
                syn_sack ? 1 : 0,
                (unsigned)wnd_cnt, (unsigned)wnd_min, (unsigned)wnd_max,
                (unsigned)wnd_last,
                (unsigned long long)sack_segs,
                (unsigned long long)sack_blocks);
}

int awdl_bridge_add_neighbor(struct awdl_bridge *b, const uint8_t peer_mac[6])
{
    (void)b;
    (void)peer_mac;
    return 0;
}
