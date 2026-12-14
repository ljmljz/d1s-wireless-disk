#include "airdrop_mdns.h"

static struct {
    const char *name;
    uint16_t port;
    int running;
} g_mdns;

int airdrop_mdns_init(const char *instance_name, uint16_t port)
{
    if (!instance_name || !port)
        return -1;
    g_mdns.name = instance_name;
    g_mdns.port = port;
    g_mdns.running = 0;
    return 0;
}

int airdrop_mdns_start(void)
{
    g_mdns.running = 1;
    return 0;
}

int airdrop_mdns_stop(void)
{
    g_mdns.running = 0;
    return 0;
}

int airdrop_mdns_poll(void)
{
    return g_mdns.running ? 0 : -1;
}
