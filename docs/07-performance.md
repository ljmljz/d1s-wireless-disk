# 07 · 性能测试与优化记录

> 最后更新：2026-12-27
>
> 本文件是 D1s AirDrop **性能数据与实验结论的唯一来源**。
> - 协议、实现结构与代码路径：见 [04-airdrop.md](04-airdrop.md)
> - 板卡构建、烧录、故障排查与日志字段：见 [DEBUG.md](../DEBUG.md)
> - 当前计划与待办：见 [TODO.md](../TODO.md)
> - 项目概览与快速开始：见 [README.md](../README.md)
>
> 文中的实验编号是开发过程中的工作编号，不是版本号。历史记录保留当时原始口径、日志文件名与失败结论；**以 §0 的当前结果为准**，不要把历史章节中的中间配置当作现状。
>
> **结构**：§0 当前结果速查 · §1 完整实验记录（1.1 RX 起步 / 1.2 RTL8852CU 迁移与恢复 / 1.3 RX 爬坡 / 1.4 TX / 1.5 RX 298–316 / 1.6 RTL8822CU 统一栈复测与 TX）· §2 测量口径与验收 · §3 nekodrop 历史调研

## 0. 当前结果速查

### 0.1 当前最佳

测试文件：`/mnt/E/airdrop/IMG_4274.MOV`，87,820,487 B（十进制 MB = 1,000,000 B）。
除特别注明外，表中耗时均为单次实测，链路时隙由 iPhone 决定。

| 方向 | 最佳实验 | 主指标 | 口径与关键证据 | 详情 |
|---|---|---|---|---:|
| **RX（iPhone → D1s）** | **exp315** | **7.970 s / 11.020 MB/s** | `/Upload -> HTTP/1.1 200 ... elapsed_ms=7970`、`read=87829717`、`commit=1 rc=0`；`[perf] summary`：`open_pct=93%`（全程 15 槽）、`total_MBps=12.09`、`open_MBps=12.87`；`tcpwnd avg=3.83 MB`；`wait_ms=0`、`feed_ms=500`、`fwrite_us=6.00 s`；`bridge_us=487 ms`；server CPU **2.83 s**（`ghash_ms=2039`、`ce_ms=601`；CE 细分 `csrc=441 ms` 为密文 dcache 回写，`wait=6 ms`、`inv=6 ms`）、main 1.50 s、RX 1.52 s、SD 1.54 s、tcpip 0.27 s；`ip_chk=0/10772`；单次 80 MB/15 槽样本 | §1.5.3 |
| **RX（RTL8822CU `0bda:c82c`，统一栈）** | **exp344** | **8.820 s / 9.957 MB/s**（perf `total_MBps=11.00`、`open_MBps=11.64`） | 异步 bulk-OUT + **8×32 KiB 异步 bulk-IN URB 环 + `rxagg_size=0x05` / timeout `0x20`** + **无锁 SPSC RX 环 + 跳过 ACK/BA 解析 + RX 描述符 TSFL seqlock + RX FIFO 扩展模式 2（RX 88 KiB / TX 192 KiB）**：exp344 15/15 槽（`open_pct=94%`）`elapsed_ms=8820`、`read=87817287`、`commit=1 rc=0`；`rx_retry=2085/31650`（6.6%）、`rxerr drop=522/vht_err=1318/ofdm_err=1033`、`usb rx_ok=6096 max_len=23612 timeouts=0 errs=0 crc=0`；较 exp328（10.200 s / 8.610 MB/s、`open_MBps=9.96`）+15.6% / `open_MBps` +16.9%；exp342 默认 24 KiB FIFO 诊断 `drop=4957`/重传 20.2%，exp343 64 KiB `drop=541`/7.85%；exp346 固件下 RX 回归 exp347 8.560 s / 10.260 MB/s（`total=11.30`、`open=11.95`、15/15 槽、`rx_retry=2145/31478`、`rxerr drop=435`）无退化 | §1.6 |
| **TX（D1s → iPhone）** | **exp297** | **12.557 s / 6.931 MB/s**（upload end 13.712 s / 6.405 MB/s） | `/Upload header → 最后一条 send progress`；全程 15 槽、`ba_holes=0`；`ce_ms=1408`、`ghash_ms=1763`、`sw_ms=0` | §1.4.8 |
| **TX（D1s → iPhone，RTL8822CU `0bda:c82c`）** | **exp346** | **13.731 s / 6.338 MB/s**（upload end 14.649 s / 5.995 MB/s） | **原始帧 TX 快速路径**：`rtl8822cu_dev_tx_frames()` 直接把 802.11 帧 + `TxMode*` 交给 `send_raw_frames()`，绕过逐帧 radiotap 构造/解析与 vector 拷贝，聚合/QSEL/端点/描述符与 `send_packets()` 一致；`/Upload header → 最后一条 send progress`，`asend` 总耗时 18.140 s / 4.841 MB/s；`send upload end ok=1`、`txfail=0`、`inflight=0`、iPhone 确认接收；`enc_ms=12176`、`tls_wr_ms=8856`、`tls_wait_ms=2297`、`ce_ms=1245`、`ghash_ms=1676`、`sw_ms=0`；较 exp345（15.687 s / 5.548 MB/s，upload end 16.376 s / 5.363 MB/s）+14.2% / +11.8%；exp347 RX 回归无退化 | §1.6 |
| TX 10 MiB 对照 | exp264 | 2.995 s / 3.50 MB/s（upload end 3.67 s / 2.86 MB/s） | 10 MiB `send10m.bin`；`tls_wait_ms=0`、`dupacks=33`、`fr=11`、`rtos=1` | §1.4.1 |

**RX 优化主线（80 MB，主文件口径）**

| 实验 | 主要改动 | 耗时 | 吞吐 | 备注 |
|---|---|---:|---:|---|
| exp297 | RX 基线（TX 优化版固件） | 18.100 s | 4.852 MB/s | `open_pct=72%`，`feed_ms=2740` |
| exp298 | 异步 SD 环 3→8 MiB | 16.550 s | 5.306 MB/s | `open_pct=64%`，`feed_ms=2160` |
| exp299 | 异步 SD 环 8→16 MiB + `wait/copy` 诊断 | 13.370 s | 6.569 MB/s | `open_pct=89%`，暴露 `wait_ms=1963` |
| exp300 | `drop_sd` 优先级 23→20 | 12.660 s | 6.937 MB/s | `wait_ms=0`、`fwrite_us=6.33 s` |
| exp301 | 热路径 `-O2` | 17.140 s | 5.73 MB/s | 本轮 9 槽为主（`open_pct=59%`）；`open_MBps=9.67`，保留 |
| exp302 | 4 MiB TCP 接收窗口 + `TCP_RCV_SCALE=6` | 11.260 s | 7.800 MB/s | 全程 15 槽，`total_MBps=8.73` |
| exp303 | 无锁 SPSC RX 环 + TSF seqlock + main 子项 profiling | 17.580 s | 5.00 MB/s | 本轮 9 槽为主；定位到 `flush_ms=628` |
| exp304 | TCP join 直写 lwIP PBUF_POOL 链、跳过合并校验和重算 | 9.670 s | 9.080 MB/s | `total_MBps=10.01`，`flush_ms 628→271 ms` |
| exp305 | join 头/尾 pbuf 缓存 + 上传期慢速轮询 4 ms 节流 + ACK 小批不预留 60 KiB | 9.600 s | 9.148 MB/s | main 1.83 s；`mdns_ms 121→36 ms` |
| exp306 | 4 路 GHASH（H²/H³/H⁴） | 14.500 s | 6.06 MB/s | `ghash_ms 2123→3851` 反例，回退 |
| exp307 | `airdrop_fast_copy` 错位快速拷贝（RX 环 + join pbuf） | 9.330 s | 9.413 MB/s | `bridge_us 657→496 ms`；`poll_us 787 ms` |
| exp308 | poll 统计批量更新 + radio 单次时间戳 + 细分 profiling | 9.250 s | 9.494 MB/s | 早期最佳（后被 311/315 超过）；main 1.54 s、RX 1.80 s、`idle=9%` |
| exp309 | 2 路 GHASH + RX 细分 profiling | 9.680 s | 9.072 MB/s | `ghash_ms 2100→2433` 反例，回退；定位 `rx_quality≈176 ms` |
| exp310 | 关闭 AirDrop 未使用的 RX 质量统计 + reorder/sched 缓存 + retry-only dup 扫描 | 9.550 s | 9.196 MB/s | main 1.40 s、RX 1.73 s、`idle=12%`；CPU 更低，本轮链路略慢 |
| exp311 | storage 写入改用 `airdrop_fast_copy`（减少 DVZip→SD 块逐字节拷贝）+ `enqueue_rx` 去锁 + 桥接直通帧快速拷贝 | 8.570 s | 10.247 MB/s | 首次突破 10 MB/s（80 MB 单次/15 槽）；server 3.37 s、`copy_ms 435→275`、`feed_ms 630→530`；`total_MBps=11.37`、`open_MBps=12.01` |
| exp312–314 | CE 解密改走 64 B 对齐独立输出缓冲直写 decrypt（`in_dec`，不再回拷 87 MB），CPU 对 `in_msg` 密文 GHASH 与 CE 完全重叠；CE 静态任务描述符、目的缓冲预 invalidate、key clean 缓存 | 8.630 s（exp314，同链路对照） | 10.17 MB/s（open_MBps≈12.01） | 定位到 CE 为 `CE_NO_IRQ` 忙等；原地两半拆分暴露 `wait=719 ms`；exp314 `wait=2 ms` 但 `cdst=438 ms`；exp315 去掉后 server 3.37→2.83 s |
| **exp315** | **最终采用**：TLS GCM 解密输出到独立 64 B 对齐 `in_dec` + CE direct-out，GPU/CPU GHASH 完全重叠；源/目的 cache 维护分离（src clean 必需，dst 开始前 invalidate、结束后 invalidate）；CE 任务复用与 key clean 缓存 | **7.970 s** | **11.020 MB/s** | **当前最佳**：`open_MBps=12.87`（exp311 12.01，+7.2%）；`total_MBps=12.09`；server 2.83 s（-16%）；`ip_chk=0/10772`；单次 80 MB/15 槽 |
| exp316 | 尝试降低 SD 瓶颈：`drop_sd` 优先级 20→23 | 未计（首轮 7 槽 HTTP 400 非固件问题；次轮 9–15 槽 11.20 s） | 8.65 MB/s（次轮） | **反例**：`wait_ms=964`、`fwrite_us=10.4 s`、`max_us=927 ms`；SD 线程被抢占导致块周转变慢、环被填满，回退优先级 20 |

**TX 优化主线（80 MB，`header → last progress` 口径）**

| 实验 | 主要改动 | 耗时 | 吞吐 | 备注 |
|---|---|---:|---:|---|
| exp283 | TX A-MPDU/BA、BAR 100 ms、FCM363 wire-phase、RTO 500 ms、`TX_AMPDU_MAX=64` | 23.924 s | 3.638 MB/s | upload end 24.874 s / 3.531 MB/s |
| exp286（中位） | raw 快速路径 + 32 KiB/20 块 URB | 16.570 s | 5.252 MB/s | 两次 15 槽成功运行约 16.57 s |
| exp294 | CE/GHASH 4 KiB 流水 + lwIP TCP 软背压 18 帧 | 15.885 s | 5.479 MB/s | `ba_holes=0`，`ce_ms+ghash_ms` 降至 3.93 s |
| exp295 | TX 拷贝削减 + 64 KiB/32 块 URB + 软上限 30 帧 | 13.807 s | 6.303 MB/s | 全程 15 槽 |
| exp296 | lwIP pbuf 零拷贝引用队列 + 去掉中间 Ethernet pbuf | 13.440 s | 6.476 MB/s | `ba_holes=0` |
| **exp297** | **CE 输出直接写目标缓冲（64 B 对齐、16320 B chunk）** | **12.557 s** | **6.931 MB/s** | `ba_holes=0`，`sw_ms=0` |

### 0.2 当前瓶颈与未决

- **RX：80 MB 单次样本达到 11.020 MB/s（15 槽/93% 开窗），仍受单核 CPU 限制。** exp315 任务 CPU：server **2.83 s**（`ghash_ms=2039` + CE `ce_ms=601`，其中 `csrc=441 ms` 是密文 dcache 到 DRAM 的必需回写、`cfg=41 ms`、`wait=6 ms`、`inv=6 ms`）、main 1.50 s（`bridge_us=487`、`flush_ms=268`、`tap_us=214`）、RX 线程 1.52 s、SD 1.54 s、tcpip 0.27 s、`idle=7%`。16 MiB 异步 SD 环使 `wait_ms=0`；4 MiB TCP 窗口使 `tcpwnd avg≈3.8 MB`。剩余大头是 server GHASH（约 2.0 s）、RX/main/SD 各约 1.5 s；GHASH 4 路/2 路聚合已验证在 C906 上退化并回退。
- **SD 忙等约束**：SD 驱动在每个 256 KiB 写后忙等卡编程（约 1.5 s CPU/80 MB）；`drop_sd` 必须保持优先级 20（高于 RX/TLS 22）及时提交下一块，降为 23 会造成块周转变慢与 `wait_ms=964`（exp316 反例，已回退）。
- **TX：仍主要受 AWDL 时隙占空比、重传与 TCP/TLS 节奏影响。** exp297 在全程 15 槽、`ba_holes=0` 下达到 6.93 MB/s；9/5 槽场景会显著回落。RTL8822CU 经 exp346 原始帧 TX 快速路径后 header→last 达到 **13.731 s / 6.338 MB/s**（upload end 14.649 s / 5.995 MB/s），较 exp345 +14.2% / +11.8%，但仍比 8852CU exp297 低约 9%；剩余 TX CPU 大头为 TLS/加密（exp346 `enc_ms=12176`，其中 `tls_wr_ms=8856`、`tls_wait_ms=2297`；`ce_ms=1245`、`ghash_ms=1676`）。
- **未决验证项**：9/5 槽场景下复测 RX exp315 与 4 MiB 窗口；100 MB × 5 次中位数验收（本次为 80 MB 单次 15 槽样本，尚不能当作稳定 11 MB/s）；`-O2` 与 RX 改动后的 RTL8852CU TX 回归（RTL8822CU 已由 exp326 补测，见 §2.3）。
- **RTL8822CU（`0bda:c82c`）复测（exp317–324）**：统一栈在 `RTL_WIFI_DRIVER=8822cu` 下已打通 80 MB RX；exp321 回归 17.840 s / 4.923 MB/s（`total_MBps=5.37`、`open_MBps=5.68`、15/15 槽、`hw_ba=1`、`rx_retry=3146`、`usb crc=0/timeouts=0`）；按 devourer `docs/aggregation.md` 核对后确认 Jaguar3 硬件 ACK responder 已直接提供硬件 BlockAck（无需 BA CAM 表项），本轮在 ADDBA 路径加入 `MACID+net_type` 回读校验与 `hw_ba=1` 日志；exp322 增大 RX 聚合/URB 为反例已回退；**exp323/324 移植 8×16 KB 异步 bulk-IN URB 环后**，exp323 在 iPhone 9–15 槽（`open_pct=62%`）下取得 `open_MBps=7.76`，exp324 复测 15/15 槽（`open_pct=94%`）达到 **13.110 s / 6.699 MB/s**（`total_MBps=7.39`、`open_MBps=7.85`，当前最佳；相对 exp317 4.653 MB/s 提升 44%），速率分布稳定在 `0x3f/0x3e`（VHT2SS MCS8/9），RX 线程 2.05 s、main 2.26 s、server 2.85 s、SD 1.71 s，无崩溃（`tsfback=1117`、`seq_ooo=70` 主机重排正常）；CPU `idle=33%`，比之前 43–53% 更忙，若速率继续提升将接近单核瓶颈；exp317 同步 bulk-OUT 基线 18.870 s / 4.653 MB/s（perf `total_MBps=5.08`、`open_MBps=6.44`，`open_pct=78%`、`slots_avg=12.56`）；移植 16 槽自回收异步 bulk-OUT 环并接入 Jaguar3 TX 热路径后 exp318/320 为 18.020 s / 4.873 MB/s 与 16.480 s / 5.329 MB/s（perf `total_MBps=5.32/5.82`、`open_MBps=5.64/6.17`，均 15 槽/94% 开窗），main CPU 2.79→2.51–2.58 s、`tx_us` 1025→385–395 ms、`tap_us` 1146→502–517 ms、RX 线程 2.55→2.15–2.28 s，且消除了启动/热路径上同步 bulk-OUT 超时 unlink 触发的 EHCI `EXC_LOAD_PAGE_FAULT`（历史上 exp106 同类问题）。exp319 重试在 9.6 MB 收到 HTTP 400（窗口内 `rx_retry=1505/3581` 42%，`tcpdiag dup=19/oos=150/drop=19`，存储 `commit=0`；属已知偶发链路 400，非崩溃）；`open_MBps` 两次异步样本 5.64/6.17 略低于 exp317 单次 6.44，需更多样本确认链路/异步 ACK 提交节奏影响。与 RTL8852CU exp315（11.02 MB/s）相比，8822CU 仍受 iPhone 发送速率/同步 RX 架构限制，但 CPU 剩余大头为 server（约 3.0 s）与 RX（约 2.2 s）；RX/TLS/CE 路径与 8852CU 共用且正常（`ip_chk=0/10722`）。TX 方向 exp325 使用旧 16 帧上限（`rtl8822cu_dev_tx_frames()` 与 `TX_BATCH_MAX=32` 不一致）时静默丢帧：90 s 仅推进到 36.7 MB（约 0.44 MB/s）、`txfail=20674` 而 `txstats failed=0`，iPhone 接受后传输失败；将上限对齐到 32 后 exp326 80 MB 发送成功（iPhone 确认接收），`header→last progress` 17.116 s / 5.085 MB/s（upload end 18.435 s / 4.764 MB/s，`asend` 21.360 s），15 槽、`tx=63264 txfail=0`、`txstats failed=0 inflight=0`、发送期 `ba_holes` 271→313（max 12），`ce_ms=1227`/`ghash_ms=1555`/`sw_ms=0`、`tls_wait_ms=5633`；较 8852CU exp297 的 6.931 MB/s 仍有约 27% 差距，TX 吞吐优化与 9/5 槽采样待继续。RX 侧 exp327 起将 8822CU 默认 RX policy 对齐 vendor USB2.0/HALMAC（`rxagg_size=0x05` 约 20 KiB + `timeout=0x20`）并把异步 RX 环 URB 改为 8×32 KiB：exp327 在 5–15 槽（`open_pct=69%`）下 `open_MBps=9.91`；exp328 复测 9–15 槽（`slots_avg=14.70`、`open_pct=94%`）达到 **10.200 s / 8.610 MB/s**（`total_MBps=9.40`、`open_MBps=9.96`，较 exp324 主文件 +28.5%/`open_MBps` +26.9%），`usb rx_ok=6524 max_len=23052 timeouts=0 errs=0 crc=0`、`rx_retry=5708/31332`、main 1.68 s / RX 1.73 s / SD 1.54 s / server 2.95 s / tcpip 0.25 s；确认异步环下的聚合/URB 对齐收益，旧同步路径 exp322 反例不再适用。exp344 之后 TX 回归 exp345 通过（header→last 15.687 s / 5.548 MB/s、upload end 16.376 s / 5.363 MB/s）；exp346 新增 8822CU 原始帧 TX 快速路径，header→last 提升到 **13.731 s / 6.338 MB/s**（upload end 14.649 s / 5.995 MB/s，较 exp345 +14.2% / +11.8%，iPhone 确认接收）；exp347 同固件 RX 回归 **8.560 s / 10.260 MB/s**（`total_MBps=11.30`、`open_MBps=11.95`，15/15 槽、`rx_retry=2145/31478`、`rxerr drop=435`），RX 无退化。
- **历史风险提示**：RTL8852CU 早期若干大内存配置（16 KiB pbuf 池 exp178、6 MiB SD 池 exp185、`TCP_WND_UPDATE_THRESHOLD` 调整 exp192 等）在 `/Upload` TLS 握手阶段触发 slab `z_freechunk` page fault，均已回退；后续增大内存池/阈值必须先在真机复测握手稳定性。详见 §1.2–§1.3 与 DEBUG 故障表。

### 0.3 测量口径与复现速查

- **RX 主指标**：iPhone AirDrop 发送 80 MB 文件，串口日志中 `/Upload -> HTTP/1.1 200 ... elapsed_ms=<ms>`；主文件净吞吐 = 87,820,487 B / elapsed_ms。`[perf] summary` 的 `total_MBps/open_MBps` 是 802.11 数据字节口径，不能替代主文件净吞吐。
- **TX 主指标**：`/Upload header`（收到 `/Ask` 200 并发出 Upload 头）→ 最后一条 `send progress 87031808/87820487`；`upload end` 为到 `send upload end` 的时间（含尾部与 200）。详见 §1.4 各表口径。
- **日志与产物**：原始串口日志保存在 `out/perf/live*.log`、`upload*.log`；本轮关键日志为 `live297*`（TX）、`exp304_rx1.raw`–`exp315_rx1.raw`（RX，含 exp312/313/314 诊断与 exp316 反例，需另存/归档）、`exp317_rx1.raw`/`exp318_rx1.raw`/`exp319_fail.raw`/`exp320_rx1.raw`/`exp321_rx1.raw`/`exp322_rx1.raw`/`exp323_rx1.raw`/`exp324_rx1.raw`/`exp325_tx1.raw`/`exp326_tx1.raw`/`exp327_rx1.raw`/`exp328_rx1.raw`（RTL8822CU 统一栈复测、异步 bulk-OUT A/B、硬件 BlockAck responder 校验、RX 聚合参数反例、异步 bulk-IN URB 环、TX exp325 失败/exp326 成功对照与 RX 聚合/URB 对齐 exp327/328；exp342–344 `rxerr`/RX FIFO 扩展、exp345 TX 回归、exp346 TX 原始帧快速路径、exp347 RX 回归）。
- **测试流程与验收标准**：§2.3；日志字段与诊断参数：§2.4 与 [DEBUG.md](../DEBUG.md)。
- **注意**：同一次实验的耗时受 iPhone 时隙（15/9/5/3 槽）与重传率影响很大；比较改动时优先看 `open_MBps`、任务 CPU 子项与 `open_pct`，不要只比较总耗时。

## 1. 完整实验记录

### 1.1 早期 AirDrop 接收基线（RTL8822CU，实验 1–111）

> 历史阶段：本段为 RTL8822CU（Jaguar3）时期的 RX 接收实验与小文件基线，相关驱动/配置/开关多数已被 RTL8852CU 方案取代；仅保留作问题定位与协议行为参考。

同一张 `IMG_4253.JPG`，主文件 1,920,963 B，另有 1,208 B AppleDouble 元数据。表中用主文件字节数除以服务端记录的 `/Upload` 耗时，1 MB = 1,000,000 B。各版本仅为单次样本，未控制手机对端时隙占比，不能把全部差异归于代码。

| 已验证版本 | 主要变化 | 耗时 | 有效吞吐 | 相对上一版 |
|---|---|---:|---:|---:|
| 基线 `b346110` / SDK `1ce544f1` | 事件唤醒、固定 RX 环、完整关闭流程 | 98.12 s | 0.0196 MB/s | — |
| 实验 1 `91486a77` | 每文件 64 KiB stdio 全缓冲 | 20.58 s | 0.0933 MB/s | 4.77× |
| 实验 2 `3ac07151` | 8 × 64 KiB 有界异步写队列 | 5.15 s | 0.373 MB/s | 4.00× |
| 实验 3 `cd9edb55` | SD 驱动 ready/TRAN 后不再休眠 | 4.99 s | 0.385 MB/s | 1.03× |
| 实验 10 `f45aa0a9` | 恢复 CCA；FAT 去掉 `MS_SYNCHRONOUS` 并在关闭/改名显式 fsync | 3.52 s | 0.546 MB/s | 1.42× |
| 实验 13 `4ff673f4` | 128 KiB×8 异步 SD、事件唤醒与队列优化（15/16 时隙） | 2.06 s | 0.933 MB/s | 1.71× |
| 实验 68 `bad6d235` | 接受 ADDBA、`[perf]` 分段诊断（5–15 时隙，88% 开窗） | 4.82 s | 0.398 MB/s | 0.43× |
| 实验 69 `e44e2d4b` | 拒绝 RX ADDBA（`--no-rxba`）走非聚合单帧，修复 reorder flush（49% 开窗） | **1.72 s** | **1.117 MB/s** | **2.81×** |
| 实验 70 `e44e2d4b`+`--ack-now` | 立即 TCP ACK、4 USB RX worker（9 时隙，66% 开窗，TCP oos=620） | **1.55 s** | **1.24 MB/s** | **1.11×** |
| 实验 71 `0273ff96` | `--rx-workers 8`（9 时隙，64% 开窗，TCP oos=350） | 1.66 s | 1.16 MB/s | 0.93× |
| 实验 72 `ff5ed5a7` | 去掉 `--ack-now` 回到 delayed ACK（9 时隙，60% 开窗，TCP oos=721） | 2.13 s | 0.90 MB/s | 0.78× |
| 实验 73 `c0da36df` | `--ack-now --rx-workers 1`（9 时隙，61% 开窗，`tsfback=0`，TCP oos=360） | **1.52 s** | **1.26 MB/s** | **1.40×** |
| 实验 74 | 接受 ADDBA/A-MPDU + 主机 50 ms 重排 | 3.74 s | 0.51 MB/s | 0.41× |
| 实验 75 | CRC/ICV/RXDMA 诊断与 RX 聚合参数；`RXPKT_OVF=0` | 2.83 s | 0.68 MB/s | 1.33× |
| 实验 76 | 绕过主机重排、保留 A-MSDU | 2.18 s | 0.88 MB/s | 1.29× |
| 实验 77 | 固定 4 ms ACK pacing（5 时隙） | 4.85 s | 0.40 MB/s | 0.45× |
| 实验 82 `61db4e73` | ADDBA + A-MSDU、立即 ACK、1 worker、绕过重排、主线程 3 帧批量 TX（9/16，`open_MBps=2.52`） | **1.30 s** | **1.48 MB/s** | **1.68×** |
| 实验 83 `d02d5b2f` | 修复非 Upload 响应等待 FIN；`amsdu=607`、对端 `close_notify` | 1.75 s | 1.10 MB/s | 0.74× |
| 实验 84 `80e43a1c` | 重新开启主机重排（5 时隙） | 3.82 s | 0.50 MB/s | 0.45× |
| 实验 85 `fe91ebeb` | A-MSDU + 延迟 ACK、绕过重排（`tx=815`、`ack_delay=564`） | 1.81 s | 1.06 MB/s | 0.72× |
| 实验 86 `816c5c12` | `LWIP_TCPIP_CORE_LOCKING_INPUT=1` 直收 + 延迟 ACK（9/16） | 1.72 s | 1.12 MB/s | 1.06× |
| 实验 87 `892ed8f8` | 直收 + 立即 ACK（前 500 ms 为 5 时隙） | 2.07 s | 0.93 MB/s | 0.83× |
| 实验 88 `f6957485` | D1s TLV18 镜像 iPhone 序列；全程 5/16 | 3.22 s | 0.60 MB/s | 0.65× |
| 实验 89 `54c4fd0a` | `--force-master` 声明 D1s 为 root；iPhone 接受但仍 9/16 | 3.26 s | 0.59 MB/s | 0.98× |
| 实验 90 `1379d887` | 当前板卡：回退直收/force-master，立即 ACK、1 worker、绕过重排、默认 lwIP 输入；全程 5/16 时隙 | 3.29 s | 0.58 MB/s | 0.98× |
| 实验 91 `be61f996` | 3 ms 主机重排 + RX 聚合超时 4 + TX report/RSSI/PPDU 诊断；全程 5/16，`open_MBps=1.50` | 4.19 s | 0.46 MB/s | 0.79× |
| 实验 92 `ff202b6c` | 恢复接收基线，仅桥接 TCP ACK 严格限 `sched_open` 真开窗；5/16、`open_MBps=1.91`、TCP oos 490→200、TX drop 18→12 | 3.17 s | 0.61 MB/s | 1.03× |
| 实验 93 `7a4f36f6` | 5 ms 重排+迟到帧转发修复+同流前进 ACK 合并；9/16、`tx=680 coal=663`、`timeouts=12 late=0`、`open_MBps=1.82` | 1.80 s | 1.07 MB/s | 0.72× |
| 实验 94 `4afcf78b` | 回退重排/合并，VHT MCS map 限 MCS0–7；9/16、`rate=0x3d/0x3a`、`rx_retry=152`、`open_MBps=1.62`、s1 近 500 ms 停顿 | 2.17 s | 0.89 MB/s | 0.83× |
| 实验 95 `dde14e91` | 恢复 MCS map、严格开窗 TX、开窗边界重放最近纯 ACK、TX report 来源分类；9/16、`open_MBps=1.92`，确认丢弃均来自桥接 ACK（8/361 采样） | 1.79 s | 1.07 MB/s | 0.72× |
| 实验 96 `5f9fa075` | TX 末尾保护 8 ms、关闭 RCR CRC 接收 + 10 ms 主机重排；5/16、`open_MBps=1.64`、`rxreorder timeouts=17 late=0`、`crc_data=0` 仍永久缺口，退化 | 3.67 s | 0.52 MB/s | 0.49× |
| 实验 97/98 `9ad899f3` | 修复 SD `UDISK` 20→512 MiB 并重格 FAT16；87,820,487 B 大文件跑通（5/9/15 时隙切换、TX A-MPDU）；全程 `open_MBps=2.36`，15/16 阶段峰值 2.62 MB/s 空口/2.56 MB/s 以太网 | 66.34 s | **1.32 MB/s** | 大文件基线 |
| 实验 99 `258f2be9` | 移除 TX endpoint/QSEL 强制覆盖（3 bulk-OUT 队列路由、TX A-MPDU）+ `--no-amsdu`；三次 87.8 MB 均 HTTP 200，`open_MBps=2.26/1.93/2.08`，平均 MPDU/PPDU≈5 但未提速 | 71.40/76.45/74.03 s | 1.35/1.28/1.31 MB/s | 低于基线，A-MSDU 已恢复 |
| 实验 100 `913f46a0` | 保留 TX 队列路由、恢复 A-MSDU 与 2SS MCS0–9；启用 lwIP SACK 输出并加 SACK option 计数；SACK 已发送但吞吐不变（`oos` 8378） | 70.87 s | 1.34 MB/s | `open_MBps=2.07`；SACK 非瓶颈 |
| 实验 103 观测（`upload103.log` + PC monitor） | iPhone `a6:58...` 上传 78.06 s、1.22 MB/s、`open_MBps=1.94`、`oos=8101`、`rx_retry=3612`、`crc_self=849`；monitor 见 33k iPhone 数据帧 / 61k 板端 ACK + ch149 邻居 BA 100–200/s 与 2-slot AWDL peer；UI“等待中”但板端完成 | 78.06 s | 1.22 MB/s | 同信道干扰与重传/CRC 待解 |
| 实验 104（CRC `f78e6fa4`） | 1SS MCS map 生效（`rate=0x33/0x32`）；重传/CRC 明显下降但吞吐反降，`seq_gap/seq_ooo` 与 `oos` 仍高；上传后板端 USB0 gadget 断言崩溃待冷启动 | 85.51 s | 1.11 MB/s | `open_MBps=1.78`（低于 2SS 1.94）；证明 2SS MCS7/6 重传/CRC 非主因，已恢复 2SS MCS0–9 |
| 实验 105（CRC `b9851472`） | 2SS MCS0–9 + `--no-amsdu` + 主机 5 ms 重排；重排隐藏重传但仍有 471 个永久缺口（0.76%），`tcpdiag oos=7074`；`open_MBps=2.03` | 74.52 s | 1.27 MB/s（rxbytes） | 定位到 RCR 接受 CRC 错帧可能导致坏帧被 ACK 后丢弃 |
| 实验 106（CRC `6ba12cd9`） | 关闭正常 RCR 坏帧接收（`usb crc=0`），其余同 105；`rxreorder timeouts=425`（105 为 471）、`oos=6682` 仍高，79.71 s、`open_MBps=1.86` | 79.71 s | 1.19 MB/s（rxbytes） | 否定 CRC 坏帧主因假设；上传后仍偶发 USB hcd_ops_unlink_urb PANIC |
| 实验 107（CRC `17b19a51`） | 关闭 `--tx-report 4` + 重排 `missing/maxgap/per-TID/session` 诊断，其余同 106；63.77 s、`open_MBps=2.31`、`oos=6815`、`timeouts=420 missing=911 maxgap=17`、单一 peer MAC | 63.77 s | 1.49 MB/s（rxbytes） | TX report 开销约损失 15–20% 开窗效率；缺口为成串分布（平均 2.17，最大 17） |
| 实验 108（CRC `7faac7a2`） | 仅加解析中止统计与缺口直方图，数据路径同 107；67.14 s、`open_MBps=2.39`、`[perf] rxparse bad=0 zero=0`、`timeouts=414 missing=887 maxgap=14`、`gaphist=181,122,65,19,22,5,0` | 67.14 s | 1.41 MB/s（rxbytes） | 排除 USB 聚合解析丢弃；确认为成串永久缺口 |
| 实验 109（CRC `4f2ef6df`） | `--no-rxba` 单 MPDU 路径；56.40 s、`open_MBps=2.82`、`rxphy` 单 MPDU/PPDU；`rx_retry=4318`、`tcpdiag oos=11117`、`seq_gap=12886 seq_ooo=8312` | 56.40 s | 1.69 MB/s（rxbytes） | 目前大文件最快；但 OOS 反升，说明帧序异常非 A-MPDU 独有 |
| 实验 110（CRC `21319b57`） | 单帧 + 隐式 5 ms 重排 + 邻居 IBSS 过滤 + `[seqdiag]`；79.68 s、`open_MBps=1.88`、`rx_retry=17826 (29%)`、`tcpdiag oos=5587`、`timeouts=223 missing=456 maxgap=12` | 79.68 s | 1.19 MB/s（rxbytes） | 隐式重排 OOS 11117→5587；确认真实永久缺口约 0.74%；seq_gap 误报来自跳过 Retry 帧 |
| 实验 111（CRC `fbfecac0`，待刷入） | 去掉 `--ack-now` 改用 lwIP 延迟 ACK 以减少板端 ACK 竞争；桥接 seq 统计对 Retry=1 帧也更新；其余同 110 | 待测 | — | 已 build/pack，待恢复串口刷入；验证降低 ACK 发射是否改善重传率/吞吐 |

相对基线累计约 98×；相对实验 3 约 3.8×，距离 10 MB/s 目标仍差约 **6.8×**。实验 82/83/85–90 均有 `HTTP 200`、对端 TLS `close_notify` 与 SD 正式文件确认（82/83/85–89 有手机完成反馈，90 的手机完成反馈待确认）；文件字节级校验尚未做。实验 74–90 详见本节上文与 DEBUG 调试索引。

#### 拆解实验 2 的 5.15 秒

| 观测值 | 含义 | 不能据此推断 |
|---|---|---|
| `body_read_ms=3530`，其中 `socket_ms=3290` | 约 93% 的正文读取时间在底层 `recv` 内，最长单次上层读取 430 ms | 不是 3.29 s 纯无线等待；还包括调度、lwIP 供数及拷贝 |
| 差值约 240 ms | TLS 读取中 `recv` 以外的墙钟时间，约 8 MB/s 等效量级 | 不等于 AES 的纯 CPU 用时，不能直接作为 TLS 上限 |
| `feed_ms=1610` | HTTP 分块、解压、CPIO、入队、背压、完成文件等，共约 31% | 不是 1.61 s 纯解压 |
| 主图 30 次 `fwrite` 累计 3891.6 ms，最长 190.3 ms | 平均约 130 ms/调用；该段等效约 0.49 MB/s。实验 1 为 314 次、4.00 s | 应用调用不等于物理写请求；异步线程与读取重叠，不能把 3.89 s 再加到 5.15 s 上 |
| 主图排空 470 ms、关闭/改名 461 ms，元数据关闭/改名 260 ms | 文件尾部约 1.19 s，与正文处理计时有包含关系；小文件尤其敏感 | `drain` 是等已经在执行的写入，不能再算一次写耗时 |
| `rxdrop=0`、`txfail=0`、桥接 `drops=0` | 未观察到这些本地计数器报错 | 不排除空口重传、BA 空洞、pbuf 耗尽、TCP 零窗口或错过对端时隙 |

`read=1918606` 是服务端读取量，`announced=1922171` 是归档声明总量，`ok=2` 是两个条目，均不能代替主文件有效字节数。`max_queue_us=113431471` 出现在首次发现对端附近，队列此前已有 5 帧；不能把这个跨空闲期的最大值当成传输中 TCP ACK 的时延。当前 `srv_now_us()` 依赖系统单调时钟，100 Hz 下有量化误差，短阶段宜用 `ktime_get()` 或周期计数器复核。

#### 实验 4–69 定位结论（2026-12-19）

- **存储不再是主耗时**：FAT 原生 `MS_SYNCHRONOUS` 导致逐元数据同步，已移除并在 `fclose`/目录项改名显式 `fsync_dev`；128 KiB×8 异步 SD 后，实验 69 `fwrite_us=279 ms`（15 次）、`close_rename_us=38 ms`。
- **TCP 窗口已扩大**：`TCP_RCV_SCALE=4`，接收窗口约 1.02 MB；实验 69 `tcpwnd avg=1014899`，`ws=4` 协商成功，窗口不再是 46 KB 时代的主要上限。
- **RX ADDBA 是实验 68 的倒退根因**：`RtlJaguar3Device` 没有 `AcceptBlockAck()`/硬件 RX Block Ack，接受 ADDBA 后出现 10 次 reorder 缺口超时、502 个 TCP 乱序段和周期停顿；实验 69 拒绝 ADDBA（status=37）后重排事件归零、`oos=16`，同图耗时 4.82→1.72 s。
- **CPU 路径非瓶颈**：实验 69 `poll_us≈126 ms`、`bridge_us≈96 ms`、`tap_us≈132 ms`（总 1.73 s 内）；`body_read_ms=1630` 中 `socket_ms=1320`，`feed_ms=80`。
- **USB 与并发不是主瓶颈**：实验 71 把同步 bulk-IN worker 从 4 提到 8 后，USB 完成次数 416→483，但 eth 帧数 1401→1359、耗时 1.55→1.66 s、`open_MBps` 2.09→1.93，说明继续加 worker 无收益；瓶颈在空口/ACK/重传或 TCP 供数。实验 69 仅 49% 开窗时 `total_MBps=1.35`、`open_MBps=2.75`，按开窗效率反而优于实验 70/71。
- **延迟 ACK 更慢，立即 ACK 保留**：实验 72 去掉 `--ack-now` 后 `/Upload` 2.13 s（0.90 MB/s），比实验 70 的 1.55 s 慢；`tx=1088` 仅比 `rxdata=1405` 低约 23%，因为 `tcpdiag oos=721` 每个乱序段仍触发 `tcp_send_empty_ack`，且延迟 ACK 需要等待第二段/超时。新增诊断显示 `crc=0 icv=0`、`seq_gap=39`、`seq_ooo=1108`、`tsfback=7`，即未见空口 CRC/ICV 丢帧，但 802.11 序号与 TCP 均高度乱序，需要实验 73 用 1 个 USB RX worker 验证并发解析/提交顺序的影响。
- **实验 73 单 worker**：1 USB RX worker 去除 TSF 逆序（`tsfback=0`）并把 TCP `oos` 降至 360，耗时 1.52 s（1.26 MB/s），说明多 worker 会造成部分乱序，但单帧空口仍限制开窗内净值 2.24 MB/s。
- **CPU/USB 路径需为 10 MB/s 优化**：实验 73 中 USB bulk-IN 平均 1.54 MB/s（2.34 MB / 1.52 s，`timeouts=0`、`errs=0`）；主循环 `poll_us=138 ms`、`bridge_us=111 ms`（约 100 µs/帧 RX 含回调），ACK TX `tap_us=194 ms`（1520 帧，约 127 µs/帧同步 USB OUT）。按 10 MB/s、约 6900 段/s 估算，单是当前同步 ACK TX 就会占用约 88% CPU，RX poll/bridge 还需约 0.7 s/s，尚未验证可支撑 10 MB/s。需做 USB RX/OUT 隔离基准，并优化 ACK 合并/批量 TX、减少每帧拷贝/锁及 lwIP 跨线程提交。
- **RX BA 是下一阶段关键杠杆**：非聚合单帧路径下，手机为每个 MPDU 单独竞争空口，开窗内净值约 2.2 MB/s；参考 nekodrop 非聚合 PC→iPhone 约 0.28 MB/s、RX BA 后 15–41 MB/s。vendor/HALMAC 中 `REG_BACAMCMD/CONTENT`（0x0654/0x0658/0x065c）用于为接收 A-MPDU 生成 BlockAck，devourer Jaguar3 当前未实现 `AcceptBlockAck()`/BA CAM 配置，实验 68 直接回复 ADDBA status=0 反而停顿。后续需定位硬件/固件 BA CAM 编程并在清除主机重排问题后重试。
- **A-MSDU + 立即 ACK + 主线程批量 TX 是当前最佳**：实验 82 接受 ADDBA + A-MSDU、1 worker、绕过主机重排、主循环最多 3 帧批量 TX，同图 1.30 s ≈ 1.48 MB/s（9/16、`open_MBps=2.52`、`amsdu=589`、`tx_batches=560`、`tx_us=131 ms`）；主机时间约 0.3–0.4 s，仍非唯一瓶颈。实验 84 重开 50 ms 主机重排即退化到 3.82 s；实验 77 固定 4 ms ACK pacing 退化到 0.40 MB/s；单核上的 TX worker 线程/busy-spin 会饿死系统或触发断言，必须保持主线程批量 TX。
- **延迟 ACK / lwIP 直收均未再提速**：实验 85 延迟 ACK 把 `tx` 降到 815 但仍 1.81 s ≈ 1.06 MB/s，`ackgen_avg_us=3381`；实验 86 开启 `LWIP_TCPIP_CORE_LOCKING_INPUT=1` 把 `poll_us/bridge_us` 降到约 77/59 ms，上传 1.72 s ≈ 1.12 MB/s；实验 87 直收 + 立即 ACK 2.07 s ≈ 0.93 MB/s（首 500 ms 为 5 slot）。均已回退。
- **占空比由 iPhone 决定，D1s 无法强制提高**：实验 88 `[diag] seqchg` 显示上传时 iPhone 的 TLV4/TLV24 元数据稳定（`flags=0x1800`、`presence=4`、`period=16`、`metric=518`、`depth=0`），只有 TLV18 在 15/9/5/3 槽间切换；镜像 TLV18 无收益（全程 5/16、0.60 MB/s）。实验 89 用 `--force-master` 声明 D1s 为 root，iPhone 确实回显 `root=02:00:00:00:00:01 depth=1 metric=65535`，但上传中仍只广播 9/16，且 `open_MBps=1.11`、总速 0.59 MB/s。iPhone 未连接 AP、接电源且非低电量时也会如此；因此后续只能提高窗内每时隙效率，不能依赖强制调度。
- **实验 90 同配置复测确认低占空比是主因**：当前板卡 `--diag --ack-now --no-rxreorder --rx-workers 1`、`master=follow`，本次上传 iPhone 全程 TLV18 固定 5 槽（`slots_min=slots_max=5`、`open_pct=36%`、`sched_pct=32%`），`/Upload` 3.29 s ≈ 0.58 MB/s（`open_MBps=1.81`、`rxdata=858`、`amsdu=577`、`paggr=966`、`maxrun=17`、`tx_batches=606`）；`RXPKT_OVF=0`、USB `rx_ok=700`/`timeouts=0`/`errs=0`/`crc=498`（`crc_data=70`）、`tcpdiag oos=490 dup=86`、`rx_retry=157`、`fwrite_us=265 ms`（15 次）、`close_rename_us=36 ms`，HTTP 200、对端 `close_notify` 与 SD 正式文件均正常。整段速度较实验 82 的 9/16 下降约 2.5 倍，与占空比 5/16 vs 9/16 一致；后续需在窗口内每时隙效率上做 A/B，并争取在 9/15 时隙轮次复测。
- **实验 91 与 10 MB/s 差距定位**：新诊断显示 iPhone 信号极好（RSSI 原始均值 76，约 -34 dBm；SNR 原始均值 55），发送速率可达 VHT2SS MCS9；但 `data_ppdu_mpdu=190,122,53,23,11,9,5,3`（416 个数据 PPDU，平均仅 2.05 MPDU/PPDU），说明瓶颈是 iPhone TCP 送入空口队列的数据太少，而非 PHY 速率。`txrep` 采样 350 帧中 18 帧重试 7 次后丢弃（约 5% TCP ACK 丢失），且 500 ms 采样段完全无数据、`ackgen_avg_us=5476`、`small_max_us=286 ms`；3 ms 重排出现 `timeouts=23 dup=24`（超时后迟到的重试帧被当成重复丢弃）并带来额外停顿。结合 `tcpdiag` 的 `oos=314`/4.19 s，判断是窗口末尾在 RX 活跃延展期继续发包导致 ACK 丢失并触发 TCP RTO/降窗。实验 92 因此恢复实验 90 的接收参数，只把桥接 TCP ACK 发送严格限制在 `sched_open` 预测的开窗内，并保留 TX report 诊断。
- **实验 92（严格开窗发 ACK）**：镜像 CRC `ff202b6c`，`out/perf/upload92.log`；全程 5/16，`/Upload elapsed_ms=3170`（0.61 MB/s）、`open_ms=1124 (35%)`、`open_MBps=1.91`，较实验 90 的 1.81 略升，`tcpdiag oos=200`（90 为 490）、`txrep` 333 采样中 12 丢弃（90 为 18/350）、`rxphy` 平均 2.0 MPDU/PPDU、`ackgen_avg_us=2121`、无 500 ms 空段；但 TCP ACK 仍 3.6% 丢失，iPhone 窗口内吞吐仍受反复重传乱序/丢失限制。下一轮实验 93 修正主机重排对迟到重试帧的误丢弃（记录 `late`），并把同流“前进中的累计纯 ACK”在队列内合并以降低半双工 ACK 发射量/碰撞。
- **实验 93（重排迟到帧修复 + ACK 合并）**：镜像 CRC `7a4f36f6`，`out/perf/upload93.log`；本次 iPhone 9/16 时隙，`elapsed_ms=1800`（1.07 MB/s），`open_ms=1144 (63%)`、`open_MBps=1.82`（低于实验 82 同 9/16 的 2.52）。ACK 合并把 `tx` 降到 680、`coal=663`、`tx_us=80 ms`，`txrep` 212 采样仅 4 丢弃（1.9%），但吞吐反而下降，说明当前小 cwnd 下 ACK 时钟被减半有害；5 ms 重排 `recv=863 timeoutss=12 late=0 dup=4`，`tcpdiag oos=532`、`rx_retry=65`、`usb crc_data=11`。`late=0` 表明缺口都是真正未到达主机的空口帧（数量与 CRC 数据错帧接近），重排无法隐藏；下一轮实验 94 恢复 `--no-rxreorder` 与原始 ACK 合并阈值，保留严格开窗 TX，并把 MIF 的 VHT MCS map 限制为 MCS0–7，避免 80 MHz 2SS MCS9 在边缘 SNR 下的 CRC 丢帧，观察是否可让 iPhone TCP cwnd 脱离反复降窗。
- **实验 94（VHT MCS 上限 MCS7）**：镜像 CRC `4afcf78b`，`out/perf/upload94.log`；本次 9/16 时隙，`elapsed_ms=2170`（0.89 MB/s）、`open_ms=1290 (59%)`、`open_MBps=1.62`。MIF 限制生效（`rate=0x3d/0x3a`，MCS7/MCS4；RSSI -38 dBm、SNR 原始均值 66），但 `rx_retry=152/829=18%`、`tcpdiag oos=464`、`crc_data=13`、`txrep drop=4/328`，且 s1 的 500 ms 仅 43 个 eth 帧（65 KB），出现一次接近 TCP RTO 的停顿，因此 `open_MBps` 反而下降；MCS 限制本身无收益，已恢复原 VHT map。下一步实验 95 在每个新开窗且无新 ACK 待发时重放最近一次纯 TCP ACK（最多 2–3 次），覆盖窗口边界丢 ACK 导致的 RTO 空窗；同时把 TX report 丢弃按“桥接 ACK 批/单帧”分类并打印 drop 最终速率，确认丢帧来源。
- **实验 95（TX 丢弃来源确认与边界 ACK 重放）**：镜像 CRC `dde14e91`，`out/perf/upload95.log`；9/16 时隙，`elapsed_ms=1790`（1.07 MB/s）、`open_ms=1081 (60%)`、`open_MBps=1.92`，三段 500 ms 均有数据、无 500 ms RTO 空窗。TX report 新增按来源分类后确认：`reports=369 ok=361 drop=8 ok_br=353 drop_br=8 ok_sg=8 drop_sg=0 drop_rate=0x2f:8`，即所有采样丢弃都是桥接 TCP ACK 帧，从首传 MCS9 退到最终 MCS3 后仍耗尽 7 次重试（约 2.2% 采样丢帧）；`usb crc=177 crc_data=48 crc_self=15` 首次明显观察到发往本机的 CRC 错帧，`rx_retry=76`、`tcpdiag oos=475`，仍只有 `rxphy` 428 个数据 PPDU 平均 1.92 MPDU/PPDU。结论：下一轮一方面把 TX 窗口结束保护从 4 ms 加宽到 8 ms 减少末尾 ACK 丢弃，另一方面关闭 RCR 接收 CRC 错帧（`keep_corrupted=false`）并配合 10 ms 主机重排，验证“硬件接受/ACK 了 CRC 错帧导致发送端不重传、形成永久空口缺口”的假设。
- **实验 96（关闭 RCR CRC 接收 + 10 ms 重排）**：镜像 CRC `5f9fa075`，`out/perf/upload96.log`；本次 5/16，`elapsed_ms=3670`（0.52 MB/s）、`open_ms=1333 (36%)`、`open_MBps=1.64`。`usb crc=0 crc_data=0` 证明 RCR `keep_corrupted=false` 生效，但 `rxreorder recv=987 delivered=984 timeouts=17 late=0 maxdepth=33` 仍存在永久缺口，`tcpdiag oos=449`、`rx_retry=119/856`、`txrep drop_br=8/339`、`rxphy` 375 数据 PPDU 平均 2.2 MPDU/PPDU；归一化窗内效率退化，已回退 TX guard/RCR/reorder 三项。
- **CPU↔RTL8822CU MAC direct loopback 隔离基准（2026-12-20）**：为确认 D1s CPU/USB 到 RTL8822 MAC 数据通路上限，`--loopback-bench N` 用 Jaguar3 `CR=0x0B0106FF`/`RCR=0x030C` 将 TX 直接在 MAC 内回环到 RX（不经空口；该模式单独设置 `rx_keep_corrupted=true`）；镜像 CRC `a23e2164`，日志 `out/perf/loopback.log`，ch6/20 MHz/6M、每个组合 2 s。结果：`2304B batch16` TX **8.053 MB/s**（6992 帧/16,109,568 B），RX 匹配同帧数同字节数、约 8.06 MB/s，`failed_calls=0 tx_fail=0 inflight=0 usb_timeouts=0 usb_errs=0 dropped=0 crc_data=0`；`2304B batch3` TX 7.911 MB/s，`2304B batch1` 6.121 MB/s，`1500B batch3` 7.187 MB/s，`256B batch3` 2.445 MB/s，RX 均与 TX 完全一致且无错误。MAC 环回双向合计约 **16.1 MB/s**，比当前实机窗口内约 2 MB/s 高约 4–5 倍，说明 CPU+USB+MAC 通路不是当前瓶颈；但单向 payload 约 8.05 MB/s 未覆盖 10 MB/s 目标，且环回同时承担 TX 构包/发送与 RX 解析/入队，真实 10 MB/s 接收（上行 ACK 很小）需再测 RX-only/USB 隔离上限并优化主机路径。
- **实验 97/98（大文件存储修复与连续传输，2026-12-20）**：`out/perf/upload98.log`，镜像 CRC `9ad899f3`；内核 `sdmmc_drv.c` 将最后一个 `UDISK` 上限从 20 MiB 提高到 512 MiB（仅此内核改动），设备上一次性重格 `E:` FAT16 后恢复干净镜像（`df /mnt/E` 511.6 MB）。iPhone 发送 87,820,487 B 大文件：`/Upload -> HTTP/1.1 200 read=87817209 elapsed_ms=66340 write_rc=0`，`[storage] bytes=87820487 calls=671 fwrite_us=11685272 max_us=157266 close_rename_us=27474 fat_writes=808 fat_sectors=171619 commit=1 rc=0`，元数据 1208 B 成功，无 HTTP 400。全程平均 1.32 MB/s，`open_ms=41046 (61%) open_MBps=2.36`；前 32 s 采样显示 5/16 时隙约 0.77 MB/s（开窗 2.05 MB/s）、9/16 约 1.41 MB/s（开窗 2.39 MB/s）、15/16 约 2.26 MB/s（开窗 2.45 MB/s），峰值 500 ms 样本 s18（15/16）空口 `rx=1,309,500 B` = 2.62 MB/s、以太网 `eth=1,277,816 B` = 2.56 MB/s。全程 `brx eth=62673 bytes=94782218 amsdu=24040 subs=48080 retry=3428 seq_gap=4325 seqqoo=1256`、`tcpdiag rx_segs=48627 dup=1284 oos=12577 drop=1284`、`usb rx_ok=31393 rx_bytes=112211027 crc=10237 crc_data=783 crc_self=320`、`rxphy data_ppdu_mpdu=11463,7841,2149,614,198,105,54,54`（平均约 1.71 数据 MPDU/PPDU）、`rxagg paggr=38701 maxrun=13`、`tx=62542 tx_batches=25553`、`txrep reports=12446 ok=12191 drop=255 ok_br=12045 drop_br=255 ok35=12030 drop35=0 drop_rate=0x2f:255`；主机统计 `poll_us=5.35 s bridge_us=3.86 s tap_us=6.64 s`。结论：存储已不再是限制，15/16 阶段仍只有约 2.5 MB/s；且代码审查发现 `rtl8822cu_devourer.cpp` 设了 `dcfg.tx.ep=0x05` 与 `dcfg.debug.tx_qsel=0x12`，把所有 TX（含数据 TCP ACK）强塞到 MGNT/HIGH 队列，`SetAmpduMode` 的 A-MPDU 无法在数据队列形成，同时 TX 统计 `tx_us` 存在下溢显示 bug。实验 99（CRC `258f2be9`）移除这两个覆盖以走 3-bulk-OUT 的 LOW/NORMAL/HIGH 路由并真正启用数据队列 TX A-MPDU，同时加 `--no-amsdu`；首次刷入后板子空闲线程/USB gadget 异常崩溃（`usbc_write_packet` load page fault + `rt_mutex_take` ISR 断言），串口无响应，待冷启动/FEL 恢复后复核。
- **实验 98/99 结论与实验 100**：实验 98 大文件基线 66.34 s、全程 1.32 MB/s、`open_MBps=2.36`；实验 99 在 3 bulk-OUT 队列路由下加 `--no-amsdu`，三次大文件均成功但耗时 71.40/76.45/74.03 s、`open_MBps=2.26/1.93/2.08`，平均数据 MPDU/PPDU 约 5.1 而未提速，确认不应继续在 A-MSDU 开关间试错。已恢复 A-MSDU 与 2SS MCS0–9，保留 TX 队列路由；实验 100 (`913f46a0`) 仅在 lwIP 开启 `LWIP_TCP_SACK_OUT=1`（利用现有 `TCP_QUEUE_OOSEQ=1` 与约 1.02 MB 接收窗口，减少 iPhone 因 OOO/丢包持续降 cwnd 的影响），并在桥接层解析统计 SACK_PERM/SACK option，下一轮测量 `tcpdiag oos`、`rx_retry`、`crc_data` 与窗口内吞吐是否同步改善。
- **实验 100（SACK）与 RTL8852CU 原始空口对发**：实验 100（CRC `913f46a0`，`out/perf/upload100.log`）`sack_perm=1`、`sack_acks=10316`、`sack_blocks=11700`，`tcpdiag oos` 从 12577 降至 8378，但 87.8 MB 上传仍 70.87 s / `open_MBps=2.07`，确认 SACK 非主瓶颈。PC 上同 AWDL MAC 的 `airdropd` 已停止；Linux 6.8 无 RTL8852CU USB 内核驱动（只有 PCIe `rtw89_8852c` 和 `rtw88_8822cu`）。用 PC RTL8852CU 用户态驱动做原始单播单 MPDU 对发（ch149/80MHz、VHT2SS MCS7、固定目的 MAC）：1400/2304/3500/6000 B 帧板端接收 4.05/6.39/9.24/12.07 MB/s，交付率 93.8/94.8/93.8/77.6%；板端 5 s 满段 `poll_us` 约 0.2 s（≈4%），说明 RTL8822CU 空口/接收路径可达约 9–12 MB/s（满窗），iPhone 上传时仅约 2.1 MB/s 窗内速率，剩余瓶颈在 iPhone/AWDL 发送节奏（cwnd/ACK/BA、占空比、聚合形成）及板端 ACK 时序。

### 1.2 RTL8852CU 迁移、发现与 ACK/BA 恢复（实验 112–171）

- 硬件从 RTL8822CU（Jaguar3 8822C，`0bda:c82c`）切换为 RTL8852CU（Kestrel C8852C，`0bda:c85a`）。已新建独立驱动 `drivers/rtl8852cu/`（Kestrel C++ + halbb/halrf vendor C + Melis transport/BT/awdl 适配），通过 SDK Makefile `RTL_WIFI_DRIVER=8852cu|8822cu` 编译选择，默认 8852cu；旧驱动文件未改。
- 构建与打包：`out/build-rtl8852cu-4.log`，`melis30.elf` text 3,559,584 / data 2,201,448 / bss 432,848；`out/pack-rtl8852cu-card.log`，`melis_pkg_nor.fex` 1,359,872 B CRC `55bccab9`。注意默认 `pack -a nor` 会因 8M NOR `bootA` 1 MiB 小于新包而失败；串口 OTA 包用 `pack -a sdcard` 生成，写入 SD LBA 32800/73728/79872。
- 串口 OTA 与启动日志 `out/perf/flash112.log`：`0bda:c85a` iface2，Wi-Fi 端点 bulk-IN `0x84` + bulk-OUT `0x05/06/07/09`，chip_id `0x52`，`die-id 0x52 (8852C), cut 1`，`u2_nic` 414160 B 固件下载成功，BB/RF 与 DACK/RX-DCK/IQK 校准完成，TX 队列 ep 0x05/0x09，RX loop 启动，`Kestrel station identity armed (hardware ACK + RX BlockAck)`；已观察到 AWDL peer（ch149）与开窗（`openms=3708/schedms=3341`）。当前驱动仍沿用实验 111 启动参数（`--diag --no-amsdu --rx-workers 1 --tx-ampdu --rx-reorder-timeout-ms 5 --no-rxba`，延迟 ACK），首轮 87.8 MB 上传基线写入 `out/perf/upload112.log`。
- 驱动侧关键差异已移植：Kestrel 数据速率默认 VHT 2SS MCS7/80/SGI（NekoDrop USB 配方）；`get_tsf` 优先 RX 描述符 1 MHz TSF 域；`MelisTransport::tx_async` 仍是同步 bulk-OUT（后续优化点）；BT 尚缺 `rtl8852cu_fw(_v2).bin`（板端仅 `rtl8822cu_fw.bin`，ROM 早期 HCI reset 返回 `rc=-5`），Wi-Fi/AWDL 不受影响。后续先以本基线定位 Kestrel 真机瓶颈，再评估 Kestrel 硬件 `AcceptBlockAck`/A-MSDU、RX worker 与异步 TX。
- 实验 113（`out/perf/flash113c.log`，CRC `5c848156`）：首版运行时 Kestrel mgmt bulk-OUT ep `0x05` 约 1551 帧后全部超时（`out/perf/bringup112-txstall.log`），单核主循环被 1s 同步超时拖死。已加首帧/失败 `clear_halt` + 一次重试、`tx_async` 超时 ≤250ms、失败日志限流；BT 改为 ROM 阶段直接下载 `rtl8852cu_fw_v2.bin`+`rtl8852cu_config.bin`，并把两文件放入 SDK `data/UDISK`（串口 OTA 不更新 ROOTFS，板端 `/mnt/D` 暂未生效，需下次完整 FEL 写卡）。`out/perf/upload113.log` 采集已启动，待 87.8 MB 首轮性能基线。
- 实验 114（CRC `8f9f1a51`，`out/perf/flash114c.log`）：参照 `rtl-wireless-disk` 把 `rtl8852cu_fw_v2.bin`（112,953 B）+ `rtl8852cu_config.bin`（6 B）内嵌到驱动并自动回退，BT 首 fragment 在 ROM 下载后事件端点返回 `rc=-5`，已补 BT 端点 `clear_halt`（待刷入验证）；串口升级脚本增加日志行过滤/帧前静默避让解决 A/N 误判；devourer 启动完成后日志降为 Warn 去除 `tx.report` 刷屏。

#### 1.2.1 RTL8852CU 首次打通与真机上传基线（实验 115–123，2026-12-20）

- 修复 8852CU BT（USB 复合 reset、超时 `-116`、内嵌 `RTL8852CU_fw_v2.bin`+config）并补齐 8852C 共存晚初始化（`HalKestrel::coex_mac_init_late`：RF LUT trx mask、WLSEL、`R_AX_SCOREBOARD` WLAN-active、`R_AX_BT_PLT=0x111`，以及 `kestrel_halbb_ctrl_btg()` 按 2.4G/5G 路由）后，iPhone AirDrop 面板成功看到 `RTL8852CU-Drop`（`out/perf/flash123.log`）。同时用 HCI Set Event Mask/LE Meta + 临时 BLE scan 确认板端 BT RF 能收到附近 Apple/通用 BLE 广播（`adv_report`），排除了 BT RF 静默。
- 首次真机 87,820,487 B 上传（`out/perf/upload123.log`、`out/perf/after123.log`）：`/Discover` 200、`/Ask` 200、`/Upload` 在 52.1 s 已收到 83,892,582 B，随后 `peers=1 ok=2 fail=0 announced=87821695B`；板端文件验证 `IMG_4274.MOV=87,820,487 B` + AppleDouble `1,208 B`。估测全程约 54 s、主文件净吞吐约 1.6 MB/s（抓包在完成瞬间有空档，缺完整 `[perf] summary`）。本次 `rxdata=61887`、`rxbytes=95789659`、`tx=32294`、`txfail=0`、`rxagg paggr=0 maxrun=4 amsdu=0`，仍为 `--no-rxba` 单帧 + `--no-amsdu` + 5 ms 隐式重排 + 同步 TX 的基线，且临时开启 BLE 扫描/日志。

#### 1.2.2 RTL8852CU 硬件 BA 与发现回归（实验 124–132）

- 124（`937f9bc9`）：关闭诊断扫描、启用硬件 RX BA，`resp_amsdu=0 hw_ba=1`。`out/perf/upload124.log`：HTTP 200、`write_rc=0`、peer close_notify，87,820,487 B / 48.08 s = **1.83 MB/s**。无线接收 95,115,902 B，全程 1.97 MB/s、开窗 32.303 s（67%）内 2.94 MB/s。`rx_retry=451`、`oos=2291`、重排超时 26 次、跳过 333 个序号、迟到 194 帧。`tx_us` 下溢，不能用于归因。
- 125–127、129–132 未复现发现，128 为标准 BLE 广播对照；没有 A-MSDU 上传样本，不能评价其吞吐。130、132 在未见 ADDBA 时已出现发现失败，随后管理帧累计约 1,550 帧时 bulk-OUT 超时。比较 `out/perf/upload{124,125,130,132}.log` 时需分开统计首次超时前后。`mif_tx` 只统计 USB 提交成功，无法确认空口发射。

- 133/134：两次均观察到 `rfmod=2 txsc=a4` 和 mDNS 公告提交成功，未进入上传。133 后段 `ofdm_on` 固定 1329 且 USB 仍接受提交；134 更改 MIF 剩余 AW 长度和 AP 对齐字段后仍未恢复发现。区分初期发现失败与后期停发，详见 [DEBUG.md](../DEBUG.md) 故障表与调试索引。

#### 1.2.3 RTL8852CU ACK/BA 回归定位与实验 158 恢复基线（实验 135–158，2026-12-21）

- 实验 139–148 期间为修 8852C quirks 先后加入：host 写 ADDR_CAM（后来补写 BSSID_CAM）、清全部 response-abort gates、P-MAC TX path 选择、5 GHz EDCCA park、bring-up 早期 `start_wp_drain()`（`intf_init` 之后立即启动 bulk-IN）以及 `StartRxLoop` 的连续 RX sink 接管。结果真机出现 ADDBA 反复重发、收到的数据帧几乎全部 `retry=1`、TLS 反复失败、上传约 20–40 KB/s（`out/perf/live148.log`、`live152.log`）；临时 `--rx-workers 1` 只进一步恶化。
- 实验 153–158 用对照回退定位：exp153 补 BSSID_CAM、exp154 改回 H2C addr_cam、exp155 恢复 host ADDR+BSSID CAM、exp156 撤回 5 GHz EDCCA park、exp157 撤回 P-MAC 强制、exp158 把 `RtlKestrelDevice.cpp` 的早期 drain/连续 sink 接管整体退回 6 节点基线（`initWrite` 末尾才启动 WP-release drain，`StartRxLoop` 先 `stop_wp_drain()` 再启动标准 `bulk_read_async_loop(32768, 8, handler)`）。最终证明 **exp141 之后的早期 bulk-IN drain + 连续 RX sink 接管是破坏硬件 ACK/BA 的回归来源**；P-MAC 与 5 GHz EDCCA park 不是必要修复，已撤回。当前保留 host 写 ADDR_CAM+BSSID_CAM（ADDR 条目含 vendor bit14）和仅 6 GHz 的 EDCCA park。
- **实验 158 真机结果**（`out/perf/live158.log`，`capture_upload.py` 返回 0）：`/Discover 200`、`/Ask 200`、`POST /Upload`、`/Upload -> HTTP/1.1 200 read=87817200 elapsed_ms=50000 write_rc=0`；`[storage] bytes=87820487 commit=1 rc=0`，AppleDouble `1208 B commit=1 rc=0`。全程 50.00 s，净吞吐 **1.92 MB/s**；开窗 33.370 s（66%），开窗内 `open_MBps=2.87`；无线接收 96,032,782 B（31,650 data frames，`rx_retry=1256`，`rxagg paggr=0 maxrun=32 amsdu=30316`，平均约 2.2 data MPDU/PPDU）；板端 TX 32,051 帧（`tx_batches=14466`，几乎与 RX 帧 1:1，主要是 TCP ACK/桥接帧）；主机 `poll_us=5.07 s`、`bridge_us=3.89 s`、`tap_us=5.42 s`（单核约 29% 时间）；`[perf]` 采样显示 ad-hoc 调度常为 9/16 或 15/16 时隙。
- 备注：exp158 启动日志仍可见 8852C `halt=0x30000024/derr=0x4000/haxi=2`（晚启动 drain 前的 L1 pre-error/断言状态），但本次 50 s 持续上传 TX 未出现 bulk-OUT 超时且 `txstats failed=0`；后续需继续观察长时间稳定性。下一步按 nekodrop（同芯片 Windows USB 26 MB/s）对照：TX A-MPDU/延迟 ACK 合并减少 32k 板端小帧占空、提高 15/16 开窗利用、以及把 8 个同步 `usb_bulk_msg` 线程改为真正异步 URB ring（同时修复 Melis HCD `hcd_ops_unlink_urb` 超时取消路径）。

#### 1.2.4 RTL8852CU ACK/BA 恢复后的吞吐实验（实验 159–169b，2026-12-21）

- **实验 159（CRC 见 `out/perf/flash159.log`，`out/perf/live159.log`）**：增加 32 槽异步 bulk-OUT URB ring，`txstats failed=0`；87,820,487 B 完整上传，49.70 s，净吞吐 **1.93 MB/s**，`open_pct=63%`、`open_MBps=3.06`。主机 TX 不再每帧阻塞（`tap_us` 2.15 s），但 `tx=32,422`（约 1:1 TCP ACK）、`rxagg ppdus=20,453 maxrun=25`，吞吐不变。
- **实验 160（`out/perf/live160.log`）**：将 `--rx-reorder-timeout-ms` 改为 30 ms 严重退化（107.7 s、HTTP 400、85 MB、`rate=0x14/0x13 bw=0`、`rx_retry=4530`、`rxreorder missing=2232`）；已回退到 5 ms。
- **实验 161（`out/perf/live161.log`）**：在 `awdl_bridge` 加入 IPv6/TCP 连续段合并（`awdl_tcp_join.c`，最多 16 段/32 KiB，重算校验和，每轮 poll 刷新）并把纯 ACK 队列合并阈值降到 1。87,820,487 B 上传 HTTP 200/落盘，49.55 s，净吞吐仍 **1.92 MB/s**（`open_pct=64%`、`open_MBps=3.00`）；但 `tx` 32,412→3,526、`tcpdiag rx_segs` 58,722→6,550、`bridge_us` 4.06→1.53 s、`poll_us` 5.21→2.40 s、`tap_us` 2.15→0.38 s，A-MPDU 聚合 `ppdus` 20,453→7,725、`maxrun=42`（`join_segs=68,861`/`join_pkts=6,865`，平均约 10 段/合并段）。主机 CPU 和 ACK 帧数已大幅下降，但 iPhone 端到端供数仍约 1.9 MB/s，且 `ackgen_avg_us=9,105`/`wait_avg_us=3,986`/`ack2rx_avg_us=5,874` 显示 lwIP 延迟 ACK 等待第二个合并段，下一轮实验 162 测试每合并段立即 ACK；若仍无提升，重点转向 AWDL 时隙调度/ACK 空口时序和 iPhone 端 TCP 行为。
- **实验 162（`out/perf/live162.log`）**：加 `--ack-now` 后上传 5,669,839 B 时对端关闭（HTTP 400，`commit=0`），同时 32 槽异步 bulk-OUT 环因无完成回收卡死，`mif_tx`/mDNS TX 冻结，重开共享界面看不到设备；已把异步环退回同步 TX + `clear_halt` 恢复并撤回 `--ack-now`。
- **实验 163（`out/perf/live163.log`，CRC `28ecf111`）**：恢复同步 TX 后 87,820,487 B 完整上传（HTTP 200、`commit=1 rc=0`），51.84 s、净吞吐 1.69 MB/s / `total_MBps=1.83`、`open_pct=64%`、`open_MBps=2.85`；设备发现恢复，`peers=1 ok=2`。修复 9 位速率日志后显示 VHT 2SS MCS9/7（`0x119/0x117`）。`rx_retry=1531`、`missing=211`、`timeouts=75`、`tcpdiag rx_segs=6502 oos=225`、`tx=3545`。
- **实验 164（`out/perf/live164.log`，CRC `0c8d1116`）**：MIF 对齐 OWL 标准 HT/VHT（HT 8B/0x11EE，VHT 帧尾/0x03800020）。87,820,487 B 完整上传（HTTP 200/`commit=1 rc=0`），52.62 s、`total_MBps=1.80`、`open_pct=58%`、`open_MBps=3.06`；`rx_retry=2407`、`missing=425`、`oos=367`，未改善。结论：MIF 能力声明非瓶颈；后续测试降低 VHT Rx MCS（实验 165）与 ACK/空口时序。
- **实验 165（`out/perf/live165.log`，CRC `77bffd7a`）**：VHT Rx MCS map 改 `0xf0,0xff` 限 2SS MCS0–7，速率降到 `0x114/0x113`，但 `rx_retry=7,736`、`missing=270`、61.87 s、`total_MBps=1.53`/`open_MBps=2.32`，HTTP 200/`commit=1 rc=0`；降低速率无益，已恢复 MCS0–9。
- **实验 166（`out/perf/live166.log`，CRC `a42aa252`）**：恢复 VHT map 并启用 lwIP `LWIP_TCP_TIMESTAMPS=1`；87,820,487 B 完整上传，48.97 s、`total_MBps=1.95`、`open_pct=64%`/`open_MBps=3.04`、`rx_retry=2824`、`missing=449`、`oos=389`，HTTP 200/`commit=1 rc=0`；吞吐小幅最好但仍有约 500 ms 周期停顿。下一步实验 167 重测 `--ack-now`（同步 TX 下）并统计 CPU 空闲率。
- **实验 168（`out/perf/live168.log`，CRC `b88dfc22`）**：撤回 `--ack-now`、补 `physt=true`；87,820,487 B 完整上传 40.03 s，净吞吐 **2.39 MB/s**（`open_pct=69%`/`open_MBps=3.47`），HTTP 200/`commit=1 rc=0`，元数据 1208 B 正常；RSSI 原始均值 56≈**-54 dBm**（范围 8..67）、SNR 原始均值 68，VHT2SS MCS9/7，`rx_retry=1437`、`missing=225`、`tcpdiag oos=164`、`tx=3475`、`txstats failed=0`。**定位**：`idle_pct=36%`（单核忙约 25.6 s/40 s），`body_read_ms=39380 - socket_ms=24990 ≈ 14.4 s` 耗在 mbedTLS AES-256-GCM 解密/记录处理（全局 `-Os`），异步 SD `fwrite_us=11.59 s`（≈7.6 MB/s 写卡上限）是另一大项；开窗内 CPU 接近饱和，解释此前 ACK/聚合改动都停在约 3–3.5 MB/s 开窗平台。实验 169 优化 GCM（8-bit Shoup GHASH、直接 AES-ECB 调用、mbedTLS `-O2`）、TLS 优先 AES-128-GCM，并加入每线程 cputime 与 500 ms CPU 占用统计；另发现空闲约 385 s 后 MGMT bulk-OUT 在约 1757 次提交后持续 `-116`（clear_halt 无效），待查页释放/恢复。
- **实验 169b（优化后实机，`out/perf/live169b.log`，CRC `3ea87bd8`）**：TLS 协商 **AES-128-GCM-SHA256**，CPU 空闲 **89%**；`body_read_ms=102370 - socket_ms=101990 = 0.38 s`（4.8 MB）证明 TLS/CPU 已不是瓶颈。但本次无线 MAC 层退化：`rx_retry=1765/1875`、`missing=588`、`tcpdiag oos=328`、PPDU 几乎均为 1 MPDU、`bw=0`、102 s 仅 4.83 MB；环境新增第二个 AWDL peer `ba:10:c8:2f:4e:27`（ch149 2 slots，exp168 无），需排除共道干扰/空口 ACK 响应问题，并把 lwIP 250 ms 延迟 ACK 定时改为快速刷新以避免低 cwnd 停顿。收尾同现 MGMT bulk-OUT `ep 0x05` 在约 1464 次 MIF 后 `-116` 卡死（用户再次点击发送时 mDNS 应答发不出，iPhone“等待中”）。实验 170 将 MIF 限速至 2/s（原 peer 开窗约 10/s）以延缓页耗尽；刷机被 VirtualBox OHCI 故障阻塞，待恢复 USB 后重测。
- **实验 167（`out/perf/live167.log`，CRC `6dc4d4ac`）**：`--ack-now` 再次中途失败：7,865,520 B 后 HTTP 400/`commit=0`，iPhone 显示“已拒绝”；本次速率跌到 `0x114/0x113 bw=0`、缺帧 200/3026，~8.5 s 后无数据；`idle_pct=75%` 排除主机 CPU；随后 TX bulk-OUT 持续 `rc=-116`（同步+clear_halt 也未能恢复），说明链路异常后 Kestrel TX 路径/队列可能卡死。已撤回 `--ack-now` 并补 `physt=true` 记录 RSSI/SNR。

- **实验 170（MIF 限速 2/s，`out/perf/live170.log`，CRC `9e2eb35b`）**：完整上传成功（`HTTP 200 read=87817183 elapsed_ms=322200`、`storage commit=1 rc=0`），但前 291 s 仅 12.6 MB（~0.043 MB/s，`rx_retry≈94%`、单 MPDU/低速），之后 31 s 收到 71 MB（~2.3 MB/s）；整体 0.29 MB/s。`idle_pct=85%`，TLS 仅 7.9 s，排除 CPU/GCM；`data_ppdu_mpdu=4042,789,262,192,190,258,445,1834` 说明慢→快阶段聚合从 1 MPDU 跳到 8+ MPDU。未发生 ep05 卡死（`mif_tx=712`）。
- **实验 171（延迟 ACK 20 ms + 共存/BA 修复 + 上传诊断，`out/perf/live171.log`，CRC `17f51a4c`）**：lwIP 快定时 20 ms/慢定时仍 500 ms；数据帧任意到达即钉 Wi-Fi 3 s；Kestrel 信道刷新不再覆盖 addr CAM TMA。87,820,487 B 完整上传 `HTTP 200 read=87817279 elapsed_ms=31350`、`storage commit=1 rc=0`，净吞吐 **3.06 MB/s**（`open_pct=65%`、`open_MBps=4.64`），`rx_retry=1444/31625`（4.6%）、`rate=0x119/0x118 bw=1`、PPDU 8+ MPDU 2106；未触发 `[recover]`，无慢态。`ack_delay=3564/ack_flush=2996`；CPU `idle_pct=38%`，TLS/HTTP 线程 7.94 s、main 4.88 s、RX worker 3.31 s、SD 3.43 s；`body_read_ms=30650 - socket_ms=22440 = 8.21 s`，SD `fwrite_us=10.19 s`（~8.6 MB/s 写卡）。复测 `out/perf/live171b.log`：`HTTP 200 read=87817213 elapsed_ms=37840`、`commit=1 rc=0`，37.84 s、净吞吐 **2.53 MB/s**（开窗 3.85 MB/s），`rx_retry=283/31469`（0.9%），仍从第一段即 VHT40 MCS9/8，无慢态；CPU `idle_pct=38%`，TLS 线程 7.85 s、main 5.34 s、RX worker 4.53 s、drop_sd 6.22 s，SD `fwrite_us=13.55 s`，`body_read_ms-socket_ms=9.12 s`。稳定性通过，瓶颈转到单核 TLS/GCM 与 SD/主机拷贝；下一步引入 AES-CTR 硬件 CE 卸载。

### 1.3 RX 吞吐爬坡：存储、窗口与 GHASH（实验 172–206）

> 本节保留 RX 方向从 CE/SD 重叠到 GHASH 展开、TCP 窗口与异步 SD 调优的实验记录。exp172 未留下独立标签，直接从 exp173 开始。

- **实验 173（CE AES-CTR + 异步 bulk-IN URB ring，`out/perf/live173.log`，CRC `7c9d4a95`）**：完整上传 `HTTP 200 read=87829507 elapsed_ms=25530`、`commit=1 rc=0`，25.53 s、净吞吐 **3.76 MB/s**（开窗 6.10 MB/s），`rx_retry=195/31495`（0.6%），无 USB assert/PANIC。CPU：TLS/HTTP 5.95 s（CE 自检通过并生效）、main 4.91 s、RX 单线程 2.90 s、drop_sd 3.76 s、tcpip 0.61 s，`idle_pct=31%`；`body_read_ms-socket_ms=9.27 s`，SD `fwrite_us=9.44 s`（约 9.3 MB/s）。下一步移除 newlib stdio 缓冲拷贝并加大 HTTP 读取块。
- **实验 174（POSIX fd 写卡 + HTTP 16 KiB，`out/perf/live174.log`，CRC `d2eecc0e`）**：完整上传 33.06 s / 2.92 MB/s（`open_MBps=4.97`），本次链路 MCS6、重传 13%，未复现慢态；TLS 线程 5.84 s、main 5.26 s、RX 4.17 s、drop_sd 3.81 s，SD `fwrite_us=9.93 s`。SD 线程 CPU 未因去 stdio 缓冲而明显下降；实验 175 加入 4-block GHASH 与 256 KiB SD 写入块。
- **实验 175（4 块 GHASH + 256 KiB SD 块，`out/perf/live175.log`，CRC `83e5ebbd`）**：27.92 s / 3.45 MB/s（链路 MCS6、重传 14%）；4 块 GHASH 使 TLS CPU 6.49 s（回退），SD 块 256 KiB 无改善（回退）。
- **实验 176（GCM 计时 + CE 直传输入，`out/perf/live176.log`，CRC `1d4d3077`）**：`[perf] gcrypto ghash_ms=2822 ce_ms=3603 sw_ms=4 ce_bytes=87822992 updates=6042`；TLS 线程 6.16 s，main 5.18 s，RX 4.23 s，drop_sd 3.46 s，`body_read_ms-socket_ms=7.0 s`。实验 177 将 drop_sd 线程优先级 21→23，避免 SD 卡 busy 忙等（约 3.5 s CPU）抢占 TLS/RX 线程。
- **实验 177（drop_sd prio 21→23，`out/perf/live177.log`，CRC `68b5300c`）**：26.31 s / 3.67 MB/s（MCS6/7，开窗 6.23 MB/s）；TLS 5.93 s、main 5.29 s、RX 3.51 s、drop_sd 3.42 s，TLS 因 SD 队列满阻塞 `feed_ms=7.18 s`，`fwrite_us=12.32 s`。实验 178：PBUF_POOL 改为 16 KiB×24 减少 pbuf 链拷贝。
- **实验 178（PBUF_POOL 16 KiB×24，`out/perf/live178.log`，CRC `5c77d5f2`）失败回退**：`/Upload` TLS 握手时 `rt_calloc` 在 slab 分配器内触发 page fault（堆 zone free list 损坏），与 lwIP 大块 pbuf 分配/并发堆交互有关；已回退 PBUF 设置，实验 179 重新构建（CRC `d653ad3e`）。
- **实验 179（回退 PBUF，CRC `d653ad3e`，`out/perf/live179.log`）**：完整上传 33.2 s / 2.65 MB/s（`read=87829453`、`commit=1 rc=0`）；链路开窗仅 63%（open 4.59 MB/s）、retry 6.2%、`seq_gap=1126`。TLS CPU 6.16 s、main 5.48 s、RX 5.18 s、drop_sd 3.09 s；GHASH 2.19 s、CE 2.71 s、feed_ms 6.09 s，SD `fwrite_us=14.25 s`（~6.2 MB/s）。
- **实验 180（CE/GHASH 重叠，CRC `8b611ae9`，`out/perf/live180.log`）**：`do_aes_crypto_start/finish` 拆分 CE 驱动任务启动与等待；GCM 解密先启动 CE CTR，再在 CPU 上对密文做 GHASH，最后等待 CE 完成并拷贝输出。结果：**23.65 s / 主文件净吞吐 3.71 MB/s**（`HTTP 200 read=87829468`、`commit=1 rc=0`，perf `total_MBps=4.10`、`open_pct=56%`/`open_MBps=7.20`），链路 MCS9/8、retry 4.6%、无异常。TLS 线程 4.87 s（GHASH 2.21 s + CE 非重叠 begin/finish 1.60 s）、main 5.06 s、RX 3.20 s、drop_sd 3.57 s、tcpip 0.65 s、idle 29%；`body_read_ms=15520 socket_ms=11300 feed_ms=8090`，storage `fwrite_us=13.69 s`（约 6.4 MB/s）。下一步优先处理 SD 写路径与 main/bridge、RX 拷贝开销。
- **实验 181（A-MSDU 零拷贝 + 跳过校验和验证，CRC `23cad200`）**：失败回退，`/Upload` TLS 握手阶段在 slab 分配器 `z_freechunk` 处触发 page fault（与 exp178 同位置）；未取得性能数据。
- **实验 182（恢复镜像，CRC `97492797`，`out/perf/live182.log`）**：26.53 s / 主文件 3.31 MB/s（perf `total_MBps=3.66`，开窗 6.23 MB/s），`commit=1 rc=0`；TLS 4.87 s、main 5.22 s、RX 3.68 s、drop_sd 3.44 s，SD `fwrite_us=12.68 s`。
- **实验 183（寄存器内多块 GHASH，CRC `8c4c4458`，`out/perf/live183.log`）**：24.06 s / 主文件 3.65 MB/s（perf `total_MBps=4.04`，开窗 6.71 MB/s），`commit=1 rc=0`；`ghash_ms=2010`（exp182 2408，降约 17%）、`ce_ms=1610`、TLS CPU 4.67 s、main 4.94 s、RX 3.32 s、drop_sd 3.17 s；`feed_ms=8380`、SD `fwrite_us=14.07 s`。下一步实验 184 扩大异步 SD 队列到 3 MiB。
- **实验 184（异步 SD 池 3 MiB，CRC `fba21d89`，`out/perf/live184.log`）**：**21.60 s / 主文件 4.07 MB/s**（perf `total_MBps=4.50`，开窗 6.65 MB/s），`commit=1 rc=0`；`feed_ms` 8.38→2.55 s，SD `fwrite_us=16.56 s`、`drain_us=67 ms`；TLS 4.69 s、main 5.08 s、RX 3.55 s、drop_sd 3.31 s。下一步实验 185 试 6 MiB 池。
- **实验 185（SD 池 6 MiB，CRC `43d3e111`）失败回退**：`/Upload` TLS 握手阶段在 slab `z_freechunk` 空指针处 page fault（与 exp178/181 同位置），已回退到 24 块（exp184 配置）。
- **实验 186（恢复镜像，CRC `e4654585`，`out/perf/live186.log`）**：31.24 s / 主文件 2.81 MB/s（perf 3.06，open 5.21 MB/s），`commit=1 rc=0`；`feed_ms=660`，本轮链路 retry 10.9%；确认 24 块 SD 池回退后功能正常。
- **实验 187/188（TCP 合并校验和优化 + 8852C RX BW 解析修复 + TX MCS9，`out/perf/live188.log`，CRC `5ad7e35f`）**：`awdl_tcp_join` 跳过每段输入校验和验证并展开输出校验和，main `bridge_us` 2002→1474 ms；修正 8852C 3-bit RX BW 字段后确认 `bw=2`（80MHz），此前 `bw=1` 实际为 80MHz 误报。结果 `rate=0x119/0x118`（VHT2SS MCS9/8）、`rx_retry=1225/31338`（3.9%）、`commit=1 rc=0`，34.49 s / 主文件 2.55 MB/s（perf 2.77，开窗 4.71 MB/s，开窗 58%）；TLS 4.52 s、main 4.87 s、RX 3.97 s、drop_sd 3.46 s、idle 51%，`feed_ms=5280`、`fwrite_us=13.62 s`。MCS 由 iPhone 发送端决定，VHT MCS map 不能强制单一 MCS9。
- **实验 189（TCP 窗口 2 MiB / scale 5，CRC `4eda8d2e`，`out/perf/live189.log`）**：22.58 s / 主文件 3.89 MB/s（perf 4.32，开窗 6.94 MB/s），`commit=1 rc=0`；`tcpwnd avg=1.76 MB min=940 KB`，`feed_ms=1900`；TLS 4.44 s、main 4.30 s、RX 3.55 s、drop_sd 3.40 s，SD `fwrite_us=15.41 s`。
- **实验 190（A-MSDU 子帧零拷贝 join，CRC `b5b119a0`，`out/perf/live190.log`）**：21.98 s / 主文件 3.99 MB/s（perf 4.49，开窗 71% / 6.27 MB/s），`commit=1 rc=0`；`bridge_us=1162 ms`（189 为 1428、184 为 2002）、main 3.94 s、RX 2.98 s、TLS 4.67 s、drop_sd 3.50 s；`rx_retry=2.2%`、80MHz MCS9/4。
- **实验 191（PBUF 8 KiB，CRC `e1eb86b6`，`out/perf/live191.log`）**：21.43 s / 主文件 4.10 MB/s（perf 4.54，开窗 60% / 7.49 MB/s），`commit=1 rc=0`；`bridge_us=1191 ms`、main 4.00 s、RX 3.18 s、TLS 4.79 s、drop_sd 3.26 s；`tcpwnd avg=1.80 MB min=910 KB`，`feed_ms=1210`。
- **实验 192（`TCP_WND_UPDATE_THRESHOLD=TCP_MSS*16`，CRC `30e498a0`，`out/perf/live192.log`）失败并回退**：上传进入 `/Upload` TLS 握手阶段即再次触发 `EXC_LOAD_PAGE_FAULT`，回溯仍为 `__internal_malloc -> rt_malloc -> rt_calloc -> mbedtls_mpi_grow`，与 exp178/181/185 的 slab 堆损坏位置一致；已回退 `lwipopts.h` 到实验 191 配置。
- **实验 193（custom pbuf 零拷贝，CRC `dd7ba30a`，`out/perf/live193.log`）**：22.67 s / 主文件 3.87 MB/s（perf 4.32，开窗 64% / 6.67 MB/s），`commit=1 rc=0`；main 4.17 s、TLS 4.53 s、RX 3.37 s，`bridge_us=1242 ms`，无收益已回退。
- **实验 194（mbedTLS in_buf 对齐，CRC `98e0deb4`，`out/perf/live194.log`）**：`ssl->in_buf` +3 使 `in_msg` 4 字节对齐，CE AES-CTR 免去源缓冲拷贝；`ce_ms` 1.62→1.02 s、TLS CPU 4.53→3.78 s；上传 24.58 s / 3.57 MB/s（本轮 `open_MBps=6.32` 链路偏低），CPU 收益明确，保留。
- **实验 195（TLS 零拷贝读 + 固定槽 RX 环，CRC `31373d83`，`out/perf/live195.log`）**：**19.86 s / 主文件 4.42 MB/s**（perf `total_MBps=4.95`，开窗 58% / 8.47 MB/s），`HTTP 200 read=87829469`、`storage commit=1 rc=0`；`mbedtls_ssl_read_ptr()` 免 88 MB 记录拷贝，128×16 KiB 固定槽 RX 环免 97 MB 出队拷贝；TLS 4.03 s（`ghash_ms=2117`/`ce_ms=1086`）、main 3.24 s（`poll_us=1749 ms`/`bridge_us=1177 ms`/`tap_us=693 ms`）、RX 2.54 s、drop_sd 3.31 s、tcpip 0.70 s、idle 33%；`rx_retry=476/32309`（1.5%），`feed_ms=2250`。新最佳。
- **实验 196（异步 SD 块对齐 + 128 KiB 传输，CRC `0231b8ad`，`out/perf/live196.log`）**：`struct sd_block` 数据按 64 B 对齐，避免 SD IDMA 因地址/长度未满足 `OS_CACHE_ALIGN_BYTES` 而每块拷经 `host->align_dma_buf` 反弹缓冲；`CONFIG_SDC_DMA_BUF_SIZE` 64→128 KiB、`sunxi_sdmmc_read/write` 修正 `<= SDXC_MAX_TRANS_LEN` 边界，使 128 KiB 对齐块一次下发。完整上传 `HTTP 200 read=87817244 elapsed_ms=19920`、`storage bytes=87820487 commit=1 rc=0`：SD `fwrite_us` **14.14→10.35 s**（约 8.5 MB/s）、`drop_sd` CPU **3.31→1.90 s**、`feed_ms` **2250→1080**、`drain_us=135 ms`；端到端 19.92 s / 主文件 4.41 MB/s（perf `total_MBps=4.94`，开窗 60% / 8.14 MB/s）受本轮 `rx_retry=1394`（1.5 倍于 exp195）链路波动主导，SD 路径收益明确并保留。
- **实验 197（USB bulk-OUT 异步 URB 环，CRC `65bd6021`，`out/perf/live197.log`）**：将 `MelisTransport::tx_async()` 从每帧同步 `usb_bulk_msg()`（每次分配/释放 URB 与完成信号并等待）改为 16 槽 × 8 KiB 可重用异步 URB/缓冲环；每次提交前回收完成槽，完成错误记录并触发下一次提交前取消同端点未完成 URB + `clear_halt` 恢复，`txstats` 增加完成失败与 in-flight 统计。完整上传 `HTTP 200 read=87830951 elapsed_ms=21560`、`storage bytes=87820487 commit=1 rc=0`：`tx_us` **613→235 ms**、`tap_us` **687→302 ms**（`tx_batches=2943`、`tx=3018`、`tx_drop=0`、`txstats submitted=3560 failed=0 inflight=0`），ACK 提交路径节省约 0.38 s 主线程 CPU；本轮 open 58% / 7.80 MB/s、`rx_retry=1392` 使总耗时 21.56 s / 4.07 MB/s（perf 4.56），端到端被链路波动掩盖，USB TX 路径收益明确并保留。
- **实验 198（异步 SD 256 KiB 块，CRC `cb829843`，`out/perf/live198.log`）**：保持 3 MiB 异步 SD 池不变改为 `12 × 256 KiB`，`CONFIG_SDC_DMA_BUF_SIZE` 128→256 KiB，单次写卡/FatFs 请求翻倍到 256 KiB（对齐路径仍直接 IDMA，不经 bounce 缓冲）。完整上传 `HTTP 200 read=87817241 elapsed_ms=22680`、`storage bytes=87820487 commit=1 rc=0`：`fwrite_us` **10.35→9.21 s**（约 9.5 MB/s）、`drop_sd` CPU **1.90→1.40 s**、`calls` 671→336、`fat_writes` 897→562、`drain_us=177 ms`；本轮 AWDL open_MBps=6.96 使总耗时 22.68 s / 3.88 MB/s，SD 路径收益明确并保留。
- **实验 199（跳过 lwIP 入站 TCP 校验和二次校验，CRC `d3eb78ac`，`out/perf/live199.log`）**：`awdl_tcp_join_finish()` 已为合并帧生成有效 TCP 校验和，Wi-Fi FCS/BA 与 TLS 记录 MAC 也保证完整性；在 `lwipopts.h` 设 `CHECKSUM_CHECK_TCP=0`，避免 tcpip 线程对 88 MB 上传数据再扫一遍校验和。完整上传 `HTTP 200 read=87830891 elapsed_ms=21430`、`storage bytes=87820487 commit=1 rc=0`：`tcpip` 线程 CPU **730→420 ms**（降约 42%）；本轮 open 58% / `open_MBps=7.75`、`rx_retry=2007`，总耗时 21.43 s / 主文件 4.10 MB/s（perf 4.55），保持 TLS 3.72 s、main 3.43 s、RX 3.13 s、drop_sd 1.27 s、idle 46%；校验和跳过收益明确并保留。
- **实验 200（对齐 FCM36/RW610 参考 MIF 字段，CRC `765375c0`，`out/perf/live200.log`）**：参考 `zoeysenf/wireless-disk-fcm363` `feature/fcm363x-rw610-r2` 的 `awdl_build_mif()`，移除 D1s 自定义 5G leaf `slave_5g` 分支：TLV4 `master_channel` 改回 149、`flags=0x1800`、内嵌 chanseq 与 TLV18 均广播 16 槽当前信道；live timing 的 `remaining_aw_length=down-48`、`next_aw_seq/ap_alignment` 同写 counter；VHT TLV 移至 HT 后/ARPA 前，保留 VHT80 2SS 与 opclass 128；`[perf] summary` 增加 `slots_avg`。完整上传 `HTTP 200 read=87817258 elapsed_ms=17760`、`storage bytes=87820487 commit=1 rc=0`：**17.76 s / 主文件 4.94 MB/s**（perf `total_MBps=5.48`，`open_pct=58%` / `open_MBps=9.44`），全部 35 个 500 ms 采样均保持 **9/9 槽**（`slots_min=slots_max=slots_avg=9.00`，此前常见 5/9/15 切换），`rx_retry=418/31930`（1.3%）；TLS 3.84 s、main 3.10 s（`poll_us=1487 ms`、`bridge_us=1059 ms`、`tap_us=310 ms`）、RX 2.98 s、drop_sd 1.31 s、tcpip 0.42 s、idle 37%，SD `fwrite_us=9.50 s`。**新最佳**，MIF 字段对齐有效保留。
- **实验 200 复测与实验 201/202**：实验 200 首轮重复 `live200b.log` 为 24.39 s / 3.60 MB/s（`slots_min=max=avg=9`，`rx_retry=1478`、`open_MBps=6.72`、`seq_gap=1326`），确认 9 槽稳定但链路波动大。**实验 201（上传期间每个开窗 slot 发 MIF，CRC `d1d39e35`/`d5bcd120` 诊断）**：`mif_tx` 由 97→308，但 `slots_avg=9.15`（仅首段 15 槽后稳定 9 槽），20.45 s / 4.30 MB/s、`open_MBps=8.24`，未提升占空比，已回退。另一次复测 `live200c.log` 在 57.3 MB 时因 1 秒采样仅 8 帧/8 重传误触发 `[recover] upload retry storm` 中途重调信道，最终 HTTP 400 卡住；**实验 202（提高 retry-storm 门槛，CRC `dc82ab5b`，`out/perf/live202.log`）**改为连续 2 个 1 秒采样 `calls>=64` 且重传率 >=80% 才重调一次；完整上传 `HTTP 200 read=87829470 elapsed_ms=18270`、`storage bytes=87820487 commit=1 rc=0`，**18.27 s / 主文件 4.81 MB/s**（perf 5.32，开窗 67% / 7.88 MB/s），`slots_avg=10.83`（5→15→9 槽）、`rx_retry=4078`（12.8%）仍完成，无 `[recover]` 误触发；TLS 4.26 s、main 3.65 s、RX 2.45 s、drop_sd 1.26 s、tcpip 0.25 s、idle 37%，SD `fwrite_us=11.15 s`。保留稳定性修复。
- **实验 203/204（遥测与 TX end guard，均回退）**：实验 203 临时加入正文链路遥测（`[perf] link`），完整上传 `HTTP 200 read=87817193 elapsed_ms=17730`、`commit=1 rc=0`，17.73 s / 主文件 4.95 MB/s（perf 5.59，open 76%）；遥测证实 iPhone 发送方向可在正文中途从 9 槽升至 15 槽（`slots_avg=12.08`、`mask_or=0xfeff`、`mask_and=0x1e1f`、`mask_drops=1`、`rx_gap_max_ms=400`、`addba_rx=0`、`tx_fail=0`），但遥测本身不提升性能，已取消提交。实验 204 将 TX end guard 由 4 ms 提前到约 11.5 ms（slot 内 54000 us cutoff）进行 A/B：`HTTP 200 read=87817378 elapsed_ms=20310`、`commit=1 rc=0`，20.31 s / 主文件 4.32 MB/s（perf 4.79，open 60%，`slots_avg=9.40`，`mask_and=0x0607`、`rx_retry=1911`、`rx_gap_max_ms=520`），未改善吞吐且重传增加，已回退至实验 202 配置。
- **实验 205（跨时隙零间隙唤醒，已回退）**：在实验 202 上于时隙编号变化时跳过一次 1 tick 事件等待并立即进入下一轮；完整上传 `HTTP 200 read=87829383 elapsed_ms=19390`、`commit=1 rc=0`，19.39 s / 主文件 4.53 MB/s（perf 4.96，open 58% / 8.46 MB/s），`slots_avg=9.15`、`rx_retry=3150`，无收益已回退至实验 202 配置。
- **实验 206（GHASH 单块字节循环完全展开，CRC `90225771`，`out/perf/live206.log`）**：将 `gcm_ghash_blocks()` 的固定 7+8 字节迭代手工展开，算法与查表完全不变，仅去掉循环控制开销。完整上传 `HTTP 200 read=87830902 elapsed_ms=17020`、`storage bytes=87820487 commit=1 rc=0`：**17.02 s / 主文件 5.16 MB/s**（perf `total_MBps=5.74`，开窗 68% / 8.41 MB/s），**目前最佳**；`ghash_ms=1721`（实验 202 2014、实验 205 1884），TLS CPU 3.40 s（实验 202 4.26 s、实验 205 3.91 s），`ce_ms=926`；main 2.97 s、RX 2.37 s、drop_sd 1.39 s、tcpip 0.27 s、idle 41%，SD `fwrite_us=8.90 s`、`slots_avg=10.76`、`rx_retry=1197`。GHASH CPU 收益明确，保留并提交 SDK 源码 `f79f2b38`。
- **SDK 补丁固化（含实验 196–206）**：4 个小补丁（`patches/01-melis-kernel.patch` 23.5 KB、`02-melis-drivers.patch` 16.7 KB、`03-lwip-mbedtls.patch` 38.7 KB、`04-board-project.patch` 26.7 KB，总约 106 KB；校验 `patches/SHA256SUMS`）；新源码由 `scripts/apply-sdk-patch.sh` 从顶层仓库复制，基线资产从 `d1s-nezha` 复制；SDK 源码提交至 `f79f2b38`；已在干净 `b289fdae` worktree 验证补丁应用后 696 个 SDK 变更路径与提交一致。

### 1.4 TX 方向（实验 237–297）

#### 1.4.1 TX 起步：从 1.0 到 3.50 MB/s（实验 237–264）

> 口径：`/Upload header`（收到 `/Ask` 200、发出 Upload 头）→ 最后一条 `send progress 10485760/10485760`；不把用户点接受的等待算入。10 MiB = 10,485,760 B。1 MB = 1,000,000 B。

| 实验 | 变更 | 结果（10 MiB，除非标注） | 关键证据 |
|---|---|---:|---|
| 244 | 关闭 `[diag]/[seqdiag]` 串口热路径刷屏 | 上传 10 MiB 12.78 s = **0.82 MB/s**（端到端 15.39 s / 0.65 MB/s） | 此前 70 s 打 5327 行阻塞 115200 UART，`poll_us=4.1 s/5 s` → `0.18 s/5 s`；但 USB 聚合平均仅 ~2 帧/URB |
| 247a/b | lwIP TX 诊断、1024 槽 TXQ、cwnd floors、去掉 3 ms 浅批等待 | 10.13 s = **1.04 MB/s** | `maxcwnd=429278` 后 8 次 fast-retransmit 减半到 30 KB；3 ms 等待反而阻塞主循环 ACK 处理 |
| 248a | cwnd floor 256/128 MSS（保持 cwnd≥368 KB） | 15.58 s = **0.67 MB/s** | cwnd 不再崩溃但 `dupacks=1753/fr=26/rtos=7` → 深挖丢帧 |
| 249a | **Kestrel AX TXWD 补 `WD_PAGE`（wd_body dword0 bit7）**（data+mgmt，USB store-forward）；URB 聚合计数 | 8.91 s = **1.28 MB/s** | `dupacks 1753→365`、`fr 26→4`、`rtos 7→1`；平均仅 2 帧/URB |
| 250a | TX 批处理唤醒（数据帧 txq≥9 才 `tx_notify`，poll_tap <9 帧且 age<1.5 ms 暂缓）；每 16 dupack 重传头段 | 10.03 s = **1.05 MB/s** | URB 聚合生效（8.4 帧/flush、7.2 帧/URB），但仍有丢包导致的 RTO 停顿 |
| 251a | **SD 读修复**：`fread`/stdio 小缓冲改为 POSIX `read` + 静态 256 KiB 64B 对齐 DRAM 缓冲（走 FAT 批量 `esFSYS_pread` + SD IDMA） | 6.13 s = **1.71 MB/s** | `read_ms 4461→947`（~11 MB/s）；`enc_ms=1785`（tls 1.5 s + wait 0.19 s） |
| 251b | 80 MB 基线 `IMG_4274.MOV` 87,820,487 B（修复前） | 82.99 s = **1.06 MB/s** | `read_ms=42585`、`tls_wait_ms=26513`（fr=136/rtos=19）、`tls_wr_ms=13781` |
| 252a | `TCP_SLOW_INTERVAL` 100 ms（失败） | 5.36 s = **1.96 MB/s**，但 `rtos=4` 虚假 RTO | 降 RTO 粒度触发虚假重传，已回退 500 ms |
| 253a | 回退 SLOW=500 ms + USB TX ring 16→32 | 5.86 s = **1.79 MB/s** | 仍有 dupacks=653/fr=8/rtos=2 |
| 254–261 | 逐层校验诊断：TCP checksum（lwIP→linkoutput→bridge QoS→WD+MPDU）、TCP seq 连续性、帧数、BA SSN/bitmap 对齐 | 同上（诊断版略慢 1.0–1.5 MB/s） | `ckbad=0`、`seqgap=0`、`bdat≈tcpdata`、`kckbad=0`、`qbad=0`；BA 的 SSN 与 host QoS seq 对齐（behind 1..297、avg 60、`ba_holes=0`）→ 802.11 层无空洞，内容未损坏 |
| 262a | 依据 Kestrel MAC 在 peer 离信道时静默丢弃队列帧：TX 窗口 end guard 4→15 ms、start 2 ms | 5.69 s = **1.84 MB/s**，**前 8.7 MB dupacks=0/fr=0/rtos=0**，末尾 374 dupacks/fr=4/rtos=1 | 丢包大幅消除即根因确认；但 15 ms guard 使 `openms` 占空比降到 ~36%，且 525 KB sndbuf 不足以跨时隙 |
| 263a | guard 缩到 9 ms（失败）+ 2 MB sndbuf + 4096 TXQ + 64 槽 ring | 10.85 s = **0.97 MB/s** | 9 ms 在队列尾部仍丢帧，dupacks=2061/fr=23/rtos=6，cwnd 被 floor 钉在 368 KB |
| 264a | **guard 15 ms + ring 16 + 2 MB sndbuf + 1.5 ms/15 ms guard + 4096 TXQ** | **2.995 s = 3.50 MB/s**（到 upload end 3.67 s = 2.86 MB/s） | `tls_wait_ms=0`，dupacks=33/fr=11/rtos=1；`read_ms=789`、`tls_wr_ms=2105`（CE+GHASH 0.54 s），瓶颈转为发送线程串行读 + TLS/lwIP 拷贝 |

后续瓶颈与下一步（尚未实现）：
1. **发送线程串行化**：SD 读 ~0.79 s/10 MiB（~12.6 MB/s）与 TLS/加密 ~2.1 s（~5 MB/s）串行；预读线程曾尝试（exp265）但触发 `rt_mutex_take` 断言（64 KB 线程栈/并发 FAT 读问题），已回退。需改用更稳妥的预读方案（例如在收发线程外由已存在的 `drop_sd` 类工作线程做有界读队列，或加大线程栈并串行化 FAT 访问）。
2. **TLS 写路径 CPU**：CE AES-CTR 0.34 s + GHASH 0.21 s（per 10 MiB）之外，mbedTLS 记录处理 + lwIP socket/`tcp_write`/pbuf 分配 + 多层拷贝占 1.56 s；可对照 BK 的 raw lwIP `tcp_write(..., flags=0)` 零拷贝/`tcp_nagle_disable` 路径、或减少 awdl_linkoutput/bridge_tx/g_txb/prepare_tx_frame 拷贝。
3. **AWDL guard 与占空比**：15 ms guard 在高 sndbuf 下能消除边界丢帧但吃掉 ~19 ms/时隙；可限制 USB/MAC 在途队列（例如主循环按剩余窗口时间限速喂 URB）后用更小 guard（5–8 ms）以提升有效占空比。
4. 80 MB 完整回归与多次取中位数；`docs/04-airdrop.md` 已补充 TX 路径说明。

##### SDK 补丁更新（实验 247–264）

`patches/01-melis-kernel.patch`（`rtconfig.h`：`RT_LWIP_TCP_SND_BUF 1460*360 → 1460*1400`、`RT_LWIP_TCP_SEG_NUM 2048 → 4096`）与 `patches/03-lwip-mbedtls.patch`（lwIP TX 诊断/计数器、`TCP_SLOW_INTERVAL` 保持 500 ms 等）已按当前 SDK 树重新生成并更新 `patches/SHA256SUMS`；`scripts/apply-sdk-patch.sh` 说明/标记更新为 `rtl8852cu-sdk-exp264.applied`。新增 SDK 树相对基线仅 `lwipopts.h`、`tcp.c/tcp_in.c/tcp_out.c` 与 `rtconfig.h` 有变化，均已折入补丁。

#### 1.4.2 TX 续：实验 265–283（2026-12-24）

> 口径同上：10 MiB/80 MB 的 `/Upload header` → 最后一条 `send progress`；另列 upload end（含剩余尾部与 200 响应）。80 MB 文件为 `/mnt/E/airdrop/IMG_4274.MOV`，87,820,487 B；最后一条 progress 为 87,031,808 B。

| 实验 | 变更 | 结果 | 关键证据 |
|---|---|---:|---|
| 265–267b | 预读线程上下文修复（`ctx=&fc.pf`），保留双 256 KiB 对齐读 | 10 MiB **3.448 s / 3.04 MB/s** | `read_ms` 0.18–0.36 s；`rt_mutex_take` 断言消失 |
| 269b | `RT_LWIP_ETHTHREAD_MBOX_SIZE=64` 修复 512 B 以太线程栈 | 80 MB 51.25 s / **1.71 MB/s**（upload end 55.06 s / 1.61） | 此前 82.99 s / 1.06 MB/s |
| 272–275 | FCM363 MIF 每槽/raw cur_aw_seq/直接减 delay、pace、plain TX 等试验 | 1.0–1.6 MB/s，均回退 | BA holes/RTO 激增；exp275 10 MiB 7.065 s / 1.48 MB/s |
| 276c | **BAR interval 1 s→100 ms**（`AWDL_BA_BAR_INTERVAL_US=100000`） | 80 MB 43.453 s / **2.00 MB/s**（按最后 progress；全文件 2.02），upload end 44.300 s / **1.98 MB/s** | `rtos=20`、`fr=67`、`tls_wait_ms=30187`、`ba_holes=0`；Devourer 文档确认 BAR 推进 iPhone BA 窗口；保留 |
| 277–279 | FCM363 peer-present 12 ms 扩展 + 诊断 `presms/rxev/sbusy` | 10 MiB 2.54/0.75 MB/s；无收益 | `rxev=3158` 但 `presms=46 ms`，iPhone 出广告槽位即不回 ACK；已关闭扩展（仅留诊断）；发现/同步 `awdl_sched.c` SDK 编译副本 |
| 280 | **wire-phase 修正**：`delay=phy_tx-target_tx`，用 RX 描述符 tsfl；phase 减 delay、elapsed 加 delay | 80 MB 41.817 s / **2.08 MB/s**（全文件 2.10），upload end 43.701 s / 2.01 MB/s | 比 exp276c 略好；`rtos=17`、`fr=100` |
| 281 | **lwIP TCP RTO 500 ms**（原 `pcb->rto=3` ticks=1.5 s；改 1 tick，初始/退避上限 2 ticks） | 前 40 MB 10.8 s / **~3.9 MB/s**，51.38 MB 时 `ERR_RTE/EHOSTUNREACH` 中止 | RTO 事件更密但更短；需要 route 修复 |
| 282 | lwIP `tcp_route`/`ip6_output_if` 诊断 + 单 netif/源地址回退；保留 RTO 500 ms | 80 MB 26.549 s / **3.28 MB/s**（全文件 3.31），upload end 27.449 s / **3.20 MB/s** | 完整成功；`rtos=52`、`fr=315`、`ba_holes=7024`；未触发回退日志；保留 |
| **283** | **`TX_AMPDU_MAX 32→64`**（匹配 iPhone 64 帧 BA window + Kestrel 硬件上限），其余同 exp282 | **80 MB 23.924 s / 3.64 MB/s（全文件 3.67）**，upload end 24.874 s / **3.53 MB/s** | `ba_bits_avg_x10=99`（9.9 MPDU/BA）、`ba_bits_max=64`、`ba_holes=503`、`rtos=47`、`fr=109`；比 exp282 快约 10%，当前 TX 最佳；CRC `ea7248c1` |

**保留改动**：预读线程（`ctx=&fc.pf`）、boot mbox 修复、BAR 100 ms、`awdl_sched.c` 正确 wire-phase、lwIP RTO 500 ms/≤1 s 退避、lwIP 路由/源地址回退、`TX_AMPDU_MAX=64`、SDK 同步与补丁更新。
**已回退/仅诊断**：旧 QoS seq 复用、14 MB/s pace、plain TX（关闭 `--tx-ampdu`）、MIF fast/raw aw_seq、peer-present TX 扩展（`presms/rxev/sbusy` 仅保留诊断；`tx_open` 仍仅 `sched_tx_open`）。
**未完成/下一步**：
1. 共享 `awdl_sched.c` phase 与 lwIP RTO/route 改动后**复测 RX 回归**（iPhone→D1s，上一版最佳 exp206 5.16 MB/s / 17.02 s）。
2. 80 MB 仍 47 次 RTO、109 次 fast retrans；下一步降低边界丢包、评估更大的 USB TX 块/聚合与 500 ms RTO/时隙唤醒协同；10 MB/s 尚未达到，当前 80 MB 为 3.64 MB/s（最后一 progress）/3.53 MB/s（upload end）。
3. `docs/04-airdrop.md` TX 实现说明与 `DEBUG.md` 已更新；SDK 补丁 `patches/01-melis-kernel.patch`、`patches/03-lwip-mbedtls.patch` 和 `SHA256SUMS` 已更新至 exp283（`apply-sdk-patch.sh` 标记 `rtl8852cu-sdk-exp283.applied`）。

#### 1.4.3 TX 实验 284：feed 深批与 density=7（2026-12-25）

> 口径同上：80 MB `/mnt/E/airdrop/IMG_4274.MOV`（87,820,487 B）的 `/Upload header` → 最后一条 `send progress`（87,031,808 B）；另列 upload end（含尾部与 200 响应）。同一 D1s 固件、同一 iPhone `46:3a:ce:aa:9e:70` 现场 A/B。
> 测试注记：iPhone 的 AirDrop 监听端口由 mDNS SRV 动态给出（本次实例 UUID 变化时端口 53877→53879；实测初始化时串口 `[airdropd] mDNS peer ... port=53879 raw_port=53879`）。`components/airdrop/src/airdrop.c` 的 AWDL service 帧处理会把 peer 端口写回固定 8770，可能覆盖 mDNS 动态端口导致 `apeers`/省略端口的 `asend` 命中 8770 而失败，因此本轮发送显式使用 mDNS 得到的动态端口 53879（未为此改动固件），后续可直接修正该覆盖逻辑。

| 实验 | 变更 | 结果 | 关键证据 |
|---|---|---:|---|
| 283 基线复测 | 同 exp283（`m.density=4`、`TX_BATCH_MAX=16`、feed 9/1.5 ms/16） | 80 MB **22.221 s / 3.917 MB/s**（最后一 progress），upload end 23.516 s / **3.734 MB/s** | 同场基线；`ba_bits_avg_x10=72`、`ba_holes=7`、`flsh=…/16`；比手交接记录的 exp283（23.924 s / 3.638、24.874 s / 3.531）略快，作为更严格的现场对照 |
| **284 run1** | **`m.density=7` + 加深 TX feed**：`TX_BATCH_MAX 16→32`、`rtl8852cu_dev_tx_frames` clamp 16→32、`awdl_bridge` target 18 / hold 3000 us / drain 32 | **19.335 s / 4.501 MB/s**（最后一 progress），upload end 20.173 s / **4.353 MB/s** | `ba_bits_avg_x10=76`、`ba_holes=0`、`flsh=3404/64919/32`（平均 ~18 帧/flush，基线 ~13）、`qbad=0` |
| 284 run2 | 同上 | 20.274 s / **4.293 MB/s**，upload end 21.117 s / **4.159 MB/s** | `ba_bits_avg_x10=79`、`ba_holes=0`、`qbad=0` |
| 284 run3 | 同上 | **18.228 s / 4.775 MB/s**，upload end 19.117 s / **4.594 MB/s** | `ba_bits_avg_x10=77–78`、`ba_holes=0`、`qbad=0` |
| **284 中位** | 同上 | **19.335 s / 4.501 MB/s**，upload end **20.173 s / 4.353 MB/s** | 相对现场 exp283 基线 +14.9% / +16.6%；相对记录 exp283 +23.7% / +23.3%；3 次全部成功、无回退 |

**保留改动（exp284）**：`drivers/rtl8852cu/rtl8852cu_devourer.cpp`（`m.density=7`、TX frames clamp 32）、`apps/airdropd/src/awdl_bridge.c`（`AWDL_TX_FEED_TARGET=18`、`AWDL_TX_FEED_HOLD_US=3000`、`AWDL_TX_FEED_DRAIN=32`）、`apps/airdropd/src/main.c`（`TX_BATCH_MAX=32`）；未改 BAR/BA/RX 聚合/TX_AMPDU_MAX=64，`g_rx_ba_enable=true` 保持；未引入邻居表/no-mdns/no-server 等 PC 测试位；未触碰未跟踪 `components/airdrop/include/airdrop_icon.h`。
**下一步**：可继续单变量 A/B（`AMPDU_DENSITY`、feed 深度/URB 块数、`RetryFallback` 位）并复测 RX 回归；当前 80 MB 最佳为 **4.50 MB/s（最后 progress）/4.35 MB/s（upload end）**。

#### 1.4.4 TX 实验 285–286：raw 快速路径与 32 KiB URB（2026-12-25）

> 口径同上：80 MB `/mnt/E/airdrop/IMG_4274.MOV`（87,820,487 B）的 `/Upload header` → 最后一条 `send progress`（87,031,808 B）；另列 upload end。iPhone 动态 mDNS 端口随每次新会话变化（本轮 53880→53881→53882→53884），发送时显式使用串口 mDNS 日志中的 `raw_port`。
> 时隙核对：按 raw 行位置对照 `send upload end`，**5/3 槽的记录都发生在上传结束之后**；上传全程 iPhone 为 15→9 槽（≥9）。RX 调试时稳定到 9 槽的 exp200/commit `29084b9` MIF 字段对齐已在当前固件（顶层与 SDK `awdl_sched.c` MD5 一致 `fdf5c7fe…`），未发现缺失。
> 注：个别运行因 iPhone 端 `EHostUnreachable`/peer 变化或 URB 窗口异常中止，均如实列出，不纳入成功中位数。

| 实验 | 变更 | 结果 | 关键证据 |
|---|---|---:|---|
| 285 试跑 | **TX 批处理快速路径**：`RtlKestrelDevice::send_raw_frames` / `append_*_txdesc` 直接按原始 MPDU 写描述符+URB，跳过 radiotap 构建/解析与每帧临时 vector；保留 exp284 的 density=7、feed 18/3 ms/32 | run1 传至 87,031,807 B 前 17.399 s（**5.002 MB/s**）时末尾 `tls write EHOSTUNREACH` 中止（未完成，不计数）；run2 20.297 s / 4.288、end 21.567 s / 4.072；run3 23.007 s / 3.783、end 23.680 s / 3.709；run5 **18.748 s / 4.642、end 19.625 s / 4.475** | CPU 子项下降：exp284 的 `tls_bio_ms` 7.1 s → run5 `tls_bio_ms=4.28 s`、`ce_ms=2.88 s`、`ghash_ms=1.93 s`；run2/3 主要受 15→9 槽后的 `tls_wait_ms`（6.15–7.32 s）限制；run5 `200 OK` 时间线为 15→9 槽 |
| **286 run1** | 在 285 上加大 USB TX 聚合：`WIFI_TX_SLOT_BYTES 16→32 KiB`、`kMaxBlocks 9→20`、`kUrbMax 16→32 KiB`（TX ring 16×32 KiB；RX 不变） | 23 MB 后 `tls write EHOSTUNREACH` 中止；失败前 8.65 s 仅 2.666 MB/s | 同时出现邻近非 iPhone AWDL peer `82:ba:1f:72:a1:5d`，上传前 5 s `ba_holes` 增 ~3990/s 级别、slot 15→5；不计入成功结果 |
| **286 run2** | 同上 | **16.570 s / 5.252 MB/s**，upload end 17.432 s / **5.038 MB/s** | `200 OK`；上传期间 slot 15（首尾 5/3 在 header 前与 end 后）；`ba_bits_avg_x10=84`、新增 `ba_holes` 约 886；`ce_ms=3.43、ghash_ms=2.15` |
| 286 run3 | 同上 | 21.765 s / **3.999 MB/s**，upload end 22.639 s / **3.879 MB/s** | `200 OK`；9 槽阶段 `tls_wait_ms=7.24 s`；`ba_holes` 增约 2920 |
| **286 run4** | 同上 | **16.567 s / 5.253 MB/s**，upload end 17.656 s / **4.974 MB/s** | `200 OK`；上传期间全程 15 槽（`ba_bits_avg_x10=83`、`ba_holes` 增约 689）；`read_ms=2635、enc_ms=14094、tls_wait_ms=1503、tls_bio_ms=5358、ce_ms=3491、ghash_ms=1831` |
| **286 中位（3 次成功）** | 同上 | **16.570 s / 5.252 MB/s**，upload end **17.656 s / 4.974 MB/s** | 相对 exp284 中位 **+16.7% / +14.3%**；相对 exp283 记录 **+44.4% / +40.9%**；两次 15 槽成功运行几乎一致（16.570/16.567 s），证明 32 KiB/20 块 URB 的收益可复现；`ba_bits_avg` 仍约 8.3–9.4 MPDU/BA，说明增益主要来自 USB URB/中断次数减半与主机 TX 开销下降，而非更大 A-MPDU |

**保留改动（exp285–286）**：`RtlKestrelDevice::send_raw_frames` + `append_mgnt_txdesc/append_data_txdesc`（直接构建描述符/URB、复用 URB）、`rtl8852cu_dev_tx_frames` raw 快速入口、`WIFI_TX_SLOT_BYTES=32768` 与 `kMaxBlocks=20/kUrbMax=32000`；未改 `awdl_sched.c` 调度/MIF 相位、BAR/BA/RX 聚合、`TX_AMPDU_MAX=64`、`g_rx_ba_enable=true`；未触碰未跟踪 `components/airdrop/include/airdrop_icon.h`。
**下一步**：可在 15 槽阶段继续降低 `tls_bio_ms`（`lwIP tcp_write` 拷贝/`mbedtls` 记录）或根据 9 槽占比测试 64 KiB/更大 URB；RX 回归（iPhone→D1s，exp206 5.16 MB/s / 17.02 s）待复测。

> 备注：`docs/04-airdrop.md` 已同步更新 TX 实现说明与结果；未更新 SDK 补丁包（本轮修改的是顶层驱动/devourer 源码与 SDK 编译源已同步，待下次统一更新 patch 归档）。

#### 1.4.5 TX 实验 287–294：CE/GHASH 流水与 lwIP 背压（2026-12-25）

> 口径同上：80 MB `/mnt/E/airdrop/IMG_4274.MOV` 的 `/Upload header` → 最后一条 `send progress`（87,031,808 B）；另列 upload end。iPhone 动态 mDNS 端口随会话变化（53885→53887→53889→53893→53895）。

| 实验 | 变更 | 结果 | 关键证据 |
|---|---|---:|---|
| 287 | **CE/GHASH 加密流水**：`gcm.c` 加密路径按 4 KiB 块，CE AES-CTR 计算第 N+1 块时 CPU 对第 N 块密文做 GHASH（解密路径逻辑不变） | 完整成功 2 次但退化：run1 3.468 / 3.277、run2 3.623 / 3.527 MB/s | `ce_ms+ghash_ms` 5.32→约 3.9 s、`tls_bio_ms` 5.36→3.4–3.7 s；但发送线程变快后灌入 Kestrel USB/MAC 队列，BA holes 增至约 2 万，`tls_wait_ms` 升至约 14 s |
| 288 | 固定 TX pacing 7 MB/s、64 KiB burst（无最小整批） | 3.625 / 3.433 MB/s | `ba_bits_avg_x10=51`，令牌把批拆成 ~5 帧小 A-MPDU；BA holes 降至 2784 |
| 289 | 固定 7 MB/s + 最小整批 32 KiB | 4.195 / 4.024 MB/s | `ba_bits_avg_x10=82`，BA holes 1876；固定速率仍高于实际窗口容量，`tls_wait_ms=6.4 s` |
| 290–291 | 自适应 pacing（按 ACK 速率/BA holes 反馈） | 290 速率一路降到 3 MB/s（1.38 MB/s，45 s 未传完）；291 run1 7 MB 中止、run2 35 MB 中止（`EHOSTUNREACH`，BA holes 涨到 4898） | 控制器收敛/阈值不可靠，且发送线程仍可把 lwIP 数据先灌进桥接队列；回退 pacing 自适应 |
| 293 | 恢复固定 `AWDL_TX_PACE` 原值，改为 **lwIP 背压**：`awdl_linkoutput` 中 TCP 数据 txq≥48 返回 `ERR_MEM`，lwIP 保留 unsent 并在 ACK 重试 | 18.441 s / 4.719 MB/s，end 19.697 s / 4.459 MB/s | 上传中 BA holes 约 6603；CPU 子项保持下降（`ce_ms=2.50、ghash_ms=1.87`），但 48 帧仍让主循环成串提交 32 帧突发 |
| **294** | **收紧 TCP 数据软上限到 18 帧**（`AWDL_TX_DATA_SOFT_MAX=18`，匹配 exp286 实测平均 ~19 帧/flush；每次 flush 约一个 18-block URB），保留 CE/GHASH 加密流水 | **15.885 s / 5.479 MB/s**（最后 progress），upload end **16.560 s / 5.303 MB/s** | `200 OK`；上传全程 15 槽、**`ba_holes=0`**；`read_ms=2592、enc_ms=13345、tls_wait_ms=1235`；`ce_ms=1937、ghash_ms=1996`（合计 3.93 s，exp286 run4 为 5.32 s）；`ba_bits_avg_x10=72` |

**保留改动（exp294）**：
- `sdk/.../mbedtls/library/gcm.c`（同步到 `patches/03-lwip-mbedtls.patch`）：加密路径 CE/GHASH 4 KiB 流水；解密路径保持不变。
- `apps/airdropd/src/awdl_bridge.c`：`AWDL_TX_DATA_SOFT_MAX=18`，TCP 数据桥接队列满时向 lwIP 返回 `ERR_MEM` 做流控；未改 `awdl_sched.c` MIF/相位、BAR/BA/RX 聚合、`TX_AMPDU_MAX=64`、`g_rx_ba_enable=true`。
- 相对 exp286 中位：last progress **+4.3%**、upload end **+6.6%**；相对记录 exp283：**+50.6% / +50.2%**。CPU 侧 CE+GHASH 降低约 1.4 s，上传结束时间缩短约 1.1 s；BA holes 从 exp286 的约 689 降到 0。
- 经验：单纯加快加密线程会造成 Kestrel USB/MAC 过灌（BA holes/重传）；用 lwIP `ERR_MEM` 背压把桥接队列限制在 ~18 帧，既保住 CPU 收益又避免队列溢出。

**下一步**：可继续减少 `linkoutput→txq→encode→g_txb→URB` 的主机拷贝、尝试 64 KiB/32 块 URB 与评估 CE 输出拷贝/DMA；RX 回归（iPhone→D1s，exp206 5.16 MB/s / 17.02 s）仍需复测。

#### 1.4.6 TX 实验 295：拷贝削减与 64 KiB URB（2026-12-25）

> 口径同上：80 MB `/mnt/E/airdrop/IMG_4274.MOV`，`/Upload header` → 最后 progress（87,031,808 B）/ upload end；iPhone 动态端口 `53896`。

| 实验 | 变更 | 结果 | 关键证据 |
|---|---|---:|---|
| 295 run1 | **TX 拷贝削减 + 64 KiB/32 块 URB**：① `poll_tap` 大帧直接从 txq 编码，不再 `memcpy(eth)` 整帧；② `bridge_tx` 将 QoS 帧直接写入 `g_txb` 槽，去掉 `qos_frame` 中间拷贝；③ mbedTLS `out_buf` 也偏移 3 字节使 `out_msg` 4 字节对齐，去掉 CE 加密源缓冲整段拷贝；④ `WIFI_TX_SLOT_BYTES=65536`、`kMaxBlocks=32`、`kUrbMax=60000`、TCP 软上限 30 帧 | 20.186 s / 4.311 MB/s，end 21.186 s / 4.145 MB/s | `200 OK`；上传前半 iPhone 为 5 槽、后半 15 槽（`tls_wait_ms=8.85 s`），BA holes 仅 142；`ce_ms=1275、ghash_ms=1823`（合计 3.10 s） |
| **295 run2** | 同上 | **13.807 s / 6.303 MB/s**，upload end **14.651 s / 5.994 MB/s** | `200 OK`；上传全程 15 槽；`ba_holes` 增约 191；`read_ms=1661、enc_ms=12226、tls_wait_ms=974`；`ce_ms=1803、ghash_ms=1642`（合计 3.45 s） |

**保留改动（exp295）**：
- `awdl_bridge.c`：`AWDL_TX_DATA_SOFT_MAX=30`；`poll_tap` 直接使用 txq 数据编码（仅 ≤160 B 小帧拷入 `eth`）。
- `main.c`：`bridge_tx` QoS 输出直接写入 `g_txb[g_txb_n].data`，省去一次整帧拷贝。
- `RtlKestrelDevice.cpp` / `rtl8852cu_usb_melis.c`：TX slot/URB 64 KiB、最多 32 块（TX ring 16×64 KiB）。
- SDK `ssl_tls.c`：`out_buf` 偏移 +3 对齐（已并入 `patches/03-lwip-mbedtls.patch`）；保留 exp287/294 CE/GHASH 4 KiB 流水。
- 未改 RX 解密路径、RX BA/聚合、调度/MIF、BAR、`TX_AMPDU_MAX=64`、`g_rx_ba_enable=true`。
- 相对 exp294：last progress **+15.0%**、upload end **+13.0%**；相对 exp286：**+20.0% / +20.5%**。`ce_ms+ghash_ms` 由 exp286 的 5.32 s 降至 3.45 s。

**下一步**：`linkoutput` 仍先将 lwIP pbuf 拷入 txq；可进一步用 pbuf 引用/零拷贝队列、`awdl_output_ip6` 去中间 pbuf、以及 CE 直接写目标缓冲（需验证 DMA 缓存一致性）继续削减主机拷贝；RX 回归仍待复测。

#### 1.4.7 TX 实验 296：pbuf 零拷贝引用队列（2026-12-25）

> 口径同上：80 MB `/mnt/E/airdrop/IMG_4274.MOV`，`/Upload header` → 最后 progress（87,031,808 B）/ upload end；iPhone 动态端口 `53900`。

| 实验 | 变更 | 结果 | 关键证据 |
|---|---|---:|---|
| **296 run1** | **lwIP pbuf→txq 零拷贝引用队列 + `awdl_output_ip6` 去中间 pbuf**：① `tx_slot` 仅保留 ≤160 B 小帧拷贝（ACK/mDNS/ND），大帧在 `awdl_output_ip6`/`linkoutput` 中 `pbuf_ref()` 入队，只保存 dst MAC/ethertype/pbuf offset，主循环编码时再从 pbuf 拷入 AWDL 帧并 `pbuf_free()`；② `awdl_output_ip6` 不再为每个 IPv6 包 `pbuf_alloc` Ethernet pbuf 并整包拷贝，直接走 IPv6 pbuf + dst MAC；③ 保留 exp295 的 QoS 直写 `g_txb`、64 KiB/32 块 URB、TCP 软上限 30 帧与 CE/GHASH 流水 | **13.440 s / 6.476 MB/s**，upload end **14.779 s / 5.942 MB/s** | `200 OK`；上传期间基本 15 槽（后段短暂 9 槽）；**`ba_holes=0`**；`read_ms=1813、enc_ms=12079、tls_wait_ms=2092`；`ce_ms=1543、ghash_ms=1798`（合计 3.34 s） |
| 296 run2 | 同上 | 14.493 s / 6.005 MB/s，end 15.387 s / 5.707 MB/s | `200 OK`；基本 15 槽；**`ba_holes=0`**；`read_ms=1516、enc_ms=13210、tls_wait_ms=3257`；`ce_ms=1581、ghash_ms=1758`（合计 3.34 s） |

**保留改动（exp296）**：
- `awdl_bridge.c`：`tx_slot` 改为 `struct pbuf *pbuf` 引用 + `dmac/ethertype/pbuf_off` 元数据，小帧仍保留 160 B 拷贝；新增 `awdl_bridge_encode_pbuf()`；`awdl_bridge_close()` 释放未发送的引用。
- `awdl_bridge.c`：`awdl_output_ip6()` 去掉中间 Ethernet `pbuf_alloc`/两次拷贝，直接以 IPv6 pbuf + 目的 MAC 进入 `awdl_tx_frame()`。
- 未做 CE 输出直接写目标缓冲（当时评估相邻 4 KiB 分块在 CPU GHASH 与 CE DMA 之间共享 cache line，先保留 bounce 回拷；下一实验单独处理）。
- 相对 exp295 run2：last progress **+2.7%**、upload end **-0.9%**；相对 exp294：**+18.2% / +12.0%**；相对 exp286 中位：**+23.3% / +19.5%**。两次运行均 `ba_holes=0`。
- 观察：零拷贝引用队列消除了 `linkoutput` 的 87 MB 级 pbuf→txq 拷贝，但 `poll_tap` 编码时仍需从 pbuf 拷入 AWDL 帧，因此 `ce_ms+ghash_ms` 仅小幅下降（3.45→3.34 s）；吞吐提升主要来自 CPU 总负载下降与无丢包。

**下一步**：CE 输出直接写目标缓冲（对齐 `out_msg` 到 64 B cache line + 记录长度取 64 B 倍数，并在初始化自检 in-place DMA 安全性）；继续评估 `frame→g_txb→URB` 的剩余拷贝；RX 回归仍待复测。

#### 1.4.8 TX 实验 297：CE 输出直接写目标缓冲（2026-12-25）

> 口径同上：80 MB `/mnt/E/airdrop/IMG_4274.MOV`，`/Upload header` → 最后 progress（87,031,808 B）/ upload end；iPhone 动态端口 `53902`。

| 实验 | 变更 | 结果 | 关键证据 |
|---|---|---:|---|
| 297a（失败） | 初版 CE 直接写 + `out_buf` 64 B 对齐：把原始分配指针存在 `out_buf-3` | `/Discover` 响应后 `mbedtls_ssl_free` 崩溃（`EXC_LOAD_PAGE_FAULT`） | 原因：`out_buf-3` 与 TLS 记录头起始 5 字节重叠，指针被记录计数器/头部覆盖；改为存在 `out_buf-11`（`out_msg-24`，预留 24 B 前缀）后修复 |
| 297 run1 | **CE 输出直接写目标缓冲**：① `ssl_tls.c` 将 `out_msg`（`out_buf+13`）对齐到 64 B cache line，原始指针存于 `out_msg-24`，`ssl_free` 正确释放；② `airdrop_crypto_hw.c` 仅在输出 64 B 对齐、长度为 64 B 倍数、源 4 B 对齐且 in-place/不重叠时启用 CE 直接写；初始化自检校验 in-place DMA，失败自动回退 bounce；③ `gcm.c` 加密流水改用 `begin_direct`，解密路径保持 `begin` 不变；④ `OPENDROP_UPLOAD_CHUNK=16312`，使 TLS 记录 payload 恰为 16320 B（64 B 倍数，4 个 GCM 分块全部整 cache line），消除末尾 bounce 与软件尾块 | 13.617 s / 6.391 MB/s，upload end 14.690 s / 5.978 MB/s | `200 OK`；上传全程 15 槽；**`ba_holes=0`**；`read_ms=2595、enc_ms=11314、tls_wait_ms=1478`；`ce_ms=1246、ghash_ms=1818、sw_ms=0、ce_kb=85820`（全部字节走 CE） |
| **297 run2** | 同上 | **12.557 s / 6.931 MB/s**，upload end **13.712 s / 6.405 MB/s** | `200 OK`；上传全程 15 槽；**`ba_holes=0`**；`read_ms=2070、enc_ms=10526、tls_wait_ms=1321`；`ce_ms=1408、ghash_ms=1763、sw_ms=0、ce_kb=85820` |

**保留改动（exp297）**：
- `sdk/.../mbedtls/library/ssl_tls.c`（已并入 `patches/03-lwip-mbedtls.patch`）：`out_buf` 分配 `len+64+24`，`out_msg` 64 B 对齐，原始指针存于 `out_msg-24`（`out_buf-11`），`ssl_free` 先读出再 zeroize/free；`in_buf` 对齐/释放不变。
- `components/airdrop/src/airdrop_crypto_hw.c`、`components/airdrop/include/airdrop_crypto_hw.h`：新增 `ce_direct_ok()` / `ce_run_direct_locked()` / `airdrop_ce_aes_ctr128_begin_direct()`；初始化自检增加 64 B 对齐 in-place 直写校验（日志 `[ce] direct-out selftest ok (in-place, 64B aligned)`、`AES-128-CTR ready (direct-out=1)`）；不满足对齐/长度/重叠条件或自检失败时回退 bounce。
- `sdk/.../mbedtls/library/gcm.c`：仅加密 4 KiB 流水调用 `begin_direct`；解密路径仍调用 `begin`，不改变 RX 行为。
- `components/airdrop/src/opendrop_client.c`：`OPENDROP_UPLOAD_CHUNK 16368→16312`，单记录 payload 16320 B（仍为单个 16 KiB 级 TLS 记录，HTTP chunk 格式不变）。
- 未改 RX 解密路径、RX BA/聚合、调度/MIF、BAR、`TX_AMPDU_MAX=64`、`g_rx_ba_enable=true`。
- 相对 exp296 run1：last progress **+7.0%**、upload end **+7.8%**；相对 exp295 run2：**+10.0% / +6.9%**；相对 exp294：**+26.5% / +20.8%**。`ce_ms+ghash_ms` 由 exp296 的 3.34 s 降至 3.06–3.17 s，`sw_ms` 由 ~50 ms 降至 0，`ce_kb` 覆盖全部 85,820 KB；两次运行均 `ba_holes=0`。
- 注：`out_msg` 对齐到 64 B 后，直接写路径仅用于加密方向且要求整 cache line；解密输出仍走原 bounce/4 B 对齐路径，保持 RX 方向不变。

**下一步**：继续削减 `frame→g_txb→URB` 的剩余拷贝（让编码/QoS 直接写入批槽或 URB 描述符区）、评估 GHASH CPU 时间（约 1.76 s）与 RX 回归；RX 回归（iPhone→D1s，exp206 5.16 MB/s / 17.02 s）仍待复测。

### 1.5 RX 回归与继续优化（实验 298–304）

#### 1.5.1 RX 回归与优化：实验 298–302（2026-12-25）

> 口径：80 MB `/mnt/E/airdrop/IMG_4274.MOV`（87,820,487 B），`/Upload -> HTTP/1.1 200 ... elapsed_ms` 为主文件耗时（`read=87,829,4xx`）；`total_MBps/open_MBps` 为 `[perf] summary` 的 802.11 数据字节口径。基准 exp297 RX：18.100 s / 4.852 MB/s；exp206 历史最佳：17.020 s / 5.16 MB/s。

| 实验 | 变更 | 结果（主文件） | 关键证据 |
|---|---|---:|---|
| 297 RX 基线 | exp297 固件，RX 路径未改 | 18.100 s / 4.852 MB/s | `open_pct=72%`、`open_MBps=7.52`；`feed_ms=2740`、`fwrite_us=9.41 s`（9.3 MB/s）；`ce_ms=1015、ghash_ms=1607`；高/低 500 ms 样本交替，低样本 CPU 空闲 |
| 298 | **异步 SD 环形缓冲 3→8 MiB**（`SD_BLOCKS 12→32`，`storage.c`，仅 RX 写路径） | **16.550 s / 5.306 MB/s**（+9.4%） | `feed_ms 2740→2160`；`open_pct=64%`（iPhone 9 槽较多）、`open_MBps 7.52→9.16`；`rxq_wait_avg 45→13.7 ms`；`ba/retry` 正常，`commit=1 rc=0` |
| 299 | **环形缓冲 8→16 MiB**（`SD_BLOCKS 32→64`）+ `wait_ms/copy_ms` 诊断 | **13.370 s / 6.569 MB/s** | 本轮 iPhone 大部分 15 槽（`open_pct=89%`）；`wait_ms=1963`、`copy_ms=315`、`feed_ms=3150`，证明 TLS/HTTP 线程仍卡在等 SD 空块；`fwrite_us=11.94 s`（仅 7.35 MB/s，SD 线程被抢占） |
| 300 | **`drop_sd` 线程优先级 23→20**（高于 RX/TLS 的 22，低于 main 15/tcpip 12；`storage.c`，仅 RX） | **12.660 s / 6.937 MB/s**（与 TX 最佳持平） | `wait_ms=0`、`feed_ms=660`、`copy_ms=398`、`drain_us=29 ms`；`fwrite_us=6.33 s`（**13.9 MB/s**）；`open_pct=94%`（全程 15 槽）、`open_MBps=8.23`、`total_MBps=7.74`；高样本 `busy=90–100%`，CPU 成为主限 |
| 301 | **热路径 `-O2`**（`projects/.../src/Makefile` 为 main/awdl_bridge/awdl_tcp_join/awdl_rx_reorder/awdl_sched/storage/opendrop*/airdrop_crypto_hw/rtl8852cu_devourer/rtl8852cu_usb_melis/RtlKestrelDevice 加 `CFLAGS_*.o += -O2`；mbedTLS GCM 原已 `-O2`） | 17.140 s / 5.73 MB/s（本轮 iPhone 16 s 都在 9 槽，`open_pct=59%`，不能直接比总耗时） | `open_MBps=9.67`（exp300 为 8.23）；CPU 每 MB 略降（main 2.93→2.77 s、RX 2.32→2.58 s、server 3.37→3.50 s，均受链路波动影响）；保留，镜像 +16 KiB（1490944 B），刷机正常 |
| **302** | **TCP 接收窗口 2 MiB→4 MiB**：`RT_LWIP_TCP_WND 1460*1400→1460*2800`（4,088,000 B）、`TCP_RCV_SCALE 5→6`（最大 4,194,240）；`TCP_SND_BUF` 不变 | **11.260 s / 7.800 MB/s** | `200 OK`、`commit=1 rc=0`；`open_pct=94%`（全程 15 槽）、`total_MBps=8.73`、`open_MBps=9.27`；`tcpwnd avg=3.81 MB / min=2.85 MB / max=4.088 MB`；`wait_ms=0`、`feed_ms=680`、`copy_ms=487`、`fwrite_us=6.22 s`、`drain_us=21 ms`；`rx_retry=435`（1.3%）、`rxreorder missing=132`；CPU：server 3.46 s、main 2.30 s、RX 2.24 s、SD 1.50 s、tcpip 0.36 s、idle 15% |

**保留改动（exp298–302，RX 专用/不影响 TX 数据路径）**：
- `components/storage/src/storage.c`：`SD_BLOCKS=64`（16 MiB，64×256 KiB，数据 64 B 对齐）、`drop_sd` 优先级 20；新增 `wait_ms/copy_ms` 诊断字段（`storage_close` 日志）。仅接收写卡路径使用；TX 读文件路径不经过该环形缓冲。
- `sdk/.../lwipopts.h`：`TCP_RCV_SCALE 5→6`；`rtconfig.h`：`RT_LWIP_TCP_WND 1460*1400→1460*2800`（4,088,000 B）。只扩大 D1s 接收窗口；`RT_LWIP_TCP_SND_BUF` 保持 `1460*1400`，不改变 TX 发送缓冲。
- `sdk/projects/d1s-wireless-disk/src/Makefile`：热路径 `-O2` 列表（见上）；全局其余仍 `-Os`，`gcm.c` 原已 `-O2`。
- 未改 `g_rx_ba_enable`、TX A-MPDU/BA/BAR、RX 聚合/重排策略、`awdl_sched.c` MIF/相位、`TX_AMPDU_MAX`。
- 相对 exp297 RX 基线：主文件耗时 **-37.8%**、吞吐 **+60.8%**；相对 exp206 历史最佳：**+51.2%**；RX（7.80 MB/s）已高于当前 TX 最佳 exp297（6.93 MB/s）。
- 说明：本轮链路槽位由 iPhone 决定，exp302 为全程 15 槽；9 槽场景下 4 MiB 窗口的收益仍需后续复测。存储 `wait_ms=0` 后剩余主瓶颈为单核 CPU（高样本 busy 84–100%，server GHASH 约 2.0 s + CE 约 1.2 s）以及偶发低样本（CPU 空闲、iPhone 供数间隙）。`-O2` 对 TX 热路径也有覆盖，但未改 TX 逻辑，后续需做一次 TX 回归确认。

**下一步**：9 槽场景复测 4 MiB 窗口；继续降低单核 CPU（RX ring 拷贝/锁、TCP join→pbuf 拷贝、CE finish 回拷/驱动开销）并观察 TX 回归。

#### 1.5.2 RX 实验 303–304：无锁 RX 环与 TCP join 直写 pbuf（2026-12-25）

> 口径同 §2.1：80 MB `IMG_4274.MOV`，`/Upload -> ... elapsed_ms` 为主文件耗时；`total_MBps/open_MBps` 为 perf 802.11 数据口径。

| 实验 | 变更 | 结果（主文件） | 关键证据 |
|---|---|---:|---|
| 303 | **RX 驱动环改无锁 SPSC**（`melis_rx_ring.h` 原子 head/tail，`rtl8852cu_dev_poll` 去掉每帧两次 `rx_mu` 锁）；**`raw_get_tsf()` 改 seqlock 无锁读**；新增主循环子项 profiling（`[perf] main ...`） | 17.580 s / 5.00 MB/s（本轮 iPhone 16 s 处于 9 槽，`open_pct=59%`、`slots_avg=9.34`、重传 3.9%，总耗时不可直接比 15 槽） | `open_MBps=9.37`；`[perf] main tsf_ms=10 sched_ms=12 flush_ms=628 reorder_ms=38 mdns_ms=157 airdrop_ms=42 webui_ms=57`：发现 **flush_ms=628 ms**（TCP join 收尾的校验和重算 + 90 MB join 缓冲→pbuf 拷贝）成为主线程最大单项；无锁环/TSF 效果被链路槽位/重传掩盖，保留 |
| **304** | **TCP join 直接写入 lwIP PBUF_POOL 链**：首段分配 32 KiB pbuf 链，后续段按偏移写入，收尾只更新 IPv6 长度并 `pbuf_realloc` 收缩，pbuf 直接交 `netif.input`；`CHECKSUM_CHECK_TCP=0` 下不再重算合并后 90 MB TCP 校验和（仅清该字段） | **9.670 s / 9.080 MB/s** | `200 OK`、`commit=1 rc=0`；`open_pct=93%`（全程 15 槽）、`total_MBps=10.01`、`open_MBps=10.71`；`tcpwnd avg=3.815 MB / min=2.879 MB`；`wait_ms=0`、`feed_ms=720`、`copy_ms=419`、`fwrite_us=6.18 s`、`drain_us=22 ms`；**`flush_ms` 628→271 ms**；任务 CPU：server 3.82 s、main 1.96 s（exp302 2.30）、RX 1.75 s（exp302 2.24）、SD 1.38 s、tcpip 0.26 s、idle 8%；`ghash_ms=2072、ce_ms=1263`；`rx_retry=1337`（4.3%）、`rxreorder missing=151` |

**保留改动（exp303–304，RX 路径）**：
- `drivers/rtl8852cu/port/melis_rx_ring.h`：128×16 KiB 固定槽环改为单生产者/单消费者无锁实现（`std::atomic` head/tail，release/acquire；满时丢最新帧而非移动 head，避免与并发 peek 冲突）。
- `drivers/rtl8852cu/rtl8852cu_devourer.cpp`：`rtl8852cu_dev_poll` 去掉 `rx_mu` 锁；RX TSF 用 seqlock 发布/读取，`raw_get_tsf` 不再与 RX 线程争锁；poll 统计改原子更新。
- `apps/airdropd/src/awdl_tcp_join.[ch]`：`awdl_tcp_join` 不再持有 32 KiB `buf`，改为持有 lwIP `PBUF_POOL` 链并原地填写；`awdl_tcp_join_finish()` 返回 pbuf 链并 `pbuf_realloc` 到实际长度；因 lwIP 入站 `CHECKSUM_CHECK_TCP=0`，不再重算合并 TCP 校验和。
- `apps/airdropd/src/awdl_bridge.c`：新增 `bridge_deliver_pbuf()` / `bridge_emit_pbuf()`，join 完成后 pbuf 直接交 `netif.input`；仅非合并的少量直通帧仍走 `bridge_emit_eth()` 拷贝。
- `apps/airdropd/src/main.c`：保留主循环子项 profiling（`tsf/sched/flush/reorder/mdns/airdrop/webui`，仅 upload 结束时打印一次）。
- 未改 TX 逻辑、`awdl_sched.c` MIF/相位、TX A-MPDU/BA/BAR、RX 聚合/重排策略、`g_rx_ba_enable`；`CHECKSUM_CHECK_TCP=0` 原已存在于 lwIP 配置。
- 相对 exp302（11.260 s / 7.800 MB/s）：耗时 **-14.1%**、吞吐 **+16.4%**；相对 exp297 RX 基线（18.100 s / 4.852 MB/s）：**-46.6% / +87.2%**；相对 exp206 历史最佳（17.020 s / 5.16 MB/s）：**+75.9%**；RX 9.08 MB/s 已高于 TX 最佳 exp297 的 6.93 MB/s（约 +31%）。
- 说明：exp304 本轮链路全程 15 槽且重传 4.3%，仍达到 9.67 s；剩余 CPU 几乎饱和（idle 8%），最大单线程为 server GHASH（2.07 s）+ CE（1.26 s），其次 main（1.96 s，其中 bridge_us=719 ms、flush_ms=271 ms、tap_us=236 ms、mdns/airdrop/webui≈200 ms）与 RX 线程（1.75 s）。

**下一步**：9 槽场景复测；继续降低 server GHASH/CE 与 main/RX 剩余 CPU（ACK 批量 60 KiB vector 预留、上传期 mDNS/WebUI/legacy poll 降频、join 头缓存/顺序写 pbuf、CE 任务复用/缓存操作）；并做 TX 回归确认。

#### 1.5.3 RX 优化续：拷贝、轮询、重排与 CE/GHASH 流水（实验 305–316，2026-12-26）

> 口径同 §2.1：80 MB `IMG_4274.MOV`，`/Upload -> HTTP/1.1 200 ... elapsed_ms` 为主文件耗时。除特别说明外均为全程 15 槽、`commit=1 rc=0` 的成功样本。

| 实验 | 变更 | 结果（主文件） | 关键证据 / 结论 |
|---|---|---:|---|
| 305 | **join 头尾缓存**：`awdl_tcp_join` 缓存首段 eth/ip6/tcp 头与 tail pbuf，追加段不再从 pbuf 链回读头、也不再从链头遍历写数据；**上传期慢速轮询**：`main` 在 `upload_active` 时每 4 次循环才跑 mDNS/airdrop_poll/WebUI（4 ms 节拍）；`send_raw_frames` 仅 `count>2` 才 `reserve(60 KiB)` | **9.600 s / 9.148 MB/s** | 首次发送遇 7 槽/高重传链路中断（HTTP 400，`read=22.4 MB`），重发成功；`mdns_ms 121→36`、main 1.96→1.83 s、bridge 719→681 ms；`total_MBps=10.03` |
| 306 | **4 路 GHASH 聚合**：新增 H²/H³/H⁴ 三张 4 KiB 表并交织 4 条乘法链；CE 初始化/加锁去重 | 14.500 s（5–15 槽波动） | **反例**：`ghash_ms 2123→3851`，gcm 函数膨胀到 5.4 KiB，C906 上寄存器/I-cache 压力导致近 2× 退化；GHASH 回退，保留 CE 去重 |
| 307 | **错位快速拷贝 `airdrop_fast_copy`**：Melis newlib `memcpy` 在源/目的地址模 8 不一致时退化为逐字节循环；改为目标对齐 8 字节、源对齐读+移位拼接，用于 RX 环 `push` 与 TCP join 写 pbuf | **9.330 s / 9.413 MB/s** | `bridge_us 657→496 ms`、`poll_us 972→787 ms`、`total_MBps=10.33`、`open_MBps=10.97`；RX 线程仍 1.85 s（环拷贝此前并非最大项） |
| **308** | **poll 统计批量更新**（逐帧原子更新改为每次 poll 一次）+ radio 单帧单时间戳 + main/RX 细分计时 | **9.250 s / 9.494 MB/s** | **当前最佳**：`elapsed_ms=9250`、`read=87830852`、`total_MBps=10.55`、`open_MBps=11.21`；main CPU 1.54 s、RX 1.80 s、`idle_pct=9`；`bridge_us=516 ms`、`tap_us=256 ms`、`reorder_proc_ms=747`（含 bridge） |
| 309 | **2 路 GHASH 聚合**（仅 H² 表）+ 修复 RX 计时过滤 + USB/RX 细分计时 | 9.680 s / 9.072 MB/s | **反例**：`ghash_ms 2100→2433`，2 路仍退化，GHASH 回退；细分定位到 `rx_quality_ms=176`、`rx_copy_ms=178`、`rx_enq_ms=305`、`rx_physts_ms=8`（RX 线程内），main `poll_drv_ms=155` |
| **310** | **关闭 AirDrop 未使用的 RX 质量/天线路径统计**（`RtlKestrelDevice::SetRxQualityMonitoring(false)`，保存 2 次互斥更新/帧）+ `awdl_rx_reorder` session 缓存 + `awdl_sched_rx_window_slot` 合并查询 + 仅 retry 帧做桥接 dup 扫描 + 移除临时细分计时 | **9.550 s / 9.196 MB/s** | main CPU 1.54→1.40 s、RX 线程 1.80→1.73 s、`idle_pct 9→12%`、`total_MBps=10.10`；本轮 `open_pct=93%`、链路重传略高，吞吐仍≈9.2 MB/s，CPU 明确下降，保留 |
| **311** | **storage 热路径错位快速拷贝**（`airdrop_fast_copy` 替换 DVZip 8 KiB 输出块→256 KiB SD 块的 `memcpy`）+ `enqueue_rx` 去 `rx_mu` 锁（单生产者/诊断统计，保留原子读）+ 桥接直通帧快速拷贝 | **8.570 s / 10.247 MB/s** | `elapsed_ms=8570`、`read=87817417`、`commit=1 rc=0`；全程 15 槽、`open_pct=94%`、`total_MBps=11.37`、`open_MBps=12.01`；server 3.37 s（`ghash_ms=2063`、`ce_ms=1161`）、`copy_ms 275`（exp310 435）、`feed_ms 530`（exp310 630）、`fwrite_us=5.97 s`；`bridge_us=477 ms`、main 1.43 s、RX 1.73 s、SD 1.51 s、tcpip 0.25 s；首次 80 MB 单次 >10 MB/s |
| 312 | **CE 原地直写解密 + 两半流水**：`ssl_tls.c` 把 TLS 1.2 GCM `in_msg`（`in_buf+13+8` 显式 IV）对齐到 64 B；`gcm.c` 解密对每半块先 GHASH 再 CE 原地解密，试图省掉 bounce 回拷 | 9.050 s（链路略慢） | 10.247→9.70 MB/s（open_MBps 11.54） | `ip_chk=0/16108` 正确，但 server CPU 仅 3.37→3.18 s；CE `CE_NO_IRQ` 为忙等，后半块 `wait` 暴露 |
| 313 | CE 驱动细化计时（`cfg/iv/csrc/cdst/ctask/start/wait/inv/tail`）+ 静态任务描述符复用 | 未计（链路 57% 开窗） | 5.70 MB/s | 定位 `wait=719 ms` 占 CE 主要开销、CE 吞吐约 63 MB/s；静态任务去掉每调用 malloc/free |
| 314 | **独立解密输出缓冲 `in_dec` + CE direct-out**：TLS 层仅对 APPLICATION_DATA 把 GCM 输出指向 64 B 对齐 `in_dec`，`in_msg` 保持密文；CE 直写明文的同时 CPU 对 `in_msg` 密文做完整 GHASH；应用通过 `in_plain/in_offt` 读取明文 | 8.630 s（同链路对照） | 10.17 MB/s（open_MBps=12.01） | `wait=2 ms`、`ip_chk=0/10762`；但 `csrc=427 ms`、`cdst=438 ms`，server CPU 3.40 s 未降（目的缓冲 clean 被用来覆盖无用数据） |
| **315** | **目的缓冲改预 invalidate + key clean 缓存**：`in_dec` 开始前 `hal_dcache_invalidate` 代替 `clean`（CE 会整段覆盖），key 内容不变跳过 `hal_dcache_clean(key)`；保留 src clean（密文入 DRAM 必需） | **7.970 s / 11.020 MB/s** | `elapsed_ms=7970`、`open_pct=93%`、`total_MBps=12.09`、`open_MBps=12.87`；server 3.37→**2.83 s**（`ghash_ms=2039`、`ce_ms=601`：`csrc=441`、`cdst=9`、`cfg=41`、`wait=6`、`inv=6`）；main 1.50 s、RX 1.52 s、SD 1.54 s、tcpip 0.27 s；`ip_chk=0/10772` |
| 316 | 尝试 `drop_sd` 优先级 20→23（低于 RX/server 22） | 首轮 7 槽 HTTP 400（非固件）；次轮 11.200 s | 8.65 MB/s | **反例**：`wait_ms=964`、`fwrite_us=10.4 s`、`max_us=927 ms`，SD 块周转变慢导致环满，已回退优先级 20 |

**保留改动（exp305–315，RX 路径；不改 TX 逻辑）**：
- `components/airdrop/include/airdrop_fast_copy.h`（新增）+ `drivers/rtl8852cu/port/melis_rx_ring.h` + `apps/airdropd/src/awdl_tcp_join.c` + `components/storage/src/storage.c`：错位字拷贝，用于 RX 环 push、TCP join 写 pbuf、storage 异步 SD 块拷贝与桥接直通帧；同对齐时仍走 newlib `memcpy` 的 `lrd/srd` 快路径。
- `apps/airdropd/src/awdl_bridge.c`：join pbuf 直接读首 pbuf payload 验证 ethertype；重传诊断扫描仅对 `retry` 帧执行；直通帧用快速拷贝。
- `apps/airdropd/src/awdl_tcp_join.[ch]`：缓存首段头、tail pbuf/offset，顺序追加数据。
- `apps/airdropd/src/main.c`：上传期 4 ms 慢速轮询；radio 单帧单时间戳；使用 `awdl_sched_rx_window_slot()`。
- `apps/airdropd/src/awdl_sched.[ch]`：新增合并的 RX 开窗/时隙查询（一次 `best_peer()`）。
- `components/airdrop/src/awdl_rx_reorder.c`：缓存最近 session，热路径避免每次遍历 session 表。
- `components/airdrop/src/airdrop_crypto_hw.c`：CE 初始化/自检在 `ce_mu` 内一次完成，`ce_begin_locked` 不再重复获取 `ce_mu`。
- `drivers/rtl8852cu/rtl8852cu_devourer.cpp`：`rtl8852cu_dev_poll` 每批一次原子统计更新；初始化时关闭 RX 质量监控；`enqueue_rx` 单生产者路径去掉每帧 `rx_mu` 锁（`rx_data_frames` 改原子读写）。
- `third_party/devourer/src/kestrel/RtlKestrelDevice.[ch]`：`SetRxQualityMonitoring()`；`send_raw_frames` 单/双帧不预留 60 KiB 缓冲（保留大批量路径不变）。
- `sdk/.../mbedtls/include/mbedtls/ssl.h` + `library/ssl_tls.c`（同步到 `patches/03-lwip-mbedtls.patch`）：`in_buf`/`in_msg` 按 TLS 1.2 GCM 显式 IV 偏移对齐 64 B；新增 `in_dec` 独立 64 B 对齐解密缓冲与 `in_plain`，仅 APPLICATION_DATA 走独立输出，`in_offt` 指向解密结果。
- `sdk/.../mbedtls/library/gcm.c`（`patches/03`）：解密 fast path 对非重叠/对齐输出使用 CE `begin_direct` 直写并同时 GHASH 整段密文；保留原 bounce 路径作为原地/非对齐回退；诊断增加 `ceb_ms/cef_ms/ce_ip/ip_chk`（抽样明文校验，当前样本 `0/10772`）。
- `sdk/.../hal/source/ce/ce_common.c`（`patches/02-melis-drivers.patch`）：AES 任务描述符静态复用（去掉每调用 `hal_malloc_align/free_align`）；in-place 跳过重复 dst clean；非重叠且 64 B 对齐的 dst 开始前 invalidate 代替 clean；key 未变化跳过 key clean；`[perf] ced` 细分计时（临时诊断）。
- `apps/airdropd/src/main.c`：`[perf] gcrypto` 增加 CE 细分字段输出。
- 回退记录：exp306 4 路 GHASH、exp309 2 路 GHASH 均因 C906 上实测 `ghash_ms` 退化而回退；exp312 原地两半流水因忙等暴露仅小幅收益；exp314 目的缓冲 clean 抵消回拷收益；exp316 `drop_sd` 降优先级导致 SD 吞吐下降；当前仍使用单块 8-bit Shoup GHASH。未改 TX A-MPDU/BA/BAR、调度/MIF、RX 聚合/重排策略与 `g_rx_ba_enable`；TX 回归仍待完成。

### 1.6 RTL8822CU 统一栈复测、异步 URB 环、TX 回归与 RX 优化（实验 317–345，2026-12-26/27）

> 分支 `rtl8822cu`（基线 `ec20a9d`），构建 `make RTL_WIFI_DRIVER=8822cu`，`pack -a sdcard`（exp317 镜像 1,114,112 B；exp318–328 1,130,496 B）。硬件：D1s + RTL8822CU（`0bda:c82c`，USB1 HOST）+ SD 卡。80 MB `IMG_4274.MOV`，口径同 §2.1。

- **构建修复**：统一版 `apps/airdropd/src/main.c` 在 8822cu 驱动路径下仍引用 RTL8852CU 专属的 `rtl8822cu_usb_melis_reset()` 与 Kestrel TX/RX 诊断全局变量（`g_kestrel_*`），导致链接失败。修复为仅在 `RTL8852CU_DRIVER` 下调用复合设备 USB port reset，并为 Jaguar3 提供只读零值诊断计数（`main.c`），不改 RX/TX/BA/调度协议路径；SDK 工程内 `src/main.c` 同步更新。
- **上板启动**：`[rtl_usb] WiFi iface=2 vid=0bda pid=c82c ... ep_in=0x84 ep_out=0x05 ep_intr=0x87`，BT iface=0 `ep_in=0x82 ep_out=0x02 ep_intr=0x81`；`chip_id=0x13`；`[wifi] TX bulk-OUT eps=3: 0x05 0x06 0x08`；`InitWrite ch=149 bw=80` 完成；`hardware ACK responder armed`；`airdrop_start ok`、`BLE ready`、`mDNS responder on ff02::fb:5353 name="RTL8822CU-Drop"`、AirDrop `:8770/:8771 (TLS)` 均正常。发现阶段收到 iPhone AWDL peer（`[sched] mif ... delay=1659`）并在重新打开 AirDrop 面板后完成 mDNS/TLS 握手。
- **80 MB RX 结果（`exp317_rx1.raw`）**：`/Upload -> HTTP/1.1 200 read=87817259 elapsed_ms=18870 write_rc=0`；`[storage] bytes=87820487 calls=336 fwrite_us=6.80 s close_rename_us=134 ms commit=1 rc=0`；`[perf] summary dur_ms=18870 idle_pct=50 open_ms=14893 open_pct=78 sched_pct=76 ext_ms=422 slots_min=5 slots_max=15 slots_avg=12.56 rxdata=31983 rxbytes=96010357 total_MBps=5.08 open_MBps=6.44`。
- **链路/RX 统计**：`rx_retry=3243/31983`；`tcpdiag rx_segs=8256 dup=12 oos=455 drop=12`；`usb rx_ok=11267 rx_bytes=99637592 max_len=15196 timeouts=0 errs=0 crc=0 icv=0`；`rxphy data_ppdu_mpdu=1201,474,346,423,571,396,700,1833`、RSSI 平均原始 72（约 -38 dBm）、SNR 平均 63。相比旧 8822cu 基线 exp98（66.34 s / 1.32 MB/s）显著提升（统一栈 A-MSDU/reorder/BA 与主机优化生效），但仍低于 8852CU exp315（7.970 s / 11.02 MB/s）。
- **CPU 子项（exp317）**：server（`pth_400fa0a8`）2.97 s：`ghash_ms=1605 ce_ms=489 ceb_ms=466 cef_ms=22 ip_chk=0/10724`，`ced csrc=345`；main 2.79 s：`poll_us=865 ms bridge_us=453 ms tap_us=1146 ms tx_us=1025 ms`，`main flush_ms=601 reorder_ms=72`；RX 线程 2.55 s；`drop_sd` 1.19 s；tcpip 0.43 s。`tx=4721 tx_batches=4508`，同步 bulk-OUT 每帧约 217 µs，明显高于 8852CU 异步环的约 60 µs；`tap_us+tx_us≈2.17 s` 是 8822CU 当前最大可削减项（后续实验评估移植异步 bulk-OUT 环）。
- **说明**：首次打开分享面板时板端仅看到 iPhone 的 AWDL 广播而未见 mDNS 查询；用户重新打开 AirDrop 面板后设备出现并发送成功。单次样本、`slots_avg=12.56`，需复测 9/5 槽与 TX 方向。

| 实验 | 改动 | 主文件耗时 / 吞吐 | `[perf] summary` | 关键证据 / 结论 |
|---|---|---:|---|---|
| 317 | 统一栈构建修复（同步 bulk-OUT 基线） | 18.870 s / 4.653 MB/s | `total=5.08 open=6.44 open_pct=78% slots_avg=12.56` | 80 MB 一次成功；main 2.79 s（`tx_us=1025 ms`、`tap_us=1146 ms`）、RX 2.55 s；见上 |
| 318 | **异步 bulk-OUT URB 环**（16 槽，按描述符 QSEL 端点路由）+ Jaguar3 `send_one/send_built_block/send_packets` 走自回收异步环 + RX 同步 bulk-IN 超时 500→5000 ms | 18.020 s / 4.873 MB/s | `total=5.32 open=5.64 open_pct=94% slots=15/15` | `commit=1 rc=0`、`usb crc=0/timeouts=0`；main 2.58 s（`tx_us=395 ms`、`tap_us=517 ms`）、RX 2.15 s、SD 1.62 s、server 2.92 s；无 TX async 失败（`txstats failed=0 inflight=0`） |
| 319 | 同 exp318 固件，重试发送 | 失败：HTTP 400 `read=9602734 elapsed_ms=1650` | `total=6.55 open=7.05 open_pct=92%`（仅 1.66 s） | 窗口内 `rx_retry=1505/3581`（42%）、`tcpdiag dup=19 oos=150 drop=19`；部分存储 9 MiB `commit=0 rc=0`；板端无崩溃/无 TX async 失败，属已知偶发链路 400（参照 exp305 首轮失败） |
| **320** | 同 exp318 固件，重试发送 | **16.480 s / 5.329 MB/s** | `total=5.82 open=6.17 open_pct=94% slots=15/15` | `read=87817184`、`commit=1 rc=0`、`usb rx_ok=10610 timeouts=0 errs=0 crc=0`；main 2.51 s（`tx_us=385 ms`、`tap_us=502 ms`）、RX 2.28 s、SD 1.55 s、server 3.01 s、tcpip 0.46 s；`rx_retry=3927/31902`、`tcpdiag oos=443/dup=0/drop=0`、`ip_chk=0/10722` |
| 321 | 同 exp320 固件 + **Jaguar3 硬件 BlockAck responder 校验**：`rtl8822cu_dev_accept_block_ack()` 回读 `net_type=0x0102[1:0]==3`、`MACID 0x0610/0x0614==self`；校验通过后 `ADDBA ... hw_ba=1`（不写 BACAM 寄存器）；未 armed 则拒绝 ADDBA | 17.840 s / 4.923 MB/s | `total=5.37 open=5.68 open_pct=94% slots=15/15` | `read=87817184`、`commit=1 rc=0`、`usb rx_ok=11086 timeouts=0 errs=0 crc=0`；`rx_retry=3146/31933`、`tcpdiag oos=457/dup=1/drop=1`；日志 `hardware BlockAck responder verified ...` + `ADDBA ... accepted(0) ... hw_ba=1`；无回归 |
| 322 | 尝试 **RX-DMA 硬件聚合参数**：`rxagg_size 0x03→0x05`（约 20 KB）+ `urb_bytes 16→32 KB`（`RX policy agg=5/32`） | 25.050 s / 3.506 MB/s（iPhone 本轮降为 9–15 槽：`open_pct=64%`、`slots_avg=10.08`） | `total=3.82 open=5.98 open_pct=64%` | **反例**：`usb rx_ok=9873 max_len=23236`（同 open 时间 RX 线程 CPU 2.28→3.39 s 反而上升；main 2.30 s 略降），`open_MBps` 5.98 不优于 exp320 6.17/exp321 5.68；已回退 `main.c` 默认 `rx_agg_size` 与 `rtl8822cu_devourer.cpp` 的 `rxagg_size/urb_bytes` 改动 |
| **323** | **异步 bulk-IN URB 环**：`rtl8822cu_usb_wifi_rx_loop()` 8×16 KB 常驻 URB（完成回调仅标记 + 信号量，RX 线程按完成掩码顺序处理并重提交）；保持 RX 聚合默认 `0x03`/16 KB；`MelisTransport::rx_loop` 改走该环；`dcfg.rx.urbs` 默认 8 | 19.670 s / 4.465 MB/s（iPhone 9–15 槽：`open_pct=62%`、`slots_avg=9.76`） | `total=4.87 open=7.76 open_pct=62%` | open_MBps 7.76（前值 5.68–6.17）；速率分布 `0x3f/0x3e`（VHT2SS MCS9/8）；`usb rx_ok=11937 timeouts=0 errs=0 crc=0`；RX 2.50 s（2220+280）、main 2.35 s、SD 1.52 s、server 3.00 s、tcpip 0.31 s；`tsfback=1150`（多 URB 完成顺序）、`seq_ooo=67`、`tcpdiag oos=185/dup=7/drop=7`；无 RX ring 退出/崩溃 |
| **324** | 同 exp323 固件，**15 槽复测** | **13.110 s / 6.699 MB/s** | `total=7.39 open=7.85 open_pct=94% slots=15/15` | **前最佳（exp328 超越）**：`read=87817230`、`commit=1 rc=0`、rate `0x3f/0x3e`（MCS9/8）、`rx_retry=4202/31702`、`usb rx_ok=10437 max_len=15300 timeouts=0 errs=0 crc=0`；RX 2.05 s（1950+100）、main 2.26 s、SD 1.71 s、server 2.85 s、tcpip 0.32 s；`tsfback=1117`、`seq_ooo=70`、`tcpdiag oos=251/dup=0/drop=0`；确认 exp323 异步 RX 环收益（两次 `open_MBps` 7.76/7.85） |
| 325 | **TX 首测（旧 16 帧 batch 上限）**：D1s→iPhone 80 MB `IMG_4274.MOV`，串口 `asend`（peer `46:3a:ce:aa:9e:70:53951`，iPhone 已点接受） | 失败：90 s 抓包结束时仅到最后 progress `36700160/87820487`（约 0.44 MB/s），随后 iPhone 报传输失败 | 无 `[perf] summary`（TX 路径不触发 RX perf 采集） | 根因：`rtl8822cu_dev_tx_frames()` 保留旧 `count > 16` 上限，而 `main.c` `TX_BATCH_MAX=32`，每批超过 16 帧的尾部被静默丢弃并计入 `g_tx_fail`。证据：`t1 ... flsh=11328/72805/32 txfail=20674`、`tx=51447 txfail=20674`，但 `txstats submitted=25947 failed=0 inflight=0`；TCP 大量重传、`rtos` 累积 |
| **326** | **修复 8822CU TX batch 上限 16→32**（与 `TX_BATCH_MAX` 及 8852CU 一致；顶层源码与 SDK 工程 `src/` 副本同步）；重编、烧录后再测同文件 | **17.116 s / 5.085 MB/s**；upload end 18.435 s / 4.764 MB/s；`asend` 总耗时 21.360 s / 4.111 MB/s | 无 `[perf] summary`（TX 方向） | **80 MB 发送成功，iPhone 确认接收**；`/Upload status=200`、`HTTP/1.1 200 OK`、`send done res=0`、`asend done rc=0`、`elapsed_ms=21360`；15 槽（`peer ... slots149=15`）；`tx=63264 txfail=0`、`txstats submitted=21736 failed=0 inflight=0 txbars=170`、`qos=63160 plain=1 baoff=0`；发送期 `ba_holes` 271→313（`ba_holes_max=12`）；`read_ms=1180 enc_ms=16131 tls_wr_ms=9451 tls_wait_ms=5633 tls_bio_ms=6011 tls_calls=5449 tls_kb=85820 ce_ms=1227 ghash_ms=1555 sw_ms=0`；`[asend] done rc=0 Bps=4111446 MBps_x100=392` |
| 327 | **RX-DMA 聚合/URB 对齐**：8×32 KiB 异步 bulk-IN URB + `rxagg_size=0x05`（约 20 KiB）/ timeout `0x20`，与 vendor USB2.0 默认及 8852CU 一致 | 13.930 s / 6.304 MB/s（本轮 5–15 槽、`open_pct=69%`、`slots_avg=10.85`） | `total=6.89 open=9.91 open_pct=69%` | 槽位少但 `open_MBps` 7.85→9.91（+26%）；`/Upload -> HTTP/1.1 200 read=87830981 elapsed_ms=13930`、`commit=1 rc=0`；`usb rx_ok=7394 rx_bytes=99030072 max_len=23052 timeouts=0 errs=0 crc=0`；main 2010 ms、RX 1820 ms、SD 1660 ms、server 2830 ms、`idle=40%` |
| **328** | 同 exp327 固件，**复测** | **10.200 s / 8.610 MB/s** | `total=9.40 open=9.96 open_pct=94% slots_avg=14.70`（9–15 槽） | **exp328 基线**：`/Upload -> HTTP/1.1 200 read=87817389 elapsed_ms=10200`、`commit=1 rc=0`；`open_MBps` 较 exp324 7.85 **+26.9%**，主文件吞吐 6.699→8.610 MB/s（**+28.5%**）；`usb rx_ok=6524 rx_bytes=98744673 max_len=23052 timeouts=0 errs=0 crc=0`；`rx_retry=5708/31332`；平均约 7.42 数据 MPDU/PPDU（exp324 约 6.1）；main 1.68 s、RX 1.73 s、SD 1.54 s、server 2.95 s、tcpip 0.25 s、`idle=23%`；`tcpdiag oos=212/dup=9/drop=9`、`rxreorder missing=151` |
| 329 | 16×32 KiB URB + 无锁 SPSC RX 环 + `airdrop_fast_copy` | 14.140 s / 6.21 MB/s（9–15 槽） | `open_MBps=10.36` | 更多 URB/重传/CPU 上升，槽位不稳；保留 8×32 KiB 环深 |
| **330** | **8×32 KiB + 无锁 SPSC RX 环 + 跳过 ACK/BA 解析**（`dcfg.rx.skip_ack_ba=true`） | **10.070 s / 8.72 MB/s** | `total=9.58 open=10.17 open_pct=94% slots=15/15` | **保留提交**：`elapsed_ms=10070`、`read=87829519`、`commit=1 rc=0`；`usb rx_ok=6657 rx_bytes=99197778 max_len=22916`、`tcpdiag oos=131/dup=10/drop=10`；`rxretry ... ctrl=0`（原 38421）；`main tsf_ms=330`；较 exp328 文件 +1.3%，主要收益为去 per-frame `rx_mu` 与 ACK/BA 帧洪峰 |
| 331 | `rxagg_size=4` | 18.660 s / 6.21 MB/s（9/9 槽） | `open=8.98` | 退化，已回退 |
| **332** | 在 330 上增加 **RX 描述符 TSFL seqlock**（替代每 50 ms EP0 `ReadTsf()`） | 12.830 s / 6.84 MB/s（9–15 槽） | `total=7.52 open=10.04 open_pct=74% slots_avg=11.88` | **保留提交**：`main tsf_ms=330→15`；`open_MBps=10.04` 与 exp330 持平，文件耗时受本轮槽位偏低影响；释放主循环 EP0 延迟 |
| 333 | `--ack-now` 立即 TCP ACK | 发现阶段仅 `/Discover` 后停住，无 `/Ask`/上传 | — | 复现历史 ACK-now 不稳定，已回退 |
| 334/338 | `--no-bt`（不初始化 BT/BLE） | 9.050 s / 9.70 MB/s（`open=11.22`）/ 9.750 s / 9.006 MB/s（`open=10.45`） | — | 两次波动大且失去 BLE 发现/唤醒，不采用 |
| 335–337 | 上传期 BLE 暂停/HCI Reset（`airdrop_ble_stop` 等），结束恢复 | 10.020–10.130 s / 8.67–8.77 MB/s | `open=10.10–10.25` | 无可靠收益，已回退 |
| 339 | TX TCP ACK/单播改 VHT 2SS MCS7 长 GI | 13.770 s（约 6.38 MB/s，9–15 槽） | `open=7.46` | `rx_retry=12050/31503`（约 38%）严重退化，已回退 |
| 340/341 | **BT 共存自动切换**：收到数据帧时强制 Wi‑Fi-only，3 秒无数据后恢复 shared（对照 8852CU `SetBluetoothCoex`） | 340：11.180 s / 7.855 MB/s（另有一次 54.7 MB 后 HTTP 400）；341：10.460 s / 8.396 MB/s | 340：`total=8.64 open=9.24`；341：`total=9.20 open=9.77`、`retry=6196/31445`（19.7%） | `coex=0` 上传期间/结束 3 s 后恢复均生效，但重传率/吞吐无改善，已回退；日志 `out/perf/exp340_rx1.raw`、`exp341_rx1.raw` |
| 342 | RX 诊断（`[perf] rxerr` via `REG_RXERR_RPT` + `rxretry agg/single/amsdu`）；默认 RX FIFO 24 KiB / TX 256 KiB | 16.700 s（约 5.26 MB/s；9–15 槽，`open_pct=60%`，`slots_avg=9.36`） | `total=5.76 open=9.58` | 定位重传来源：`rxerr drop=4957`（RX_FULL_DROP）、`vht_err=1991/ofdm_err=1261`；`rxretry=6341/31410`（20.2%，`agg=6341 single=0 amsdu=6229`）；`open_MBps=9.58` |
| 343 | **RX FIFO 扩展模式 1**（vendor halmac 1 block：RX 24→64 KiB，TX 256→216 KiB） | 10.630 s / 8.26 MB/s（5–15 槽，`open_pct=83%`，`slots_avg=13.76`） | `total=9.06 open=10.84` | `drop=4957→541`、`vht_err=824/ofdm_err=1144`；`rx_retry=2330/31428`（7.4%）、`rxretry frames=2468/31428`（7.85%）；`commit=1 rc=0` |
| **344** | **RX FIFO 扩展模式 2**（2 blocks：RX 24→88 KiB，TX 256→192 KiB）；保留诊断 | **8.820 s / 9.957 MB/s** | `total=11.00 open=11.64 open_pct=94% slots=15/15` | **当前最佳**：`/Upload -> HTTP/1.1 200 read=87817287 elapsed_ms=8820`、`commit=1 rc=0`；`rx_retry=2085/31650`（6.6%，`rxretry frames=2239=7.1%`）；`rxerr drop=522/vht_err=1318/ofdm_err=1033`、`usb rx_ok=6096 max_len=23612 timeouts=0 errs=0 crc=0`；`idle=15%`；较 exp328 8.610 MB/s **+15.6%**、`open_MBps` **+16.9%**，重传率 18.2%→6.6%；TX FIFO 192 KiB 的 TX 回归见 exp345（通过） |
| **345** | **TX 回归**（RX FIFO 88 KiB / TX FIFO 192 KiB 固件；D1s→iPhone 80 MB，peer `92:17:8a:9a:f2:a9:8770`） | **header→last progress 15.687 s / 5.548 MB/s**；upload end 16.376 s / 5.363 MB/s；asend 总耗时 23.120 s / 3.798 MB/s | 无 `[perf] summary`（TX 方向） | **iPhone 确认接收**：`/Upload status=200`、`send done res=0`、`asend done rc=0`；`txfail=0`、`txstats submitted=25278 failed=0 inflight=0 txbars=374 qos=64872`；`tls_wr_ms=10644 tls_wait_ms=2416 ce_ms=1069 ghash_ms=1634 sw_ms=0`；较 exp326（17.116 s / 5.085 MB/s，upload end 18.435 s / 4.764 MB/s）header→last **+9.1%**、upload end **+12.6%**；`ba_rx=0` 因 `skip_ack_ba` 跳过 ACK/BA 解析（预期），TX FIFO 192 KiB 无退化 |
| **346** | **原始帧 TX 快速路径**（`rtl8822cu_dev_tx_frames()` 直接把 802.11 帧 + `TxMode*` 交给 `RtlJaguar3Device::send_raw_frames()`，去掉逐帧 radiotap `std::vector` 构造/整帧拷贝与解析；与 `build_tx_block()` 共享 `build_tx_block_fields()`，保持 QSEL/端点/3-block URB/agg/重试/功率一致；peer `da:ef:c6:85:f7:d4:8770`） | **header→last progress 13.731 s / 6.338 MB/s**；upload end 14.649 s / 5.995 MB/s；asend 总耗时 18.140 s / 4.841 MB/s | 无 `[perf] summary`（TX 方向） | **iPhone 确认接收**：`send upload end ok=1`、`send done res=0`、`asend done rc=0`；`txfail=0`、`txstats failed=0 inflight=0`；`read_ms=1508 enc_ms=12176 tls_wr_ms=8856 tls_wait_ms=2297 tls_bio_ms=5374 tls_calls=5419 tls_kb=85820 ce_ms=1245 ghash_ms=1676 sw_ms=0`；较 exp345（15.687 s / 5.548 MB/s，upload end 16.376 s / 5.363 MB/s）header→last **+14.2%**、upload end **+11.8%**；较 exp326（17.116 s / 5.085 MB/s，upload end 18.435 s / 4.764 MB/s）+24.6% / +25.8%；`ba_rx=0` 因 `skip_ack_ba`（预期） |
| **347** | **RX 回归**（exp346 原始帧 TX 快速路径固件；iPhone→D1s 80 MB） | **8.560 s / 10.260 MB/s** | `total=11.30 open=11.95 open_pct=94% slots=15/15` | `read=87831096`、`commit=1 rc=0`、`/Upload -> HTTP/1.1 200 elapsed_ms=8560`；`rx_retry=2145/31478`（6.8%）、`rxretry frames=2355/31478`（7.5%，`agg=2355 single=0 amsdu=2320`）、`rxerr drop=435/vht_err=1925/ofdm_err=946`；`storage fwrite_us=5700 ms`、`commit=1`；较 exp344（8.820 s / 9.957 MB/s，`total=11.00`、`open=11.64`）主文件 +3.0% / `open_MBps` +2.7%，RX 无退化 |
| 348 | TCP join 批量合并（更大包/更少 flush；`join_pkts=1837`，基线 4855，约 32 段/包） | 14.020 s / 6.26 MB/s | `total=6.85 open=11.00 open_pct=62% slots_avg=9.64` | `read=87817509 elapsed_ms=14020`、`commit=1 rc=0`；`rx_retry=714/31254`、`rxretry frames=846/31254`、`rxerr drop=497/vht_err=66/ofdm_err=1383`；相对 exp347 `open=11.95` 无提升，已回退 |
| 349 | 同 exp348 join 批量变体复测 | 10.970 s / 8.00 MB/s | `total=8.80 open=10.46 open_pct=84% slots_avg=13.57` | `read=87829540 elapsed_ms=10970`、`commit=1 rc=0`；`rx_retry=397/31392`、`vht_err=19`、`drop=286`；无提升，已回退 |
| 350 | 同 exp348 join（大包/少 flush）15 槽复测 | 8.710 s / 10.08 MB/s | `total=11.06 open=11.72 open_pct=94% slots=15/15` | `read=87829550 elapsed_ms=8710`、`commit=1 rc=0`；`rx_retry=879/31342`、`vht_err=15`、`drop=777`；`open=11.72` 仍略低于 exp347 11.95，无提升，已回退 |
| 351 | **RX FIFO 模式 3**（128 KiB）+ RX-DMA agg timeout `0x10` | 8.760 s / 10.03 MB/s | `total=11.09 open=11.75 open_pct=94% slots=15/15` | `read=87829746 elapsed_ms=8760`、`commit=1 rc=0`；`rx_retry=477/31649`、`vht_err=18`、`drop=512`；`RX_FULL_DROP` 未清零，`open=11.75` 无提升，已回退 |
| 352 | 上传期**立即 TCP ACK**（`lwip_tcp_ack_immediate=1`，`ack_delay=0 ack_flush=4918`） | 14.720 s / 5.97 MB/s | `total=6.54 open=11.32 open_pct=57% slots=9/9` | `read=87829599 elapsed_ms=14720`、`commit=1 rc=0`；`tx=3565 tx_coal=1492`、`rxretry frames=3981/31464`、`vht_err=3125`、`drop=161`；`open=11.32` 不优于同槽基线且重传更高，已回退 |
| 353 | **vendor thales 新版固件** `0x00120009`（替代 devourer `0x00110009`；header/size 校验通过） | 14.400 s / 6.10 MB/s | `total=6.70 open=11.61 open_pct=57% slots=9/9` | `read=87829694 elapsed_ms=14400`、`commit=1 rc=0`；`rx_retry=3197/31529`、`rxretry frames=3371/31529`、`vht_err=2006`、`drop=247`；相对同槽基线范围无明确提升，已回退 |
| 354 | **MIF 能力声明**：VHT Max MPDU 3895→11454、VHT 80 MHz 位、HT Max A-MSDU 7935 | 上传中断返回 HTTP 400：`read=60037881 elapsed_ms=7180`（7.18 s） | `total=9.28 open=11.69 open_pct=79% slots_avg=12.42` | 仍为 **2 子帧/A-MSDU**（`brx subs=42255 / amsdu=21128 = 2.000`），iPhone 未受该字段影响；上传 60 MB 处异常中止（iPhone 等待中），已回退 |
| 355 | **EFUSE crystal cap → `0x1040`**（vendor/Linux parity：`0x110/0x111` 优先，回退 `0xB9`，默认 `0x40`） | 15.000 s / 5.85 MB/s | `total=6.46 open=10.96 open_pct=59% slots_avg=9.40` | `read=87817386 elapsed_ms=15000`、`commit=1 rc=0`；`rx_retry=3372/31680`、`rxretry frames=3553/31680`、`vht_err=2515/ofdm_err=1102/drop=348`；`open=10.96` 无提升，后随 exp356 一并回退 |
| 356 | exp355 + **闭环 CFO tracking**（`dcfg.tuning.cfo_track=true`，2 s tick 写 `0x1040`）+ 驱动 Info 日志 | **板端挂死**：上传到 `37753128` B / `read_ms=5760` 后无日志 | 无 `[perf] summary`（5 s 样本 `rx=+11701/35783062B`、`retry=379/11883`） | 上传约 5.8 s 时板端串口/USB 完全失联（>20 s 无输出），需断电复位；回退全部改动 |
| 357 | **RXPSF 低功耗/无效帧过滤初始化**（RXGCK thresholds `0x0550` + RXPSF_CTRL/type/ERRTHR=7，vendor/Linux parity） | **板端挂死**：上传到 `29363455` B / `read_ms=3190` 后无日志 | 无 `[perf] summary` | 上传约 3.2 s 时板端串口/USB 失联，需断电复位；已回退，工作树恢复基线 `0af2ee4` |


- **异步 bulk-OUT 实现要点**：`drivers/rtl8822cu/port/rtl8822cu_usb_melis.[ch]` 新增 `rtl8822cu_usb_wifi_bulk_out_async()` / `rtl8822cu_usb_wifi_tx_ring_stats()`：16×64 KiB 对齐缓冲与 URB 固定环，提交前回收完成槽，完成失败/端点 wedge 时取消同端点 in-flight URB + `clear_halt()` 恢复；`drivers/rtl8822cu/rtl8822cu_devourer.cpp` 的 `MelisTransport::tx_async()` 改走该环并暴露 `tx_async_self_reaping()`，`tx_stats()` 汇总环内 in-flight/完成失败；同时将 RX worker 的同步 `usb_bulk_msg` 超时 500→5000 ms，避免空闲/启动阶段频繁走 EHCI unlink 路径。
- **Jaguar3 热路径接入**：原 `RtlJaguar3Device::send_built_block/send_one/send_packets` 即使配置了 `tx_async` 也默认走 `bulk_send_data_sync_ep()`（`_cfg.tx.ep`/`AIRDROP_TX_ASYNC` 门控），因此新增 `ITransport::tx_async_self_reaping()`（`Transport.h`，默认 false）、`RtlAdapter` 转发，并在这三处在 self-reaping 时用 `tx_ep_for_descriptor()` 选定的端点调用 `bulk_send_data_async_ep()`；保留原有 `airdrop_async_tx()` 分支和 `tx_sync`（固件下载/保留页写入仍同步）不变。
- **死机/崩溃观察**：在 exp318 固件前（仅加异步环但热路径仍同步 TX）两次刷机启动后立即收到 iPhone ADDBA 后发生 `EXC_LOAD_PAGE_FAULT`，backtrace 为 `start_unlink_async -> ehci_urb_dequeue -> unlink1 -> hcd_ops_unlink_urb -> usb_start_wait_urb -> _usb_internal_bulk_msg`（main 线程同步 bulk-OUT 超时 unlink，历史 exp106 同类）；将 Jaguar3 TX 热路径接入自回收异步环并加长 RX bulk-IN 超时后，exp318/319/320 及多次启动未再复现。
- **A/B 结论**：异步 TX 版两次成功样本总吞吐/耗时（exp318 4.873 MB/s、exp320 5.329 MB/s）优于 exp317 同步基线（4.653 MB/s），main/RX CPU 与 `tx_us`/`tap_us` 明确下降，且消除同步 bulk-OUT unlink 风险；`open_MBps` 两次为 5.64/6.17 略低于 exp317 单次 6.44（样本少且 exp317 为 5/15 混合槽），后续需更多 9/5 槽与同槽位对照确认。
- **硬件 BlockAck / BA CAM 核对（2026-12-26，参照 OpenIPC/devourer）**：`docs/aggregation.md`、`src/AckResponder.h`、`src/AdapterCaps.h` 与最新 `jaguar3/RtlJaguar3Device.cpp` 明确说明：Jaguar3（含 8822C）上 `SetAckResponder` 使用的 MACID（0x0610/0x0614）+ net_type（0x0102=AP）门控**同时就是硬件 BlockAck responder**，会对收到的 A-MPDU 自动回压缩 BlockAck，无需 ADDBA session state/BA CAM 表项；最新 devourer 只新增 `AdapterCaps::blockack_rx_ok = true`，没有写 `REG_BACAMCMD/CONTENT`。`docs/kestrel-ack-responder.md` 还记录在 8852C 上额外武装 vendor BA CAM scoreboard 与仅 responder 相比无可测差异。因此本轮未对 8822C 盲写 BACAM 寄存器，而是把 `blockack_rx_ok` 能力标志同步进本地 devourer，并在 8822CU 的 ADDBA 路径显式回读验证 responder 门控（`rtl8822cu_dev_accept_block_ack()`）：校验失败则拒绝 ADDBA，成功则日志 `hardware BlockAck responder verified ...` 与 `ADDBA ... hw_ba=1`。exp321 实测全套 80 MB 上传无回归。
- **RX 聚合参数反例（exp322）**：按 devourer `docs/performance-tuning.md` 将 Jaguar3 `REG_RXDMA_AGG_PG_TH` size 0x03→0x05（约 20 KB）并把 URB 16→32 KB 后，USB 读次数仅 11086→9873（同字节量），`max_len=23236`，但同 open 时间 RX 线程 CPU 2.28→3.39 s、`open_MBps=5.98` 无改善；已回退，保持默认 `rxagg_size=0x03` / URB 16 KB。
- **RX 异步 bulk-IN 环实现（exp323）**：在 `drivers/rtl8822cu/port/rtl8822cu_usb_melis.[ch]` 新增 `rtl8822cu_usb_wifi_rx_loop()`：8 个 16 KiB 64 B 对齐缓冲/URB 常驻 bulk-IN，完成回调（EHCI IRQ）只保存 status/actual、置完成位并释放信号量；RX 线程按 `done_mask` 低位顺序逐个分发并重提交；停止时 kill 全部 URB 并等待 giveback 后释放（超时则泄漏缓冲避免 UAF）。`rtl8822cu_devourer.cpp` 的 `MelisTransport::rx_loop()` 改用该环，`dcfg.rx.urbs` 默认 8（`--rx-workers 1` 不再限制为单同步读）。保持聚合 0x03/16 KB（聚合 ≤ URB 大小）；多 URB 完成顺序会带来 `tsfback=1150`（8852CU 同类异步环也有），主机 `awdl_rx_reorder` 能处理（`seq_ooo=67`、`tcpdiag oos=185`）。
- **TX batch 上限修复与 exp325/326**：`apps/airdropd/src/main.c` 的 TX batch 已为 `TX_BATCH_MAX=32`（8852CU 上限 32），但 8822CU 的 `rtl8822cu_dev_tx_frames()` 仍保留旧的 `if (count > 16) count = 16;`，`bridge_tx_flush()` 传入 32 帧时只提交前 16 帧并将余下帧计为 `g_tx_fail`；因此 exp325 日志出现 `txfail=20674` 而 devourer `txstats failed=0`，TCP 因静默丢帧剧烈重传，90 s 仅到 36.7 MB 后失败。修复为 `if (count > 32) count = 32;`（与 `TX_BATCH_MAX` 一致，顶层与 SDK 副本同步），重编烧录后 exp326 在相同 peer/端口下 21.360 s 完成 80 MB（iPhone 确认收到），`txfail=0`、`txstats failed=0`，15 槽；发送期 `ba_holes` 271→313（max 12）而 8852CU exp297 为 0，`tls_wr_ms=9451`/`tls_wait_ms=5633` 明显高于 exp297（`tls_wait_ms=1321`），仍待针对 TX 路径与 BA/节奏继续优化。
- **RX-DMA 聚合/URB 对齐（exp327/328）**：`drivers/rtl8822cu/rtl8822cu_devourer.cpp` 将 8822CU 默认 RX policy 设为 `rxagg_size=5`（约 20 KiB；vendor USB2.0/HALMAC 默认）并设置 `dcfg.rx.urb_bytes=32768`，与 8852CU 的 8×32 KiB 异步 bulk-IN 环一致；`rxagg_timeout` 保持默认 0x20（32）。16 KiB URB 会把 >16 KiB 聚合截断/跨 URB 破坏 `next_offset` 解析，因此两者必须成对调整；旧同步 RX 路径上的 exp322 尝试不适用于当前异步环。实测 `usb rx_ok` 10437→6524、`max_len` 15300→23052、RX CPU 2.05→1.73 s、main 2.26→1.68 s；exp327（5–15 槽、`open_pct=69%`）`open_MBps=9.91`，exp328（9–15 槽、`slots_avg=14.70`、`open_pct=94%`）**10.200 s / 8.610 MB/s**（`open_MBps=9.96`），较 exp324 主文件 +28.5%、`open_MBps` +26.9%。
- **无锁 SPSC RX 环 + 跳过 ACK/BA + TSFL seqlock（exp330/332，已提交）**：`drivers/rtl8822cu/port/melis_rx_ring.h` 对齐 8852CU 的无锁 SPSC 实现（`head_/tail_` 单调计数、release/acquire 发布，满时丢最新帧，槽内用 `airdrop_fast_copy`）；`drivers/rtl8822cu/rtl8822cu_devourer.cpp` 的 `enqueue_rx`/`dev_poll` 去掉每帧 `rx_mu` 加锁，poll 统计改为每批汇总；`third_party/devourer/src/DeviceConfig.h` 新增 `rx.skip_ack_ba`，`jaguar3/RtlJaguar3Device.cpp` 在报文解析循环跳过非 C2H 的 `0x94`/`0xd4` ACK/BA 帧（8822CU 开启，`dcfg.rx.skip_ack_ba=true`），exp330 `rxretry ... ctrl=0`（原 38421）、15 槽 **10.070 s / 8.72 MB/s**（`total=9.58`、`open=10.17`）；在 330 之上的 RX 描述符 1 MHz TSF seqlock（`rx_tsf_seq` + `last_rx_tsfl/last_rx_host_us`，RX 入队后发布）替代 `raw_get_tsf()` 每 50 ms EP0 `ReadTsf()`，保留首帧前 EP0 回退缓存，exp332 `main tsf_ms=330→15`、`open_MBps=10.04`。
- **BT 共存/RX 稳定性反例（exp329/331/333–341）**：16×32 KiB URB 加无锁环（exp329）、`rxagg_size=4`（exp331）、`--ack-now`（exp333）、上传期 BLE 停止/HCI Reset（exp335–337）、TX 单播改 VHT 2SS MCS7 长 GI（exp339）均无收益或退化；`--no-bt`（exp334/338）虽偶发更快（9.05–9.75 s）但波动大且失去 BLE 发现/唤醒；对照 8852CU 实现的 BT grant 自动切换（exp340/341，传输时 GNT_BT=SW-low/Wi‑Fi-only，空闲 3 s 恢复 HW-PTA/shared）确认切换生效（`coex=0`/恢复日志），但 18–20% 空口重传未下降、耗时未改善，已回退。
- **RX_FULL_DROP 定位与 RX FIFO 扩展（exp342–344，已提交）**：新增 `[perf] rxerr`（`RtlJaguar3Device::ReadRxErrStats()` 读 `REG_RXERR_RPT` 0x0664 的 CCK/OFDM/HT/VHT OK/FAIL、FA、RX_FULL_DROP 16 位计数）与 `[perf] rxretry agg/single/amsdu` 拆分，确认 8822CU 空口重传的主因之一是 **MAC RX FIFO 满丢帧**：默认 RX FIFO 仅 24 KiB（TX 256 KiB），在 32 KiB URB + 20 KiB RX-DMA 聚合下 exp342 `drop=4957`、`rxretry=6341/31410`（20.2%）。按 vendor halmac `HALMAC_RX_FIFO_EXPANDING_MODE_*` 在 `third_party/devourer/src/jaguar3/HalmacJaguar3MacInit.cpp` 同步重算 TX page/H2C/RXFF_BNDY：模式 1（RX 64 KiB/TX 216 KiB）exp343 `drop=541`、重传 7.85%、`open_MBps=10.84`；模式 2（RX 88 KiB/TX 192 KiB）exp344 **8.820 s / 9.957 MB/s**（`total=11.00`、`open=11.64`、15/15 槽）、`rx_retry=2085/31650`（6.6%）、`drop=522`。诊断 API `rtl8822cu_dev_rx_err_stats()` 仅在 perf begin/finish 调用，不影响热路径。
- **TX 原始帧快速路径（exp346/347，已提交）**：`drivers/rtl8822cu/rtl8822cu_devourer.cpp` 的 `rtl8822cu_dev_tx_frames()` 不再为每帧调用 `build_stream_radiotap()` 构造 radiotap `std::vector` 并整帧拷贝，而是把原始 802.11 帧与 `TxMode*`（数据帧用 `data_tx_mode`，其余用 `tx_mode`）交给 `RtlJaguar3Device::send_raw_frames()`；`third_party/devourer/src/jaguar3/RtlJaguar3Device.[ch]` 将 `build_tx_block()` 的 radiotap 解析与描述符/帧构建拆成共享的 `build_tx_block_fields()`，raw 路径直接复用同一 TXDMA block builder、QSEL/端点路由、3-block URB 聚合、功率选择与 CCX TX report tag（`NextTxReportTag` 仍在调用侧打标）。exp346 header→last **13.731 s / 6.338 MB/s**、upload end **14.649 s / 5.995 MB/s**（exp345 15.687 s / 5.548 MB/s、16.376 s / 5.363 MB/s，**+14.2% / +11.8%**），`txfail=0`、`txstats failed=0 inflight=0`、iPhone 确认接收；exp347 RX 回归 **8.560 s / 10.260 MB/s**（`total_MBps=11.30`、`open_MBps=11.95`、15/15 槽、`rx_retry=2145/31478`、`rxerr drop=435`）无退化。
- **当前限制**：RX FIFO 88 KiB/TX 192 KiB + 异步 bulk-IN 8×32 KiB + agg 0x05 + 无锁 SPSC/跳过 ACK/BA/TSFL seqlock（exp344，已提交）使 8822CU RX 达到 **8.820 s / 9.957 MB/s**（`total_MBps=11.00`、`open_MBps=11.64`、15/15 槽，`rx_retry=2085/31650` 6.6%，`rxerr drop=522`），exp346 固件回归 exp347 **8.560 s / 10.260 MB/s**（`total=11.30`、`open=11.95`、`rx_retry=2145/31478` 6.8%、`drop=435`）确认 RX 无退化；较 exp328（10.200 s / 8.610 MB/s、`open=9.96`、`rx_retry` 18.2%）主文件 **+15.6%**、`open_MBps` **+16.9%**；与 8852CU exp315（7.970 s / 11.020 MB/s、`open=12.87`）仍差约 10%（open 差约 9.6%）。剩余重传约 7%（`vht_err/ofdm_err/drop` 仍有残余）可继续优化。TX 经 exp346 原始帧 TX 快速路径（已提交）header→last **13.731 s / 6.338 MB/s**、upload end **14.649 s / 5.995 MB/s**，较 exp345 **+14.2% / +11.8%**、较 exp326 **+24.6% / +25.8%**，`txfail=0`、iPhone 确认接收；与 8852CU exp297（12.557 s / 6.931 MB/s、upload end 6.405 MB/s）仍差约 9% / 6%（剩余 TX CPU 大头为 TLS/加密：`enc_ms=12176`，其中 `tls_wr_ms=8856`、`tls_wait_ms=2297`；`ce_ms=1245`、`ghash_ms=1676`）。9/5 槽与 100 MB×5 稳定验收仍待做。

- **vendor/Linux 驱动对比与 RX 开口吞吐实验（exp348–357，全部未保留/已回退）**：对比 Linux rtw88 与 vendor thales：`MacInit` 的 RXFLTMAP/RXDMA_MODE/USB burst/RX agg 5/0x20 已一致；差异集中在 **vendor 新版 FW（0x00120009 vs devourer 0x00110009）**、**MIF VHT/HT Max MPDU/A-MSDU 能力**、**EFUSE crystal-cap 写入 0x1040 + 闭环 CFO tracking**、**RXPSF 低功耗/无效帧过滤初始化**。实测 exp353（vendor FW）`open=11.61` 无明确收益；exp354 MIF 提升 Max MPDU 后 `subs/amsdu` 仍恒为 2.000（iPhone 忽略该声明）且上传在 60 MB 中止 HTTP 400；exp355 静态 crystal cap `open=10.96` 无提升；exp356/357 分别叠加闭环 CFO tracking 与 RXPSF 初始化后，在 80 MB 上传中途（37.8 MB/5.8 s、29.4 MB/3.2 s）板端串口/USB 失联、需冷复位，均已回退。此前 exp348–352（TCP join 大包/少 flush、立即 ACK、RX FIFO mode3 128 KiB + agg timeout 0x10）亦无明确收益。结论：当前 RX `open_MBps` 稳定平台为 **11–12 MB/s**（exp347/350/351/353/354/355 为 10.96–11.95），总耗时主要受 iPhone AWDL 时隙（15/9/5 槽）与发送节奏支配；host/TCP 与上述 MAC/PHY/固件小改动未打破该平台。源码已回到基线 **`0af2ee4`**（基线镜像已重编，板端需冷复位后刷回）；后续实验应避免在高速 RX 期间从 RX 线程写 `0x1040`/RF 模拟寄存器或启用未验证的 RXPSF 过滤，若板端失联先断电复位再用基线镜像刷回。

**保留改动**：
- `apps/airdropd/src/main.c`（统一 ADDBA 路径：Jaguar3 通过 `rtl8822cu_dev_accept_block_ack()` 校验硬件 BlockAck responder 后接受 ADDBA；日志新增 `hw_ba=%d repeat=%d`；SDK 工程 `src/main.c` 同步）。
- `drivers/rtl8822cu/rtl8822cu_devourer.[ch]`（Jaguar3 硬件 BlockAck responder 回读校验 API，无 BACAM 写；SDK 工程 `src/` 同步）、`third_party/devourer/src/AdapterCaps.h` + `jaguar3/RtlJaguar3Device.cpp`（`blockack_rx_ok=true` 能力标志；SDK 工程 `src/devourer/src/` 同步）。
- `drivers/rtl8822cu/port/rtl8822cu_usb_melis.[ch]` + `rtl8822cu_devourer.cpp`（8×16 KiB 异步 bulk-IN URB 环；SDK 工程 `src/` 同步；exp323）。
- `drivers/rtl8822cu/rtl8822cu_devourer.cpp`（`rtl8822cu_dev_tx_frames()` TX batch 上限 16→32，与 `apps/airdropd/src/main.c` `TX_BATCH_MAX=32` 一致，修复 exp325 静默丢帧；SDK 工程 `src/` 同名文件同步；exp326 验证）。
- `drivers/rtl8822cu/rtl8822cu_devourer.cpp`（RX-DMA `rxagg_size=5` + `dcfg.rx.urb_bytes=32768`，匹配 vendor USB2.0 与 8852CU 的 32 KiB URB/约 20 KiB 聚合；SDK 工程 `src/` 同名文件同步；exp327/328 验证）。
- `drivers/rtl8822cu/port/melis_rx_ring.h`（无锁 SPSC RX 环，与 8852CU 一致，满时丢最新帧；`airdrop_fast_copy` 已在 `components/airdrop/include/airdrop_fast_copy.h`；SDK 工程通过 `-I.../drivers/rtl8822cu/port` 引用顶层头文件）。
- `drivers/rtl8822cu/rtl8822cu_devourer.cpp`（去 per-frame `rx_mu`、poll 统计批量化、`dcfg.rx.skip_ack_ba=true`、RX 描述符 TSFL seqlock 与 `raw_get_tsf()` 快速路径；SDK 工程 `src/` 同步；exp330/332）。
- `third_party/devourer/src/DeviceConfig.h` + `jaguar3/RtlJaguar3Device.cpp`（新增 `rx.skip_ack_ba` 并在解析循环跳过 `0x94`/`0xd4` 控制帧；SDK 工程 `src/devourer/src/` 同名文件同步；exp330）。
- `third_party/devourer/src/jaguar3/HalmacJaguar3MacInit.cpp`（RX FIFO 扩展模式 2：RX 88 KiB/TX 192 KiB，同步重算 TX page/H2C/RXFF_BNDY；SDK 工程 `src/devourer/src/` 同名文件同步；exp343/344 验证）。
- `third_party/devourer/src/jaguar3/RtlJaguar3Device.[ch]` + `drivers/rtl8822cu/rtl8822cu_devourer.[ch]` + `apps/airdropd/src/main.c`（`[perf] rxerr` via `REG_RXERR_RPT`、`rxretry agg/single/amsdu` 诊断；SDK 工程 `src/` 与 `src/devourer/src/` 同步；exp342–344）。
- `third_party/devourer/src/jaguar3/RtlJaguar3Device.[ch]` + `drivers/rtl8822cu/rtl8822cu_devourer.cpp`（新增 8822CU 原始帧 TX 快速路径 `send_raw_frames()` 与共享 `build_tx_block_fields()`，绕过逐帧 radiotap 构造/解析与 vector 分配/拷贝；SDK 工程 `src/` 与 `src/devourer/src/` 同步；exp346/347 验证）。
- `apps/airdropd/src/main.c`（仅构建/诊断兼容性，不改协议行为；SDK 工程 `src/main.c` 同步）。
- `drivers/rtl8822cu/port/rtl8822cu_usb_melis.[ch]`、`drivers/rtl8822cu/rtl8822cu_devourer.cpp`（异步 bulk-OUT 环 + RX 超时；SDK 工程 `src/` 同名文件同步）。
- `third_party/devourer/src/{Transport.h,RtlAdapter.h,jaguar3/RtlJaguar3Device.cpp}`（`tx_async_self_reaping()` 接口与 Jaguar3 TX 路由；SDK 工程 `src/devourer/src/` 同名文件同步）。
- 未改动 8852CU 的 Kestrel TX/RX 路径、`Transport.h` 新虚函数默认返回 false、RX/TX BA/调度/MIF/优先级/`-O2` 约束。

## 2. 测量口径、约束与验收

### 2.1 测试口径

| 项 | RX（iPhone → D1s） | TX（D1s → iPhone） |
|---|---|---|
| 文件 | `/mnt/E/airdrop/IMG_4274.MOV`，87,820,487 B | 同左（10 MiB 对照：`send10m.bin`，10,485,760 B） |
| 主时间 | `/Upload -> HTTP/1.1 200 ... elapsed_ms`（从首个请求读开始到最终响应） | `/Upload header`（`/Ask` 200 并发出 Upload 头）→ 最后一条 `send progress`（87,031,808 B） |
| 端到端补充 | `read=` 字节、`commit=1 rc=0`、文件与 AppleDouble `._` 条目 | `upload end`（含尾部剩余数据与 200 响应） |
| 主吞吐 | 87,820,487 B / elapsed_ms（十进制 MB/s） | 87,031,808 B / last progress 时间；另报全文件 / upload end |
| 开窗口径 | `[perf] summary`：`total_MBps`（802.11 数据字节/总时长）、`open_MBps`（开窗内速率） | `open_MBps`、`slots_avg`、`ba_holes`、`tcptx`、`perf tasks` |
| 判定 | HTTP 200、iPhone 显示已发送、正式文件无 `.part`、`commit=1 rc=0` | 同左；另核对 `ba_holes`、`rtos`、`fr`、`dupacks`、`tls_wait_ms` |

- 吞吐一律用十进制 MB/s（1 MB = 1,000,000 B）。耗时去掉用户点击“接受”前的等待。
- 单次样本不足以比较版本：iPhone 可在 15/9/5/3 槽之间自行切换（见 §2.2），且同配置重传率会有波动。比较时同时记录 `open_pct`、`slots_avg`、`rx_retry`、任务 CPU 与 loss/BA 计数。
- 长测与验收按 §2.3；日志字段含义与诊断开关见 §2.4。

### 2.2 硬件、协议与单核 CPU 约束

- **吞吐受最慢层限制，且 D1s 为单核。** 多线程只能重叠 I/O 等待，不能并行消耗多核算力；以实测频率 F 计，10 MB/s 时全链路总预算仅 F/10⁷ cycles/B（1 GHz 时约 100 cycles/B，包含 lwIP/TLS/GCM/USB/驱动/存储全部 CPU）。
- **AWDL 时隙由 iPhone 决定。** 实验 88/89 证明镜像 TLV18 或声明 D1s 为 root 都不能强制 iPhone 保持高占空比，D1s 只能跟随并提高窗内效率；文档与日志必须按 15/9/5/3 槽分组。名义占空比与 10 MB/s 所需窗内速率：

| 同信道槽数 | 名义占空比 | 整段 10 MB/s 所需窗内净速率 |
|---|---:|---:|
| 15/16 | 93.75% | 10.7 MB/s |
| 9/16 | 56.25% | 17.8 MB/s |
| 5/16 | 31.25% | 32.0 MB/s |
| 3/16 | 18.75% | 53.3 MB/s |

- **TCP 接收窗口（RX）**：当前固件 `RT_LWIP_TCP_WND=1460*2800=4,088,000 B`、`TCP_RCV_SCALE=6`；exp302/304 `tcpwnd avg≈3.8 MB`。吞吐上限可按 `在途字节 / 有效 ACK RTT` 粗估；9/16 槽下要维持 10 MB/s，需要窗口覆盖跨时隙 RTT。发送缓冲 `RT_LWIP_TCP_SND_BUF=1460*1400` 保持不变，避免影响 TX。
- **SD 写路径**：当前异步 SD 环 `64 × 256 KiB = 16 MiB`（仅 RX 写路径），`drop_sd` 优先级 20；exp300–304 `wait_ms=0`、`fwrite_us≈6.2 s`（约 14 MB/s 持续写），`drain_us≈20 ms`。TX 读文件走 POSIX 256 KiB 对齐缓冲，不经过该环。
- **USB**：实机 USB 2.0 High-Speed（480 Mbit/s 标称）。RX 使用异步 bulk-IN URB ring（128×16 KiB 固定槽内无锁环，exp303 起 SPSC）；TX 使用 16 槽异步 bulk-OUT URB（exp295 起 64 KiB/32 块）。小包/逐帧同步等待会造成单核 CPU 饱和，需批量提交通知。
- **CPU 分布（exp304，80 MB RX）**：server 3.82 s（GHASH 2.07 s + CE 1.26 s）、main 1.96 s（bridge 0.72 s、flush 0.27 s、tap 0.24 s）、RX 1.75 s、SD 1.38 s、tcpip 0.26 s、idle 8%。这说明继续提升 RX 要优先削减 GHASH/CE 与 main/RX 拷贝/解析开销。
- **历史回退红线**：exp178/181/185/192 的较大 pbuf/SD 池/阈值配置会触发 TLS 握手阶段 slab page fault；exp160 的 30 ms 重排、exp162/167 的 `--ack-now`、exp178/185 的大池配置均作为反例保留，不要重新启用而不复测。

### 2.3 测试流程与验收标准

1. 固定 iPhone/系统版本/距离/干扰环境/SD 卡/固件指纹；每轮只改一个变量。至少测 100 MB 不可压缩单文件 5 次（覆盖首次写与同名覆盖），按 6/44/149、带宽和有效时隙分组；记录中位数、最慢值与失败次数，不只取峰值。
2. **RX 主指标**：同组 5 次全部成功，主文件净字节 / 从 `/Upload` 请求起至文件关闭改名并写出最终响应的时间，中位数 ≥10 MB/s。**TX 主指标**：同组 5 次全部成功，`header → last progress` 中位数 ≥10 MB/s，同时记录 `upload end`。另报稳态、开窗内速率、点击至已发送耗时与最终响应到对端关闭的间隔。
3. 每次同时核实 iPhone 已发送、HTTP 200、正式文件、无残留 `.part`，并与实际发送资源比对 SHA-256（排除 iOS 自动转码差异）。验证取消、写满、同名覆盖、连续多次传输；出现损坏、假成功、崩溃或堆持续增长就停止提速并回退。
4. 固定流程：iOS 解锁并打开 AirDrop 面板，保持亮屏；串口抓取日志；执行 RX 上传或 TX 发送；从日志提取 `/Upload`、`[storage]`、`[perf] summary`、`[perf] main`、`[perf] gcrypto`、`[perf] tasks`、`[airdropd]` 计数器。详细命令见 [DEBUG.md](../DEBUG.md)。
5. 阶段性门槛：1 → 3 → 5 → 10 MB/s；不承诺所有 iPhone、时隙与 SD 卡都能达到 10 MB/s，低占空比下需单独报告可达条件。

### 2.4 诊断字段与开关速查

| 来源 | 字段 | 含义 |
|---|---|---|
| `[perf] summary` | `dur_ms/open_ms/open_pct/sched_pct/ext_ms` | 总时长、有效开窗、调度占比、RX 延展 |
| `[perf] summary` | `slots_min/slots_max/slots_avg` | iPhone TLV18 时隙数统计（15/9/5/3） |
| `[perf] summary` | `total_MBps/open_MBps` | 802.11 数据字节总吞吐 / 开窗内吞吐 |
| `[perf] summary` | `rx_retry`、`rxagg paggr/ppdus/maxrun/amsdu`、`rxreorder recv/delivered/timeouts/missing/late` | 重传、聚合与重排缺口 |
| `[perf] summary` | `rxq_wait_avg/max`、`tcpwnd`、`txstats`、`brx join_*` | RX 环等待、TCP 窗口、USB TX 统计、TCP join 合并 |
| `[perf] main` | `tsf_ms/sched_ms/flush_ms/reorder_ms/mdns_ms/airdrop_ms/webui_ms` | main 线程子项墙钟耗时（upload 结束时打印一次） |
| `[perf] gcrypto` | `ghash_ms/ce_ms/sw_ms/ceb_ms/cef_ms/ce_ip/ip_chk/ce_bytes/sw_bytes/updates` | GCM 解密/加密的 CPU GHASH 与 CE AES-CTR 时间、CE begin/finish 拆分、direct 解密字节与抽样校验 |
| `[perf] ced` | `cfg/iv/csrc/cdst/ctask/start/wait/inv/tail/calls` | CE 驱动内部细分：任务配置、IV/CNT、源/目的 cache 维护、启动、忙等、完成 invalidate 等（内核计时，含抢占；用于定位） |
| `[perf] tasks` | `server/main/RX/drop_sd/tcpip/idle` | RT-Thread 任务 CPU 与空闲占比 |
| `[storage]` | `bytes/calls/fwrite_us/max_us/drain_us/close_rename_us/fat_writes/fat_sectors/wait_ms/copy_ms/commit/rc` | 落盘字节、写卡耗时、等待/拷贝、FAT 与提交结果 |
| `[airdropd]` | `tcptx`、`txstats`、`brx`、`rxreorder`、`rx_open/rx_closed/slots`、`rxseg` | lwIP TCP/BA/桥接/重排/时隙诊断 |

- 当前板端默认参数（`apps/airdropd/src/airdrop_run.cpp`）：`--diag --rx-workers 1 --rx-reorder-timeout-ms 5 --channel 149 --width 80 --tx-ampdu`。
- `main.c` 提供的诊断开关：`--no-rxba`、`--no-amsdu`、`--ack-now`、`--ack-interval-us`、`--rx-workers N`、`--rx-agg-size N`、`--rx-agg-timeout N`、`--rx-reorder-timeout-ms N`、`--no-rxreorder`、`--tx-ampdu`、`--tx-report N`、`--force-master`、`--pin-channel`、`--channel/--width`、`--loopback-bench N`、`--dump-rx`、`--no-bridge`、`--no-radio`、`--no-bt`、`--retry`、`--rate` 等；仅用于 A/B 诊断，改动前后必须记录配置。
- 串口原生日志字段仍会打印 `[rtl_usb]`、`[wifi]`、`[airdropd]`、`[opendrop]`、`[lwip]`、`[ce]`、`[recover]` 等标签，排查入口见 DEBUG。

## 3. 历史调研：nekodrop 与早期方案（历史资料，不代表当前实现）

> 本节保留立项/早期阶段的 nekodrop 调研与 RTL8822CU vendor 路线讨论，描述的不是当前默认实现（当前为 RTL8852CU + devourer + Melis lwIP）。当前实现见 [04-airdrop.md](04-airdrop.md)；本节只用于查阅参考思路与许可注意事项。

以下描述包含其他芯片及早期 vendor 路线，不能当作当前 D1s 实测。当前使用 devourer + Melis lwIP，已能协商 ADDBA、通过 mbedTLS 接收并落盘。

> 参考：[zheznanohana/nekodrop](https://github.com/zheznanohana/nekodrop)（GPL-2.0）
> 本地：`third_party/nekodrop/`
> 重点：`docs/HOW-IT-WORKS.md`、`docs/TESTING.md`、`docs/MT7922.md`、`docs/RTL8922AE.md`

### 为什么 AirDrop 默认很慢

1. **AWDL 是时隙协议**：节点按 Availability Window (AW) 跳信道。iPhone 可能只给你
   16 个时隙中的 4 个（25%），甚至更少；有效带宽直接按比例缩水。
2. **半双工 + 跳信道 RTT 高**：TCP 窗口/慢启动在 20–100 ms 级 RTT 下被限制。
3. **默认没有聚合**：没有 Block Ack / A-MPDU 时，每个时隙只能发几帧。
   nekodrop 记录非聚合 PC→iPhone 仅 ~280 KB/s。
4. **单线程拷贝/小缓冲**：用户态 ring、TAP 写入、socket buffer 都会成为瓶颈。

### nekodrop 的关键手段（按收益排序）

#### 1. RX Block Ack + 重排序缓冲（接收方向最大杠杆）

- 接受对端 `ADDBA Request` 时设置 **`amsdu = 0`**，启用硬件 RX BlockAck，
  避免 A-MSDU 导致的丢包。
- 主机侧实现 **64 帧窗口的重排序缓冲**（`rx_ba_reorder`），处理乱序、BAR、
  20 ms 信道空档超时。
- 实测 MT7922：iPhone→PC 从 ~1 MB/s 提升到 **15–41 MB/s**。

#### 2. TX A-MPDU + TX Block Ack（发送方向最大杠杆）

- 发起 `ADDBA`，建立 TX BA session；按 TID 聚合。
- 结合 **VHT80 / HE80** 与 **MTU 1500**。
- nekodrop 实测：非聚合 PC→iPhone ~280 KB/s；开启 TX A-MPDU 后
  单次突发 6.78 MB / ~4 s（~1.7 MB/s），继续调 MCS/AMSDU 可达 **20–50 MB/s**。

#### 3. 带宽/帧长

- 5 GHz + 80 MHz（VHT80/HE80）优先；2.4 GHz 在拥塞时明显更差。
- MTU 1500；避免把 AWDL 小 MTU 留给 TCP。

#### 4. 缓冲与数据面

- 放大 TCP 收发缓冲（Windows 默认 ~64 KiB 会把跨时隙吞吐限制在 ~0.55 MB/s）。
- 大 ring（nekodrop 用 8 MiB Wintun ring）+ **双异步 writer**，避免单线程拷贝。
- 启用 GRO/TSO 类聚合（视平台）。
- 一次拷贝/零拷贝 DMA，避免每帧分配。

#### 5. 时隙与共存调度

- 尽量让 AWDL 与 Wi-Fi STA 同信道，减少跳频空档。
- iOS 在传输初期可能给 16/16 时隙，随后回落到 4/16；吞吐曲线会阶段性下降，
  这是协议行为，不是丢包。
- 速率控制（MCS）+ EDCA TXOP 调优。

#### 6. 传输后 BLE 重触发

- 大文件传完后重新发 BLE 广播，让 iPhone 重新出现/保持可发现。

### nekodrop Realtek 提速提交分析（2026-12）

本地快照的 git 历史被压成单 commit，以下通过上游仓库历史核对：

| 提交 / PR | 日期 | 内容 | 实测 |
|-----------|------|------|------|
| `13ec38f` (#256) | 2026-12-02 | **RTL8922AE Block Ack 提速**：TX BA（ADDBA/QoS/A-MPDU）、bulk 速率控制、RX BA CAM v1 + 64 帧重排；`TxReleaseTracker` 使用 64 槽 TX release ring | Win→iPhone 0.4→**22–26.8 MB/s**；iPhone→Win 4.5→**33.1 MB/s** |
| `33e5810` (#278) | 2026-12-03 | **TX A-MSDU**：对端在 ADDBA 回应 A-MSDU 位后，把队列里两个 MSDU 打进一个 MPDU（3835 B 上限，不等第二帧） | 发送继续提速 |
| `eb91b3a` (#462) | 2026-12-12 | **RTL8822CE 88xx ring plane**：32 KiB bounce 分成 `TX_SLOTS=16`（2 KiB/槽），延迟 doorbell；RX 每 32 槽归还一次索引；`rx_ring_len` 512→128 以塞进单个 2 MiB 锁定块 | 提交说明：从“每帧一次 doorbell + 读指针轮询”变为“每 16 帧一次”，约 **2 MB/s → 链路实际速率** |

要点：

1. **“速度爆增”主因不是单纯改 ring 大小，而是 BA/A-MPDU 真的生效**（#256）：
   之前 Realtek 对端答应了聚合但硬件没收到 Block Ack，实际仍逐帧等 ACK。
   Ring/TX 槽位只是让硬件有机会攒出 A-MPDU，且 #256 的 64 槽是 BA 窗口/释放
   跟踪环，不是把 64 改成更大的数。
2. **用户记忆中的“环形缓存深度”最接近 RTL8822CE 的 `TX_SLOTS=16`**（#462）：
   原 88xx plane 每个队列 32 KiB bounce 只放 1 帧，`tx_submit_sync` 每帧同步等
   doorbell/硬件读指针；改为 16 个 2 KiB 槽位 + 延迟 kick，多个帧可在途
   （pipelined），才让 TX 聚合有意义。注意这是 devourer 的 RTL8822CE 路径，
   不是我们要移植的 RTL8822CU vendor driver；但 USB/vendor TX 必须保持足够多
   在途帧的结论完全适用。
3. **#278 的 A-MSDU 是第二步**：先有 A-MPDU + BA，再把两个 MSDU 合成一个
   MPDU；A-MSDU 只在 ADDBA 明确同意时启用，且不等第二个帧，避免延迟。
4. 其他配套：RX BA 需要关掉 promiscuous（否则固件不发 Block Ack）、64 帧
   重排窗口；发送速率用 ACK 驱动阶梯；批量聚合触发阈值（约 6 帧/100 ms）。

#### 早期落点（历史）

- 已实现 host 侧：ADDBA/DELBA、TX BA 状态机、QoS 封装、A-MPDU delimiter/CRC8、
  A-MSDU 两帧打包、RX 64 帧乱序重排、`awdl_send_data()` 队列（16 帧）与
  `awdl_radio_ops.tx_ampdu()` 回退；见 `components/airdrop/src/awdl_ba.c`、
  `awdl.c`。
- 已实现（host + vendor patch）：
  - `scripts/patch-rtl8822cu-vendor.py`（`fetch-driver.sh` 自动应用，幂等）：
    `NR_XMITBUFF` 4→16、`MAX_XMITBUF_SZ` 20K→32K，新增
    `rtl8822cu_monitor_xmit_mpdus()` 将多个 MPDU 各带 TXDESC 打进一个 USB
    aggregate，首帧 `AGG_EN/MAX_AGG_NUM/DMA_TXAGG_NUM`；
  - `rtl8822cu_vendor_libc0607.c` 的 `monitor_tx_ampdu` 解 A-MPDU 后调用该
    helper；host `awdl_send_data()` 队列 16 帧 + `tx_ampdu`。
- 仍需真机验证：patch 的 vendor 编译（需 fake/真实 Linux compat 头）、
  BA 是否被 iPhone 接受、重传/丢包/速率、USB 2.0 vs 3.0；先 RX 再 TX。
- 传输层（TLS/TCP、lwIP 缓冲、MTU 1500）也会影响最终速度；当前 host sender
  仅验证协议与归档封装，板上需接 mbedTLS + 增大 socket 缓冲。

### 早期映射表（历史）

| nekodrop 手段 | 本项目落点 | 难度 |
|---------------|-----------|------|
| RX Block Ack + 64 帧重排 | `drivers/rtl8822cu/port` + vendor 驱动 RX 路径 | 高（需驱动暴露 BA/聚合） |
| TX A-MPDU + TX BA | 同上，TX 路径 | 高 |
| VHT80 + MTU 1500 | 驱动/固件配置 + lwIP MTU | 中 |
| TCP 缓冲/GRO | lwIP 配置 + `components/airdrop` 流式读写 | 中 |
| 零拷贝/大 ring | Melis USB DMA + 固定 URB/包池 | 中 |
| 时隙/共存调度 | AWDL 状态机（`components/airdrop/src/awdl.c`） | 高 |
| BLE 重触发 | RTL8822CU BT + HCI | 中 |

#### D1s 侧的现实约束

- 8822CU 是 2x2 11ac（理论 867 Mbps），但 **USB 主机 + C906 + 64 MB DDR**
  会让实际上限远低于理论值；USB 2.0 回落时上限更低。
- Melis 的 lwIP/驱动若没有聚合，预计只能到 **几 MB/s**；
  先打通功能，再按上表逐项加 BA/AMPDU。
- 优先做 **RX**（手机→设备）方向，这是分享盘的主路径，也是 nekodrop 收益最大的方向。

### 测试方法（务必可复现）

参考 `third_party/nekodrop/docs/TESTING.md`：

- 固定文件大小（如 100 MB / 846 MB），记录方向、信道、模式、A-MPDU 开关；
- iPhone 解锁、AirDrop 面板打开；
- 记录：总耗时、净吞吐、丢包/重传、Block Ack 比例、时隙占用；
- 区分「启动/接入阶段」与「稳定传输阶段」，不要把接入慢算成吞吐；
- 多次取中位数，保存原始日志到 `out/perf/`。

### 许可提醒

nekodrop 为 GPL-2.0。可以学习算法与调参思路；直接复用代码需遵守 GPL。
优先把结论落到我们自己的实现与测试里。
