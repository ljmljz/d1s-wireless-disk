# 08 · PC 副屏 + AirDrop（USB Display / 仪表盘 / 文件同步）规划与设计

状态：**M0 文档完成；M1–M3 固件与 PC 工具已实现，USB 枚举/PING/镜像帧 ACK 已验证（M2 屏显目视待接屏确认）；2026-12-28 已合并 master（RTL8822CU 统一栈 + 16 MiB SPI NOR 启动/SD 存储）**
分支：`pc-secondary-display-airdrop`（已合并 `master`；无线主选 **RTL8822CU**，`RTL_WIFI_DRIVER=8822cu` 默认，RTL8852CU 保留兼容；基于原 `ec20a9d` 规划）
最后更新：2026-12-28

---

## 1. 目标与需求边界

参考开源工程“9.2 寸 USB 机箱副屏”（立创开源 `an_ye/project_tebvlwzd`，固件 `panyihang/AIC-BarDisplay`：AIC D125/D133 + MIPI-DSI，PC 端通过 USB Vendor Bulk 发送 JPEG 帧，固件内 VE 硬解 + DE 图层显示 + LVGL 叠加 UI + 空闲页/动态背景），在 **LCPI-PC-F133（D1s/F133）** 上实现同等形态的 USB 副屏，并叠加本项目已有的 AirDrop 能力。

用户确认的需求：

| 编号 | 需求 | 说明 |
|------|------|------|
| R1 | **D1s 通过 USB 连接 PC，实现 USB Display** | D1s 的 USB0 OTG 作为 device 接 PC；PC 抓屏后经 USB 批量传帧，D1s 实时显示到屏幕（先做镜像/指定区域，不要求首版就是 Windows 扩展桌面） |
| R2 | **同一 USB 链路把 AirDrop 收到的文件保存到电脑指定位置** | D1s 上 AirDrop 保存目录（默认 `/mnt/E/airdrop`）的文件经 USB 同步到 PC 端配置的本地目录 |
| R3 | **PC 通过设置，经 USB 把 CPU/内存/GPU 使用率、温度发到副屏显示** | 副屏有独立的“仪表盘”模式，本地渲染，不依赖 PC 画面流 |
| R4 | **副屏在该模式下支持多种主题、静态/动态背景** | 主题、配色、背景（纯色/渐变/等离子/星空/波浪/上传图片）可在 PC 端设置并持久化 |
| R5 | **当前用 7 寸 RGB 屏调试，未来对接 9.2 寸 MIPI 屏** | 首版分辨率 800×480 RGB565/RGB；UI 与协议按分辨率无关设计，MIPI DSI 面板驱动后续再加 |

明确的首版边界（避免范围失控）：

- **不做** Windows 扩展桌面 IDD 内核显示驱动；首版 PC 端用用户态抓屏（GDI/DXGI Desktop Duplication）镜像主屏/指定显示器/指定区域。若后续明确要“扩展桌面”，再评估 WDDM/IddCx + 签名驱动（独立里程碑）。
- **不做** 9.2 寸 MIPI 面板点亮（硬件未到）；D1s 4-lane MIPI DSI 能力已具备，协议/渲染/布局不写死 800×480。
- 不代表放弃现有功能：**不得回退/破坏 D1s AirDrop RX/TX 已验收行为与性能**（见 §9 约束）。

---

## 2. 硬件与接线

LCPI-PC-F133（Allwinner F133，同源 D1s，单核 C906，64 MB DDR2，16 MiB SPI NOR，Melis 4.0）：

| 功能 | 接口 | 说明 |
|------|------|------|
| **启动介质** | **板载 16 MiB SPI NOR（`XM25QH128DHIQU`，JEDEC `0x204018`）** | **默认从 SPI NOR 启动**：`pack -a nor -n 16` 生成完整 16 MiB 裸镜像 `melis_16Mnor.fex`，`FEL + xfel spinor write` 写入；`bootA` 4096 扇区（2 MiB）。SD 卡 boot0/启动包已清零，不再作为启动设备 |
| 无线（AirDrop） | **USB1 HOST（Type-C）** | **RTL8822CU（`0bda:c82c`，主选，默认构建）**；RTL8852CU（`0bda:c85a`）保留兼容/回归（`RTL_WIFI_DRIVER=8852cu`）；现有驱动/AWDL/BT 热路径不动 |
| PC 连接（USB Display / 文件同步） | **USB0 DRD OTG（Type-C）→ PC** | 设备模式，自定义 Vendor 类（WinUSB），PC 供电；`sys_config.fex [usbc0]` 已配置 OTG（PB06 ID、PB02 VBUS 检测、PB03 VBUS 驱动） |
| 存储（AirDrop 文件） | SDC0 TF 卡 | 仅作数据存储：FAT16 `UDISK` 挂载 `/mnt/E`，AirDrop 目录 `/mnt/E/airdrop`（NOR 启动时解析卡上 MBR；不用于启动） |
| 当前调试屏 | **7 寸 RGB 屏（800×480@60）** | `sys_config.fex [lcd0]` 默认已是 `lcd_if=0` (HV sync+DE)、800×480、dclk 33 MHz、BL=PH06、PWM ch7；板上 40P RGB 座（PD00–PD21 等） |
| 未来屏 | 9.2 寸 MIPI-DSI 4-lane（462×1920 / 480×1920 等） | D1s 支持 DSI，到时补 panel timing + 竖屏布局 |

要点/待硬件确认：

1. 7 寸 RGB 屏具体型号与 40P 排线线序/时序（HV/DE 极性、RGB666/888、背光电压）需对照实物；若与 `[lcd0]` 默认 800×480 参数不同，只改 `[lcd0]`，软件不写死。
2. USB0 Type-C 接 PC 时 ID/VBUS 检测是否为 device 模式需上电验证（串口应出现 `[usb0] insmod device driver!`）。
3. USB1（Wi-Fi）与 USB0（device）互不影响；USB Display 关闭/未接时对 AirDrop 无额外负载。

内存预算（64 MB DDR2）：
- 新增显示双缓冲：2 × 800×480×2 B（RGB565）≈ **1.5 MB**（`hal_malloc` + `__va_to_pa`，64 B 对齐，供 DE 直接扫描）。
- USB 接收/控制缓冲：约 0.5–1 MB（按帧分片读入，不整帧额外拷贝，优先直接收进后台缓冲）。
- 文件同步/UI 资源按需分配（静态背景图放 SD 或专用小缓冲）。
- 现有 AirDrop 的 16 MiB SD 异步环、RX 环等全部不动；NOR 启动与 `/mnt/E` SD 数据挂载沿用 master 基线（patch 05）。

---

## 3. 总体架构

```
┌──────────────────────────── PC (Windows 10/11 x64) ────────────────────────────┐
│  usbdisp-agent (C++/Win32, 新增 host/pc/usbdisp-agent/)                         │
│   ├─ WinUSB 传输层（自定义设备 1209:D15A，bulk EP2 OUT / EP1 IN）              │
│   ├─ 设置/配置（模式/主题/背景/抓屏源/AirDrop 保存目录）                        │
│   ├─ 抓屏模块（GDI BitBlt → 缩放 → RGB565，后续 DXGI Duplication）              │
│   ├─ 指标采集（CPU/Mem/GPU 使用率、温度：PDH/WMI/GetSystemTimes）               │
│   └─ AirDrop 文件同步（LIST/READ → .part → 原子重命名，断点续传）               │
└───────────────────────────────────┬─────────────────────────────────────────────┘
                                    │ USB0 OTG，USB 2.0 HS，自定义 Vendor Bulk
┌───────────────────────────────────┴─────────────────────────────────────────────┐
│  LCPI-PC-F133 (D1s / Melis 4.0)                                                  │
│  新增 components/usbdisp/（UI/渲染 + 协议 + 文件服务 + 配置）                    │
│   ├─ usbdisp_usb   : gadget function "usbdisp"（Vendor FF，EP2 OUT / EP1 IN）   │
│   ├─ usbdisp_proto : 32 B 头封包/重组/CRC/ACK，帧重组与丢帧策略                  │
│   ├─ usbdisp_disp  : disp2 layer 双缓冲 RGB565、翻转、背光                       │
│   ├─ usbdisp_ui    : 主题/仪表盘/空闲页/静态&动态背景 软件渲染                    │
│   ├─ usbdisp_files : /mnt/E/airdrop 列表与分块读取                               │
│   └─ usbdisp_cfg   : 主题/模式持久化（/mnt/E/usbdisp/ 或 /mnt/D/）               │
│  既有 AirDrop / AWDL / RTL8822CU / storage / webui —— 不改热路径                  │
└──────────────────────────────────────────────────────────────────────────────────┘
```

---

## 4. USB 设备与协议设计

### 4.1 设备枚举

- VID:PID：`0x1209:0xD15A`（本地实验使用；INF 精确匹配 `USB\VID_1209&PID_D15A`）。
- Device class 0，1 个配置、1 个接口：
  - Interface 0：`bInterfaceClass=0xFF`（Vendor Specific），2 个 Bulk 端点：
    - `0x02` OUT（EP2，512 B）：PC → D1s（命令、视频帧、指标、配置）
    - `0x81` IN（EP1，512 B）：D1s → PC（响应、文件数据、状态/事件）
    - 预留 `0x83` IN（EP3，Interrupt，可选，异步事件/ACK）
- 字符串：Manufacturer=`D1s`，Product=`D1s USB Display & AirDrop`，Serial=芯片 ID。
- 驱动：首版使用 WinUSB INF（与工作区现有 WinUSB 流程相同：自签名证书 + `pnputil` 安装）；后续可选加 MS OS 描述符自动绑定 WinUSB，免手工装 INF（需改 UDC 标准请求处理，暂缓）。
- Gadget 实现：新增 Kconfig 选项 `CONFIG_DRIVERS_USB_GADGET_USBDISP`（SDK 补丁 02），`gadget_hal.c` 的 `hal_gadget_init/exit` 在选中时调用 `usbdisp_usb_main()/exit()`；`defconfig` 将默认 ADB gadget 切换为 usbdisp（ADB 配置保留可选）。
  - `usbdisp_usb_main()` 在项目源码内注册 `struct usb_function_driver`，`standard_req` 处理 `SET_CONFIGURATION` 时使能 EP1/EP2，并通过 gadget 读写接口收发；IRQ 回调只做最小入队，重组/渲染在 `usbdisp` 线程完成。

### 4.2 封包格式（小端，32 字节头，4 字节对齐）

```c
struct usbdisp_hdr {
    uint32_t magic;      /* 'D1SD' = 0x44533144 */
    uint16_t version;    /* 1 */
    uint16_t type;       /* 消息类型，bit15=1 表示响应/设备→PC */
    uint32_t seq;        /* 递增序号，用于匹配请求/ACK */
    uint32_t len;        /* payload 字节数 */
    uint32_t arg0;       /* 类型相关（格式/模式/偏移/id） */
    uint32_t arg1;       /* 类型相关（宽高/总大小/flags） */
    uint32_t crc32;      /* payload CRC32（0=不校验，控制包必填） */
    uint32_t reserved;
};
```

大块数据（FRAME / FILE_DATA）按 `payload_len` 连续读取，尾包不足 4 字节补零；接收端严格校验长度上限（帧 ≤ 2 MiB 首版）。

### 4.3 消息类型（首版）

| type | 方向 | payload | 说明 |
|------|------|---------|------|
| `0x0001` PING | PC→D1s | 任意 | 探活，可带 host 时间戳 |
| `0x8001` PONG | D1s→PC | `{caps: u32, width:u16,height:u16, fw_ver, max_frame, mode_cur, mode_mask}` | 能力/屏幕信息 |
| `0x0002` SET_MODE | PC→D1s | `{mode u8: 0=idle/仪表盘,1=video,2=airdrop; fps u8; flags u16; brightness u8}` | 切换显示模式；ACK |
| `0x0003` VIDEO_FRAME | PC→D1s | 帧数据（首版 `arg0=0` RGB565 小端 800×480；`arg1=frame_seq`） | D1s 收完/丢帧后回 `0x8003` FRAME_ACK `{seq, shown, dropped_total, recv_ms}` |
| `0x0004` METRICS | PC→D1s | 固定 32 B：`{cpu_pct_x10 u16, mem_used_mb u16, mem_total_mb u16, gpu_pct_x10 u16, cpu_temp_x10 i16, gpu_temp_x10 i16, disk_pct_x10 i16, pad i16, net_kbps u32, uptime_s u32, flags u32, reserved u32}`（`0xFFFF`/`0x7FFF` 表示 N/A） | 1 Hz 发送；D1s 更新仪表盘 |
| `0x0005` SET_THEME | PC→D1s | `{theme_id u8, bg_type u8(0纯色/1渐变/2等离子/3星空/4波浪/5图片), anim_speed u8, text_scale u8, c_bg,c_fg,c_accent,c_bar, ...}` | 主题/背景配置；D1s 保存并 ACK |
| `0x0006` BG_IMAGE_BEGIN / `0x0007` BG_IMAGE_DATA | PC→D1s | 静态背景图（首版直接屏幕分辨率 RGB565，后续支持 JPEG/缩放） | 上传后作 `bg_type=5` 背景 |
| `0x0010` FILE_LIST_REQ | PC→D1s | 可选路径/过滤 | 返回 AirDrop 目录普通文件 |
| `0x8010` FILE_LIST_RESP | D1s→PC | 重复条目 `{id u32, size u64(lo/hi), mtime u32, name_len u16, name[]}` | 不列 `.part`/临时文件 |
| `0x0011` FILE_READ_REQ | PC→D1s | `{id/name, offset u64, max_len u32}` | 分块读取，64 KiB/次 |
| `0x8011` FILE_DATA | D1s→PC | `{id, offset u64, data_len u32, eof u8, data[]}` | PC 以偏移续传/校验 |
| `0x0012` FILE_DELETE | PC→D1s | `{id/name}` | 可选（配置“同步后删除”） |
| `0x0020` GET_EVENTS | PC→D1s | — | 轮询设备事件（如最近 AirDrop 文件名/同步提示）供副屏 toast/PC 通知 |

流控：控制命令/文件块均为请求-响应；视频帧由 PC 发一帧、等 FRAME_ACK 后再发下一帧（首版保证不压垮单核；后续可加 2 帧流水/信用窗口）。D1s 收到帧后如上一帧仍在显示，直接覆盖后台缓冲并采用**丢旧帧**策略，ACK 中带 dropped 统计。

---

## 5. D1s 固件实现设计

新增顶层组件 `components/usbdisp/`（由 `scripts/apply-sdk-patch.sh` 同步到工程 `src/airdrop/`，在 `src/Makefile` 增加 `obj-y` 与必要 `-O2`/头文件路径；新 SDK 侧改动写入 `patches/02`/`04` 并更新 `SHA256SUMS`）：

| 文件 | 职责 |
|------|------|
| `include/usbdisp_proto.h` | 协议常量/头/结构（与 PC 端共享定义） |
| `src/usbdisp_usb.c` | gadget function 描述符/注册/EP 使能/读写；对应 SDK `gadget_hal.c` 钩子 |
| `src/usbdisp_proto.c` | 帧解析、CRC、命令分发、响应封装 |
| `src/usbdisp_disp.c` | disp2 `rt_device_find("disp")` + `DISP_LAYER_SET_CONFIG`；双 FBO（`hal_malloc`、`__va_to_pa`、64 B 对齐）；翻页与背光 |
| `src/usbdisp_ui.c` | 仪表盘/空闲页/主题/背景渲染（软件绘制，内置 ASCII 字库 + 后续点阵中文；环形/条形仪表、文本） |
| `src/usbdisp_files.c` | `/mnt/E/airdrop` 扫描、列表、按偏移读取（只读，不写/不改 AirDrop 文件） |
| `src/usbdisp_cfg.c` | 主题/背景/模式持久化（`/mnt/E/usbdisp/cfg.bin`，带 magic/校验，失败回默认） |

显示：
- 物理层：`screen 0`；首版格式 `DISP_FORMAT_RGB_565`，图层 channel 0 layer 0（或 1），全屏 800×480；每帧 `DISP_LAYER_SET_CONFIG` 切换 `addr[0]` 到后台缓冲物理地址（或单缓冲直接刷新，视 disp2 阴影保护/撕裂表现调整）。
- 模式：
  - `idle`：未接 PC/空闲页；显示主题背景（静态或动态）+ 设备名/AirDrop 状态/最近文件。
  - `dashboard`：显示 PC 指标（CPU/MEM/GPU 使用率、CPU/GPU 温度、可选磁盘/网络），背景/主题由 SET_THEME 决定；指标 1 Hz 更新，动态背景 10–15 fps 节流。
  - `video`：PC 抓屏流全屏显示（RGB565 直写后台缓冲）。
- 主题/背景首版：4 套主题（如 Dark Neon / Minimal Light / Cyber / Ocean），背景 0 纯色、1 线性渐变、2 等离子、3 星空、4 波浪、5 上传静态图；全部本机 C 渲染，不依赖 LVGL/大资源文件。
- 动态背景在 C906 上控制分辨率/步进（每 2–4 像素计算 + 行缓冲），并受模式/帧率上限约束，避免影响 AirDrop。

并发/性能约束：
- `usbdisp` 工作线程优先级低于 AirDrop 关键线程（`drop_sd=20`、RX/TLS=22 等保持不变；usbdisp 拟 16–18 并主动 `mdelay/yield`），空闲且无 host 时不刷新、不占 CPU。
- 检测到 AirDrop 上传/发送活动时，视频落帧可降帧/暂停，确保既有 RX/TX 基线不回退。
- 不修改 `g_rx_ba_enable`、A-MSDU/reorder/BA、TX A-MPDU、`RT_LWIP_TCP_SND_BUF`、`CHECKSUM_CHECK_TCP`、CE/GHASH 热路径与 SD 环。

文件服务：
- 只读扫描 `/mnt/E/airdrop` 顶层普通文件（跳过 `.part`、`airdrop_*.pem` 等内部文件）；使用现有 FatFs 接口（`opendir/readdir/stat/open/read`），按 64 KiB 分块响应 `FILE_READ_REQ`；仅在收到请求时进行 SD 读，不参与 AirDrop 写入路径。

---

## 6. PC 端 usbdisp-agent 设计

位置：`host/pc/usbdisp-agent/`（随本分支文档/代码管理；后续可把设置页并入 `nekodrop/`，但 PC 端独立进程先行，避免大改 nekodrop 现有 Rust/GPUI 代码与未提交改动）。

- 语言/工具链：C++17，MSVC 2019 + 已安装 Windows SDK（复用 `scripts/env.ps1`），WinUSB（`winusb.h`/`setupapi.h`）、GDI、PDH、WMI；无新增第三方库。
- 模块：
  - `usb_transport`：SetupDi 枚举 `GUID_DEVINTERFACE_USBDISP`，WinUSB 打开，批量读写与协议封包（与 D1s 端共享协议头）。
  - `capture`：首版 GDI `BitBlt` 抓主屏/指定显示器（`EnumDisplayMonitors` + `GetDC`）→ `StretchBlt`/最近邻/双线性缩放到 800×480 → BGRA→RGB565；按设置帧率（默认 10–15 fps）发送；后续升级 DXGI Desktop Duplication（仅脏区/多屏/区域）。
  - `metrics`：`GetSystemTimes` 计算 CPU%；`GlobalMemoryStatusEx` 内存；PDH `\GPU Engine(*)\Utilization Percentage` 汇总 GPU%；温度：WMI `MSAcpi_ThermalZoneTemperature`、可选 LibreHardwareMonitor WMI (`root\LibreHardwareMonitor`) / `nvidia-smi` 探测，取不到则 N/A（协议字段置 0x7FFF）。
  - `filesync`：定时（2–5 s）`FILE_LIST_REQ` → 新文件/变更文件按偏移 `FILE_READ_REQ` 下载到配置目录（`*.part` → `MoveFileEx` 原子改名），保存 `sync_state.json` 支持续传；可选“同步后删除”。
  - `settings`：配置 `%LOCALAPPDATA%\D1sUSBDisplay\config.json`（mode、fps、monitor/region、theme、bg、airdrop save dir、auto_sync、delete_after_sync、brightness）；M6 增加简单 Win32 设置窗口/托盘与热键切换模式。
- 驱动：`host/pc/driver/usbdisp_winusb.inf`（`USB\VID_1209&PID_D15A` → WinUSB，设备接口 GUID），配套签名/安装脚本复用 `scripts/sign-winusb.ps1` 流程（新增 `scripts/bind-usbdisp.ps1` 或参数化现有脚本）。
- 快速验证：`host/pc/usbdisp_tool.py`（ctypes 调 WinUSB）用于 M1 PING/PONG、M3 发单帧测试图、M4 发 metrics 调试，不依赖 C++ agent 完成。

---

## 7. 里程碑与验收

| 里程碑 | 内容 | 验收标准 |
|--------|------|----------|
| **M0（本轮）** | 文档与实施规划；提交到 `pc-secondary-display-airdrop` 分支 | 本文档 + README/TODO 索引更新；不改动已验证 AirDrop 代码 |
| **M1** | D1s USB0 `usbdisp` gadget 枚举 + 协议骨架（PING/PONG/SET_MODE/SET_THEME 空实现）+ PC 端 WinUSB 小工具 + INF | PC 设备管理器识别 `1209:D15A`（WinUSB）；PING/PONG 正常；模式切换日志正确；USB0 热插拔可重新枚举；拔掉后串口/AirDrop 正常 |
| **M2** | 7 寸 RGB 屏点亮：disp2 RGB565 双缓冲、纯色/彩条/测试图切换 | 800×480 屏显示正确颜色/测试图；双缓冲翻转无明显撕裂；串口可查询分辨率/帧计数 |
| **M3** | 视频帧协议 + PC 抓屏→缩放→RGB565→USB→显示 | 屏幕实时显示 PC 桌面（镜像）；800×480、默认 10 fps+（目标 15–20 fps）；FRAME_ACK 丢帧统计正常；断连自动空闲页 |
| **M4** | 仪表盘模式：METRICS 协议 + PC 指标采集 + 主题/静态/动态背景 + 持久化 | 副屏显示 CPU/内存/GPU 使用率与温度（与任务管理器/传感器对照合理）；4 主题、纯色/渐变/等离子/星空/波浪/上传图片背景可切换并重启保留；空闲/仪表盘模式下 CPU 占用低 |
| **M5** | AirDrop 文件同步：FILE_LIST/READ/DELETE + PC 同步到指定目录 + 通知 | iPhone 发文件到 D1s 后，PC 端自动保存到配置目录且 SHA-256 一致；大文件（80 MB）同步正常、断点续传可用；文件名/目录安全过滤；不影响 AirDrop RX 性能 |
| **M6** | PC 设置界面/托盘、打包、完整文档 + 回归验证 | 设置界面可改模式/主题/背景/同步目录；按 §9 完成 AirDrop 回归测试与稳定性记录；文档/补丁/commit 一致 |

---

## 8. 测试与性能计划

1. **枚举/协议**：串口日志看 `[usb0] insmod device driver!`、gadget `SET_CONFIGURATION`、EP 使能；PC PING/PONG、热插拔 10 次无卡死；`lsusb`/设备管理器 VID:PID 正确。
2. **显示**：800×480 测试图/彩条/渐变检查 RGB 字节序、镜像/偏移、撕裂；记录 disp2 `DISP_LAYER_SET_CONFIG` 帧率与 CPU 占用。
3. **镜像吞吐**：测单帧 USB 传输时间、帧重组、ACK 延迟；记录实际 fps 与丢帧数；优化目标：M3 达 ≥10 fps（800×480 RGB565，768 KB/帧，USB2 HS 理论 ~20–30 MB/s）；后续评估脏区/差分/压缩。
4. **仪表盘**：指标与 Windows 任务管理器/已知负载对照（CPU 满载/空载、分配内存、GPU 负载）；主题/背景切换、上传图片、重启持久化；测动态背景对 CPU 与 AirDrop 的影响。
5. **AirDrop 同步**：iPhone → D1s 80 MB 测试文件（`IMG_4274.MOV`，87,820,487 B），PC 端自动同步后比较 SHA-256；多个文件/目录/已存在文件覆盖策略/断点续传/删除选项；同步时 D1s AirDrop RX 性能记录。
6. **回归（必须）**：
   - 仅插入 USB Display（空闲/仪表盘静态）时，D1s AirDrop RX 80 MB 基线维持 exp315（7.970 s / 11.020 MB/s，单次样本；按现有口径记录 `open_MBps`、`open_pct`、`slots_avg`、`[perf]`）。
   - TX 基线 exp297（12.557 s / 6.931 MB/s）不回退。
   - 并在 §9 约束下记录“镜像/动态背景运行中并发 AirDrop”的实测影响（允许变慢但不得崩溃/丢协议；必要时启用自动降帧/暂停）。
7. **稳定性**：连续插拔/空闲 30 min、内存水位（`hal_malloc`/heap 余量）、无 `.part` 残留、无看门狗/断言。

---

## 9. 约束与风险

- **不回退 AirDrop**：保留 `g_rx_ba_enable=true`、RX A-MSDU/reorder/BA、TX A-MPDU/BA/BAR/scheduler/MIF 行为、`RT_LWIP_TCP_SND_BUF=1460*1400`、`CHECKSUM_CHECK_TCP=0`、CE/GHASH 热路径、`drop_sd` 优先级 20；不修改已验证的 RX/TX 代码路径（主选 RTL8822CU：exp344 RX / exp346 TX；兼容 RTL8852CU：exp315 / exp297）；新功能独立线程/组件，默认轻负载。
- **单核 CPU**：镜像/动态背景与 AirDrop 共享单核 C906；必须做帧率上限、丢帧、低优先级与按需刷新；性能验收以“空闲 USB 副屏不拖慢 AirDrop + 并发有记录”为准。
- **USB 带宽/格式**：首版 RGB565 原始帧（768 KB/帧）只适合 7 寸 800×480；9.2 寸 462×1920/480×1920（~1.8 MB/帧）需后续压缩（JPEG/差分/RLE）或降低帧率；SDK 未找到 VE JPEG 硬解驱动，先不依赖硬解。
- **WinUSB 驱动安装**：需管理员安装自签证书/INF（复用现有流程）；不同 PC 需各自安装一次。
- **首版非扩展桌面**：镜像模式已满足“USB 副屏显示 PC 画面”；真正扩展桌面需 IDD 驱动与签名，后续单独评估。
- **面板差异**：7 寸 RGB 屏时序/线序/背光若与 `[lcd0]` 800×480 默认不同，需按实际屏参调整 `sys_config*.fex` 的 `[lcd0]`（并同步 patch/文档）；9.2 寸 MIPI 待硬件与面板驱动。
- **SDK 补丁一致性**：`gadget_hal.c`/Kconfig/defconfig 等 SDK 侧改动必须同步进 `patches/02-melis-drivers.patch`（或 04）与 `SHA256SUMS`；top-level `components/usbdisp` 同步到工程 `src/airdrop/`。
- **应用集成**：PC 端先独立 `usbdisp-agent`；是否并入 `nekodrop/` 设置页待首版功能验收后再决定（需另开 nekodrop 分支/提交，避免影响其 main 未提交改动）。

---

## 10. 下一步（M1 开工清单）

1. SDK 侧：`Kconfig` 增加 `DRIVERS_USB_GADGET_USBDISP`，`gadget_hal.c` 增加钩子；`usb/Makefile`/`defconfig` 调整（ADB 不再默认）。
2. 顶层 `components/usbdisp/`：`usbdisp_proto.h`、最小 `usbdisp_usb.c`（vendor 描述符 + EP1/EP2 + 线程收包 + PING/PONG/SET_MODE/SET_THEME 日志）。
3. PC 侧：`host/pc/driver/usbdisp_winusb.inf`、`host/pc/usbdisp_tool.py`（WinUSB 枚举/读写/PING/PONG）。
4. 上板验证 M1；随后 M2 用 disp2 点亮 7 寸 RGB 屏。

---

## 11. 实现进度与已验证结果（2026-12-26）

### M1 USB Device / 协议（已通过真机验证）

> 注：M1–M3 首次真机验证发生于 2026-12-26 合并 `master` 之前（当时 rtl8852cu 基线）；2026-12-28 本分支已合并 `master` 的 RTL8822CU 统一栈与 NOR 启动/SD 存储改动，默认无线驱动切换为 `RTL_WIFI_DRIVER=8822cu`；USB0 usbdisp gadget 与 USB1 无线驱动相互独立，构建/烧录后需按新基线复测一次。

- SDK 补丁：
  - `ekernel/drivers/hal/source/usb/Kconfig`：choice 新增 `DRIVERS_USB_GADGET_USBDISP`。
  - `ekernel/drivers/hal/source/usb/gadget/gadget_hal.c`：`hal_gadget_init/exit` 调用 `usbdisp_gadget_main()/usbdisp_gadget_exit()`。
  - `projects/d1s-wireless-disk/configs/defconfig`：关闭 ADB gadget，启用 `CONFIG_DRIVERS_USB_GADGET_USBDISP=y`。
- 顶层新增 `components/usbdisp/src/`：`usbdisp_proto.h`、`usbdisp_usb.c`（vendor 描述符 VID `0x1209` PID `0xD15A`、EP1 IN `0x81` / EP2 OUT `0x02`、PING/PONG/SET_MODE/SET_THEME/METRICS、VIDEO_FRAME 重组、FRAME_ACK；函数可 disable/enable 以支持 VBUS 拔出后重新枚举）。
- PC 端 `host/pc/usbdisp_tool.py`：WinUSB INF 绑定后成功枚举；注意 WinUSB 要求 `CreateFileW` 带 `FILE_FLAG_OVERLAPPED` 并用 `OVERLAPPED`+事件完成读写。
- 实测：
  - 首次绑定驱动时因旧固件 `usbdisp_gadget_exit()` 仅空操作，VBUS 抖动后无法重新枚举；改为完整停线程/disable/enable 生命周期后，重新上电枚举正常（`Status=OK`, `Service=WINUSB`, `oem125.inf`）。
  - `python host\pc\usbdisp_tool.py ping` → `PONG: 800x480 fw=0x0100 mode=2 mode_mask=0x07 max_frame=768000 caps=0x7`。
  - `set-mode 1 10 0 50` → `type=0x8002 status=0`；`metrics-demo` → `type=0x8004 status=0`。

### M2 7 寸 RGB 图层与测试图（已构建/烧录，待接屏目视）

- `components/usbdisp/src/usbdisp_disp.c`：disp2 screen 0 / channel 2 / layer 0、zorder 16、RGB565 双缓冲（`hal_malloc_align(768000, 64)` + `__va_to_pa` + `hal_dcache_clean` 后 `DISP_LAYER_SET_CONFIG` 翻页），不修改 Livedesk 桌面模块。
- 启动日志：`disp screen=800x480 layer ch=2 id=0 z=16`，fb0/fb1 分配成功，测试图（8 彩条 + 底部灰阶）已 present。
- 待办：接上 7 寸 RGB 屏目视确认时序/线序/背光。

### M3 镜像帧通路（已通过 USB ACK 验证，无屏）

- `usbdisp_handle_frame()`：首块 64 KiB 直接读入，随后把剩余 payload 直接 `usb_gadget_function_read` 到后台 framebuffer（避免额外整帧缓冲），翻页后回 `FRAME_ACK`（`shown/dropped/recv_ms`）。
- `host/pc/usbdisp_mirror.py`：Pillow 抓屏/彩条测试→缩放 800×480→RGB565→整帧 bulk OUT；校验 ACK `shown=1`、drop=0。
- 实测（无屏，靠设备 ACK）：
  - `--source bars --fps 10 --seconds 3`：20 帧，6.5 fps，0 drop，USB 写入约 46–48 ms/帧（~16 MB/s），ACK ~2.5 ms。
  - `--source screen --fps 10 --seconds 3`：13 帧，4.3 fps（Python Pillow 抓 2560×1440 缩放约 68 ms/帧为瓶颈；后续 C++/DXGI agent 解决）。
  - 线程栈 8 KiB 曾导致首帧后设备无响应，已增至 16 KiB 并验证；`usbdisp_worker` 保持优先级 25（低于 AirDrop 关键线程）。

### 待办

- 接 7 寸屏确认 M2 显示。
- M4 仪表盘/主题/动态背景；M5 AirDrop 文件同步；M6 C++ PC agent + 设置界面/托盘、回归与文档整理。
- 新一轮 AirDrop RX/TX 回归需在功能稳定后按既有流程复测（当前 M1–M3 未改 Wi-Fi/AWDL/TLS/SD 热路径）。
