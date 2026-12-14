#include "opendrop.h"

static struct {
    struct opendrop_config cfg;
    struct opendrop_callbacks cb;
    int running;
} g_opendrop;

int opendrop_init(const struct opendrop_config *cfg, const struct opendrop_callbacks *cb)
{
    if (!cfg || !cfg->device_name || !cfg->save_dir)
        return -1;
    g_opendrop.cfg = *cfg;
    if (cb)
        g_opendrop.cb = *cb;
    g_opendrop.running = 0;
    return 0;
}

int opendrop_start(void)
{
    g_opendrop.running = 1;
    return 0;
}

int opendrop_stop(void)
{
    g_opendrop.running = 0;
    return 0;
}

int opendrop_poll(void)
{
    return g_opendrop.running ? 0 : -1;
}
