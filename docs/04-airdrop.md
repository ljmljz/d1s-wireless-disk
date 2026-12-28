# 04 · AirDrop / AWDL 协议与实现

> 最后更新：2026-12-28
>
> 本文件说明 **AirDrop/AWDL 协议、代码结构和实际数据路径**，当前主选无线模块为 **RTL8822CU（`RTL_WIFI_DRIVER=8822cu` 默认）**，RTL8852CU Kestrel 保留兼容/回归（`RTL_WIFI_DRIVER=8852cu`）；协议栈运行于 Melis lwIP。
> 性能数据与实验过程见 [07-performance.md](07-performance.md)；板卡操作/排障见 [DEBUG.md](../DEBUG.md)；计划见 [TODO.md](../TODO.md)。

## 1. 协议栈

```text
AirDrop 应用层
  ├── mDNS / DNS-SD：发布 _airdrop._tcp，交换 peer/端口
  ├── HTTPS (TLS 1.2)：/Discover、/Ask、/Upload
  └── Apple 归档：DVZip 压缩块 / CPIO odc 条目 + AppleDouble 元数据
AWDL 链路层
  ├── Election / Sync / Channel sequence（TLV4/TLV18/MIF）
  ├── IPv6 link-local (fe80::/64) + NDP/ICMPv6
  └── 802.11 vendor-specific action frames
Wi-Fi PHY/MAC（RTL8822CU 主选 / RTL8852CU 兼容）
  └── monitor/raw TX + RX、固定信道（6/44/149）、TSF、硬件 ACK/BlockAck、A-MPDU/A-MSDU
BLE（RTL8822CU / RTL8852CU BT）
  └── Apple wake advertisement / scan，负责被 iPhone 发现与唤醒
```

### 关键点

1. **发现**：iPhone 主要通过 BLE 广播触发 AirDrop/AWDL 服务；仅发 mDNS 不足以稳定被主动发现。
2. **TLS**：AirDrop 使用 TLS；开源实现一般只能使用自签身份并开启“所有人”可发现，联系人模式需要 Apple 签发身份。
3. **归档**：AirDrop 传的是 Apple 归档（DVZip/CPIO + 元数据），不是裸文件；当前接收端保存主文件与 `._*` AppleDouble。
4. **端口**：HTTPS 默认 8770/8771（TLS listener）；mDNS 5353；WebUI `:8080`。
5. **IPv6**：AWDL 上使用 IPv6 link-local；由 lwIP 提供协议栈与邻居发现。
6. **AWDL 时隙**：iPhone 自行决定 15/9/5/3 槽占空比，D1s 跟随并只在有效开窗内收发；不能强制对端保持高占空比。

## 2. 参考实现对照

| 参考 | 作用 | 本仓库使用方式 |
|---|---|---|
| OWL（GPL-3.0） | AWDL 链路层、election/sync/channel/schedule/frame | 对照协议字段与调度；Melis 上用 `awdl_radio_ops` 替换底层 |
| OpenDrop（GPL-3.0） | AirDrop 应用层 `/Discover`/`/Ask`/`/Upload` | 对照 HTTP/TLS/归档流程 |
| ESP32Drop / esp-owl（0BSD） | 嵌入式 AirDrop，小依赖 | 对照帧构造、测试向量与精简实现 |
| nekodrop（GPL-2.0） | 高吞吐 BA/A-MPDU/ring 思路 | 仅参考算法与调参结论，见 07-performance §3（历史资料） |

## 3. 本仓库实现结构

```text
apps/airdropd/src/
├── main.c                主循环/状态机、诊断开关、[perf] 统计、UDP/HTTP/Wi-Fi 桥接
├── airdrop_run.cpp       线程入口与默认参数（--diag --rx-workers 1 --rx-reorder-timeout-ms 5 \
│                         --channel 149 --width 80 --tx-ampdu）
├── awdl_bridge.c/.h      AWDL 数据面桥接：RX 解析/A-MSDU/重排/交付 lwIP，TX 队列/pbuf 零拷贝/软背压
├── awdl_tcp_join.c/.h    RX 连续 TCP 段合并，直写 lwIP PBUF_POOL 链
├── awdl_sched.c/.h       AWDL 开窗/时隙调度、MIF 与 FCM363 wire-phase
├── mdns_responder.c/.h   mDNS/DNS-SD 响应
└── platform_melis.c      Melis 平台适配

components/airdrop/src/  （头文件在 include/）
├── airdrop.c            顶层状态机/BLE→AWDL 流程
├── awdl.c               AWDL peer/election/调度基础
├── awdl_frame.c         MIF/管理帧与 802.11 帧编解码
├── awdl_ba.c            ADDBA/DELBA、TX BA、A-MSDU/A-MPDU、QoS
├── awdl_rx_reorder.c    RX 64 帧重排窗口
├── airdrop_mdns.c       mDNS 服务发布/解析
├── airdrop_ble.c        BLE wake 广播/扫描
├── airdrop_archive.c    DVZip/CPIO 编解码
├── airdrop_crypto.c     基础哈希/随机数
├── airdrop_crypto_hw.c  D1s CE AES-128-CTR 驱动封装（start/finish + direct-out）
├── opendrop.c           /Discover、/Ask、/Upload 与归档处理
├── opendrop_server.c    HTTPS/HTTP 接收服务器（chunked/keep-alive）
├── opendrop_client.c    反向发送端（Ask + 流式 /Upload）
└── opendrop_tls.c       mbedTLS TCP+TLS transport（客户端/服务端）

components/bluetooth/    BT HCI transport 抽象 + BLE advertising/scanning
components/webui/        Web 页面/API（GET /、/api/peers、POST /api/send）
components/storage/      SD 卡接收文件落盘 + 异步 SD 环形缓冲
drivers/rtl8822cu/       RTL8822CU 主选驱动（默认，devourer / Jaguar3 + USB / BT / RX 环）
drivers/rtl8852cu/       RTL8852CU Kestrel 兼容/回归驱动
├── rtl8852cu_devourer.cpp   Melis 驱动封装、RX poll/TSF/BA/统计
├── port/melis_rx_ring.h     128×16 KiB 固定槽 RX 环（无锁 SPSC）
├── port/rtl8852cu_usb_melis.c  异步 bulk-IN/bulk-OUT URB、串口升级
├── port/rtl8852cu_awdl.c    awdl_radio_ops 适配
└── bt/                     BT 固件/控制/共存
```

### 驱动/协议解耦点

- `struct awdl_radio_ops`（`awdl.h`）连接 AWDL 与 Wi-Fi 驱动：`set_channel`、`get_tsf`、`tx_frame`、`set_monitor` 等；RTL8822CU 由 `drivers/rtl8822cu/` 提供（默认），RTL8852CU 由 `rtl8852cu_awdl.c` 提供（兼容）。
- `struct bt_hci_ops`（`airdrop.h`）连接 BLE 与控制器；随主选驱动使用 RTL8822CU / RTL8852CU BT。
- 传输层通过 `struct opendrop_transport_ops` 注入；默认 `opendrop_tls.c` 使用 mbedTLS + lwIP TCP。

## 4. 接收（RX）数据路径：iPhone → D1s → SD

```text
iPhone AWDL 空口
  └─(80 MHz, VHT, A-MPDU/A-MSDU, 硬件 RX BA)─> RTL8852CU (bulk-IN 异步 URB)
       └─> driver RX 解析/聚合 -> 128×16 KiB 无锁 SPSC 环 (melis_rx_ring.h)
            └─> main 主循环 poll: rtl8852cu_dev_poll()
                 ├─ awdl_rx_reorder: 64 帧乱序重排（5 ms 超时）
                 └─ awdl_bridge RX: A-MSDU 子帧解析、IPv6/TCP 过滤
                      ├─ 连续同流 TCP 段 -> awdl_tcp_join 直写 lwIP PBUF_POOL 链
                      │     （收尾更新 IPv6 长度、pbuf_realloc；CHECKSUM_CHECK_TCP=0 跳过重算）
                      ├─ 非合并的小帧 -> bridge_emit_eth() 拷贝交付
                      └─ netif.input -> lwIP tcpip -> mbedTLS GCM 解密
                           └─ HTTP chunked 解析/DVZip+CPIO/AppleDouble -> storage
                                └─ 异步 SD 环 (64×256 KiB, 64 B 对齐) -> drop_sd -> FAT/SD
```

关键实现：
- **RX 环**：exp303 起单生产者/单消费者 `std::atomic` head/tail，满时丢最新帧避免与并发 peek 冲突；`rtl8852cu_dev_poll` 不再持 `rx_mu`；TSF 用 seqlock 发布/读取，`raw_get_tsf()` 无锁。入队拷贝使用 `airdrop_fast_copy()`（源/目的地址模 8 不一致时仍用对齐字拷贝，避免 newlib `memcpy` 退化为逐字节循环）。poll 统计每次 poll 批量原子更新；AirDrop 初始化通过 `SetRxQualityMonitoring(false)` 关闭未使用的 devourer 链路质量/天线路径统计。
- **重排与 BA**：RTL8852CU 接受 RX ADDBA（`hw_ba=1`），处理 A-MSDU 子帧；`awdl_rx_reorder.c` 维护 64 帧窗口，5 ms 超时推进，统计 `timeouts/missing/late`，并缓存最近 session 避免热路径遍历。`awdl_sched_rx_window_slot()` 一次查询合并开窗/时隙统计；桥接重复序号诊断扫描仅对 retry 帧执行。
- **TCP join**：`awdl_tcp_join.c` 不再维护 32 KiB 线性 `buf`，首段分配 lwIP `PBUF_POOL` 链并原地填写，后续段按偏移写入，`awdl_tcp_join_finish()` 返回 pbuf 链；因 lwIP 入站 `CHECKSUM_CHECK_TCP=0`，不再对 90 MB 合并数据重算 TCP 校验和。join 缓存首段 eth/ip6/tcp 头与 tail pbuf/offset，追加数据走 `airdrop_fast_copy()` 顺序写入。
- **解密**：mbedTLS AES-128-GCM（RX）；D1s CE 负责 AES-CTR，CPU 做 GHASH（单块 8-bit Shoup 展开）。TLS 1.2 GCM 把 `in_msg`（`in_buf+13+显式 IV 8 B`）对齐到 64 B，并分配独立的 64 B 对齐解密缓冲 `in_dec`；仅 APPLICATION_DATA 记录把 GCM 解密输出指向 `in_dec`（`in_msg` 保留密文），CE `begin_direct` 直写明文的同时 CPU 对密文做整段 GHASH（`wait≈0`、无 87 MB 回拷），`ssl_tls.c` 通过 `in_plain/in_offt` 把明文交给 `mbedtls_ssl_read_ptr()`，再由 HTTP/归档层零拷贝消费。记录不足 64 B 的尾块与握手/告警记录仍走原有软件/bounce 回退路径。CE 驱动复用静态任务描述符，源缓冲 clean 保留（密文写回 DRAM 必需），目的缓冲开始前用 invalidate 代替 clean（CE 整段覆盖），key 未变化跳过 key clean。
- **存储**：`components/storage/src/storage.c` 使用 16 MiB 异步环形缓冲（64×256 KiB，64 B 对齐），`drop_sd` 优先级 20（高于 RX/TLS 22，低于 main 15/tcpip 12；exp316 降为 23 实测块周转变慢、`wait_ms=964`，保持 20）；DVZip 8 KiB 输出块写入 SD 块使用 `airdrop_fast_copy()`（错位时仍走对齐字拷贝）；`storage_close` 汇报 `wait_ms/copy_ms/fwrite_us/drain_us/close_rename_us/commit/rc`。仅 RX 写路径使用该环。
- **TCP 窗口**：`RT_LWIP_TCP_WND=1460*2800`（4,088,000 B），`TCP_RCV_SCALE=6`；发送缓冲 `RT_LWIP_TCP_SND_BUF=1460*1400` 保持不变。

## 5. 发送（TX）数据路径：D1s → iPhone

```text
Web/API 上传文件 -> airdrop_send_file_path()/opendrop_client_send_path()
  ├─ SD 读：POSIX read + 静态 256 KiB 64 B 对齐缓冲（双缓冲预读，上下文 ctx=&fc.pf）
  ├─ 归档：流式 CPIO odc + DVZip(zlib) + chunked /Upload
  ├─ TLS：mbedTLS AES-128-GCM，out_msg 64 B 对齐，chunk 16320 B（64 B 倍数）
  │       CE AES-CTR 计算下一 4 KiB 块 + CPU GHASH 当前块，ce begin_direct 直写目标缓冲
  └─ lwIP -> awdl_bridge TX
        ├─ txq 大帧使用 pbuf_ref() 零拷贝引用（小帧 ≤160 B 拷贝）
        ├─ awdl_linkoutput: 桥接 TCP 数据队列 ≥30 帧时返回 ERR_MEM 做软背压
        └─ awdl_output_ip6: 去掉中间 Ethernet pbuf，直接编码 AWDL 帧
             └─ tx_slot 编码至 g_txb -> Kestrel send_raw_frames / 64 KiB URB（最多 32 块）
                  └─ RTL8852CU TX BA（ADDBA/BAR 100 ms/A-MPDU ≤64）-> 空口 -> iPhone
```

关键实现：
- **TX BA/A-MPDU**：`awdl_ba.c` 负责 ADDBA/DELBA、QoS 封装与序号；`TX_AMPDU_MAX=64` 匹配 iPhone 64 帧 BA window 与 Kestrel 硬件上限；BAR 间隔 100 ms（`AWDL_BA_BAR_INTERVAL_US=100000`）。
- **调度与相位**：`awdl_sched.c` 采用 FCM363 `awdl_sync_wire_phase` 等价修正，使用 RX 描述符硬件 TSF（`tsfl`）与 `phy_tx-target_tx` delay；开窗 guard 保护末尾提交；MIF 字段按 FCM36/RW610 对齐（TLV4/TLV18 16 槽、`flags=0x1800`、VHT TLV 顺序等）。
- **USB TX**：`RtlKestrelDevice::send_raw_frames`/`append_*_txdesc` 直接构建 AX V1 描述符并拼接 URB（64 KiB、最多 32 块、TX ring 16 槽）；异步 bulk-OUT URB 完成回收，失败取消 + `clear_halt` 恢复。
- **加密卸载**：`gcm.c` 仅加密方向做 4 KiB CE/GHASH 流水；`airdrop_crypto_hw.c` 初始化自检校验 64 B 对齐 in-place 直写，失败自动回退 bounce；`out_buf` 原始指针保存在 `out_msg-24`。
- **lwIP**：`TCP_SLOW_INTERVAL=500 ms`、初始化/ACK 后 RTO 1 tick（上限 2 ticks），`tcp_route`/`ip6_output_if` 带单 netif/源地址回退；`RT_LWIP_ETHTHREAD_MBOX_SIZE=64`。

## 6. 完整流程（BLE → AWDL → 传输）

```text
airdrop_start()
  └─ BLE advertise AirDrop wake（可同时 scan）
       └─ 收到对端 wake/超时
            └─ start_awdl()：ch149/80 + MIF + mDNS + HTTPS(8770/8771) + WebUI(8080)
                 ├─ 对端出现在 AWDL/mDNS 邻居表
                 ├─ 入站：/Ask -> /Upload -> DVZip/CPIO -> SD 保存
                 └─ 出站：/Ask + chunked /Upload -> iPhone
                      └─ WATCHING 超时 -> stop_awdl -> BLE advertise
```

AirDrop 的“连接”发生在 BLE 唤醒后的 AWDL 链路 + mDNS/HTTPS。Web 端可查看 peer 并发起反向发送；`POST /api/send` 接收本地文件后调用反向发送流程。

## 7. 当前实现边界

**已上板验证**
- RTL8852CU raw TX/RX、AWDL 发现、TSF、硬件 ACK/BA；iPhone 真机可发现 `RTL8852CU-Drop`
- 入站 `/Discover`、`/Ask`、`/Upload`、TLS 1.2、DVZip/CPIO、AppleDouble 与 SD 卡落盘（80 MB 文件）
- 出站发送、Web/API 触发、流式读/归档/TLS、chunked 上传
- RX/TX 性能见 07-performance §0（RX exp315 7.97 s / 11.02 MB/s，80 MB 单次/15 槽；TX exp297 12.56 s / 6.93 MB/s）

**未完成/限制**
- 仅“所有人”可发现；联系人模式 Apple 身份/证书未实现
- Apple 归档元数据/预览解析未实现（只保存主文件与 AppleDouble）
- 9/5 槽场景性能、100 MB × 5 次稳定验收与 TX 回归待完成
- 长时稳定性、偶发 USB0 gadget 断言与 TLS 握手 slab 堆根因仍需跟踪
- 旧 RTL8822CU vendor 驱动/附加补丁仅保留兼容，不是当前性能路径

## 8. 合规与限制

- OWL / OpenDrop 为 GPL-3.0，nekodrop 为 GPL-2.0；复用代码前需评估许可义务。
- 仅支持“所有人”模式；不要承诺“仅联系人”。
- AirDrop 是 Apple 私有协议，兼容性随 iOS/macOS 版本变化，需持续真机回归。
- 当前不建议在完成长时稳定性与 10 MB/s 验收前投入产品化 UI。
