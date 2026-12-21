#include "awdl_tcp_join.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint16_t rd16be(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static void wr16be(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static uint32_t csum(const uint8_t *p, size_t len, uint32_t sum)
{
    while (len >= 2) {
        sum += ((uint32_t)p[0] << 8) | p[1];
        p += 2;
        len -= 2;
    }
    if (len)
        sum += (uint32_t)p[0] << 8;
    return sum;
}

static void fix_checksum(uint8_t *eth, size_t len)
{
    uint8_t *ip6 = eth + 14;
    uint8_t *tcp = ip6 + 40;
    size_t tcp_len = len - 54;
    uint32_t sum = csum(ip6 + 8, 32, 0) + (uint32_t)tcp_len + 6;
    tcp[16] = tcp[17] = 0;
    sum = csum(tcp, tcp_len, sum);
    while (sum >> 16)
        sum = (sum & 0xffffu) + (sum >> 16);
    wr16be(tcp + 16, (uint16_t)~sum);
}

static size_t make_seg(uint8_t *eth, uint32_t seq, const uint8_t *data,
                       size_t dlen, bool psh)
{
    memset(eth, 0, 14 + 40 + 32 + dlen);
    eth[0] = 0x02; eth[1] = 0x00; eth[2] = 0; eth[3] = 0;
    eth[4] = 0; eth[5] = 1;
    eth[6] = 0x22; eth[7] = 0x60; eth[8] = 0x1d; eth[9] = 0xb1;
    eth[10] = 0x18; eth[11] = 0xd1;
    eth[12] = 0x86; eth[13] = 0xdd;
    uint8_t *ip6 = eth + 14;
    ip6[0] = 0x60;
    wr16be(ip6 + 4, (uint16_t)(32 + dlen));
    ip6[6] = 6;
    ip6[7] = 64;
    ip6[8] = 0xfe; ip6[9] = 0x80;
    ip6[24] = 0xfe; ip6[25] = 0x80;
    memcpy(ip6 + 32, eth + 6, 6);
    uint8_t *tcp = ip6 + 40;
    tcp[0] = 0x1f; tcp[1] = 0x90; /* 8080 */
    tcp[2] = 0x22; tcp[3] = 0x33; /* 8755 */
    tcp[4] = (uint8_t)(seq >> 24);
    tcp[5] = (uint8_t)(seq >> 16);
    tcp[6] = (uint8_t)(seq >> 8);
    tcp[7] = (uint8_t)seq;
    tcp[12] = (uint8_t)((32 / 4) << 4); /* 20 + 12 bytes options */
    tcp[13] = (uint8_t)(0x10 | (psh ? 0x08 : 0));
    wr16be(tcp + 14, 1022000 >> 4);
    tcp[20] = 1; tcp[21] = 1; /* NOP NOP */
    tcp[22] = 8; tcp[23] = 10; /* timestamp option */
    tcp[24] = 0x11; tcp[25] = 0x22; tcp[26] = 0x33; tcp[27] = 0x44;
    tcp[28] = 0x55; tcp[29] = 0x66; tcp[30] = 0x77; tcp[31] = 0x88;
    memcpy(tcp + 32, data, dlen);
    size_t len = 54 + 32 + dlen;
    fix_checksum(eth, len);
    return len;
}

int main(void)
{
    uint8_t a[2048], b[2048], c[2048];
    uint8_t d1[100], d2[200], d3[300];
    for (size_t i = 0; i < sizeof(d1); i++) d1[i] = (uint8_t)(i + 1);
    for (size_t i = 0; i < sizeof(d2); i++) d2[i] = (uint8_t)(i + 17);
    for (size_t i = 0; i < sizeof(d3); i++) d3[i] = (uint8_t)(i + 33);
    size_t la = make_seg(a, 1000, d1, sizeof(d1), false);
    size_t lb = make_seg(b, 1100, d2, sizeof(d2), false);
    size_t lc = make_seg(c, 1300, d3, sizeof(d3), true);

    struct awdl_tcp_join j;
    awdl_tcp_join_init(&j);
    assert(awdl_tcp_join_offer(&j, a, la, 100) == AWDL_TCP_JOIN_QUEUED);
    assert(!awdl_tcp_join_ready(&j, 100, 400, 3000));
    assert(awdl_tcp_join_offer(&j, b, lb, 110) == AWDL_TCP_JOIN_QUEUED);
    assert(awdl_tcp_join_offer(&j, c, lc, 120) == AWDL_TCP_JOIN_QUEUED);
    assert(j.closed);
    int n = awdl_tcp_join_finish(&j, 120, 400, 3000);
    assert(n == (int)(54 + 32 + sizeof(d1) + sizeof(d2) + sizeof(d3)));
    assert(j.len == 0);
    /* Verify IPv6 payload length and TCP checksum of the joined frame. */
    uint8_t *ip6 = j.buf + 14;
    uint8_t *tcp = ip6 + 40;
    assert(rd16be(ip6 + 4) == 32 + sizeof(d1) + sizeof(d2) + sizeof(d3));
    uint32_t seq = ((uint32_t)tcp[4] << 24) | ((uint32_t)tcp[5] << 16) |
                   ((uint32_t)tcp[6] << 8) | tcp[7];
    assert(seq == 1000);
    uint8_t *data = tcp + 32;
    assert(!memcmp(data, d1, sizeof(d1)));
    assert(!memcmp(data + sizeof(d1), d2, sizeof(d2)));
    assert(!memcmp(data + sizeof(d1) + sizeof(d2), d3, sizeof(d3)));
    uint32_t sum = csum(ip6 + 8, 32, 0) +
                   (uint32_t)(n - 54) + 6 +
                   csum(tcp, (size_t)(n - 54), 0);
    while (sum >> 16)
        sum = (sum & 0xffffu) + (sum >> 16);
    assert((uint16_t)~sum == 0);

    /* A sequence gap must force the pending packet out, then start a new one. */
    awdl_tcp_join_init(&j);
    assert(awdl_tcp_join_offer(&j, a, la, 100) == AWDL_TCP_JOIN_QUEUED);
    assert(awdl_tcp_join_offer(&j, b, lb, 110) == AWDL_TCP_JOIN_QUEUED);
    assert(awdl_tcp_join_offer(&j, a, la, 120) == AWDL_TCP_JOIN_RETRY);
    n = awdl_tcp_join_finish(&j, 120, 0, 0);
    assert(n == (int)(54 + 32 + sizeof(d1) + sizeof(d2)));
    assert(awdl_tcp_join_offer(&j, a, la, 125) == AWDL_TCP_JOIN_QUEUED);

    /* Non-TCP data goes DIRECT without being queued. */
    uint8_t raw[64] = {0};
    raw[12] = 0x86; raw[13] = 0xdd;
    awdl_tcp_join_init(&j);
    assert(awdl_tcp_join_offer(&j, raw, sizeof(raw), 1) ==
           AWDL_TCP_JOIN_DIRECT);
    assert(j.len == 0);

    puts("awdl_tcp_join tests passed");
    return 0;
}
