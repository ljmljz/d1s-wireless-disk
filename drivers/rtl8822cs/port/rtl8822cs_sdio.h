#ifndef RTL8822CS_SDIO_H
#define RTL8822CS_SDIO_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Raw 17-bit SDIO function-1 address transfer (block/byte alignment is the
 * caller's responsibility). Returns 0 on success, <0 on error. */
int rtl8822cs_sdio_read_addr(uint32_t addr, void *buf, uint32_t len);
int rtl8822cs_sdio_write_addr(uint32_t addr, const void *buf, uint32_t len);

/* MAC/BB register space (0x0000..0xffff) and SDIO-local register space
 * (0x000..0xfff) address helpers. */
int rtl8822cs_sdio_read_mac(uint16_t reg, void *buf, uint32_t len);
int rtl8822cs_sdio_write_mac(uint16_t reg, const void *buf, uint32_t len);
int rtl8822cs_sdio_read_local(uint16_t off, void *buf, uint32_t len);
int rtl8822cs_sdio_write_local(uint16_t off, const void *buf, uint32_t len);

int rtl8822cs_sdio_probe(void);
int rtl8822cs_sdio_ready(void);
void rtl8822cs_sdio_release(void);

#ifdef __cplusplus
}
#endif

#endif
