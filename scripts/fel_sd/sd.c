#include <xboot.h>

#define PIO_BASE   0x02000000u
#define PF_BANK    (PIO_BASE + 5u * 0x30u)
#define PF_CFG     (PF_BANK + 0x00u)
#define PF_DAT     (PF_BANK + 0x10u)
#define PF_PULL    (PF_BANK + 0x24u)

#define PIN_CLK    2u
#define PIN_CMD    3u
#define PIN_D0     1u
#define PIN_D3     4u

#define B_CLK      (1u << PIN_CLK)
#define B_CMD      (1u << PIN_CMD)
#define B_D0       (1u << PIN_D0)
#define B_D3       (1u << PIN_D3)

#define PARAMS_ADDR 0x30000u

struct params {
    uint32_t op;
    uint32_t lba;
    uint32_t count;
    uint32_t buf;
    uint32_t result;
    uint32_t card_type;
    uint32_t progress;
    uint32_t init_delay;
    uint32_t data_delay;
};

static volatile uint32_t *const pf_dat = (volatile uint32_t *)PF_DAT;
static uint32_t g_delay;
static volatile uint32_t g_dbg;

static inline void delay_loop(void)
{
    uint32_t n = g_delay;
    while (n--)
        __asm__ volatile ("nop");
}

static inline void cs_low(void)
{
    *pf_dat &= ~B_D3;
}

static inline void cs_high(void)
{
    *pf_dat |= B_D3;
}

static inline uint8_t spi_xfer(uint8_t out)
{
    uint32_t d = *pf_dat & ~(B_CMD | B_CLK);
    uint8_t in = 0;
    for (int i = 7; i >= 0; i--) {
        if (out & (1u << i))
            d |= B_CMD;
        else
            d &= ~B_CMD;
        *pf_dat = d;
        delay_loop();
        *pf_dat = d | B_CLK;
        delay_loop();
        if (*pf_dat & B_D0)
            in |= (uint8_t)(1u << i);
        *pf_dat = d;
    }
    return in;
}

static inline void spi_ff(int n)
{
    while (n-- > 0)
        (void)spi_xfer(0xff);
}

static uint8_t crc7(const uint8_t *d, int n)
{
    uint8_t crc = 0;
    for (int i = 0; i < n; i++) {
        for (int b = 7; b >= 0; b--) {
            uint8_t bit = (uint8_t)((d[i] >> b) & 1u);
            uint8_t msb = (uint8_t)((crc >> 6) & 1u);
            crc = (uint8_t)((crc << 1) & 0x7fu);
            if (bit ^ msb)
                crc ^= 0x09u;
        }
    }
    return (uint8_t)((crc << 1) | 1u);
}

static uint16_t crc16(const uint8_t *d, int n)
{
    uint16_t crc = 0;
    for (int i = 0; i < n; i++) {
        crc ^= (uint16_t)d[i] << 8;
        for (int b = 0; b < 8; b++)
            crc = (uint16_t)((crc & 0x8000) ? ((crc << 1) ^ 0x1021) : (crc << 1));
    }
    return crc;
}

static int sd_wait_r1(uint8_t *out)
{
    for (int i = 0; i < 64; i++) {
        uint8_t r = spi_xfer(0xff);
        if (!(r & 0x80)) {
            *out = r;
            return 0;
        }
    }
    return -1;
}

static int sd_cmd(uint8_t cmd, uint32_t arg, uint8_t *extra, int extra_len)
{
    uint8_t pkt[6];
    pkt[0] = (uint8_t)(0x40 | cmd);
    pkt[1] = (uint8_t)(arg >> 24);
    pkt[2] = (uint8_t)(arg >> 16);
    pkt[3] = (uint8_t)(arg >> 8);
    pkt[4] = (uint8_t)arg;
    pkt[5] = crc7(pkt, 5);
    for (int i = 0; i < 6; i++)
        (void)spi_xfer(pkt[i]);
    uint8_t r1;
    if (sd_wait_r1(&r1) != 0)
        return -1;
    for (int i = 0; i < extra_len; i++)
        extra[i] = spi_xfer(0xff);
    return r1;
}

static int sd_init(uint32_t *sdhc_out)
{
    /* PF0..5: input,output,input,output(mosi),output(cs),input(clk) */
    write32(PF_CFG, 0x00011100u);
    write32(PF_PULL, 0x00000004u);
    /* CS high, MOSI high, CLK low */
    write32(PF_DAT, B_D3 | B_CMD);

    spi_ff(20);

    int r1 = -1;
    for (int retry = 0; retry < 10; retry++) {
        cs_low();
        spi_ff(2);
        r1 = sd_cmd(0, 0, 0, 0);
        g_dbg = (uint32_t)r1;
        cs_high();
        spi_ff(2);
        if (r1 == 0x01)
            break;
        for (volatile int j = 0; j < 100000; j++)
            __asm__ volatile ("nop");
    }
    if (r1 != 0x01)
        return -10;

    /* CMD8: interface condition, 2.7-3.6V, check pattern 0x1AA */
    uint8_t r7[4] = {0, 0, 0, 0};
    cs_low();
    r1 = sd_cmd(8, 0x000001AAu, r7, 4);
    cs_high();
    spi_ff(2);
    int v2 = 0;
    if (r1 == 0x01) {
        if (r7[2] != 0x01 || r7[3] != 0xAA)
            return -11;
        v2 = 1;
    } else if (r1 < 0 || !(r1 & 0x04)) {
        return -12;
    }

    /* CMD59: CRC off */
    cs_low();
    r1 = sd_cmd(59, 0, 0, 0);
    cs_high();
    spi_ff(2);

    /* ACMD41 loop with HCS */
    int ready = 0;
    for (int i = 0; i < 500; i++) {
        cs_low();
        r1 = sd_cmd(55, 0, 0, 0);
        cs_high();
        spi_ff(1);
        if (r1 < 0 || (r1 & 0x7e))
            continue;
        cs_low();
        r1 = sd_cmd(41, 0x40000000u, 0, 0);
        cs_high();
        spi_ff(1);
        if (r1 == 0) {
            ready = 1;
            break;
        }
        if (r1 < 0 || (r1 & 0x7e))
            return -13;
        for (volatile int j = 0; j < 2000; j++)
            __asm__ volatile ("nop");
    }
    if (!ready)
        return -14;

    /* CMD58: OCR */
    uint8_t ocr[4] = {0, 0, 0, 0};
    cs_low();
    r1 = sd_cmd(58, 0, ocr, 4);
    cs_high();
    spi_ff(2);
    if (r1 != 0)
        return -15;

    int sdhc = v2 && (ocr[0] & 0x40) ? 1 : 0;
    if (!sdhc) {
        cs_low();
        r1 = sd_cmd(16, 512, 0, 0);
        cs_high();
        spi_ff(2);
        if (r1 != 0)
            return -16;
    }
    *sdhc_out = (uint32_t)sdhc;
    return 0;
}

static int sd_wait_ready(void)
{
    for (int i = 0; i < 200000; i++) {
        if (spi_xfer(0xff) == 0xff)
            return 0;
    }
    return -1;
}

static int sd_write_sector(uint32_t lba, const uint8_t *buf, int sdhc)
{
    uint32_t addr = sdhc ? lba : (lba * 512u);
    cs_high();
    spi_ff(1);
    if (sd_wait_ready() != 0)
        return -20;
    cs_low();
    int r1 = sd_cmd(24, addr, 0, 0);
    if (r1 != 0) {
        cs_high(); spi_ff(2);
        return -21;
    }
    (void)spi_xfer(0xfe);
    for (int i = 0; i < 512; i++)
        (void)spi_xfer(buf[i]);
    uint16_t c = crc16(buf, 512);
    (void)spi_xfer((uint8_t)(c >> 8));
    (void)spi_xfer((uint8_t)c);
    uint8_t resp = spi_xfer(0xff);
    if ((resp & 0x1f) != 0x05) {
        cs_high(); spi_ff(2);
        return -22;
    }
    if (sd_wait_ready() != 0) {
        cs_high(); spi_ff(2);
        return -23;
    }
    cs_high();
    spi_ff(1);
    return 0;
}

static int sd_read_sector(uint32_t lba, uint8_t *buf, int sdhc)
{
    uint32_t addr = sdhc ? lba : (lba * 512u);
    cs_low();
    int r1 = sd_cmd(17, addr, 0, 0);
    if (r1 != 0) {
        cs_high(); spi_ff(2);
        return -30;
    }
    uint8_t tok = 0xff;
    for (int i = 0; i < 200000; i++) {
        tok = spi_xfer(0xff);
        if (tok == 0xfe)
            break;
        if (tok != 0xff)
            break;
    }
    if (tok != 0xfe) {
        cs_high(); spi_ff(2);
        return -31;
    }
    for (int i = 0; i < 512; i++)
        buf[i] = spi_xfer(0xff);
    spi_ff(2);
    cs_high();
    spi_ff(2);
    return 0;
}

void sd_main(void)
{
    struct params *p = (struct params *)PARAMS_ADDR;
    p->result = 0xffffffffu;
    p->card_type = 0;
    p->progress = 0;

    g_delay = p->init_delay ? p->init_delay : 2000;
    int rc = sd_init(&p->card_type);
    if (rc != 0) {
        p->result = (uint32_t)rc;
        p->progress = g_dbg;
        return;
    }
    if (p->op == 0) {
        p->result = 0;
        return;
    }
    int sdhc = (int)p->card_type;
    uint8_t *src = (uint8_t *)(unsigned long)p->buf;
    g_delay = p->data_delay;
    if (p->op == 1) {
        for (uint32_t i = 0; i < p->count; i++) {
            rc = sd_write_sector(p->lba + i, src + (size_t)i * 512u, sdhc);
            if (rc != 0) {
                p->result = 0x80000000u | (uint32_t)(-rc);
                p->progress = i;
                return;
            }
            p->progress = i + 1;
        }
        p->result = 0;
    } else if (p->op == 2) {
        for (uint32_t i = 0; i < p->count; i++) {
            rc = sd_read_sector(p->lba + i, src + (size_t)i * 512u, sdhc);
            if (rc != 0) {
                p->result = 0x80000000u | (uint32_t)(-rc);
                p->progress = i;
                return;
            }
            p->progress = i + 1;
        }
        p->result = 0;
    } else {
        p->result = 0x7fffffffu;
    }
}
