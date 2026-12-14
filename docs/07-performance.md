# 07 · 吞吐优化（参考 nekodrop）

> 参考：[zheznanohana/nekodrop](https://github.com/zheznanohana/nekodrop)（GPL-2.0）
> 本地：`third_party/nekodrop/`
> 重点：`docs/HOW-IT-WORKS.md`、`docs/TESTING.md`、`docs/MT7922.md`、`docs/RTL8922AE.md`

## 为什么 AirDrop 默认很慢

1. **AWDL 是时隙协议**：节点按 Availability Window (AW) 跳信道。iPhone 可能只给你
   16 个时隙中的 4 个（25%），甚至更少；有效带宽直接按比例缩水。
2. **半双工 + 跳信道 RTT 高**：TCP 窗口/慢启动在 20–100 ms 级 RTT 下被限制。
3. **默认没有聚合**：没有 Block Ack / A-MPDU 时，每个时隙只能发几帧。
   nekodrop 记录非聚合 PC→iPhone 仅 ~280 KB/s。
4. **单线程拷贝/小缓冲**：用户态 ring、TAP 写入、socket buffer 都会成为瓶颈。

## nekodrop 的关键手段（按收益排序）

### 1. RX Block Ack + 重排序缓冲（接收方向最大杠杆）

- 接受对端 `ADDBA Request` 时设置 **`amsdu = 0`**，启用硬件 RX BlockAck，
  避免 A-MSDU 导致的丢包。
- 主机侧实现 **64 帧窗口的重排序缓冲**（`rx_ba_reorder`），处理乱序、BAR、
  20 ms 信道空档超时。
- 实测 MT7922：iPhone→PC 从 ~1 MB/s 提升到 **15–41 MB/s**。

### 2. TX A-MPDU + TX Block Ack（发送方向最大杠杆）

- 发起 `ADDBA`，建立 TX BA session；按 TID 聚合。
- 结合 **VHT80 / HE80** 与 **MTU 1500**。
- nekodrop 实测：非聚合 PC→iPhone ~280 KB/s；开启 TX A-MPDU 后
  单次突发 6.78 MB / ~4 s（~1.7 MB/s），继续调 MCS/AMSDU 可达 **20–50 MB/s**。

### 3. 带宽/帧长

- 5 GHz + 80 MHz（VHT80/HE80）优先；2.4 GHz 在拥塞时明显更差。
- MTU 1500；避免把 AWDL 小 MTU 留给 TCP。

### 4. 缓冲与数据面

- 放大 TCP 收发缓冲（Windows 默认 ~64 KiB 会把跨时隙吞吐限制在 ~0.55 MB/s）。
- 大 ring（nekodrop 用 8 MiB Wintun ring）+ **双异步 writer**，避免单线程拷贝。
- 启用 GRO/TSO 类聚合（视平台）。
- 一次拷贝/零拷贝 DMA，避免每帧分配。

### 5. 时隙与共存调度

- 尽量让 AWDL 与 Wi-Fi STA 同信道，减少跳频空档。
- iOS 在传输初期可能给 16/16 时隙，随后回落到 4/16；吞吐曲线会阶段性下降，
  这是协议行为，不是丢包。
- 速率控制（MCS）+ EDCA TXOP 调优。

### 6. 传输后 BLE 重触发

- 大文件传完后重新发 BLE 广播，让 iPhone 重新出现/保持可发现。

## nekodrop Realtek 提速提交分析（2026-12）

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

### 与本项目的落点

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

## 对本项目（LCPI-PC-F133 + RTL8822CU USB + Melis）的映射

| nekodrop 手段 | 本项目落点 | 难度 |
|---------------|-----------|------|
| RX Block Ack + 64 帧重排 | `drivers/rtl8822cu/port` + vendor 驱动 RX 路径 | 高（需驱动暴露 BA/聚合） |
| TX A-MPDU + TX BA | 同上，TX 路径 | 高 |
| VHT80 + MTU 1500 | 驱动/固件配置 + lwIP MTU | 中 |
| TCP 缓冲/GRO | lwIP 配置 + `components/airdrop` 流式读写 | 中 |
| 零拷贝/大 ring | Melis USB DMA + 固定 URB/包池 | 中 |
| 时隙/共存调度 | AWDL 状态机（`components/airdrop/src/awdl.c`） | 高 |
| BLE 重触发 | RTL8822CU BT + HCI | 中 |

### D1s 侧的现实约束

- 8822CU 是 2x2 11ac（理论 867 Mbps），但 **USB 主机 + C906 + 64 MB DDR**
  会让实际上限远低于理论值；USB 2.0 回落时上限更低。
- Melis 的 lwIP/驱动若没有聚合，预计只能到 **几 MB/s**；
  先打通功能，再按上表逐项加 BA/AMPDU。
- 优先做 **RX**（手机→设备）方向，这是分享盘的主路径，也是 nekodrop 收益最大的方向。

## 测试方法（务必可复现）

参考 `third_party/nekodrop/docs/TESTING.md`：

- 固定文件大小（如 100 MB / 846 MB），记录方向、信道、模式、A-MPDU 开关；
- iPhone 解锁、AirDrop 面板打开；
- 记录：总耗时、净吞吐、丢包/重传、Block Ack 比例、时隙占用；
- 区分「启动/接入阶段」与「稳定传输阶段」，不要把接入慢算成吞吐；
- 多次取中位数，保存原始日志到 `out/perf/`。

## 许可提醒

nekodrop 为 GPL-2.0。可以学习算法与调参思路；直接复用代码需遵守 GPL。
优先把结论落到我们自己的实现与测试里。
