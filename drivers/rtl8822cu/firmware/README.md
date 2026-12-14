# RTL8822CU firmware

## Wi-Fi

The Realtek vendor driver embeds the NIC firmware in C arrays:

- `vendor/thales/hal/rtl8822c/hal8822c_fw.c`
  - `array_mp_8822c_fw_nic[]` (~200 KB)
  - `array_mp_8822c_fw_ap[]` etc.
- `vendor/thales/hal/rtl8822c/hal8822c_fw_10M.c`
  - narrow-band (10 MHz) firmware variant

So no `rtl8822cu_fw.bin` / `rtl8822cu_config.bin` files are required for the
first Wi-Fi port. Keep the arrays in flash (XIP) or copy them to DRAM once at
boot.

## Bluetooth

The BT controller is a separate USB interface and needs a controller patch
downloaded over HCI. Fetch it with:

```bash
./scripts/fetch-bt-firmware.sh
```

This places `rtl8822cu_fw.bin` (37,327 bytes, sha256
`bb8b1221b62749baebfa3e60271d6d90b1db5e3a480e3255be82c9fb58fe9577`) and the
Realtek licence next to this file. Both are ignored by git.

`drivers/rtl8822cu/bt/rtl8822cu_bt.c` sends the file to HCI opcode `0xfc20`
in 252-byte fragments. The Linux `btrtl` driver parses the `RTBTCore` header
and only downloads the matching `snippets`/`dummy`/`security` sub-sections;
this parser is **not implemented yet**. Until it is, treat the raw download
path as unverified on real hardware.

USB 8822CU does not require a separate `rtl8822cu_config.bin`.
