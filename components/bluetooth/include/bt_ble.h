#ifndef BT_BLE_H
#define BT_BLE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BT_BLE_ADV_MAX 31
#define BT_BLE_REPORTS_MAX 8

struct bt_ble_adv_report {
    uint8_t addr[6];
    uint8_t addr_type;
    int8_t rssi;
    uint8_t data[BT_BLE_ADV_MAX];
    uint8_t len;
};

int bt_ble_init(void);
int bt_ble_read_bd_addr(uint8_t out[6]);
int bt_ble_advertise_start(const uint8_t *adv, size_t len, uint16_t interval_ms);
int bt_ble_advertise_stop(void);
int bt_ble_scan_start(void);
int bt_ble_scan_stop(void);
int bt_ble_poll(void);
int bt_ble_next_report(struct bt_ble_adv_report *out);
bool bt_ble_is_advertising(void);
bool bt_ble_is_scanning(void);
bool bt_ble_is_airdrop_wake(const uint8_t *adv, size_t len);

#ifdef __cplusplus
}
#endif

#endif
