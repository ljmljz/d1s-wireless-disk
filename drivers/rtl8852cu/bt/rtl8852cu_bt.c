/*
 * RTL8852CU Bluetooth HCI transport.
 *
 * The Wi-Fi vendor tree contains only BT coexistence, not the BT host.  This
 * file is the USB HCI transport plus Realtek's 0xfc20 firmware download.  The
 * firmware itself is not vendored; see scripts/fetch-bt-firmware.sh.
 */
#include "rtl8852cu_bt.h"
#include "rtl8852cu_bt_fw_data.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>

#define RTL_FRAG_LEN 252
#define HCI_OP_DOWNLOAD_FW 0xfc20

static int bt_bulk_out(struct rtl8852cu_bt *bt, const void *buf, uint32_t len)
{
    if (!bt->ready || !bt->usb_ops || !bt->usb_ops->bulk_out)
        return RTW_ENOSYS;
    return bt->usb_ops->bulk_out(&bt->usb, buf, len, 1000);
}

static int bt_event_in(struct rtl8852cu_bt *bt, void *buf, uint32_t len,
                       uint32_t timeout_ms, uint32_t *actual)
{
    if (!bt->ready || !bt->usb_ops)
        return RTW_ENOSYS;
    struct rtw_usb_dev dev = bt->usb;
    if (bt->cfg.h4) {
        if (bt->usb_ops->bulk_in)
            return bt->usb_ops->bulk_in(&dev, buf, len, timeout_ms, actual);
        return RTW_ENOSYS;
    }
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

static int bt_wait_cmd_complete(struct rtl8852cu_bt *bt, uint16_t opcode,
                                void *resp, size_t *resp_len,
                                uint32_t timeout_ms)
{
    uint8_t ev[260];
    uint32_t wait_ms = timeout_ms ? timeout_ms : 2000;
    uint64_t now = bt->os && bt->os->now_us ? bt->os->now_us() : 0;
    uint64_t deadline = now + (uint64_t)wait_ms * 1000ull;
    for (;;) {
        uint32_t actual = 0;
        uint64_t cur = bt->os && bt->os->now_us ? bt->os->now_us() : now;
        if (now && cur >= deadline)
            return RTW_ETIMEDOUT;
        uint32_t remain_ms = now ? (uint32_t)((deadline - cur + 999ull) / 1000ull)
                                 : wait_ms;
        uint32_t slice = remain_ms > 250 ? 250 : remain_ms;
        if (!slice)
            slice = 1;
        memset(ev, 0, sizeof(ev));
        int rc = bt_event_in(bt, ev, sizeof(ev), slice, &actual);
        if (rc == RTW_ETIMEDOUT)
            continue;
        if (rc != 0)
            return rc;
        if (actual < 7 || ev[0] != 0x04)
            continue;
        if (ev[1] == 0x0e) {
            /* Command Complete: [3]=num_cmds, [4:5]=opcode, [6..]=return params */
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
            } else if (resp_len) {
                *resp_len = 0;
            }
            return RTW_OK;
        }
        if (ev[1] == 0x0f) {
            /* Command Status: [3]=status, [4]=num_cmds, [5:6]=opcode */
            uint16_t got = (uint16_t)(ev[5] | (ev[6] << 8));
            if (got != opcode)
                continue;
            if (resp && resp_len) {
                size_t cap = *resp_len;
                if (cap >= 1)
                    ((uint8_t *)resp)[0] = ev[3];
                *resp_len = cap >= 1 ? 1 : 0;
            } else if (resp_len) {
                *resp_len = 0;
            }
            return RTW_OK;
        }
    }
}

static int rtl_send_cmd(void *priv, uint16_t opcode, const void *params,
                        uint8_t plen, void *resp, size_t *resp_len,
                        uint32_t timeout_ms)
{
    struct rtl8852cu_bt *bt = priv;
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
    if (bt->cfg.h4) {
        uint8_t h4pkt[1 + 3 + 255];
        h4pkt[0] = 0x01; /* HCI Command packet type */
        memcpy(&h4pkt[1], pkt, (size_t)plen + 3);
        rc = bt_bulk_out(bt, h4pkt, (uint32_t)plen + 4);
    } else if (bt->usb_ops->control) {
        rc = bt->usb_ops->control(&bt->usb, 0x20, 0x00, 0, 0, pkt,
                                  (uint16_t)(plen + 3));
    } else {
        rc = bt_bulk_out(bt, pkt, (uint32_t)plen + 3);
    }
    if (rc != 0) {
        fprintf(stderr, "[bt] cmd op=0x%04x control failed rc=%d\n", opcode, rc);
        return -1;
    }
    rc = bt_wait_cmd_complete(bt, opcode, resp, resp_len, timeout_ms);
    if (rc != 0)
        fprintf(stderr, "[bt] cmd op=0x%04x wait complete failed rc=%d\n", opcode, rc);
    return rc == 0 ? 0 : -1;
}

static int rtl_send_acl(void *priv, uint16_t handle, const void *data,
                        uint16_t len)
{
    struct rtl8852cu_bt *bt = priv;
    if (!bt || !bt->ready || !data)
        return -1;
    bool h4 = bt->cfg.h4;
    uint8_t *pkt = malloc((size_t)len + 5);
    if (!pkt)
        return -1;
    /* HCI ACL data over bulk OUT: handle_le16 + dlen_le16 + data.  Legacy
     * USB HCI has no H4 packet-type byte; bulk serialization mode prefixes
     * H4 0x02. */
    size_t off = 0;
    if (h4)
        pkt[off++] = 0x02;
    pkt[off + 0] = (uint8_t)handle;
    pkt[off + 1] = (uint8_t)(handle >> 8);
    pkt[off + 2] = (uint8_t)len;
    pkt[off + 3] = (uint8_t)(len >> 8);
    memcpy(&pkt[off + 4], data, len);
    int rc = bt_bulk_out(bt, pkt, (uint32_t)(len + off + 4));
    free(pkt);
    return rc == 0 ? 0 : -1;
}

static int rtl_recv_event(void *priv, void *buf, size_t cap, size_t *len,
                          uint32_t timeout_ms)
{
    struct rtl8852cu_bt *bt = priv;
    (void)timeout_ms;
    if (!bt || !bt->ready || !buf || !len)
        return -1;
    uint32_t actual = 0;
    int rc = bt_event_in(bt, buf, (uint32_t)cap, timeout_ms ? timeout_ms : 1, &actual);
    if (rc != 0)
        return -1;
    *len = actual;
    return 0;
}

static uint32_t rtl_now_ms(void *priv)
{
    struct rtl8852cu_bt *bt = priv;
    if (!bt || !bt->os || !bt->os->now_us)
        return 0;
    return (uint32_t)(bt->os->now_us() / 1000u);
}

int rtl8852cu_bt_probe(struct rtl8852cu_bt *bt, const struct rtw_usb_dev *usb,
                       const struct rtw_usb_ops *usb_ops,
                       const struct rtw_os_ops *os,
                       const struct rtl8852cu_bt_config *cfg)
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
        bt->cfg.rom_version = 1; /* RTL8852CU ROM cut 1 (eco 2) */
    bt->hci_ops.send_cmd = rtl_send_cmd;
    bt->hci_ops.send_acl = rtl_send_acl;
    bt->hci_ops.recv_event = rtl_recv_event;
    bt->hci_ops.now_ms = rtl_now_ms;
    bt->hci_ops.priv = bt;
    bt->ready = true;
    return RTW_OK;
}

void rtl8852cu_bt_remove(struct rtl8852cu_bt *bt)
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

/* Classic Realtek EPATCH v1 ("Realtech") used by rtl8852cu_fw.bin (and the
 * other btrtl firmware files). Layout: 8-byte signature, u32 fw_version,
 * u16 num_patches, then num_patches chip-id u16s, patch-length u16s and
 * patch-offset u32s; the tail before the 4-byte extension signature carries
 * the patch instructions (project id). Selecting chip_id == rom_version + 1
 * mirrors Linux btrtl. The selected patch is copied and the 4-byte version
 * stamp is appended, exactly what rtl_download_firmware expects. */
static int prepare_fw_realtech(const uint8_t *fw, size_t len,
                               uint8_t rom_version, uint8_t **out,
                               size_t *out_len)
{
    static const uint8_t ext_sig[4] = {0x51, 0x04, 0xfd, 0x77};
    if (len < 18 || memcmp(fw, "Realtech", 8) != 0)
        return RTW_EINVAL;
    if (memcmp(fw + len - sizeof(ext_sig), ext_sig, sizeof(ext_sig)) != 0)
        return RTW_EINVAL;
    /* Locate project-id instruction walking backwards from the extension. */
    size_t p = len - sizeof(ext_sig);
    int project_id = -1;
    while (p >= 14 + 3) {
        uint8_t data = fw[p - 3];
        uint8_t ilen = fw[p - 2];
        uint8_t op = fw[p - 1];
        p -= 3;
        if (op == 0xff)
            break;
        if (ilen == 0)
            return RTW_EIO;
        if (op == 0 && ilen == 1) {
            project_id = data;
            break;
        }
        if (p < ilen)
            return RTW_EIO;
        p -= ilen;
    }
    if (project_id < 0)
        return RTW_EIO;

    uint32_t fw_version = rd_le32(fw + 8);
    uint16_t num_patches = rd_le16(fw + 12);
    if (num_patches == 0 || num_patches > 16)
        return RTW_EIO;
    size_t need = 14 + (size_t)num_patches * 8 + sizeof(ext_sig);
    if (len < need)
        return RTW_EIO;
    const uint8_t *chip_ids = fw + 14;
    const uint8_t *patch_lens = chip_ids + (size_t)num_patches * 2;
    const uint8_t *patch_offs = patch_lens + (size_t)num_patches * 2;
    uint32_t patch_off = 0;
    uint16_t patch_len = 0;
    for (uint16_t i = 0; i < num_patches; i++) {
        uint16_t chip_id = rd_le16(chip_ids + (size_t)i * 2);
        if (chip_id == (uint16_t)(rom_version + 1)) {
            patch_len = rd_le16(patch_lens + (size_t)i * 2);
            patch_off = rd_le32(patch_offs + (size_t)i * 4);
            break;
        }
    }
    if (!patch_off || patch_len < 4 ||
        patch_off > len || patch_len > len - patch_off)
        return RTW_EIO;
    uint8_t *buf = malloc(patch_len);
    if (!buf)
        return RTW_ENOMEM;
    memcpy(buf, fw + patch_off, patch_len - 4);
    buf[patch_len - 4] = (uint8_t)(fw_version & 0xff);
    buf[patch_len - 3] = (uint8_t)((fw_version >> 8) & 0xff);
    buf[patch_len - 2] = (uint8_t)((fw_version >> 16) & 0xff);
    buf[patch_len - 1] = (uint8_t)((fw_version >> 24) & 0xff);
    *out = buf;
    *out_len = patch_len;
    return RTW_OK;
}

int rtl8852cu_bt_prepare_fw(const void *fw, size_t len, uint8_t rom_version,
                            uint8_t key_id, uint8_t **out, size_t *out_len)
{
    if (!fw || !out || !out_len)
        return RTW_EINVAL;
    *out = NULL;
    *out_len = 0;
    const uint8_t *p = fw;
    if (len >= 8 && memcmp(p, "Realtech", 8) == 0)
        return prepare_fw_realtech(p, len, rom_version, out, out_len);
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

static int bt_download_raw(struct rtl8852cu_bt *bt, const uint8_t *p,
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
        memset(resp, 0, sizeof(resp));
        int rc = rtl_send_cmd(bt, HCI_OP_DOWNLOAD_FW, cmd,
                              (uint8_t)(frag + 1), resp, &rlen, 10000);
        if (rc != 0 || rlen < 1 || resp[0] != 0) {
            fprintf(stderr, "[bt] fw fragment %u/%u idx=0x%02x failed rc=%d rlen=%zu status=%u\n",
                    i, frag_num, idx, rc, rlen, rlen ? resp[0] : 0xff);
            return RTW_EIO;
        }
    }
    return RTW_OK;
}

int rtl8852cu_bt_download_fw(struct rtl8852cu_bt *bt, const void *fw, size_t len)
{
    if (!bt || !bt->ready || !fw || !len)
        return RTW_EINVAL;
    const uint8_t *p = fw;
    if (len >= 8 && (memcmp(p, "RTBTCore", 8) == 0 ||
                     memcmp(p, "Realtech", 8) == 0)) {
        uint8_t *patch = NULL;
        size_t plen = 0;
        int rc = rtl8852cu_bt_prepare_fw(fw, len, bt->cfg.rom_version,
                                         bt->cfg.key_id, &patch, &plen);
        if (rc != RTW_OK)
            return rc;
        rc = bt_download_raw(bt, patch, plen);
        free(patch);
        return rc;
    }
    return bt_download_raw(bt, p, len);
}

static int read_whole_file(const char *path, uint8_t **out, size_t *out_len)
{
    *out = NULL;
    *out_len = 0;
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
    if (got != (size_t)n) {
        free(buf);
        return RTW_EIO;
    }
    *out = buf;
    *out_len = got;
    return RTW_OK;
}

int rtl8852cu_bt_load_fw_file_cfg(struct rtl8852cu_bt *bt, const char *fw_path,
                                  const char *cfg_path)
{
    if (!bt || !fw_path)
        return RTW_EINVAL;
    uint8_t *fw = NULL;
    size_t fw_len = 0;
    int rc = read_whole_file(fw_path, &fw, &fw_len);
    if (rc != RTW_OK)
        return rc;

    const uint8_t *raw = fw;
    size_t raw_len = fw_len;
    uint8_t *patch = NULL;
    size_t patch_len = 0;
    if (fw_len >= 8 && (memcmp(fw, "RTBTCore", 8) == 0 ||
                        memcmp(fw, "Realtech", 8) == 0)) {
        rc = rtl8852cu_bt_prepare_fw(fw, fw_len, bt->cfg.rom_version,
                                     bt->cfg.key_id, &patch, &patch_len);
        if (rc != RTW_OK) {
            fprintf(stderr, "[bt] firmware parse failed (%s rc=%d rom=%u)\n",
                    fw_path, rc, bt->cfg.rom_version);
            free(fw);
            return rc;
        }
        raw = patch;
        raw_len = patch_len;
    }

    uint8_t *cfg = NULL;
    size_t cfg_len = 0;
    if (cfg_path && cfg_path[0] && bt->cfg.key_id == 0 &&
        access(cfg_path, R_OK) == 0) {
        if (read_whole_file(cfg_path, &cfg, &cfg_len) != RTW_OK) {
            cfg = NULL;
            cfg_len = 0;
        }
    }
    if (cfg_len) {
        uint8_t *joined = malloc(patch_len + cfg_len);
        if (!joined) {
            free(cfg); free(patch); free(fw);
            return RTW_ENOMEM;
        }
        memcpy(joined, raw, raw_len);
        memcpy(joined + raw_len, cfg, cfg_len);
        if (raw == patch)
            free(patch);
        patch = joined;
        raw = joined;
        raw_len += cfg_len;
        free(cfg);
        rc = bt_download_raw(bt, raw, raw_len);
        free(patch);
        free(fw);
        return rc;
    }
    rc = bt_download_raw(bt, raw, raw_len);
    free(patch);
    free(fw);
    return rc;
}

int rtl8852cu_bt_load_fw_file(struct rtl8852cu_bt *bt, const char *path)
{
    if (!bt || !path)
        return RTW_EINVAL;
    char cfg_path[512];
    cfg_path[0] = 0;
    const char *slash = strrchr(path, '/');
    const char *base = slash ? slash + 1 : path;
    const char *mark = strstr(base, "_fw");
    if (mark) {
        size_t dirlen = slash ? (size_t)(slash - path + 1) : 0;
        snprintf(cfg_path, sizeof(cfg_path), "%.*s%.*s_config.bin",
                 (int)dirlen, path, (int)(mark - base), base);
    }
    return rtl8852cu_bt_load_fw_file_cfg(bt, path,
                                         cfg_path[0] ? cfg_path : NULL);
}

int rtl8852cu_bt_load_builtin_fw(struct rtl8852cu_bt *bt)
{
    if (!bt || !bt->ready || !rtl8852cu_bt_fw_v2_len)
        return RTW_EINVAL;
    uint8_t *patch = NULL;
    size_t patch_len = 0;
    int rc = rtl8852cu_bt_prepare_fw(rtl8852cu_bt_fw_v2_data,
                                     rtl8852cu_bt_fw_v2_len,
                                     bt->cfg.rom_version, bt->cfg.key_id,
                                     &patch, &patch_len);
    if (rc != RTW_OK)
        return rc;
    size_t cfg_len = (bt->cfg.key_id == 0) ? rtl8852cu_bt_cfg_len : 0;
    if (!cfg_len) {
        rc = bt_download_raw(bt, patch, patch_len);
        free(patch);
        return rc;
    }
    uint8_t *joined = (uint8_t *)malloc(patch_len + cfg_len);
    if (!joined) {
        free(patch);
        return RTW_ENOMEM;
    }
    memcpy(joined, patch, patch_len);
    memcpy(joined + patch_len, rtl8852cu_bt_cfg_data, cfg_len);
    free(patch);
    rc = bt_download_raw(bt, joined, patch_len + cfg_len);
    free(joined);
    return rc;
}

const struct bt_hci_ops *rtl8852cu_bt_hci_ops(struct rtl8852cu_bt *bt)
{
    if (!bt || !bt->ready)
        return NULL;
    return &bt->hci_ops;
}
