#ifndef RTL8822CS_OS_H
#define RTL8822CS_OS_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int32_t rtw_err_t;

#define RTW_OK        0
#define RTW_EIO      (-5)
#define RTW_ENOMEM   (-12)
#define RTW_EINVAL   (-22)
#define RTW_ENOSYS   (-38)
#define RTW_ETIMEDOUT (-110)

/* rtw_raw_backend tx_frame/tx_ampdu flags. */
#define RTW_RAW_TX_BW_MASK    0x03u
#define RTW_RAW_TX_BW_20      0x00u
#define RTW_RAW_TX_BW_40      0x01u
#define RTW_RAW_TX_BW_80      0x02u
#define RTW_RAW_TX_SGI        (1u << 2)
#define RTW_RAW_TX_LDPC       (1u << 3)
#define RTW_RAW_TX_STBC_SHIFT 4
#define RTW_RAW_TX_STBC_MASK  0x03u
#define RTW_RAW_TX_RETRY      (1u << 6)
#define RTW_RAW_TX_RATE_SHIFT 8
#define RTW_RAW_TX_RATE_MASK  0xffu

struct rtw_raw_ops {
    rtw_err_t (*set_monitor)(void *priv, bool on);
    rtw_err_t (*set_channel)(void *priv, uint16_t freq_mhz, uint8_t width_mhz);
    rtw_err_t (*get_tsf)(void *priv, uint64_t *tsf_us);
    rtw_err_t (*tx_frame)(void *priv, const void *frame, uint32_t len,
                          uint32_t flags);
};

struct rtw_raw_backend {
    void *priv;
    rtw_err_t (*set_monitor)(void *priv, bool on);
    rtw_err_t (*set_channel)(void *priv, uint16_t freq_mhz, uint8_t width_mhz);
    rtw_err_t (*get_tsf)(void *priv, uint64_t *tsf_us);
    rtw_err_t (*tx_frame)(void *priv, const void *frame, uint32_t len,
                          uint32_t flags);
    rtw_err_t (*tx_ampdu)(void *priv, const void *ampdu, uint32_t len,
                          uint32_t flags);
};

struct awdl_radio_ops;
const struct awdl_radio_ops *rtl8822cs_awdl_radio_ops(void);

rtw_err_t rtl8822cs_raw_bind(const struct rtw_raw_backend *backend);
void rtl8822cs_raw_unbind(void);
rtw_err_t rtl8822cs_raw_tx_ampdu(const void *ampdu, uint32_t len,
                                 uint32_t flags);
const struct rtw_raw_ops *rtl8822cs_raw_ops_get(void);

#ifdef __cplusplus
}
#endif

#endif
