# DEBUG / 板卡调试手册

> 最后更新：2026-12-26
>
> 适用：**LCPI-PC-F133（D1s/F133）+ RTL8852CU（默认；RTL8822CU 为 legacy）+ SD 卡**，Melis 4.0。
>
> 本文件是 **板卡操作、烧录、日志字段、故障排查与恢复** 的唯一入口。
> 性能数据与实验过程见 [docs/07-performance.md](docs/07-performance.md)；协议/实现见 [docs/04-airdrop.md](docs/04-airdrop.md)；计划/待办见 [TODO.md](TODO.md)；项目概览见 [README.md](README.md)。

## 1. 物理连接

| 功能 | 引脚 / 接口 | 说明 |
|---|---|---|
| 调试串口 UART0 | `PE2`=TX、`PE3`=RX、`GND`（P2 pin3/pin4/pin1） | 115200 8N1；CH343 `1a86:55d3` → `/dev/ttyACM0` 或 `/dev/ttyACM1`（按枚举顺序漂移，脚本支持自动探测） |
| FEL USB | USB0 Type-C OTG | `1f3a:efe8`；串口 RTS 与 FEL 控制相关；udev 规则 `99-allwinner-fel.rules` |
| Wi-Fi/BT | USB1 Type-C HOST | 默认 **RTL8852CU `0bda:c85a`**；可选 RTL8822CU `0bda:c82c` |
| SD 卡 | SDC0（TF 座） | 4-bit，检测脚 PF6；系统从 SD 卡启动（SPI NOR 不可用/无响应） |
| 状态灯 D2 | `PD22` | 经 Q1 驱动，**低电平点亮**；`led` 线程 100 ms 亮 / 900 ms 灭 |
| USB0 运行态 gadget | `18d1:d002`（Melis adbd） | 正常启动后枚举；UART0 仍为调试控制台 |

## 2. 构建与打包

```bash
source env.sh
make build
make pack
# 或进入 SDK 工程手动执行：
cd "$MELIS_DIR" && lunch d1s-wireless-disk && make -j$(nproc) && pack -a sdcard
```

产物目录：`sdk/d1s-melis/out/d1s-wireless-disk/image/`。

- 内核/协议栈包 `melis_pkg_nor.fex` 用于串口升级与 SD 分区写入；当前带 RTL8852CU 固件后约 **1,490,944 B**，已超过 8 MB SPI NOR `bootA` 的 1 MiB 空间，**不要对当前板卡使用 NOR 打包/恢复**。
- 首次/全量 FEL 写 SD 使用 `boot0_card.fex`、`sunxi_mbr_card.fex`、`env.fex`、`data_udisk.fex`；日常升级用 `pack -a sdcard` 生成的包（或先 `make build` 后由 `scripts/pack.sh -a sdcard` 打包）。
- 命名说明：`ekernel/Makefile` 中 `MOD_NAME := melis30` 是历史模块名，产物仍叫 `melis30.elf/.bin`；实际版本来自 `MELIS_VERSION "4.0.0"`。
- 补丁/源码同步：`./scripts/apply-sdk-patch.sh` 应用 `patches/01`–`04`（配置至 exp302）并从本仓库复制 AirDrop/驱动源码；应用后**不要**再运行 `scripts/new-board.sh`。

## 3. 烧录

### 3.1 FEL 在线写 SD（首次 / 救砖）

使用仓库脚本 `scripts/fel_flash_sd.py`（自动构建/复用 `out/tools/xfel` 与 `scripts/fel_sd` SPI payload）：

```bash
./scripts/fel_flash_sd.py               # 全量写 SD（首次/救砖）
./scripts/fel_flash_sd.py --pkg-only    # 只更新内核包到 32800/bootA/bootB（快速）
```

| 区域 | LBA（512 B 扇区） | 内容 |
|---|---:|---|
| boot0 | 16 | `boot0_card.fex`（64 KB） |
| boot_pkg | 32800 | `melis_pkg_nor.fex` |
| MBR | 40960 | `sunxi_mbr_card.fex` |
| bootA | 73728（40960+0x8000） | `melis_pkg_nor.fex` |
| bootB | 79872（40960+0x9800） | `melis_pkg_nor.fex` |
| env / env-redund | 86016 / 86024 | `env.fex` |
| ROOTFS | 86032（40960+0xb010） | `data_udisk.fex` |

- 写完后**断电再上电**：SPI 模式写入后 SD 卡停在 SPI 模式，watchdog 热复位不会给卡断电，可能再次落回 FEL。
- `xfel` 驱动超时已从 10 s 调到 600 s（脚本自动 patch `out/tools/xfel/fel.c`）。手动调试参数：`op`（0 探测/1 写/2 读）写入 `0x30000` 的 9×u32 参数区（`op,lba,count,buf,result,card_type,progress,init_delay,data_delay`），DDR 缓冲建议 `0x40000000`；`xfel read32 0x30010` 看 result、`0x30018` 看 sectors 进度。

### 3.2 串口在线升级（日常更新，无需 FEL）

板端命令 `sfw`，主机脚本 `scripts/serial_flash.py`：

```bash
# 先确保串口没被其它进程占用（例如串口抓取/烧录脚本）
./scripts/serial_flash.py [sdk/d1s-melis/out/d1s-wireless-disk/image/melis_pkg_nor.fex] [-d /dev/ttyACM0]
```

- 115200 握手：发送 `sfw\n` → 板端打印 `SFW_READY 115200`；
- 切到 **1500000 bps**（F133 UART0 24 MHz 整数分频唯一可靠高速档；不要用 921600，实际会变成 750000）；
- 主机发送 header：`SFW1` + u32 size + u32 crc32（整包）；板端回 `H`；
- 帧格式：`SFW1` + u32 seq + 1024 B data（末帧补 0）+ u32 crc32(seq+data)；每帧回 `A`/`N`，超时/出错重传；
- 收完校验整包 CRC32，按 128 扇区（64 KB）一块写 SD 三个 LBA：`32800`、`73728`、`79872`；
- 打印 `SFW_DONE ...`，200 ms 后 `reset_cpu()` 软重启；主机切回 115200 等 `enter app_entry`/shell。

踩坑记录：
- 串口 shell 收到 `\r` 就执行命令；发送 `sfw\r\n` 会留下 `\n` 污染 header 首字节，**只发 `sfw\n`**；
- 921600 在 24 MHz UART 下 `quot=2` → 实际 750000，主机/板端收乱码；
- `mmc_block_write()` 单次最多 `SDC_ALIGN_DMA_BUF_SIZE = 64 KB`（128 扇区），超过直接返回 -1；必须分块；
- 写包同时写 `32800/bootA/bootB`，避免 boot0 选中未知分区；
- 板端 UART 实现关闭 RX 中断后直接轮询 `LSR/RBR`（`0x02500000+0x14/0x00`），带 2 s 字节超时；避免早期 `hal_uart_receive_no_block` 触发 store page fault；
- 升级期间 `serial_upgrade.c` 进入 `rt_enter_critical()`，避免异步日志/调度打断 1.5 Mbaud 帧；
- 切波特率后先等上次 `printf` 发完（100 ms），主机等 `SFW_READY` 再切。

## 4. 启动与 Wi-Fi/BT 检查

### 4.1 正常启动关键字（RTL8852CU）

启动日志应出现（顺序/文案可能随版本小幅变化）：

- USB 枚举：`[rtl_usb] WiFi iface=2 vid=0bda pid=c85a`；驱动注册 `register driver rc=0 wifi=1 bt=1`
- 芯片/固件：`chip_id=0x52`、`die-id 0x52 (8852C), cut 1`、`u2_nic ...` 下载成功、BB/RF/DACK/RX-DCK/IQK 校准完成
- 能力：`Kestrel station identity armed`（硬件 ACK + RX BlockAck）、TX bulk-OUT 端点 `0x05/0x09`、RX loop 启动
- 服务：`[ce] AES-128-CTR ready ...`、`[airdropd] radio: RTL8852CU ...`、`L3 bridge awdl0 ...`、`mDNS responder ... RTL8852CU-Drop`、`BLE ready: bd_addr=...`、`WebUI: http://0.0.0.0:8080/`、`AirDrop receiver on :8770 (TLS)` / `:8771 (TLS)`、`started: name="RTL8852CU-Drop" save=/mnt/E/airdrop`
- 空口：`[airdropd] ADDBA ... -> accepted(0) ... hw_ba=1`（RX BA）；`[wifi] BT coex -> Wi-Fi-only`（收到数据帧后钉 Wi-Fi）；`txstats submitted=... failed=0`

### 4.2 RTL8822CU（可选，`RTL_WIFI_DRIVER=8822cu`）

构建时必须显式指定驱动（默认仍为 8852cu）：

```bash
cd /mnt/workspace/d1s-wireless-disk/sdk/d1s-melis
set +u; source ./melis-env.sh; lunch d1s-wireless-disk
make -j8 RTL_WIFI_DRIVER=8822cu > /tmp/build8822.log 2>&1
pack -a sdcard
```

启动日志特征：`[rtl_usb] BT iface=0 vid=0bda pid=c82c ... ep_in=0x82 ep_out=0x02 ep_intr=0x81`、`WiFi iface=2 ... ep_in=0x84 ep_out=0x05 ep_intr=0x87`、`chip_id=0x13`、`register driver rc=0 wifi=1 bt=1`、`[wifi] TX bulk-OUT eps=3: 0x05 0x06 0x08`、`InitWrite ch=149 bw=80`、`InitWrite done`、`hardware ACK responder armed`、`radio: RTL8822C (RTL8812CU/RTL8822CU) ch=149/80MHz rx=1`、`BLE ready: bd_addr=...`、`mDNS responder ... name="RTL8822CU-Drop"`、`started: name="RTL8822CU-Drop" save=/mnt/E/airdrop`。当前统一栈真机复测：80 MB RX `exp317` 同步 TX 基线 = 18.870 s / 4.653 MB/s（`[perf] total_MBps=5.08 open_MBps=6.44 open_pct=78 slots_avg=12.56`）；启用 16 槽自回收异步 bulk-OUT 环后 `exp318`/`exp320` = 18.020 s / 4.873 MB/s 与 16.480 s / 5.329 MB/s（`total_MBps=5.32/5.82 open_MBps=5.64/6.17`，均 15 槽、`commit=1 rc=0`，`usb crc=0/timeouts=0`）。`exp319` 一次重试在 9.6 MB 收到 HTTP 400（窗口内 `rx_retry` 42%、`tcpdiag dup=19/drop=19`，`commit=0`，板端无崩溃；与历史偶发链路 400 一致）。`exp321` 起 ADDBA 会先回读校验硬件 BlockAck responder（`[wifi] Jaguar3: hardware BlockAck responder verified ... (MACID+net_type; no BA CAM entry needed)`），日志形如 `ADDBA from ... -> accepted(0) resp_amsdu=1 tx=0 hw_ba=1 repeat=0`；按 devourer `docs/aggregation.md`，Jaguar3 的 MACID+net_type responder 同时生成压缩 BlockAck，不写 `REG_BACAMCMD/CONTENT`，校验失败会拒绝 ADDBA（status 37）。`exp323` 起 RX 使用 8×16 KiB 异步 bulk-IN URB 环（`rtl8822cu_usb_wifi_rx_loop()`），exp323/324 实测逐步提升：exp323 9–15 槽 `open_MBps=7.76`、exp324 15 槽 **13.110 s / 6.699 MB/s**（`open_MBps=7.85`、rate `0x3f/0x3e` MCS9/8、`idle=33%`）；多 URB 完成顺序会使 `tsfback` 非零（约 1117–1150）而主机重排正常（`seq_ooo` 小、`tcpdiag oos` 低）；若出现 `[wifi] RX ring loop exit rc=...` 或 `RX ring stop timeout` 需检查 USB/URB 状态。`exp322` 的 `rxagg_size=5`/URB=32 KiB 已作为反例回退，保持 `agg=3/32`（即 size 0x03、timeout 0x20、16 KiB URB）。若启动/首包阶段出现 `EXC_LOAD_PAGE_FAULT` 且 backtrace 含 `hcd_ops_unlink_urb/usb_start_wait_urb`，说明仍走了同步 bulk-OUT/BULK-IN 超时 unlink 路径：当前 8822CU TX 热路径已改异步环、RX bulk-IN 超时已加长到 5000 ms；若复现可先重启板子并抓取串口 backtrace。发现时如首次打开分享面板只看到 AWDL 广播而无 mDNS 查询，重新打开 AirDrop 面板即可。TX 方向（D1s→iPhone）exp325 因 `rtl8822cu_dev_tx_frames()` 仍保留旧 `count > 16` 上限（而 `main.c` `TX_BATCH_MAX=32`）导致每批尾部丢帧、`txfail` 高而 `txstats failed=0`，90 s 仅到 36.7 MB 后失败；将上限对齐为 32 并同步 SDK 副本后，exp326 80 MB 发送成功（17.116 s / 5.085 MB/s，upload end 18.435 s / 4.764 MB/s，15 槽，iPhone 确认接收，`txfail=0`、`txstats failed=0`）。若后续 8822CU TX 再次出现 `txfail` 增长但 `txstats failed=0`，优先核对 `flsh=.../32` 与驱动 batch 上限/`TX_BATCH_MAX` 是否一致；TX 日志无 `[perf] summary`（该采集仅在 RX upload 期间触发）。RX 侧 exp327/328 进一步把 8822CU 默认策略对齐 vendor USB2.0/HALMAC 与 8852CU：`rxagg_size=0x05`（约 20 KiB）/ timeout `0x20` + 8×32 KiB 异步 bulk-IN URB（`rtl8822cu_devourer.cpp` 设置 `dcfg.rx.rxagg_size=5` 与 `dcfg.rx.urb_bytes=32768`；16 KiB URB 会截断/跨 URB 聚合，必须成对调整）；实测 `usb rx_ok` 10437→6524、`max_len` 15300→23052，exp327 5–15 槽下 `open_MBps=9.91`，exp328 9–15 槽（`slots_avg=14.70`、`open_pct=94%`）达到 **10.200 s / 8.610 MB/s**（perf `total_MBps=9.40`、`open_MBps=9.96`；main 1.68 s / RX 1.73 s / SD 1.54 s / server 2.95 s；`commit=1 rc=0`、`usb crc=0/timeouts=0`），较 exp324（13.110 s / 6.699 MB/s）主文件 +28.5%；旧同步路径 exp322 的 0x05/32 KiB 反例不再适用。RX 进一步在 exp330/332 提交无锁 SPSC RX 环、跳过 ACK/BA 解析与 RX 描述符 TSFL seqlock（exp330 15 槽 **10.070 s / 8.72 MB/s**、`total_MBps=9.58`、`open_MBps=10.17`、`rxretry ... ctrl=0`；exp332 `main tsf_ms=330→15`、`open_MBps=10.04`）；`--ack-now`、BLE 暂停/`--no-bt`、BT 共存自动切换（exp333–341）均无可靠收益或已回退。exp342–344 新增 `[perf] rxerr`（`REG_RXERR_RPT`：CCK/OFDM/HT/VHT OK/FAIL、FA、RX_FULL_DROP）与 `[perf] rxretry agg/single/amsdu` 诊断，定位默认 24 KiB RX FIFO 在 32 KiB URB/20 KiB 聚合下满丢帧（`drop=4957`、`rx_retry`≈20%）；按 vendor halmac 扩展模式 2 把 RX FIFO 调到 88 KiB（TX 192 KiB）后 exp344 15/15 槽达到 **8.820 s / 9.957 MB/s**（`total_MBps=11.00`、`open_MBps=11.64`、`rx_retry=2085/31650` 6.6%、`drop=522`），较 exp328 主文件 +15.6%、`open_MBps` +16.9%；TX FIFO 192 KiB 的 TX 80 MB 回归 exp345 已通过：header→last **15.687 s / 5.548 MB/s**、upload end **16.376 s / 5.363 MB/s**（exp326 为 17.116 s / 5.085 MB/s），`txfail=0`、`txstats failed=0`、iPhone 确认接收（`ba_rx=0` 因 `skip_ack_ba` 跳过 ACK/BA 解析，属预期）；exp346 新增 8822CU 原始帧 TX 快速路径（`rtl8822cu_dev_tx_frames()` 直接提交 802.11 帧到 `RtlJaguar3Device::send_raw_frames()`，与 `build_tx_block()` 共享 `build_tx_block_fields()`，绕过逐帧 radiotap 构造/解析与 vector 拷贝），header→last 提升到 **13.731 s / 6.338 MB/s**、upload end **14.649 s / 5.995 MB/s**（较 exp345 +14.2% / +11.8%，`txfail=0`、`txstats failed=0 inflight=0`、iPhone 确认接收）；同固件 RX 回归 exp347 **8.560 s / 10.260 MB/s**（`total=11.30`、`open=11.95`、15/15 槽、`rxretry frames=2355/31478`、`rxerr drop=435`）无退化。当前性能与最佳结论仍以 RTL8852CU 为准；详见 [docs/07-performance.md](docs/07-performance.md) §1.6。 exp348–357 的 vendor/Linux 驱动对比实验（TCP join 大包/立即 ACK、RX FIFO mode3 128 KiB + agg timeout 0x10、vendor FW 0x00120009、MIF max MPDU/A-MSDU、EFUSE crystal cap 写 0x1040、闭环 CFO tracking、RXPSF 低功耗过滤）均无明确吞吐收益，其中 exp356/357 在 80 MB 上传中途导致板端串口/USB 失联、需断电复位；已全部回退，源码已回到基线 0af2ee4（基线镜像已重编；实验固件需断电复位后刷回）。若复现“iPhone 一直等待中/串口无输出”，先断电复位，再用 `scripts/serial_flash.py` 刷回基线镜像；不要在高速 RX 期间从 RX 线程写 `0x1040`/RF 模拟寄存器或启用未验证的 RXPSF 过滤。

### 4.3 启动成功判据

1. 串口进入 shell 且无 PANIC/page fault；D2 心跳闪烁；
2. `[airdropd] started: name="RTL8852CU-Drop" ...`；
3. `[ce]` 自检通过；`[rtl_usb]` 无 bulk-OUT/IN 连续失败；
4. iPhone 解锁、打开 AirDrop 面板能看到 `RTL8852CU-Drop`；
5. 触发一次小文件/照片传输后 `/mnt/E/airdrop` 出现正式文件与 `._*` 元数据、无 `.part`，`[storage] commit=1 rc=0`。

## 5. 常用检查与测试命令

```bash
# 串口抓取（VM 上 /dev/ttyACM* 可能变化；先确认设备）
python3 - <<'PY'
import os, termios, time, select
fd = os.open('/dev/ttyACM1', os.O_RDWR | os.O_NOCTTY)
a = termios.tcgetattr(fd)
a[0] = a[1] = a[3] = 0
a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
a[4] = a[5] = termios.B115200
a[6][termios.VMIN] = 0
a[6][termios.VTIME] = 0
termios.tcsetattr(fd, termios.TCSANOW, a)
end = time.time() + 3
while time.time() < end:
    r, _, _ = select.select([fd], [], [], 0.1)
    if r:
        print(os.read(fd, 4096).decode(errors='replace'), end='')
PY

# 查看 USB / 串口
lsusb
ls -l /dev/ttyACM* /dev/bus/usb/001/*

# 反查地址（异常/backtrace）
riscv64-unknown-elf-addr2line -f -e sdk/d1s-melis/out/d1s-wireless-disk/ekernel/melis30.elf 0x400xxxxx

# 宿主机协议/单元测试
source env.sh && make -C tests && ./tests/test_airdrop

# VirtualBox OHCI/USB 丢失恢复
sudo ./scripts/recover-usb.sh
```

板端常用检查（串口 shell）：`free`、`ps`、`ll /mnt/E/airdrop`、`df`、`sfw`。注意 `rx=...B` 的上报值可能是归档声明/读取量，不是落盘字节；以 `[storage] bytes=... commit=1 rc=0`、正式文件大小与发送端核对为准。

### RX / TX 测试流程

- **RX（iPhone → D1s）**：确认板端启动完成、iPhone 解锁并保持 AirDrop 面板亮屏；从 iPhone 发送 `/mnt/E/airdrop/IMG_4274.MOV` 同源 80 MB 文件（87,820,487 B）；串口抓取直到 `/Upload -> HTTP/1.1 200 ... elapsed_ms=...`、`[storage]`、`[perf] summary/main/gcrypto/tasks` 结束。主指标 = 87,820,487 / elapsed_ms。
- **TX（D1s → iPhone）**：先确认 iPhone AirDrop 面板已打开并出现设备、保持解锁等待接收；在 Web `:8080`/API 触发发送，或通过串口 `asend <file> <peer-mac> <port>` 发送（`apeers` 查看 mDNS peer 端口，`d1s/asend_capture.py`/`d1s/run_send.sh` 可慢速下发命令并抓取）；串口抓取 `/Upload header`、所有 `send progress`、`send upload end` 与 `[asend] done`；主指标为 header→最后 progress，另记 upload end。iPhone 动态 mDNS 端口每会话变化，发送工具需使用 `apeers`/日志中的 `raw_port`（不要回退固定 8770）。
- **日志/指标口径**：见 [docs/07-performance.md](docs/07-performance.md) §2.1；字段速查见下节。

## 6. 常见故障与恢复

| 现象 | 可能原因 | 处理 / 结论 | 参考 |
|---|---|---|---|
| iPhone 看不到设备或面板关闭 | AirDrop 面板因锁屏/超时关闭；BLE/共存未初始化；PC 同 AWDL MAC 冲突 | 解锁并重新打开 AirDrop 面板保持亮屏；确认 `BLE ready` 与 `[wifi] BT coex`；停止 PC 侧同 MAC 实例；BLE 广播/共存见 exp115–123 | 07 §1.2 |
| iPhone 点击后一直“等待中”但板端未完成 | 早期 WebUI/监听 socket 阻塞（`O_NONBLOCK` 位值不兼容）；非 Upload 响应等 FIN | 已改用 `lwip_fcntl(fd, F_SETFL, 1)` + `lwip_close`，并修复响应/close_notify；若复现抓 `/Discover`/`/Ask`/`/Upload` 与 `[opendrop]` | 07 §1.1 |
| `/Upload` TLS 握手阶段 `EXC_LOAD_PAGE_FAULT` / `z_freechunk` | 大 pbuf 池（16 KiB）、6 MiB SD 池、`TCP_WND_UPDATE_THRESHOLD` 调整等触发 slab 堆损坏（根因未完全定位） | 回退到当前稳定配置（4 MiB TCP 窗口通过 `RT_LWIP_TCP_WND`/`TCP_RCV_SCALE` 配置，不额外放大 pbuf/SD 池）；冷启动恢复；任何内存/阈值改动先复测握手 | 07 §0.2、§1.3 |
| 启动/重配置后偶发 USB0 gadget 断言或 `rt_mutex_take` ISR 断言 | 单核并发/USB gadget 解除/重配时序问题；历史出现在 exp99 首次刷入与部分上传后 | 串口无响应时冷断电重启；保留日志与触发前后操作；避免运行中频繁拔插/重配置 | 07 §1.1 |
| Kestrel bulk-OUT 持续 `-116`（空闲较久或管理帧约 1.5k 后） | USB 端点 halt/恢复不足；同步 TX 卡死拖死主循环 | 已实现首帧/失败 `clear_halt`+一次重试、`tx_async` 超时 ≤250 ms、失败日志限流；失败后优先冷断电，记录 `mif_tx`/`txstats` | 07 §1.2 |
| 发现恢复后 ADDBA 反复重发、数据帧几乎全 `retry=1`、TLS 失败 | 早期 bulk-IN drain/连续 RX sink 接管破坏硬件 ACK/BA | 保留 exp158 基线：`initWrite` 末尾才启动 WP-release drain，`StartRxLoop` 先 `stop_wp_drain()` 再标准 `bulk_read_async_loop`；不要恢复早期 drain 覆盖 | 07 §1.2（0.3） |
| TX 途中 `tls write EHOSTUNREACH(113)` 或 HTTP 400 | lwIP 路由/源地址瞬态失败；retry-storm 误触发重调信道 | 已加 `tcp_route`/`ip6` 单 netif/源地址回退；retry-storm 改为连续 2 个采样 `calls>=64 && retry>=80%` 才重调；保持 RTO 500 ms | 07 §1.4.1–1.4.2 |
| TX 快但 `ba_holes`/`tls_wait_ms` 激增 | 加密/发送线程过快灌爆 Kestrel USB/MAC 队列 | 保持 lwIP TCP 软背压（桥接队列上限 30 帧）与 15 ms 窗口 guard；不要用固定 pacing/自适应 pacing 代替背压 | 07 §1.4.5 |
| RTL8822CU TX 很慢/失败且 `txfail` 持续增长但 `txstats failed=0` | `rtl8822cu_dev_tx_frames()` TX batch 上限与 `TX_BATCH_MAX=32` 不一致，超出部分被静默丢弃 | 保持 8822CU 上限 32（顶层与 SDK `src/` 副本同步）；对照 exp325 失败与 exp326 成功；`flsh` 最大 batch 应可达 32 | 07 §1.6 |
| 低占空比下吞吐骤降（5/3 槽） | iPhone 自行切换 AWDL TLV18 时隙；镜像/force-master 无效 | 属协议行为，记录 `slots_min/max/avg`、`open_pct` 分组对比；不要按单次总耗时判断代码退化 | 07 §2.2 |
| 串口 921600 乱码 / `sfw` 首字节错 | UART 分频与 shell `\r` 处理 | 用 1500000；只发 `sfw\n`；必要时重新执行 `serial_flash.py` | 本文件 §3.2 |
| VM 内串口/USB 突然全部消失 | VirtualBox OHCI 停止（`journalctl -k -g 'HC died|frame counter'`） | 停止串口/烧录、卸载 USB 存储，运行 `sudo ./scripts/recover-usb.sh`；串口设备名可能变化 | 本文件 §5 |
| SPI NOR 无法启动 | 板卡 U8 无响应，读取全 0xFF | 固定从 SD 卡启动；不要依赖 NOR 恢复；当前镜像也超出 1 MiB `bootA` | 本文件 §2–§3 |

## 7. 日志字段速查

| 日志标签/字段 | 用途 |
|---|---|
| `[perf] summary`：`dur_ms idle_pct open_ms open_pct sched_pct ext_ms slots_min/max/avg rxdata rxbytes total_MBps open_MBps` | 整段性能、时隙、开窗与 802.11 吞吐 |
| `[perf] main`：`tsf_ms sched_ms flush_ms reorder_ms mdns_ms airdrop_ms webui_ms` | main 线程子项墙钟耗时（upload 结束时一次） |
| `[perf] gcrypto`：`ghash_ms ce_ms sw_ms ce_bytes sw_bytes updates` | GCM 加密/解密 CPU 与 CE 时间 |
| `[perf] tasks` | RT-Thread 各任务 CPU（server/main/RX/drop_sd/tcpip）与 idle |
| `[storage]`：`bytes calls fwrite_us max_us drain_us close_rename_us fat_writes fat_sectors commit rc wait_ms copy_ms` | 落盘正确性与 SD 写入/等待/拷贝开销 |
| `[airdropd] tcptx` | lwIP TCP 发送状态：`inflight/unsent/cwnd/wnd/sbuf/mss/rtos/fr/dupacks/maxcwnd` |
| `[airdropd] txstats` | TX USB/BA：`submitted/failed/inflight/txbars/qos/plain/ba_rx/ba_bits/ba_holes/qbad` |
| `[airdropd] brx` | 桥接 RX：`calls/fwd/eth/bytes/amsdu/subs/badsub/retry/seqgap/seqqoo/join_*` |
| `[airdropd] rxreorder` | 64 帧重排：`recv/delivered/buffered/dup/timeouts/missing/maxgap/late` |
| `[airdropd] rxagg` | `frames/paggr/ppdus/maxrun/amsdu` |
| `[airdropd] AWDL` | `ch/rxdata/rxbytes/rate/bw/tx/fail/openms/schedms/txopenms/extms/presms` |
| `[airdropd] seg` | 主循环分段：`poll_us/rxq_wait_avg_us/rxq_wait_max bridge tap_us/tap_tx` |
| `[airdropd] rxseg/rxseg_tsf`、`peers`、`rx_open/rx_closed` | RX 数据间隙分布、peer 与开窗计数 |
| `[rtl_usb]`、`[wifi]`、`[ce]`、`[opendrop]`、`[lwip]`、`[recover]` | USB 枚举/错误、共存、CE 自检、HTTP/TLS 请求与异常恢复 |

**当前默认参数**（`apps/airdropd/src/airdrop_run.cpp`）：`--diag --rx-workers 1 --rx-reorder-timeout-ms 5 --channel 149 --width 80 --tx-ampdu`。

**诊断开关**（`main.c`，仅 A/B/定位用，改动前记录）：`--no-rxba`、`--no-amsdu`、`--ack-now`、`--ack-interval-us N`、`--rx-workers N`、`--rx-agg-size N`、`--rx-agg-timeout N`、`--rx-reorder-timeout-ms N`、`--no-rxreorder`、`--tx-ampdu`、`--tx-report N`、`--force-master`、`--pin-channel`、`--channel/--width`、`--loopback-bench N`、`--dump-rx`、`--no-bridge`、`--no-radio`、`--no-bt`、`--retry N`、`--rate N`、`--port/--web-port/--save-dir/--cert/--key/--bt-fw` 等。`env_get()` 恒为 NULL，不能用环境变量切换。

## 8. 已验证 / 未决

**已验证**
- [x] 从 SD 卡启动 Melis 到 `app_entry`；D2 LED active-low 心跳
- [x] RTL8852CU `0bda:c85a` 枚举、固件下载、Wi-Fi raw TX/RX、AWDL、TSF、硬件 ACK/BA
- [x] RTL8852CU BT/BLE：固件下载、BD_ADDR、LE 广播/扫描、共存；iPhone 发现 `RTL8852CU-Drop`
- [x] FEL 全量写 SD 与串口 `sfw` 在线升级（三处写入/校验/软重启）
- [x] 入站 `/Discover`、`/Ask`、`/Upload`、TLS 1.2、DVZip/CPIO、AppleDouble 与 SD 落盘（80 MB）
- [x] 出站 TX 流式发送与 Web/API 触发
- [x] RX exp315 7.970 s / 11.020 MB/s（80 MB 单次/15 槽，perf `total_MBps=12.09`、`open_MBps=12.87`，server 2.83 s）；TX exp297 12.557 s / 6.931 MB/s（单次 80 MB，详见 07）

**未决**
- [ ] SPI NOR（U8）无响应，当前仅 SD 启动
- [ ] 9/5 槽场景性能与 100 MB × 5 次稳定性/SHA-256 验收
- [ ] `-O2` 与 RX 改动后的 TX 回归
- [ ] TLS 握手阶段 slab 堆 `z_freechunk` 根因；USB0 gadget 偶发断言；长空闲后 bulk-OUT `-116`
- [ ] 联系人模式 Apple 身份/证书；Apple 归档元数据/预览解析

## 9. 调试记录索引

DEBUG 只保留操作与结论摘要；完整实验数据、日志文件名、失败配置见 [docs/07-performance.md](docs/07-performance.md)。

| 阶段 | 实验范围 | 关键结论 | 详情 |
|---|---|---|---|
| 首次 bring-up | 早期 1–3 | 事件唤醒/固定 RX 环修复页错误；合并写 + 异步 SD 将单图 98 s→5 s；SD ready 快速返回 | 07 §1.1 |
| RTL8822CU 吞吐与协议定位 | 4–111 | FAT 同步、RX ADDBA 退回归因（拒绝 ADDBA 单帧较快）、延迟 ACK/多 worker 无益、占空比由 iPhone 决定、静态/低占空比测量边界 | 07 §1.1 |
| RTL8852CU 迁移与首次真机 | 112–132 | Kestrel 独立驱动、BT/BLE 共存修复、首次 RTL8852CU 87.8 MB 落盘（约 1.6 MB/s）、bulk-OUT `-116` 恢复 | 07 §1.2 |
| ACK/BA 回归定位与恢复 | 135–158 | 定位早期 bulk-IN drain/连续 sink 接管破坏硬件 ACK/BA；恢复后 1.92 MB/s 基线 | 07 §1.2 |
| 异步 TX/重排/段合并 | 159–171 | 异步 bulk-OUT ring、TCP 段合并、延迟 ACK 20 ms + 共存修复，修复高重传慢态 | 07 §1.2 |
| RX 爬坡 | 172–206 | CE/GHASH 重叠、多块 GHASH/展开、TLS 零拷贝、异步 SD 对齐/256 KiB、CHECKSUM 跳过、MIF 对齐、retry-storm 修复；5.16 MB/s | 07 §1.3 |
| TX 方向 | 237–297 | `WD_PAGE`/SD POSIX 读/2 MB sndbuf/TX A-MPDU 64/BAR 100 ms/wire-phase/RTO 500 ms/route 回退；raw 快速路径/64 KiB URB/CE/GHASH 流水/pbuf 零拷贝/CE 直接输出；6.93 MB/s | 07 §1.4 |
| RX 与 TX 联合优化 | 298–316 | 16 MiB SD 环、`drop_sd` 优先级 20、热路径 `-O2`、4 MiB TCP 窗口、无锁 RX 环/TSF seqlock、TCP join 直写 pbuf、join 缓存、错位快速拷贝（含 storage SD 块）、poll 统计批量更新、关闭未使用 RX 质量统计、enqueue 去锁、TLS 独立解密缓冲 `in_dec` + CE direct-out 与 GHASH 完全重叠、CE 任务复用/缓存维护精简；**11.020 MB/s**（exp315，80 MB 单次/15 槽，server 2.83 s）；GHASH 4 路/2 路聚合、原地两半流水、`drop_sd` 降优先级 23 退化均已回退 | 07 §1.5 |
