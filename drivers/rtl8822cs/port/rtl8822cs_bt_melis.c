#include "rtl8822cs_bt_melis.h"

#include <stdio.h>

struct rtl8822cs_bt_melis;

struct rtl8822cs_bt_melis *rtl8822cs_bt_melis_open(
    const struct rtl8822cs_bt_melis_config *cfg, char *err, size_t err_cap)
{
    (void)cfg;
    if (err && err_cap)
        snprintf(err, err_cap,
                 "RTL8822CS SDIO has no Bluetooth transport configured");
    return NULL;
}

void rtl8822cs_bt_melis_close(struct rtl8822cs_bt_melis *bt)
{
    (void)bt;
}

bool rtl8822cs_bt_melis_fw_loaded(const struct rtl8822cs_bt_melis *bt)
{
    (void)bt;
    return false;
}

int rtl8822cs_bt_melis_fw_status(const struct rtl8822cs_bt_melis *bt)
{
    (void)bt;
    return -1;
}

const struct bt_hci_ops *rtl8822cs_bt_melis_hci_ops(
    struct rtl8822cs_bt_melis *bt)
{
    (void)bt;
    return NULL;
}
