#include <rtthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <finsh.h>
#include <hal_uart.h>
#include <hal_queue.h>
#include <hal/sunxi_hal_common.h>
#include <sdmmc/sdmmc.h>
#include <drv/sunxi_drv_watchdog.h>
#include "board_led.h"

#define SFW_BAUD_TOOL       UART_BAUDRATE_1500000
#define SFW_BAUD_CONSOLE    UART_BAUDRATE_115200
#define SFW_CHUNK           1024u
#define SFW_MAX_SIZE        (8u * 1024u * 1024u)
#define SFW_FRAME_SIZE      (4u + 4u + SFW_CHUNK + 4u)

extern void cli_console_set_silent(int silent);

/* UART0 MMIO registers (F133/D1s) */
#define SFW_UART0_BASE      0x02500000u
#define SFW_UART_RBR        (SFW_UART0_BASE + 0x00u)
#define SFW_UART_IER        (SFW_UART0_BASE + 0x04u)
#define SFW_UART_FCR        (SFW_UART0_BASE + 0x08u)
#define SFW_UART_LSR        (SFW_UART0_BASE + 0x14u)
#define SFW_IER_RDI         0x01u
#define SFW_LSR_DR          0x01u
#define SFW_FCR_INIT        0xa3u

struct sfw_header {
    uint8_t magic[4];
    uint32_t size;
    uint32_t crc;
};

static uint32_t sfw_crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    size_t i;
    int b;
    for (i = 0; i < n; i++) {
        crc ^= p[i];
        for (b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xedb88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return crc;
}

static void sfw_uart_baud(rt_device_t dev, uart_baudrate_t baud)
{
    _uart_config_t cfg;
    cfg.baudrate = baud;
    cfg.word_length = UART_WORD_LENGTH_8;
    cfg.stop_bit = UART_STOP_BIT_1;
    cfg.parity = UART_PARITY_NONE;
    rt_device_control(dev, 0, &cfg);
}

static void sfw_rx_begin(void)
{
    uint8_t ier = hal_readb(SFW_UART_IER);
    hal_writeb((uint8_t)(ier & ~SFW_IER_RDI), SFW_UART_IER);
    hal_writeb(SFW_FCR_INIT, SFW_UART_FCR);
}

static void sfw_rx_end(void)
{
    uint8_t ier;
    hal_writeb(SFW_FCR_INIT, SFW_UART_FCR);
    ier = hal_readb(SFW_UART_IER);
    hal_writeb((uint8_t)(ier | SFW_IER_RDI), SFW_UART_IER);
}

static int sfw_rx_exact(uint8_t *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        rt_tick_t start = rt_tick_get();
        rt_tick_t limit = rt_tick_from_millisecond(2000);
        int has = 0;
        while (!has) {
            if (hal_readb(SFW_UART_LSR) & SFW_LSR_DR) {
                buf[got++] = hal_readb(SFW_UART_RBR);
                has = 1;
            } else if ((rt_tick_get() - start) >= limit) {
                return -1;
            }
        }
    }
    return 0;
}

static void sfw_tx_byte(uint8_t c)
{
    hal_uart_send(0, &c, 1);
}

int serial_fw_main(int argc, char **argv)
{
    rt_device_t dev = rt_console_get_device();
    struct sfw_header hdr;
    uint8_t *buf = NULL;
    uint8_t *frame = NULL;
    uint32_t total = 0, received = 0, seq = 0;
    uint32_t crc = 0, want;
    uint32_t nsec, i;
    struct mmc_card *card = NULL;
    const uint32_t lba_list[] = { 32800u, 73728u, 79872u };
    int failed = 0;

    (void)argc;
    (void)argv;

    if (!dev) {
        printf("SFW_ERR no_console\n");
        return -1;
    }

    printf("SFW_READY 115200\n");
    rt_thread_mdelay(100);
    cli_console_set_silent(1);
    sfw_uart_baud(dev, SFW_BAUD_TOOL);
    /* Keep higher-priority app threads from preempting the 1.5 Mbaud polled
     * UART receive (64-byte FIFO) mid-frame; interrupts/tick still run. */
    rt_enter_critical();
    int in_critical = 1;
    sfw_rx_begin();

    if (sfw_rx_exact((uint8_t *)&hdr, sizeof(hdr)) != 0) {
        failed = 1;
        goto out;
    }
    if (memcmp(hdr.magic, "SFW1", 4) != 0 || hdr.size == 0 ||
        hdr.size > SFW_MAX_SIZE || (hdr.size & 511u) != 0) {
        printf("SFW_ERR bad_header\n");
        failed = 2;
        goto out;
    }
    total = hdr.size;
    want = hdr.crc;

    buf = (uint8_t *)malloc(total);
    frame = (uint8_t *)malloc(SFW_FRAME_SIZE);
    if (!buf || !frame) {
        sfw_tx_byte('E');
        failed = 3;
        goto out;
    }

    sfw_tx_byte('H');

    while (received < total) {
        uint32_t seq_le, frame_crc, calc_crc;
        uint32_t part;
        uint8_t status;

        if (sfw_rx_exact(frame, SFW_FRAME_SIZE) != 0) {
            sfw_tx_byte('N');
            failed = 4;
            goto out;
        }
        if (memcmp(frame, "SFW1", 4) != 0) {
            sfw_tx_byte('N');
            continue;
        }
        memcpy(&seq_le, frame + 4, 4);
        if (seq_le != seq) {
            sfw_tx_byte('N');
            continue;
        }
        calc_crc = sfw_crc32(0xffffffffu, frame + 4, 4u + SFW_CHUNK) ^ 0xffffffffu;
        memcpy(&frame_crc, frame + 8 + SFW_CHUNK, 4);
        if (calc_crc != frame_crc) {
            sfw_tx_byte('N');
            continue;
        }
        part = total - received;
        if (part > SFW_CHUNK)
            part = SFW_CHUNK;
        memcpy(buf + received, frame + 8, part);
        received += part;
        seq++;
        sfw_tx_byte('A');
    }

    rt_exit_critical();
    in_critical = 0;
    cli_console_set_silent(0);
    crc = sfw_crc32(0xffffffffu, buf, total) ^ 0xffffffffu;
    if (crc != want) {
        printf("SFW_ERR crc got=%08x want=%08x\n", crc, want);
        failed = 5;
        goto out;
    }

    board_led_set(1);
    card = mmc_card_open(0);
    if (!card) {
        printf("SFW_ERR no_sd\n");
        failed = 6;
        goto out;
    }
    nsec = total / 512u;
    for (i = 0; i < sizeof(lba_list) / sizeof(lba_list[0]); i++) {
        uint32_t off = 0;
        int rc = 0;
        while (off < nsec) {
            uint32_t cnt = nsec - off;
            if (cnt > 128u)
                cnt = 128u;
            rc = mmc_block_write(card, buf + off * 512u, lba_list[i] + off, cnt);
            if (rc != 0)
                break;
            off += cnt;
        }
        printf("SFW_WRITE lba=%u nsec=%u rc=%d\n", lba_list[i], nsec, rc);
        if (rc != 0) {
            failed = 7;
            break;
        }
    }
    mmc_card_close(0);
    board_led_set(0);
    if (failed) {
        printf("SFW_ERR write_failed\n");
        goto out;
    }

    printf("SFW_DONE size=%u crc=%08x\n", total, crc);
    rt_thread_mdelay(200);
    reset_cpu();
    for (;;)
        rt_thread_mdelay(1000);

out:
    if (in_critical)
        rt_exit_critical();
    sfw_uart_baud(dev, SFW_BAUD_CONSOLE);
    sfw_rx_end();
    cli_console_set_silent(0);
    if (buf)
        free(buf);
    if (frame)
        free(frame);
    if (failed)
        printf("SFW_FAIL %d\n", failed);
    return failed ? -1 : 0;
}

FINSH_FUNCTION_EXPORT_ALIAS(serial_fw_main, __cmd_sfw, serial firmware upgrade);
