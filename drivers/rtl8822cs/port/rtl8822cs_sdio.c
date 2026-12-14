#include "rtl8822cs_os.h"

static struct rtw_bus *g_bus;

static rtw_err_t check_bus(void)
{
    if (!g_bus || !g_bus->sdio_ops)
        return RTW_EINVAL;
    return RTW_OK;
}

rtw_err_t rtl8822cs_bus_register(struct rtw_bus *bus)
{
    if (!bus || !bus->sdio_ops || !bus->os)
        return RTW_EINVAL;
    g_bus = bus;
    return RTW_OK;
}

rtw_err_t rtl8822cs_bus_unregister(void)
{
    g_bus = NULL;
    return RTW_OK;
}

int rtw_sdio_reg_read(struct rtw_sdio_dev *dev, uint32_t addr, void *buf, uint32_t len)
{
    if (check_bus() != RTW_OK)
        return RTW_EINVAL;
    return g_bus->sdio_ops->read_bytes(dev, addr, buf, len);
}

int rtw_sdio_reg_write(struct rtw_sdio_dev *dev, uint32_t addr, const void *buf, uint32_t len)
{
    if (check_bus() != RTW_OK)
        return RTW_EINVAL;
    return g_bus->sdio_ops->write_bytes(dev, addr, buf, len);
}

rtw_err_t rtl8822cs_power_on(void)
{
    return RTW_ENOSYS;
}

rtw_err_t rtl8822cs_power_off(void)
{
    return RTW_ENOSYS;
}

rtw_err_t rtl8822cs_fw_ready(void)
{
    return RTW_ENOSYS;
}
