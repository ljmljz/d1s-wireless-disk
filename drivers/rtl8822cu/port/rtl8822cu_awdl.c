#include "rtl8822cu_os.h"

#include <stddef.h>

static const struct rtw_raw_backend *g_backend;

rtw_err_t rtl8822cu_raw_bind(const struct rtw_raw_backend *backend)
{
    if (!backend || !backend->tx_frame)
        return RTW_EINVAL;
    g_backend = backend;
    return RTW_OK;
}

void rtl8822cu_raw_unbind(void)
{
    g_backend = NULL;
}

static rtw_err_t raw_set_monitor(void *priv, bool on)
{
    (void)priv;
    if (!g_backend || !g_backend->set_monitor)
        return RTW_ENOSYS;
    return g_backend->set_monitor(g_backend->priv, on);
}

static rtw_err_t raw_set_channel(void *priv, uint16_t freq_mhz, uint8_t width_mhz)
{
    (void)priv;
    if (!g_backend || !g_backend->set_channel)
        return RTW_ENOSYS;
    return g_backend->set_channel(g_backend->priv, freq_mhz, width_mhz);
}

static rtw_err_t raw_get_tsf(void *priv, uint64_t *tsf_us)
{
    (void)priv;
    if (!g_backend || !g_backend->get_tsf)
        return RTW_ENOSYS;
    return g_backend->get_tsf(g_backend->priv, tsf_us);
}

static rtw_err_t raw_tx_frame(void *priv, const void *frame, uint32_t len,
                              uint32_t flags)
{
    (void)priv;
    if (!g_backend || !g_backend->tx_frame)
        return RTW_ENOSYS;
    return g_backend->tx_frame(g_backend->priv, frame, len, flags);
}

rtw_err_t rtl8822cu_raw_tx_ampdu(const void *ampdu, uint32_t len, uint32_t flags)
{
    if (!g_backend || !g_backend->tx_ampdu)
        return RTW_ENOSYS;
    return g_backend->tx_ampdu(g_backend->priv, ampdu, len, flags);
}

const struct rtw_raw_ops rtl8822cu_raw_ops = {
    .set_monitor = raw_set_monitor,
    .set_channel = raw_set_channel,
    .get_tsf     = raw_get_tsf,
    .tx_frame    = raw_tx_frame,
};

const struct rtw_raw_ops *rtl8822cu_raw_ops_get(void)
{
    return &rtl8822cu_raw_ops;
}
