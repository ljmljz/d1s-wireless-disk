#include <stdio.h>
#include <string.h>

#include "airdrop.h"
#include "airdrop_mdns.h"
#include "platform.h"
#include "webui.h"

static int webui_get_peers(struct webui_peer *out, int max)
{
    struct airdrop_mdns_peer peers[WEBUI_MAX_PEERS];
    int n = airdrop_mdns_get_peers(peers, WEBUI_MAX_PEERS);
    if (n > max)
        n = max;
    for (int i = 0; i < n; i++) {
        memcpy(out[i].addr, peers[i].addr, 6);
        snprintf(out[i].name, sizeof(out[i].name), "%s", peers[i].instance);
        out[i].port = peers[i].port ? peers[i].port : 8771;
        out[i].rssi = 0;
    }
    return n;
}

static int webui_on_send(const uint8_t peer[6], const char *name,
                         const void *data, size_t len)
{
    return airdrop_send_file(peer, 8771, name, data, len);
}

static const struct webui_callbacks k_webui_cb = {
    .get_peers = webui_get_peers,
    .on_send = webui_on_send,
};

static int airdropd_run(const struct airdrop_config *cfg)
{
    const struct opendrop_transport_ops *transport = platform_airdrop_transport();
    if (transport)
        (void)airdrop_set_transport(transport);
    if (airdrop_init(cfg) != 0)
        return 1;
    if (airdrop_start() != 0)
        return 1;
    (void)webui_init(&k_webui_cb);
    struct webui_server web = { .fd = -1, .port = 0 };
    (void)webui_server_start(&web, 8080);

    for (;;) {
        airdrop_poll();
        if (web.fd >= 0)
            (void)webui_server_poll(&web);
        platform_sleep_ms(100);
    }
}

int main(void)
{
    struct airdrop_config cfg = {
        .device_name = "D1s Wireless Disk",
        .save_dir = "/mnt/airdrop",
        .max_file_mb = 256,
        .allow_everyone = true,
        .enable_send = false,
    };

    return airdropd_run(&cfg);
}
