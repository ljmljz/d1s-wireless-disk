#include "rtl8822cs_os.h"
#include "../../../components/airdrop/include/awdl.h"

#include <stddef.h>

static const struct rtw_raw_backend *g_backend;

rtw_err_t rtl8822cs_raw_bind(const struct rtw_raw_backend *backend)
{
    if (!backend || !backend->tx_frame)
        return RTW_EINVAL;
    g_backend = backend;
    return RTW_OK;
}

void rtl8822cs_raw_unbind(void)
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

rtw_err_t rtl8822cs_raw_tx_ampdu(const void *ampdu, uint32_t len, uint32_t flags)
{
    if (!g_backend || !g_backend->tx_ampdu)
        return RTW_ENOSYS;
    return g_backend->tx_ampdu(g_backend->priv, ampdu, len, flags);
}

const struct rtw_raw_ops rtl8822cs_raw_ops = {
    .set_monitor = raw_set_monitor,
    .set_channel = raw_set_channel,
    .get_tsf     = raw_get_tsf,
    .tx_frame    = raw_tx_frame,
};

const struct rtw_raw_ops *rtl8822cs_raw_ops_get(void)
{
    return &rtl8822cs_raw_ops;
}

static const uint16_t k_awdl_freq[AWDL_CHAN_COUNT] = { 2437, 5220, 5745 };

static int radio_set_channel(awdl_channel_t chan)
{
    if ((int)chan < 0 || chan >= AWDL_CHAN_COUNT)
        return -1;
    const struct rtw_raw_ops *ops = rtl8822cs_raw_ops_get();
    if (!ops || !ops->set_channel)
        return -1;
    uint8_t width = (chan == AWDL_CHAN_6) ? 20 : 80;
    return ops->set_channel(NULL, k_awdl_freq[chan], width) == RTW_OK ? 0 : -1;
}

static int radio_get_tsf(uint64_t *tsf_us)
{
    if (!tsf_us)
        return -1;
    const struct rtw_raw_ops *ops = rtl8822cs_raw_ops_get();
    if (!ops || !ops->get_tsf)
        return -1;
    return ops->get_tsf(NULL, tsf_us) == RTW_OK ? 0 : -1;
}

static int radio_tx_frame(const void *frame, uint32_t len)
{
    if (!frame || !len)
        return -1;
    const struct rtw_raw_ops *ops = rtl8822cs_raw_ops_get();
    if (!ops || !ops->tx_frame)
        return -1;
    return ops->tx_frame(NULL, frame, len, 0) == RTW_OK ? 0 : -1;
}

static int radio_set_monitor(bool enable)
{
    const struct rtw_raw_ops *ops = rtl8822cs_raw_ops_get();
    if (!ops || !ops->set_monitor)
        return -1;
    return ops->set_monitor(NULL, enable) == RTW_OK ? 0 : -1;
}

static int radio_tx_ampdu(const void *ampdu, uint32_t len)
{
    if (!ampdu || !len)
        return -1;
    return rtl8822cs_raw_tx_ampdu(ampdu, len, 0) == RTW_OK ? 0 : -1;
}

static int radio_set_filter(const uint8_t *bssid)
{
    (void)bssid;
    return 0;
}

static const struct awdl_radio_ops k_awdl_radio_ops = {
    .set_channel = radio_set_channel,
    .get_tsf = radio_get_tsf,
    .tx_frame = radio_tx_frame,
    .set_monitor = radio_set_monitor,
    .set_filter = radio_set_filter,
    .tx_ampdu = radio_tx_ampdu,
};

const struct awdl_radio_ops *rtl8822cs_awdl_radio_ops(void)
{
    return &k_awdl_radio_ops;
}
