#include "awdl.h"

static struct {
    const struct awdl_radio_ops *radio;
    const struct awdl_peer_ops *peers;
    struct awdl_peer cache[16];
    int count;
    int running;
    awdl_channel_t chan;
} g_awdl;

int awdl_init(const struct awdl_radio_ops *radio, const struct awdl_peer_ops *peers)
{
    if (!radio || !radio->set_channel || !radio->tx_frame)
        return -1;
    g_awdl.radio = radio;
    g_awdl.peers = peers;
    g_awdl.count = 0;
    g_awdl.running = 0;
    g_awdl.chan = AWDL_CHAN_6;
    return 0;
}

int awdl_start(void)
{
    if (!g_awdl.radio)
        return -1;
    if (g_awdl.radio->set_monitor && g_awdl.radio->set_monitor(true) != 0)
        return -1;
    g_awdl.running = 1;
    return 0;
}

int awdl_stop(void)
{
    if (g_awdl.running && g_awdl.radio && g_awdl.radio->set_monitor)
        g_awdl.radio->set_monitor(false);
    g_awdl.running = 0;
    return 0;
}

int awdl_poll(void)
{
    return g_awdl.running ? 0 : -1;
}

int awdl_get_peers(struct awdl_peer *out, int max)
{
    int n = g_awdl.count < max ? g_awdl.count : max;
    for (int i = 0; i < n; i++)
        out[i] = g_awdl.cache[i];
    return n;
}
