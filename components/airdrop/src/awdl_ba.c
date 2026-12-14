#include "awdl_ba.h"

#include <string.h>

static uint8_t crc8(const uint8_t *p, size_t n)
{
    uint8_t crc = 0;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++)
            crc = (uint8_t)((crc & 0x80) ? (crc << 1) ^ 0x07 : crc << 1);
    }
    return crc;
}

void awdl_ba_init(struct awdl_ba_session *ba, uint16_t start_seq)
{
    if (!ba)
        return;
    memset(ba, 0, sizeof(*ba));
    ba->start_seq = start_seq;
    ba->next_seq = start_seq;
    ba->active = true;
}

void awdl_ba_reset(struct awdl_ba_session *ba)
{
    if (!ba)
        return;
    memset(ba, 0, sizeof(*ba));
}

int awdl_ba_mark(struct awdl_ba_session *ba, uint16_t seq)
{
    if (!ba || !ba->active)
        return -1;
    int16_t diff = (int16_t)(seq - ba->next_seq);
    if (diff < 0 || diff >= AWDL_BA_WINDOW)
        return -1;
    ba->received |= (uint64_t)1 << diff;
    return 0;
}

int awdl_ba_ready(const struct awdl_ba_session *ba, uint16_t *out, int max)
{
    if (!ba || !ba->active || !out || max <= 0)
        return 0;
    int n = 0;
    while (n < max && n < AWDL_BA_WINDOW) {
        if (!(ba->received & ((uint64_t)1 << n)))
            break;
        out[n] = (uint16_t)(ba->next_seq + n);
        n++;
    }
    return n;
}

int awdl_ba_advance(struct awdl_ba_session *ba, uint16_t *out, int max)
{
    int n = awdl_ba_ready(ba, out, max);
    if (n <= 0)
        return n;
    if (n >= AWDL_BA_WINDOW) {
        ba->received = 0;
    } else {
        ba->received >>= n;
    }
    ba->next_seq = (uint16_t)(ba->next_seq + n);
    ba->start_seq = ba->next_seq;
    return n;
}

size_t awdl_ampdu_pack(const struct awdl_mpdu *mpdu, int count,
                       uint8_t *out, size_t cap)
{
    if (!mpdu || count <= 0 || !out)
        return 0;
    size_t p = 0;
    for (int i = 0; i < count; i++) {
        if (!mpdu[i].data || !mpdu[i].len || mpdu[i].len > 0x0fff)
            return 0;
        size_t need = 4 + mpdu[i].len;
        size_t padded = (need + 3) & ~(size_t)3;
        if (p + padded > cap)
            return 0;
        out[p] = 0x4e;
        out[p + 1] = (uint8_t)(mpdu[i].len & 0xff);
        out[p + 2] = (uint8_t)(mpdu[i].len >> 8);
        out[p + 3] = crc8(&out[p], 3);
        memcpy(&out[p + 4], mpdu[i].data, mpdu[i].len);
        memset(&out[p + need], 0, padded - need);
        p += padded;
    }
    return p;
}

int awdl_ampdu_unpack(const uint8_t *in, size_t len,
                      struct awdl_mpdu *out, int max)
{
    if (!in || !out || max <= 0)
        return -1;
    size_t p = 0;
    int n = 0;
    while (p + 4 <= len && n < max) {
        if (in[p] != 0x4e)
            break;
        uint16_t mlen = (uint16_t)(in[p + 1] | (in[p + 2] << 8));
        if (crc8(&in[p], 3) != in[p + 3])
            return -1;
        size_t need = 4 + mlen;
        size_t padded = (need + 3) & ~(size_t)3;
        if (p + padded > len)
            return -1;
        out[n].data = &in[p + 4];
        out[n].len = mlen;
        n++;
        p += padded;
    }
    return n;
}
