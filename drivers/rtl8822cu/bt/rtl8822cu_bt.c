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

static int bt_event_in(struct rtl8822cu_bt *bt, void *buf, uint32_t len,
                       uint32_t timeout_ms, uint32_t *actual)
{
    if (!bt->ready || !bt->usb_ops)
        return RTW_ENOSYS;
    struct rtw_usb_dev dev = bt->usb;
    if (bt->usb_ops->intr_in && dev.ep_intr)
        return bt->usb_ops->intr_in(&dev, buf, len, timeout_ms, actual);
    if (bt->usb_ops->bulk_in && dev.ep_intr) {
        dev.ep_in = dev.ep_intr;
        return bt->usb_ops->bulk_in(&dev, buf, len, timeout_ms, actual);
    }
    if (bt->usb_ops->bulk_in)
        return bt->usb_ops->bulk_in(&dev, buf, len, timeout_ms, actual);
    return RTW_ENOSYS;
}

static int bt_wait_cmd_complete(struct rtl8822cu_bt *bt, uint16_t opcode,
                                void *resp, size_t *resp_len)
{
    uint8_t ev[260];
    for (int tries = 0; tries < 8; tries++) {
        uint32_t actual = 0;
        memset(ev, 0, sizeof(ev));
        int rc = bt_event_in(bt, ev, sizeof(ev), 1000, &actual);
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
    uint8_t pkt[3 + 255];
    if (!bt || !bt->ready)
        return -1;
    /* USB HCI (btusb-compatible): commands go over the control endpoint as
     * an HCI command packet WITHOUT the H4 0x01 packet-type byte:
     *   bmRequestType=0x20 (class, host->device), bRequest=0,
     *   data = opcode_le16 + plen + params. */
    pkt[0] = (uint8_t)opcode;
    pkt[1] = (uint8_t)(opcode >> 8);
    pkt[2] = plen;
    if (plen && params)
        memcpy(&pkt[3], params, plen);
    int rc;
    if (bt->usb_ops->control)
        rc = bt->usb_ops->control(&bt->usb, 0x20, 0x00, 0, 0, pkt,
                                  (uint16_t)(plen + 3));
    else
        rc = bt_bulk_out(bt, pkt, (uint32_t)plen + 3);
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
    uint8_t *pkt = malloc((size_t)len + 4);
    if (!pkt)
        return -1;
    /* HCI ACL data over bulk OUT: handle_le16 + dlen_le16 + data, without
     * the H4 0x02 packet-type byte. */
    pkt[0] = (uint8_t)handle;
    pkt[1] = (uint8_t)(handle >> 8);
    pkt[2] = (uint8_t)len;
    pkt[3] = (uint8_t)(len >> 8);
    memcpy(&pkt[4], data, len);
    int rc = bt_bulk_out(bt, pkt, (uint32_t)len + 4);
    free(pkt);
    return rc == 0 ? 0 : -1;
}

static int rtl_recv_event(void *priv, void *buf, size_t cap, size_t *len,
                          uint32_t timeout_ms)
{
    struct rtl8822cu_bt *bt = priv;
    if (!bt || !bt->ready || !buf || !len)
        return -1;
    uint32_t actual = 0;
    int rc = bt_event_in(bt, buf, (uint32_t)cap,
                         timeout_ms ? timeout_ms : 1, &actual);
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
    if (!bt->cfg.rom_version)
        bt->cfg.rom_version = 3;
    bt->hci_ops.send_cmd = rtl_send_cmd;
    bt->hci_ops.send_acl = rtl_send_acl;
    bt->hci_ops.recv_event = rtl_recv_event;
    bt->hci_ops.now_ms = rtl_now_ms;
    bt->hci_ops.priv = bt;
    bt->ready = true;
    return RTW_OK;
}

void rtl8822cu_bt_remove(struct rtl8822cu_bt *bt)
{
    if (bt)
        bt->ready = false;
}

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

struct fw_subsec {
    uint8_t prio;
    const uint8_t *data;
    uint32_t len;
};

#define RTLBT_MAX_SUBSECS 64

int rtl8822cu_bt_prepare_fw(const void *fw, size_t len, uint8_t rom_version,
                            uint8_t key_id, uint8_t **out, size_t *out_len)
{
    if (!fw || !out || !out_len)
        return RTW_EINVAL;
    *out = NULL;
    *out_len = 0;
    const uint8_t *p = fw;
    if (len < 20 || memcmp(p, "RTBTCore", 8) != 0)
        return RTW_EINVAL;
    uint32_t nsec = rd_le32(p + 16);
    if (nsec > 64)
        return RTW_EINVAL;

    struct fw_subsec subs[RTLBT_MAX_SUBSECS];
    size_t nsub = 0;
    size_t total = 0;
    size_t off = 20;

    for (uint32_t i = 0; i < nsec; i++) {
        if (off + 8 > len)
            return RTW_EIO;
        uint32_t opcode = rd_le32(p + off);
        uint32_t slen = rd_le32(p + off + 4);
        off += 8;
        if (slen > len - off)
            return RTW_EIO;
        const uint8_t *sec = p + off;
        off += slen;

        if (opcode != 0x01 && opcode != 0x02 && opcode != 0x03)
            continue;
        if (slen < 4)
            return RTW_EIO;
        uint16_t count = rd_le16(sec);
        size_t q = 4;
        for (uint16_t j = 0; j < count; j++) {
            if (q + 8 > slen)
                return RTW_EIO;
            uint8_t eco = sec[q];
            uint8_t prio = sec[q + 1];
            uint8_t sub_key = sec[q + 2];
            uint32_t sublen = rd_le32(sec + q + 4);
            q += 8;
            if (sublen > slen - q)
                return RTW_EIO;
            if (eco == (uint8_t)(rom_version + 1) &&
                (opcode != 0x03 || (key_id != 0 && sub_key == key_id))) {
                if (nsub >= RTLBT_MAX_SUBSECS)
                    return RTW_ENOMEM;
                if (total > SIZE_MAX - sublen)
                    return RTW_ENOMEM;
                subs[nsub].prio = prio;
                subs[nsub].data = sec + q;
                subs[nsub].len = sublen;
                nsub++;
                total += sublen;
            }
            q += sublen;
        }
    }

    if (!total || !nsub)
        return RTW_EIO;
    uint8_t *buf = malloc(total);
    if (!buf)
        return RTW_ENOMEM;

    for (size_t i = 1; i < nsub; i++) {
        struct fw_subsec key = subs[i];
        size_t j = i;
        while (j > 0 && subs[j - 1].prio > key.prio) {
            subs[j] = subs[j - 1];
            j--;
        }
        subs[j] = key;
    }

    size_t pos = 0;
    for (size_t i = 0; i < nsub; i++) {
        memcpy(buf + pos, subs[i].data, subs[i].len);
        pos += subs[i].len;
    }
    *out = buf;
    *out_len = total;
    return RTW_OK;
}

static int bt_download_raw(struct rtl8822cu_bt *bt, const uint8_t *p,
                           size_t len)
{
    /* btrtl.c: frag_num = fw_len / 252 + 1; index starts at 0 and wraps at
     * 0x7f -> 1; the final fragment has index |= 0x80 (and may be zero
     * length when fw_len is an exact multiple of 252). */
    unsigned frag_num = (unsigned)(len / RTL_FRAG_LEN) + 1;
    unsigned j = 0;
    for (unsigned i = 0; i < frag_num; i++) {
        uint8_t cmd[1 + RTL_FRAG_LEN];
        uint8_t resp[2];
        size_t rlen = sizeof(resp);
        unsigned frag = RTL_FRAG_LEN;
        unsigned idx = j++;
        if (idx == 0x7f)
            j = 1;
        if (i == frag_num - 1) {
            idx |= 0x80;
            frag = (unsigned)(len % RTL_FRAG_LEN);
        }
        cmd[0] = (uint8_t)idx;
        if (frag)
            memcpy(&cmd[1], p + (size_t)i * RTL_FRAG_LEN, frag);
        int rc = rtl_send_cmd(bt, HCI_OP_DOWNLOAD_FW, cmd,
                              (uint8_t)(frag + 1), resp, &rlen, 2000);
        if (rc != 0 || (rlen >= 1 && resp[0] != 0))
            return RTW_EIO;
    }
    return RTW_OK;
}

int rtl8822cu_bt_download_fw(struct rtl8822cu_bt *bt, const void *fw, size_t len)
{
    if (!bt || !bt->ready || !fw || !len)
        return RTW_EINVAL;
    const uint8_t *p = fw;
    if (len >= 8 && memcmp(p, "RTBTCore", 8) == 0) {
        uint8_t *patch = NULL;
        size_t plen = 0;
        int rc = rtl8822cu_bt_prepare_fw(fw, len, bt->cfg.rom_version,
                                         bt->cfg.key_id, &patch, &plen);
        if (rc != RTW_OK)
            return rc;
        rc = bt_download_raw(bt, patch, plen);
        free(patch);
        return rc;
    }
    return bt_download_raw(bt, p, len);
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
    return &bt->hci_ops;
}
