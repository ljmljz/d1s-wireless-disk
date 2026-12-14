#include "rtl8822cu_os.h"

/*
 * AWDL hooks for RTL8822CU.
 *
 * These are deliberately thin: the vendor driver already knows how to switch
 * channel and enter monitor mode. Enable RTL8822CU_RAW_MONITOR after the
 * libc0607 injection patch (core/rtw_mlme_ext.c) has been validated.
 */

static rtw_err_t raw_set_monitor(void *priv, bool on)
{
    (void)priv; (void)on;
    return RTW_ENOSYS;
}

static rtw_err_t raw_set_channel(void *priv, uint16_t freq_mhz, uint8_t width_mhz)
{
    (void)priv; (void)freq_mhz; (void)width_mhz;
    return RTW_ENOSYS;
}

static rtw_err_t raw_get_tsf(void *priv, uint64_t *tsf_us)
{
    (void)priv; (void)tsf_us;
    return RTW_ENOSYS;
}

static rtw_err_t raw_tx_frame(void *priv, const void *frame, uint32_t len,
                              uint32_t flags)
{
    (void)priv; (void)frame; (void)len; (void)flags;
    return RTW_ENOSYS;
}

const struct rtw_raw_ops rtl8822cu_raw_ops = {
    .set_monitor = raw_set_monitor,
    .set_channel = raw_set_channel,
    .get_tsf     = raw_get_tsf,
    .tx_frame    = raw_tx_frame,
};
