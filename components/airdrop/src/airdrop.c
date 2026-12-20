#include "airdrop.h"
#include "airdrop_ble.h"
#include "awdl.h"
#include "awdl_frame.h"
#include "opendrop.h"
#include "airdrop_mdns.h"

#include <stdio.h>
#include <string.h>

static int g_verbose;

void airdrop_set_verbose(bool on)
{
    g_verbose = on ? 1 : 0;
}

static struct {
    struct airdrop_config cfg;
    struct airdrop_stats stats;
    airdrop_state_t state;
    const struct awdl_radio_ops *radio;
    const struct bt_hci_ops *bt;
    const struct opendrop_transport_ops *transport;
    int awdl_ready;
    int awdl_running;
    int bt_active;
    int opendrop_ready;
    int mdns_ready;
} g_airdrop;

static void on_peer_added(const struct awdl_peer *peer)
{
    (void)peer;
    g_airdrop.stats.peers_seen++;
}

static void on_peer_removed(const uint8_t addr[AWDL_ETH_ALEN])
{
    (void)addr;
}

static void on_frame(const void *frame, uint32_t len, int8_t rssi)
{
    (void)rssi;
    struct awdl_frame_info info;
    if (!awdl_frame_parse(frame, len, &info))
        return;
    if (info.has_service)
        airdrop_mdns_note_peer(info.src, info.instance, 8770);
    if (info.is_data)
        opendrop_handle_awdl_data(info.src, info.payload, info.payload_len);
}

static int on_discover(const uint8_t *peer, const char *name)
{
    (void)peer;
    if (g_verbose)
        fprintf(stderr, "[airdrop] /Discover from peer (%s)\n", name ? name : "");
    return 0;
}

static int on_ask(const uint8_t *peer, const char *filename, uint64_t size)
{
    (void)peer;
    if (g_verbose)
        fprintf(stderr, "[airdrop] /Ask file=\"%s\" size=%llu\n",
                filename ? filename : "", (unsigned long long)size);
    g_airdrop.state = AIRDROP_STATE_RECEIVING;
    return 0;
}

static int on_upload(const uint8_t *peer, const char *filename,
                     const void *data, uint32_t len)
{
    (void)peer;
    (void)data;
    if (g_verbose)
        fprintf(stderr, "[airdrop] /Upload file=\"%s\" chunk=%u\n",
                filename ? filename : "", len);
    g_airdrop.stats.bytes_received += len;
    return 0;
}

static void on_done(const uint8_t *peer, const char *filename, int status)
{
    (void)peer;
    if (g_verbose)
        fprintf(stderr, "[airdrop] done file=\"%s\" status=%d\n",
                filename ? filename : "", status);
    if (status == 0)
        g_airdrop.stats.transfers_ok++;
    else
        g_airdrop.stats.transfers_failed++;
    if (g_airdrop.state == AIRDROP_STATE_RECEIVING)
        g_airdrop.state = AIRDROP_STATE_ADVERTISING;
}

static const struct opendrop_callbacks g_opendrop_cb = {
    .on_discover = on_discover,
    .on_ask = on_ask,
    .on_upload = on_upload,
    .on_done = on_done,
};

static const struct awdl_peer_ops g_peer_ops = {
    .on_peer_added = on_peer_added,
    .on_peer_removed = on_peer_removed,
    .on_frame = on_frame,
};

int airdrop_set_radio(const struct awdl_radio_ops *radio)
{
    g_airdrop.radio = radio;
    return 0;
}

int airdrop_set_bt(const struct bt_hci_ops *hci)
{
    g_airdrop.bt = hci;
    return 0;
}

int airdrop_set_transport(const struct opendrop_transport_ops *transport)
{
    g_airdrop.transport = transport;
    return 0;
}

int airdrop_init(const struct airdrop_config *cfg)
{
    if (!cfg || !cfg->device_name || !cfg->save_dir)
        return -1;

    g_airdrop.cfg = *cfg;
    g_airdrop.state = AIRDROP_STATE_IDLE;
    g_airdrop.awdl_ready = 0;
    g_airdrop.awdl_running = 0;
    g_airdrop.bt_active = 0;
    g_airdrop.opendrop_ready = 0;
    g_airdrop.mdns_ready = 0;
    return 0;
}

static int start_awdl(void)
{
    if (g_airdrop.awdl_running)
        return 0;
    if (awdl_start() != 0)
        return -1;
    g_airdrop.awdl_running = 1;
    return 0;
}

static void stop_awdl(void)
{
    if (g_airdrop.awdl_running) {
        awdl_stop();
        g_airdrop.awdl_running = 0;
    }
}

int airdrop_start(void)
{
    struct opendrop_config ocfg;

    if (g_airdrop.state == AIRDROP_STATE_ADVERTISING)
        return 0;

    g_airdrop.state = AIRDROP_STATE_STARTING;

    if (awdl_init(g_airdrop.radio, &g_peer_ops) != 0) {
        g_airdrop.state = AIRDROP_STATE_ERROR;
        return -1;
    }
    g_airdrop.awdl_ready = 1;

    ocfg.device_name = g_airdrop.cfg.device_name;
    ocfg.save_dir = g_airdrop.cfg.save_dir;
    ocfg.max_file_mb = g_airdrop.cfg.max_file_mb;

    if (opendrop_init(&ocfg, &g_opendrop_cb) != 0) {
        g_airdrop.state = AIRDROP_STATE_ERROR;
        return -1;
    }
    g_airdrop.opendrop_ready = 1;

    uint16_t port = g_airdrop.cfg.port ? g_airdrop.cfg.port : 8771;
    if (airdrop_mdns_init(g_airdrop.cfg.device_name, port) != 0 ||
        airdrop_mdns_start() != 0) {
        g_airdrop.state = AIRDROP_STATE_ERROR;
        return -1;
    }
    g_airdrop.mdns_ready = 1;

    if (opendrop_start() != 0) {
        g_airdrop.state = AIRDROP_STATE_ERROR;
        return -1;
    }

    if (g_airdrop.bt) {
        struct airdrop_ble_config bcfg = {
            .advertise_ms = 120000,
            .watch_ms = 0,
            .scan = true, /* temporary coexistence/diagnostic probe */
            .continuous = true,
        };
        if (airdrop_ble_init(g_airdrop.bt, &bcfg) == 0 &&
            airdrop_ble_start() == 0) {
            g_airdrop.bt_active = 1;
        }
    }
    if (start_awdl() != 0) {
        g_airdrop.state = AIRDROP_STATE_ERROR;
        return -1;
    }

    g_airdrop.state = AIRDROP_STATE_ADVERTISING;
    return 0;
}

int airdrop_stop(void)
{
    stop_awdl();
    if (g_airdrop.bt_active) {
        airdrop_ble_stop();
        g_airdrop.bt_active = 0;
    }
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

    if (g_airdrop.bt_active) {
        int ev = airdrop_ble_poll();
        if (ev == 1) {
            (void)start_awdl();
        } else if (ev == 2) {
            stop_awdl();
        }
    }
    if (g_airdrop.awdl_ready && g_airdrop.awdl_running)
        rc |= awdl_poll();
    if (g_airdrop.mdns_ready)
        rc |= airdrop_mdns_poll();
    if (g_airdrop.opendrop_ready)
        rc |= opendrop_poll();
    return rc;
}

int airdrop_send_file(const uint8_t peer[6], uint16_t port, const char *name,
                      const void *data, size_t len)
{
    if (!peer || !name || (!data && len) || !g_airdrop.transport)
        return -1;
    enum opendrop_send_result res = OPENDROP_SEND_FAILED;
    int rc = opendrop_client_send_file(peer, port,
                                       g_airdrop.cfg.device_name, name,
                                       data, len, g_airdrop.transport, &res);
    if (rc == 0) {
        g_airdrop.stats.transfers_sent++;
        g_airdrop.stats.bytes_sent += len;
        return 0;
    }
    if (res != OPENDROP_SEND_DECLINED)
        g_airdrop.stats.transfers_failed++;
    return -1;
}

int airdrop_send_file_path(const uint8_t peer[6], uint16_t port,
                           const char *name, const char *path, uint64_t size)
{
    if (!peer || !name || !path || !g_airdrop.transport)
        return -1;
    enum opendrop_send_result res = OPENDROP_SEND_FAILED;
    int rc = opendrop_client_send_path(peer, port,
                                       g_airdrop.cfg.device_name, name, path,
                                       size, g_airdrop.transport, &res);
    if (rc == 0) {
        g_airdrop.stats.transfers_sent++;
        g_airdrop.stats.bytes_sent += size;
        return 0;
    }
    if (res != OPENDROP_SEND_DECLINED)
        g_airdrop.stats.transfers_failed++;
    return -1;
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
