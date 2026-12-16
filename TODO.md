# TODO / 进度

> 最后更新：2026-12-16 · 阶段：**SD 启动/串口升级/USB 枚举完成；devourer 8822C 上板 bring-up 进行中**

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
- [x] D2 LED（PD22）状态指示：正常运行时 1 秒闪一次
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
- [~] RtlJaguar3Device 8822C bring-up 首次上板（boot 后无日志/ADB，疑似 libstdc++ 静态构造/镜像体积，降级静默日志验证中）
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
- [ ] 真机枚举 BT interface + 确定端点
- [x] BT 固件 `RTBTCore` section/subsection 解析（eco/prio/key_id）
- [ ] 真机 HCI Reset / BD_ADDR / BLE advertise + scan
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
- [ ] 大文件流式：Web/发送端当前在内存组装 cpio+DVZip；后续改流式写/读
- [x] BLE 广播/扫描唤醒 + 早启动 AWDL 的完整流程（宿主模拟）
- [x] 宿主测试 `make -C tests && ./tests/test_airdrop`（18 组）
- [x] HTTPS + TLS 传输实现（mbedTLS client/server transport；host 明文 loopback 测试）
- [x] AirDrop HTTPS 接收服务器骨架 `opendrop_server`（8771，多请求连接、chunked）
- [x] 大文件流式：发送端 reader/path + DVZip 分块流式；Web 大 body 落临时文件
- [x] `scripts/new-board.sh` 自动启用 `CONFIG_NETWORK/LWIP/MBEDTLS`
- [x] 自签证书脚本 `scripts/gen-airdrop-cert.sh`; 平台从 `/mnt/airdrop/` 读取
- [ ] Apple 身份/证书策略（contacts-only 仍只支持 Everyone）
- [ ] Apple 归档元数据/预览解析
- [ ] `components/storage` / `components/ui` 真机联动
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
