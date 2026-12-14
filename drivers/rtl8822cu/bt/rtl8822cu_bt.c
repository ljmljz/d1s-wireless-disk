/*
 * RTL8822CU Bluetooth HCI transport.
 *
 * The Wi-Fi vendor tree contains only BT coexistence, not the BT host.  This
 * file is the USB HCI transport plus Realtek's 0xfc20 firmware download.  The
 * firmware itself is not vendored; see scripts/fetch-bt-firmware.sh.
 */
#include "rtl8822cu_bt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RTL_FRAG_LEN 252
#define HCI_OP_DOWNLOAD_FW 0xfc20

static int bt_bulk_out(struct rtl8822cu_bt *bt, const void *buf, uint32_t len)
{
    if (!bt->ready || !bt->usb_ops || !bt->usb_ops->bulk_out)
        return RTW_ENOSYS;
    return bt->usb_ops->bulk_out(&bt->usb, buf, len, 1000);
}

static int bt_bulk_in(struct rtl8822cu_bt *bt, void *buf, uint32_t len,
                      uint32_t *actual)
{
    if (!bt->ready || !bt->usb_ops)
        return RTW_ENOSYS;
    if (bt->usb_ops->bulk_in)
        return bt->usb_ops->bulk_in(&bt->usb, buf, len, 1000, actual);
    if (bt->usb_ops->intr_in)
        return bt->usb_ops->intr_in(&bt->usb, buf, len, 1000, actual);
    return RTW_ENOSYS;
}

static int bt_wait_cmd_complete(struct rtl8822cu_bt *bt, uint16_t opcode,
                                void *resp, size_t *resp_len)
{
    uint8_t ev[260];
    for (int tries = 0; tries < 8; tries++) {
        uint32_t actual = 0;
        memset(ev, 0, sizeof(ev));
        int rc = bt_bulk_in(bt, ev, sizeof(ev), &actual);
        if (rc != 0)
            return rc;
        if (actual < 7 || ev[0] != 0x04 || ev[1] != 0x0e)
            continue;
        uint16_t got = (uint16_t)(ev[4] | (ev[5] << 8));
        if (got != opcode)
            continue;
        size_t n = actual - 6;
        if (resp && resp_len) {
            size_t cap = *resp_len;
            if (n > cap)
                n = cap;
            memcpy(resp, &ev[6], n);
            *resp_len = n;
        }
        return RTW_OK;
    }
    return RTW_ETIMEDOUT;
}

static int rtl_send_cmd(void *priv, uint16_t opcode, const void *params,
                        uint8_t plen, void *resp, size_t *resp_len,
                        uint32_t timeout_ms)
{
    struct rtl8822cu_bt *bt = priv;
    (void)timeout_ms;
    uint8_t pkt[4 + 255];
    if (!bt || !bt->ready)
        return -1;
    pkt[0] = 0x01;
    pkt[1] = (uint8_t)opcode;
    pkt[2] = (uint8_t)(opcode >> 8);
    pkt[3] = plen;
    if (plen && params)
        memcpy(&pkt[4], params, plen);
    int rc = bt_bulk_out(bt, pkt, (uint32_t)plen + 4);
    if (rc != 0)
        return -1;
    rc = bt_wait_cmd_complete(bt, opcode, resp, resp_len);
    return rc == 0 ? 0 : -1;
}

static int rtl_send_acl(void *priv, uint16_t handle, const void *data,
                        uint16_t len)
{
    struct rtl8822cu_bt *bt = priv;
    if (!bt || !bt->ready || !data)
        return -1;
    uint8_t *pkt = malloc((size_t)len + 5);
    if (!pkt)
        return -1;
    pkt[0] = 0x02;
    pkt[1] = (uint8_t)handle;
    pkt[2] = (uint8_t)(handle >> 8);
    pkt[3] = (uint8_t)len;
    pkt[4] = (uint8_t)(len >> 8);
    memcpy(&pkt[5], data, len);
    int rc = bt_bulk_out(bt, pkt, (uint32_t)len + 4);
    free(pkt);
    return rc == 0 ? 0 : -1;
}

static int rtl_recv_event(void *priv, void *buf, size_t cap, size_t *len,
                          uint32_t timeout_ms)
{
    struct rtl8822cu_bt *bt = priv;
    (void)timeout_ms;
    if (!bt || !bt->ready || !buf || !len)
        return -1;
    uint32_t actual = 0;
    int rc = bt_bulk_in(bt, buf, (uint32_t)cap, &actual);
    if (rc != 0)
        return -1;
    *len = actual;
    return 0;
}

static uint32_t rtl_now_ms(void *priv)
{
    struct rtl8822cu_bt *bt = priv;
    if (!bt || !bt->os || !bt->os->now_us)
        return 0;
    return (uint32_t)(bt->os->now_us() / 1000u);
}

static const struct bt_hci_ops k_hci_ops = {
    .send_cmd = rtl_send_cmd,
    .send_acl = rtl_send_acl,
    .recv_event = rtl_recv_event,
    .now_ms = rtl_now_ms,
};

int rtl8822cu_bt_probe(struct rtl8822cu_bt *bt, const struct rtw_usb_dev *usb,
                       const struct rtw_usb_ops *usb_ops,
                       const struct rtw_os_ops *os,
                       const struct rtl8822cu_bt_config *cfg)
{
    if (!bt || !usb || !usb_ops || !cfg)
        return RTW_EINVAL;
    memset(bt, 0, sizeof(*bt));
    bt->usb = *usb;
    bt->usb.ep_in = cfg->ep_acl_in;
    bt->usb.ep_out = cfg->ep_acl_out;
    bt->usb.ep_intr = cfg->ep_evt;
    bt->usb_ops = usb_ops;
    bt->os = os;
    bt->cfg = *cfg;
    bt->ready = true;
    return RTW_OK;
}

void rtl8822cu_bt_remove(struct rtl8822cu_bt *bt)
{
    if (bt)
        bt->ready = false;
}

int rtl8822cu_bt_download_fw(struct rtl8822cu_bt *bt, const void *fw, size_t len)
{
    if (!bt || !bt->ready || !fw || !len)
        return RTW_EINVAL;
    const uint8_t *p = fw;
    size_t left = len;
    int index = 1;
    while (left) {
        size_t frag = left > RTL_FRAG_LEN ? RTL_FRAG_LEN : left;
        uint8_t cmd[1 + RTL_FRAG_LEN];
        uint8_t resp[2];
        size_t rlen = sizeof(resp);
        int idx = index++;
        if (idx == 0x7f)
            index = 1;
        if (left <= RTL_FRAG_LEN)
            idx |= 0x80;
        cmd[0] = (uint8_t)idx;
        memcpy(&cmd[1], p, frag);
        int rc = rtl_send_cmd(bt, HCI_OP_DOWNLOAD_FW, cmd, (uint8_t)(frag + 1),
                              resp, &rlen, 2000);
        if (rc != 0 || (rlen >= 1 && resp[0] != 0))
            return RTW_EIO;
        p += frag;
        left -= frag;
    }
    return RTW_OK;
}

int rtl8822cu_bt_load_fw_file(struct rtl8822cu_bt *bt, const char *path)
{
    if (!bt || !path)
        return RTW_EINVAL;
    FILE *f = fopen(path, "rb");
    if (!f)
        return RTW_EIO;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return RTW_EIO;
    }
    long n = ftell(f);
    if (n <= 0) {
        fclose(f);
        return RTW_EIO;
    }
    rewind(f);
    uint8_t *buf = malloc((size_t)n);
    if (!buf) {
        fclose(f);
        return RTW_ENOMEM;
    }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    int rc = got == (size_t)n ? rtl8822cu_bt_download_fw(bt, buf, got) : RTW_EIO;
    free(buf);
    return rc;
}

const struct bt_hci_ops *rtl8822cu_bt_hci_ops(struct rtl8822cu_bt *bt)
{
    if (!bt || !bt->ready)
        return NULL;
    return &k_hci_ops;
}
