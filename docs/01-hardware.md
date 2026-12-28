# 01 · 硬件：LCPI-PC-F133 + RTL8822CU + SD

## 板卡：LCPI-PC-F133

来源：LC / LctechPi。原理图见 `reference/hardware/lctechpi-pc-f133-v1.3-schematic.pdf`。

| 项 | 参数 |
|----|------|
| SoC | Allwinner F133（F133-A/B，与 D1s 同源，sun20iw1p1） |
| CPU | 单核 T-Head C906，RV64GC |
| 内存 | SIP 64 MB DDR2 |
| 启动/系统存储 | SPI0 **XM25QH128DHIQU**（XMC，128 Mbit = **16 MiB SPI NOR**，JEDEC ID `0x204018`，SFDP `16,777,216 B`） |
| TF 卡座 | **SDC0**，4-bit，PF0..PF5，DET=PF6 |
| 板载 Wi-Fi | TL8189FQB2，**SDC1**，PG0..PG5，含 `WL_REG_ON` |
| USB | USB0 DRD（Type-C OTG）、**USB1 HOST（Type-C）** |
| 状态灯 | **D2 LED** 由 `PD22` 经 Q1 驱动（高电平点亮） |
| 调试串口 | **UART0**：`PE2`=TX、`PE3`=RX（P2 pin3/pin4，GND=P2 pin1），115200 8N1 |
| 显示/音频 | RGB/LVDS/MIPI、CVBS、音频 codec（本项目暂不用） |

## 本项目的接法

```
RTL8822CU ── USB1 Type-C HOST   （Wi-Fi/BT，vendor driver）
SD card  ── TF 卡座 ── SDC0     （AirDrop 文件存储，FAT16 UDISK -> /mnt/E）
TL8189   ── SDC1                （板载 Wi-Fi，禁用）
XM25QH128DHIQU ── SPI0          （默认启动/系统，16 MiB NOR）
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
- 驱动：**devourer**（参考仓库的便携用户态 8822C 驱动，已移植到 Melis）；`vendor/` 下的 Realtek Linux 驱动保留作寄存器/初始化流程参考

### USB 注意

- 8822CU 峰值电流较大，确认 USB1 口 VBUS 供电；
- Melis USB Host 需支持 EHCI/OHCI 与（最好）xHCI SuperSpeed；
- 若只枚举为 USB 2.0，吞吐会受限，但 AWDL 仍可工作；
- 长线/劣质线会导致枚举不稳定。

## SD 卡

- SDC0，4-bit，可热插拔（PF6 检测）；
- 不再作为启动介质：卡上 boot0（LBA16 起）和启动包头部已清零，避免 SD 启动优先级高于 NOR；保留 20 MiB 处的 Allwinner MBR/分区表、MINFS ROOTFS 与 FAT16 UDISK 数据分区；
- 当前固件在 NOR 启动时解析该 MBR，将 SD 卡 FAT16 UDISK（起始 LBA 106368，FAT16 上限 512 MiB）注册为固定 `E:` 并挂载 `/mnt/E`，AirDrop 保存到 `/mnt/E/airdrop`；
- 建议 Class 10 / UHS-I、≥ 16 GB；Melis 侧数据分区使用 FAT16（兼容性优先），exFAT 需确认组件支持。

## 待确认清单

- [x] RTL8822CU 具体 USB ID：`0bda:c82c`（Wi-Fi iface2 / BT iface0），当前 USB2 highspeed 枚举
- [~] Melis USB Host 当前为 EHCI highspeed（USB2.0）；SuperSpeed 未支持/未验证
- [ ] USB1 VBUS 供电能力
- [x] SPI NOR：`XM25QH128DHIQU` 识别（`0x204018`，16 MiB），16M NOR 镜像默认启动
- [x] SD 卡：保留 20 MiB 处 MBR 分区（ROOTFS minfs / FAT16 UDISK）；SD 启动信息已清除，NOR 启动时 UDISK 挂载 `/mnt/E` 作为 AirDrop 存储
- [ ] 板载 TL8189 `WL_REG_ON` 是否可拉低
