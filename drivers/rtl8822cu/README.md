# RTL8822CU (USB) — vendor driver port

Hardware: **LCPI-PC-F133**, RTL8822CU module on the **USB1 Type-C HOST** port.
The TF socket (SDC0) is reserved for the **SD card**; the on-board TL8189
(SDC1) is disabled. See `board/d1s-wireless-disk/`.

## Vendor sources (fetched, not committed)

| 目录 | 上游 | 版本/许可 | 用途 |
|------|------|-----------|------|
| `vendor/thales/` | thales-dis-dr/rtl8822CU | v5.15.8.7, GPL-2.0 | **移植基线**（较新） |
| `vendor/libc0607/` | libc0607/rtl88x2cu-20230728 | v5.15.8.5-3, GPL-3.0 | **monitor + TX injection 补丁参考** |

Both are Realtek-style vendor drivers (own MLME, not mac80211).
Do **not** substitute the Linux `rtw88` driver: Melis has no cfg80211/mac80211.

## USB IDs

RTL8822CU (0bda): `c82c`, `c82e`, `c812`, `d820`, `d82b`,
plus OEM IDs (e.g. `13b1:0043`, `2357:0137`). Check `vendor/thales/os_dep/linux/usb_intf.c`.

## Porting map

```
vendor/thales/
├── core/            MLME, recv, xmit, cmd  -> keep, replace Linux APIs
├── hal/             rtl8822c + halmac      -> keep, firmware arrays included
├── os_dep/linux/    usb_intf.c, usb_ops_linux.c, os_intfs.c, ioctl_cfg80211.c
│                    -> replace with Melis USB + netdev (port/)
├── platform/        platform glue          -> replace
└── include/         headers                -> keep, trim Linux deps
```

Melis-side files:

- `port/rtl8822cu_os.h` — bus/OS/netdev/raw-radio abstractions
- `port/rtl8822cu_usb.c` — USB register/bulk access, power, firmware
- `port/rtl8822cu_awdl.c` — monitor/channel/TSF/injection hooks for AWDL,
  plus `rtl8822cu_awdl_radio_ops()` (6/44/149), including `tx_ampdu`
- `port/rtl8822cu_vendor_awdl.c` — freq/bw/flags → vendor raw hook bridge
- `port/rtl8822cu_vendor_libc0607.c` — libc0607 monitor/injection glue
  (guarded by `RTL8822CU_VENDOR_PORT`, built with the vendor tree)
- `bt/rtl8822cu_bt.c` — BT USB-HCI transport + `0xfc20` firmware download

## Bluetooth

The BT interface is enumerated separately from Wi-Fi. `rtl8822cu_bt.c`
implements the HCI USB transport (command/event/ACL) and a firmware
downloader. Fetch the controller patch first:

```bash
./scripts/fetch-bt-firmware.sh
```

`scripts/fetch-driver.sh` also runs `scripts/patch-rtl8822cu-vendor.py`
(idempotent) on the libc0607 tree: deeper USB TX ring (16 buffers), 32 KiB
aggregate buffer, and `rtl8822cu_monitor_xmit_mpdus()` for HW A-MPDU injection.
The port glue calls it from `monitor_tx_ampdu`.

Then call `rtl8822cu_bt_probe()` (with the BT interface endpoints),
`rtl8822cu_bt_load_fw_file()`, and hand `rtl8822cu_bt_hci_ops()` to
`airdrop_set_bt()`. BLE advertising/scanning then runs through
`components/bluetooth/`.

The downloader parses the `RTBTCore` header, selects matching sub-sections
by `eco`/`prio`/`key_id`, and sends them in 252-byte fragments. RTL8822CU
defaults to `rom_version=3`; confirm with HCI `0xfc6d` on real hardware.

## Critical risks

1. **Melis USB host stack**: it supports storage/EHCI/OHCI, but there is no
   upstream USB Wi-Fi class driver. The vendor driver must be adapted to
   Melis `usb_*` APIs (URB submission, completion callbacks, DMA).
2. **Raw AWDL**: normal vendor monitor mode is not enough; we need
   per-frame TX injection with radiotap/TXDESC control. Use the libc0607
   patch as the starting point (`core/rtw_mlme_ext.c: pattrib->inject = 0xa5`).
3. **Firmware size**: ~200 KB array; fine in 16 MB NOR, but copy/boot cost
   matters on 64 MB DDR.
4. **USB 3 vs USB 2**: 8822CU may enumerate as USB 3; Melis HCD support for
   SuperSpeed must be checked. If not, force USB 2 mode / use a USB 2 port.
5. **Licence**: GPL-2.0/3.0. Keep headers; review before shipping binaries.

## Bring-up order

1. USB enumeration: VID/PID visible, endpoints assigned.
2. EFUSE/MAC read via control/bulk.
3. Firmware download, FW ready.
4. STA scan/connect (proves the port works).
5. `set_monitor(1)` + channel switch (`rtl8822cu_vendor_raw_bind` and
   `rtl8822cu_vendor_libc0607_bind`).
6. TX injection + RX capture at 6/44/149 (AWDL Go/No-Go).
7. BT interface: HCI reset / BD_ADDR / BLE advertise + scan.
8. `airdrop_ble` WAKING/WATCHING cycle with real wake advertisements.
9. TX throughput: enlarge vendor USB TX in-flight slots/URB depth and connect
   HW aggregation or raw A-MPDU (see `docs/07-performance.md`); host BA/A-MPDU
   logic is already in `components/airdrop/src/awdl_ba.c`.
