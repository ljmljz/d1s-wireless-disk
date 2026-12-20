#include "airdrop_ble.h"
#include "bt_ble.h"

#include <stdio.h>
#include <string.h>

static const uint8_t kWakeAdv[AIRDROP_BLE_WAKE_LEN] = {
    0x17,
    0xff, 0x4c, 0x00,
    0x05, 0x12,
    0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00,
    0x01,
    0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00,
    0x00
};

static struct {
    const struct bt_hci_ops *hci;
    struct airdrop_ble_config cfg;
    enum airdrop_ble_phase phase;
    uint32_t t0;
    bool ready;
    bool running;
    bool saw_wake;
    bool have_wake_peer;
    uint8_t wake_peer[6];
} g_ble;

int airdrop_ble_init(const struct bt_hci_ops *hci,
                     const struct airdrop_ble_config *cfg)
{
    if (!hci)
        return -1;
    memset(&g_ble, 0, sizeof(g_ble));
    g_ble.hci = hci;
    if (cfg)
        g_ble.cfg = *cfg;
    if (!g_ble.cfg.advertise_ms)
        g_ble.cfg.advertise_ms = 1000;
    if (!g_ble.cfg.watch_ms)
        g_ble.cfg.watch_ms = 10000;
    if (bt_hci_init(hci) != 0)
        return -1;
    if (bt_ble_init() != 0)
        return -1;
    g_ble.ready = true;
    return 0;
}

size_t airdrop_ble_wake_adv(uint8_t out[AIRDROP_BLE_WAKE_LEN])
{
    if (!out)
        return 0;
    memcpy(out, kWakeAdv, sizeof(kWakeAdv));
    bool any = false;
    for (int i = 0; i < 4; i++)
        any |= g_ble.cfg.apple_id[i] != 0;
    if (any) {
        memcpy(&out[15], g_ble.cfg.apple_id, 4);
        memset(&out[19], 0, 4);
    }
    return sizeof(kWakeAdv);
}

int airdrop_ble_start(void)
{
    if (!g_ble.ready)
        return -1;
    uint8_t adv[AIRDROP_BLE_WAKE_LEN];
    airdrop_ble_wake_adv(adv);
    if (bt_ble_advertise_start(adv, sizeof(adv), 20) != 0)
        return -1;
    if (g_ble.cfg.scan)
        (void)bt_ble_scan_start();
    g_ble.phase = AIRDROP_BLE_WAKING;
    g_ble.t0 = bt_hci_now_ms();
    g_ble.running = true;
    return 0;
}

int airdrop_ble_stop(void)
{
    if (!g_ble.ready)
        return -1;
    (void)bt_ble_advertise_stop();
    (void)bt_ble_scan_stop();
    g_ble.phase = AIRDROP_BLE_OFF;
    g_ble.running = false;
    return 0;
}

int airdrop_ble_poll(void)
{
    if (!g_ble.ready || !g_ble.running)
        return 0;
    if (g_ble.cfg.continuous) {
        /* Diagnostic continuous mode: keep the BLE wake adv running but also
         * poll the throttled HCI event queue and log nearby advertisers. This
         * proves whether the controller's own adv is on air when scan+adv
         * run together, and whether the BT RF receive path hears anything. */
        static uint32_t last_poll_ms, last_report_ms;
        static unsigned reports, wakes, apple, air;
        uint32_t now = bt_hci_now_ms();
        if (!last_poll_ms || (uint32_t)(now - last_poll_ms) >= 100) {
            last_poll_ms = now;
            (void)bt_ble_poll();
        }
        struct bt_ble_adv_report rep;
        while (bt_ble_next_report(&rep) == 0) {
            reports++;
            if (bt_ble_is_airdrop_wake(rep.data, rep.len))
                wakes++;
            if (rep.len >= 4 && rep.data[1] == 0xff && rep.data[2] == 0x4c &&
                rep.data[3] == 0x00) {
                apple++;
                if (rep.len >= 6 && rep.data[4] == 0x05 && rep.data[5] == 0x12)
                    air++;
            }
            if (reports <= 32 || (rep.len >= 4 && rep.data[1] == 0xff &&
                                  rep.data[2] == 0x4c && rep.data[3] == 0x00)) {
                char hex[64];
                size_t n = rep.len < 24 ? rep.len : 24;
                static const char hd[] = "0123456789abcdef";
                for (size_t i = 0; i < n; i++) {
                    hex[i * 2] = hd[rep.data[i] >> 4];
                    hex[i * 2 + 1] = hd[rep.data[i] & 0xf];
                }
                hex[n * 2] = 0;
                printf("[ble] adv_report %u addr=%02x:%02x:%02x:%02x:%02x:%02x "
                       "type=%u rssi=%d len=%u data=%s\n",
                       reports, rep.addr[0], rep.addr[1], rep.addr[2],
                       rep.addr[3], rep.addr[4], rep.addr[5], rep.addr_type,
                       (int)rep.rssi, (unsigned)rep.len, hex);
            } else if (reports == 33) {
                printf("[ble] further adv reports suppressed (summary follows)\n");
            }
        }
        if (!last_report_ms || (uint32_t)(now - last_report_ms) >= 5000) {
            last_report_ms = now;
            if (reports)
                printf("[ble] scan totals reports=%u wake=%u apple=%u airdrop=%u\n",
                       reports, wakes, apple, air);
        }
        return 0;
    }
    (void)bt_ble_poll();
    struct bt_ble_adv_report rep;
    while (bt_ble_next_report(&rep) == 0) {
        if (bt_ble_is_airdrop_wake(rep.data, rep.len)) {
            g_ble.saw_wake = true;
            g_ble.have_wake_peer = true;
            memcpy(g_ble.wake_peer, rep.addr, 6);
        }
    }
    uint32_t now = bt_hci_now_ms();
    uint32_t elapsed = now - g_ble.t0;

    if (g_ble.phase == AIRDROP_BLE_WAKING) {
        if (!g_ble.saw_wake && elapsed < g_ble.cfg.advertise_ms)
            return 0;
        g_ble.saw_wake = false;
        (void)bt_ble_advertise_stop();
        g_ble.phase = AIRDROP_BLE_WATCHING;
        g_ble.t0 = now;
        return 1;
    }
    if (g_ble.phase == AIRDROP_BLE_WATCHING) {
        if (g_ble.cfg.watch_ms && elapsed >= g_ble.cfg.watch_ms) {
            uint8_t adv[AIRDROP_BLE_WAKE_LEN];
            airdrop_ble_wake_adv(adv);
            (void)bt_ble_advertise_start(adv, sizeof(adv), 20);
            g_ble.phase = AIRDROP_BLE_WAKING;
            g_ble.saw_wake = false;
            g_ble.t0 = now;
            return 2;
        }
    }
    return 0;
}

enum airdrop_ble_phase airdrop_ble_phase(void)
{
    return g_ble.phase;
}

bool airdrop_ble_is_ready(void)
{
    return g_ble.ready;
}

bool airdrop_ble_last_wake(uint8_t peer[6])
{
    if (!g_ble.have_wake_peer)
        return false;
    if (peer)
        memcpy(peer, g_ble.wake_peer, 6);
    return true;
}
