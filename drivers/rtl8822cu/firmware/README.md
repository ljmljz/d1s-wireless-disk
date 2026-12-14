# RTL8822CU firmware

The Realtek vendor driver embeds the NIC firmware in C arrays:

- `vendor/thales/hal/rtl8822c/hal8822c_fw.c`
  - `array_mp_8822c_fw_nic[]` (~200 KB)
  - `array_mp_8822c_fw_ap[]` etc.
- `vendor/thales/hal/rtl8822c/hal8822c_fw_10M.c`
  - narrow-band (10 MHz) firmware variant

So no `rtl8822cu_fw.bin` / `rtl8822cu_config.bin` files are required for the
first port. Keep the arrays in flash (XIP) or copy them to DRAM once at boot.

If you later switch to an external firmware layout, keep the same names used
by the vendor driver and place them in the board rootfs.
