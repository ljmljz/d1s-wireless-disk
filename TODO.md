# TODO / 进度

> 最后更新：2026-12-20 · 阶段：**实验 82（接受 RX ADDBA + A-MSDU、立即 ACK、1 worker、绕过主机重排、主线程 3 帧批量 TX）同图 1.30 秒 ≈ 1.48 MB/s（9/16 时隙、open_MBps=2.52）为当前最佳。实验 88/89 证实 iPhone 自行切换 15/9/5/3 时隙，D1s 即使被接受为 root 也无法强制其保持高占空比；当前板卡为实验 90（CRC `1379d887`，回退直收与 force-master，master=follow），待测。见 [10 MB/s 优化计划](docs/07-performance.md)**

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
- [x] 实验 90（CRC `1379d887`，当前板卡）：回退直收与 force-master，`--diag --ack-now --no-rxreorder --rx-workers 1`、`master=follow`；同图复测因 iPhone 全程 5/16 时隙为 3.29 s ≈ 0.58 MB/s（`open_pct=36%`、`open_MBps=1.81`、`amsdu=577`、`RXPKT_OVF=0`），HTTP 200/`close_notify`/正式文件正常，确认配置无回归且整段上限受对端占空比主导
- [ ] 继续在 9/5 时隙下提高窗口内每时隙效率（当前最佳 `open_MBps=2.52`，9/16 要达 10 MB/s 需约 17.8 MB/s）：统计空口 MPDU/重传/ACK 周转时间线，评估 USB RX/OUT 隔离基准、TX ACK 批量与聚合、减少窗口边界丢帧；主机 CPU 统计约 0.3–0.4 s/1.3 s 而非唯一瓶颈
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
