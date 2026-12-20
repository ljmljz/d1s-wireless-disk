#ifndef AIRDROP_AWDL_RX_REORDER_H
#define AIRDROP_AWDL_RX_REORDER_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AWDL_RX_REORDER_WINDOW 64
#define AWDL_RX_REORDER_TIDS 8
#define AWDL_RX_REORDER_MAX_FRAME 4096
#define AWDL_RX_REORDER_TIMEOUT_US 50000ULL

struct awdl_rx_meta {
    int8_t rssi;
    uint32_t tsfl;
    uint16_t rate;
    uint8_t bw;
    bool ampdu;
};

typedef void (*awdl_rx_reorder_emit_fn)(const uint8_t *frame, uint32_t len,
                                        const struct awdl_rx_meta *meta,
                                        void *ctx);

struct awdl_rx_reorder_stats {
    uint64_t received;
    uint64_t delivered;
    uint64_t buffered;
    uint64_t duplicates;
    uint64_t timeouts;
    uint64_t missing;      /* total sequence numbers skipped on timeout */
    uint64_t late;
    uint64_t resyncs;
    uint32_t max_gap;      /* largest single timeout gap */
    uint32_t gap_hist[7];  /* timeout gap sizes: 1,2,3,4,5-8,9-16,>16 */
    uint32_t max_depth;
    uint64_t tid_recv[8];
    uint64_t tid_timeouts[8];
    uint8_t session_count;
    uint8_t session_peer[AWDL_RX_REORDER_TIDS][6];
    uint8_t session_tid[AWDL_RX_REORDER_TIDS];
};

void awdl_rx_reorder_reset(void);
void awdl_rx_reorder_set_timeout_us(uint64_t timeout_us);
int awdl_rx_reorder_addba(const uint8_t peer[6], uint8_t tid, uint16_t ssn,
                          uint16_t window, uint64_t now_us);
void awdl_rx_reorder_delba(const uint8_t peer[6], uint8_t tid, uint64_t now_us,
                           awdl_rx_reorder_emit_fn emit, void *ctx);
void awdl_rx_reorder_bar(const uint8_t *frame, uint32_t len, uint64_t now_us,
                         awdl_rx_reorder_emit_fn emit, void *ctx);
int awdl_rx_reorder_process(const uint8_t *frame, uint32_t len,
                            const struct awdl_rx_meta *meta, uint64_t now_us,
                            awdl_rx_reorder_emit_fn emit, void *ctx);
void awdl_rx_reorder_flush(uint64_t now_us, awdl_rx_reorder_emit_fn emit,
                           void *ctx);
void awdl_rx_reorder_get_stats(struct awdl_rx_reorder_stats *out);

#ifdef __cplusplus
}
#endif

#endif
