#include "rtl8822cu_os.h"

/*
 * Melis gluing for the Realtek RTL8822CU USB vendor driver.
 *
 * Reference trees (not buildable on Melis as-is):
 *   vendor/thales    - Realtek v5.15.8.7 vendor driver (base)
 *   vendor/libc0607  - same family with monitor + TX injection patches
 *
 * The vendor driver expects Linux usb_* / sk_buff / workqueue / cfg80211.
 * This file provides the narrow bus + OS surface used by the port; the
 * call sites are filled in while porting core/ and os_dep/.
 */

static struct rtw_bus *g_bus;

static rtw_err_t check_bus(void)
{
    if (!g_bus || !g_bus->usb_ops || !g_bus->os)
        return RTW_EINVAL;
    return RTW_OK;
}

rtw_err_t rtl8822cu_bus_register(struct rtw_bus *bus)
{
    if (!bus || !bus->usb_ops || !bus->os)
        return RTW_EINVAL;
    g_bus = bus;
    return RTW_OK;
}

rtw_err_t rtl8822cu_bus_unregister(void)
{
    g_bus = NULL;
    return RTW_OK;
}

int rtw_usb_ctrl(struct rtw_usb_dev *dev, uint8_t req_type, uint8_t request,
                 uint16_t value, uint16_t index, void *data, uint16_t len)
{
    if (check_bus() != RTW_OK)
        return RTW_EINVAL;
    return g_bus->usb_ops->control(dev, req_type, request, value, index, data, len);
}

int rtw_usb_bulk_out(struct rtw_usb_dev *dev, const void *buf, uint32_t len)
{
    if (check_bus() != RTW_OK)
        return RTW_EINVAL;
    return g_bus->usb_ops->bulk_out(dev, buf, len, 1000);
}

int rtw_usb_bulk_in(struct rtw_usb_dev *dev, void *buf, uint32_t len,
                    uint32_t *actual)
{
    if (check_bus() != RTW_OK)
        return RTW_EINVAL;
    return g_bus->usb_ops->bulk_in(dev, buf, len, 1000, actual);
}

rtw_err_t rtl8822cu_power_on(void)
{
    /* USB VBUS is supplied by the Type-C host port; no WL_REG_ON pin.
     * Reset/enumeration is handled by the USB core. */
    return RTW_OK;
}

rtw_err_t rtl8822cu_power_off(void)
{
    return RTW_OK;
}

rtw_err_t rtl8822cu_fw_download(void)
{
    /* Firmware is embedded in hal/rtl8822c/hal8822c_fw.c
     * (array_mp_8822c_fw_nic). No external .bin needed. */
    return RTW_ENOSYS;
}

rtw_err_t rtl8822cu_fw_ready(void)
{
    return RTW_ENOSYS;
}
