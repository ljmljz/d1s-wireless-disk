#include "sim_radio.h"

#include <string.h>

static struct sim_radio *g_sim;

static int sim_set_channel(awdl_channel_t chan)
{
    if (!g_sim)
        return -1;
    if (g_sim->channel != chan)
        g_sim->channel_switches++;
    g_sim->channel = chan;
    return 0;
}

static int sim_get_tsf(uint64_t *tsf_us)
{
    if (!g_sim || !tsf_us)
        return -1;
    *tsf_us = g_sim->tsf_us;
    return 0;
}

static int sim_tx_frame(const void *frame, uint32_t len)
{
    if (!g_sim || !frame || len > sizeof(g_sim->last_tx))
        return -1;
    memcpy(g_sim->last_tx, frame, len);
    g_sim->last_len = len;
    g_sim->tx_count++;
    return 0;
}

static int sim_tx_ampdu(const void *ampdu, uint32_t len)
{
    if (!g_sim || !ampdu || len > sizeof(g_sim->last_ampdu))
        return -1;
    memcpy(g_sim->last_ampdu, ampdu, len);
    g_sim->last_ampdu_len = len;
    g_sim->ampdu_count++;
    return 0;
}

static int sim_set_monitor(bool enable)
{
    if (!g_sim)
        return -1;
    g_sim->monitor = enable;
    return 0;
}

static int sim_set_filter(const uint8_t *bssid)
{
    if (!g_sim)
        return -1;
    if (bssid)
        memcpy(g_sim->filter, bssid, 6);
    return 0;
}

void sim_radio_init(struct sim_radio *r, uint64_t tsf_us)
{
    memset(r, 0, sizeof(*r));
    r->tsf_us = tsf_us;
    r->channel = AWDL_CHAN_6;
    r->ops.set_channel = sim_set_channel;
    r->ops.get_tsf = sim_get_tsf;
    r->ops.tx_frame = sim_tx_frame;
    r->ops.set_monitor = sim_set_monitor;
    r->ops.set_filter = sim_set_filter;
    r->ops.tx_ampdu = sim_tx_ampdu;
    g_sim = r;
}

void sim_radio_advance(struct sim_radio *r, uint64_t us)
{
    r->tsf_us += us;
}

const uint8_t *sim_radio_last_tx(struct sim_radio *r, uint32_t *len)
{
    if (len)
        *len = r->last_len;
    return r->last_tx;
}
