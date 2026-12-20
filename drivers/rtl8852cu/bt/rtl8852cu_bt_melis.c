#include "rtl8852cu_bt_melis.h"
#include "rtl8852cu_bt.h"
#include "../port/rtl8852cu_usb_melis.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
#include <rtthread.h>

struct rtl8852cu_bt_melis {
    struct rtw_usb_dev usb;
    struct rtl8852cu_bt bt;
    const struct bt_hci_ops *hci_ops;
    int fw_status;
    uint64_t last_intr_us;
};

static uint64_t mono_us(void)
{
    return (uint64_t)rt_tick_get() * (1000000ull / RT_TICK_PER_SECOND);
}

static void set_err(char *err, size_t cap, const char *msg)
{
    if (err && cap)
        snprintf(err, cap, "%s", msg ? msg : "unknown error");
}

static struct rtl8852cu_bt_melis *self_of(struct rtw_usb_dev *dev)
{
    return dev ? (struct rtl8852cu_bt_melis *)dev->hcd_priv : NULL;
}

static rtw_err_t usb_ctrl(struct rtw_usb_dev *dev, uint8_t req_type,
                          uint8_t request, uint16_t value, uint16_t index,
                          void *data, uint16_t len)
{
    (void)dev;
    int rc = rtl8852cu_usb_bt_control(req_type, request, value, index,
                                      data, len, 1000);
    if (rc < 0)
        return rc == -110 ? RTW_ETIMEDOUT : RTW_EIO;
    return RTW_OK;
}

static rtw_err_t usb_bulk_out(struct rtw_usb_dev *dev, const void *buf,
                              uint32_t len, uint32_t timeout_ms)
{
    uint32_t actual = 0;
    int rc = rtl8852cu_usb_bt_bulk_out(dev->ep_out, buf, len,
                                       timeout_ms ? timeout_ms : 1000, &actual);
    if (rc == -110)
        return RTW_ETIMEDOUT;
    if (rc != 0)
        return RTW_EIO;
    return actual == len ? RTW_OK : RTW_EIO;
}

static rtw_err_t usb_bulk_in(struct rtw_usb_dev *dev, void *buf, uint32_t len,
                             uint32_t timeout_ms, uint32_t *actual)
{
    int rc = rtl8852cu_usb_bt_bulk_in(dev->ep_in, buf, len,
                                      timeout_ms ? timeout_ms : 1, actual);
    if (rc == -110)
        return RTW_ETIMEDOUT;
    return rc == 0 ? RTW_OK : RTW_EIO;
}

static rtw_err_t usb_intr_in(struct rtw_usb_dev *dev, void *buf, uint32_t len,
                             uint32_t timeout_ms, uint32_t *actual)
{
    struct rtl8852cu_bt_melis *self = self_of(dev);
    if (!self)
        return RTW_EINVAL;
    if (timeout_ms <= 2) {
        uint64_t now = mono_us();
        if (self->last_intr_us && now - self->last_intr_us < 20000)
            return RTW_ETIMEDOUT;
        self->last_intr_us = now;
    }
    uint32_t got = 0;
    int rc = rtl8852cu_usb_bt_intr_in(dev->ep_intr, buf, len,
                                      timeout_ms ? timeout_ms : 1, &got);
    if (rc == -110) {
        if (actual)
            *actual = 0;
        return RTW_ETIMEDOUT;
    }
    if (rc != 0 || got == 0) {
        if (actual)
            *actual = 0;
        return rc ? RTW_EIO : RTW_ETIMEDOUT;
    }
    if (got + 1 <= len) {
        memmove((uint8_t *)buf + 1, buf, got);
        ((uint8_t *)buf)[0] = 0x04;
        got++;
    }
    if (actual)
        *actual = got;
    return RTW_OK;
}

static const struct rtw_usb_ops k_bt_usb_ops = {
    .control = usb_ctrl,
    .bulk_out = usb_bulk_out,
    .bulk_in = usb_bulk_in,
    .intr_in = usb_intr_in,
};

static uint64_t now_us_impl(void) { return mono_us(); }
static void *alloc_impl(size_t n) { return malloc(n); }
static void free_impl(void *p) { free(p); }
static void *lock_create_impl(void)
{
    pthread_mutex_t *m = malloc(sizeof(*m));
    if (m)
        pthread_mutex_init(m, NULL);
    return m;
}
static void lock_destroy_impl(void *l)
{
    if (l) {
        pthread_mutex_destroy((pthread_mutex_t *)l);
        free(l);
    }
}
static void lock_impl(void *l)
{
    if (l)
        pthread_mutex_lock((pthread_mutex_t *)l);
}
static void unlock_impl(void *l)
{
    if (l)
        pthread_mutex_unlock((pthread_mutex_t *)l);
}

static const struct rtw_os_ops k_bt_os_ops = {
    .alloc = alloc_impl,
    .free = free_impl,
    .now_us = now_us_impl,
    .lock_create = lock_create_impl,
    .lock_destroy = lock_destroy_impl,
    .lock = lock_impl,
    .unlock = unlock_impl,
};

struct rtl8852cu_bt_melis *rtl8852cu_bt_melis_open(
    const struct rtl8852cu_bt_melis_config *cfg, char *err, size_t err_cap)
{
    struct rtl8852cu_melis_usb_info info;
    if (rtl8852cu_usb_melis_get_bt(&info) != 0) {
        set_err(err, err_cap, "BT USB interface not ready");
        return NULL;
    }
    struct rtl8852cu_bt_melis *self = calloc(1, sizeof(*self));
    if (!self) {
        set_err(err, err_cap, "out of memory");
        return NULL;
    }
    self->usb.vid = info.vid;
    self->usb.pid = info.pid;
    self->usb.ep_in = info.ep_in;
    self->usb.ep_out = info.ep_out;
    self->usb.ep_intr = info.ep_intr;
    self->usb.hcd_priv = self;

    rt_thread_mdelay(300);
    struct rtl8852cu_bt_config bcfg;
    memset(&bcfg, 0, sizeof(bcfg));
    bcfg.ep_cmd = info.ep_out;
    bcfg.ep_evt = info.ep_intr;
    bcfg.ep_acl_in = info.ep_in;
    bcfg.ep_acl_out = info.ep_out;
    bcfg.vid = info.vid;
    bcfg.pid = info.pid;
    bcfg.rom_version = cfg ? cfg->rom_version : 0;
    bcfg.key_id = cfg ? cfg->key_id : 0;
    if (rtl8852cu_bt_probe(&self->bt, &self->usb, &k_bt_usb_ops,
                           &k_bt_os_ops, &bcfg) != RTW_OK) {
        set_err(err, err_cap, "rtl8852cu_bt_probe failed");
        free(self);
        return NULL;
    }
    self->hci_ops = rtl8852cu_bt_hci_ops(&self->bt);

    /* Bring the controller to a known state before downloading firmware. */
    uint8_t resp[16];
    size_t rlen = sizeof(resp);
    memset(resp, 0, sizeof(resp));
    int hrc = self->hci_ops && self->hci_ops->send_cmd
                  ? self->hci_ops->send_cmd(self->hci_ops->priv, 0x0c03,
                                            NULL, 0, resp, &rlen, 5000)
                  : -1;
    bool reset_ok = (hrc == 0 && rlen >= 1 && resp[0] == 0);
    if (!reset_ok)
        printf("[bt] HCI reset failed (rc=%d)\n", hrc);

    /* Read Local Version / LMP subversion to tell ROM boot from running fw. */
    uint8_t hci_ver = 0;
    uint16_t hci_rev = 0, lmp_subver = 0;
    bool have_local_ver = false;
    rlen = sizeof(resp);
    memset(resp, 0, sizeof(resp));
    if (self->hci_ops && self->hci_ops->send_cmd &&
        self->hci_ops->send_cmd(self->hci_ops->priv, 0x1001, NULL, 0,
                                resp, &rlen, 5000) == 0 &&
        rlen >= 5 && resp[0] == 0) {
        have_local_ver = true;
        hci_ver = resp[1];
        hci_rev = (uint16_t)(resp[2] | (resp[3] << 8));
        if (rlen >= 9)
            lmp_subver = (uint16_t)(resp[7] | (resp[8] << 8));
    }

    uint8_t rom_version = bcfg.rom_version;
    if (cfg && cfg->rom_version == 0) {
        rlen = sizeof(resp);
        memset(resp, 0, sizeof(resp));
        if (self->hci_ops && self->hci_ops->send_cmd &&
            self->hci_ops->send_cmd(self->hci_ops->priv, 0xfc6d, NULL, 0,
                                    resp, &rlen, 5000) == 0 &&
            rlen >= 2 && resp[0] == 0 && resp[1] != 0)
            rom_version = resp[1];
    }
    if (!rom_version)
        rom_version = 1; /* RTL8852CU ROM cut 1 (eco 2) */
    self->bt.cfg.rom_version = rom_version;
    printf("[bt] controller %s hci_ver=0x%02x hci_rev=0x%04x "
           "lmp_subver=0x%04x rom_version=%u\n",
           reset_ok ? "ready" : "unresponsive", hci_ver, hci_rev,
           lmp_subver, rom_version);

    const bool fw_running = have_local_ver && lmp_subver != 0 &&
                            lmp_subver != 0x8852;
    const char *fw = (cfg && cfg->fw_path && *cfg->fw_path) ? cfg->fw_path
                                                             : "/mnt/D/rtl8852cu_fw.bin";
    self->fw_status = rtl8852cu_bt_load_fw_file(&self->bt, fw);
    if (self->fw_status != RTW_OK && fw_running) {
        printf("[bt] firmware already running; skip download\n");
        self->fw_status = RTW_OK;
    }
    return self;
}

void rtl8852cu_bt_melis_close(struct rtl8852cu_bt_melis *bt)
{
    if (!bt)
        return;
    rtl8852cu_bt_remove(&bt->bt);
    free(bt);
}

bool rtl8852cu_bt_melis_fw_loaded(const struct rtl8852cu_bt_melis *bt)
{
    return bt && bt->fw_status == RTW_OK;
}

int rtl8852cu_bt_melis_fw_status(const struct rtl8852cu_bt_melis *bt)
{
    return bt ? bt->fw_status : RTW_EINVAL;
}

const struct bt_hci_ops *rtl8852cu_bt_melis_hci_ops(
    struct rtl8852cu_bt_melis *bt)
{
    return bt ? bt->hci_ops : NULL;
}
