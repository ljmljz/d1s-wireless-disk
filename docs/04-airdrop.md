# 04 · AirDrop / AWDL 协议

## 协议栈

```
AirDrop (应用)
  ├── mDNS / DNS-SD：发现 _airdrop._tcp
  ├── HTTPS (TLS)：/Discover /Ask /Upload
  └── Apple 归档格式（.cpio? 实际为 Apple 的归档）
AWDL (链路)
  ├── Election / Sync / Channel sequence
  ├── IPv6 link-local (fe80::/64) + 邻居发现
  └── 802.11 vendor-specific action frames
Wi-Fi PHY/MAC
  └── monitor + frame injection + 固定信道 (6/44/149)
BLE
  └── Apple 设备靠 BLE 广播触发 AWDL/AirDrop 服务
```

## 关键点

1. **发现**：Apple 设备只有在收到 BLE 广播（或已开启“所有人”）后才启动 AirDrop 接收端。
   仅发 mDNS 通常不足以让 iPhone 主动发现你。
2. **TLS**：AirDrop 使用 TLS，证书/身份记录有 Apple 签名要求；
   “仅联系人”模式需要 Apple 签发的身份，开源实现一般只支持“所有人”。
3. **归档格式**：AirDrop 传输的是 Apple 的归档（含元数据/预览），不是裸文件。
4. **端口**：HTTPS 默认 8771（实现间可能不同）。
5. **IPv6**：AWDL 上是 IPv6 link-local，需要协议栈支持。

## 参考实现对照

### OWL（AWDL 链路层）

`third_party/owl/src/` 关键模块：

| 文件 | 作用 |
|------|------|
| `election.c` | 主节点选举（metric/counter） |
| `sync.c` | 时钟同步（TSF） |
| `channel.c` / `schedule.c` | 信道序列与调度 |
| `peers.c` / `state.c` | 邻居表与状态机 |
| `tx.c` / `rx.c` / `frame.c` | 帧构造/收发 |
| `ieee80211.h` | 802.11 帧定义 |

OWL 假设 Linux `AF_PACKET` + 支持 active monitor 的网卡。移植到 Melis 时，
需要把 `tx.c/rx.c` 的底层替换为 `awdl_radio_ops`。

### OpenDrop（AirDrop 应用层）

`third_party/opendrop/opendrop/` 关键模块：

| 文件 | 作用 |
|------|------|
| `server.py` | HTTPS `/Discover` `/Ask` `/Upload` |
| `client.py` | 发送端 |
| `discover.py` | mDNS 发现 |
| `airdrop.py` | 连接/证书/归档 |
| `util.py` | 归档解析、TLS |

### ESP32Drop / esp-owl（嵌入式参考）

ESP32Drop 在 ESP32-S3 上直接操作 802.11 帧实现 AirDrop，代码量小、依赖少，
对 Melis 的裁剪最有参考价值。`third_party/esp32drop/` 中可重点看：

- `testdata/*.inc`：BPLIST / DVZIP / mDNS 测试向量；
- 帧构造与 peer table 逻辑；
- 用测试向量验证你的解析器。

## 本仓库实现

```
components/airdrop/
├── include/airdrop.h        顶层状态机 + radio/BT 注入点
├── include/awdl.h           AWDL 状态机 / peer / election
├── include/awdl_window.h    timing / channel sequence 计算
├── include/awdl_frame.h     MIF / data frame 编解码
├── include/awdl_ba.h        Block Ack / A-MPDU
├── include/airdrop_mdns.h   DNS-SD 发布/发现
├── include/airdrop_ble.h    BLE wake 广播与周期
├── include/opendrop.h       HTTP / bplist / cpio / 流式上传
├── include/opendrop_client.h AirDrop 发送端 + transport hook
├── include/airdrop_archive.h cpio odc + DVZip 编解码
├── include/airdrop_crypto.h SHA-256 / 随机数
└── src/*.c                  已实现（宿主侧可测）

components/bluetooth/
├── include/bt_hci.h         HCI transport 抽象
├── include/bt_ble.h         LE advertising/scanning
└── src/*.c

components/webui/
├── include/webui.h          Web 页面 / API / POSIX 服务端
└── src/*.c

drivers/rtl8822cu/bt/
├── rtl8822cu_bt.h           USB BT transport / firmware API
└── rtl8822cu_bt.c           HCI USB 端点 + 0xfc20 固件下载
```

`awdl.h` 的 `struct awdl_radio_ops` 是驱动与协议的解耦点：

```c
set_channel(chan); get_tsf(&us); tx_frame(buf, len); set_monitor(on);
```

`airdrop.h` 的 `struct bt_hci_ops` 是 BLE 与控制器的解耦点；
RTL8822CU 侧由 `rtl8822cu_awdl_radio_ops()` 提供 `awdl_radio_ops`。
`airdrop_set_bt()` 启用 BT-first 流程：

```
WAKING  (advertise AirDrop wake adv)
   │  超时 / 收到 wake
   ▼
start_awdl() -> AWDL MIF / mDNS / HTTP
   │  WATCHING 超时
   ▼
stop_awdl() -> 回到 WAKING
```

BLE wake advertisement 为 24 字节 Apple 广播：

```
17 FF 4C 00 05 12 40 E5 32 0D 00 00 00 00 03 A1 7C 3B 90 5E 04 D2 68 00
```

其中偏移 15..18 为 4 字节 Apple ID，其余为模板/零。

## 聚合（Block Ack / A-MPDU）

`awdl_ba.c` 已实现：

- 802.11 Block Ack ADDBA Request/Response、DELBA 编解码（TID 0）；
- TX BA 状态机：bulk 触发、ADDBA 重试/超时/cooldown、QoS 数据封装、
  序列号提交、空闲 DELBA；
- A-MPDU delimiter + CRC8 打包/解包；
- A-MSDU 两帧打包（`awdl_ba_build_amsdu`）；
- RX 64 帧窗口与乱序重排（`awdl_on_rx_frame` / `awdl_on_rx_ampdu`）；
- `awdl_send_data()` 队列 + `awdl_radio_ops.tx_ampdu()` 聚合发送；
- `rtl8822cu_awdl_radio_ops()` 把 `tx_ampdu` 接到 `rtl8822cu_raw_tx_ampdu()`。

### RTL8852CU（Kestrel）出站发送实现（实验 247–284）

- **TX 描述符**：`devourer/src/kestrel/TxDescKestrel.h` 构建 AX V1 `WD+MPDU`，USB store-forward 帧需设置 `WD_PAGE`（wd_body dword0 bit7）与 `STF_MODE`；`AGG_EN`、`MAX_AGGNUM=63`（`TX_AMPDU_MAX=64`，匹配 iPhone ADDBA window=64；exp282→283 实测每 BA 平均 6.7→9.9 MPDU）、`AMPDU_DENSITY=7`（exp284 由 4 调为 devourer 调优默认值 7），并用 `DMA_TXAGG_NUM`（首 WD body dword1[14:8]）告诉固件本 URB 内包含的 `[WD+MPDU]` 块数（最多 9 块/URB，8B 对齐，避让 512B 边界）。
- **TX BA 会话**：`awdl_ba_tx` 在主机侧完成 ADDBA/DELBA/序号分配与 QoS 封装；多 peer 时必须把 AWDL 偏好锁定到目标 peer，并且只有该 peer 使用唯一 TX BA 会话（其他 peer 走 plain），避免会话被反复重置。**BAR 间隔 100 ms**（`AWDL_BA_BAR_INTERVAL_US=100000`，`BAR_EVERY=1024`、`BAR_KEEP=16`）用于推动 iPhone 的 BA 重排窗口；BAR 100 ms 使 80 MB 从 1.71–2.0 MB/s 提升到约 2.0 MB/s 基线，完整保留。
- **AWDL 调度与相位**：`awdl_sched.c` 采用 FCM363 `awdl_sync_wire_phase` 等价修正，以 RX 描述符硬件时间戳 `tsfl` 为基准，`delay=phy_tx-target_tx`；slot 计算 `elapsed += delay`，MIF live timing `phase -= delay`。TX 门控仍只按广告时隙（start 1.5 ms / end 15 ms guard）；iPhone 离开广告时隙即不回 ACK，peer-present 12 ms 扩展实测无效，已关闭为诊断（`presms/rxev/sbusy`）。
- **USB 批量 TX**：`send_packets` 将连续的 QoS 数据块打包为一个 bulk-OUT URB；主循环对数据帧采用加深 feed 策略（exp284：txq≥18 才唤醒，<18 帧且最老排队 <3 ms 暂缓，单次最多 drain 32 帧；`TX_BATCH_MAX=32`、`rtl8852cu_dev_tx_frames` clamp 32；ACK/mDNS 立即发），提升每次 flush 送入 Kestrel 的背靠背 MPDU 数（实测平均 ~18 帧/flush，基线 ~13），配合 `awdl_sched_tx_window_open` 的 guard，避免 Kestrel MAC 在 iPhone 离开 AWDL 时隙时静默丢弃队列中的帧。exp285 起批处理走 `RtlKestrelDevice::send_raw_frames` 快速路径：直接按原始 802.11 MPDU 追加 AX V1 描述符并拼接 URB，跳过 radiotap 往返与每帧临时 vector；exp286 将 USB TX slot 与 URB 扩到 32 KiB/最多 20 块（TX ring 16×32 KiB）；exp295 进一步扩到 **64 KiB/最多 32 块**，并削减 `poll_tap` 的 txq→eth 拷贝、`bridge_tx` 的 QoS 中间拷贝与 mbedTLS `out_buf` 未对齐导致的 CE 源缓冲拷贝；exp296 将大帧的 lwIP pbuf→txq 路径改为 `pbuf_ref()` 零拷贝引用队列（txq 仅存目的 MAC/ethertype/offset，小帧 ACK 仍保留 160 B 拷贝），并去掉 `awdl_output_ip6` 的中间 Ethernet pbuf，编码时直接从 pbuf 写入 AWDL 帧。exp294/295 起 `awdl_linkoutput` 对 TCP 数据在桥接队列达到 30 帧（exp294 为 18）时返回 `ERR_MEM`，由 lwIP 保留 unsent 段并在 ACK 重试，防止快速加密线程灌爆 Kestrel USB/MAC 队列。Devourer 文档的 WP-release drain 已存在于 `HalKestrel::set_host_rpr` + `StartRxLoop` 消费 `rpkt_type=7`，无需新增；RX ring/BA/调度未改动。
- **GCM 加密流水**：exp287/294 在 `gcm.c` 加密路径按 4 KiB 分块，CE AES-CTR 计算下一块时 CPU GHASH 当前块，仅优化发送加密方向；解密路径保持原逻辑。`ce_ms+ghash_ms` 由约 5.32 s 降至约 3.93 s。exp297 将 TLS `out_msg` 对齐到 64 B、chunk payload 调整为 16320 B（64 B 倍数），CE 驱动 clean/invalidate 语义经自检确认后加密流水直接写目标缓冲（`begin_direct`），省去 87 MB 级 CE 输出回拷与软件尾块；`ce_ms+ghash_ms` 进一步降至 3.06–3.17 s、`sw_ms=0`。
- **TCP/IP 耗时修复**：lwIP 慢定时器 500 ms 下原 `pcb->rto=3` ticks=1.5 s；改为 ACK 后 1 tick=500 ms、初始/退避上限 2 ticks（≤1 s）。`tcp_out.c`/`ip6.c` 增加 `tcp_route`/源地址失败诊断及单 netif 回退，避免瞬态 `EHOSTUNREACH(113)` 直接杀上传。
- **发送线程路径**：`opendrop_client_send_path` 用 POSIX `open/read` + 256 KiB 64B 对齐静态缓冲 + 256 KiB 栈双缓冲预读线程（`pf_read_cb` 传 `ctx=&fc.pf`），chunked `/Upload` 单 16 KiB TLS 记录封装；`opendrop_tls.c` 走 mbedTLS AES-128-GCM + CE AES-CTR 卸载。
- 结果：10 MiB 最佳 `3.50 MB/s`（exp264，2.995 s）；**80 MB `/mnt/E/airdrop/IMG_4274.MOV`（87,820,487 B）当前最佳：RX exp304 9.670 s / 9.080 MB/s（`total_MBps=10.01`、`open_MBps=10.71`、全程 15 槽）；TX exp297 header→last progress 12.557 s / 6.931 MB/s、upload end 13.712 s / 6.405 MB/s**（RX 演进：exp297 基线 18.100 s / 4.852；exp298 16.550 s / 5.306；exp299 13.370 s / 6.569；exp300 12.660 s / 6.937；exp302 11.260 s / 7.800；exp304 9.670 s / 9.080；TX exp296 13.440 s / 6.476，exp295 13.807 s / 6.303，exp294 15.885 s / 5.479；详见 `docs/07-performance.md` §8–§17）。RX 方向瓶颈已从 SD 写卡/反压（`wait_ms=1963`、`fwrite_us` 7.35 MB/s）转到单核 CPU 与 TCP 窗口：16 MiB 异步 SD 环 + `drop_sd` 优先级 20 后 `wait_ms=0`、`fwrite_us` 6.18–6.33 s（约 14 MB/s）；4 MiB TCP 接收窗口/scale 6 使 `tcpwnd avg≈3.8 MB`；热路径 `-O2`；exp303 将 RX 驱动环改无锁 SPSC 并把 TSF 改 seqlock，exp304 将 TCP join 直接写入 PBUF_POOL 链并在 `CHECKSUM_CHECK_TCP=0` 下跳过合并校验和重算，`flush_ms 628→271 ms`、main 2.30→1.96 s、RX 2.24→1.75 s。当前 RX（9.08 MB/s）已高于 TX 最佳（6.93 MB/s）；剩余主要瓶颈为 server GHASH/CE 与单核 CPU（idle 8%）；9 槽场景和 TX 回归仍待复测。详见 `docs/07-performance.md` §8–§17 与 `DEBUG.md` §5.31–5.33。

硬件路径：`scripts/patch-rtl8822cu-vendor.py` 为 libc0607 增加
`rtl8822cu_monitor_xmit_mpdus()`（多 MPDU 各带 TXDESC 的 USB 聚合，首帧
`AGG_EN/MAX_AGG_NUM/DMA_TXAGG_NUM`）并把 `NR_XMITBUFF` 从 4 提到 16；
`monitor_tx_ampdu` 解析 A-MPDU 后调用该 helper，失败时 `awdl_tx_flush()`
仍回退单帧。详见 `docs/07-performance.md`，待真机验证。

## 完整流程（BLE → 连接 → 传输）

```
airdrop_start()
  └─ BLE advertise AirDrop wake（可同时 scan）
       └─ 收到对端 wake adv 或 advertise 超时
            └─ start_awdl()：monitor + ch6/44/149 + MIF + mDNS
                 └─ 对端出现在 AWDL/mDNS 邻居表（连接阶段）
                      ├─ 入站：iPhone /Ask + /Upload -> DVZip 解码 -> cpio -> SD
                      └─ 出站：Web/API -> airdrop_send_file -> /Ask + chunked /Upload
                           └─ WATCHING 超时 -> stop_awdl -> 重新 BLE advertise
```

BLE 唤醒在宿主测试中由 `sim_hci_inject_adv()` 注入；真实设备走 RTL8822CU
BT HCI。AirDrop 的“连接”是 BLE 唤醒后 AWDL 链路 + mDNS/HTTP(S) 连接，
不是 BLE GATT 数据传输。

## 双向传输与 Web 端

- 入站：`opendrop_handle_http()` 支持 `/Discover`、`/Ask`、`/Upload`，
  `/Upload` 自动识别 chunked、gzip、DVZip blocks 与原始 cpio。
- 出站：`opendrop_client_send_file()` 构造 Ask binary plist、cpio odc、
  DVZip(zlib) 并发送 chunked `/Upload`；传输层由
  `struct opendrop_transport_ops` 注入。
- Web：`components/webui` 提供 `GET /`、`GET /api/peers`、
  `POST /api/send`；`apps/airdropd` 默认监听 `:8080`，PC 浏览器上传文件后
  调用 `airdrop_send_file()` 转给选中的 iPhone。
- 传输：`opendrop_tls.c` 提供 TCP + mbedTLS（`-DAIRDROP_USE_MBEDTLS`）客户端；
  `opendrop_server.c` 提供 HTTP(S) 接收服务器（默认 8771，支持 keep-alive 与
  chunked）。`platform_airdrop_transport()` / `platform_airdrop_server_config()`
  从 `/mnt/airdrop/airdrop_cert.pem` 与 `airdrop_key.pem` 加载自签身份；
  `scripts/gen-airdrop-cert.sh` 可生成测试证书。宿主测试使用明文 loopback；
  真机 iPhone 需要启用 TLS 并部署证书。
- 流式：发送端 `opendrop_client_send_reader/path` 按 64 KiB 分块读文件、
  流式 cpio + DVZip，不再整文件驻留内存；Web 服务对 >256 KiB 请求落临时文件
  后调用 `airdrop_send_file_path()`。接收服务器目前按请求缓存（默认上限
  32 MiB，`max_request` 可调）。

## 当前实现边界

- 宿主侧已验证：AWDL/MIF/window/election、mDNS、HTTP 入站/出站、cpio/DVZip、
  BLE wake 早启动、Block Ack/A-MPDU/A-MSDU 逻辑、Web 页面/API/服务端、
  RTL8822CU BT HCI 与 `RTBTCore` 固件解析。
- 未上板：真实 802.11 raw TX/RX、vendor USB TX 聚合/ring 深度、
  RTL8822CU BT USB 端点、mbedTLS 真机握手、Apple 身份/证书。
- 当前 HTTP 宿主测试是明文模拟；TLS 传输由平台 `transport` 接口补齐。

## 后续顺序

1. 真机验证 RTL8822CU Wi-Fi raw TX + BLE HCI；
2. 验证 `rtl8822cu_vendor_libc0607_bind()` 的 monitor/channel/TSF/TX 注入与
   TX 环深度/聚合；
3. 补 TLS + Apple 身份策略；
4. Apple 归档元数据/预览解析；
5. 反向发送（可选）。

## 性能

默认 AWDL 吞吐受时隙、无聚合、TCP 窗口限制。参考 nekodrop 的
Block Ack / A-MPDU / 80 MHz / MTU 1500 / 大缓冲做法，见
[07-performance.md](07-performance.md)。

## 合规与限制

- OWL / OpenDrop 为 GPL-3.0；ESP32Drop 为 0BSD。
- 只支持“所有人”可发现模式；不要承诺“仅联系人”。
- AirDrop 是 Apple 的私有协议，兼容性随系统版本变化，需持续回归测试。
- 不建议在未验证 AWDL 硬件能力前投入 UI/产品化。
