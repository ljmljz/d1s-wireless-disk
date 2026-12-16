#ifndef RTL8822CU_BT_MELIS_H
#define RTL8822CU_BT_MELIS_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "../../../components/bluetooth/include/bt_hci.h"

#ifdef __cplusplus
extern "C" {
#endif

struct rtl8822cu_bt_melis;

struct rtl8822cu_bt_melis_config {
    uint8_t rom_version;
    uint8_t key_id;
    const char *fw_path;
};

struct rtl8822cu_bt_melis *rtl8822cu_bt_melis_open(
    const struct rtl8822cu_bt_melis_config *cfg, char *err, size_t err_cap);
void rtl8822cu_bt_melis_close(struct rtl8822cu_bt_melis *bt);
bool rtl8822cu_bt_melis_fw_loaded(const struct rtl8822cu_bt_melis *bt);
int rtl8822cu_bt_melis_fw_status(const struct rtl8822cu_bt_melis *bt);
const struct bt_hci_ops *rtl8822cu_bt_melis_hci_ops(
    struct rtl8822cu_bt_melis *bt);

#ifdef __cplusplus
}
#endif

#endif
