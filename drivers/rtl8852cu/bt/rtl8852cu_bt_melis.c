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
    if (rc < 0) {
        printf("[bt] usb_ctrl req=0x%02x/%u len=%u raw_rc=%d\n", req_type,
               request, (unsigned)len, rc);
        return (rc == -116 || rc == -110) ? RTW_ETIMEDOUT : RTW_EIO;
    }
    return RTW_OK;
}

static rtw_err_t usb_bulk_out(struct rtw_usb_dev *dev, const void *buf,
                              uint32_t len, uint32_t timeout_ms)
{
    uint32_t actual = 0;
    int rc = rtl8852cu_usb_bt_bulk_out(dev->ep_out, buf, len,
                                       timeout_ms ? timeout_ms : 1000, &actual);
    if (rc == -116 || rc == -110)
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
    if (rc == -116 || rc == -110) {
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
    bool h4 = false;
    if (rtl8852cu_usb_bt_has_alt1()) {
        printf("[bt] BT alt1 reported\n");
    }
    /* Clear halted endpoints before HCI. */
    int h0 = rtl8852cu_usb_bt_clear_halt(info.ep_out);
    int h1 = rtl8852cu_usb_bt_clear_halt(info.ep_in);
    int h2 = info.ep_intr ? rtl8852cu_usb_bt_clear_halt(info.ep_intr) : 0;
    printf("[bt] clear_halt out/in/intr rc=%d/%d/%d\n", h0, h1, h2);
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
    bcfg.h4 = h4;
    if (rtl8852cu_bt_probe(&self->bt, &self->usb, &k_bt_usb_ops,
                           &k_bt_os_ops, &bcfg) != RTW_OK) {
        set_err(err, err_cap, "rtl8852cu_bt_probe failed");
        free(self);
        return NULL;
    }
    self->hci_ops = rtl8852cu_bt_hci_ops(&self->bt);
    if (self->hci_ops && self->hci_ops->send_cmd) {
        uint8_t r[16];
        size_t rl = sizeof(r);
        memset(r, 0, sizeof(r));
        int rc = self->hci_ops->send_cmd(self->hci_ops->priv, 0x1001, NULL, 0,
                                         r, &rl, 2000);
        if (rc == 0 && rl >= 9) {
            printf("[bt] ROM local-ver status=%u hci_ver=0x%02x hci_rev=0x%04x "
                   "lmp_ver=0x%02x manuf=0x%04x lmp_subver=0x%04x\n",
                   r[0], r[1], (unsigned)(r[2] | (r[3] << 8)), r[4],
                   (unsigned)(r[5] | (r[6] << 8)),
                   (unsigned)(r[7] | (r[8] << 8)));
        } else {
            printf("[bt] ROM local-ver rc=%d rlen=%u\n", rc, (unsigned)rl);
        }
        rl = sizeof(r);
        memset(r, 0, sizeof(r));
        rc = self->hci_ops->send_cmd(self->hci_ops->priv, 0xfc6d, NULL, 0,
                                     r, &rl, 2000);
        if (rc == 0 && rl >= 2) {
            printf("[bt] ROM version status=%u version=%u\n", r[0], r[1]);
            if ((!cfg || cfg->rom_version == 0) && r[0] == 0 && r[1] != 0)
                self->bt.cfg.rom_version = r[1];
        } else {
            printf("[bt] ROM version query rc=%d rlen=%u\n", rc, (unsigned)rl);
        }
    }

    /* Realtek USB BT boots a ROM bootloader that only speaks the vendor
     * 0xfc20 firmware download; standard HCI Reset/Read Version stall until
     * the firmware patch is loaded. Try the 8852CU patch files first. */
    const char *fw = (cfg && cfg->fw_path && *cfg->fw_path) ? cfg->fw_path
                                                             : NULL;
    const char *candidates[3] = {
        fw, "/mnt/D/rtl8852cu_fw_v2.bin", "/mnt/D/rtl8852cu_fw.bin"
    };
    self->fw_status = RTW_EINVAL;
    for (int i = 0; i < 3; i++) {
        const char *path = candidates[i];
        if (!path || !*path)
            continue;
        if (i > 0 && fw && strcmp(path, fw) == 0)
            continue;
        self->fw_status = rtl8852cu_bt_load_fw_file(&self->bt, path);
        if (self->fw_status == RTW_OK) {
            printf("[bt] loaded RTL8852CU BT firmware: %s (rom=%u)\n",
                   path, self->bt.cfg.rom_version);
            break;
        }
    }
    if (self->fw_status != RTW_OK) {
        self->fw_status = rtl8852cu_bt_load_builtin_fw(&self->bt);
        if (self->fw_status == RTW_OK)
            printf("[bt] loaded built-in RTL8852CU BT firmware (rom=%u)\n",
                   self->bt.cfg.rom_version);
    }
    if (self->fw_status != RTW_OK) {
        set_err(err, err_cap, "RTL8852CU BT firmware not loaded");
        rtl8852cu_bt_remove(&self->bt);
        free(self);
        return NULL;
    }
    rt_thread_mdelay(200);
    if (self->hci_ops && self->hci_ops->send_cmd) {
        uint8_t r[16];
        size_t rl = sizeof(r);
        memset(r, 0, sizeof(r));
        int rc = self->hci_ops->send_cmd(self->hci_ops->priv, 0x1001, NULL, 0,
                                         r, &rl, 2000);
        if (rc == 0 && rl >= 9) {
            printf("[bt] FW local-ver status=%u hci_ver=0x%02x hci_rev=0x%04x "
                   "lmp_subver=0x%04x\n",
                   r[0], r[1], (unsigned)(r[2] | (r[3] << 8)),
                   (unsigned)(r[7] | (r[8] << 8)));
        } else {
            printf("[bt] FW local-ver rc=%d rlen=%u\n", rc, (unsigned)rl);
        }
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
