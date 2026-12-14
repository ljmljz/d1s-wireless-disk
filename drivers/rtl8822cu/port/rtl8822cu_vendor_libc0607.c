/*
 * libc0607 RTL8822CU vendor-driver glue for the raw AWDL path.
 *
 * This file is compiled together with the vendored driver (not part of the
 * host unit tests).  Define RTL8822CU_VENDOR_PORT and add the vendor include
 * directory and Linux-compat headers used by the Melis port.
 *
 * It maps rtl8822cu_vendor_raw_ops onto the vendor APIs used by the monitor /
 * injection path:
 *   - monitor mode: rtw_set_802_11_infrastructure_mode + rtw_setopmode_cmd
 *   - channel:      set_channel_bwmode
 *   - TSF:          rtw_hal_get_tsftr_by_port
 *   - TX:           alloc_mgtxmitframe + update_monitor_frame_attrib
 *                   (pattrib->inject = 0xa5) + dump_mgntframe
 */
#ifdef RTL8822CU_VENDOR_PORT

#include "rtl8822cu_os.h"
#include "../vendor/libc0607/include/drv_types.h"
#include "../vendor/libc0607/hal/rtl8822c/usb/rtl8822cu.h"
#include "../../../components/airdrop/include/awdl_ba.h"

static rtw_err_t libc0607_set_monitor(void *adapter, bool on)
{
    _adapter *padapter = (_adapter *)adapter;
    if (!padapter)
        return RTW_EINVAL;
    NDIS_802_11_NETWORK_INFRASTRUCTURE mode =
        on ? Ndis802_11Monitor : Ndis802_11AutoUnknown;
    if (on) {
        rtw_ps_deny(padapter, PS_DENY_MONITOR_MODE);
        LeaveAllPowerSaveMode(padapter);
    } else {
        rtw_ps_deny_cancel(padapter, PS_DENY_MONITOR_MODE);
    }
    if (rtw_set_802_11_infrastructure_mode(padapter, mode, 0) == _FALSE)
        return RTW_EIO;
    if (rtw_setopmode_cmd(padapter, mode, RTW_CMDF_WAIT_ACK) != _SUCCESS)
        return RTW_EIO;
    return RTW_OK;
}

static rtw_err_t libc0607_set_channel(void *adapter, uint8_t channel, uint8_t offset,
                                      uint8_t bw)
{
    _adapter *padapter = (_adapter *)adapter;
    if (!padapter || channel == 0 || bw > CHANNEL_WIDTH_80)
        return RTW_EINVAL;
    set_channel_bwmode(padapter, channel, offset, (unsigned short)bw);
    return RTW_OK;
}

static rtw_err_t libc0607_get_tsf(void *adapter, uint64_t *tsf_us)
{
    _adapter *padapter = (_adapter *)adapter;
    if (!padapter || !tsf_us)
        return RTW_EINVAL;
    *tsf_us = (uint64_t)rtw_hal_get_tsftr_by_port(padapter, 0);
    return RTW_OK;
}

static rtw_err_t libc0607_monitor_tx(void *adapter, const void *frame, uint32_t len,
                                     const struct rtl8822cu_vendor_tx_params *params)
{
    _adapter *padapter = (_adapter *)adapter;
    if (!padapter || !frame || !len || !params)
        return RTW_EINVAL;
    if (len > MAX_XMIT_EXTBUF_SZ - TXDESC_OFFSET)
        return RTW_EINVAL;

    struct xmit_frame *pmgntframe = alloc_mgtxmitframe(&padapter->xmitpriv);
    if (!pmgntframe)
        return RTW_ENOMEM;

    struct pkt_attrib *pattrib = &pmgntframe->attrib;
    struct mlme_ext_priv *pmlmeext = &padapter->mlmeextpriv;
    update_monitor_frame_attrib(padapter, pattrib);

    _rtw_memset(pmgntframe->buf_addr, 0, WLANHDR_OFFSET + TXDESC_OFFSET);
    u8 *pframe = pmgntframe->buf_addr + TXDESC_OFFSET;
    _rtw_memcpy(pframe, frame, len);

    pattrib->pktlen = len;
    if (params->rate)
        pattrib->rate = params->rate;
    pattrib->bwmode = params->bw;
    pattrib->sgi = params->sgi ? _TRUE : _FALSE;
    pattrib->ldpc = params->ldpc ? _TRUE : _FALSE;
    pattrib->stbc = params->stbc & 3;
    pattrib->retry_ctrl = params->retry ? _TRUE : _FALSE;

    pmlmeext->mgnt_seq = GetSequence(pframe);
    pattrib->seqnum = pmlmeext->mgnt_seq;
    pmlmeext->mgnt_seq++;
    pattrib->last_txcmdsz = pattrib->pktlen;

    if (dump_mgntframe(padapter, pmgntframe) != _SUCCESS)
        return RTW_EIO;
    return RTW_OK;
}

static rtw_err_t libc0607_monitor_tx_ampdu(
    void *adapter, const void *ampdu, uint32_t len,
    const struct rtl8822cu_vendor_tx_params *params)
{
    _adapter *padapter = (_adapter *)adapter;
    if (!padapter || !ampdu || !params)
        return RTW_EINVAL;
    struct awdl_mpdu mp[32];
    int n = awdl_ampdu_unpack(ampdu, len, mp, 32);
    if (n <= 0)
        return RTW_EINVAL;
    const u8 *ptrs[32];
    u16 lens[32];
    for (int i = 0; i < n; i++) {
        if (mp[i].len == 0 || mp[i].len > 0xffff)
            return RTW_EINVAL;
        ptrs[i] = (const u8 *)mp[i].data;
        lens[i] = (u16)mp[i].len;
    }
#ifdef CONFIG_80211AC_VHT
    u8 rate = params->rate ? params->rate : MGN_VHT1SS_MCS9;
#else
    u8 rate = params->rate ? params->rate : MGN_MCS7;
#endif
    s32 rc = rtl8822cu_monitor_xmit_mpdus(
        padapter, (const u8 *const *)ptrs, lens, (u8)n, rate, params->bw,
        params->sgi, params->ldpc, params->stbc, params->retry);
    return rc == _SUCCESS ? RTW_OK : RTW_EIO;
}

static const struct rtl8822cu_vendor_raw_ops k_libc0607_ops = {
    .set_monitor = libc0607_set_monitor,
    .set_channel = libc0607_set_channel,
    .get_tsf = libc0607_get_tsf,
    .monitor_tx = libc0607_monitor_tx,
    .monitor_tx_ampdu = libc0607_monitor_tx_ampdu,
};

rtw_err_t rtl8822cu_vendor_libc0607_bind(void *adapter)
{
    return rtl8822cu_vendor_raw_bind(adapter, &k_libc0607_ops);
}

#endif /* RTL8822CU_VENDOR_PORT */
