# D1s Wireless Disk — AirDrop 接收/分享设备

基于 **LCPI-PC-F133（全志 F133 / D1s 同源，RV64 C906）**，
**RTL8852CU（USB Wi-Fi 6/BT 5，兼容保留 RTL8822CU）** + **SD 卡存储**，
运行 **Melis 4.0**，目标是把设备做成可被 iPhone / Mac 发现的 AirDrop 分享盘：

- 手机隔空投送（AirDrop）文件 → 设备保存到 SD 卡
- 设备反向把文件分享给附近 Apple 设备（可选，视 AWDL 双向能力而定）
- BLE 广播负责唤醒/被 Apple 设备发现，AWDL 负责实际传输

> **最新状态（2026-12-25）**
> - **RX（iPhone→D1s）exp304：80 MB `IMG_4274.MOV`（87,820,487 B）完整上传 `HTTP 200`、`commit=1 rc=0`，`/Upload -> elapsed_ms=9670`，主文件净吞吐 9.080 MB/s（perf `total_MBps=10.01`、`open_MBps=10.71`，全程 15 槽）**。
> - **TX（D1s→iPhone）exp297：header→last progress 12.557 s / 6.931 MB/s，upload end 13.712 s / 6.405 MB/s（全程 15 槽、`ba_holes=0`）**。
> - 本轮 RX 优化链（exp298→304）：16 MiB 异步 SD 环 + `drop_sd` 优先级 20（`wait_ms 1963→0`、`fwrite_us` 约 6.2 s / 14 MB/s）→ 热路径 `-O2` → TCP 接收窗口 2→4 MiB / `TCP_RCV_SCALE=6`（`tcpwnd avg≈3.8 MB`）→ RX 驱动环无锁 SPSC + TSF seqlock → **TCP join 直接写入 lwIP PBUF_POOL 链**、`CHECKSUM_CHECK_TCP=0` 下跳过合并校验和重算（`flush_ms 628→271 ms`、main 2.30→1.96 s、RX 2.24→1.75 s）。RX 从 exp297 的 18.100 s / 4.852 MB/s 提升到 9.670 s / 9.080 MB/s（**耗时 -46.6%、吞吐 +87.2%**），已高于 TX 最佳约 31%。
> - 当前剩余瓶颈：单核 CPU 接近饱和（exp304 idle 8%，server GHASH≈2.07 s + CE≈1.26 s、main≈1.96 s、RX≈1.75 s、SD≈1.38 s）；9 槽场景与 TX 回归仍待复测；10 MB/s 总吞吐目标已接近（perf 口径已 10.01 MB/s）。
> - 详见 [docs/07-performance.md](docs/07-performance.md) §16–§17、[docs/04-airdrop.md](docs/04-airdrop.md)、[TODO.md](TODO.md) 与 [DEBUG.md](DEBUG.md) §5.33。

> 状态（2026-12-21）：RTL8852CU（Kestrel C8852C，`0bda:c85a`）独立驱动已上板。
> 实验 171（20 ms 延迟 ACK 快定时、收到数据即钉 Wi-Fi-only 共存、BA 安全信道刷新）
> 修复高重传慢态；实验 173 以 **CE 硬件 AES-128-CTR 卸载** + **异步 bulk-IN URB ring**
> 稳定上传。实验 178 的 lwIP 16 KiB pbuf 池与 Melis slab 堆交互导致 /Upload 握手崩溃，
> 已回退；实验 180 保留回退后的稳定基线，并将 CE 解密拆成 `start/finish`，让 CPU 在执行
> GHASH 时与 CE AES-CTR 硬件重叠。实验 183 又将多块 GHASH 累加器保留在寄存器内，
> `ghash_ms` 从 2.21–2.41 s 降到 2.01 s、TLS 线程 CPU 降到 4.67 s。实验 184 将
> 异步 SD 池从 1 MiB 扩到 3 MiB，`feed_ms` 从 8.38 s 降到 2.55 s。iPhone
> 87,820,487 B 文件完整上传：`/Upload HTTP 200`，**21.60 s，主文件净吞吐
> 4.07 MB/s**（perf `total_MBps=4.50`，开窗 `open_pct=67%`/`6.65 MB/s`，
> `out/perf/live184.log`，CRC `fba21d89`），`commit=1 rc=0`，无 USB assert/PANIC。
> 当前主瓶颈仍为 SD 写路径（`fwrite_us` 约 13.6–16.6 s）、`feed_ms` 与 main/RX 开销；
> 实验 185 的 6 MiB SD 池在 TLS 握手阶段触发 slab page fault 已回退；实验 186 恢复 3 MiB 基线。
> 实验 188 修正 8852C RX 带宽字段解析（旧日志 `bw=1` 实际为 80MHz），实测 iPhone 以 80MHz
> VHT2SS MCS9/8 发送；实验 189 将 lwIP 接收窗口扩到 2 MiB（`TCP_RCV_SCALE=5`），
> 消除接收窗口耗尽（`tcpwnd avg≈1.7 MB`）；实验 190 启用 A-MSDU 子帧零拷贝 join，
> main `bridge_us` 降到 1.16 s；实验 191 将 lwIP pbuf 池块改为 8 KiB（仍走 slab 路径），
> 完整上传 **21.43 s / 主文件 4.10 MB/s**（perf 4.54，开窗 60% / 7.49 MB/s，
> `out/perf/live191.log`，CRC `e1eb86b6`）。实验 192 调整 `TCP_WND_UPDATE_THRESHOLD` 在
> `/Upload` TLS 握手阶段再次触发同一 slab 堆 page fault，已回退。实验 193 的 lwIP custom
> pbuf 零拷贝无收益已回退；实验 194 将 mbedTLS 输入缓冲对齐使 CE AES-CTR 免去源拷贝，
> 实验 195 再增加 `mbedtls_ssl_read_ptr()` 零拷贝记录读取和 128×16 KiB 固定槽 RX 环，
> 完整上传 **19.86 s / 主文件 4.42 MB/s**（perf `total_MBps=4.95`，开窗 58% /
> 8.47 MB/s，`out/perf/live195.log`，CRC `31373d83`），TLS 4.03 s、main 3.24 s、
> RX 2.54 s。实验 196 将异步 SD 数据块按 64 B 对齐并把 SD 传输上限 64→128 KiB，
> 实测 SD 写墙钟 14.14→10.35 s（约 8.5 MB/s）、drop_sd CPU 3.31→1.90 s、
> `feed_ms` 2250→1080；端到端仍受 AWDL 链路波动主导（19.92 s / 4.41 MB/s）。
> 实验 197 将 USB bulk-OUT 改为 16×8 KiB 可重用异步 URB 环（完成回收到期
> 槽位、失败取消 + `clear_halt` 恢复），`tx_us` 613→235 ms、`tap_us` 687→302 ms，
> `txstats failed=0`；本轮链路 open 58% / 7.80 MB/s 使总耗时 21.56 s / 4.07 MB/s。
> 实验 198 将异步 SD 块改为 12×256 KiB（仍 3 MiB 池）并令传输上限 256 KiB，
> `fwrite_us` 再降至 **9.21 s**（约 9.5 MB/s）、`drop_sd` CPU **1.40 s**、调用 336 次；
> 端到端 22.68 s / 3.88 MB/s 受本轮 open_MBps 6.96 链路波动影响。
> 实验 199 关闭 lwIP 入站 TCP 校验和二次检查（链路 FCS/TLS 仍完整校验，
> `awdl_tcp_join` 仍写有效校验和），`tcpip` 线程 CPU **730→420 ms**；
> 完整上传 21.43 s / 4.10 MB/s，`rx_retry=2007` 受链路波动影响。
> 实验 200 按 FCM36/RW610 参考实现对齐 D1s 5G leaf MIF（TLV4/TLV18 16 槽当前信道、
> `master_channel=149`、`flags=0x1800`、标准 timing 与 VHT TLV 顺序），完整上传
> **17.76 s / 主文件 4.94 MB/s**（perf `total_MBps=5.48`，开窗 58% / **9.44 MB/s**，
> 全程 TLV18 稳定 **9/9 槽**，`rx_retry=418`），为新最佳。实验 201 上传期间每个开窗
> slot 发 MIF（`mif_tx` 97→308）未提升占空比（仍稳定 9 槽，20.45 s / 4.30 MB/s），已回退。
> 实验 202 修复 retry-storm 误触发：此前 1 秒仅 8 帧重传即中途重调信道导致 HTTP 400；
> 改为连续 2 个采样 `calls>=64` 且重传率 >=80% 才重调，复测完整上传 18.27 s / 4.81 MB/s。
> 实验 203/204 临时加入正文链路遥测并 A/B 测试 TX end guard 4→11.5 ms：
> 遥测未带来性能提升（17.73 s 为链路波动），end guard 11.5 ms 复测退化到
> 20.31 s / 4.32 MB/s、`rx_retry=1911`，两项均已回退，保留实验 202 配置。
> 实验 205 测试跨时隙边界零间隙唤醒，完整上传 19.39 s / 4.53 MB/s、`open_pct=58%`、
> `slots_avg=9.15`、`rx_retry=3150`，未见收益已回退。
> 实验 206 展开 GHASH 单块固定字节循环，完整上传 **17.02 s / 主文件 5.16 MB/s**
> （perf `total_MBps=5.74`，开窗 68% / 8.41 MB/s，`rx_retry=1197`）；`ghash_ms`
> 1.884→1.721 s、TLS CPU 3.91→3.40 s，为新最佳。
> MCS 由 iPhone 发送端决定，VHT Rx MCS map 只能声明 MCS0-7/0-8/0-9 范围，
> 无法强制单一 MCS9。新环境下载 SDK 后可直接运行 `./scripts/apply-sdk-patch.sh` 应用
> `patches/` 下按类型拆分的补丁（实验 206 及之前全部 SDK 修改），并把本仓库源码复制进
> `projects/d1s-wireless-disk` 后编译。
> **2026-12-24 D1S→iPhone 发送方向**：exp283 保留 TX A-MPDU/BA、BAR 100 ms、FCM363 wire-phase（RX 硬件 tsfl 与 `phy_tx-target_tx` delay）、lwIP TCP RTO 500 ms（退避上限 1 s）与路由/源地址回退、`TX_AMPDU_MAX=64`，修复预读上下文（`ctx=&fc.pf`）与 boot mbox；80 MB `IMG_4274.MOV` 完整上传 **23.924 s / 3.638 MB/s（最后 progress；upload end 24.874 s / 3.531 MB/s）**，此前 exp282 26.549 s / 3.28 MB/s、exp276c 43.453 s / 2.00 MB/s、exp269b 51.25 s / 1.71 MB/s；10 MiB 仍是 exp264 的 3.50 MB/s。当前仍受 AWDL 时隙占空比与 TCP RTO/丢包限制（exp283 47 RTO/109 fast retrans），10 MB/s 尚未达到；RX 回归待复测。详见 [docs/07-performance.md](docs/07-performance.md) §8–§9、[DEBUG.md](DEBUG.md) §5.31–5.32。
> 详见 [docs/07-performance.md](docs/07-performance.md) 与 [TODO.md](TODO.md)。

## 硬件与接法

| 项 | 选型 |
|----|------|
| 板卡 | **LCPI-PC-F133**（LC / LctechPi，F133，64 MB DDR2，16 MB SPI NOR） |
| SoC | Allwinner F133（与 D1s 同源，sun20iw1p1） |
| Wi-Fi/BT | **RTL8852CU（默认）/ RTL8822CU（可选），USB1 Type-C HOST** |
| 存储 | **SD 卡，TF 卡座 → SDC0（4-bit，可移除）** |
| 板载 Wi-Fi | TL8189FQB2 → SDC1，**禁用** |
| OS | Melis 4.0（RT-Thread 内核 + 全志中间件） |

原理图与芯片/模组手册在 [reference/](reference/README.md)。

## 关键技术路线

| 层 | 方案 | 说明 |
|----|------|------|
| Wi-Fi 驱动 | Kestrel C++ + Realtek halbb/halrf vendor C；可选旧 Jaguar3 vendor driver | `drivers/rtl8852cu/`（默认）、`drivers/rtl8822cu/`；SDK `RTL_WIFI_DRIVER=8852cu\|8822cu` |
| 注入/monitor | Kestrel raw mgmt/data TX + monitor RX；旧 8822CU 保留 libc0607 注入 | AWDL 所需 raw TX/ACK/BA |
| BLE | RTL8852CU BT USB-HCI + `RTBTCore`/`0xfc20` 固件下载 + LE advertising/scanning | `drivers/rtl8852cu/bt/`、`components/bluetooth/`；8852C coex 由 scoreboard/BT_PLT/BTG 配置 |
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
│   ├── rtl8852cu/              # RTL8852CU Kestrel 独立驱动（默认）
│   ├── rtl8822cu/              # RTL8822CU USB vendor driver（可选）
│   └── rtl8822cs/              # RTL8822CS SDIO（legacy 参考）
├── configs/                    # defconfig / 驱动配置
├── patches/                    # 干净 SDK 可直接应用的源码补丁（exp206）
├── scripts/                    # 获取 SDK/驱动/资料、应用补丁、编译、打包、烧录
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

# 1) 拉取干净的 Melis SDK + RISC-V 工具链（~2.3GB，需网络）
./scripts/fetch-sdk.sh

# 2) 应用实验 206（含）之前的 SDK / RTL8852CU / AirDrop 全部源码补丁
#    补丁会创建 projects/d1s-wireless-disk，修改内核/lwIP/mbedTLS/CE/USB/SD，
#    并从 d1s-nezha 补入主题/数据等基线文件（补丁不含构建产物与主题/数据）。
#    注意：应用补丁后不要再运行 new-board.sh（会覆盖已打补丁的工程）。
./scripts/apply-sdk-patch.sh

# 3) 可选：生成自签 TLS 身份；运行时把 cert/key 放到 SD 卡 /mnt/airdrop/
./scripts/gen-airdrop-cert.sh

# 4) 进入环境并编译（只需要编译时 1~2 步；其余 fetch 脚本仅用于参考代码/旧驱动）
source env.sh
make build
make pack
# SD 启动镜像可用：./scripts/pack.sh -a sdcard

# 5) 宿主机协议冒烟测试（无需硬件）
make -C tests && ./tests/test_airdrop

# 6) 烧录（FEL；或 Windows 用 PhoenixSuit）
./scripts/flash.sh info
```

SDK 修改按类型拆分为 `patches/01-melis-kernel.patch`、`02-melis-drivers.patch`、
`03-lwip-mbedtls.patch`（含 exp195 CE 对齐/TLS 零拷贝读）和板级 `04-board-project.patch`
（含 exp198 SD 256 KiB 传输与边界修正，共约 106 KB，校验值见 `patches/SHA256SUMS`）；AirDrop/驱动/devourer 新源码由脚本直接从
本仓库复制入 SDK 工程，不再维护 29 MB 单补丁。
如需旧的 RTL8822CU vendor 驱动、参考实现或 8822CU BT 固件，再按需运行
`./scripts/fetch-driver.sh`、`./scripts/fetch-airdrop-refs.sh`、`./scripts/fetch-bt-firmware.sh`。
当前补丁已包含 8852CU 内置 BT 固件源码（`rtl8852cu_bt_fw_data.c`）和 8822CU 固件文件。
`airdrop_key.pem` 私钥不入库，运行时需自行放到 SD 卡 `/mnt/airdrop/` 或使用生成的自签身份。

产物：`sdk/d1s-melis/out/d1s-wireless-disk/melis_d1s-wireless-disk_uart0_8Mnor.img`

### VirtualBox 串口丢失

在这台 Linux 虚拟机中，若 `journalctl -k -g 'HC died|frame counter'` 显示 OHCI 停止且秦恒 `1a86:55d3` 串口消失，可在项目根目录运行 `sudo ./scripts/recover-usb.sh`。先停止串口采集和烧录、卸载 USB 存储；恢复过程会断开控制器上的设备。恢复后用 `ls -l /dev/serial/by-id/` 确认串口，编号可能变化。此操作仅处理虚拟机 USB，无法复位板上 Wi-Fi 发送队列。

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
- [x] RTL8852CU（Kestrel C8852C，0bda:c85a）独立驱动上板：Wi-Fi raw TX/RX、AWDL、TSF、station identity/硬件 ACK 与 BlockAck
- [x] RTL8852CU BT：USB 复合设备 reset、内嵌 `rtl8852cu_fw_v2.bin`+`config.bin`、HCI 0xfc20 下载、BD_ADDR/BLE 控制器就绪
- [~] RTL8852CU BLE 广播已由 iPhone 扫描 App 验证；AirDrop 面板可见性仍不稳定，需核对 Wi-Fi 发射和服务发现
- [x] AirDrop 接收链路真机打通：iPhone 发送 87,820,487 B 文件完整落盘（+ 1,208 B AppleDouble），TLS `/Discover`/`/Ask`/`/Upload` 与 `close_notify` 正常
- [~] 大文件吞吐优化（目标 10 MB/s）：实验 168 最佳 40.03 s（perf `total_MBps=2.39`）；实验 169–170 曾出现无线侧 ~95% 重传慢态，实验 171 修复后稳定在 31.35 s / perf 3.06 MB/s（`live171.log`）与 37.84 s / 2.53 MB/s（`live171b.log`）。实验 172–173 启用 D1s CE AES-128-CTR 卸载并将同步 bulk-IN workers 改为异步 URB ring，完整上传 25.53 s / perf `total_MBps=3.76`（开窗 6.10 MB/s，`live173.log`，CRC `7c9d4a95`）。实验 174 POSIX fd/HTTP 16 KiB、177 drop_sd 优先级 23 保留；实验 175 4 块 GHASH/256 KiB SD、178 PBUF 池 16 KiB 均回退（后者触发 slab 堆异常）。**实验 180**（CE `start/finish` 与 GHASH 重叠，`live180.log`，CRC `8b611ae9`）：**23.65 s，主文件净吞吐 3.71 MB/s**（perf `total_MBps=4.10`，开窗 7.20 MB/s），`commit=1 rc=0`，TLS CPU 4.87 s、main 5.06 s、RX 3.20 s、drop_sd 3.57 s；实验 181 接收路径改动在 TLS 握手阶段触发 slab page fault 已回退，实验 182 恢复稳定，实验 183 寄存器内多块 GHASH 将 `ghash_ms` 降至 2.01 s、TLS CPU 4.67 s（24.06 s / 3.65 MB/s，perf 4.04，`live183.log`，CRC `8c4c4458`）。**实验 184**（异步 SD 池 3 MiB，`live184.log`，CRC `fba21d89`）：**21.60 s / 主文件 4.07 MB/s**（perf `total_MBps=4.50`，开窗 6.65 MB/s），`feed_ms` 8.38→2.55 s，`commit=1 rc=0`；TLS 4.69 s、main 5.08 s、RX 3.55 s、drop_sd 3.31 s、SD `fwrite_us=16.56 s`。实验 185（6 MiB SD 池）在 TLS 握手阶段触发 slab page fault 已回退；实验 186 恢复 3 MiB 基线；实验 187/188 优化 TCP 合并校验和并修正 8852C RX BW 为 3-bit（旧 `bw=1` 实为 80MHz，确认 80MHz VHT2SS MCS9/8），D1s TX 默认 MCS 提到 9（`live188.log`，CRC `5ad7e35f`）；实验 189 将 lwIP TCP 窗口扩到 2 MiB（scale 5），`tcpwnd avg 1.76 MB / min 940 KB`，`feed_ms` 降到 1.9 s（`live189.log`，CRC `4eda8d2e`）；实验 190 启用 A-MSDU 子帧零拷贝 join，`bridge_us` 降到 1.16 s、main 3.94 s、RX 2.98 s，完整上传 **21.98 s / 主文件 3.99 MB/s**（perf 4.49，开窗 71%，`live190.log`，CRC `b5b119a0`，`commit=1 rc=0`）。下一步继续降低 TLS/RX/SD/main 剩余开销，并处理 TLS 握手阶段偶发 slab 堆损坏根因
- [x] RTL8822CU 旧链路保留可编译（`RTL_WIFI_DRIVER=8822cu`）

进度以 [TODO.md](TODO.md) 为准。
