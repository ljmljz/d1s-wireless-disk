> 最后更新：2026-12-28 · 当前状态：**RX（iPhone→D1s）exp315 80 MB = 7.970 s / 11.020 MB/s（perf `total_MBps=12.09`、`open_MBps=12.87`，全程 15 槽、`open_pct=93%`；server 2.83 s、main 1.50 s、RX 1.52 s、SD 1.54 s；`ip_chk=0/10772`；单次样本）；TX（D1s→iPhone）exp297 = 12.557 s / 6.931 MB/s（upload end 13.712 s / 6.405 MB/s，全程 15 槽、`ba_holes=0`）**。RX 通过 TLS 独立解密缓冲 + CE direct-out 与 GHASH 完全重叠、CE 缓存维护精简，80 MB 单次达到 11.02 MB/s；9/5 槽场景、100 MB×5 稳定验收与 TX 回归待复测。另：RTL8822CU（`RTL_WIFI_DRIVER=8822cu`）统一栈已用 80 MB 真机跑通 RX/TX：RX 在异步 bulk-IN 环基础上，exp327/328 将默认策略对齐 vendor USB2.0/8852CU（8×32 KiB URB + `rxagg_size=0x05`/timeout `0x20`），并已提交无锁 SPSC RX 环 + 跳过 ACK/BA 解析 + RX 描述符 TSFL seqlock（exp330 15 槽 **10.070 s / 8.72 MB/s**、`total=9.58`、`open=10.17`；exp332 `main tsf_ms=330→15`、`open=10.04`）；exp342–344 通过 `[perf] rxerr`/`rxretry` 拆分定位 MAC RX FIFO 满丢帧（默认 24 KiB 时 `drop=4957`、重传 20.2%），提交 RX FIFO 扩展模式 2（RX 88 KiB/TX 192 KiB）后 exp344 15/15 槽达到 **8.820 s / 9.957 MB/s**（`total=11.00`、`open=11.64`、`rx_retry=2085/31650` 6.6%、`drop=522`），较 exp328 主文件 +15.6%、`open_MBps` +16.9%；TX 修复 16 帧 batch 上限为 32 后 exp326 80 MB 发送成功（17.116 s / 5.085 MB/s，15 槽，iPhone 确认接收）；RX FIFO 88 KiB / TX FIFO 192 KiB 固件 TX 回归 exp345 通过：header→last 15.687 s / 5.548 MB/s、upload end 16.376 s / 5.363 MB/s（较 exp326 +9.1% / +12.6%，`txfail=0`、`txstats failed=0`、iPhone 确认接收）；exp346 新增 8822CU 原始帧 TX 快速路径后 header→last **13.731 s / 6.338 MB/s**、upload end **14.649 s / 5.995 MB/s**（较 exp345 +14.2% / +11.8%，`txfail=0`、`txstats failed=0`、iPhone 确认接收），exp347 同固件 RX 回归 **8.560 s / 10.260 MB/s**（`total=11.30`、`open=11.95`、15/15 槽、`rxerr drop=435`）无退化；BT 共存自动切换（exp340/341）等反例已回退，硬件 BlockAck responder 校验与异步 bulk-IN 环等历史见 07 §1.6。9/5 槽采样、RTL8822CU TX 继续优化（剩余大头 TLS/加密）与 8852CU 回归待继续，见 07 §1.6。启动与存储：默认从 16 MiB SPI NOR（`XM25QH128DHIQU`，`0x204018`）启动，SD 启动信息已清除，卡上 FAT16 UDISK 在 NOR 启动时挂载 `/mnt/E`。性能数据见 [docs/07-performance.md](docs/07-performance.md) §0，协议/实现见 [docs/04-airdrop.md](docs/04-airdrop.md)，板卡操作与排障见 [DEBUG.md](DEBUG.md)。

图例：`[ ]` 待办 · `[~]` 进行中 · `[x]` 完成 · `[!]` 阻塞/风险

## PC 副屏 + AirDrop（`pc-secondary-display-airdrop` 分支，规划/实施中）

> 2026-12-28：已合并 `master`（RTL8822CU 统一栈 + 16 MiB SPI NOR 默认启动/SD 存储）；后续以 **RTL8822CU** 为主选无线模块（项目 Makefile 默认 `RTL_WIFI_DRIVER=8822cu`；RTL8852CU 保留 `RTL_WIFI_DRIVER=8852cu` 兼容/回归）。USB0 usbdisp gadget 与 USB1 无线驱动相互独立。

详见 [docs/08-pc-secondary-display.md](docs/08-pc-secondary-display.md)。目标：D1s USB0 OTG 接 PC 做 USB Display（首版 7 寸 RGB 800×480 镜像；9.2 寸 MIPI 预留）；PC 经 USB 下发 CPU/内存/GPU 使用率与温度，副屏本地渲染仪表盘并支持主题/静态与动态背景；同一 USB 链路把 `/mnt/E/airdrop` 文件同步到 PC 指定目录。约束：不回退既有 AirDrop RX/TX 基线与性能（RTL8822CU 主选 exp344/exp346；RTL8852CU 兼容 exp315/exp297）；默认启动设备为 16 MiB SPI NOR。

- [x] M0 文档与规划（本文件 + README/TODO 索引）
- [x] M1 D1s `usbdisp` vendor gadget（USB0 device，VID:PID `1209:D15A`，EP2 OUT/EP1 IN）+ 协议骨架（PING/PONG/SET_MODE/SET_THEME/METRICS）+ PC WinUSB 工具/INF（真机 ping/pong、set-mode、metrics 已验证；WinUSB 需 FILE_FLAG_OVERLAPPED；VBUS 掉电重枚举生命周期已修复）
- [~] M2 7 寸 RGB 800×480 点亮（disp2 ch2/l0 z16 RGB565 双缓冲 + 测试图已烧录，启动日志确认 800×480 fb 分配成功；目视待接屏确认）
- [x] M3 镜像帧通路（PC 抓屏/彩条 → RGB565 bulk 帧 → D1s 直写后台 fb→翻页→FRAME_ACK；`--source bars 10fps` 实测 6.5fps/0 drop、USB ~47ms/帧；`--source screen` Python 原型 4.3fps，C++/DXGI agent 待做）
- [ ] M4 仪表盘模式（METRICS 1 Hz、主题/静态与动态背景、上传图片、持久化）
- [ ] M5 AirDrop 文件同步（FILE_LIST/READ、.part 原子落盘、续传、SHA-256 校验）
- [ ] M6 PC C++ agent/设置界面/托盘、完整测试与文档；AirDrop 回归（空闲 USB 副屏不拖慢 exp315/exp297）

## 当前重点（按优先级）

1. [ ] **复测稳定性与场景覆盖**
   - 9 槽（及 5 槽）场景复测 RX exp315 与 4 MiB TCP 窗口；分别记录主文件吞吐、`open_pct`、`open_MBps`、`rx_retry`、`slots_avg`。
   - TX 回归：当前热路径 `-O2` 与 RX exp298–315 改动后，确认 RTL8852CU TX 80 MB 保持 ≥ exp297（12.557 s / 6.931 MB/s）；同时测 9 槽场景。RTL8822CU TX exp326 已打通（17.116 s / 5.085 MB/s，15 槽），继续优化其吞吐并补 9/5 槽。
   - 多次采样取中位数，确认 RX 11.02 MB/s（exp315）与 TX 6.93 MB/s 可复现，而非单次 15 槽波动；完成 100 MB×5 验收。
2. [ ] **继续降低 RX 单核 CPU（当前主瓶颈）**
   - server（exp315 2.83 s / 80 MB）：GHASH 约 2.04 s、CE `ce_ms=601 ms`（其中 `csrc=441 ms` 是密文 dcache 到 DRAM 的必需回写、`cfg=41 ms`、`wait=6 ms`、`inv=6 ms`）、HTTP/feed≈0.3 s。解密回拷与 CE 忙等已消除；GHASH 4 路/2 路聚合在 C906 上实测退化并已回退；余下可评估 GHASH 访存/指令优化与密文写回重叠（跨记录流水），否则接近单核上限。
   - main（exp315 1.50 s）：`bridge_us≈487 ms`、`tap_us≈214 ms`、`flush_ms≈268 ms`、`reorder_ms≈29 ms`、mDNS/AirDrop/WebUI≈54 ms。剩余热点在 bridge 解析/拷贝、reorder 与 tap USB ACK 提交。
   - RX 线程（1.52 s）：已关闭未使用的质量/路径统计、enqueue 去锁与错位快速拷贝；剩余主要是 USB URB 回调/submit 与 RX 描述符/解析。
   - SD 线程（1.54 s）：每 256 KiB 写后忙等卡编程约占 1.5 s CPU；`drop_sd` 优先级 20 必须保留（exp316 降为 23 导致 `wait_ms=964`、`fwrite_us=10.4 s`，已回退）。TX 回归与 9 槽数据不可遗漏。
3. [ ] **TX 继续优化（保持不回退）**
   - 90 MB 级发送仍受 AWDL 时隙/重传/TCP 节奏影响；在不破坏 15 槽最佳与 `ba_holes=0` 前提下，优化 `frame→g_txb→URB` 剩余拷贝与发送线程读/加密重叠。RTL8822CU exp326 已成功但比 8852CU exp297 慢约 27%（`tls_wait_ms=5633`、发送期 `ba_holes` 271→313），需继续定位 TX 路径/BA/节奏差距。
   - 任何调度/MIF/BA/RX 聚合/RX 重排/`g_rx_ba_enable` 改动必须单独 A/B，并回归 TX。
4. [ ] **10 MB/s 验收**
   - 100 MB 不可压缩单文件 × 5 次，双向中位数 ≥10 MB/s；SHA-256 与发送资源一致；无 `.part`、无崩溃、堆/CPU 水位可复现（见 [07-performance.md](docs/07-performance.md) §2.3）。
   - RX 80 MB 单次 15 槽样本已达 11.02 MB/s（perf `total_MBps=12.09`，exp315）；稳定 10 MB/s 仍需 100 MB×5 与 9/5 槽场景验证。
5. [ ] **长时稳定性**
   - 连续多次传输、空闲后唤醒、MGMT/TX bulk-OUT `-116`、USB0 gadget 偶发断言、TLS 握手阶段 slab 堆异常回归。
   - 观察堆峰值/碎片与 `rxdrop`、`txfail`、`usb errs/timeouts`。

## 待办清单

### 无线与协议

- [x] RTL8852CU（Kestrel C8852C，`0bda:c85a`）独立驱动：raw mgmt/data TX、monitor RX、TSF、station identity/硬件 ACK/BlockAck、CE AES-CTR
- [x] RTL8822CU（Jaguar3 C8822C，`0bda:c82c`）统一栈构建修复与真机 RX 复测：`RTL_WIFI_DRIVER=8822cu` 80 MB exp317 = 18.870 s / 4.653 MB/s（perf `total_MBps=5.08`、`open_MBps=6.44`、`open_pct=78%`、`slots_avg=12.56`、`commit=1 rc=0`；见 07 §1.6）
- [x] RTL8822CU 16 槽自回收异步 bulk-OUT URB 环 + Jaguar3 `send_one/send_built_block/send_packets` 按描述符 QSEL 端点路由 + RX 同步 bulk-IN 超时 5000 ms：exp318/320 = 18.020 s / 4.873 MB/s 与 16.480 s / 5.329 MB/s（`total_MBps=5.32/5.82`、`open_MBps=5.64/6.17`，15 槽，`commit=1 rc=0`），main 2.79→2.51–2.58 s、`tx_us` 1025→385–395 ms、`tap_us` 1146→502–517 ms，消除同步 bulk-OUT 启动 unlink 崩溃（exp318–320 日志）
- [x] RTL8822CU 硬件 BlockAck 核对与 ADDBA 接入：按 OpenIPC/devourer `docs/aggregation.md`，Jaguar3 `SetAckResponder`（MACID+net_type）即硬件 BlockAck responder，无需 BA CAM 表项；本地 devourer 增加 `blockack_rx_ok=true`，`rtl8822cu_dev_accept_block_ack()` 回读校验后才接受 ADDBA（日志 `hw_ba=1`），exp321 80 MB 回归无回归
- [x] RTL8822CU TX 方向（D1s→iPhone）首次打通：修复 `rtl8822cu_dev_tx_frames()` TX batch 上限 16→32（与 `TX_BATCH_MAX=32` 对齐，exp325 旧上限静默丢帧导致失败）；exp326 80 MB 发送成功（17.116 s / 5.085 MB/s，upload end 18.435 s / 4.764 MB/s，15 槽，`txfail=0`、`txstats failed=0`，iPhone 确认接收；见 07 §1.6）
- [ ] RTL8822CU TX 吞吐优化与 RX/TX 9/5 槽继续采样（exp326 TX 17.116 s / 5.085 MB/s，较 8852CU exp297 慢约 27%，`tls_wait_ms=5633`、发送期 `ba_holes` 271→313；RX 已由 exp327/328 的 8×32 KiB URB + `rxagg_size=0x05` 提升至 **10.200 s / 8.610 MB/s**、`open_MBps=9.96`，main 1.68 s / RX 1.73 s / SD 1.54 s / server 2.95 s；后续继续定位 `rx_retry=5708/31332`（约 18%）与 8852CU 回归）
- [x] RTL8822CU RX 异步 bulk-IN URB 环（8×16 KiB 常驻 URB，完成回调仅标记+信号量、RX 线程顺序分发/重提交，保持聚合默认 0x03/16 KB，exp323/324：19.670 s / 4.465 MB/s 与 **13.110 s / 6.699 MB/s**、`open_MBps=7.85`、`open_pct=94%`、`commit=1 rc=0`）；**exp327/328 进一步将 RX 默认对齐 vendor USB2.0/8852CU（8×32 KiB URB + `rxagg_size=0x05`/timeout `0x20`）**：exp327（5–15 槽）`open_MBps=9.91`，exp328（9–15 槽、`slots_avg=14.70`）**10.200 s / 8.610 MB/s**（`total=9.40`、`open=9.96`、`commit=1 rc=0`、`usb rx_ok=6524 max_len=23052`、`rx_retry=5708/31332`），较 exp324 主文件 +28.5%、`open_MBps` +26.9%；exp322 旧同步路径 0x05/32 KB 反例已被取代
- [x] RTL8852CU BT/BLE：USB 复合设备、内嵌 `0xfc20` 固件、BD_ADDR、LE 广播/扫描、8852C coex（BT_PLT/scoreboard/BTG）
- [x] AWDL：ch149/80 MHz、MIF/TLV4/TLV18、FCM363 wire-phase、调度与开窗保护
- [x] BA/A-MPDU/A-MSDU：RX 硬件 BA + A-MSDU；TX BA + BAR 100 ms + `TX_AMPDU_MAX=64`
- [ ] 9/5 槽场景下每时隙效率提升与重传控制（iPhone 决定占空比，D1s 只能跟随）
- [ ] 新 iPhone/iOS 版本回归；多 peer/邻居干扰场景验证
- [ ] 联系人模式 Apple 身份/证书策略（当前仅“所有人”可发现）
- [ ] Apple 归档元数据/预览解析（当前仅保存主文件与 AppleDouble）

### 数据面与性能

- [x] RX：异步 SD 环 `16 MiB`（64×256 KiB，64 B 对齐）+ `drop_sd` 优先级 20；`wait_ms=0`、`fwrite_us≈6.2 s`
- [x] RX：4 MiB TCP 接收窗口 + `TCP_RCV_SCALE=6`（`TCP_SND_BUF=1460*1400` 不变）
- [x] RX：无锁 SPSC `MelisRxRing`（128×16 KiB）、`rtl8852cu_dev_poll` 去 `rx_mu`、TSF seqlock
- [x] RX（RTL8822CU）：无锁 SPSC RX 环 + `rtl8822cu_dev_poll` 去 `rx_mu` + 跳过 ACK/BA 解析（`dcfg.rx.skip_ack_ba=true`）+ RX 描述符 TSFL seqlock（exp330 15 槽 10.070 s / 8.72 MB/s，`open=10.17`；exp332 `main tsf_ms=330→15`、`open=10.04`）
- [x] RX（RTL8822CU）：`[perf] rxerr`（`REG_RXERR_RPT`）/`rxretry agg,single,amsdu` 诊断 + **RX FIFO 扩展模式 2（RX 88 KiB / TX 192 KiB）**：exp342 默认 24 KiB `drop=4957`/重传 20.2% → exp344 **8.820 s / 9.957 MB/s**（`total=11.00`、`open=11.64`、15/15 槽、`rx_retry=2085/31650` 6.6%、`drop=522`），较 exp328 +15.6% / open +16.9%；exp347 回归 8.560 s / 10.260 MB/s（`total=11.30`、`open=11.95`、`drop=435`）无退化
- [x] RX（RTL8822CU）vendor/Linux 驱动对比与开口吞吐实验（exp348–357，均未保留/已回退）：TCP join 大包/少 flush、立即 ACK、RX FIFO mode3 128 KiB + agg timeout 0x10、vendor FW `0x00120009`、MIF max MPDU/AMSDU、EFUSE crystal cap→`0x1040`、闭环 CFO tracking、RXPSF 初始化均无明确收益或上传中导致板端失联；`open_MBps` 平台 11–12 MB/s，源码回到基线 `0af2ee4`（基线镜像已重编），详见 07 §1.6
- [x] RTL8822CU TX 在 RX FIFO 扩展（TX FIFO 192 KiB）后的 80 MB 回归：exp345 header→last 15.687 s / 5.548 MB/s、upload end 16.376 s / 5.363 MB/s（exp326 为 17.116 s / 5.085 MB/s，+9.1% / +12.6%），`txfail=0`、`txstats failed=0`、iPhone 确认接收；9/5 槽复测仍待做
- [x] RTL8822CU TX 原始帧快速路径：`rtl8822cu_dev_tx_frames()` 直接把 802.11 帧交给 `RtlJaguar3Device::send_raw_frames()`，与 `build_tx_block()` 共享 `build_tx_block_fields()`，绕过逐帧 radiotap 构造/解析与 vector 拷贝；exp346 header→last **13.731 s / 6.338 MB/s**、upload end **14.649 s / 5.995 MB/s**（较 exp345 +14.2% / +11.8%，`txfail=0`、`txstats failed=0`、iPhone 确认接收）；exp347 RX 回归无退化
- [x] RX：TCP join 直写 lwIP `PBUF_POOL` 链，`CHECKSUM_CHECK_TCP=0` 下跳过合并校验和重算（`flush_ms 628→271 ms`）
- [x] RX：join 头/尾缓存、错位快速拷贝 `airdrop_fast_copy`、poll 统计批量更新、上传期慢速轮询、关闭未使用的质量统计、reorder/sched 缓存、storage SD 块快速拷贝与 enqueue 去锁（exp305–311；server CPU 3.72→3.37 s、main 1.96→1.43 s、RX 1.75→1.73 s）；GHASH 4 路/2 路聚合实测退化已回退
- [x] TX：64 KiB/32 块异步 URB、pbuf 引用零拷贝队列、`awdl_output_ip6` 去中间 pbuf、lwIP TCP 软背压 30 帧
- [x] TX：CE/GHASH 4 KiB 流水、`out_msg` 64 B 对齐、CE 直接写目标缓冲、chunk 16320 B（`sw_ms=0`）
- [x] 热路径 `-O2`（覆盖 main/桥接/调度/存储/加密/驱动；镜像 1,490,944 B 刷机正常）
- [ ] 9 槽/5 槽性能复测与低占空比优化
- [ ] RX CPU 优化（见“当前重点”）
- [ ] TX 继续优化与 RTL8852CU 回归（RTL8822CU exp346 已优化到 6.338 MB/s；剩余 TLS/加密 `tls_wr_ms`/`enc_ms` 大头与 9/5 槽差距）
- [ ] 100 MB × 5 次 10 MB/s 验收与 SHA-256 校验

### 存储、平台与工具

- [x] SDC0 TF 卡 4-bit、UDISK 分区上限 20 MiB→512 MiB（大文件可落盘）
- [x] 16 MiB SPI NOR（`XM25QH128DHIQU`，`0x204018`）识别、16M 完整镜像（`pack -a nor -n 16`，`bootA` 4096 扇区=2 MiB）写入并默认启动；FEL + xfel `spinor write` 更新
- [x] SD 卡去除启动信息（boot0/启动包头部清零，保留 20 MiB MBR/ROOTFS/FAT16 UDISK）；NOR 启动时解析 bootcard MBR，将 SD FAT16 UDISK 挂载 `/mnt/E`，AirDrop 仍落盘 `/mnt/E/airdrop`；NOR 小 UDISK 改名 `NORUDISK` 让出 E:
- [x] 历史/备用：串口 `sfw`（1.5 Mbaud）+ `scripts/serial_flash.py`；FEL `fel_flash_sd.py` 全量/`--pkg-only` 写 SD（均不更新 NOR）
- [x] 主机端 `apply-sdk-patch.sh` 纯补丁化（`01`–`05` + `SHA256SUMS`）+ 源码从仓库同步
- [x] 宿主机测试：`test_airdrop`、`test_awdl_tcp_join`、`test_awdl_sched`、`test_melis_rx_ring`
- [x] VirtualBox OHCI 故障恢复脚本 `scripts/recover-usb.sh`
- [ ] 开机自启、看门狗与异常自动恢复
- [ ] 传输进度 UI（LED / 屏）与功耗/发热评估
- [ ] iOS/macOS 兼容矩阵与发布/许可整理（参考实现 GPL-2.0/3.0 边界）

### 稳定性 / 架构

- [ ] 定位 TLS 握手阶段偶发 slab 堆 `z_freechunk` page fault 根因（大 pbuf/SD 池/阈值配置触发；当前配置稳定，但根因未明）
- [ ] 观察并降低偶发 USB0 gadget 断言/`rt_mutex_take` 中断断言（历史出现在重配置/启动阶段，冷启动恢复）
- [ ] 长时间空闲后 MGMT/TX bulk-OUT `-116` 复现与恢复验证（当前 `clear_halt`+重试+超时上限 250 ms）
- [ ] NOR 串口在线升级/回滚（当前固件更新走 FEL + xfel 写 16M NOR；`sfw` 仅写 SD 启动槽）

## 风险登记

| # | 风险 | 影响 | 缓解 / 现状 |
|---|---|---|---|
| R1 | iPhone AWDL 时隙占空比自行切换（15/9/5/3） | 整段吞吐波动大，低占空比下难达 10 MB/s | 只能提高窗内效率；按槽位分组报告，不依赖强制调度 |
| R2 | D1s 单核 CPU 饱和 | RX 继续提速受限（exp315 server 2.83 s、main 1.50 s、RX 1.52 s、SD 1.54 s、`idle=7%`） | 优先削减 GHASH/CE 回写、main/RX/SD 开销；每轮对比 CPU 子项 |
| R3 | 大内存配置触发 slab 堆 page fault | `/Upload` TLS 握手崩溃 | 保守增配并真机复测；历史失败配置见 07 §0.2 |
| R4 | USB bulk-OUT `-116`/gadget 断言 | 设备消失/上传失败 | 首帧/失败 `clear_halt`+重试、超时 250 ms；串口/FEL 恢复 |
| R5 | 64 MB DDR 内存紧张 | 大缓冲/多连接易碎片或失败 | 流式处理、限额；监控堆峰值；避免盲目扩大 pbuf/SD 池 |
| R6 | 仅“所有人”可发现 | 联系人模式不可用 | 自签 TLS 身份；Apple 联系人身份为后续课题 |
| R7 | RTL8852CU 长时稳定性未充分验证 | 多次传输/空闲后可能掉线 | 增加长测与自动恢复；保留串口日志 |
| R8 | VirtualBox USB/OHCI 丢失串口 | 测试中断 | `scripts/recover-usb.sh`；重连串口 |
| R9 | 参考实现许可（OWL/OpenDrop/nekodrop 为 GPL） | 发布合规 | 仅学习思路，结论落到自有实现；复用代码需评估许可 |
| R10 | AirDrop 为 Apple 私有协议 | 新 iOS 版本可能不兼容 | 维护兼容矩阵并保留真机回归流程 |

## 已完成里程碑（摘要）

- **板卡与系统**：F133 独立工程、16 MiB SPI NOR（`XM25QH128DHIQU`）默认启动、SD 卡数据分区（FAT16 UDISK）在 NOR 启动时挂载 `/mnt/E`、UART0/CH343、D2 LED、FEL + xfel 写 16M NOR（历史 SD 启动/串口 `sfw` 保留备用）；SDC0 TF 卡与 USB1 Host（EHCI）稳定工作。
- **AirDrop RX（2026-12-16 → 2026-12-26）**：从首次真机单图 98 s / 0.020 MB/s 起步 → 异步 SD/事件唤醒/FAT 修复 → CE AES-CTR 与 GHASH 重叠/多块累加/展开 → 异步 bulk-IN、TLS 零拷贝、固定槽 RX 环、A-MSDU 零拷贝 join → RTL8852CU 硬件 BA/A-MSDU/MIF 对齐 → 16 MiB SD 环、4 MiB TCP 窗口、无锁 RX 环、TCP join 直写 pbuf → join 缓存/错位快速拷贝/poll 批量统计/关闭未使用 RX 质量统计/storage SD 块快速拷贝 → TLS 独立解密缓冲 `in_dec` + CE direct-out 与 GHASH 完全重叠、CE 任务复用/缓存维护精简；80 MB 达 **7.970 s / 11.020 MB/s**（exp315，单次 15 槽，perf `total_MBps=12.09`、`open_MBps=12.87`）。详见 [docs/07-performance.md](docs/07-performance.md) §1.1–§1.3、§1.5。
- **AirDrop TX（2026-12-23 → 2026-12-25）**：1.06 MB/s 基线 → Kestrel `WD_PAGE`/256 KiB 对齐 SD 读/2 MB sndbuf/TX guard/TX A-MPDU 64/BAR 100 ms/wire-phase/RTO 500 ms/route 回退 → raw TX 快速路径、32→64 KiB URB、CE/GHASH 流水、lwIP 背压、pbuf 零拷贝队列、CE 直接写目标缓冲；80 MB 达 **12.557 s / 6.931 MB/s**（exp297）。RTL8822CU TX exp326 完成 80 MB 真机发送（17.116 s / 5.085 MB/s，修复 16→32 帧 batch 上限静默丢帧后，iPhone 确认接收），详见 [docs/07-performance.md](docs/07-performance.md) §1.4、§1.6。
- **RTL8852CU 驱动与 BT/BLE**：从 RTL8822CU 迁移独立 Kestrel 驱动；定位并修复早期 bulk-IN drain/连续 sink 接管导致的 ACK/BA 回归（exp158）；完成 BT 固件/共存/LE 广播，iPhone 真机发现并收发。详见 [docs/07-performance.md](docs/07-performance.md) §1.2 与 [DEBUG.md](DEBUG.md)。
- **测试与诊断**：`[perf] summary/main/gcrypto/tasks`、`[storage]` 细项、`tcptx/txstats/brx/rxreorder/rxagg` 计数器；宿主机单测与串口/日志复现流程。详见 [DEBUG.md](DEBUG.md) 与 [docs/07-performance.md](docs/07-performance.md) §2.4。

## 文档维护约定

- **README.md**：只保留项目概览、当前能力、最新结果摘要、快速开始与文档导航；不追加实验流水账。
- **TODO.md**：计划、待办、风险与已完成里程碑摘要的唯一来源；实验数据不要复制到这里，只链接 07-performance 对应章节。
- **docs/04-airdrop.md**：协议/实现结构与数据路径；不写实验历史与逐次性能数据（只放当前结果链接）。
- **docs/07-performance.md**：性能数据与实验结论的唯一来源；新实验按 §1.5 标题递增追加并同步更新 §0 仪表盘。
- **DEBUG.md**：板卡操作、烧录、日志字段、故障与恢复；实验历史用索引表链接到 07-performance，不重复粘贴长日志。
- 每次推进后同步检查这 5 个文件；提交前确认无未验证源码混入、无 UTF-8/中文乱码、链接可跳转。
