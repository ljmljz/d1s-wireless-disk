> 最后更新：2026-12-25 · 阶段：**RX（iPhone→D1s）exp304 80 MB `IMG_4274.MOV` 9.670 s = 9.080 MB/s（perf `total_MBps=10.01`、`open_MBps=10.71`，全程 15 槽）；TX（D1s→iPhone）exp297 header→last progress 12.557 s = 6.931 MB/s，upload end 13.712 s = 6.405 MB/s**；RX 优化链：16 MiB 异步 SD 环 + `drop_sd` 优先级 20、热路径 `-O2`、4 MiB TCP 接收窗口/`TCP_RCV_SCALE=6`、无锁 SPSC RX 环 + TSF seqlock、TCP join 直写 lwIP PBUF_POOL 链并跳过合并校验和重算（`CHECKSUM_CHECK_TCP=0`）。剩余瓶颈为单核 CPU（server GHASH/CE、main、RX、SD）；9 槽场景与 TX 回归待复测。见 [DEBUG.md](DEBUG.md) 5.33、[07-performance.md](docs/07-performance.md) §16–§17 与 [04-airdrop.md](docs/04-airdrop.md)。

## 最新进展（2026-12-25）
- [x] **RX 存储/CPU/窗口优化 exp298–302**：`SD_BLOCKS 12→64`（16 MiB）、`drop_sd` 优先级 23→20（`wait_ms 1963→0`、`fwrite_us` 6.2–6.3 s）、热路径 `-O2`、`TCP_WND 2→4 MiB` + `TCP_RCV_SCALE 5→6`；RX 18.10→11.26 s（7.80 MB/s）。
- [x] **RX 无锁环/TSF 与 TCP join 直写 pbuf exp303–304**：`MelisRxRing` SPSC 原子 head/tail、`rtl8852cu_dev_poll` 去 `rx_mu` 锁、`raw_get_tsf` seqlock；`awdl_tcp_join` 直接写 PBUF_POOL 链并 `pbuf_realloc` 交 `netif.input`，`CHECKSUM_CHECK_TCP=0` 下跳过合并校验和重算；exp304 **9.670 s / 9.080 MB/s**，`flush_ms 628→271 ms`、main 1.96 s、RX 1.75 s、idle 8%。
- [x] **TX 优化 exp295–297**：64 KiB/32 块 URB、TCP 软背压 30 帧、pbuf 零拷贝引用队列、`awdl_output_ip6` 去中间 pbuf、mbedTLS `out_msg` 64 B 对齐 + CE 直接写目标缓冲、chunk 16320 B；TX 80 MB **12.557 s / 6.931 MB/s**，`ba_holes=0`。
- [ ] 9 槽场景复测 4 MiB TCP 窗口与 exp304（上一轮 exp303 9 槽为主时 17.58 s / 5.00 MB/s）。
- [ ] TX 回归复测（确认 `-O2`/RX 改动后 TX 仍保持 ≥ exp297 的 6.93 MB/s）。
- [ ] 继续降低单核 CPU：server GHASH（≈2.07 s）/ CE finish 开销（≈1.26 s）、main bridge/flush/tap 与 RX ring/解析；评估 ACK 批量 URB vector 预留、上传期 mDNS/WebUI/legacy poll 降频、CE 任务复用/缓存操作。
- [ ] 目标 10 MB/s 稳定达成（perf 口径 exp304 已达 10.01 MB/s，主文件 9.08 MB/s）；9/5 槽场景仍需优化。


图例：`[ ]` 待办 · `[~]` 进行中 · `[x]` 完成 · `[!]` 阻塞/风险

## P0 · 环境与骨架（已完成）

- [x] 目录结构（`docs/ board/ components/ apps/ drivers/ scripts/ configs/ reference/ tests/`）
- [x] 顶层 `Makefile` / `env.sh` / `scripts/*`
- [x] 文档：总览 / 硬件 / SDK / 驱动 / AirDrop / bring-up / 性能
- [x] `.gitignore`（SDK、工具链、vendor driver、参考代码、产物不入库）
- [x] Melis 4.0 SDK（`sdk/d1s-melis`，commit `b289fdae`）
- [x] RISC-V 工具链（T-HEAD GCC 8.4.0）
- [x] `d1s-nezha` 基线镜像编译 + 打包通过
- [x] `d1s-wireless-disk` 独立工程生成 + 编译 + 打包通过
- [x] SDK 实验 195 补丁按类型拆为 `patches/01-melis-kernel.patch`..`04-board-project.patch`（总约 104 KB，`SHA256SUMS`）+ `scripts/apply-sdk-patch.sh`（源码从本仓库复制，基线工程从 `d1s-nezha` 复制；干净 SDK 应用/编译/打包验证）
- [x] 宿主机协议冒烟测试 `make -C tests && ./tests/test_airdrop`
- [x] AirDrop/AWDL 组件接口骨架与单测
- [x] 资料归档：F133/D1s 手册、LCPI-PC-F133 原理图、AWDL 论文
- [x] 参考实现：owl / opendrop / esp32drop / esp-owl / **nekodrop**

## P1 · LCPI-PC-F133 基线

- [x] 通过 FEL 在线写 SD 启动板卡（SPI NOR U8 无响应，改走 SD 启动）
- [x] 串口（UART0 PE2/PE3，115200）出现 Melis 启动日志
- [~] 时钟 / DRAM（64MB）正常；SPI NOR 无响应（读取全 0xFF）
- [x] 进入 shell，基础命令可用（`msh />`）
- [~] SD 卡 rootfs `D:`（minfs）挂载正常；SPI NOR 未使用

## P2 · 存储、USB 与板级（进行中）

- [x] 独立工程 `projects/d1s-wireless-disk`（不改 `d1s-nezha`）
- [x] SDC0/TF 座配置为可移除 SD 卡（4-bit，PF6 检测）
- [x] SDC1 禁用（板载 TL8189，PG0..PG5 不复用）
- [x] USB1 Host 保持启用（RTL8822CU）
- [x] 新配置重新编译/打包验证
- [~] D2 LED（PD22）：已确认 active-low，独立 `led` 线程 1 秒心跳；待上板确认
- [x] 串口在线升级命令 `sfw` + `scripts/serial_flash.py`（115200→1500000，帧 CRC/重传，自动写 SD 三分区并重启）
- [x] 自定义 Melis USB 功能驱动（`rtl8822cu_usb_melis.c`）探测 Wi-Fi/BT 接口、vendor 控制读写
- [x] 在线写 SD 工具链：`xfel` + `scripts/fel_sd` SPI payload + SD raw 分区布局（20MB logical offset）
- [x] 启动日志/调试手册 [DEBUG.md](DEBUG.md)
- [x] SD 卡识别、MBR/分区解析；`D:` minfs 挂载成功，`E:` FAT 视卡内容可挂载
- [x] 原生 SD 读写（`mmc_block_write` 分块 64KB）与 boot0 启动验证
- [x] USB1 Host 工作（EHCI highspeed），已直接枚举 RTL8822CU
- [x] RTL8822CU `0bda:c82c` Wi-Fi iface2 + BT iface0 枚举成功，chip id 0x13
- [x] BT 端点：intr IN 0x81 / bulk OUT 0x02 / bulk IN 0x82
- [x] 当前 Melis EHCI 以 USB 2.0 highspeed（speed=3）枚举

## P3 · RTL8822CU 驱动移植（devourer 用户态驱动为主）

- [x] 选定 vendor 基线：`thales-dis-dr/rtl8822CU` v5.15.8.7
- [x] 注入参考：`libc0607/rtl88x2cu-20230728`
- [x] USB 适配层骨架（`drivers/rtl8822cu/port/`）
- [ ] 剥离 Linux 依赖（`usb_*`、`sk_buff`、workqueue、cfg80211）→ Melis
- [ ] 固件下载、FW ready、EFUSE MAC
- [ ] STA 扫描 / 连接 / 上网
- [x] raw backend 接口 `rtl8822cu_raw_bind()/tx_ampdu()` 骨架
- [x] vendor raw hook 桥接：freq/width/flags → vendor 参数（宿主测试）
- [x] `awdl_radio_ops` 桥接：信道 6/44/149、monitor、TSF、TX（宿主测试）
- [x] libc0607 适配文件（`RTL8822CU_VENDOR_PORT` 宏，待 vendor 构建接入）
- [x] vendor 调优补丁 `scripts/patch-rtl8822cu-vendor.py`：NR_XMITBUFF 4→16、MAX_XMITBUF_SZ 20K→32K
- [x] vendor raw A-MPDU helper `rtl8822cu_monitor_xmit_mpdus()` + AGG_EN/DMA_TXAGG_NUM；适配层已调用
- [x] 确定实际使用 **devourer**（Jaguar3/8822C 用户态驱动）而非直接移植 Linux vendor driver
- [x] 复制 devourer `src/` + `hal/` 到 `third_party/devourer`，Jaguar3/8822C 子集编入 Melis 工程
- [x] C++ 兼容层（Melis pthread 实现 `std::thread/mutex/condition_variable`，minimal `std::span`）
- [x] Melis `ITransport` 适配（EP0 vendor control + bulk IN/OUT + rx_loop）与 C API 包装
- [x] 完整 AirDrop main 从 `rtl-wireless-disk` 移植到 Melis（去掉 signal/TAP/stat/getenv，BT 用 `rtl8822cu_bt_melis`）
- [x] lwIP IPv6 + mbedTLS + awdl0 netif + mDNS responder + platform_melis 编译通过
- [x] 为 `app_entry` 创建 256KB 独立线程；LED 独立线程
- [x] RtlJaguar3Device 8822C bring-up：`InitWrite done`、ACK responder、CCA gates、radio info 正常；根因为 USB 驱动未注册导致 control `-19 ENODEV`
- [x] lwIP `awdl0` netif + mDNS responder + TLS listener（8770/8771）正常启动
- [x] 修复 Melis lwIP `erx/etx` 优先级 `0x90` 超限（`RT_LWIP_ETHTHREAD_PRIORITY=20`）
- [x] 硬件 A-MPDU：host + vendor 代码已实现（待真机验证）
- [ ] **AWDL 能力验证（Go/No-Go）**
  - [ ] monitor 模式
  - [ ] raw 802.11 TX + TX injection
  - [ ] 信道切换（6/44/149）
  - [ ] TSF 时间戳
- [ ] 若 No-Go：USB MT7612U / 继续补 injection / 桥接方案

## P3b · RTL8822CU Bluetooth + BLE（宿主侧完成，待上板）

- [x] HCI transport 抽象（`components/bluetooth/bt_hci`）
- [x] LE advertising / scanning / adv report（`bt_ble`）
- [x] AirDrop 24 字节 wake 广播 + WAKING/WATCHING（`airdrop_ble`）
- [x] BT-first 流程接入 `airdrop_set_bt()`（BLE 唤醒后启 AWDL）
- [x] USB HCI transport + `0xfc20` 固件分片下载（`rtl8822cu_bt`）
- [x] 宿主模拟 HCI 测试（advertising/scan/report/wake 检测/周期切换）
- [x] 真机枚举 BT interface + 确定端点（intr 0x81 / bulk 0x02 / bulk 0x82）
- [x] Melis BT transport `rtl8822cu_bt_melis` 接入 main
- [x] BT 固件 `RTBTCore` section/subsection 解析（eco/prio/key_id）
- [x] 真机 HCI Reset / Read BD_ADDR（`BLE ready: bd_addr=...`）
- [x] BT 固件下载（HCI command control endpoint + interrupt URB interval 修复）
- [ ] 真机 BLE advertise + scan
- [ ] BLE wake 与 AWDL 启停真机联调

## P4 · AirDrop 协议栈（宿主侧已实现）

- [x] AWDL election / sync / channel / peer table 状态机（`awdl.c`）
- [x] AWDL MIF / data frame 编解码 + window/channel sequence
- [x] mDNS `_airdrop._tcp` 发布/查询/解析（PTR/SRV/TXT/A）
- [x] `GET /Discover` binary plist、`POST /Ask`、`POST /Upload`
- [x] cpio odc/newc 解析 + 流式写入 storage
- [x] Block Ack / A-MPDU pack/unpack + CRC8
- [x] SHA-256 / 随机数
- [x] AWDL TX/RX Block Ack：ADDBA/DELBA、QoS 封包、A-MPDU 聚合、乱序重排
- [x] cpio odc 打包 + DVZip(zlib) 编解码（接收 `/Upload` 自动解 DVZip）
- [x] AirDrop 发送端：`/Discover`、`/Ask` bplist、chunked `/Upload`、双向传输
- [x] Web 端：`GET /`、`/api/peers`、`POST /api/send`，PC → 设备 → iPhone 队列
- [x] 移除 TX worker、限制 RX 排队载荷为 2 MiB；上传与解压复用堆缓冲，65,537 B 宿主回环落盘校验通过
- [x] iPhone 共享面板发现设备，观察到 ADDBA、mDNS 和 TLV18 切换至 149/80MHz
- [x] 单队列版 iPhone TLS、`/Discover`、`/Ask` 成功；进入 `/Upload`，观察到 `.part`，RX 线程随后页错误
- [x] 固定 RX 环版本 `/Upload` 返回 200，SD 卡生成正式照片和元数据，`rxdrop=0`，堆占用恢复
- [x] 应用层 USB RX/lwIP TX 事件唤醒替代固定轮询休眠，已烧录并观察到唤醒计数增长
- [x] 事件版同图复测 98.12 秒，收到 TLS close_notify，手机进度条走完并显示「已发送」，SD 卡正式文件已确认（DEBUG.md §5.7）
- [x] 64 KiB 写缓冲：同图 98.12 → 20.58 秒，约 93.3 kB/s
- [x] 异步 SD 版同图 5.15 秒，约 0.373 MB/s，双端确认成功
- [x] 实验 3 SD ready 快速返回已通过 FEL 上板：同图 4.99 秒（0.385 MB/s），写盘/排空下降，网络等待成为主耗时
- [x] FAT `MS_SYNCHRONOUS` 根因修复 + 128 KiB×8 异步 SD：实验 13 同图 2.06 s ≈ 0.933 MB/s（15/16 时隙）
- [x] TCP 接收窗口扩至约 1.02 MB（`TCP_RCV_SCALE=4`，`ws=4`），ACK 合并/诊断与 `[perf]` 500 ms 采样
- [x] 确认 devourer Jaguar3 无 RX Block Ack：接受 ADDBA（实验 68）出现 reorder 超时与 TCP 502 乱序
- [x] 实验 69 `--no-rxba` 拒绝 RX ADDBA（status=37）：同图 **1.72 s ≈ 1.117 MB/s**；修复 reorder 超时 flush 残留槽位
- [x] 实验 70 `--ack-now`（4 worker）：同图 **1.55 s ≈ 1.24 MB/s**（`open_pct=66%`、`slots=9`、`tcpdiag oos=620`）
- [x] 实验 71 `--rx-workers 8`：同图 1.66 s ≈ 1.16 MB/s（`open_pct=64%`、`oos=350`）；8 worker 无收益，USB 并发不是瓶颈
- [x] 实验 72 去掉 `--ack-now` 延迟 ACK：同图 2.13 s ≈ **0.90 MB/s**，`tx=1088`、`tcpdiag oos=721 dup=54 ack_delay=323`、`seq_ooo=1108`、`crc=icv=0`、`tsfback=7`；延迟 ACK 更慢
- [x] 实验 73 `--ack-now --rx-workers 1`：同图 **1.52 s ≈ 1.26 MB/s**（`open_pct=61%`、`open_MBps=2.24`、`tsfback=0`、`tcpdiag oos=360 dup=31`、`tx=1356`）；1 worker 减少乱序并略快，USB 并发不是吞吐主因
- [x] 实验 74–76：接受 ADDBA/A-MPDU + A-MSDU 可工作（`maxrun` 达 20–33），但主机 50 ms 重排严重拖慢；绕过重排改善到 0.88 MB/s，确认 `RXPKT_OVF=0`、少量 CRC 数据错误
- [x] 实验 77 固定 4 ms ACK pacing 退化到 0.40 MB/s，确认默认 `ack_pace_us=0`
- [x] 实验 79/81 单核 TX worker 线程/busy-spin 导致饿死与 `rt_sem_take` 断言，FEL 恢复后改为主线程 3 帧批量 TX；不再使用 TX worker/busy-spin
- [x] 实验 82 当前最佳：ADDBA + A-MSDU、立即 ACK、1 worker、绕过重排、主线程批量 TX，**1.30 s ≈ 1.48 MB/s**（9/16、`open_MBps=2.52`、`amsdu=589`）
- [x] 实验 83 修复非 Upload 响应等待 FIN 导致手机“等待中”；1.75 s ≈ 1.10 MB/s，响应与 `close_notify` 正常
- [x] 实验 84 重开主机重排退化到 3.82 s；实验 85 延迟 ACK 1.81 s ≈ 1.06 MB/s（`tx=815`）未超越立即 ACK
- [x] 实验 86/87 lwIP `LWIP_TCPIP_CORE_LOCKING_INPUT=1` 直收降低 `poll_us/bridge_us`，但 1.72/2.07 s 未超过实验 82，已回退
- [x] 实验 88 镜像 iPhone TLV18 无效（全程 5/16、0.60 MB/s）；`[diag] seqchg/tlv*` 证实上传时 iPhone 仅 TLV18 槽数在 15/9/5/3 间切换
- [x] 实验 89 `--force-master`：iPhone 接受 D1s 为 root（`depth=1 metric=65535`）但仍只给 9/16，总速 0.59 MB/s；确认无法强制 iPhone 提高占空比，已回退
- [x] 实验 90（CRC `1379d887`）：回退直收与 force-master，`--diag --ack-now --no-rxreorder --rx-workers 1`、`master=follow`；同图复测因 iPhone 全程 5/16 时隙为 3.29 s ≈ 0.58 MB/s（`open_pct=36%`、`open_MBps=1.81`、`amsdu=577`、`RXPKT_OVF=0`），HTTP 200/`close_notify`/正式文件正常，确认配置无回归且整段上限受对端占空比主导
- [x] 实验 91（CRC `be61f996`）：新增 TX report 采样、RSSI/SNR、数据 PPDU 直方图；试 3 ms 重排与 RX 聚合超时 4 后全 5/16 时隙 4.19 s ≈ 0.46 MB/s（`open_MBps=1.50`，退化，已回退）。证实 RSSI -34 dBm、SNR 55、VHT2SS MCS9，但 416 个数据 PPDU 仅平均 2.05 MPDU；TX 采样 350 帧 18 帧丢弃且出现 500 ms 无数据停顿/TCP RTO，确定后续主攻 TCP ACK 可靠性与拥塞窗口而非空口速率/RX 重排
- [x] 实验 92（CRC `ff202b6c`）：恢复接收基线，仅把桥接 TCP ACK 发送严格限制在 `sched_open` 真开窗内；5/16 下 `elapsed=3.17 s`（0.61 MB/s）、`open_MBps=1.91`（实验 90 1.81）、无 500 ms 空段，`tcpdiag oos=200`（90 为 490）、`txrep drop=12/333`，确认窗口边界是 ACK 丢失/RTO 的重要来源，但仍有 60 个空口重传帧引发 TCP OOO 及约 3.6% TX ACK 丢弃
- [x] 实验 93（CRC `7a4f36f6`）：开启 5 ms 主机重排并修复超时后迟到重试帧被误当重复丢弃，同时在桥接队列内合并同流“ACK 号严格前进”的纯 ACK；本次 9/16 时隙 1.80 s ≈ 1.07 MB/s、`open_MBps=1.82`（实验 82 同占空比 2.52），ACK 帧数减半至 `tx=680/coal=663`、TX drop 4/212；但 `rxreorder timeouts=12 late=0` 表明缺口是主机未收到的空口帧（与 `crc_data=11` 同量级），重排无法修复，ACK 合并也降低小 cwnd 下的 ACK 时钟，已回退这两项，保留严格开窗 TX
- [x] 实验 94（CRC `4afcf78b`）：回退重排/ACK 合并并把 VHT map 限 MCS0–7；9/16 时隙 2.17 s ≈ 0.89 MB/s、`open_MBps=1.62`，MCS 限制生效（`0x3d/0x3a`）但 `rx_retry=152`、`tcpdiag oos=464`，s1 出现近 500 ms 停顿（仅 43 eth 帧），已恢复原 MCS map
- [x] 实验 95（CRC `dde14e91`）：保留严格开窗 TX、`--no-rxreorder` 与原始阈值，新增新开窗时最近纯 TCP ACK 重放和 TX report 来源分类；9/16 时隙 1.79 s ≈ 1.07 MB/s（`open_MBps=1.92`），无 500 ms RTO 空窗；确认采样丢弃全为桥接 ACK（`drop_br=8/361`、最终速率 `0x2f`），且本次 `crc_data=48/crc_self=15`、`tcpdiag oos=475`
- [x] 实验 96（CRC `5f9fa075`，`out/perf/upload96.log`）：TX 末尾保护 8 ms、关闭 RCR 接收 CRC 错帧（`keep_corrupted=false`）+10 ms 主机重排；5/16 时隙 `/Upload` 3.67 s ≈ 0.52 MB/s、`open_MBps=1.64`、`tcpdiag oos=449`、`rx_retry=119/856`、`rxreorder timeouts=17 late=0`、`usb crc_data=0`，重排仍出现永久缺口且窗内效率退化，无收益
- [x] 实验 97/98（CRC `9ad899f3`，`out/perf/upload98.log`）：内核将 UDISK 上限 20→512 MiB 并重格 FAT16；87,820,487 B 大文件 `/Upload` HTTP 200，66.34 s、全程 1.32 MB/s、`open_MBps=2.36`，15/16 阶段平均 2.21 MB/s（以太网）、峰值空口 2.62 MB/s；存储 `bytes=87820487 commit=1 rc=0`；TX A-MPDU 握手成功但受 `tx.ep=0x05/tx_qsel=0x12` 覆盖限制未形成数据队列聚合
- [x] CPU↔RTL8822CU MAC direct loopback 隔离验证（`main.c` 新增 `--loopback-bench N`，`out/perf/loopback.log`，镜像 CRC `a23e2164`）：2304 B/16 帧 TX 8.053 MB/s、RX 匹配 16,109,568 B（约 8.05 MB/s，无丢帧/超时/错误，`crc_data=0`，含 300 ms 排空 `send_ms=2000`）；2304 B/3 帧 7.911 MB/s、2304 B/1 帧 6.121 MB/s、1500 B/3 帧 7.187 MB/s、256 B/3 帧 2.445 MB/s。MAC 环回双向合计约 16.1 MB/s，远高于当前实机窗内约 2 MB/s，但单向 8.05 MB/s 低于 10 MB/s，若目标为 10 MB/s 接收需优先优化主机 RX/TX 路径或明确 USB2/单核硬上限
- [x] 实验 99（CRC `258f2be9`）：移除 `dcfg.tx.ep=0x05`/`dcfg.debug.tx_qsel=0x12` 让 ACK 走 3 个 bulk-OUT 队列路由并真正启用数据队列 TX A-MPDU，同时加 `--no-amsdu`；首次 OTA 后 USB0 gadget 崩溃经冷启动恢复。三次 87.8 MB 上传均 HTTP 200/落盘（`upload99.log` 71.40 s `open_MBps=2.26`、76.45 s `1.93`；`upload99c.log` 74.03 s `2.08`），全程 1.28–1.35 MB/s，低于实验 98（2.36）；`--no-amsdu` 使平均数据 MPDU/PPDU 升至约 5 但未提速，TX 队列路由保留、A-MSDU 恢复
- [x] 实验 100（CRC `913f46a0`，`out/perf/upload100.log`）：恢复 A-MSDU 与 VHT80 2SS MCS0–9 map，启用 lwIP `LWIP_TCP_SACK_OUT=1` 并增加桥接 SACK 计数；87.8 MB 大文件 HTTP 200/落盘，70.87 s、全程 1.34 MB/s、`open_MBps=2.07`；`sack_perm=1`、`sack_acks=10316`、`sack_blocks=11700`，`tcpdiag oos=8378`（较实验 98 的 12577 降 33%）但吞吐不变，确认 SACK 非主瓶颈；同时发现并停止 PC 上同 AWDL MAC 的冲突 `airdropd`
- [~] 实验 101/102：PC RTL8852CU 用户态原始对发（Linux 6.8 无 `rtw89_8852cu` USB 内核模块，无法内核绑定；`rtw88_8822cu` 仅支持 8822）：ch149/80MHz VHT2SS MCS7，1400/2304/3500/6000 B 单 MPDU 板端接收 4.05/6.39/9.24/12.07 MB/s（交付率 93.8/94.8/93.8/77.6%），主机串口日志见 `out/perf/raw8852_tx_{1400,2304,3500,6000}.log`、工具源码 `out/perf/rawblast_8852cu.cpp`；证明 RTL8822CU 接收空口可达约 9–12 MB/s，瓶颈在 iPhone/AWDL 发送节奏、TCP 窗口/ACK/调度而非 8822CU 空口上限。现等待在无 PC 同 MAC 干扰下复测 iPhone，抓包 `out/perf/upload101.log`
- [x] 实验 102（抓包 `out/perf/upload101.log`）：停止 PC 同 AWDL MAC 的 `airdropd` 后 iPhone 87.8 MB 上传完成：`/Upload -> HTTP/1.1 200`、69.10 s、1.37 MB/s、`open_pct=66%`、`open_MBps=2.08`、`tcpdiag oos=8361`、`rx_retry=4170`、`crc_self=1261`、`rxphy` 平均 2.58 MPDU/PPDU；与实验 100 一致，排除 PC 同 MAC 干扰是吞吐主因；期间另见一个 2-slot AWDL peer `52:38:ef:04:94:ca`
- [x] 实验 103 观测（`out/perf/upload103.log`，PC monitor `monitor102.log`）：iPhone `a6:58:f3:e2:df:72` 87.8 MB 上传成功：78.06 s、1.22 MB/s、`open_pct=62%`、`open_MBps=1.94`、`tcpdiag oos=8101`、`rx_retry=3612`、`crc_data=1444`、`crc_self=849`、`sack_perm=1`；板端收到 33,486 个数据 MPDU，PC monitor 观测到对端 33k data + 板端 61k data/TX ACK；ch149 上有邻居 BA 约 100–200/s 和 2-slot AWDL peer `72:ad:da:d0:dd:a8`；iPhone UI 显示“等待中”期间板端仍在接收并最终 200/落盘
- [x] 实验 104（实验 103 镜像 CRC `f78e6fa4`，`out/perf/upload104.log`）：VHT80 Rx MCS map `0xfc,0xff`（1SS MCS0–7）生效（`rate=0x33/0x32`）；87.8 MB 上传 HTTP 200/落盘，但耗时 85.51 s、全程 1.11 MB/s、`open_MBps=1.78`（低于 2SS 实验 103 的 78.06 s/1.94）；`rx_retry=2096`、`crc_data=697`、`crc_self=3`、`crc_long=1117` 显著下降，`tcpdiag oos=7316`、`seq_gap=16022`、`seq_ooo=13408` 仍高。结论：2SS MCS7/6 的重传/CRC 不是吞吐主因，已恢复 2SS MCS0–9
- [x] 实验 105（CRC `b9851472`，`out/perf/upload105.log`）：2SS MCS0–9 + `--no-amsdu` + 主机 5 ms 重排；87.8 MB HTTP 200/落盘，74.52 s、`open_pct=62%`、`open_MBps=2.03`；`rxreorder recv=61638 delivered=61365 dup=273 timeouts=471 late=7`、`tcpdiag oos=7074 dup=54`、`rx_retry=5981`、`crc_self=1072`、`usb crc_data=1735`；确认重排隐藏重传后仍有 0.76% 永久序号缺口，导致 TCP OOS/降窗
- [x] 实验 106（CRC `6ba12cd9`，`out/perf/upload106.log`）：仅关闭正常接收 RCR 坏帧接收；`usb crc=0` 生效，但 87.8 MB 上传 79.71 s、`open_MBps=1.86`、`rxreorder timeouts=425`（实验 105 为 471）、`tcpdiag oos=6682`，永久缺口未消除，否定 CRC 帧主因假设；上传后同样偶发 `hcd_ops_unlink_urb` PANIC 但继续运行
- [x] 实验 107（CRC `17b19a51`，`out/perf/upload107.log`）：重排诊断 + 关闭 `--tx-report 4`；87.8 MB 上传 63.77 s、`open_MBps=2.31`、`rxdata=61421`、`rx_retry=8986`、`usb crc=0`；`rxreorder timeouts=420 missing=911 maxgap=17 late=3`，`tcpdiag oos=6815`；`tids=0:61648/420,1:2/0`，仅单一 peer MAC；证明缺口为成串分布（非单帧/多源混流），关闭 TX report 有显著收益
- [x] 实验 108（CRC `7faac7a2`，`out/perf/upload108.log`）：新增解析诊断与 gaphist；87.8 MB 上传 67.14 s、`open_MBps=2.39`、`rx_retry=4157`、`tcpdiag oos=7076`；`rxparse bad=0 zero=0` 排除 USB 解析丢弃；`timeouts=414 missing=887 maxgap=14 late=0 gaphist=181,122,65,19,22,5,0` 确认为成串永久缺口
- [x] 实验 109（CRC `4f2ef6df`，`out/perf/upload109.log`）：`--no-rxba` 单 MPDU 路径；56.40 s、`open_MBps=2.82`、`rxdata=61688`、`rx_retry=4318`、`tcpdiag oos=11117`、`seq_gap=12886 seq_ooo=8312`、`rxphy data_ppdu_mpdu=61687,1,...`；吞吐目前最佳但 OOS 反升；上传后 USB 串口与 gadget 再次消失
- [x] 实验 110（CRC `21319b57`，`out/perf/upload110.log`）：`--no-rxba` 单帧 + 隐式重排 + 邻居帧过滤 + `[seqdiag]`；79.68 s、`open_MBps=1.88`、`rx_retry=17826`、`tcpdiag oos=5587`、`rxreorder timeouts=223 missing=456 maxgap=12 late=0 resync=2`；确认真实永久缺口 0.74%，桥接 seq_gap 误报来自跳过 Retry 帧，ressorces 来自连接重置
- [~] 实验 111（CRC `fbfecac0` 已构建打包，`out/build-exp111.log`/`out/pack-exp111.log`，待恢复串口后刷入）：去掉 `--ack-now` 改用 lwIP 延迟 ACK（目标减少约一半板端 TCP ACK 发射与同信道竞争），并修正桥接 seq 统计对 Retry=1 帧也更新；其余同 110
- [ ] 继续在 9/5 时隙下提高窗口内每时隙效率（当前最佳 `open_MBps=2.52`，9/16 要达 10 MB/s 需约 17.8 MB/s）：统计空口 MPDU/重传/ACK 周转时间线，评估 USB RX/OUT 隔离基准、TX ACK 批量与聚合、减少窗口边界丢帧；主机 CPU 统计约 0.3–0.4 s/1.3 s 而非唯一瓶颈
- [ ] 首轮 RTL8852CU 基线：发送 87,820,487 B 文件，记录 `out/perf/upload112.log` 的 `[perf]` 吞吐/时隙/TCP OOS/`rxphy`/`rxreorder`/`txstats`，与 RTL8822CU 实验 109/110 对比；之后按 Kestrel 根因优化（先确认 `tx_async` 同步等待与 RX worker/BTW 布局）
- [ ] 评估硬件 RX BA/更高 MPDU 聚合与 Jaguar3 BA CAM 配置，按 9/5/15 时隙分组复测（不要依赖强制 iPhone 占空比）
- [ ] 隔离基准 USB bulk-IN/OUT 持续带宽与延迟；实测 USB2 HS 端点上限
- [ ] 根据实验 73 结果优化 ACK 合并/超发与单帧路径；评估 Jaguar3 RX BA/硬件 BA CAM 配置
- [ ] 隔离测量 FAT 持续写、SD 扇区请求与不落盘接收上限
- [ ] 评估 Jaguar3 硬件 RX BA / 继续优化非聚合单帧路径（ACK 节奏、空口重传、USB/TCP 供数），按有效时隙占比分组复测
- [ ] 100 MB × 5 次验证 10 MB/s、SHA-256、无 `.part` 与资源水位
- [x] BLE 广播/扫描唤醒 + 早启动 AWDL 的完整流程（宿主模拟）
- [x] 宿主测试 `make -C tests && ./tests/test_airdrop`（18 组）
- [x] HTTPS + TLS 传输实现（mbedTLS client/server transport；host 明文 loopback 测试）
- [x] AirDrop HTTPS 接收服务器骨架 `opendrop_server`（8771，多请求连接、chunked）
- [x] 大文件流式：发送端 reader/path + DVZip 分块流式；Web 大 body 落临时文件
- [x] `scripts/new-board.sh` 自动启用 `CONFIG_NETWORK/LWIP/MBEDTLS`
- [x] zlib 编入工程（DVZip 所需 `compress2/inflate`）
- [x] 串口升级上传最新 1,064,960B 包并写 3 分区成功
- [x] 自签证书脚本 `scripts/gen-airdrop-cert.sh`; 平台从 `/mnt/D/airdrop/` 读取，接收文件写 `/mnt/E/airdrop`
- [ ] Apple 身份/证书策略（contacts-only 仍只支持 Everyone）
- [ ] Apple 归档元数据/预览解析
- [~] `components/storage` / `components/ui` 真机联动：存储路径 `/mnt/E/airdrop` 已初始化；待真机传输验证
- [ ] 参考 nekodrop 做吞吐优化（`docs/07-performance.md`）

- [x] 实验 265–283（D1s→iPhone TX）：修复预读上下文（`ctx=&fc.pf`）、boot `RT_LWIP_ETHTHREAD_MBOX_SIZE=64`、BAR 100 ms、FCM363 wire-phase（硬件 tsfl + `phy_tx-target_tx`）、lwIP TCP RTO 500 ms、lwIP 路由/源地址回退、`TX_AMPDU_MAX=64`；80 MB 当前最佳 **23.924 s / 3.638 MB/s 最后 progress，upload end 24.874 s / 3.531 MB/s**（exp283，CRC `ea7248c1`）；此前 exp282 26.549 s / 3.28 MB/s、exp276c 43.453 s / 2.00 MB/s、exp269b 51.25 s / 1.71 MB/s。
- [x] Devourer Kestrel 核对：WP-release drain/set_host_rpr 已在驱动中；A-MPDU pacing 寄存器不适用于 Kestrel（ptcl_init 已设 max agg/AMPDU time）；仅 BAR 100 ms 有效并保留；peer-present 扩展无效已关闭。SDK 副本与 `patches/01-melis-kernel.patch`/`03-lwip-mbedtls.patch`/`SHA256SUMS`/`apply-sdk-patch.sh` 标记已更新至 exp283。
- [ ] 在共享 `awdl_sched.c` phase 与 lwIP RTO/route 改动后复测 RX 回归（iPhone→D1s；上版最佳 exp206 5.16 MB/s / 17.02 s）；继续降低 80 MB 的 47 RTO/109 fast retrans 与 9 块/URB 限制，10 MB/s 尚未达到。

## P5b · RTL8852CU（Kestrel C8852C）独立驱动迁移（进行中）

- [x] 同步 Kestrel C++/halbb/halrf 源到主仓库与 SDK（`third_party/devourer` / `src/devourer`）
- [x] 新建独立驱动 `drivers/rtl8852cu/`（`rtl8852cu_devourer.*`、`port/*`、`bt/*`），全部符号 `rtl8852cu_*`，不链接旧 `rtl8822cu_*`
- [x] SDK Makefile 增加 `RTL_WIFI_DRIVER=8852cu|8822cu` 选择；8852cu 编入 Kestrel C++ + halbb/halrf vendor C + `--gc-sections`；默认 8852cu
- [x] `main.c`/`mdns_responder.c`/`opendrop.c` 编译宏二选一（默认 PID `0xc85a`、`RTL8852CU-Drop`、BT 固件路径 `/mnt/D/rtl8852cu_fw.bin`）；保留 `devourer_j3_rx_parse_stats` 兼容桩
- [x] Kestrel 包装层补齐 RX 描述符 TSF 域 `get_tsf`、station identity / AcceptBlockAck / EndBlockAck、BT coex 自动切换、延迟 ACK 兼容，关闭时 `StopRxLoop→join→Stop()` 顺序
- [x] 编译通过（`out/build-rtl8852cu-4.log`）；最终镜像中 `rtl8822cu_*` 符号为 0、`rtl8852cu_*` 为 62
- [x] `pack -a sdcard` 成功（`out/pack-rtl8852cu-card.log`，包 1,359,872 B，CRC `55bccab9`）；默认 8M NOR 的 bootA 1 MiB 已装不下新包，需勿用默认 `pack` 做 NOR 恢复
- [x] 串口 OTA 上板（`out/perf/flash112.log`）：`[rtl_usb] WiFi iface=2 vid=0bda pid=c85a`、4 bulk-OUT `0x05/06/07/09`、chip_id 0x52、`die-id 0x52 (8852C), cut 1`、`u2_nic (414160 bytes)`、BB/RF/DACK/RX-DCK/IQK、`Kestrel station identity armed`、TX bulk-OUT 0x05/0x09、RX loop 启动
- [x] 实验 124 硬件 RX BA 基线：87,820,487 B / 48.08 s，净吞吐 1.83 MB/s，`open_MBps=2.94`，见 `out/perf/upload124.log`
- [x] 实验 158 恢复基线并确认回归根因：87,820,487 B / 50.00 s，净吞吐 1.92 MB/s，`open_MBps=2.87`，`/Upload -> HTTP 200`，`out/perf/live158.log`
- [x] 实验 159 异步 bulk-OUT URB ring：32 槽 `usb_submit_urb`，87,820,487 B / 49.70 s，净吞吐 1.93 MB/s、`open_MBps=3.06`、`txstats failed=0`、`tap_us` 5.42→2.15 s（`out/perf/live159.log`）
- [x] 实验 160 将重排超时改 30 ms 严重退化（107.7 s、HTTP 400、~85 MB），已回退 5 ms（`out/perf/live160.log`）
- [x] 实验 161 接收侧 TCP 段合并（`awdl_tcp_join.c`，最多 16 段/32 KiB，重算校验和并每轮 poll 刷新）+ 纯 ACK 队列合并阈值 1：87,820,487 B / 49.55 s，净吞吐仍 1.92 MB/s（`open_MBps=3.00`），但 `tx` 32,412→3,526、`tcpdiag rx_segs` 58,722→6,550、`bridge_us` 4.06→1.53 s、`poll_us` 5.21→2.40 s、`tap_us` 2.15→0.38 s、`rxagg ppdus` 20,453→7,725 `maxrun=42`（`out/perf/live161.log`）；瓶颈转向 iPhone 发送节奏/ACK 时序（`ackgen_avg_us=9,105`、`ack2rx_avg_us=5,874`），实验 162 验证 `--ack-now`
- [x] 实验 162 `--ack-now` 上传仅 5,669,839 B 后 HTTP 400/`commit=0`；同时 32 槽异步 URB 环无完成回收导致 `bulk-OUT` 持续失败、mDNS/ADDBA 停发、设备消失（`out/perf/live162.log`）；已撤回异步环与 `--ack-now`
- [x] 实验 163 恢复同步 TX + `clear_halt` 恢复并保留 TCP 段合并：87,820,487 B 完整上传（HTTP 200、`commit=1 rc=0`），51.84 s、净吞吐 1.69 MB/s、`total_MBps=1.83`、`open_pct=64%`、`open_MBps=2.85`、`rx_retry=1531`、`missing=211`；设备发现恢复（`out/perf/live163.log`，CRC `28ecf111`）
- [x] 实验 164 MIF HT/VHT 对齐 OWL 标准：87,820,487 B 完整上传，52.62 s、`total_MBps=1.80`、`open_pct=58%`、`open_MBps=3.06`、`rx_retry=2407`、`missing=425`，未见改善（`out/perf/live164.log`，CRC `0c8d1116`）
- [x] 实验 165 VHT Rx MCS map 限 2SS MCS0–7：速率 `0x114/0x113`，但 `rx_retry=7736`、`missing=270`，61.87 s、`total_MBps=1.53`/`open_MBps=2.32`，HTTP 200/`commit=1 rc=0`，无收益（`out/perf/live165.log`，CRC `77bffd7a`）；已恢复 MCS0–9
- [x] 实验 168 撤回 `--ack-now` 并记录 RSSI/SNR：87,820,487 B / 40.03 s，净吞吐 **2.39 MB/s**（`open_MBps=3.47`），HTTP 200/`commit=1 rc=0`，RSSI -54 dBm、SNR 原始均值 68、MCS9/7（`out/perf/live168.log`，CRC `b88dfc22`）；`idle_pct=36%`，TLS 处理约 14.4 s、异步 SD 写 11.6 s，开窗内单核 CPU 近饱和是 3.5 MB/s 平台主因
- [ ] 实验 169 优化 mbedTLS GCM（8-bit GHASH/直接 AES、`-O2`、优先 AES-128-GCM）并加每线程/每 500 ms CPU 统计（CRC `3ea87bd8`）；另查空闲约 385 s 后 MGMT bulk-OUT `-116` 卡死（约 1757 次提交后）的页回收/恢复
- [ ] 对照 Windows nekodrop（同 RTL8852CU 26 MB/s）：继续验证 ACK/TCP 时序与空口丢帧/重传；PR #133（Intel TX 聚合环 128→256）是发送方向经验，不直接用于当前 iPhone→D1s 接收；后续 D1s→iPhone 需重做 256 深度的可靠异步 TX ring
- [x] 解决 8852CU BT：参照 rtl-wireless-disk 的固件路径/下载语义，已内嵌 `rtl8852cu_fw_v2.bin`+`rtl8852cu_config.bin` 到驱动（`rtl8852cu_bt_fw_data.c`）并自动回退；修复 Melis USB 超时码 `-116` 映射、复合设备 `usb_reset_device`、BT 三端点 `clear_halt`；实测 ROM/FW 版本查询成功（`lmp_subver=0x7225`）、BD_ADDR 读取与 BLE 控制器就绪（`out/perf/flash121.log`）
- [x] 修复 Kestrel bulk-OUT 卡死：`tx_sync` 首帧/失败自动 `clear_halt` + 一次重试，`tx_async` 超时限制 250ms，失败日志限流（实验 113，CRC `5c848156` 已串口 OTA `out/perf/flash113c.log`）
- [x] 串口 OTA 可靠性：`serial_upgrade.c` 接收 UART 帧期间进入 `rt_enter_critical()`，避免异步日志/调度打断 1.5 Mbaud 帧；后续多次 OTA 一次成功（`flash120/121/122/123.log`）
- [x] 修复 8852CU BLE 不出空口 / iPhone 找不到设备：补齐 Linux `rtw8852c_btc_init_cfg` 的 late PTA 初始化（RF LUT trx mask、WLSEL、WLAN-active scoreboard `0x81004003`、`R_AX_BT_PLT=0x111`），按 2.4G/5G 调用 vendor `halbb_ctrl_btg_8852c`，使共享天线 BT RF 实际发射；HCI 补 `LE Set Event Mask`/LE Meta，让板端扫描可收到 LE Advertising Report（验证 BT RF 收发）
- [x] 真机验证 AirDrop 发现与接收：iPhone AirDrop 面板出现 `RTL8852CU-Drop`；发送 87,820,487 B 文件后板端 `/Upload` 收完并落盘 `IMG_4274.MOV`（87,820,487 B）+ `._IMG_4274.MOV`（1,208 B），TLS/HTTP 200/peer close_notify 正常；`out/perf/upload123.log`、`out/perf/after123.log`。iPhone 界面在传输中显示“等待中”但文件完整落盘（与实验 103 现象一致）
- [~] Kestrel 吞吐基线：本次 87.8 MB 主文件约 52 s 收到 83.9 MB（收尾日志在抓包空档未完整记录，预计总耗时 ~54 s、约 1.6 MB/s），`rxdata=61887`、`tx=32294`、`openms=45878`、`txfail=0`、`usb crc/errs=0`；当前仍用 `--no-rxba` 单帧路径且临时开启 BLE 诊断扫描/日志（待清理后抓完整 `[perf]` 基线）
- [x] 实验 125–171：BLE 空口与发现链路恢复；exp171 修复高重传慢态（20 ms 延迟 ACK、共存钉 Wi-Fi、BA 安全信道刷新），两次完整上传 31.35 s / 3.06 MB/s 与 37.84 s / 2.53 MB/s。
- [x] 实验 172/173：开启 D1s CE 硬件 AES-128-CTR 卸载（NIST 自检通过）；发现并修复 Melis 同步 bulk-IN 超时/取消导致 URB sem 断言卡死，改为异步 bulk-IN URB ring。完整上传 25.53 s、净吞吐 **3.76 MB/s**（开窗 6.10 MB/s，`out/perf/live173.log`，CRC `7c9d4a95`），`rx_retry=0.6%`、`commit=1 rc=0`、无 USB assert/PANIC。
- [x] 实验 174–177：storage POSIX fd 写与 HTTP 16 KiB 读块无显著 SD CPU 收益但保留；4 块 GHASH/256 KiB SD（175）回退；drop_sd 优先级 21→23（177）保留；`gcrypto` 分项计时显示 GHASH 2.82 s / CE 3.60 s（176）。
- [x] 实验 178–179：lwIP `PBUF_POOL` 16 KiB×24（178）在 `/Upload` TLS 握手时触发 Melis slab 堆 page fault，已完全回退；179 恢复完整上传 33.2 s / 2.65 MB/s（`live179.log`，CRC `d653ad3e`）。
- [x] 实验 180（`live180.log`，CRC `8b611ae9`）：CE 驱动新增 `do_aes_crypto_start/finish`，GCM 解密将 CE CTR 与 CPU GHASH 重叠；完整上传 **23.65 s / 主文件 3.71 MB/s**（perf `total_MBps=4.10`，开窗 7.20 MB/s），`commit=1 rc=0`，TLS CPU 4.87 s、main 5.06 s、RX 3.20 s、drop_sd 3.57 s。
- [x] 实验 181 接收路径零拷贝/跳过 TCP 校验和验证在 `/Upload` TLS 握手阶段触发 slab page fault，已完整回退；实验 182 恢复稳定（26.53 s / 主文件 3.31 MB/s，`live182.log`）。
- [x] 实验 183（CRC `8c4c4458`，`live183.log`）：`gcm_ghash_blocks()` 寄存器内连续多块 GHASH，`ghash_ms` 2.408→2.010 s、TLS CPU 4.67 s；完整上传 24.06 s / 主文件 3.65 MB/s（perf 4.04，开窗 6.71 MB/s），`commit=1 rc=0`。
- [x] 实验 184（CRC `fba21d89`，`live184.log`）：异步 SD 池 128 KiB×24=3 MiB；完整上传 **21.60 s / 主文件 4.07 MB/s**（perf `total_MBps=4.50`，开窗 6.65 MB/s），`commit=1 rc=0`；`feed_ms` 8.38→2.55 s，SD `fwrite_us=16.56 s`、`drain_us=67 ms`，TLS 4.69 s、main 5.08 s、RX 3.55 s、drop_sd 3.31 s。
- [x] 实验 185（CRC `43d3e111`）：6 MiB SD 池失败并在 `/Upload` TLS 握手阶段触发 slab page fault，已回退到 3 MiB（exp186 恢复稳定，`live186.log` 31.24 s / 2.81 MB/s，`feed_ms=660`）。
- [x] 实验 187/188（CRC `5ad7e35f`，`live188.log`）：`awdl_tcp_join` 跳过输入 TCP 校验和验证并展开输出校验和，main `bridge_us` 2002→1474 ms；修正 8852C RX `AX_RXD_BW_v1` 3-bit 解析，确认 `bw=2` 即 80MHz（旧 `bw=1` 是 2-bit 截断误报），`rate=0x119/0x118` 即 80MHz VHT2SS MCS9/8；D1s TX MCS 默认 7→9。34.49 s / 2.55 MB/s 本轮受 AWDL 开窗 58% 与供数限制，`commit=1 rc=0`。
- [x] 实验 189（CRC `4eda8d2e`，`live189.log`）：lwIP TCP 接收窗口 1 MiB→2 MiB（`TCP_RCV_SCALE=4→5`），`tcpwnd avg=1.76 MB min=940 KB`，`feed_ms` 5.28→1.90 s；22.58 s / 主文件 3.89 MB/s（perf 4.32，开窗 6.94 MB/s）。
- [x] 实验 190（CRC `b5b119a0`，`live190.log`）：A-MSDU 子帧零拷贝解析 + `awdl_tcp_join_offer_parts`，`bridge_us` 1428→1162 ms、main 4.30→3.94 s、RX 2.98 s；完整上传 21.98 s / 主文件 3.99 MB/s（perf 4.49，开窗 71%/6.27 MB/s），`rx_retry=2.2%`，80MHz MCS9/4，`commit=1 rc=0`。
- [x] 实验 191（CRC `e1eb86b6`，`live191.log`）：lwIP `PBUF_POOL_BUFSIZE=8192`（低于 16 KiB slab 大块阈值）；完整上传 **21.43 s / 主文件 4.10 MB/s**（perf `total_MBps=4.54`，开窗 60%/7.49 MB/s），`commit=1 rc=0`；`tcpwnd avg=1.80 MB min=910 KB`、`feed_ms=1210`；main 4.00 s、RX 3.18 s、TLS 4.79 s、drop_sd 3.26 s。
- [x] 实验 195/196：TLS 零拷贝读 + 固定槽 RX 环使完整上传达 **19.86 s / 4.42 MB/s**（`live195.log`）；异步 SD 数据块 64 B 对齐 + 128 KiB 传输使 `fwrite_us` 14.14→10.35 s、drop_sd CPU 3.31→1.90 s、`feed_ms` 2250→1080（`live196.log`，端到端受链路波动 19.92 s / 4.41 MB/s）；SDK 补丁更新至 `7f6b6f57`。
- [x] 实验 197（CRC `65bd6021`，`live197.log`）：USB bulk-OUT 改 16×8 KiB 可重用异步 URB 环（完成回收 + 取消/`clear_halt` 恢复，`txstats` 完成错误/in-flight 可见）；`tx_us` 613→235 ms、`tap_us` 687→302 ms、`txstats failed=0`；端到端 21.56 s / 4.07 MB/s 受 open 58%/7.80 MB/s 链路波动影响，USB TX 路径收益明确；SDK 源码提交 `2e5bcf2b`。
- [x] 实验 198（CRC `cb829843`，`live198.log`）：异步 SD 池保持 3 MiB 改为 12×256 KiB、`CONFIG_SDC_DMA_BUF_SIZE=256`；`fwrite_us` 10.35→9.21 s（约 9.5 MB/s）、drop_sd CPU 1.90→1.40 s、fwrite calls 671→336；端到端 22.68 s / 3.88 MB/s 受 open_MBps 6.96 链路波动影响。
- [x] 实验 199（CRC `d3eb78ac`，`live199.log`）：`lwipopts.h` 关闭入站 `CHECKSUM_CHECK_TCP`（保留合并 TCP 有效校验和与 TLS/FCS 校验）；`tcpip` 线程 CPU 730→420 ms（-42%），完整上传 21.43 s / 4.10 MB/s；SDK 源码提交 `216f3b74`。
- [x] 实验 200（CRC `765375c0`，`live200.log`）：按 FCM36/RW610 参考实现对齐 5G leaf MIF 字段（TLV4/TLV18 16 槽当前信道、`master_channel=149`、`flags=0x1800`、`remaining=down-48`、counter/ap_alignment、VHT TLV 顺序；保留 VHT80 2SS 与 2/s MIF 节流），新增 `slots_avg`；完整上传 **17.76 s / 主文件 4.94 MB/s**（perf 5.48，开窗 58%/9.44 MB/s），35 个采样全程 9/9 槽、retry 1.3%，**新最佳**。复测 `live200b.log` 24.39 s / 3.60 MB/s（slots 仍全 9，retry 4.7%）。
- [x] 实验 201（CRC `d1d39e35`，`live201*.log`）：上传期间每个开窗 slot 发 MIF（`mif_tx` 97→308），`slots_avg=9.15` 仍稳定 9 槽，20.45 s / 4.30 MB/s，无占空比收益，已回退。
- [x] 实验 202（CRC `dc82ab5b`，`live202.log`）：修复 retry-storm 误触发（原 8 帧/8 重传即中途 retune 导致 HTTP 400/卡住），改为连续 2 个采样 `calls>=64 && retry>=80%` 且 >=5 s 才重调；完整上传 18.27 s / 4.81 MB/s（slots_avg=10.83，retry 12.8% 仍完成，无 recover），保留稳定性修复；SDK 源码提交 `729cbc6f`。
- [ ] 实验 203/204（均回退）：正文遥测显示 iPhone 发送方向可从 9 槽中途升到 15 槽（`mask_or=0xfeff`、`slot8=6`、`mask_drops=1`），但遥测不影响吞吐（17.73 s / 4.95 MB/s 属链路波动），已移除；TX end guard 4→11.5 ms 复测 20.31 s / 4.32 MB/s、`rx_retry=1911`、`open_pct=60%`、`slots_avg=9.40`，无收益已回退。
- [ ] 实验 205（零间隙唤醒，已回退）：跨时隙边界跳过一次 1 tick 等待并立即进入下一轮，完整上传 19.39 s / 4.53 MB/s（perf 4.96，open 58% / 8.46 MB/s），`slots_avg=9.15`、`rx_retry=3150`，无收益已回退至实验 202。
- [x] 实验 206（GHASH 循环展开，CRC `90225771`，`live206.log`）：固定 7+8 字节迭代手工展开；完整上传 **17.02 s / 主文件 5.16 MB/s**（perf 5.74，open 68% / 8.41 MB/s），`ghash_ms=1721`（exp202 2014 / exp205 1884）、TLS CPU 3.40 s（3.91/4.26）、`rx_retry=1197`，为目前最佳；SDK 源码提交 `f79f2b38`。
- [x] 实验 192（`TCP_WND_UPDATE_THRESHOLD=TCP_MSS*16`，CRC `30e498a0`）：在 `/Upload` TLS 握手阶段再次触发同一 slab `z_freechunk` 堆损坏（`mbedtls_mpi_grow -> rt_calloc -> __internal_malloc`），上传失败，已回退到实验 191 配置。
- [x] 实验 193（custom pbuf 零拷贝，CRC `dd7ba30a`，`live193.log`）：22.67 s / 3.87 MB/s，main/RX/TLS CPU 无下降，已回退。
- [x] 实验 194（mbedTLS in_buf +3 对齐，CRC `98e0deb4`，`live194.log`）：CE AES-CTR 免源拷贝，`ce_ms` 1.62→1.02 s、TLS CPU 4.53→3.78 s；链路偏慢时 24.58 s / 3.57 MB/s，保留。
- [x] 实验 195（TLS 零拷贝读 + 128×16 KiB 固定槽 RX 环，CRC `31373d83`，`live195.log`）：完整上传 **19.86 s / 主文件 4.42 MB/s**（perf 4.95，开窗 58% / 8.47 MB/s），`commit=1 rc=0`；TLS 4.03 s、main 3.24 s、RX 2.54 s、drop_sd 3.31 s、tcpip 0.70 s、`feed_ms=2250`、`rx_retry=1.5%`；新最佳。
- [~] 下一步（逼近 10 MB/s）：继续降低 GHASH（2.12 s）、SD 写入 `fwrite_us=14.14 s` 与 `feed_ms`/main 剩余开销；复验发现/MGMT bulk-OUT 长时稳定性；定位 TLS 握手阶段偶发 slab 堆损坏根因。新环境拉取 SDK 后运行 `./scripts/apply-sdk-patch.sh` 即可编译实验 195 版本（不要运行 `new-board.sh`）。
- [x] VirtualBox OHCI 停止后两次用 `sudo ./scripts/recover-usb.sh` 恢复串口，无需重启。
- [~] 133/134：149/80 MAC 配置符合预期，133 基带先于 USB 停发；134 修正 TLV4 后仍不可见。下一步用独立网卡核对板端 MIF、mDNS 和首个对端响应。

## P5 · 产品化

- [ ] 开机自启、看门狗、异常恢复
- [ ] 传输进度 UI（LED / 屏）
- [ ] 吞吐 / 功耗 / 发热
- [x] 串口 OTA（`sfw`）；`[ ]` ADB/文件系统 OTA 与 FEL 恢复流程
- [ ] iOS / macOS 兼容矩阵

## 风险登记

| # | 风险 | 影响 | 缓解 |
|---|------|------|------|
| R1 | Melis USB Host 无 Wi-Fi 框架 | 8822CU 驱动移植量大 | 先 U 盘验证 HCD；按 URB 层适配 |
| R2 | 8822CU 以 USB3 枚举但 Melis 仅支持 USB2 | 速度下降或枚举失败 | 强制 USB2 / 换口/线 |
| R3 | vendor 驱动注入不稳定 | AWDL 无法实现 | 参考 libc0607 补丁；换 MT7612U |
| R4 | SD 卡文件系统（exFAT）缺失 | 大文件无法落盘 | 先 FAT32（4GB 分段） |
| R5 | USB1 VBUS 供电不足 | 模块复位/掉线 | 外供电 Hub / 确认原理图 |
| R6 | 64MB DDR / 无 MMU | TLS/归档内存紧 | 流式处理、裁剪 mbedTLS |
| R7 | Apple 身份/证书（contacts-only） | 只能 Everyone | 文档说明 |
| R8 | GPL 许可 | 发布义务 | 保留头文件，评估闭源策略 |
| R9 | BT 固件 `RTBTCore` 未解析 | 真机 BT 下载失败 | 按 `btrtl` 补 section 解析 |
| R10 | BLE 唤醒时序/Apple ID 不匹配 | 手机不触发 AirDrop | 用真机抓包校准 wake adv 与周期 |
| R11 | vendor TX 聚合/raw A-MPDU 未上真机 | 聚合不生效/速度低 | 已加 patch（16 槽 TX、raw A-MPDU helper），上板验证并调参 |
| R12 | 设备端无 Apple 签名证书 | iPhone 拒收非 Everyone / TLS | 先用自签证书 + Everyone；contacts-only 需 Apple 身份 |

## 备注

- 每次推进后更新本文件、DEBUG.md、README「当前状态」与 docs/ 相关章节。
- 宿主测试：`make -C tests && ./tests/test_airdrop`。
- 命令入口统一 `source env.sh`。
- 构建日志：`out/build-*.log`、`out/pack-*.log`。
