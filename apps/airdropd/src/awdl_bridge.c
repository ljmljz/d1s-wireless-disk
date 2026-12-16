#include "awdl_bridge.h"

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
#define AWDL_TXQ_SIZE 64
#define AWDL_TXQ_FRAME 1600

struct tx_slot {
    uint64_t queued_us;
    uint16_t len;
    uint8_t data[AWDL_TXQ_FRAME];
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
    uint64_t max_wait_us;
    int ifindex;
};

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

static int decode_awdl_payload(const uint8_t *payload, size_t len,
                               const uint8_t dst[6], const uint8_t src[6],
                               uint8_t *eth, size_t eth_cap)
{
    if (!payload || len < 16 || !eth || eth_cap < 14)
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
    if (14 + plen > eth_cap)
        return -1;
    memcpy(eth, dst, 6);
    memcpy(eth + 6, src, 6);
    wr16be(eth + 12, ethertype);
    memcpy(eth + 14, payload + 16, plen);
    return (int)(14 + plen);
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

static err_t awdl_linkoutput(struct netif *netif, struct pbuf *p)
{
    struct awdl_bridge *b = (struct awdl_bridge *)netif->state;
    if (!b || p->tot_len > AWDL_TXQ_FRAME)
        return ERR_VAL;
    if (b->lock)
        rt_mutex_take(b->lock, RT_WAITING_FOREVER);
    if (b->tx_count >= AWDL_TXQ_SIZE) {
        b->dropped++;
        if (b->lock)
            rt_mutex_release(b->lock);
        return ERR_MEM;
    }
    int idx = (b->tx_head + b->tx_count) % AWDL_TXQ_SIZE;
    b->txq[idx].len = p->tot_len;
    b->txq[idx].queued_us = (uint64_t)ktime_get() / 1000;
    pbuf_copy_partial(p, b->txq[idx].data, p->tot_len, 0);
    b->tx_count++;
    if (b->lock)
        rt_mutex_release(b->lock);
    if (b->tx_notify)
        b->tx_notify();
    return ERR_OK;
}

static err_t awdl_output_ip6(struct netif *netif, struct pbuf *p,
                             const ip6_addr_t *ipaddr)
{
    struct awdl_bridge *b = (struct awdl_bridge *)netif->state;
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
    uint16_t total = (uint16_t)(14 + p->tot_len);
    if (total > AWDL_TXQ_FRAME)
        return ERR_VAL;
    struct pbuf *q = pbuf_alloc(PBUF_RAW, total, PBUF_RAM);
    if (!q)
        return ERR_MEM;
    uint8_t hdr[14];
    memcpy(hdr, dmac, 6);
    memcpy(hdr + 6, b->self_mac, 6);
    hdr[12] = 0x86;
    hdr[13] = 0xdd;
    pbuf_take_at(q, hdr, 14, 0);
    pbuf_copy_partial(p, (uint8_t *)q->payload + 14, p->tot_len, 0);
    err_t err = awdl_linkoutput(netif, q);
    pbuf_free(q);
    return err;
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
    (void)netifapi_netif_set_down(&b->netif);
    (void)netifapi_netif_remove(&b->netif);
    if (b->lock)
        rt_mutex_delete(b->lock);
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

static int bridge_feed_eth(struct awdl_bridge *b, const uint8_t *eth, size_t n)
{
    if (!b || !eth || n < 14)
        return 0;
    if (eth[12] != 0x86 || eth[13] != 0xdd)
        return 0;
    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)n, PBUF_POOL);
    if (!p)
        return 0;
    pbuf_take(p, eth, (u16_t)n);
    if (b->netif.input(p, &b->netif) != ERR_OK)
        pbuf_free(p);
    return 1;
}

int awdl_bridge_rx_80211(struct awdl_bridge *b, const uint8_t *frame,
                         uint32_t len)
{
    if (!b || !frame || len < 24)
        return 0;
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
    const uint8_t *dst = &frame[4];
    const uint8_t *src = &frame[10];
    const uint8_t *payload = frame + hdr;
    size_t plen = len - hdr;
    static uint8_t eth[AWDL_BRIDGE_MAX_FRAME];
    int forwarded = 0;
    if (qos && (qosc & 0x0080)) {
        size_t off = 0;
        while (off + 14 <= plen) {
            const uint8_t *da = payload + off;
            const uint8_t *sa = payload + off + 6;
            uint16_t sublen = rd16be(payload + off + 12);
            if (sublen == 0 || sublen > plen - off - 14)
                break;
            int n = decode_awdl_payload(payload + off + 14, sublen, da, sa,
                                        eth, sizeof(eth));
            if (n > 0 && bridge_feed_eth(b, eth, (size_t)n))
                forwarded = 1;
            size_t step = (14u + sublen + 3u) & ~(size_t)3u;
            if (step > plen - off)
                break;
            off += step;
        }
        return forwarded;
    }
    int n = decode_awdl_payload(payload, plen, dst, src, eth, sizeof(eth));
    if (n <= 0)
        return 0;
    return bridge_feed_eth(b, eth, (size_t)n);
}

int awdl_bridge_poll_tap(struct awdl_bridge *b, awdl_bridge_tx_cb tx,
                         void *ctx)
{
    if (!b || !tx)
        return 0;
    int sent = 0;
    uint8_t eth[AWDL_TXQ_FRAME];
    uint8_t frame[AWDL_TXQ_FRAME + 64];
    /* Bound synchronous USB work before polling RX and the AWDL window again. */
    for (int i = 0; i < 4; i++) {
        uint16_t len = 0;
        if (b->lock)
            rt_mutex_take(b->lock, RT_WAITING_FOREVER);
        if (b->tx_count <= 0) {
            if (b->lock)
                rt_mutex_release(b->lock);
            break;
        }
        uint64_t wait = (uint64_t)ktime_get() / 1000 - b->txq[b->tx_head].queued_us;
        if (wait > b->max_wait_us)
            b->max_wait_us = wait;
        len = b->txq[b->tx_head].len;
        memcpy(eth, b->txq[b->tx_head].data, len);
        b->tx_head = (b->tx_head + 1) % AWDL_TXQ_SIZE;
        b->tx_count--;
        if (b->lock)
            rt_mutex_release(b->lock);
        if (len < 14 || eth[12] != 0x86 || eth[13] != 0xdd)
            continue;
        uint16_t seq = (uint16_t)(b->awdl_seq++ & 0x0fff);
        size_t flen = awdl_bridge_encode_data(eth, len, b->self_mac,
                                              b->bssid, seq, frame,
                                              sizeof(frame));
        if (!flen || tx(frame, (uint32_t)flen, ctx) != 0)
            break;
        sent++;
    }
    if (sent == 4 && b->tx_notify) {
        rt_mutex_take(b->lock, RT_WAITING_FOREVER);
        bool pending = b->tx_count != 0;
        rt_mutex_release(b->lock);
        if (pending)
            b->tx_notify();
    }
    return sent;
}

void awdl_bridge_report_tx(struct awdl_bridge *b)
{
    rt_mutex_take(b->lock, RT_WAITING_FOREVER);
    unsigned dropped = b->dropped;
    unsigned pending = b->tx_count;
    uint64_t wait = b->max_wait_us;
    b->max_wait_us = 0;
    rt_mutex_release(b->lock);
    if (wait || pending)
        fprintf(stderr, "[awdl] pending=%u drops=%u max_queue_us=%llu\n",
                pending, dropped, (unsigned long long)wait);
}

int awdl_bridge_add_neighbor(struct awdl_bridge *b, const uint8_t peer_mac[6])
{
    (void)b;
    (void)peer_mac;
    return 0;
}
