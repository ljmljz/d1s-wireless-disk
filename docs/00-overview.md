# 00 · 项目总览

## 目标

把 **LCPI-PC-F133（F133/D1s）+ RTL8822CU(USB) + 16 MiB SPI NOR + SD 卡** 做成一个「AirDrop 分享盘」：

1. 设备默认从板载 16 MiB SPI NOR 启动（Melis 系统/应用）；
2. iPhone/Mac 通过隔空投送把文件发到设备，设备把文件写入 TF 卡座上的 SD 卡（SDC0，FAT16 UDISK 挂载 `/mnt/E`）；
3. （可选）设备把本地文件反向投送给附近的 Apple 设备。

## 系统分层

```
+-------------------------------------------------------------+
| apps/airdropd            主守护进程 / 状态机 / 配置          |
+-------------------------------------------------------------+
| components/airdrop       AWDL · mDNS · HTTPS · Apple 归档    |
| components/storage       文件落盘/索引                       |
| components/ui            LED/屏/按键                         |
| components/wifi          STA/AP/monitor 模式管理             |
+-------------------------------------------------------------+
| drivers/rtl8822cu        USB vendor driver + Melis 适配层     |
+-------------------------------------------------------------+
| Melis 4.0 (RT-Thread 内核 + 全志中间件 + lwIP)               |
+-------------------------------------------------------------+
| F133 (RV64GC C906) + USB1 Wi-Fi + SDC0 SD + SPI NOR          |
+-------------------------------------------------------------+
```

## 关键事实

- **AirDrop 不是普通 HTTP 服务**：它跑在 AWDL（Apple Wireless Direct Link）之上，
  使用 IPv6 link-local + mDNS + TLS/HTTPS，且发现依赖 Apple 的 BLE 广播。
- **AWDL 需要 raw 802.11**：monitor + 注入 + 固定信道 + TSF 同步。
  这是本项目最大的技术风险，必须先做 Go/No-Go。
- **RTL8822CU 用 vendor driver（不是 rtw88/mac80211）**：Melis 没有 cfg80211。
  vendor 驱动需移植到 Melis USB Host；普通 monitor 不够，还要 per-frame TX injection。
- **板载 TL8189（SDC1）禁用**：TF 座留给 SD 卡，USB1 给 8822CU。
- **启动介质为 16 MiB SPI NOR**：SD 卡不再承担启动（boot0 等启动信息已清除），仅保存数据分区；NOR 启动时内核解析卡上 20 MiB 处 MBR 并挂载 FAT16 UDISK 到 `/mnt/E`。

## 参考实现

| 项目 | 语言 | 作用 | 许可 |
|------|------|------|------|
| [seemoo-lab/owl](https://github.com/seemoo-lab/owl) | C | AWDL 链路层，Linux 用户态 | GPL-3.0 |
| [seemoo-lab/opendrop](https://github.com/seemoo-lab/opendrop) | Python | AirDrop 协议（发现/Ask/Upload） | GPL-3.0 |
| [s-iwaki-d/ESP32Drop](https://github.com/s-iwaki-d/ESP32Drop) | C | ESP32-S3 上的 AirDrop | 0BSD |
| [archef2000/esp-owl](https://github.com/archef2000/esp-owl) | C | OWL 的 ESP32 移植 | - |
| [zheznanohana/nekodrop](https://github.com/zheznanohana/nekodrop) | C#/Rust/C | Windows 原生 AirDrop，**高吞吐参考** | GPL-2.0 |

这些代码仅作为参考放在 `third_party/`（不入库）。复用 GPL 代码会带来许可义务，
落地前需确认策略。吞吐优化结论整理在 [07-performance.md](07-performance.md)。

## 里程碑

| 阶段 | 交付 | 验收 |
|------|------|------|
| P0 | 仓库骨架 + SDK/工具链 | `make build` 通过 |
| P1 | D1s 基线镜像 | 串口启动到 shell |
| P2 | LCPI 板级 + SD 卡 + USB | SD 卡挂载、USB 识别 `0bda:c82c` |
| P3 | RTL8822CU 驱动 | STA 联网 / raw 注入验证 |
| P4 | AWDL + AirDrop | iPhone 能发现并传文件 |
| P5 | 产品化 | 稳定、可升级、UI |
