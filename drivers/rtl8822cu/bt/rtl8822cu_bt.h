#ifndef RTL8822CU_BT_H
#define RTL8822CU_BT_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "../port/rtl8822cu_os.h"
#include "../../../components/bluetooth/include/bt_hci.h"

#ifdef __cplusplus
extern "C" {
#endif

struct rtl8822cu_bt_config {
    uint8_t ep_cmd;
    uint8_t ep_evt;
    uint8_t ep_acl_in;
    uint8_t ep_acl_out;
    uint16_t vid;
    uint16_t pid;
    uint32_t speed;
    uint8_t rom_version;   /* from HCI 0xfc6d; 0 = RTL8822CU default (3) */
    uint8_t key_id;        /* 0 unless security-header patch is used */
};

struct rtl8822cu_bt {
    struct rtw_usb_dev usb;
    const struct rtw_usb_ops *usb_ops;
    const struct rtw_os_ops *os;
    struct rtl8822cu_bt_config cfg;
    struct bt_hci_ops hci_ops;
    bool ready;
};

int rtl8822cu_bt_probe(struct rtl8822cu_bt *bt, const struct rtw_usb_dev *usb,
                       const struct rtw_usb_ops *usb_ops,
                       const struct rtw_os_ops *os,
                       const struct rtl8822cu_bt_config *cfg);
void rtl8822cu_bt_remove(struct rtl8822cu_bt *bt);
int rtl8822cu_bt_prepare_fw(const void *fw, size_t len, uint8_t rom_version,
                            uint8_t key_id, uint8_t **out, size_t *out_len);
int rtl8822cu_bt_download_fw(struct rtl8822cu_bt *bt, const void *fw, size_t len);
int rtl8822cu_bt_load_fw_file(struct rtl8822cu_bt *bt, const char *path);
const struct bt_hci_ops *rtl8822cu_bt_hci_ops(struct rtl8822cu_bt *bt);

#ifdef __cplusplus
}
#endif

#endif
