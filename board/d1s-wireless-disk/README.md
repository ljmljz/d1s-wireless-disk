# Board: LCPI-PC-F133 + RTL8822CU (USB) + SD card

目标板卡：**LCPI-PC-F133**（LC / LctechPi，F133，64 MB DDR2，16 MiB SPI NOR `XM25QH128DHIQU`）。

最终接法：

| 功能 | 接口 | 说明 |
|------|------|------|
| Wi-Fi/BT | **RTL8822CU 在 USB1 Type-C HOST** | USB 3.0/2.0 模块，用 Realtek vendor driver |
| 存储 | **SD 卡在 TF 卡座 → SDC0** | 4-bit，可移除，`DET=PF6`；仅作 AirDrop 存储（FAT16 UDISK 挂载 `/mnt/E`），启动信息已清除 |
| 板载 Wi-Fi | TL8189FQB2 → SDC1 | **禁用**（控制器关闭、引脚不复用） |
| 系统 | SPI0 `XM25QH128DHIQU`（16 MiB NOR，`0x204018`） | **默认启动** + 系统镜像（`bootA` 4096 扇区 = 2 MiB） |

> 原理图：`reference/hardware/lctechpi-pc-f133-v1.3-schematic.pdf`
> SDC0 = PF0..PF5，DET=PF6；SDC1 = PG0..PG5；USB0 = OTG，USB1 = HOST。

## 生成独立工程（不动 d1s-nezha）

```bash
./scripts/new-board.sh
source env.sh
cd "$MELIS_DIR" && lunch d1s-wireless-disk
make -j$(nproc) && pack
```

脚本会：

1. 把 `projects/d1s-nezha` 复制为 **`projects/d1s-wireless-disk`**（只改新工程）；
2. `[sdcard_global] used_card_no=0x01, internal_card=0x00`（只用 card0，可移除）；
3. `[sdc0] sdc0_used=1, bus-width=4`，并保留 `[sdc0det_para] detect_pin=PF6`；
4. `[sdc1]` 控制器关闭，`PG0..PG5` 不再 mux 到 SDC1；
5. `[usbc1] usb_used=1, usb_port_type=1`（Host）。

已验证：该配置可编译；当前 16 MiB NOR 完整镜像由 `pack -a nor -n 16` 生成 `melis_16Mnor.fex`（16 MiB，`bootA` 2 MiB）。

## 存储

- TF 座就是 SD 卡槽，仅作 AirDrop 落盘目标（`/mnt/E/airdrop`）；
- 当前固件解析卡上 20 MiB 处 Allwinner bootcard MBR，将 FAT16 UDISK 挂载为 `/mnt/E`（FAT16 上限 512 MiB）；SD 卡 boot0/启动包已清零，上电默认从 SPI NOR 启动；
- 建议 ≥ 16 GB、Class 10 / UHS-I；
- SDC0 使用 GPIO 检测（PF6），支持热插拔。

## 无线

- RTL8822CU 走 USB1，自带 USB 供电，不需要 `WL_REG_ON`；
- 需确认 Melis USB Host 能枚举 SuperSpeed（若不行，模块会回落 USB 2.0，
  或换 USB 2.0 口/线）；
- 驱动用 **vendor driver**（不是 Linux `rtw88`）：
  - `drivers/rtl8822cu/vendor/thales`（v5.15.8.7，基线）
  - `drivers/rtl8822cu/vendor/libc0607`（monitor + TX injection 补丁）

## 为什么禁用 SDC1

- 板载 TL8189FQB2 只有 2.4G 11n，性能不如 RTL8822CU；
- 两套 Wi-Fi 同时存在会增加功耗、射频干扰和驱动复杂度；
- 禁用 SDC1 后 `PG0..PG5` 释放，避免无谓的引脚复用。

> 若板载模块的 `WL_REG_ON` 由 GPIO 控制，建议在板级初始化中拉低；
> 若为硬件上拉，关闭 SDC1 控制器后模块保持 idle 即可。

## 待确认

- [ ] Melis USB Host 是否支持 USB 3.0 SuperSpeed（8822CU）
- [ ] USB1 口 VBUS 供电能力（模块峰值电流）
- [ ] SD 卡文件系统（FAT32/exFAT）与自动挂载点
- [ ] 板载 TL8189 的 `WL_REG_ON` 是否可拉低
- [ ] 8822CU 具体 USB ID（`0bda:c82c` / `c812` / OEM）
