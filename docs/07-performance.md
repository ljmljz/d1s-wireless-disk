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
