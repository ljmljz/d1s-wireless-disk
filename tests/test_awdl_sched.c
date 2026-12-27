#include "awdl_sched.h"

#include <stdio.h>

static unsigned le16(const uint8_t *p)
{
    return p[0] | (unsigned)p[1] << 8;
}

static int check_mif(uint8_t channel, bool slave, unsigned elapsed_tu,
                     unsigned remaining)
{
    static const uint8_t master[6] = {2, 0, 0, 0, 0, 1};
    static const uint8_t local[6] = {2, 0, 0, 0, 0, 2};
    const uint32_t start = 0x124u * 16384u;
    uint8_t frame[512];
    if (awdl_sched_init(master, "0123456789ab", channel))
        return 1;
    if (slave) {
        size_t len = awdl_sched_step(start, frame, sizeof(frame));
        if (awdl_sched_init(local, "abcdef012345", channel) ||
            awdl_sched_learn(frame, len, start) != 1)
            return 1;
    }
    size_t len = awdl_sched_step(start + elapsed_tu * 1024u, frame, sizeof(frame));
    if (len < 43 + 73 || frame[30] != 3 || frame[40] != 4 || le16(frame + 41) != 73)
        return 1;
    const uint8_t *sync = frame + 43;
    unsigned seq = 0x124u + elapsed_tu / 16;
    unsigned alignment = slave && channel > 14 ? 0 : seq;
    if (le16(sync + 1) != 64 - elapsed_tu || le16(sync + 15) != remaining ||
        le16(sync + 29) != seq || le16(sync + 31) != alignment) {
        fprintf(stderr, "ch=%u slave=%d +%u TU: dc/rem/seq/ap=%u/%u/%u/%u, "
                "expected %u/%u/%u/%u\n", channel, slave, elapsed_tu,
                le16(sync + 1), le16(sync + 15), le16(sync + 29),
                le16(sync + 31), 64 - elapsed_tu, remaining, seq, alignment);
        return 1;
    }
    return 0;
}

int main(void)
{
    int failures = check_mif(44, true, 8, 8);
    failures += check_mif(149, true, 16, 16);
    failures += check_mif(6, true, 33, 15);
    failures += check_mif(44, false, 48, 16);
    failures += check_mif(44, false, 63, 1);
    if (failures)
        return 1;
    puts("AWDL MIF TLV4: 5 cases passed");
    return 0;
}
