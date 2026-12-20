#ifndef RTL8852CU_BT_FW_DATA_H
#define RTL8852CU_BT_FW_DATA_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Linux firmware rtl_bt/rtl8852cu_fw_v2.bin + rtl8852cu_config.bin (loaded
 * by the RTL8852CU ROM bootloader through HCI 0xfc20). */
extern const uint8_t rtl8852cu_bt_fw_v2_data[];
extern const unsigned int rtl8852cu_bt_fw_v2_len;
extern const uint8_t rtl8852cu_bt_cfg_data[];
extern const unsigned int rtl8852cu_bt_cfg_len;

#ifdef __cplusplus
}
#endif

#endif
