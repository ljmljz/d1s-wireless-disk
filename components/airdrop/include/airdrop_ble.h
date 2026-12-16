#ifndef AIRDROP_BLE_H
#define AIRDROP_BLE_H

#include <stdint.h>
#include <stdbool.h>

#include "bt_hci.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AIRDROP_BLE_WAKE_LEN 24

enum airdrop_ble_phase {
    AIRDROP_BLE_OFF = 0,
    AIRDROP_BLE_WAKING,
    AIRDROP_BLE_WATCHING,
};

struct airdrop_ble_config {
    uint32_t advertise_ms;
    uint32_t watch_ms;
    bool scan;
    bool continuous;
    uint8_t apple_id[4];
};

int airdrop_ble_init(const struct bt_hci_ops *hci,
                     const struct airdrop_ble_config *cfg);
int airdrop_ble_start(void);
int airdrop_ble_stop(void);
int airdrop_ble_poll(void);
enum airdrop_ble_phase airdrop_ble_phase(void);
bool airdrop_ble_is_ready(void);
size_t airdrop_ble_wake_adv(uint8_t out[AIRDROP_BLE_WAKE_LEN]);
bool airdrop_ble_last_wake(uint8_t peer[6]);

#ifdef __cplusplus
}
#endif

#endif
