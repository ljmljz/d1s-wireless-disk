#ifndef SIM_RADIO_H
#define SIM_RADIO_H

#include <stdint.h>
#include <stdbool.h>

#include "awdl.h"

struct sim_radio {
    struct awdl_radio_ops ops;
    uint64_t tsf_us;
    awdl_channel_t channel;
    bool monitor;
    uint8_t filter[6];
    uint8_t last_tx[512];
    uint32_t last_len;
    int tx_count;
    uint8_t last_ampdu[8192];
    uint32_t last_ampdu_len;
    int ampdu_count;
    int channel_switches;
};

void sim_radio_init(struct sim_radio *r, uint64_t tsf_us);
void sim_radio_advance(struct sim_radio *r, uint64_t us);
const uint8_t *sim_radio_last_tx(struct sim_radio *r, uint32_t *len);

#endif
