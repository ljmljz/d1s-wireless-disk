/*
 * RTL8822CS SDIO host port for Melis (SDC0 / TF socket).
 *
 * The RTL8822CS is enumerated by the Melis SD/MMC core as an SDIO card
 * (vendor 0x024c, device 0xc822).
 *
 * The Allwinner SDC0 host on this SDK completes CMD53 block-mode transfers
 * reliably, but its CMD53 byte-mode path times out.  Register accesses
 * therefore use CMD52 directly (byte reads/writes) plus the Realtek SDIO
 * indirect-register port for atomic 16/32-bit writes.  FIFO transfers always
 * use CMD53 block mode (512-byte blocks, padded as needed).
 *
 * 17-bit SDIO function-1 address map:
 *   0x00000..0x00fff   SDIO-local registers (HIMR/HISR/RX length, ...)
 *   0x10000..0x1ffff   MAC/BB registers (offset 0x0000..0xffff)
 *   0x08000 | len/4    TX FIFO (HIGH/NORMAL/LOW/EXTRA in bits 14:13)
 *   0x0e000 | seq      RX FIFO (sequence in bits 1:0)
 */
#include "rtl8822cs_sdio.h"

#include <stdlib.h>
#include <string.h>
#include <rtthread.h>
#include <sdmmc/sdio.h>
#include <sdmmc/sdmmc.h>

#define RTL8822CS_SDIO_FUNC        1u
#define RTL8822CS_SDIO_BLOCK       512u
#define SDIO_LOCAL_IND_CFG         0x40u
#define SDIO_LOCAL_IND_DATA        0x44u

static struct mmc_card *g_card;
static int g_ready;

static int fn1_rd8(struct mmc_card *card, uint32_t addr, uint8_t *val)
{
    return mmc_io_rw_direct(card, 0, RTL8822CS_SDIO_FUNC, addr, 0, val);
}

static int fn1_wr8(struct mmc_card *card, uint32_t addr, uint8_t val)
{
    return mmc_io_rw_direct(card, 1, RTL8822CS_SDIO_FUNC, addr, val, NULL);
}

/* Atomic 16/32-bit MAC register write through the SDIO local indirect port
 * (halmac w_indir_cmd52_88xx). */
static int ind_write(struct mmc_card *card, uint16_t reg, uint32_t val,
                     int size)
{
    uint8_t trigger;
    int i, rc;

    if ((rc = fn1_wr8(card, SDIO_LOCAL_IND_CFG, (uint8_t)(reg & 0xff))) != 0)
        return rc;
    if ((rc = fn1_wr8(card, SDIO_LOCAL_IND_CFG + 1,
                      (uint8_t)(reg >> 8))) != 0)
        return rc;
    for (i = 0; i < size; i++) {
        if ((rc = fn1_wr8(card, SDIO_LOCAL_IND_DATA + i,
                          (uint8_t)(val >> (i * 8)))) != 0)
            return rc;
    }
    if (size == 2)
        trigger = (uint8_t)((1u << 0) | (1u << 2) | (1u << 4));
    else if (size == 4)
        trigger = (uint8_t)((1u << 1) | (1u << 2) | (1u << 4));
    else
        trigger = (uint8_t)((1u << 2) | (1u << 4));
    if ((rc = fn1_wr8(card, SDIO_LOCAL_IND_CFG + 2, trigger)) != 0)
        return rc;
    for (i = 0; i < 50; i++) {
        uint8_t st = 0;
        if ((rc = fn1_rd8(card, SDIO_LOCAL_IND_CFG + 2, &st)) != 0)
            return rc;
        if (st & (1u << 4))
            return 0;
    }
    return -1;
}

static int mac_read(struct mmc_card *card, uint16_t reg, void *buf,
                    uint32_t len)
{
    uint8_t *p = (uint8_t *)buf;
    uint32_t i;
    int rc;

    /* Direct CMD52 byte reads are reliable for the whole 17-bit function-1
     * window (verified on MAC register 0x000a). */
    for (i = 0; i < len; i++) {
        if ((rc = fn1_rd8(card, 0x10000u | (uint32_t)reg + i, &p[i])) != 0)
            return rc;
    }
    return 0;
}

static int mac_write(struct mmc_card *card, uint16_t reg, const void *buf,
                     uint32_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    uint32_t val = 0;
    uint32_t i;
    int rc;

    if (len == 2 && (reg & 1u) == 0) {
        memcpy(&val, p, 2);
        return ind_write(card, reg, val, 2);
    }
    if (len == 4 && (reg & 3u) == 0) {
        memcpy(&val, p, 4);
        return ind_write(card, reg, val, 4);
    }
    /* 8-bit and unaligned writes: direct CMD52 byte writes (halmac does the
     * same for unaligned 16/32-bit accesses). */
    for (i = 0; i < len; i++) {
        if ((rc = fn1_wr8(card, 0x10000u | (uint32_t)reg + i, p[i])) != 0)
            return rc;
    }
    return 0;
}

static int local_read(struct mmc_card *card, uint16_t off, void *buf,
                      uint32_t len)
{
    uint8_t *p = (uint8_t *)buf;
    uint32_t i;
    int rc;

    for (i = 0; i < len; i++) {
        if ((rc = fn1_rd8(card, (uint32_t)((off + i) & 0x0fffu), &p[i])) != 0)
            return rc;
    }
    return 0;
}

static int local_write(struct mmc_card *card, uint16_t off, const void *buf,
                       uint32_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    uint32_t i;
    int rc;

    for (i = 0; i < len; i++) {
        if ((rc = fn1_wr8(card, (uint32_t)((off + i) & 0x0fffu), p[i])) != 0)
            return rc;
    }
    return 0;
}

/* FIFO transfers must be block-mode (512-byte multiples) because CMD53
 * byte-mode is broken on this host/SDK combination. */
static int fifo_xfer(uint32_t addr, void *buf, uint32_t len, int write)
{
    uint32_t total;
    uint8_t *raw = NULL, *tmp;
    int rc;

    if (!g_ready || !g_card || !buf || !len)
        return -1;
    if (addr > 0x1ffff)
        return -1;
    total = (len + RTL8822CS_SDIO_BLOCK - 1u) & ~(RTL8822CS_SDIO_BLOCK - 1u);
    if (total == 0)
        total = RTL8822CS_SDIO_BLOCK;
    if (total == len) {
        tmp = (uint8_t *)buf;
    } else {
        raw = (uint8_t *)malloc(total + 64u);
        if (!raw)
            return -1;
        tmp = (uint8_t *)(((uintptr_t)raw + 63u) & ~(uintptr_t)63u);
        if (write) {
            memcpy(tmp, buf, len);
            memset(tmp + len, 0, total - len);
        } else {
            memset(tmp, 0, total);
        }
    }

    sdio_claim_host(g_card);
    if (write)
        rc = sdio_memcpy_toio(g_card, RTL8822CS_SDIO_FUNC, addr, tmp,
                              (int)total);
    else
        rc = sdio_memcpy_fromio(g_card, RTL8822CS_SDIO_FUNC, tmp, addr,
                                (int)total);
    sdio_release_host(g_card);

    if (!write && rc == 0 && total != len)
        memcpy(buf, tmp, len);
    free(raw);
    return rc ? -1 : 0;
}

int rtl8822cs_sdio_read_addr(uint32_t addr, void *buf, uint32_t len)
{
    return fifo_xfer(addr, buf, len, 0);
}

int rtl8822cs_sdio_write_addr(uint32_t addr, const void *buf, uint32_t len)
{
    return fifo_xfer(addr, (void *)buf, len, 1);
}

int rtl8822cs_sdio_read_mac(uint16_t reg, void *buf, uint32_t len)
{
    int rc;
    if (!g_ready || !g_card || !buf || !len)
        return -1;
    sdio_claim_host(g_card);
    rc = mac_read(g_card, reg, buf, len);
    sdio_release_host(g_card);
    return rc;
}

int rtl8822cs_sdio_write_mac(uint16_t reg, const void *buf, uint32_t len)
{
    int rc;
    if (!g_ready || !g_card || !buf || !len)
        return -1;
    sdio_claim_host(g_card);
    rc = mac_write(g_card, reg, buf, len);
    sdio_release_host(g_card);
    return rc;
}

int rtl8822cs_sdio_read_local(uint16_t off, void *buf, uint32_t len)
{
    int rc;
    if (!g_ready || !g_card || !buf || !len)
        return -1;
    sdio_claim_host(g_card);
    rc = local_read(g_card, off, buf, len);
    sdio_release_host(g_card);
    return rc;
}

int rtl8822cs_sdio_write_local(uint16_t off, const void *buf, uint32_t len)
{
    int rc;
    if (!g_ready || !g_card || !buf || !len)
        return -1;
    sdio_claim_host(g_card);
    rc = local_write(g_card, off, buf, len);
    sdio_release_host(g_card);
    return rc;
}

int rtl8822cs_sdio_ready(void)
{
    return g_ready;
}

int rtl8822cs_sdio_probe(void)
{
    struct mmc_card *card;
    int ret = -1;

    if (g_ready && g_card)
        return 0;

    card = mmc_card_open(0);
    if (!card)
        return -1;
    if (card->type != MMC_TYPE_SDIO) {
        mmc_card_close(0);
        return -1;
    }

    sdio_claim_host(card);
    ret = sdio_enable_func(card, RTL8822CS_SDIO_FUNC);
    if (!ret)
        ret = sdio_set_block_size(card, RTL8822CS_SDIO_FUNC,
                                  RTL8822CS_SDIO_BLOCK);
    sdio_release_host(card);
    if (ret) {
        printf("[rtl8822cs] sdio enable_func/block_size failed rc=%d\n", ret);
        mmc_card_close(0);
        return -1;
    }

    g_card = card;
    g_ready = 1;
    printf("[rtl8822cs] SDIO ready: vendor=0x%04x device=0x%04x funcs=%u blk=%u\n",
           (unsigned)card->cis.vendor, (unsigned)card->cis.device,
           (unsigned)card->sdio_funcs, (unsigned)card->fn_bsize[1]);
    return 0;
}

void rtl8822cs_sdio_release(void)
{
    if (!g_ready)
        return;
    g_ready = 0;
    if (g_card) {
        sdio_claim_host(g_card);
        sdio_disable_func(g_card, RTL8822CS_SDIO_FUNC);
        sdio_release_host(g_card);
        mmc_card_close(0);
        g_card = NULL;
    }
}

/* App-facing glue used by main.c (mirrors the USB driver's init/present). */
int rtl8822cs_sdio_melis_init(void);
int rtl8822cs_sdio_melis_wifi_present(void);
int rtl8822cs_sdio_melis_bt_present(void);
int rtl8822cs_sdio_melis_reset(void);

int rtl8822cs_sdio_melis_init(void)
{
    return 0;
}

int rtl8822cs_sdio_melis_wifi_present(void)
{
    if (g_ready)
        return 1;
    return rtl8822cs_sdio_probe() == 0 ? 1 : 0;
}

int rtl8822cs_sdio_melis_bt_present(void)
{
    return 0;
}

int rtl8822cs_sdio_melis_reset(void)
{
    return 0;
}
