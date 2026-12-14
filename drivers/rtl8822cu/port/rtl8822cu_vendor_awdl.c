#include "rtl8822cu_os.h"

#include <stddef.h>

static struct {
    void *adapter;
    const struct rtl8822cu_vendor_raw_ops *ops;
    struct rtw_raw_backend backend;
    bool bound;
} g_vendor;

static bool freq_to_channel(uint16_t freq_mhz, uint8_t *channel)
{
    if (freq_mhz == 2484) {
        *channel = 14;
        return true;
    }
    if (freq_mhz >= 2412 && freq_mhz <= 2472) {
        *channel = (uint8_t)((freq_mhz - 2407) / 5);
        return true;
    }
    if (freq_mhz >= 5000 && freq_mhz <= 5900) {
        *channel = (uint8_t)((freq_mhz - 5000) / 5);
        return true;
    }
    return false;
}

static rtw_err_t vendor_set_monitor(void *priv, bool on)
{
    (void)priv;
    if (!g_vendor.ops || !g_vendor.ops->set_monitor)
        return RTW_ENOSYS;
    return g_vendor.ops->set_monitor(g_vendor.adapter, on);
}

static rtw_err_t vendor_set_channel(void *priv, uint16_t freq_mhz,
                                    uint8_t width_mhz)
{
    (void)priv;
    if (!g_vendor.ops || !g_vendor.ops->set_channel)
        return RTW_ENOSYS;
    uint8_t channel = 0;
    if (!freq_to_channel(freq_mhz, &channel))
        return RTW_EINVAL;
    uint8_t bw;
    switch (width_mhz) {
    case 20: bw = 0; break;
    case 40: bw = 1; break;
    case 80: bw = 2; break;
    default: return RTW_EINVAL;
    }
    return g_vendor.ops->set_channel(g_vendor.adapter, channel, 0, bw);
}

static rtw_err_t vendor_get_tsf(void *priv, uint64_t *tsf_us)
{
    (void)priv;
    if (!tsf_us)
        return RTW_EINVAL;
    if (!g_vendor.ops || !g_vendor.ops->get_tsf)
        return RTW_ENOSYS;
    return g_vendor.ops->get_tsf(g_vendor.adapter, tsf_us);
}

static rtw_err_t vendor_tx(void *priv, const void *frame, uint32_t len,
                           uint32_t flags,
                           rtw_err_t (*fn)(
                               void *, const void *, uint32_t,
                               const struct rtl8822cu_vendor_tx_params *))
{
    (void)priv;
    if (!frame || !len)
        return RTW_EINVAL;
    if (!fn)
        return RTW_ENOSYS;
    uint8_t bw = (uint8_t)(flags & RTW_RAW_TX_BW_MASK);
    if (bw == 3)
        return RTW_EINVAL;
    struct rtl8822cu_vendor_tx_params p;
    p.rate = (uint8_t)((flags >> RTW_RAW_TX_RATE_SHIFT) &
                       RTW_RAW_TX_RATE_MASK);
    p.bw = bw;
    p.sgi = (flags & RTW_RAW_TX_SGI) ? 1 : 0;
    p.ldpc = (flags & RTW_RAW_TX_LDPC) ? 1 : 0;
    p.stbc = (uint8_t)((flags >> RTW_RAW_TX_STBC_SHIFT) &
                       RTW_RAW_TX_STBC_MASK);
    p.retry = (flags & RTW_RAW_TX_RETRY) ? 1 : 0;
    return fn(g_vendor.adapter, frame, len, &p);
}

static rtw_err_t vendor_tx_frame(void *priv, const void *frame, uint32_t len,
                                 uint32_t flags)
{
    return vendor_tx(priv, frame, len, flags,
                     g_vendor.ops ? g_vendor.ops->monitor_tx : NULL);
}

static rtw_err_t vendor_tx_ampdu(void *priv, const void *ampdu, uint32_t len,
                                 uint32_t flags)
{
    return vendor_tx(priv, ampdu, len, flags,
                     g_vendor.ops ? g_vendor.ops->monitor_tx_ampdu : NULL);
}

rtw_err_t rtl8822cu_vendor_raw_bind(void *adapter,
                                    const struct rtl8822cu_vendor_raw_ops *ops)
{
    if (!adapter || !ops || !ops->monitor_tx)
        return RTW_EINVAL;
    g_vendor.adapter = adapter;
    g_vendor.ops = ops;
    g_vendor.backend.priv = NULL;
    g_vendor.backend.set_monitor = vendor_set_monitor;
    g_vendor.backend.set_channel = vendor_set_channel;
    g_vendor.backend.get_tsf = vendor_get_tsf;
    g_vendor.backend.tx_frame = vendor_tx_frame;
    g_vendor.backend.tx_ampdu = vendor_tx_ampdu;
    rtw_err_t rc = rtl8822cu_raw_bind(&g_vendor.backend);
    if (rc == RTW_OK)
        g_vendor.bound = true;
    return rc;
}

void rtl8822cu_vendor_raw_unbind(void)
{
    rtl8822cu_raw_unbind();
    g_vendor.adapter = NULL;
    g_vendor.ops = NULL;
    g_vendor.bound = false;
}
