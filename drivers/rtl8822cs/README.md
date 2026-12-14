# RTL8822CS (SDIO) — vendor driver port

本目录是 **RTL8822CS Wi-Fi/BT 驱动** 的移植工作区，不是可直接编译的成品。

```
drivers/rtl8822cs/
├── README.md        # 本文件：移植路线与风险
├── Kconfig          # Melis 配置项（预留）
├── vendor/          # 开源 vendor driver（scripts/fetch-driver.sh 下载，GPL-2.0，不入库）
└── port/            # Melis/RTOS 适配层（本仓库维护）
```

## vendor driver 基线

- 仓库：https://github.com/openedev/linux-rtl8822cs-wifi
- 类型：Realtek 全量 vendor driver（**FullMAC + 自带 MLME**，不是 mac80211 驱动）
- 关键目录：
  - `core/`：`rtw_xmit.c`、`rtw_recv.c`、`rtw_mlme*.c`、`rtw_sdio.c` 等
  - `hal/`：`hal/rtl8822c/`、`hal/halmac/`；固件以数组形式放在 `hal8822c_fw.c`
  - `os_dep/linux/`：`sdio_intf.c`、`sdio_ops_linux.c`、`os_intfs.c`、`ioctl_cfg80211.c`、`xmit_linux.c`、`recv_linux.c`
  - `platform/`：`platform_ARM_SUNxI_sdio.c`（全志上电/复位钩子）

> 该驱动在 Linux 上依赖 `mmc/sdio`、`cfg80211`、`net_device`、`sk_buff`、`workqueue`、
> `kthread`、`timer`、`spinlock`、`procfs` 等。Melis 没有这些，必须做一层 OS 抽象。

## 移植分层

```
vendor/  (尽量不改)
   │  调用 rtw_os_* / sdio / skb / netdev
   ▼
port/    (本仓库实现)
   ├── rtl8822cs_os.h        # 统一 OS 抽象（第一步先定型）
   ├── rtl8822cs_sdio.c      # Melis SDIO/SDC 主机控制器读写、CMD52/CMD53
   ├── rtl8822cs_net.c       # 收发包与上层接口（lwIP / raw frame 注入）
   ├── rtl8822cs_thread.c    # 线程/工作队列/定时器
   ├── rtl8822cs_lock.c      # 互斥/自旋锁
   └── rtl8822cs_cfg.c       # 替代 cfg80211/wext 的最小 ioctl/配置面
```

### 建议移植顺序（从易到难）

1. **SDIO 枚举 + 寄存器读写**：CMD52/CMD53、块读写、中断。先做一个 `rtw_sdio_reg_read/write` 自检。
2. **固件下载 + MAC 初始化**：`hal8822c_fw.c` 内置固件，验证 chip id / FW ready。
3. **EFUSE / 校准数据**：读取，确认 MAC 地址与 TX power。
4. **最小 TX/RX**：先绕开 netdev，直接收发 raw 802.11 管理帧。
5. **STA 联网**：接 lwIP + WPA supplicant（或 wpa_supplicant 精简版）。
6. **AWDL**：见下节。

## 关于 AWDL 的硬要求（最重要）

AirDrop 跑在 **AWDL** 上，AWDL 需要：

- 主动 monitor 模式：能收到任意 802.11 帧（含非本卡 BSS）；
- 帧注入：以原始 802.11 帧发送，能收到 ACK（或至少能控制重传）；
- 固定信道序列（6 / 44 / 149）+ 精确 TSF 时间戳用于同步；
- 管理帧（Action/Vendor Specific）可控收发。

vendor driver 默认走 **STA/AP 的 MLME**，并不暴露上述能力。因此 P3 必须做 **Go/No-Go**：

| 结论 | 后续 |
|------|------|
| Go：能在 8822CS 上注入/接收 raw 帧 | 在 `port/rtl8822cs_net.c` 暴露 `awdl_radio_ops`，接 `components/airdrop` |
| No-Go | 换 USB MT7612U（OpenWrt/rtw88 有 monitor 支持）或改用桥接方案 |

**在验证 Go 之前，不要投入大量时间写 AirDrop UI/产品逻辑。**

## 上电与板级

`platform/platform_ARM_SUNxI_sdio.c` 说明了全志平台的上电钩子（`platform_wifi_power_on/off`）。
在 D1s 上需要替换为：

- `WL_REG_ON` / `BT_REG_ON` GPIO 时序；
- SDIO 总线（SDC）时钟、4-bit 总线、供电；
- 32.768kHz 低功耗时钟（若用低功耗模式）；
- 中断 GPIO（若不用 SDIO 中断）。

具体见 `board/d1s-wireless-disk/` 与 `docs/03-rtl8822cs.md`。

## 许可

vendor driver 为 **GPL-2.0**。任何链接该驱动的固件需满足 GPL 义务；对外发布前请确认
许可证与合规策略。`port/` 中的原创代码默认可与项目整体许可协调，但不要移除 vendor
文件的版权头。
