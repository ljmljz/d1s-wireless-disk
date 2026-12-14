# reference — 硬件与协议资料

本目录保存本项目用到的离线资料（PDF）。来源均为公开渠道，仅供开发参考；
版权归各自作者/厂商所有，请勿再分发用于商业用途。

## 目录

```
reference/
├── allwinner/   # D1s / F133 / Melis 官方文档
├── hardware/    # LCPI-PC-F133 原理图、F133 社区板原理图、RTL8822CS 模组规格书
└── airdrop/     # AWDL / AirDrop 论文
```

## allwinner/

| 文件 | 说明 |
|------|------|
| `F133_Datasheet_V1.2.pdf` | F133 芯片数据手册（引脚/电气/封装） |
| `F133_User_Manual_V1.0.pdf` | F133 用户手册（寄存器级） |
| `D1s_Datasheet_V1.7.pdf` | D1s 数据手册（与 F133 高度同源） |
| `D1s_User_Manual_V1.6.pdf` | D1s 用户手册 |
| `D1s Brief_V1.1.pdf` | D1s 简介 |
| `D1s_GPIO_Spec_V0.2.pdf` | D1s GPIO 规格 |
| `RTOS_SMHC_开发指南.pdf` | Melis SD/MMC/SDIO 主机控制器驱动指南（**P2/P3 必读**） |
| `Melis_RTOS_Wi-Fi_开发指南.pdf` | Melis Wi-Fi 框架 |
| `Melis_RTOS_Wi-Fi_RF测试_使用说明.pdf` | Wi-Fi RF 测试 |
| `Melis_RTOS_存储系统_开发指南.pdf` | 存储/文件系统 |
| `Melis4.0_RTOS_系统_开发指南.pdf` | Melis 4.0 系统 |
| `Melis4.0_RTOS_配置_开发指南.pdf` | Kconfig/配置 |
| `RTOS_USB_开发指南.pdf` | USB（USB Host 存储方案参考） |
| `Melis_RTOS_系统调试_使用说明.pdf` | 调试手段 |

来源：D1s/F133/Melis 文档取自 Allwinner 官方发布及社区镜像
（`DongshanPI/D1s-Melis` 的 `DevManual/` 与 whycan 社区）。

## hardware/

| 文件 | 说明 | 来源 |
|------|------|------|
| `lctechpi-pc-f133-v1.3-schematic.pdf` | **LCPI/LctechPi-PC-F133 V1.3 原理图**（SDC0=TF 卡座，SDC1=板载 Wi-Fi，SPI0=W25Q128） | raspipcb.com |
| `f133-board-schematic.pdf` | 社区 F133 板原理图（含 SDC0/SDC1、RTL8723DS 接法） | whycan.com |
| `rtl8822cs-bl-m8822cs5-module-spec.pdf` | BL-M8822CS5 模组规格书（RTL8822CS-VS-CG） | boardcon.com |
| `rtl8822cs-bl-m8822cs1-s-module-spec.pdf` | BL-M8822CS1-S 模组规格书（引脚/供电/SDIO） | armdesigner.com |
| `rtl8822cs-cdw-47822cs-22-module-spec.pdf` | CDW-47822CS-22 模组规格书（含引脚定义） | edworks.co.kr |

> RTL8822CS **芯片级 datasheet 不公开（NDA）**，以上为公开模组规格书。
> 注意：这些是 **SDIO 版 8822CS** 的资料；本项目最终改用 **USB 版 RTL8822CU**
> （USB1 HOST），其驱动源码见 `../drivers/rtl8822cu/vendor/`。
> 8822CU 与 8822CS 共用 8822C 射频/HAL，模组规格书仍有参考价值。
>
> LCPI-PC-F133 用户手册在厂商 Google Drive：
> <https://drive.google.com/drive/folders/1lrqDsxtGl8WvU7o547lT9IkHwGyAHXFU>
> Wiki：<http://wiki-en.lcmaker.com/index.php?title=LC-PI-F133%2FD1S>

### 关键硬件事实（来自原理图）

- **SDC0** 接 TF 卡座（J10，4-bit），引脚 PF0..PF5 / DET=PF6 → **SD 卡存储**。
- **SDC1** 接板载 Wi-Fi 模组（TL8189FQB2，PG0..PG5），有 `WL_REG_ON` → **禁用**。
- **SPI0** 接 W25Q128（16 MB SPI NOR），用于启动/系统。
- **USB1** 为 Type-C HOST → **RTL8822CU USB Wi-Fi**。
- USB0 为 Type-C OTG。

### RTL8822CU vendor 源码

- `thales-dis-dr/rtl8822CU`（v5.15.8.7, GPL-2.0）
- `libc0607/rtl88x2cu-20230728`（monitor + TX injection, GPL-3.0）

获取：`./scripts/fetch-driver.sh` → `drivers/rtl8822cu/vendor/`。

## airdrop/

| 文件 | 说明 | 来源 |
|------|------|------|
| `awdl-one-billion-apples-mobicom18.pdf` | AWDL 协议逆向（election/sync/channel/AW） | arXiv:1808.03156 |
| `airdrop-awdl-usenix19-stute.pdf` | AWDL + AirDrop 协议/安全分析（**协议流程必读**） | USENIX Security '19 |
| `awdl-ble-security-usenix21-stute.pdf` | BLE + AWDL 生态安全分析 | USENIX Security '21 |

参考实现代码在 `../third_party/`（owl / opendrop / esp32drop / esp-owl / nekodrop）。
