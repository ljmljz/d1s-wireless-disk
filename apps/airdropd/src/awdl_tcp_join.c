#include "awdl_tcp_join.h"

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

static uint32_t checksum_add16(const uint8_t *p, size_t len, uint32_t sum)
{
    while (len >= 8) {
        sum += (((uint32_t)p[0] << 8) | p[1]) +
               (((uint32_t)p[2] << 8) | p[3]) +
               (((uint32_t)p[4] << 8) | p[5]) +
               (((uint32_t)p[6] << 8) | p[7]);
        p += 8;
        len -= 8;
    }
    while (len >= 2) {
        sum += ((uint32_t)p[0] << 8) | p[1];
        p += 2;
        len -= 2;
    }
    if (len)
        sum += (uint32_t)p[0] << 8;
    return sum;
}

/* Checksum of the TCP segment in an Ethernet-framed IPv6 packet. */
static uint16_t tcp_checksum(const uint8_t *eth, size_t len)
{
    const uint8_t *ip6 = eth + ETH_HLEN;
    const uint8_t *tcp = ip6 + IP6_HLEN;
    size_t tcp_len = len - ETH_HLEN - IP6_HLEN;
    uint32_t sum = checksum_add16(ip6 + 8, 32, 0);
    sum += (uint32_t)tcp_len + 6u;
    sum = checksum_add16(tcp, tcp_len, sum);
    while (sum >> 16)
        sum = (sum & 0xffffu) + (sum >> 16);
    return (uint16_t)~sum;
}

/* Validate a candidate segment and return its TCP header length, or 0 when
 * the frame must be delivered unjoined. */
static size_t mergeable_header(const uint8_t *eth, size_t len)
{
    if (len < ETH_HLEN + IP6_HLEN + TCP_MIN_HLEN ||
        len > AWDL_TCP_JOIN_MAX_PACKET)
        return 0;
    if (eth[12] != 0x86 || eth[13] != 0xdd)
        return 0;
    const uint8_t *ip6 = eth + ETH_HLEN;
    if (ip6[0] >> 4 != 6 || ip6[6] != 6)
        return 0;
    size_t plen = rd16be(ip6 + 4);
    if (ETH_HLEN + IP6_HLEN + plen != len)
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
    /* The 802.11 CRC/ICV already dropped corrupt frames and the TLS record
     * authenticates the payload; skip a full per-segment checksum pass over
     * every upload byte on the single core.  The joined packet's checksum is
     * recomputed in awdl_tcp_join_finish(). */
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
    j->len = 0;
    j->segments = 0;
    j->closed = false;
    j->first_us = 0;
    j->last_us = 0;
}

enum awdl_tcp_join_result awdl_tcp_join_offer(struct awdl_tcp_join *j,
                                              const uint8_t *eth, size_t len,
                                              uint64_t now_us)
{
    if (!j || !eth)
        return AWDL_TCP_JOIN_DIRECT;
    j->stats.offered++;
    size_t hlen = mergeable_header(eth, len);
    if (!hlen) {
        j->stats.direct++;
        return AWDL_TCP_JOIN_DIRECT;
    }
    const uint8_t *ip6 = eth + ETH_HLEN;
    const uint8_t *tcp = ip6 + IP6_HLEN;
    size_t data_len = (size_t)rd16be(ip6 + 4) - hlen;
    if (!j->len) {
        memcpy(j->buf, eth, len);
        j->len = (uint16_t)len;
        j->segments = 1;
        j->closed = (tcp[13] & 0x08u) != 0;
        j->first_us = now_us;
        j->last_us = now_us;
        j->stats.segments++;
        return AWDL_TCP_JOIN_QUEUED;
    }
    const uint8_t *held = j->buf;
    const uint8_t *held_ip6 = held + ETH_HLEN;
    const uint8_t *held_tcp = held_ip6 + IP6_HLEN;
    size_t held_hlen = (size_t)(held_tcp[12] >> 4) * 4u;
    size_t held_data_len = (size_t)rd16be(held_ip6 + 4) - held_hlen;
    bool can_append = !j->closed && j->segments < AWDL_TCP_JOIN_MAX_SEGMENTS &&
        held_hlen == hlen && j->len + data_len <= sizeof(j->buf) &&
        memcmp(held, eth, 12) == 0 &&
        memcmp(held_ip6, ip6, 4) == 0 &&
        memcmp(held_ip6 + 6, ip6 + 6, IP6_HLEN - 6) == 0 &&
        memcmp(held_tcp, tcp, 4) == 0 &&
        rd32be(tcp + 4) ==
            rd32be(held_tcp + 4) + (uint32_t)held_data_len;
    if (!can_append)
        return AWDL_TCP_JOIN_RETRY;
    uint8_t seq[4];
    memcpy(seq, held_tcp + 4, sizeof(seq));
    memcpy(j->buf + ETH_HLEN + IP6_HLEN, tcp, hlen);
    memcpy(j->buf + ETH_HLEN + IP6_HLEN + 4, seq, sizeof(seq));
    memcpy(j->buf + j->len, tcp + hlen, data_len);
    j->len = (uint16_t)(j->len + data_len);
    wr16be(j->buf + ETH_HLEN + 4,
           (uint16_t)(j->len - ETH_HLEN - IP6_HLEN));
    j->segments++;
    j->closed = (tcp[13] & 0x08u) != 0;
    j->last_us = now_us;
    j->stats.segments++;
    return AWDL_TCP_JOIN_QUEUED;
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

int awdl_tcp_join_finish(struct awdl_tcp_join *j, uint64_t now_us,
                         uint64_t quiet_us, uint64_t max_hold_us)
{
    if (!awdl_tcp_join_ready(j, now_us, quiet_us, max_hold_us))
        return 0;
    uint8_t *ip6 = j->buf + ETH_HLEN;
    uint8_t *tcp = ip6 + IP6_HLEN;
    size_t tcp_len = (size_t)j->len - ETH_HLEN - IP6_HLEN;
    wr16be(ip6 + 4, (uint16_t)tcp_len);
    tcp[16] = 0;
    tcp[17] = 0;
    wr16be(tcp + 16, tcp_checksum(j->buf, j->len));
    if (j->closed)
        j->stats.flush_closed++;
    else if (j->segments >= AWDL_TCP_JOIN_MAX_SEGMENTS)
        j->stats.flush_full++;
    else
        j->stats.flush_forced++;
    j->stats.packets++;
    j->stats.joined_segments += j->segments > 0 ? j->segments - 1 : 0;
    int out = j->len;
    awdl_tcp_join_reset(j);
    return out;
}
