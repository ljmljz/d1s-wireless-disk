#ifndef RTL8822CS_SDIO_MELIS_H
#define RTL8822CS_SDIO_MELIS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int rtl8822cs_sdio_melis_init(void);
int rtl8822cs_sdio_melis_wifi_present(void);
int rtl8822cs_sdio_melis_bt_present(void);
int rtl8822cs_sdio_melis_reset(void);

#ifdef __cplusplus
}
#endif

#endif
