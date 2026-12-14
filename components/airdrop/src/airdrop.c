#include "airdrop.h"
#include "awdl.h"
#include "opendrop.h"
#include "airdrop_mdns.h"

static struct {
    struct airdrop_config cfg;
    struct airdrop_stats stats;
    airdrop_state_t state;
    int awdl_ready;
    int opendrop_ready;
    int mdns_ready;
} g_airdrop;

int airdrop_init(const struct airdrop_config *cfg)
{
    if (!cfg || !cfg->device_name || !cfg->save_dir)
        return -1;

    g_airdrop.cfg = *cfg;
    g_airdrop.state = AIRDROP_STATE_IDLE;
    g_airdrop.awdl_ready = 0;
    g_airdrop.opendrop_ready = 0;
    g_airdrop.mdns_ready = 0;
    return 0;
}

int airdrop_start(void)
{
    struct opendrop_config ocfg;
    struct opendrop_callbacks cb = { 0 };

    if (g_airdrop.state == AIRDROP_STATE_ADVERTISING)
        return 0;

    g_airdrop.state = AIRDROP_STATE_STARTING;

    ocfg.device_name = g_airdrop.cfg.device_name;
    ocfg.save_dir = g_airdrop.cfg.save_dir;
    ocfg.max_file_mb = g_airdrop.cfg.max_file_mb;

    if (opendrop_init(&ocfg, &cb) != 0) {
        g_airdrop.state = AIRDROP_STATE_ERROR;
        return -1;
    }
    g_airdrop.opendrop_ready = 1;

    if (airdrop_mdns_init(g_airdrop.cfg.device_name, 8771) != 0 ||
        airdrop_mdns_start() != 0) {
        g_airdrop.state = AIRDROP_STATE_ERROR;
        return -1;
    }
    g_airdrop.mdns_ready = 1;

    if (opendrop_start() != 0) {
        g_airdrop.state = AIRDROP_STATE_ERROR;
        return -1;
    }

    g_airdrop.state = AIRDROP_STATE_ADVERTISING;
    return 0;
}

int airdrop_stop(void)
{
    if (g_airdrop.mdns_ready) {
        airdrop_mdns_stop();
        g_airdrop.mdns_ready = 0;
    }
    if (g_airdrop.opendrop_ready) {
        opendrop_stop();
        g_airdrop.opendrop_ready = 0;
    }
    if (g_airdrop.awdl_ready) {
        awdl_stop();
        g_airdrop.awdl_ready = 0;
    }
    g_airdrop.state = AIRDROP_STATE_IDLE;
    return 0;
}

int airdrop_poll(void)
{
    int rc = 0;

    if (g_airdrop.mdns_ready)
        rc |= airdrop_mdns_poll();
    if (g_airdrop.opendrop_ready)
        rc |= opendrop_poll();
    if (g_airdrop.awdl_ready)
        rc |= awdl_poll();
    return rc;
}

airdrop_state_t airdrop_state(void)
{
    return g_airdrop.state;
}

void airdrop_get_stats(struct airdrop_stats *out)
{
    if (out)
        *out = g_airdrop.stats;
}
