#ifndef AWDL_SCHED_H
#define AWDL_SCHED_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AWDL_SCHED_SLOTS 16
#define AWDL_SCHED_PEERS 4

struct awdl_sched_peer {
    uint8_t mac[6];
    uint8_t root[6];
    uint8_t sync[6];
    uint8_t channels[AWDL_SCHED_SLOTS];
    uint8_t revision;
    uint8_t subtype;
    uint8_t depth;
    uint8_t source_channel;
    uint8_t parts;
    uint8_t country[2];
    uint16_t aw;
    uint16_t period;
    uint16_t down;
    uint32_t counter;
    uint32_t metric;
    uint32_t seen;
    uint32_t sequence_seen;
    uint32_t updated;
    uint32_t phy_tx;
    uint32_t target_tx;
};

int awdl_sched_init(const uint8_t local_mac[6], const char *instance,
                    uint8_t channel);
int awdl_sched_learn(const uint8_t *frame, size_t len, uint32_t now_us);
size_t awdl_sched_step(uint32_t now_us, uint8_t *out, size_t cap);
bool awdl_sched_window_open(uint32_t now_us);
bool awdl_sched_rx_window_slot(uint32_t now_us, int *slot_out);
bool awdl_sched_tx_window_open(uint32_t now_us);
void awdl_sched_set_mif_fast(bool fast);
bool awdl_sched_has_peer(uint32_t now_us);
const uint8_t *awdl_sched_peer_mac(uint32_t now_us);
uint8_t awdl_sched_channel(void);
void awdl_sched_set_channel(uint8_t channel);
void awdl_sched_set_width(uint8_t width_mhz);
void awdl_sched_set_force_master(bool force);
uint8_t awdl_sched_peer_channel(uint32_t now_us);
void awdl_sched_prefer(const uint8_t mac[6]);
int awdl_sched_snapshot(struct awdl_sched_peer *out, int max, uint32_t now_us);
int awdl_sched_rx_slot(uint32_t now_us);
int awdl_sched_peer_slots(uint32_t now_us, uint8_t ch);

#ifdef __cplusplus
}
#endif

#endif
