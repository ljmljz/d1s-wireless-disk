#ifndef RTL8822CU_OS_H
#define RTL8822CU_OS_H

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

/* USB endpoint description for an RTL8822CU adapter. */
struct rtw_usb_dev {
    uint8_t  bus_id;
    uint8_t  dev_addr;
    uint8_t  ep_in;        /* bulk IN  */
    uint8_t  ep_out;       /* bulk OUT */
    uint8_t  ep_intr;      /* interrupt IN, 0 if none */
    uint16_t vid;
    uint16_t pid;
    uint32_t speed;        /* 2 = high, 3 = super */
    void    *hcd_priv;
};

struct rtw_usb_ops {
    rtw_err_t (*control)(struct rtw_usb_dev *dev, uint8_t req_type,
                         uint8_t request, uint16_t value, uint16_t index,
                         void *data, uint16_t len);
    rtw_err_t (*bulk_out)(struct rtw_usb_dev *dev, const void *buf, uint32_t len,
                          uint32_t timeout_ms);
    rtw_err_t (*bulk_in)(struct rtw_usb_dev *dev, void *buf, uint32_t len,
                         uint32_t timeout_ms, uint32_t *actual);
    rtw_err_t (*intr_in)(struct rtw_usb_dev *dev, void *buf, uint32_t len,
                         uint32_t timeout_ms, uint32_t *actual);
};

struct rtw_netdev_ops {
    rtw_err_t (*open)(void *priv);
    rtw_err_t (*stop)(void *priv);
    rtw_err_t (*xmit)(void *priv, void *skb);
    void *priv;
};

struct rtw_os_ops {
    void *(*alloc)(size_t size);
    void  (*free)(void *ptr);
    void *(*alloc_dma)(size_t size, void **phys);
    void  (*free_dma)(void *vaddr, void *phys, size_t size);

    uint64_t (*now_us)(void);
    void (*udelay)(uint32_t us);
    void (*mdelay)(uint32_t ms);

    void *(*lock_create)(void);
    void (*lock_destroy)(void *lock);
    void (*lock)(void *lock);
    void (*unlock)(void *lock);

    void *(*thread_create)(const char *name, void (*fn)(void *), void *arg,
                           uint32_t stack_size, uint32_t prio);
    rtw_err_t (*thread_join)(void *thread);

    void *(*timer_create)(void (*fn)(void *), void *arg);
    rtw_err_t (*timer_start)(void *timer, uint32_t ms, bool periodic);
    void (*timer_stop)(void *timer);

    void (*irq_disable)(void);
    void (*irq_enable)(void);
};

/* Raw radio operations needed by AWDL (implemented on top of the vendor
 * driver's monitor/injection path, see libc0607 patch). */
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

struct rtw_bus {
    struct rtw_usb_dev usb;
    const struct rtw_usb_ops *usb_ops;
    const struct rtw_os_ops *os;
    struct rtw_netdev_ops netdev;
    struct rtw_raw_ops raw;
};

rtw_err_t rtl8822cu_bus_register(struct rtw_bus *bus);
rtw_err_t rtl8822cu_bus_unregister(void);
rtw_err_t rtl8822cu_power_on(void);
rtw_err_t rtl8822cu_power_off(void);
rtw_err_t rtl8822cu_fw_download(void);
rtw_err_t rtl8822cu_fw_ready(void);
rtw_err_t rtl8822cu_raw_bind(const struct rtw_raw_backend *backend);
void rtl8822cu_raw_unbind(void);
rtw_err_t rtl8822cu_raw_tx_ampdu(const void *ampdu, uint32_t len, uint32_t flags);

#ifdef __cplusplus
}
#endif

#endif
