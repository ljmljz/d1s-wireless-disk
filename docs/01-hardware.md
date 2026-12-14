# 01 · 硬件：LCPI-PC-F133 + RTL8822CU + SD

## 板卡：LCPI-PC-F133

来源：LC / LctechPi。原理图见 `reference/hardware/lctechpi-pc-f133-v1.3-schematic.pdf`。

| 项 | 参数 |
|----|------|
| SoC | Allwinner F133（F133-A/B，与 D1s 同源，sun20iw1p1） |
| CPU | 单核 T-Head C906，RV64GC |
| 内存 | SIP 64 MB DDR2 |
| 启动/系统存储 | SPI0 W25Q128，**16 MB SPI NOR** |
| TF 卡座 | **SDC0**，4-bit，PF0..PF5，DET=PF6 |
| 板载 Wi-Fi | TL8189FQB2，**SDC1**，PG0..PG5，含 `WL_REG_ON` |
| USB | USB0 DRD（Type-C OTG）、**USB1 HOST（Type-C）** |
| 显示/音频 | RGB/LVDS/MIPI、CVBS、音频 codec（本项目暂不用） |

## 本项目的接法

```
RTL8822CU ── USB1 Type-C HOST   （Wi-Fi/BT，vendor driver）
SD card  ── TF 卡座 ── SDC0     （AirDrop 文件存储）
TL8189   ── SDC1                （板载 Wi-Fi，禁用）
W25Q128  ── SPI0                （启动/系统）
```

### 为什么这么接

- RTL8822CU 是 USB 接口，板上有现成 USB1 HOST，即插即用，不占用 SDIO；
- TF 座留给 SD 卡，AirDrop 文件有足够空间（16 MB NOR 不适合存文件）；
- 板载 TL8189 只有 2.4G 11n，且会与 8822CU 争射频/功耗，直接禁用 SDC1。

### SDC1 禁用

`scripts/new-board.sh` 会：

- 关闭 `[sdc1]` 控制器（`;sdc1_used`）；
- 注释 `PG0..PG5` 的 SDC1 pinmux，让这些脚回到默认状态；
- 保留 `[sdc0det_para] detect_pin=PF6` 与 `[sdc0]` 4-bit SD 配置。

若板载模块的 `WL_REG_ON` 是 GPIO 控制，建议在板级初始化里拉低；
如果是硬件上拉，关闭 SDC1 后模块保持 idle。

## RTL8822CU

- 接口：USB 3.0（可回落 USB 2.0），2x2 11ac，2.4/5 GHz
- BT：USB 复合设备上的 HCI（可选）
- 供电：USB VBUS，无需 `WL_REG_ON`
- 常见 VID:PID：`0bda:c82c` / `c812` / `c82e` / `d820` / `d82b`，以及 OEM ID
- 驱动：Realtek **vendor driver**（不是 Linux rtw88）
  - `drivers/rtl8822cu/vendor/thales`（v5.15.8.7）
  - `drivers/rtl8822cu/vendor/libc0607`（monitor + injection）

### USB 注意

- 8822CU 峰值电流较大，确认 USB1 口 VBUS 供电；
- Melis USB Host 需支持 EHCI/OHCI 与（最好）xHCI SuperSpeed；
- 若只枚举为 USB 2.0，吞吐会受限，但 AWDL 仍可工作；
- 长线/劣质线会导致枚举不稳定。

## SD 卡

- SDC0，4-bit，可热插拔（PF6 检测）；
- 建议 FAT32（兼容性最好）；exFAT 需确认 Melis 文件系统支持；
- AirDrop 大文件建议 ≥ 16 GB、UHS-I。

## 待确认清单

- [ ] RTL8822CU 具体 USB ID 与天线
- [ ] Melis USB Host 的 SuperSpeed 支持
- [ ] USB1 VBUS 供电能力
- [ ] SD 卡文件系统驱动（FAT/exFAT）与挂载点
- [ ] 板载 TL8189 `WL_REG_ON` 是否可拉低
