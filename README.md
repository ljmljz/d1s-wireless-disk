# D1s Wireless Disk — AirDrop 接收/分享设备

基于 **LCPI-PC-F133（全志 F133 / D1s 同源，RV64 C906）**，
**RTL8822CU（USB Wi-Fi/BT）** + **SD 卡存储**，
运行 **Melis 4.0**，目标是把设备做成可被 iPhone / Mac 发现的 AirDrop 分享盘：

- 手机隔空投送（AirDrop）文件 → 设备保存到 SD 卡
- 设备反向把文件分享给附近 Apple 设备（可选，视 AWDL 双向能力而定）
- BLE 广播负责唤醒/被 Apple 设备发现，AWDL 负责实际传输

> 状态：宿主侧 AWDL/mDNS/HTTP/cpio/storage/BA/BLE 已实现并通过测试；
> USB 8822CU 的 Wi-Fi raw TX 与 BT USB transport 仍需硬件 bring-up，见 [TODO.md](TODO.md)。

## 硬件与接法

| 项 | 选型 |
|----|------|
| 板卡 | **LCPI-PC-F133**（LC / LctechPi，F133，64 MB DDR2，16 MB SPI NOR） |
| SoC | Allwinner F133（与 D1s 同源，sun20iw1p1） |
| Wi-Fi/BT | **RTL8822CU，USB1 Type-C HOST** |
| 存储 | **SD 卡，TF 卡座 → SDC0（4-bit，可移除）** |
| 板载 Wi-Fi | TL8189FQB2 → SDC1，**禁用** |
| OS | Melis 4.0（RT-Thread 内核 + 全志中间件） |

原理图与芯片/模组手册在 [reference/](reference/README.md)。

## 关键技术路线

| 层 | 方案 | 说明 |
|----|------|------|
| Wi-Fi 驱动 | Realtek **vendor driver**（非 Linux rtw88） | `drivers/rtl8822cu/`，基线 thales v5.15.8.7 |
| 注入/monitor | libc0607 的 TX injection 补丁 | AWDL 所需 raw TX |
| BLE | RTL8822CU BT + HCI + LE advertising/scanning | `drivers/rtl8822cu/bt/`、`components/bluetooth/` |
| 无线链路 | AWDL（Apple Wireless Direct Link） | 参考 OWL |
| 应用协议 | AirDrop（mDNS + HTTPS + `/Discover`/`/Ask`/`/Upload`） | 参考 OpenDrop / ESP32Drop |
| 吞吐优化 | Block Ack / A-MPDU / 80 MHz / MTU 1500 | 参考 nekodrop，见 `docs/07-performance.md` |

> **不使用** Linux `rtw88` / mac80211 驱动：Melis 没有 cfg80211/mac80211，
> 只移植 Realtek vendor driver。

### 必须先验证的硬前提

AirDrop 依赖 **AWDL**，需要网卡支持：

1. monitor + 802.11 帧注入（raw TX / ACK）；
2. 固定信道（6 / 44 / 149）与 TSF 时间同步；
3. 管理帧/数据帧的可控收发。

普通 vendor monitor 模式不够，必须打通 **per-frame TX injection**。
libc0607 的 8822CU 驱动已带 injection 补丁，是当前最有希望的路径。

另一个前提：**Melis USB Host 栈**目前主要验证过存储/HID 类设备，
USB Wi-Fi 需要把 vendor driver 的 URB 层适配到 Melis `usb_*` API，
且要确认 USB 3.0 SuperSpeed 支持（不支持则回落 USB 2.0）。

## 目录结构

```
d1s-wireless-disk/
├── README.md
├── TODO.md                     # 任务与进度（持续更新）
├── Makefile / env.sh           # 顶层封装与开发环境
├── docs/                       # 总览/硬件/SDK/驱动/AirDrop/计划/性能
├── reference/                  # 离线资料（芯片/板卡/模组/论文 PDF）
├── board/d1s-wireless-disk/    # LCPI-PC-F133 板级配方
├── components/                 # airdrop / wifi / storage / ui
├── apps/airdropd/              # 主守护进程
├── drivers/
│   ├── rtl8822cu/              # RTL8822CU USB vendor driver + Melis 适配层
│   └── rtl8822cs/              # RTL8822CS SDIO（legacy 参考）
├── configs/                    # defconfig / 驱动配置
├── scripts/                    # 获取 SDK/驱动/资料、编译、打包、烧录
├── tests/                      # 宿主机协议冒烟测试
├── third_party/                # owl/opendrop/esp32drop/nekodrop（下载，不入库）
├── sdk/                        # Melis 4.0 SDK（脚本下载，不入库）
├── toolchain/                  # 预留外部工具链位置
└── out/                        # 构建日志/产物（不入库）
```

## 快速开始

```bash
# 0) 宿主机依赖（需要 sudo，仅首次）
./scripts/setup-host.sh

# 1) 拉取 Melis SDK + RISC-V 工具链（~2.3GB，需网络）
./scripts/fetch-sdk.sh

# 2) 拉取 RTL8822CU vendor driver 与 AirDrop 参考实现
./scripts/fetch-driver.sh
./scripts/fetch-airdrop-refs.sh
./scripts/fetch-bt-firmware.sh
./scripts/gen-airdrop-cert.sh        # optional self-signed TLS identity (out/airdrop_identity)

# 3) 生成独立板级工程（只改 projects/d1s-wireless-disk）
./scripts/new-board.sh

# 4) 进入环境并编译
source env.sh
make build
make pack

# 5) 宿主机协议冒烟测试（无需硬件）
make -C tests && ./tests/test_airdrop

# 6) 烧录（FEL；或 Windows 用 PhoenixSuit）
./scripts/flash.sh info
```

产物：`sdk/d1s-melis/out/d1s-wireless-disk/melis_d1s-wireless-disk_uart0_8Mnor.img`

## 当前状态

- [x] 目录骨架、脚本、文档
- [x] Melis 4.0 SDK + RISC-V 工具链落地
- [x] `d1s-nezha` 与 `d1s-wireless-disk` 基线镜像编译/打包通过
- [x] LCPI-PC-F133 原理图、F133/D1s 手册、AWDL/AirDrop 论文
- [x] RTL8822CU vendor driver 候选（thales / libc0607）+ USB 适配层骨架
- [x] 板级改为 USB1 Wi-Fi + SDC0 SD 卡 + 禁用 SDC1
- [x] AirDrop 组件接口与宿主机测试（AWDL/mDNS/HTTP/cpio/storage/BA/WebUI/TLS）
- [x] BLE wake 广播 + WAKING/WATCHING + 早启动 AWDL + BT-first 流程（宿主侧）
- [x] RTL8822CU BT USB-HCI transport + `RTBTCore` 解析 + `0xfc20` 固件下载（未上板）
- [x] 双向文件传输：入站 `/Upload` + HTTPS 服务器 8771 + 出站流式发送端（宿主侧）
- [x] mbedTLS TCP+TLS transport（客户端/服务端，Melis 需 `CONFIG_NETWORK/LWIP/MBEDTLS`）
- [x] PC Web 端 `:8080`（设备列表 + 大文件流式落盘转发，宿主测试通过）
- [x] Host AWDL Block Ack/A-MPDU 聚合 + vendor patch（16 槽 TX、raw A-MPDU helper，待上板）
- [x] 从 SD 卡启动、串口在线升级（`sfw`）、D2 LED 心跳
- [x] USB 枚举 RTL8822CU（Wi-Fi + BT 双接口，chip id 0x13）
- [~] devourer 8822C 用户态驱动上板 bring-up
- [ ] AWDL raw TX/RX 能力验证（**Go / No-Go**）
- [ ] AirDrop 接收链路打通（真机）

进度以 [TODO.md](TODO.md) 为准。
