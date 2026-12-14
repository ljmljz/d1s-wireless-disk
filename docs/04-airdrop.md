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

## 本仓库组件接口

```
components/airdrop/
├── include/airdrop.h       顶层状态机
├── include/awdl.h          radio ops + peer 事件
├── include/opendrop.h      AirDrop 服务
├── include/airdrop_mdns.h  mDNS 发布
├── include/airdrop_crypto.h TLS/身份/哈希
└── src/*.c                 当前为骨架实现
```

`awdl.h` 的 `struct awdl_radio_ops` 是驱动与协议的解耦点：

```c
set_channel(chan); get_tsf(&us); tx_frame(buf, len); set_monitor(on);
```

P3 的 Go/No-Go 就是验证这组 ops 能否在 RTL8822CU（USB vendor driver）上实现。

## 实现顺序建议

1. AWDL 帧常量/解析（用 ESP32Drop 测试向量做单测，宿主机 `make -C tests`）；
2. election + sync 状态机（纯逻辑，可离线测试）；
3. 接 `awdl_radio_ops`（依赖 P3）；
4. mDNS 发布 + `/Discover`；
5. TLS + `/Ask` + `/Upload`；
6. Apple 归档解析与落盘；
7. 反向发送（可选，难度更高，需要 BLE/发现支持）。

## 性能

默认 AWDL 吞吐受时隙、无聚合、TCP 窗口限制。参考 nekodrop 的
Block Ack / A-MPDU / 80 MHz / MTU 1500 / 大缓冲做法，见
[07-performance.md](07-performance.md)。

## 合规与限制

- OWL / OpenDrop 为 GPL-3.0；ESP32Drop 为 0BSD。
- 只支持“所有人”可发现模式；不要承诺“仅联系人”。
- AirDrop 是 Apple 的私有协议，兼容性随系统版本变化，需持续回归测试。
- 不建议在未验证 AWDL 硬件能力前投入 UI/产品化。
