#ifndef AWDL_WINDOW_H
#define AWDL_WINDOW_H

#include <stdint.h>
#include <stdbool.h>

#define AWDL_TU_US 1024
#define AWDL_TU_PER_AW 16
#define AWDL_AW_PER_AWC 64
#define AWDL_AW_US (AWDL_TU_US * AWDL_TU_PER_AW)
#define AWDL_AWC_US (AWDL_AW_US * AWDL_AW_PER_AWC)
#define AWDL_SLOTS 16
#define AWDL_SLOT_US (4 * AWDL_AW_US)
#define AWDL_WIN_LEAD_US 1000
#define AWDL_WIN_GUARD_US 12000

#define AWDL_BSSID_BYTES {0x00, 0x25, 0x00, 0xff, 0x94, 0x73}
#define AWDL_APPLE_VENDOR_BYTES {0x7f, 0x00, 0x17, 0xf2}
#define AWDL_PROBE_CHANNEL 6

struct awdl_window {
    uint16_t mask;
    int64_t lead_us;
    int64_t guard_us;
};

static inline void awdl_window_init(struct awdl_window *w, uint16_t mask)
{
    w->mask = mask;
    w->lead_us = AWDL_WIN_LEAD_US;
    w->guard_us = AWDL_WIN_GUARD_US;
}

static inline bool awdl_window_open_at(const struct awdl_window *w, int64_t phase)
{
    if (!w->mask || phase < 0 || phase >= AWDL_AWC_US)
        return false;
    int s = (int)(phase / AWDL_SLOT_US);
    if (s < 0 || s >= AWDL_SLOTS)
        return false;
    if (!(w->mask & (uint16_t)(1u << s)))
        return false;
    int64_t into = phase - (int64_t)s * AWDL_SLOT_US;
    bool prev6 = (w->mask & (uint16_t)(1u << ((s + AWDL_SLOTS - 1) & (AWDL_SLOTS - 1)))) != 0;
    bool next6 = (w->mask & (uint16_t)(1u << ((s + 1) & (AWDL_SLOTS - 1)))) != 0;
    if (!prev6 && into < w->lead_us)
        return false;
    if (!next6 && into >= AWDL_SLOT_US - w->guard_us)
        return false;
    return true;
}

static inline int64_t awdl_window_next_at(const struct awdl_window *w, int64_t phase)
{
    if (!w->mask || phase < 0 || phase >= AWDL_AWC_US)
        return AWDL_AWC_US;
    if (awdl_window_open_at(w, phase))
        return 0;
    int64_t best = AWDL_AWC_US;
    for (int k = 0; k < AWDL_SLOTS; k++) {
        if (!(w->mask & (uint16_t)(1u << k)))
            continue;
        if (w->mask & (uint16_t)(1u << ((k + AWDL_SLOTS - 1) & (AWDL_SLOTS - 1))))
            continue;
        int64_t d = ((int64_t)k * AWDL_SLOT_US + w->lead_us) - phase;
        if (d <= 0)
            d += AWDL_AWC_US;
        if (d < best)
            best = d;
    }
    return best;
}

static inline uint16_t awdl_chanseq_mask_of(const uint8_t slot[AWDL_SLOTS], uint8_t channel)
{
    uint16_t m = 0;
    for (int i = 0; i < AWDL_SLOTS; i++)
        if (slot[i] == channel)
            m |= (uint16_t)(1u << i);
    return m;
}

static inline int awdl_chanseq_first_of(const uint8_t slot[AWDL_SLOTS], uint8_t channel)
{
    for (int i = 0; i < AWDL_SLOTS; i++)
        if (slot[i] == channel)
            return i;
    return -1;
}

#endif
