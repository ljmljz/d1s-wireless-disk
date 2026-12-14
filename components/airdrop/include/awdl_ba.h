#ifndef AWDL_BA_H
#define AWDL_BA_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AWDL_BA_WINDOW 64

struct awdl_ba_session {
    uint16_t start_seq;
    uint16_t next_seq;
    uint64_t received;
    bool active;
};

struct awdl_mpdu {
    const uint8_t *data;
    uint16_t len;
};

void awdl_ba_init(struct awdl_ba_session *ba, uint16_t start_seq);
void awdl_ba_reset(struct awdl_ba_session *ba);
int awdl_ba_mark(struct awdl_ba_session *ba, uint16_t seq);
int awdl_ba_ready(const struct awdl_ba_session *ba, uint16_t *out, int max);
int awdl_ba_advance(struct awdl_ba_session *ba, uint16_t *out, int max);
size_t awdl_ampdu_pack(const struct awdl_mpdu *mpdu, int count,
                       uint8_t *out, size_t cap);
int awdl_ampdu_unpack(const uint8_t *in, size_t len,
                      struct awdl_mpdu *out, int max);

#ifdef __cplusplus
}
#endif

#endif
