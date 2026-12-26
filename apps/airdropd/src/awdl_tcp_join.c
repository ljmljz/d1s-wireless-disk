#include "awdl_tcp_join.h"
#include "airdrop_fast_copy.h"

#include "lwip/pbuf.h"

#include <string.h>

#define ETH_HLEN 14u
#define IP6_HLEN 40u
#define TCP_MIN_HLEN 20u

static uint32_t rd32be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint16_t rd16be(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static void wr16be(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void pbuf_write_at(struct pbuf *p, size_t off, const void *src, size_t len)
{
    const uint8_t *s = (const uint8_t *)src;
    struct pbuf *q = p;
    while (q && len) {
        if (off < q->len) {
            size_t take = q->len - off;
            if (take > len)
                take = len;
            airdrop_fast_copy((uint8_t *)q->payload + off, s, take);
            s += take;
            len -= take;
            off = 0;
        } else {
            off -= q->len;
        }
        q = q->next;
    }
}

/* Append data at the current tail of the pbuf chain. The join buffer is
 * filled strictly sequentially, so keep the tail pbuf/offset cached instead
 * of walking the chain from the head for every data segment. */
static bool pbuf_append_cached(struct awdl_tcp_join *j, const void *src,
                               size_t len)
{
    const uint8_t *s = (const uint8_t *)src;
    struct pbuf *q = j->tail;
    size_t off = j->tail_off;
    while (q && len) {
        if (off < q->len) {
            size_t take = q->len - off;
            if (take > len)
                take = len;
            airdrop_fast_copy((uint8_t *)q->payload + off, s, take);
            s += take;
            len -= take;
            off += take;
        }
        if (q && off >= q->len) {
            q = q->next;
            off = 0;
        }
    }
    j->tail = q;
    j->tail_off = (uint16_t)off;
    return len == 0;
}

/* Parse a candidate segment header without requiring a contiguous Ethernet
 * frame prefix.  The body starts at the IPv6 header.  TCP checksum validation
 * is intentionally left to the link/TLS layers; lwIP runs with
 * CHECKSUM_CHECK_TCP=0 on this receive path. */
static size_t mergeable_tcp_header(const uint8_t eth14[14],
                                   const uint8_t *body, size_t body_len)
{
    if (body_len < IP6_HLEN + TCP_MIN_HLEN ||
        ETH_HLEN + body_len > AWDL_TCP_JOIN_MAX_PACKET)
        return 0;
    if (eth14[12] != 0x86 || eth14[13] != 0xdd)
        return 0;
    const uint8_t *ip6 = body;
    if (ip6[0] >> 4 != 6 || ip6[6] != 6)
        return 0;
    size_t plen = rd16be(ip6 + 4);
    if (IP6_HLEN + plen != body_len)
        return 0;
    const uint8_t *tcp = ip6 + IP6_HLEN;
    size_t hlen = (size_t)(tcp[12] >> 4) * 4u;
    if (hlen < TCP_MIN_HLEN || hlen >= plen)
        return 0;
    uint8_t flags = tcp[13] & 0x3fu;
    if (flags != 0x10u && flags != 0x18u) /* ACK only or ACK|PSH */
        return 0;
    for (size_t at = TCP_MIN_HLEN; at < hlen; ) {
        uint8_t kind = tcp[at];
        if (kind == 0)
            break;
        if (kind == 1) {
            at++;
            continue;
        }
        if (kind != 8 || at + 1 >= hlen)
            return 0;
        uint8_t olen = tcp[at + 1];
        if (olen < 2 || at + olen > hlen)
            return 0;
        at += olen;
    }
    return hlen;
}

void awdl_tcp_join_init(struct awdl_tcp_join *j)
{
    if (!j)
        return;
    memset(j, 0, sizeof(*j));
}

void awdl_tcp_join_reset(struct awdl_tcp_join *j)
{
    if (!j)
        return;
    if (j->pbuf) {
        pbuf_free(j->pbuf);
        j->pbuf = NULL;
    }
    j->tail = NULL;
    j->tail_off = 0;
    j->hlen = 0;
    j->len = 0;
    j->segments = 0;
    j->closed = false;
    j->first_us = 0;
    j->last_us = 0;
}

static enum awdl_tcp_join_result join_offer_parts_impl(
    struct awdl_tcp_join *j, const uint8_t eth14[14],
    const uint8_t *body, size_t body_len, uint64_t now_us)
{
    j->stats.offered++;
    size_t hlen = mergeable_tcp_header(eth14, body, body_len);
    if (!hlen) {
        j->stats.direct++;
        return AWDL_TCP_JOIN_DIRECT;
    }
    const uint8_t *ip6 = body;
    const uint8_t *tcp = ip6 + IP6_HLEN;
    size_t len = ETH_HLEN + body_len;
    size_t data_len = (size_t)rd16be(ip6 + 4) - hlen;
    if (!j->len) {
        struct pbuf *p = pbuf_alloc(PBUF_RAW, AWDL_TCP_JOIN_MAX_PACKET,
                                    PBUF_POOL);
        if (!p) {
            j->stats.direct++;
            return AWDL_TCP_JOIN_DIRECT;
        }
        j->tail = p;
        j->tail_off = 0;
        if (!pbuf_append_cached(j, eth14, ETH_HLEN) ||
            !pbuf_append_cached(j, body, body_len)) {
            pbuf_free(p);
            j->tail = NULL;
            j->tail_off = 0;
            j->stats.direct++;
            return AWDL_TCP_JOIN_DIRECT;
        }
        j->pbuf = p;
        memcpy(j->eth14, eth14, ETH_HLEN);
        memcpy(j->ip6, ip6, IP6_HLEN);
        memcpy(j->tcp, tcp, hlen);
        j->hlen = (uint8_t)hlen;
        j->len = (uint16_t)len;
        j->segments = 1;
        j->closed = (tcp[13] & 0x08u) != 0;
        j->first_us = now_us;
        j->last_us = now_us;
        j->stats.segments++;
        return AWDL_TCP_JOIN_QUEUED;
    }
    if (!j->pbuf)
        return AWDL_TCP_JOIN_RETRY;
    size_t held_hlen = j->hlen;
    if (held_hlen < TCP_MIN_HLEN || held_hlen > sizeof(j->tcp))
        return AWDL_TCP_JOIN_RETRY;
    size_t held_data_len = (size_t)j->len - ETH_HLEN - IP6_HLEN - held_hlen;
    bool can_append = !j->closed &&
        j->segments < AWDL_TCP_JOIN_MAX_SEGMENTS &&
        held_hlen == hlen && j->len + data_len <= AWDL_TCP_JOIN_MAX_PACKET &&
        memcmp(j->eth14, eth14, ETH_HLEN) == 0 &&
        memcmp(j->ip6, ip6, 4) == 0 &&
        memcmp(j->ip6 + 6, ip6 + 6, IP6_HLEN - 6) == 0 &&
        memcmp(j->tcp, tcp, 4) == 0 &&
        rd32be(tcp + 4) ==
            rd32be(j->tcp + 4) + (uint32_t)held_data_len;
    if (!can_append)
        return AWDL_TCP_JOIN_RETRY;
    pbuf_write_at(j->pbuf, ETH_HLEN + IP6_HLEN, tcp, hlen);
    pbuf_write_at(j->pbuf, ETH_HLEN + IP6_HLEN + 4, j->tcp + 4, 4);
    if (!pbuf_append_cached(j, tcp + hlen, data_len))
        return AWDL_TCP_JOIN_RETRY;
    j->len = (uint16_t)(j->len + data_len);
    j->segments++;
    j->closed = (tcp[13] & 0x08u) != 0;
    j->last_us = now_us;
    j->stats.segments++;
    return AWDL_TCP_JOIN_QUEUED;
}

enum awdl_tcp_join_result awdl_tcp_join_offer(struct awdl_tcp_join *j,
                                              const uint8_t *eth, size_t len,
                                              uint64_t now_us)
{
    if (!j || !eth)
        return AWDL_TCP_JOIN_DIRECT;
    if (len < ETH_HLEN) {
        j->stats.offered++;
        j->stats.direct++;
        return AWDL_TCP_JOIN_DIRECT;
    }
    return join_offer_parts_impl(j, eth, eth + ETH_HLEN, len - ETH_HLEN,
                                 now_us);
}

enum awdl_tcp_join_result awdl_tcp_join_offer_parts(
    struct awdl_tcp_join *j, const uint8_t eth14[14],
    const uint8_t *body, size_t body_len, uint64_t now_us)
{
    if (!j || !eth14 || !body)
        return AWDL_TCP_JOIN_DIRECT;
    return join_offer_parts_impl(j, eth14, body, body_len, now_us);
}

bool awdl_tcp_join_ready(const struct awdl_tcp_join *j, uint64_t now_us,
                         uint64_t quiet_us, uint64_t max_hold_us)
{
    if (!j || !j->len)
        return false;
    if (j->closed || j->segments >= AWDL_TCP_JOIN_MAX_SEGMENTS)
        return true;
    if (quiet_us == 0)
        return true;
    if (now_us < j->last_us)
        return true;
    if (now_us - j->last_us >= quiet_us)
        return true;
    if (max_hold_us && now_us >= j->first_us &&
        now_us - j->first_us >= max_hold_us)
        return true;
    return false;
}

struct pbuf *awdl_tcp_join_finish(struct awdl_tcp_join *j, uint64_t now_us,
                                  uint64_t quiet_us, uint64_t max_hold_us,
                                  int *len_out)
{
    if (len_out)
        *len_out = 0;
    if (!j || !j->len || !j->pbuf)
        return NULL;
    if (!awdl_tcp_join_ready(j, now_us, quiet_us, max_hold_us))
        return NULL;
    uint8_t ip6len[2];
    uint16_t tcp_len = (uint16_t)(j->len - ETH_HLEN - IP6_HLEN);
    wr16be(ip6len, tcp_len);
    pbuf_write_at(j->pbuf, ETH_HLEN + 4, ip6len, sizeof(ip6len));
    /* lwIP receives with CHECKSUM_CHECK_TCP=0; clear the stale first-segment
     * checksum field instead of rescanning 90 MB per upload. */
    static const uint8_t zero_csum[2] = {0, 0};
    pbuf_write_at(j->pbuf, ETH_HLEN + IP6_HLEN + 16, zero_csum,
                  sizeof(zero_csum));
    if (j->closed)
        j->stats.flush_closed++;
    else if (j->segments >= AWDL_TCP_JOIN_MAX_SEGMENTS)
        j->stats.flush_full++;
    else
        j->stats.flush_forced++;
    j->stats.packets++;
    j->stats.joined_segments += j->segments > 0 ? j->segments - 1 : 0;
    int out = j->len;
    struct pbuf *p = j->pbuf;
    j->pbuf = NULL;
    pbuf_realloc(p, (u16_t)out);
    awdl_tcp_join_reset(j);
    if (len_out)
        *len_out = out;
    return p;
}
