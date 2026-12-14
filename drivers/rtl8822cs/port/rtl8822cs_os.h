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

struct rtw_sdio_dev {
    uint32_t host_id;
    uint32_t func_num;
    uint32_t block_size;
    void *host_priv;
};

struct rtw_sdio_ops {
    rtw_err_t (*read_byte)(struct rtw_sdio_dev *dev, uint32_t addr, uint8_t *val);
    rtw_err_t (*write_byte)(struct rtw_sdio_dev *dev, uint32_t addr, uint8_t val);
    rtw_err_t (*read_bytes)(struct rtw_sdio_dev *dev, uint32_t addr,
                            void *buf, uint32_t len);
    rtw_err_t (*write_bytes)(struct rtw_sdio_dev *dev, uint32_t addr,
                             const void *buf, uint32_t len);
    rtw_err_t (*read_blocks)(struct rtw_sdio_dev *dev, uint32_t addr,
                             void *buf, uint32_t blocks);
    rtw_err_t (*write_blocks)(struct rtw_sdio_dev *dev, uint32_t addr,
                              const void *buf, uint32_t blocks);
    rtw_err_t (*claim)(struct rtw_sdio_dev *dev, bool enable);
    rtw_err_t (*enable_irq)(struct rtw_sdio_dev *dev, bool enable);
};

struct rtw_netdev_ops {
    rtw_err_t (*open)(void *priv);
    rtw_err_t (*stop)(void *priv);
    rtw_err_t (*xmit)(void *priv, void *skb);
    void *priv;
};

struct rtw_os_ops {
    void *(*alloc)(size_t size, uint32_t flags);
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

struct rtw_bus {
    struct rtw_sdio_dev sdio;
    const struct rtw_sdio_ops *sdio_ops;
    const struct rtw_os_ops *os;
    struct rtw_netdev_ops netdev;
};

rtw_err_t rtl8822cs_bus_register(struct rtw_bus *bus);
rtw_err_t rtl8822cs_bus_unregister(void);
rtw_err_t rtl8822cs_power_on(void);
rtw_err_t rtl8822cs_power_off(void);
rtw_err_t rtl8822cs_fw_ready(void);

#ifdef __cplusplus
}
#endif

#endif
