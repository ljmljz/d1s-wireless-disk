#ifndef AIRDROP_FAST_COPY_H
#define AIRDROP_FAST_COPY_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The Melis newlib memcpy only uses its fast 72-byte word/register-pair loop
 * when source and destination have the same alignment mod 8.  Network frame
 * payloads are almost always misaligned relative to a ring slot or pbuf
 * payload, which dropped every 2-4 KiB copy into a byte loop.  This helper
 * handles a destination-aligned word copy for the common misaligned case
 * without doing unaligned word accesses. */
static inline void airdrop_fast_copy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (n < 16 || ((((uintptr_t)d) ^ ((uintptr_t)s)) & 7u) == 0) {
        memcpy(dst, src, n);
        return;
    }
    while (n && (((uintptr_t)d) & 7u)) {
        *d++ = *s++;
        n--;
    }
    if (n >= 16) {
        uintptr_t sa = ((uintptr_t)s) & ~(uintptr_t)7u;
        unsigned sh = (unsigned)(((uintptr_t)s) & 7u);
        if (sh) {
            const unsigned rsh = sh * 8u;
            const unsigned lsh = (8u - sh) * 8u;
            uint64_t prev;
            __builtin_memcpy(&prev, (const void *)sa, sizeof(prev));
            while (n >= 16) {
                uint64_t next;
                __builtin_memcpy(&next, (const void *)(sa + 8), sizeof(next));
                uint64_t v = (prev >> rsh) | (next << lsh);
                __builtin_memcpy(d, &v, sizeof(v));
                prev = next;
                sa += 8;
                d += 8;
                s += 8;
                n -= 8;
            }
        }
    }
    if (n) {
        while (n--)
            *d++ = *s++;
    }
}

#endif
