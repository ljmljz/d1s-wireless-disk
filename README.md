# D1s Wireless Disk — AirDrop 接收/分享设备

基于 **LCPI-PC-F133（全志 F133 / D1s 同源，RV64 C906）** + **USB RTL8822CU（主选无线模块，`0bda:c82c`；保留 RTL8852CU 兼容路径）** + **16 MiB SPI NOR（启动/系统）+ SD 卡（AirDrop 存储）**，运行 **Melis 4.0**。默认从 SPI NOR 启动，目标是把设备做成可被 iPhone / Mac 发现的 AirDrop 分享盘：

- iPhone 隔空投送文件 → 设备接收并保存到 SD 卡（`/mnt/E/airdrop`）
- 设备通过 Web/API 把文件反向隔空投送给 iPhone
- BLE 广播负责被 Apple 设备发现/唤醒，AWDL 负责实际传输

> **最新状态（2026-12-28，详细数据见 [docs/07-performance.md](docs/07-performance.md) §0）**
>
> | 方向 | 当前最佳 | 实验 | 口径与备注 |
> |---|---|---|---|
> | **RX（iPhone → D1s）** | **7.970 s / 11.020 MB/s** | exp315 | 80 MB `IMG_4274.MOV`（87,820,487 B），`/Upload -> HTTP/1.1 200 elapsed_ms=7970`，`commit=1 rc=0`；`total_MBps=12.09`、`open_MBps=12.87`（全程 15 槽、`open_pct=93%`）；server 2.83 s、main 1.50 s、RX 1.52 s、SD 1.54 s；`ip_chk=0/10772`；单次样本，100 MB × 5 次稳定验收仍待做 |
> | **RX（RTL8822CU `0bda:c82c`）** | **8.820 s / 9.957 MB/s**（perf `total=11.00`、`open=11.64`） | exp344 | `RTL_WIFI_DRIVER=8822cu` 统一栈 + 16 槽异步 bulk-OUT + **8×32 KiB 异步 bulk-IN URB 环 + `rxagg_size=0x05`/timeout `0x20`** + **无锁 SPSC RX 环 + 跳过 ACK/BA 解析 + RX 描述符 TSFL seqlock + RX FIFO 扩展模式 2（RX 88 KiB / TX 192 KiB）**：exp344 15/15 槽 `elapsed_ms=8820`、`read=87817287`、`commit=1 rc=0`、`open_pct=94%`、`idle=15%`；`rx_retry=2085/31650`（6.6%，exp328 基线 18.2%）、`rxerr drop=522/vht_err=1318/ofdm_err=1033`、`usb rx_ok=6096 max_len=23612 crc=0/timeouts=0`；exp342 默认 24 KiB FIFO 诊断为 `drop=4957`、重传 20.2%，exp343 64 KiB 降至 `drop=541`/7.85%；较 exp328（10.200 s / 8.610 MB/s，`open=9.96`）主文件 **+15.6%**、`open_MBps` **+16.9%**；TX FIFO 192 KiB 的 TX 回归 exp345 通过（15.687 s / 5.548 MB/s，+9.1%）；exp346 TX 原始帧快速路径固件下 RX 回归 exp347 **8.560 s / 10.260 MB/s**（`total=11.30`、`open=11.95`、15/15 槽、`rxretry frames=2355/31478`、`rxerr drop=435`）无退化 |
> | **TX（D1s → iPhone）** | **12.557 s / 6.931 MB/s** | exp297 | 同文件 `/Upload header → last progress`；upload end 13.712 s / 6.405 MB/s，全程 15 槽、`ba_holes=0`；单次样本 |
> | **TX（RTL8822CU `0bda:c82c`）** | **13.731 s / 6.338 MB/s**（upload end 14.649 s / 5.995 MB/s） | exp346 | **原始帧 TX 快速路径**：`rtl8822cu_dev_tx_frames()` 直接把 802.11 帧 + `TxMode*` 交给 `RtlJaguar3Device::send_raw_frames()`（共享 `build_tx_block_fields()`，绕过逐帧 radiotap 构造/解析与 vector 拷贝；聚合/QSEL/端点/描述符与 `send_packets()` 一致）；D1s→iPhone 80 MB（peer `da:ef:c6:85:f7:d4:8770`），iPhone 确认接收：`send upload end ok=1`、`send done res=0`、`asend done rc=0`；`txfail=0`、`txstats failed=0 inflight=0`；`asend` 总耗时 18.140 s / 4.841 MB/s；`read_ms=1508 enc_ms=12176 tls_wr_ms=8856 tls_wait_ms=2297 tls_bio_ms=5374 ce_ms=1245 ghash_ms=1676 sw_ms=0`；较 exp345（15.687 s / 5.548 MB/s，upload end 16.376 s / 5.363 MB/s）+14.2% / +11.8%；较 exp326 +24.6% / +25.8%；exp347 RX 回归无退化 |
>
> - 两方向均已真机跑通 iPhone ↔ AirDrop、`/Discover`、`/Ask`、`/Upload`、TLS 1.2、DVZip/CPIO 归档、AppleDouble 元数据与 SD 卡落盘。
> - **RX 当前瓶颈仍是单核 CPU，80 MB 单次达 11.02 MB/s（15 槽）**：exp315 中 server 2.83 s（GHASH 2.04 s + CE 601 ms，其中 csrc 441 ms 为密文 dcache 写回 DRAM）、main 1.50 s、RX 1.52 s、SD 1.54 s、tcpip 0.27 s、`idle=7%`。TLS GCM 解密输出到独立 64 B 对齐 `in_dec`，CE direct-out 直写明文并与 CPU GHASH 完全重叠（无 87 MB 回拷，`wait=6 ms`）；CE 任务静态复用、目的缓冲预 invalidate。GHASH 4 路/2 路聚合在 C906 上实测退化并已回退，当前仍是单块 8-bit Shoup。
> - **SD 忙等约束**：`drop_sd` 须保持优先级 20（高于 RX/TLS 22）；降为 23 会使 SD 块周转变慢并导致 `wait_ms=964`（exp316 反例，已回退）。
> - **尚待完成**：9/5 槽场景复测、RTL8852CU 在 `-O2` 与 RX 改动后的 TX 回归（RTL8822CU TX 已由 exp346 优化并补测）、100 MB × 5 次稳定性/校验；11.02 MB/s 是 80 MB 单次 15 槽结果，尚不能当作稳定指标（需 100 MB×5 中位数与多场景验证）。
> - **RX 开口吞吐后续对比（exp348–357，全部未保留/已回退）**：验证 TCP join 大包/少 flush、立即 ACK、RX FIFO mode3 128 KiB + agg timeout 0x10、vendor FW 0x00120009、MIF VHT Max MPDU 11454/HT Max A-MSDU 7935、EFUSE crystal cap→0x1040、闭环 CFO tracking、RXPSF 初始化；均无明确吞吐收益（`open_MBps` 仍 10.96–11.95），其中 CFO tracking/RXPSF 在 80 MB 上传中导致板端串口/USB 挂死需断电复位。源码已回到基线 `0af2ee4`（基线镜像已重编，板端需冷复位后刷回），详见 [docs/07-performance.md](docs/07-performance.md) §1.6。
> - RX 优化链：16 MiB 异步 SD 环 + `drop_sd` 优先级 20 → 热路径 `-O2` → 4 MiB TCP 接收窗口/`TCP_RCV_SCALE=6` → 无锁 RX 环 + TSF seqlock → TCP join 直写 lwIP `PBUF_POOL` 链并跳过合并校验和重算 → join 头尾缓存、错位快速拷贝 `airdrop_fast_copy`（RX 环/TCP join/storage SD 块）、poll 统计批量更新、关闭未使用 RX 质量统计、enqueue 去锁与 reorder/sched 缓存 → **TLS 独立解密缓冲 `in_dec` + CE direct-out 与 GHASH 完全重叠、CE 任务复用/缓存维护精简（exp315）**。TX 仍主要受 iPhone AWDL 时隙占空比、重传与 TCP 节奏限制。
> - **启动与存储（2026-12-28）**：板载 16 MiB SPI NOR（`XM25QH128DHIQU`，JEDEC `0x204018`）已正常识别并作为默认启动介质；NOR `bootA` 扩为 4096 扇区（2 MiB），`pack -a nor -n 16` 生成完整 16 MiB 裸镜像 `melis_16Mnor.fex`。SD 卡启动信息已清除（boot0/启动包头部清零），但保留卡上 20 MiB 处的 Allwinner MBR/分区表与数据；NOR 启动时内核解析该 MBR，将卡上 FAT16 `UDISK` 分区挂载为 `/mnt/E`，AirDrop 仍落盘 `/mnt/E/airdrop`。NOR 上的小 UDISK 注册为 `NORUDISK`（F: 备用，避免占用 E:）。
>
> 文档导航：[README](README.md) 负责概览与快速开始；[TODO.md](TODO.md) 是计划/待办；[docs/04-airdrop.md](docs/04-airdrop.md) 是协议与实现说明；[docs/07-performance.md](docs/07-performance.md) 是唯一性能实验记录；[docs/08-pc-secondary-display.md](docs/08-pc-secondary-display.md) 是 PC 副屏（USB Display / 仪表盘 / AirDrop 文件同步）规划与设计；[DEBUG.md](DEBUG.md) 是板卡操作、日志与故障排查手册。
>
> **新分支规划（`pc-secondary-display-airdrop`，已合并 `master`，无线主选 RTL8822CU）**：D1s 通过 USB0 OTG 连接 PC，实现 USB 副屏（7 寸 RGB 800×480 先行、9.2 寸 MIPI 预留）、PC 指标仪表盘（主题/静态与动态背景）以及 AirDrop 文件经 USB 同步到 PC 指定目录；详见 [docs/08-pc-secondary-display.md](docs/08-pc-secondary-display.md)。既有 AirDrop RX/TX 基线代码与性能约束保持不变。当前已实现并验证 M1/M3（USB Vendor 设备枚举、PING/PONG、RGB565 帧流与 FRAME_ACK；`host/pc/usbdisp_tool.py` / `usbdisp_mirror.py`），M2 disp2 800×480 双缓冲图层已烧录待接屏目视。分支已合并 `master` 的 RTL8822CU 统一栈与 16 MiB SPI NOR 启动/SD 存储改动，默认构建无线驱动为 **RTL8822CU（`RTL_WIFI_DRIVER=8822cu`）**。

## 硬件与接法

| 项 | 选型 | 说明 |
|----|------|------|
| 板卡 | **LCPI-PC-F133**（LC / LctechPi，F133，64 MB DDR2，**16 MiB SPI NOR：XM25QH128DHIQU**） | SoC 与 D1s 同源（sun20iw1p1） |
| Wi-Fi/BT | **RTL8822CU（主选，`0bda:c82c`）/ RTL8852CU（兼容，`0bda:c85a`）** | USB1 Type-C HOST，USB 2.0 High-Speed |
| 存储 | **SPI NOR 16 MiB（启动/系统）+ SD 卡，TF 卡座 → SDC0（4-bit，可移除）** | 默认从 SPI NOR 启动；插 SD 卡时卡上 FAT16 UDISK 自动挂载 `/mnt/E`（AirDrop 保存到 `/mnt/E/airdrop`） |
| 板载 Wi-Fi | TL8189FQB2 → SDC1 | **禁用** |
| 调试串口 | UART0 `PE2/PE3`，115200 8N1 | CH343 `1a86:55d3`，Linux 下为 `/dev/ttyACM*` |
| 运行环境 | Melis 4.0（RT-Thread 内核 + 全志中间件 + lwIP + mbedTLS） | 单核 RISC-V C906，无 MMU |

原理图与芯片/模组手册在 [reference/](reference/README.md)。USB/FEL/串口接法与恢复流程见 [DEBUG.md](DEBUG.md)。

## 关键技术路线

| 层 | 当前方案 | 说明 |
|----|------|------|
| Wi-Fi 驱动 | **RTL8822CU devourer 驱动**（`drivers/rtl8822cu/`，默认，`RTL_WIFI_DRIVER=8822cu`）；RTL8852CU Kestrel 独立驱动（`drivers/rtl8852cu/`，兼容/回归，`RTL_WIFI_DRIVER=8852cu`） | RTL8822CU Jaguar3 / RTL8852CU Kestrel；USB1 HOST + Melis USB 适配；不使用 Linux `rtw88`/mac80211 |
| 注入/monitor | raw mgmt/data TX + monitor RX；硬件 station identity/ACK/BlockAck/TSF | AWDL 所需 per-frame TX/ACK、信道切换与 TSF 同步 |
| BLE | RTL8822CU / RTL8852CU BT USB-HCI + LE advertising/scanning（随主选驱动） | 芯片对应 coex 配置；iPhone 可发现设备 AirDrop 面板 |
| 无线链路 | AWDL（Apple Wireless Direct Link） | 5 GHz ch149 / 80 MHz，TLV4/TLV18/MIF、FCM363 wire-phase |
| 应用协议 | AirDrop（mDNS + HTTPS + `/Discover` / `/Ask` / `/Upload`） | 参考 OpenDrop / ESP32Drop；TLS 1.2 自签身份，仅“所有人”模式 |
| 数据加密 | D1s CE 硬件 AES-128-CTR + CPU GHASH | RX 解密 CE/GHASH 重叠；TX 加密 4 KiB 流水 + CE 直接写目标缓冲 |
| 吞吐优化 | Block Ack / A-MPDU / A-MSDU、80 MHz、MTU 1500、异步 URB/零拷贝/大缓冲 | 见 [docs/07-performance.md](docs/07-performance.md) |

> **当前主选无线模块为 RTL8822CU（`0bda:c82c`，默认构建 `RTL_WIFI_DRIVER=8822cu`）**：统一栈 80 MB 真机 RX 最佳 exp344 **8.820 s / 9.957 MB/s**（perf `total=11.00`、`open=11.64`，RX FIFO 扩展 + 异步 URB 环 + 无锁 RX 环），TX 最佳 exp346 **13.731 s / 6.338 MB/s**（原始帧 TX 快速路径），exp347 RX 回归 8.560 s / 10.260 MB/s 无退化，见 [docs/07-performance.md](docs/07-performance.md) §1.6。RTL8852CU（Kestrel 独立驱动）保留为兼容/回归路径（exp315 RX 7.970 s / 11.020 MB/s、exp297 TX 12.557 s / 6.931 MB/s），可用 `RTL_WIFI_DRIVER=8852cu` 构建；`scripts/patch-rtl8822cu-vendor.py` 及部分历史文档保留用于旧板兼容与参考。

### 必须满足的硬件前提（已达成）

1. monitor + 802.11 帧注入（raw TX / ACK）；
2. 固定信道（6 / 44 / 149）与 TSF 时间同步；
3. 管理帧/数据帧可控收发与 Block Ack 协商。

## 目录结构

```
d1s-wireless-disk/
├── README.md                   # 项目概览、当前结果、快速开始、文档导航
├── TODO.md                     # 计划/待办/风险/已完成里程碑（当前状态以本文件为准）
├── DEBUG.md                    # 板卡接线、构建烧录、日志字段、故障恢复与调试索引
├── docs/
│   ├── 00-overview.md  01-hardware.md  02-melis-sdk.md  03-rtl8822cu.md
│   ├── 04-airdrop.md           # AirDrop/AWDL 协议、实现结构与收发数据路径
│   ├── 05-bringup-plan.md
│   └── 07-performance.md       # 性能数据与实验记录（唯一来源）
├── Makefile / env.sh           # 顶层封装与开发环境
├── apps/airdropd/              # 守护进程入口、AWDL 调度/桥接、TCP join、mDNS/WebUI
├── components/                 # airdrop / storage / bluetooth / webui / ui / wifi
├── drivers/
│   ├── rtl8822cu/              # RTL8822CU USB devourer 驱动（默认，RTL_WIFI_DRIVER=8822cu）
│   ├── rtl8852cu/              # RTL8852CU Kestrel 独立驱动（兼容/回归，RTL_WIFI_DRIVER=8852cu）
│   └── rtl8822cs/              # RTL8822CS SDIO（legacy 参考）
├── third_party/                # devourer / owl / opendrop / esp32drop / nekodrop（下载，不入库）
├── patches/                    # SDK 差异补丁（01–05）+ SHA256SUMS
├── scripts/                    # 获取 SDK/驱动/资料、应用补丁、编译、打包、烧录
├── tests/                      # 宿主机协议/重排/TCP join/RX 环单测
├── sdk/                        # Melis 4.0 SDK（脚本下载，不入库）
├── toolchain/                  # 外部工具链位置
└── out/                        # 构建日志/性能日志/产物（不入库）
```

## 快速开始

```bash
# 0) 宿主机依赖（仅首次；需要 sudo）
./scripts/setup-host.sh

# 1) 拉取干净的 Melis SDK + RISC-V 工具链（约 2.3 GB，需网络）
./scripts/fetch-sdk.sh

# 2) 应用 SDK 补丁并同步本仓库源码到工程
#    01–04 包含至 exp302 的内核/lwIP/mbedTLS/CE/USB/SD 配置修改，
#    05 补齐 16 MiB NOR bootA 与 NOR 启动/SD 数据分区挂载；
#    AirDrop/驱动/devourer 源码由脚本从本仓库复制。
#    注意：应用补丁后不要再运行 new-board.sh（会覆盖已打补丁的工程）。
./scripts/apply-sdk-patch.sh

# 3) 可选：生成自签 TLS 身份；运行时放到 SD 卡 /mnt/airdrop/
./scripts/gen-airdrop-cert.sh

# 4) 编译、打包（进入 env.sh 后）
source env.sh
make build                              # 默认 RTL8822CU；RTL8852CU 板子：make -j8 RTL_WIFI_DRIVER=8852cu
make pack                               # 默认 pack -a nor -n 16（16 MiB NOR 裸镜像）
# 等价手工命令：./scripts/pack.sh -a nor -n 16

# 5) 宿主机协议与单元测试（无需硬件）
make -C tests && ./tests/test_airdrop

# 6) 烧录/升级（详见 DEBUG.md）
./scripts/flash.sh info                 # 查看 16M NOR 镜像与 FEL/xfel 信息
./scripts/flash.sh fel                  # FEL + xfel 写 16M SPI NOR（默认固件更新路径）
# 历史/备用：SD bootcard 布局与 sfw 只写 SD，不更新 NOR 固件
# ./scripts/fel_flash_sd.py / ./scripts/serial_flash.py
```

说明：
- 默认启动介质为板载 **16 MiB SPI NOR**（`XM25QH128DHIQU`，JEDEC `0x204018`）；`bootA` 已扩为 4096 扇区（2 MiB），`pack -a nor -n 16` 产出完整 16 MiB 裸镜像 `sdk/d1s-melis/out/d1s-wireless-disk/melis_16Mnor.fex`（用于 `xfel spinor write 0`）。同目录 `*_16Mnor.img` 是 PhoenixCard 格式（`IMAGEWTY` 头），**不要**直接当 NOR 裸镜像写入。
- SD 卡启动信息已清除（boot0/启动包头部为 0），插卡上电仍从 NOR 启动；卡上 20 MiB 处 MBR/分区表及 FAT16 `UDISK` 保留，NOR 启动时自动挂载为 `/mnt/E`，AirDrop 保存到 `/mnt/E/airdrop`。不要恢复 SD 卡 boot0（SD 启动优先级高于 NOR）。
- `patches/01-melis-kernel.patch`、`02-melis-drivers.patch`、`03-lwip-mbedtls.patch`、`04-board-project.patch`、`05-nor-boot-sd-storage.patch` 与 `patches/SHA256SUMS` 构成可复现补丁集；完整源码以本仓库当前分支为准。
- 可选参考代码/旧驱动按需运行 `./scripts/fetch-driver.sh`、`./scripts/fetch-airdrop-refs.sh`、`./scripts/fetch-bt-firmware.sh`。`airdrop_key.pem` 私钥不入库。

## 当前状态

**已验证**
- [x] F133 基线、**16 MiB SPI NOR 默认启动**、SD 卡 FAT16 UDISK 挂载 `/mnt/E` 落盘、UART0 调试串口、D2 LED 心跳、FEL + xfel 写 NOR（历史 SD 启动/`sfw` 保留备用）
- [x] RTL8852CU 独立驱动：Wi-Fi raw TX/RX、AWDL、TSF、station identity/硬件 ACK 与 BlockAck
- [x] RTL8852CU BT/BLE：固件下载、BD_ADDR、LE 广播/扫描、共存配置；iPhone AirDrop 面板可见 `RTL8852CU-Drop`
- [x] 入站 AirDrop：`/Discover`、`/Ask`、`/Upload`、TLS 1.2、DVZip/CPIO、AppleDouble；80 MB 文件完整落盘
- [x] 出站 AirDrop：Web/API 发起的流式反向发送，mbedTLS + CE AES-CTR/GHASH、chunked `/Upload`
- [x] 聚合与协议优化：RX 硬件 BA + A-MSDU、TX BA/BAR 100 ms + A-MPDU（`TX_AMPDU_MAX=64`）、FCM363 wire-phase
- [x] 性能：RX exp315 **7.97 s / 11.02 MB/s**（perf `total_MBps=12.09`、`open_MBps=12.87`，80 MB 单次/15 槽）；TX exp297 **12.56 s / 6.93 MB/s**（80 MB，详见 [07-performance.md](docs/07-performance.md)）

**进行中 / 未决**
- [ ] 9/5 槽场景复测 RX exp315 与 4 MiB TCP 窗口
- [ ] TX 回归确认（当前 `-O2` 与 RX 改动后保持 ≥ exp297）
- [ ] 继续降低 RX 单核 CPU：server GHASH/CE 密文写回、main bridge/flush/tap、RX 解析
- [ ] 10 MB/s 稳定达成：80 MB 单次已 11.02 MB/s（exp315）；仍需 100 MB × 5 次、SHA-256 校验、无 `.part`、无崩溃/堆增长
- [ ] 长时稳定性：空闲/多次传输后 USB bulk-OUT、堆水位与偶发 USB0 gadget 断言观察
- [ ] 产品化：开机自启/看门狗、进度 UI、iOS/macOS 兼容矩阵、联系人模式身份策略、归档元数据/预览解析

完整待办见 [TODO.md](TODO.md)，未决与风险见 [DEBUG.md](DEBUG.md) 与 [TODO.md](TODO.md) 风险登记。

## 文档导航

| 文档 | 内容 | 维护约定 |
|---|---|---|
| [README.md](README.md) | 项目概览、硬件、快速开始、当前能力与结果摘要 | 仅放当前结论与入口，不堆叠实验过程 |
| [TODO.md](TODO.md) | 当前重点、待办清单、风险登记、已完成里程碑 | 计划/状态唯一来源 |
| [docs/04-airdrop.md](docs/04-airdrop.md) | AirDrop/AWDL 协议、模块结构、RX/TX 数据路径、边界 | 协议与实现说明，不放性能流水账 |
| [docs/07-performance.md](docs/07-performance.md) | 性能口径、当前结果速查、完整实验记录、nekodrop 历史调研 | 性能数据与实验结论唯一来源 |
| [DEBUG.md](DEBUG.md) | 接线、构建、烧录、串口/测试命令、日志字段、故障与恢复、调试索引 | 板卡操作与排障唯一来源 |
| [docs/00-overview.md](docs/00-overview.md)、[01-hardware.md](docs/01-hardware.md)、[02-melis-sdk.md](docs/02-melis-sdk.md)、[03-rtl8822cu.md](docs/03-rtl8822cu.md) | 系统拆分资料与旧驱动说明 | 历史/分层资料 |
