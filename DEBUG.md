# DEBUG / 板卡调试手册

> 最后更新：2026-12-20 · 适用于 LCPI-PC-F133（D1s/F133）+ RTL8822CU + SD 卡
>
> 当前阶段：实验 82 仍为小文件最佳（1.30 s ≈ 1.48 MB/s，`open_MBps=2.52`）；实验 100（`913f46a0`）87.8 MB 大文件 70.87 s、全程 1.34 MB/s、`open_MBps=2.07`。lwIP SACK 确认协商并发送（`sack_acks=10316`/`sack_blocks=11700`），`tcpdiag oos` 12577→8378，但吞吐未升。Linux 6.8 无 RTL8852CU USB 内核驱动，改用 PC RTL8852CU 用户态原始对发测得 RTL8822CU 空口接收 1400/2304/3500/6000 B 单 MPDU 为 4.05/6.39/9.24/12.07 MB/s（交付率 93.8–94.8%/77.6%），确认瓶颈在 iPhone/AWDL 发送端与 TCP/调度而非 8822CU 空口。已停止 PC 上同 AWDL MAC 的冲突实例，实验 101 抓包 `out/perf/upload101.log`。见 [10 MB/s 瓶颈与实验计划](docs/07-performance.md)。

## 1. 物理连接

| 功能 | 引脚 / 接口 | 说明 |
|------|-------------|------|
| 调试串口 UART0 | `PE2`=TX、`PE3`=RX、`GND`（P2: pin3/pin4/pin1） | 115200 8N1，USB 串口 CH343 `1a86:55d3` → `/dev/ttyACM0` 或 `/dev/ttyACM1`（按枚举顺序漂移，脚本已支持自动探测） |
| FEL USB | USB0 Type-C OTG | `1f3a:efe8`；串口 RTS 接 FEL 控制；udev 规则 `99-allwinner-fel.rules` |
| Wi-Fi/BT | USB1 Type-C HOST | RTL8822CU `0bda:c82c` |
| SD 卡 | SDC0（TF 座） | 4-bit，检测脚 PF6；当前系统从 SD 卡启动（SPI NOR 不可用/未响应） |
| 状态灯 D2 | `PD22` | 经 Q1 驱动，**低电平点亮（active-low）**；独立 `led` 线程亮 100ms / 灭 900ms（1 秒闪一次） |
| USB0 运行态 gadget | `18d1:d002`（Melis adbd） | 板子正常启动后会枚举；UART0 仍为调试控制台 |

## 2. 构建与打包

```bash
source env.sh
cd "$MELIS_DIR"
lunch d1s-wireless-disk
make -j$(nproc)
pack -a sdcard     # SD 卡镜像：out/d1s-wireless-disk/melis_d1s-wireless-disk_uart0_8Mcard.img
pack -a nor        # SPI NOR 镜像（当前板子不用）
```

产物目录：`sdk/d1s-melis/out/d1s-wireless-disk/image/`。

> 命名说明：`ekernel/Makefile` 中 `MOD_NAME := melis30` 是历史构建模块名，因此产物仍叫 `ekernel/melis30.elf/.bin`；实际版本来自 `include/melis/eboot/boot.h` 的 `MELIS_VERSION "4.0.0"`，启动 banner 已显示 `version : V4.0.0`。
- `melis_pkg_nor.fex`：内核/协议栈包（串口升级时上传的文件）
- `boot0_card.fex`、`sunxi_mbr_card.fex`、`env.fex`、`data_udisk.fex`：首次 FEL 写卡用

## 3. 烧录

### 3.1 FEL 在线写 SD（首次 / 救砖）

使用仓库脚本 `scripts/fel_flash_sd.py`（自动构建/复用 `out/tools/xfel` 与 `scripts/fel_sd` SPI payload）：

```bash
# 全量写 SD（首次/救砖；默认）
./scripts/fel_flash_sd.py

# 只更新内核包到 32800/bootA/bootB（快速）
./scripts/fel_flash_sd.py --pkg-only
```

脚本内部步骤：

1. 检查/构建 `out/tools/xfel`（git clone xboot/xfel，bulk timeout 补丁为 600s）和 `out/tools/sd_spi.bin`（`scripts/fel_sd/start.S` + `sd.c`）；
2. 板子进入 FEL（断电上电前拉低/控制 FEL；串口 RTS 跳线）；
3. 执行 `xfel ddr f133`（会覆盖 SRAM `0x20000`，之后必须重新写 SD payload）；
4. 写 payload 到 `0x20000`；
5. 依次写入以下区域（全量模式；`--pkg-only` 只写 pkg 三处）：

| 区域 | LBA（512B 扇区） | 内容 |
|------|------------------|------|
| boot0 | 16 | `boot0_card.fex`（64KB） |
| boot_pkg | 32800 | `melis_pkg_nor.fex` |
| MBR | 40960 | `sunxi_mbr_card.fex` |
| bootA | 73728 (=40960+0x8000) | `melis_pkg_nor.fex` |
| bootB | 79872 (=40960+0x9800) | `melis_pkg_nor.fex` |
| env / env-redund | 86016 / 86024 | `env.fex` |
| ROOTFS | 86032 (=40960+0xb010) | `data_udisk.fex` |

- 写完后必须**断电再上电**：SPI 模式写入后 SD 卡停在 SPI 模式，watchdog 热复位不会给卡断电，会再次落回 FEL。
- `xfel` 驱动超时已从 10s 调到 600s（脚本自动 patch `out/tools/xfel/fel.c`）；小工具用法：
  ```bash
  xfel ddr f133
  xfel write 0x20000 out/tools/sd_spi.bin
  # params: op,lba,count,buf,result,card_type,progress,init_delay,data_delay (9 x u32 @0x30000)
  xfel write 0x40000000 /tmp/fel_region_pkg_cs.bin
  xfel write 0x30000 /tmp/fel_params.bin
  xfel exec 0x20000
  xfel read32 0x30010   # result
  xfel read32 0x30018   # progress (sectors)
  ```
- SD payload 参数：`op=0` 探测，`1` 写，`2` 读；`result=0` 成功；`buffer` 建议放 DDR `0x40000000`。

### 3.2 串口在线升级（日常更新，无需 FEL）

板端命令 `sfw`（`drivers/rtl8822cu/port/serial_upgrade.c`），主机脚本 `scripts/serial_flash.py`：

```bash
# 先确保串口没被其它进程占用（例如 serial_capture.py）
./scripts/serial_flash.py [image/melis_pkg_nor.fex] [-d /dev/ttyACM0]
```

- 115200 下握手：发送 `sfw\n` → 板端打印 `SFW_READY 115200`；
- 板端切到 **1500000 bps**（F133 UART0 24MHz 整数分频唯一可靠高速档；不要用 921600，实际会变成 750000）；
- 主机发送 header：`SFW1` + u32 size + u32 crc32（整个文件）；
- 板端回 `H`；
- 上传固定帧：`SFW1` + u32 seq + 1024B data（末帧补 0）+ u32 crc32(seq+data)；每帧板端回 `A`/`N`，主机超时/出错重传；
- 全部收完后整包 CRC32 校验，然后按 128 扇区（64KB）一块写 SD 的三个 LBA：`32800`、`73728`、`79872`；
- 打印 `SFW_DONE ...`，200ms 后 `reset_cpu()` 软重启；
- 主机切回 115200 等 `enter app_entry` / shell。

踩坑记录：
- 板端 UART 配置用 `_uart_config_t` + `rt_device_control(dev,0,&cfg)`；`rt_console_get_device()` 即控制台设备；
- 921600 在 24MHz UART 下 `quot=2` → 实际 750000，主机/板端会收乱码；
- 串口 shell 收到 `\r` 就执行命令，若发送 `sfw\r\n`，`\n` 会留在 RX FIFO/mailbox，导致 header 第一个字节变成 `\n`；主机必须只发 `sfw\n`；
- 早期用 `hal_uart_receive_no_block(..., timeout)` 在带超时路径触发了 `EXC_STORE_PAGE_FAULT`（`hal_uart.c:1206`，`srb a5,s2,s0,0` 的基址寄存器异常）；当前实现改为关闭 UART0 RX 中断后直接轮询 `LSR/RBR`（`0x02500000 + 0x14/0x00`），带 2s 字节超时，避免阻塞卡死；
- `mmc_block_write()` 单次最多 `SDC_ALIGN_DMA_BUF_SIZE = 64KB`（128 扇区），超过直接返回 -1；写 639KB/917KB 必须分块；
- 写包到 SD 时同时写 `32800 / bootA / bootB`，避免 boot0 实际选中未知分区；
- 串口波特率切换后要先等上次 `printf` 发完（100ms），主机等 `SFW_READY` 后再切波特率。

## 4. USB / RTL8822CU 已确认信息

串口启动日志（新固件）：

```
[rtl_usb] BT iface=0 vid=0bda pid=c82c speed=3 ep_in=0x82 ep_out=0x02 ep_intr=0x81
[rtl_usb]   ep[0] 0x81 intr mps=16 / ep[1] 0x02 bulk out mps=512 / ep[2] 0x82 bulk in mps=512
[rtl_usb] WiFi iface=2 vid=0bda pid=c82c speed=3 ep_in=0x84 ep_out=0x05 ep_intr=0x87
[rtl_usb]   ep[0] 0x84 bulk in mps=512 / ep[1] 0x05 bulk out mps=512 / ep[2] 0x06 bulk out mps=512 / ep[3] 0x87 intr mps=64
[rtl_usb] control 0xC0/5 reg 0x00fc rc=1 chip_id=0x13
```

- Melis USB1 以 highspeed（speed=3，USB2.0 480Mbps）枚举；
- vendor 控制传输：`bmRequestType=0xC0` 读 / `0x40` 写，`bRequest=5`，`wValue=reg`，`wIndex=0`（32-bit 地址时 `wIndex=addr>>16`）；
- 自定义 `usb_driver` 注册注意：`memset` 后必须 `USB_INIT_LIST_HEAD(&drv.virt_dev_list)`，否则 `usb_virt_bus_drv_reg` 报 `drv's dev_list not empty`；
- 驱动注册在 `app_entry` 中，`usb_host_func_drv_reg()` 会扫描已存在未绑定接口并触发 probe。

## 5. Devourer 移植（进行中）

- 源码已从参考仓库复制到 `third_party/devourer/{src,hal}`（Jaguar3/8822C 子集编入工程）；
- Melis 侧新增：
  - `drivers/rtl8822cu/port/rtl8822cu_usb_melis.{c,h}`：控制/批量传输 C API + endpoint 信息；
  - `drivers/rtl8822cu/rtl8822cu_devourer.{cpp,h}`：Melis transport 实现 + 参考 C API；
  - `drivers/rtl8822cu/port/cxx_compat/{thread,mutex,condition_variable,span}`：基于 Melis pthread 的 C++ 兼容层；
- Kbuild 调整：C++ 改为 `-std=gnu++17 -fexceptions`；`include/melis/ktimer.h` 增加 `extern "C"` 修正 C++ 链接；
- 已能编译/链接 `RtlJaguar3Device` + HalJaguar3 + 8822C PHY/FW；当前 kernel 统计约 text 2.40MB / data 2.20MB / bss 0.48MB（含 lwIP、mbedTLS、AirDrop、devourer、zlib）；
- 完整 AirDrop main 已从 `rtl-wireless-disk/apps/airdropd/src/main.c` 移植：
  - 去掉 Linux signal/TAP/stat/getenv 依赖；`getenv` 返回 NULL，`nanosleep`/`sched_yield` 改为 `platform_sleep_ms`/`rt_thread_yield`；
  - BT 改用 `rtl8822cu_bt_melis_*`；桥接发送只保留 64 项 lwIP 出口队列；
  - `app_entry` 创建独立 `led` 线程和 256KB 栈的 `airdropd` 线程，主流程不再跑在 16KB 的 `kstartup` 栈上。

### 5.1 已验证的启动路径

```
[rtl_usb] register driver rc=0 wifi=1 bt=1
[airdropd] usb wifi present=1 bt present=1
[wifi] InitWrite ch=6 bw=20
...
[wifi] InitWrite done
[airdropd] hardware ACK responder armed
[airdropd] CCA gates primary=on edcca=on
[airdropd] radio: RTL8822C (RTL8812CU/RTL8822CU) ch=6/20MHz rx=1
lwIP-2.1.0 initialized!
[airdropd] L3 bridge awdl0 ifindex=2 ipv6=fe80::0000:00ff:fe00:0001
[airdropd] mDNS responder on ff02::fb:5353 service_id=020000000001 name="RTL8822CU-Drop"
[airdropd] BLE ready: bd_addr=e3:e7:f3:b7:f6:f8
[airdropd] WebUI: http://0.0.0.0:8080/
[airdropd] AirDrop receiver on :8770 (TLS)
[airdropd] AirDrop receiver also on :8771 (TLS)
[airdropd] started: name="RTL8822CU-Drop" save=/mnt/E/airdrop
```

### 5.2 已解决：InitWrite / 网络 / BT 根因

- **`InitWrite` 之前控制传输全是 `-19 ENODEV`**：`rtl8822cu_usb_melis_init()` 没有调用点，`g_wifi.ready == 0`。已在 `main.c` 打开 radio 前注册 USB 功能驱动并等待 Wi-Fi/BT present。
- **lwIP 线程优先级断言**：Melis 的 lwIP `ethernetif.c` 默认 `RT_ETHERNETIF_THREAD_PREORITY=0x90`（144），超过 `RT_THREAD_PRIORITY_MAX=32`。已在 SDK `rtconfig.h` 定义 `RT_LWIP_ETHTHREAD_PRIORITY=20`、`RT_LWIP_ETHTHREAD_STACKSIZE=2048`。
- **BT HCI 固件下载/BD_ADDR**：
  - RTL8822CU USB HCI 的 command 走 control endpoint `bmRequestType=0x20, bRequest=0`，数据去掉 H4 `0x01` 前缀；ACL bulk OUT 去掉 H4 `0x02` 前缀；固件分片编号按 btrtl `frag_num = len/252 + 1` 处理。
  - Melis `usb_bulk_msg()` 用于 interrupt IN 管道时未设置 `urb->interval`，报 `usb_submit_urb: interval ERROR` 且每次超时；已在 SDK `usb_msg_base.c` 对 `usb_pipeint(pipe)` 改用 `usb_fill_int_urb()`。
- **路径**：Melis POSIX `fopen()` 使用 `/mnt/D`（minfs rootfs）和 `/mnt/E`（FAT UDISK），原有 `d:/...` 路径会失败。固件/TLS 证书由 `data_udisk.fex` 放到 `/mnt/D`，接收文件目录改为 `/mnt/E/airdrop`。
- **残留风险**：C++ 异常展开（`.eh_frame`/`__register_frame_info`）仍不可靠；当前正常 bring-up 路径不再抛异常，`kernel.lds` 已保留 `.eh_frame` 8 字节对齐修复。

### 5.3 iPhone 可见但点击后等待（2026-12-16）

1. **发现**：原主循环在首帧 MIF 后阻塞于 WebUI `accept()`。Melis 的 DFS `fcntl` 不管理 lwIP socket，newlib 的 `O_NONBLOCK=0x4000` 也不同于本 SDK 的 lwIP 位值 1。WebUI、mDNS、AirDrop 监听端改用 `lwip_fcntl(fd, F_SETFL, 1)`，socket 用 `lwip_close`。此前已观察到 MIF 每 5 秒约 20 帧、ADDBA、mDNS 查询、TLV18 跟随至 149/80MHz；用户确认可见。仅凭 HTTP 响应长度无法判定具体请求。
2. **异常与回退**：点击期间出现 USB OUT 等待 `rt_sem_take` 的抢占级别断言；后续加入 TX 并发打印的版本在启动时出现栈检查失败。128 KiB 栈范围 `[0x41356000,0x41376000)`，保存 SP `0x4046a438` 落在中断栈，栈底仍为 `0x23`，水位约 5%。扩大栈、移动 IRQ 保存槽均未消除故障，尚不能断言是栈耗尽或内核错误。撤回 `exception_s.S` 和 `scheduler.c` 实验，保留 SDK 已验证的 USB/lwIP 修复和栈检查。
3. **发送**：删除第二层 TX 队列、worker、条件变量和逐轮打印。lwIP 仍只入队；主循环在 AWDL 开窗或原有 RX 延展期内，释放桥接锁后同步提交，每轮最多 4 帧，失败停止本轮。保留 MIF、ADDBA、信道跟随和 mDNS。主循环每轮短暂休眠，使较低优先级的 USB RX、TLS 线程也有机会运行。
4. **64 MiB DDR**：链接范围 `0x40000000..0x44000000`（末端不含），本次 `_firmware_end=0x404c2a90`，起始至该地址约 4.76 MiB（含 SBI、静态区、对齐）。主线程栈 256 KiB，双 TLS 接收线程各 128 KiB；桥接队列 64×1600 B 载荷；Wi-Fi RX 同时限制 2048 帧和 2 MiB 排队载荷，满时淘汰最旧帧，另计容器开销。上传复用连接已有的至少 8 KiB 堆缓冲区，解压输出改为每流独立 8 KiB 堆缓冲区，移除 64+32 KiB 局部数组。ELF 中 `handle_conn`（含内联上传）栈帧 16560 B，`inflate_feed` 128 B，非完整调用链峰值。其余 DDR 由 Melis、GUI、USB、lwIP、TLS 等共享，不将余量视作可用堆；冷启动和传输时用 `free`、`ps` 对照。
5. **验证**：`make -C tests && ./tests/test_airdrop` 通过；明文 loopback 的 `/Ask` 和 `/Upload` 均返回 200，65,537 B 二进制文件落盘逐字节一致。`make -j$(nproc)`、`pack -a sdcard` 通过，ELF 无 `tx_worker`、`g_txq`。上板检查 `tx=direct servers=2`、`mif_tx` 持续增长、`txfail`、TLS 握手、`/Discover`、`/Ask`、`/Upload`（有 Expect 时回 100 Continue）、最终 HTTP 200 和 `ls /mnt/E/airdrop`。以 iPhone 发送完成和文件大小/内容校验为准。

本轮 `scripts/fel_flash_sd.py --pkg-only` 已写入 `pkg_cs`、`bootA`、`bootB`，每份 2080 扇区，返回值均为 0。镜像 1,064,960 B，SHA-256 `b185d2cdb8fbbb510e401f19e2dce5943caa6a361d51fcda2ef2721b24471da3`。未重写 ROOTFS/UDISK。

冷启动及用户手动复位各一次，均到达 `tx=direct servers=2`，未见原栈检查失败或抢占断言。第二次启动后 `mif_tx` 从 20 持续增长到 231；空闲时 `free` 报告总堆 62,115,840 B、已用 13,145,944 B、峰值 13,158,216 B，剩余约 46.70 MiB。此为传输前基线，非上传峰值。

### 5.4 首次真机上传：RX 线程页错误

单队列版与 iPhone 完成 TLS 1.2、`/Discover` 200、`/Ask` 200，进入 `POST /Upload expect_continue=1`。`ll /mnt/E/airdrop` 显示 `IMG_4253.JPG.part` 约 889 KiB，未见最终 200。旧日志 `rx=1920963B` 是 `us_start_file` 根据归档头上报的声明长度，不能视为已写字节。此时总堆峰值 13,595,288 B，接收服务线程栈水位约 21%。

该版 ELF 的 `0x400394d2` 为 `__internal_free`，`0x40109e2c` 为 vector 析构，`0x4010b4ac` 对应 `enqueue_rx` 淘汰队首的 `pop_front()`。这是故障发生点，尚未证明非法指针的来源。后续改为开启 RX 时一次分配 2 MiB 字节环及 2048 项元数据，出队时复制到主线程私有缓冲后解锁再回调。打印 `announced` 和 `rxdrop`。`make -C tests check` 包括 10,000 次随机入队/出队与参考 FIFO 对照，已通过。修订包 SHA-256 `7376bdb5f8f2bd604050034cac0afbfd1ac59025c46826ad277af8ac52477953`，待烧录复测。

修订包已通过 `/dev/ttyACM0` 串口升级，三处 `SFW_WRITE rc=0`，`SFW_DONE size=1064960 crc=5af8dac6`。启动确认 `tx=direct servers=2`、`rxdrop=0`、`mif_tx=20→39`，空闲堆已用 15,295,352 B，剩余约 44.65 MiB。上次的 `IMG_4253.JPG.part` 仍在，待 iPhone 重传验证。

### 5.5 固定 RX 环版本：iPhone 上传落盘，耗时异常

`/tmp/opencode/upload39.log`：149/80 MHz，TLS 1.2，`/Discover` 200 → `/Ask` 200 → `POST /Upload expect_continue=1` → `/Upload -> HTTP/1.1 200 read=1918634 elapsed_ms=98320 write_rc=0`。服务端读取量约 19.5 kB/s（含 HTTP 封装），不是原图字节数。`ll /mnt/E/airdrop` 确认 `IMG_4253.JPG` 1875 KB 和 `._IMG_4253.JPG` 1 KB，未见 `.part`。`ok=2` 是两个归档条目，非两次发送。峰值堆 15,746,744 B，结束后回到 15,295,352 B。

手机长时间显示等待、无进度条。`rxdrop=0`、`txfail=0` 仅说明本地环和 USB 提交计数，不能排除无线重传或 TCP 停顿。上传前有一次 URB unlink 告警，200 后有一次 TLS 建连失败，随后再次 Discover 200。尚未确认手机收到最终响应或文件哈希一致。下一步对照分段读取、写盘耗时、AWDL 开窗和 TCP ACK 时间，分辨数据阶段与最终应答延迟。

### 5.6 等待中：按事件调度与最终响应诊断

固定环版两次上传本地 HTTP 200 分别耗时 98.32、111.35 秒，用户确认几分钟后手机仍显示等待。`write_rc=0` 只表示本地写成功。SDK `CONFIG_HZ=100`，旧版每轮延时可能等到下一次 10ms tick，超过开窗起止保护时间（3/4 ms）。当前 lwIP `TCP_WND=1460*32`、`PBUF_POOL_SIZE=64`、TCP 接收邮箱 10 项；不能把 Linux 的 4 MiB socket 选项当成 lwIP 实际窗口。

事件版不改 eKernel。USB RX 批处理结束及 lwIP 出口入队后通知 RT-Thread event，队列仍有积压时再次唤醒；空闲超时 1 tick。主循环使用 `ktime_get()` 微秒时间，TSF 读取失败按实际时间推进。`wakes` 为事件唤醒累计值，`max_queue_us` 为报告期最大桥接排队时间（含等窗），`drops` 为桥接队列累计溢出。每 256 KiB 报告 HTTP 正文、累计读取等待、解压和写入耗时；完成响应后发 TLS close_notify 并限时读取对端关闭信号。对端关闭信号仍需结合手机结果判断。

`make -C tests check`、固件编译和打包通过，串口写三处返回 0，`SFW_DONE crc=f4528ccf`。启动后 `wakes=281→610`，`mif_tx=20→39`，待同图对照。

### 5.7 首次双端确认成功（2026-12-16，事件版）

镜像 SHA-256 `23a3dd89ea798755ec38b0c08bf35d9863243786528982c2acbef734ec9d7081`，串口记录 `/tmp/opencode/upload40.log`。iPhone 用户确认进度条走完并显示「已发送」。TLV18 跟随至 149/80 MHz，`/Discover`、`/Ask` 均返回 200，随后：

```text
[opendrop] POST /Upload expect_continue=1
[opendrop] /Upload -> HTTP/1.1 200 read=1918606 elapsed_ms=98120 write_rc=0
[opendrop] upload TLS shutdown: peer close_notify rc=-30848
```

`-30848` 为 mbedTLS 对端正常关闭通知。`ll /mnt/E/airdrop` 显示 `IMG_4253.JPG`（1875 KB）与 `._IMG_4253.JPG`（1 KB），无 `.part`。`ok=2` 为照片与元数据两个条目；`fail=0 txfail=0 rxdrop=0`。堆峰值 15,751,744 B，结束后 15,295,360 B。未做原图哈希比对。

本次约 19.6 kB/s，耗时与旧版最快一次接近。正文达到 1,841,044 B 时，累计读取 40.42 s，解压与写入路径 53.68 s，最长单次读取 1.04 s。两项均为墙钟时间，含线程等待。下一步分开统计解压、文件写入及线程等待，保持本版作对照，不能据此单独归因于 SD 卡或 10 ms tick。

### 5.8 10 MB/s 优化实验 1：合并文件写入

基线主仓库 `b346110`、SDK `1ce544f1`。目标按接收文件字节数 / 上传到提交完成的秒数计算（十进制 MB/s），大文件持续传输另测。基线同图 98.12 s。实验版仅为非追加文件设置独立 64 KiB stdio 全缓冲，直至 `fclose` 后释放；分配失败沿用默认缓冲。写入或关闭失败不提交 `.part`。保持原 ACK、无线与内核参数便于对照。

`make -C tests check` 通过（含跨缓冲上传和撤销覆盖），`make -j$(nproc)`、`pack -a sdcard` 通过。串口首次在块 119 中断，重试三处写入均成功，`SFW_DONE crc=91486a77`，`tx=direct servers=2`，唤醒计数正常增长。对照同图 `[storage]` 的字节数、应用写调用次数、累计/最长 fwrite 耗时及关闭重命名耗时；这些计时含调度，调用次数不等于 SD 物理请求数。结合 `/Upload` 总时间、手机完成提示与文件校验判定收益。

同图实测：`IMG_4253.JPG` 1,920,963 B，20.58 s（约 93.3 kB/s，基线的 4.77 倍），HTTP 200、TLS peer close_notify、手机确认完成。主图 314 次 fwrite 合计 4.00 s，最长 194.7 ms，关闭及重命名 461 ms。正文约 1.84 MB 时读取累计 14.75 s，解压及写入 4.06 s，读取最长 1.2 s。单次数据受 AWDL 时隙影响。

### 5.9 实验 2：有界异步 SD 写入

SDK 工程启用 `AIRDROP_ASYNC_SD`，共享 8×64 KiB 数据块，一个 `drop_sd` 线程按 FIFO 写入。仅一个非追加文件占用队列，其余写入回退同步；队列满等待回收，关闭和撤销均先等已提交块完成，写入或关闭失败不发布文件。`drain_us` 是关闭前排空耗时，`fwrite_us` 可与网络读取重叠，不可直接相加。`socket_ms` 是 `body_read_ms` 中 recv 的子集，两者差值还包含 TLS 处理及调度。宿主 `make -C tests check` 验证同步路径；SDK 编译、打包和串口三份写入成功，`SFW_DONE crc=3ac07151`，已观察 `async SD: 8 x 64 KiB`。

实验 2 已实测：主图 1,920,963 B / 5.15 s = 0.373 MB/s，HTTP 200、TLS peer close_notify、用户确认发送完成，正式照片与元数据均在。读取 3530 ms（其中 socket 3290 ms），feed 1610 ms；主图 30 次 fwrite 合计 3891.6 ms，排空 470 ms，关闭改名 461 ms；元数据关闭改名 260 ms。写盘与读取重叠。`rxdrop=0 txfail=0`，堆峰值 16,305,304 B。未做哈希校验。

### 5.10 实验 3：SD ready 快速返回已上板验证

实验 3（CRC `cd9edb55`）经 FEL `--pkg-only` 写入三处成功，冷启动确认 `async SD: 8 x 64 KiB`、`tx=direct servers=2`。同图实测 `/Upload -> HTTP/1.1 200 read=1918607 elapsed_ms=4990 write_rc=0`，TLS peer close_notify，用户确认已发送；正式文件 `IMG_4253.JPG` 1875 KB 和 `._IMG_4253.JPG` 1 KB 均在，`ok=2`、`fail=0`、`txfail=0`、`rxdrop=0`。主图字节数 1,920,963 / 4.99 s ≈ 0.385 MB/s（实验 2 为 0.373 MB/s）。

主图 `fwrite_us=1885101`（30 次），`drain_us=87434`，`close_rename_us=130134`；元数据 `drain_us=17`、`close_rename_us=110036`。读取 `body_read_ms=4570`，其中 `socket_ms=4320`、`max_read_ms=1470`，`feed_ms=410`。与实验 2 相比写盘服务时间显著降低，但网络读取等待上升并成为主耗时；单样本不能严格归因为代码收益。堆峰值 16,348,568 B，未做原图哈希校验。


### 5.11 实验 4–69：吞吐排查与拒绝 RX ADDBA 对照（2026-12-19）

所有版本继续使用同一张 `IMG_4253.JPG`（1,920,963 B）和同一台 iPhone；每次均以 `/Upload -> HTTP/1.1 200`、`write_rc=0`、TLS peer close_notify、手机端发送完成和 SD 卡正式文件为准。下列为单次样本，未控制手机侧时隙占比。

| 实验 / CRC | 主要变化 | `/Upload` 耗时 | 有效吞吐 | 备注 |
|---|---|---:|---:|---|
| 10 / `f45aa0a9` | 恢复 CCA；移除 FAT `MS_NODIRATIME \| MS_SYNCHRONOUS`，`fclose`/rename 显式 `fsync_dev` | 3.52 s | 0.546 MB/s | FAT 同步元数据瓶颈解除 |
| 13 / `4ff673f4` | 128 KiB×8 异步 SD；事件唤醒与队列优化 | 2.06 s | 0.933 MB/s | 15/16 时隙，`open_pct=93%` |
| 67 / `11e41d67` | 接受 ADDBA + TCP 大窗口 / ACK 合并 | 5.78 s | 0.332 MB/s | 9/16 时隙，`open_pct=56%` |
| 68 / `bad6d235` | `[perf]` 500 ms 采样、TCP/USB/重排诊断 | 4.82 s | 0.398 MB/s | 接受 ADDBA；`slots=5–15`、`open_pct=88%`；`rxreorder timeouts=10`、`oos=502`、`usb max_len=14684` |
| 69 / `e44e2d4b` | `--no-rxba` 拒绝 RX ADDBA（`status=37`），修复 reorder 超时 flush 残留 `slot->present` | **1.72 s** | **1.117 MB/s** | `slots=5–9`、`open_pct=49%`、`body_read_ms=1630` |
| 70 / `e44e2d4b` + `--ack-now` | 立即 TCP ACK、4 USB RX worker、`rx_retry/seq_dup` 诊断；日志 `out/perf/upload70.log` | **1.55 s** | **1.24 MB/s** | `slots=9`、`open_pct=66%`、`open_MBps=2.09`、`tx=1339`、`oos=620`、`dup=59` |
| 71 / `0273ff96` | `--rx-workers 8`（并发 bulk-IN worker 4→8）；日志 `out/perf/upload71.log` | 1.66 s | 1.16 MB/s | `slots=9`、`open_pct=64%`、`open_MBps=1.93`、`tx=1362`、`oos=350`、`dup=16`；8 worker 无收益 |
| 72 / `ff5ed5a7` | 去掉 `--ack-now` 回到 delayed ACK + CRC/ICV/seqgap/TSF 反向序诊断；日志 `out/perf/upload72.log` | 2.13 s | 0.90 MB/s | `slots=9`、`open_pct=60%`、`open_MBps=1.67`、`tx=1088`、`tcpdiag oos=721 dup=54 ack_delay=323`、`seq_ooo=1108`、`crc=icv=0`、`tsfback=7` |
| 73 / `c0da36df` | `--ack-now --rx-workers 1`（单 USB RX worker 修正顺序）；日志 `out/perf/upload73.log` | **1.52 s** | **1.26 MB/s** | `slots=9`、`open_pct=61%`、`open_MBps=2.24`、`tx=1356`、`tcpdiag oos=360 dup=31`、`tsfback=0`；当前最佳 |
| 74 | 接受 ADDBA/A-MPDU + 主机 50 ms 重排 | 3.74 s | 0.51 MB/s | `slots=9`、`open_MBps=0.98`、`oos=464`；重排超时拖慢 |
| 75 | 增加 CRC/ICV/RXDMA 诊断与 RX 聚合参数；`out/perf/upload75.log` | 2.83 s | 0.68 MB/s | `slots=9–15`、`open_MBps=1.10`、`oos=385`；确认 `RXPKT_OVF=0` |
| 76 | 绕过主机重排、保留 A-MSDU | 2.18 s | 0.88 MB/s | `slots=9`、`open_MBps=1.64`、`oos=270`；明显改善 |
| 77 | 固定 4 ms ACK pacing | 4.85 s | 0.40 MB/s | `slots=5`、`open_MBps=1.22`；ACK 时钟被拖慢，默认关闭 |
| 79 / 81 | TX worker 线程 / busy-spin 对照 | 98.2 s / 崩溃 | — | 单核饿死与 `rt_sem_take` 断言；FEL 恢复，改用主线程批量 TX |
| 80 | 主线程批量 TX 早期验证；`out/perf/upload80.log` | 4.14 s | 0.46 MB/s | `slots=5`、`open_MBps=1.44` |
| 82 / `61db4e73` | 接受 ADDBA + A-MSDU、立即 ACK、1 worker、绕过重排、主线程 3 帧批量 TX；`out/perf/upload82.log` | **1.30 s**（第二次 2.72 s） | **1.48 MB/s**（第二次 0.71） | 9/16 时隙、`open_pct=63%`、`open_MBps=2.52`、`amsdu=589`、`tx_batches=560`、`tx_us=131 ms`；当前最佳 |
| 83 / `d02d5b2f` | 修复非 Upload 响应后等 FIN 导致手机“等待中”；`out/perf/upload83.log` | 1.75 s | 1.10 MB/s | 9/16、`open_pct=64%`、`open_MBps=1.84`、`amsdu=607`、`oos=487`；对端 `close_notify` |
| 84 / `80e43a1c` | 重新开启主机重排 | 3.82 s | 0.50 MB/s | 5/16、50 ms 重排超时再次拖慢 |
| 85 / `fe91ebeb` | A-MSDU + 延迟 ACK + 绕过重排；`out/perf/upload85.log` | 1.81 s | 1.06 MB/s | 5–15 slot、`open_pct=59%`、`open_MBps=1.97`、`tx=815`（少约 40%）、`ack_delay=564`、`ackgen_avg_us=3381` |
| 86 / `816c5c12` | `LWIP_TCPIP_CORE_LOCKING_INPUT=1` 直收 + 延迟 ACK；`out/perf/upload86.log` | 1.72 s | 1.12 MB/s | 9/16、`open_pct=55%`、`open_MBps=2.19`；`poll_us≈77 ms`、`bridge_us≈59 ms`，主机时间下降但未提速 |
| 87 / `892ed8f8` | 直收 + 立即 ACK；`out/perf/upload87.log` | 2.07 s | 0.93 MB/s | 前 500 ms 为 5 slot、后 9 slot；`open_pct=45%`、`open_MBps=2.19` |
| 88 / `f6957485` | D1s MIF TLV18 镜像 iPhone 当前序列，增加 `[diag] seqchg/tlv4/tlv18/tlv24`；`out/perf/upload88.log` | 3.22 s | 0.60 MB/s | 全程 5/16、`open_pct=36%`、`open_MBps=1.83`；镜像无收益，已回退 |
| 89 / `54c4fd0a` | `--force-master`（TLV5/24 声明 D1s 为 root `metric=65535`、`counter=对端+1`）；`out/perf/upload89.log` | 3.26 s | 0.59 MB/s | iPhone 接受 D1s 为 root（`root=02:00:00:00:00:01 depth=1 metric=65535`）但上传中仍只广播 9/16；`open_pct=58%`、`open_MBps=1.11` |
| 90 / `1379d887` | 回退直收与 force-master；当前板卡配置 `--diag --ack-now --no-rxreorder --rx-workers 1`、`master=follow`，lwIP 默认 mailbox 输入 | 待测 | — | 抓包 `out/perf/upload90.log`；与实验 82 同配置基线，用于确认当前源码构建 |


关键结论：

1. **拒绝 RX ADDBA 明显改善上传**：实验 68 接受 iPhone 的 ADDBA（TID0/TID1，window=64、amsdu=1），但 devourer 的 `RtlJaguar3Device` 只有硬件立即 ACK responder，没有实现 `AcceptBlockAck()`/硬件 RX Block Ack。A-MPDU 后缺少硬件 BA 响应/重排，链路出现 10 次重排缺口超时并引发大量 TCP 乱序（`oos=502`）、重复 ACK 与停顿。实验 69 回复 ADDBA status=37 后，iPhone 改走非聚合单帧路径，`rxreorder` 无重排事件，TCP `oos=16`、`dup=179`，耗时从 4.82 s 降到 1.72 s（即使本次 `open_pct` 仅 49%，也超过此前 93% 占空比的 2.06 s）。
2. **CPU/存储/USB 当前不是主瓶颈**：实验 69 中 `fwrite_us=279 ms`（15 次）、`close_rename_us=38 ms`，USB `rx_ok=363`、`timeouts=0`、`errs=0`、`foreign=0`、`max_len=13714`；`poll_us≈126 ms`、`bridge_us≈96 ms`、`tap_us≈132 ms`，合计约 0.35 s。`body_read_ms=1630` 中 `socket_ms=1320`，说明主要等待仍在网络供数/TCP 等待而非解密后处理（`feed_ms=80`）。
3. **当前 USB RX 实际并发仅 4**：`MelisTransport::rx_loop` 将 `workers` 截断为 4，`AIRDROP_RX_URBS=16` 未启用；4 个 worker 同步 `usb_bulk_msg` 每次平均约 4 KiB、最大约 14 KB。后续可在低占空比下验证 8 worker/预提交 URB 对供数的影响。
4. **低占空比下的主要剩余问题**：实验 69 `slots=5–9`、`open_pct=49%`、`total_MBps=1.35`、`open_MBps=2.75`。单帧路径下窗口内净值仍是下一步重点；可考虑实现/复用 Jaguar3 硬件 RX BA（再配合 A-MPDU/amsdu=0）或继续优化构非聚合路径的 USB 并发与 ACK 节奏。
5. **诊断开关**：`main.c` 已支持 `--no-rxba`（拒绝 RX ADDBA）与 `--no-amsdu`（接受但关闭 A-MSDU）；`env_get()` 恒 NULL，环境变量方式不可用，当前通过 `airdrop_run.cpp` 传参。`make -C tests check` 在实验 69 前通过（含 reorder 单测更新）。
6. **实验 70（立即 ACK，4 worker）**：`out/perf/upload70.log` 显示 `/Upload -> 200 elapsed_ms=1550`（1.24 MB/s），`open_ms=1035 (66%)`、`sched_pct=58%`、`slots=9`、`rxdata=1400`、`total_MBps=1.38`、`open_MBps=2.09`。`eth_frames=1401 eth_bytes=2118310 rx_retry=129 seq_dup=17`；`tcpwnd avg=1001398 min=140980`；`tcpdiag rx_segs=720 rx_bytes=1036800 dup=59 oos=620 drop=59 ack_flush=720`。USB `rx_ok=416 rx_bytes=2368150 max_len=13786`；存储 `fwrite_us=244924 (15 次) max=26733`、`close_rename_us=41712`；`body_read_ms=1420 socket_ms=1060 feed_ms=130`。`tx=1339 coal=65`，`poll_us=266257`、`bridge_us=236794`、`tap_us=192807`、`wakes=3674`。
7. **实验 71（8 worker）**：`out/perf/upload71.log` 显示 `/Upload -> 200 elapsed_ms=1660`（1.16 MB/s），`open_ms=1085 (64%)`、`rxdata=1359`、`total_MBps=1.26`、`open_MBps=1.93`。`rx_retry=132 seq_dup=23 tx=1362 coal=0`；`tcpdiag rx_segs=992 dup=16 oos=350 drop=16`；USB `rx_ok=483 rx_bytes=2306247`；`body_read_ms=1500 socket_ms=1170 feed_ms=150`；`fwrite_us=295749 max=54675`、`close_rename_us=32278`。worker 并发增加只增加 USB 完成次数（416→483），未提升 eth/空口吞吐，反而变慢。
8. **当前关键疑点**：两次日志中 TCP 乱序 `oos=350–620` 远高于实验 69 的 `oos=16`（实验 69 使用延迟 ACK、无 `--ack-now`）；且 `rx_retry=129–153`（约 9% 帧带 Retry 位），说明大量空口重传/丢帧或接收乱序。`--ack-now` 使设备回发约 1 个 TCP ACK/数据帧（`tx≈rxdata`），可能加剧半双工冲突/空口丢失；下一轮去掉 `--ack-now` 对照延迟 ACK，并增加 CRC/ICV 丢弃、802.11 seq gap、USB/TSF 反向乱序计数以区分空口丢帧与并发 worker 乱序。`bridge_us` 在实验 71 日志中出现无符号下溢（`b_us`/`bridge_avg` 异常大），是统计差值/打印问题，需加饱和保护，不代表真实耗时。
9. **实验 72（延迟 ACK）**：`out/perf/upload72.log` 显示 `/Upload -> 200 elapsed_ms=2130`（0.90 MB/s），比立即 ACK 的 1.24 MB/s 更慢。`open_ms=1301 (60%)`、`rxdata=1405`、`total_MBps=1.01`、`open_MBps=1.67`；`rx_retry=99 seq_dup=20 seq_gap=39 seq_ooo=1108 tx=1088 coal=2`；`tcpdiag rx_segs=629 dup=54 oos=721 drop=54 ack_delay=323 ack_flush=306`；USB `rx_ok=459 rx_bytes=2372463 crc=0 icv=0 tsfback=7`；`body_read_ms=2010 socket_ms=1650 feed_ms=130`、`fwrite_us=237052`、`close_rename_us=37868`。延迟 ACK 下 OOO 段仍触发 `tcp_send_empty_ack`，ACK 数量只从约 1400 降到 1088，且需等待第二段/超时，整体更慢；`seq_ooo=1108` 与 `tcpdiag oos=721` 同向，但 `tsfback=7` 很低，需要用 1 worker 对照判断是否并发 USB 解析顺序导致。
10. **实验 73（立即 ACK + 1 worker）**：`out/perf/upload73.log` 显示 `/Upload -> 200 elapsed_ms=1520`（**1.26 MB/s**，当前最佳）。`open_ms=948 (61%)`、`rxdata=1377`、`total_MBps=1.39`、`open_MBps=2.24`；`rx_retry=101 seq_dup=13 tx=1356 coal=26`；`tcpdiag rx_segs=985 dup=31 oos=360 drop=31 ack_flush=985`；USB `rx_ok=413 rx_bytes=2339311 max_len=13858 crc=0 icv=0 tsfback=0`；`body_read_ms=1420 socket_ms=1120 feed_ms=100`、`fwrite_us=278267`、`close_rename_us=39513`。`poll_us=138382`、`bridge_us=111081`、`tap_us=193608`，单帧 ACK TX 约 127 µs/帧。1 worker 消除了 USB 侧 TSF 逆序并降低 TCP 乱序，但不足以突破单帧空口上限。

11. **实验 74–76（接受 ADDBA + A-MSDU 与主机重排）**：A-MSDU 与硬件 A-MPDU 可工作（`maxrun` 达 20–33），但 50 ms 主机重排超时严重拖慢（实验 74 实测 3.74 s）；绕过主机重排并保留 A-MSDU 后 76 降到 2.18 s ≈ 0.88 MB/s。实验 75 增加真实 CRC/ICV/RXDMA 诊断，确认 `RXPKT_OVF=0`，主机观测到少量 CRC 数据帧错误（`crc_data≈22–94`），`icv=0`。
12. **实验 77 固定 ACK pacing 不可取**：`--ack-interval-us` 4 ms 把 ACK 时钟拖慢，尽管时隙采样为 5/16、`open_MBps=1.22`，整段仅 0.40 MB/s；保持 `ack_pace_us=0`。
13. **实验 79/81 单核线程方案失败**：TX worker 线程 + USB bulk-OUT busy-spin/跨线程 IPC 在单核 D1s 上会饿死 RX/TLS/写盘或触发 `rt_sem_take` 断言崩溃；通过 FEL 恢复后改为**仅主线程内收集最多 3 帧批量 TX**（`rtl8822cu_dev_tx_frames`），不再使用 TX worker 线程和 busy-spin。
14. **实验 82/83 当前最佳组合**：接受 RX ADDBA + A-MSDU、立即 ACK、1 USB RX worker、绕过主机 RX 重排、主线程 3 帧批量 TX。实验 82 同图首次 `/Upload` **1.30 s ≈ 1.48 MB/s**（9/16、`open_pct=63%`、`open_MBps=2.52`、`amsdu=589`、`tx_batches=560`、`tx_us=131 ms`），第二次因 5/16 时隙为 2.72 s；实验 83 修复 `opendrop_server.c` 非 Upload 响应等待 FIN 导致手机“等待中”，上传 1.75 s ≈ 1.10 MB/s 且响应与 `close_notify` 正常。
15. **实验 84/85 ACK 策略对照**：重新启用主机重排退化到 3.82 s（50 ms 超时，已回退）；延迟 ACK 把 TX 帧数从约 1360 降至 815（约 0.57 ACK/TCP 段），但上传 1.81 s ≈ 1.06 MB/s，`ack_delay=564`、`ackgen_avg_us=3381`，没有超过立即 ACK；ACK 数量已不是唯一瓶颈。
16. **实验 86/87 lwIP 直收对照**：开启 `LWIP_TCPIP_CORE_LOCKING_INPUT=1` 让 RX 在 worker 线程持 core lock 直接进 lwIP，主机统计 `poll_us≈77 ms`、`bridge_us≈59 ms` 明显下降；但 86（延迟 ACK）1.72 s ≈ 1.12 MB/s（9/16、`open_MBps=2.19`），87（立即 ACK）2.07 s ≈ 0.93 MB/s（前 500 ms 为 5 slot），均未超过实验 82，已回退该核心配置。
17. **实验 88/89 占空比根因确认**：实验 88 让 D1s MIF TLV18 镜像 iPhone 当前 16 槽序列并记录 `[diag] seqchg`，仅 3.22 s ≈ 0.60 MB/s（全程 5/16）；原始日志显示上传中 iPhone TLV4/TLV24 的 `flags=0x1800`、`presence=4`、`period=16`、`metric=518`、`depth=0` 稳定，只有 TLV18 槽序列在 `15/9/5/3` 间切换。实验 89 主动声明 D1s 为 root（`metric=65535`、`counter=对端+1`），iPhone 接受并回显 `root=02:00:00:00:00:01 depth=1 metric=65535`，但上传期间仍广播 9/16 槽且 `open_MBps` 降到 1.11，总速 0.59 MB/s。结论：**AWDL 时隙档位（15/9/5/3）由 iPhone 侧调度策略决定，即使 D1s 成为选举 root 也无法强制手机保持高占空比；D1s 只能跟随并在窗口内提高每时隙效率**。iPhone 未连接 AP、非低电量、接电源时也会这样。
18. **当前最佳与下一瓶颈**：当前最佳仍为实验 82（1.30 s ≈ 1.48 MB/s，9/16 时隙、`open_MBps=2.52`）。按 9/16 时隙要达 10 MB/s，窗口内需约 17.8 MB/s；目前窗口内仅 1.8–2.5 MB/s，主机 CPU 统计（`poll_us+bridge_us+tap_us`）在 1.3 s 中约 0.3–0.4 s，不是唯一限制，剩余瓶颈是空口内每 MPDU 有效载荷/重传/ACK 周转与 iPhone 发送节奏。下一步应优先做 USB RX/OUT 隔离与空口时间线统计、检查 TX ACK 批量/硬件聚合、尝试减少窗口边界与重传（`rx_retry` 约 2–10%），再考虑硬件 RX BA/更高 MPDU 聚合。
30. **实验 96（TX 末尾保护 8 ms + 关闭 RCR CRC 接收 + 10 ms 重排，5/16）**：镜像 CRC `5f9fa075`，`out/perf/upload96.log`；本次 5/16 时隙，`/Upload -> HTTP/1.1 200 read=1918627 elapsed_ms=3670`（1,920,963 B ≈ 0.52 MB/s）、`open_ms=1333 (36%)`、`open_MBps=1.64`、`total_MBps=0.59`；`txrep reports=359 ok=351 drop=8 ok_br=339 drop_br=8 ok_sg=12 retries_max=7 rate=0x35/0x4 drop_rate=0x2f:8 lat_avg_us=19512`。`usb rx_ok=1062 rx_bytes=2498188 max_len=15164 timeouts=0 errs=0 crc=0 icv=0 crc_data=0`：RCR `keep_corrupted=false` 生效，主机不再见到 CRC 错帧；但 `rxreorder recv=987 delivered=984 dup=3 timeouts=17 late=0 maxdepth=33` 仍有 17 个永久缺口（迟到帧为 0），`rx_retry=119`、`tcpdiag rx_segs=891 rx_bytes=1278738 dup=75 oos=449 drop=75`、`rxphy data_ppdu_mpdu=141,128,53,23,12,5,4,9`（375 个数据 PPDU、平均约 2.2 MPDU/PPDU）、`rssi avg_raw=74 (-36 dBm)`、`snr avg_raw=65`；`brx eth=1420 bytes=2136515 amsdu=564 subs=1128 retry=119`、`rxagg frames=13992 paggr=995 ppdus=13233 maxrun=13 amsdu=625`。无 500 ms RTO 空段，但归一化窗内效率低于实验 95/82，关闭 RCR CRC 接收并未消除永久缺口，判定无收益并回退三处 exp96 改动。实验 97 改为尝试 TX ADDBA/A-MPDU 聚合回程 TCP ACK：保留 exp95 基线（严格窗口、立即 ACK、绕过主机重排、1 worker、3 帧批量 TX），新增 `--tx-ampdu` 让 Jaguar3 用 `SetAmpduMode` 将桥接数据帧封装为 QoS/TID0 A-MPDU，减少 TCP ACK 一帧一 ACK 的空口竞争。
29. **CPU↔RTL8822CU MAC direct loopback 隔离验证（实验 96 前，2026-12-20）**：为确认 D1s CPU/USB 到 RTL8822 MAC 的数据通路是否限制 10 MB/s，在 `main.c` 新增诊断模式 `--loopback-bench N`（通过 `rtl8822cu_dev_set_mac_loopback` 打开 Jaguar3 `CR=0x0B0106FF`、`RCR=0x030C` 直接回环，不经空口；仅该模式设置 `rx_keep_corrupted=true` 接受回环帧自带 CRC/ICV 标记）。镜像 CRC `a23e2164`，原始日志 `out/perf/loopback.log`，ch6/20 MHz/6M，每个组合 2 s，结果：
   - `2304B batch16`：TX `6992` 帧/`16,109,568 B` = **8.053 MB/s**，`failed_calls=0 tx_sub=2622 tx_fail=0 inflight=0`；RX 匹配 `6992` 帧/同字节数（约 8.06 MB/s，`other=16 last_len=2304 dropped=0`），`usb_ok=1743 usb_bytes=16,550,084 usb_timeouts=0 usb_errs=0 usb_max_len=11836 crc_data=0`；`drain_ms=308`。
   - `2304B batch3`：TX **7.911 MB/s**（`6870` 帧），RX 匹配 6870 帧、无丢弃/错误，`usb_timeouts=0 usb_errs=0 crc_data=0`。
   - `2304B batch1`：TX **6.121 MB/s**（`5314` 帧），RX 匹配 5314 帧。
   - `1500B batch3`：TX **7.187 MB/s**（`9585` 帧），RX 匹配 9585 帧。
   - `256B batch3`：TX **2.445 MB/s**（`19104` 帧），RX 匹配 19104 帧。
   - 总计 `elapsed_ms=11674`，五个组合均无 `tx_fail`/`usb_timeouts`/`usb_errs`，RX 字节与 TX 字节完全一致；按同 2 s 发送窗口换算 RX 与 TX 同速，双向合计约 **16.1 MB/s**。说明 D1s CPU+USB+MAC 直接环回不是当前实机约 2 MB/s 窗内速率的瓶颈，但单方向 payload 仅约 8.05 MB/s，低于 10 MB/s 目标且已含当前 TX 构包/拷贝与 RX 解析/入队路径开销；10 MB/s 接收需考虑仅 ACK 的小流量 TX 与 RX-only 基准差异，并继续优化主机路径或明确 USB2/单核上限。
27. **实验 95（严格开窗 + ACK 重放 + TX 报告来源分类，9/16）**：`out/perf/upload95.log`，9/16 时隙，`/Upload -> 200 elapsed_ms=1790`（1,920,963 B ≈ 1.07 MB/s）、`open_ms=1081 (60%)`、`open_MBps=1.92`；三段 500 ms 分别 232/442/354 eth 帧，无 500 ms 空窗。`txrep reports=369 ok=361 drop=8 ok_br=353 drop_br=8 ok_sg=8 drop_sg=0 retries_max=7 rate=0x35/0x4 ok35=352 drop35=0 drop_rate=0x2f:8`：采样丢弃全部来自桥接 ACK 批（起点 MCS9，重试回退到 0x2f=VHT1SS MCS3 仍失败）；`usb crc=177 icv=0 crc_data=48 crc_self=15 crc_long=37`（本次明确有发往本机的 CRC 错帧）；`rx_retry=76 seq_dup=5 seq_gap=6`、`tcpdiag rx_segs=868 rx_bytes=1247600 dup=2 oos=475 drop=2`；`rxphy data_ppdu_mpdu=196,151,43,17,11,3,4,3`（428 PPDU 平均 1.92 MPDU/PPDU），`rssi avg_raw=72 (-38 dBm)`、`snr avg_raw=56`；`[awdl] wait_avg_us=1664 small_avg_us=1239 ackgen_avg_us=4312 ackgen_max_us=3721315`；`eth=1517 bytes=2230216` 全部转发、`fwrite_us=243 ms`、`close_rename=40 ms`。无 RTO 空窗较实验 94 改善，但边界仍约有 2% 桥接 ACK 重试耗尽；下轮实验 96 将 TX 窗口末尾保护增至 8 ms，并关闭 RCR 接收 CRC 错帧 + 10 ms 主机重排验证永久缺口来源。
28. **实验 94（回退重排/ACK 合并、VHT MCS 上限 MCS7，9/16）**：`out/perf/upload94.log`，9/16 时隙，`/Upload -> 200 elapsed_ms=2170`（1,920,963 B ≈ 0.89 MB/s）、`open_ms=1290 (59%)`、`open_MBps=1.62`。MCS 限制生效：`[airdropd] AWDL ... rate=0x3d/0x3a bw=2`（MCS7/MCS4），`rxphy` 429 个数据 PPDU 平均约 2.1 MPDU/PPDU，`rssi avg_raw=72 (-38 dBm)`、`snr avg_raw=66`；但 `rx_retry=152`（约18%）、`tcpdiag rx_segs=873 rx_bytes=1256550 dup=13 oos=464 drop=13`、`rx_retry=152`、`usb crc=294 crc_data=13`；`tx=1353 tx_coal=0 tx_us=132682`、`txrep reports=328 ok=324 drop=4 retries_max=7 rate=0x35/0x4 ok35=306 drop35=0`、`[awdl] sent=1536 wait_avg_us=1153 small_avg_us=663 ackgen_avg_us=2377`。逐段采样 s1 的 500 ms 仅 43 个 eth 帧（65 KB，其余段 400–477 KB/500ms），说明一次 ACK 丢失/窗口边界导致约 500 ms RTO 停顿；MCS 上限未改善 `open_MBps`，恢复原 map。下轮在每个新的 `sched_open` 边沿且队列为空时重放最近一次纯 TCP ACK，并补充 TX report 丢弃来源分类与 drop 速率。
26. **实验 93（5 ms 重排迟到帧转发 + 同流前进 ACK 合并，9/16）**：`out/perf/upload93.log`，本次 9/16 时隙，`/Upload -> 200 elapsed_ms=1800`（1,920,963 B ≈ 1.07 MB/s），`open_ms=1144 (63%)`、`open_MBps=1.82`（实验 82 同占空比 2.52），退化。`tx=680 tx_coal=663 tx_us=80767`（ACK 合并把 TX 帧数减半）、`txrep reports=212 ok=208 drop=4 retries_max=7`；`rxphy data_ppdu_mpdu=86,80,22,32,13,8,8,14`（263 PPDU，平均 2.74 MPDU/PPDU，较 92 的 2.0 提高但总帧数下降）；`rxreorder recv=863 delivered=859 dup=4 timeouts=12 late=0 maxdepth=20`；`rx_retry=65`、`usb crc=225 crc_data=11`；`tcpdiag rx_segs=805 rx_bytes=1156060 dup=2 oos=532 drop=2`；`[awdl] wait_avg_us=3724 small_avg_us=3490`。`late=0` 说明 12 个重排缺口不是超时后到达的迟到重试，而是主机根本未收到的空口帧，数量级与 `crc_data=11` 一致；同时合并 ACK 虽减少发射和 TX 丢弃，但小 cwnd 下降低了 ACK 时钟，因此实验 94 回退重排与合并、保留严格开窗 TX，并通过 MIF 将 VHT MCS map 上限设为 MCS7，测试降低 80 MHz 2SS 高阶 256-QAM 的 CRC/永久丢帧后是否能放开 TCP cwnd。
24. **实验 92（严格开窗发送桥接 TCP ACK，5/16）**：`out/perf/upload92.log`，`/Upload -> 200 elapsed_ms=3170`（1,920,963 B ≈ 0.61 MB/s）。全程 5/16，`open_ms=1124 (35%)`、`rxdata=857 rxbytes=2154844 total_MBps=0.67 open_MBps=1.91`，较实验 90 的 `open_MBps=1.81` 略升；`txrep reports=333 ok=321 drop=12 retries_max=7 rate=0x35/0x4 ok35=316 drop35=0 lat_avg_us=24381`，仍约 3.6% TX ACK 重试 7 次后丢弃；`rxphy data_ppdu_mpdu=201,121,50,32,7,9,3,3`（426 PPDU，平均 2.0 MPDU），`rssi avg_raw=76 (-34 dBm)`、`snr avgn=57`；`usb rx_ok=1073 rx_bytes=2588465 max_len=15404 crc=445 crc_data=26`；`tcpdiag rx_segs=1135 rx_bytes=1634140 dup=54 oos=200 drop=54`（OOS 较实验 90 的 490 明显下降）；`[awdl] wait_avg_us=3724 small_max_us=401618 ackgen_avg_us=2121 ack2rx_avg_us=8431`。逐 500 ms 无整段空窗，说明严格开窗消除了大部分窗口边界丢弃与 RTO 停顿，但 60 个空口重传帧仍造成 TCP OOO，且 ACK 发射量与丢帧率仍偏高。
22. **实验 91（短重排/RX 聚合超时/TX report 诊断，5/16）**：镜像 CRC `be61f996`，`out/perf/upload91.log`。`/Upload -> HTTP/1.1 200 read=1918605 elapsed_ms=4190`（主文件 1,920,963 B ≈ 0.46 MB/s）；全程 5/16，`open_ms=1476 (35%)`、`rxdata=857 rxbytes=2221746 total_MBps=0.53 open_MBps=1.50`，HTTP 200、对端 `close_notify` 与 SD 正式文件正常。核心新诊断：`txrep reports=350 ok=332 drop=18 retries_max=7`（采样 4，约 5% TX ACK 重试 7 次仍丢弃），`rate=0x35`（数据 VHT1SS MCS9），`lat_avg_us=18502`、`lhist=0,65,158,120,7`；`rxphy data_ppdu_mpdu=190,122,53,23,11,9,5,3`（416 PPDU 平均 2.05 MPDU），`rssi avg_raw=76 (-34 dBm) range 76..78`、`snr avg_raw=55 range 42..68`；`usb rx_ok=2289 rx_bytes=2680959 max_len=15356 crc=758 crc_data=34`；`rxreorder recv=977 delivered=953 dup=24 timeouts=23 maxdepth=32`；`tcpdiag rx_segs=1022 rx_bytes=1471420 dup=50 oos=314 drop=50`；`[awdl] wait_avg_us=2636 small_max_us=286470 ackgen_avg_us=5476 ack2rx_avg_us=12514`。逐段采样 s2 出现整段 500 ms `rx=0 eth=0`：窗口边界发包导致 ACK 丢弃并触发 TCP 重传停顿。3 ms 重排 + RX 聚合超时 4 相比实验 90 退化（`open_MBps 1.81→1.50`），已回退接收参数；下一轮仅保留 `--no-rxreorder --rx-workers 1 --ack-now` 并严格只在 `sched_open` 内发桥接 TCP ACK，验证是否消除 TX ACK 丢失与 RTO 停顿。

19. **实验 90（当前板卡同配置复测，低占空比 5/16）**：`out/perf/upload90.log` 显示本次上传全程 iPhone TLV18 固定 5 槽（`[diag] seqchg` 为 `149,149,149,0,0,0,0,0,6,149,149,0,0,0,0,0`，`slots_min=slots_max=5`），`/Upload -> HTTP/1.1 200 read=1918605 elapsed_ms=3290`（主文件 1,920,963 B ≈ **0.58 MB/s**）。`open_ms=1215 (open_pct=36%)`、`sched_pct=32%`、`ext_ms=158`、`rxdata=858 rxbytes=2206151`、`total_MBps=0.67`、`open_MBps=1.81`；`eth_frames=1435 eth_bytes=2152651 rx_retry=157 seq_dup=3 seq_gap=198 seq_ooo=2 tx=1437 tx_drop=0 tx_coal=0 tx_pending=2 tx_batches=606 tx_us=141758 txq_wait_max_us=20`；`poll_us=127496 bridge_us=104393 tap_us=150581 wakes=36419`；`tcpwnd avg=1016723 min=865648 max=1022000`；`tcpdiag rx_segs=856 rx_bytes=1231979 dup=86 oos=490 drop=86 ack_delay=0 ack_flush=856`；`hw ovf=0`；`usb rx_ok=700 rx_bytes=2541069 max_len=15316 timeouts=0 errs=0 crc=498 icv=0 crc_data=70 crc_self=17 crc_long=26 tsfback=0 foreign=0`；`storage bytes=1920963 calls=15 fwrite_us=264675 max_us=30340 close_rename_us=36499 fat_writes=48 fat_sectors=3779 commit=1 rc=0`；`body_read_ms=3190 socket_ms=2850 feed_ms=90`；`rxagg frames=16192 paggr=966 ppdus=14034 maxrun=17 amsdu=656`；`[awdl] sent=1444 wait_avg_us=684 ackgen_cnt=1439 ackgen_avg_us=2927 ack2rx_cnt=297 ack2rx_avg_us=10350`。HTTP 200、`upload TLS shutdown: peer close_notify rc=-30848` 与正式文件（主文件 + 1208 B 元数据）落盘正常。该结果与实验 82（9/16，1.30 s ≈ 1.48 MB/s）对比，说明同一配置在 5/16 时整段速度按占空比明显下降；配置本身无回归，也再次确认对端占空比决定整段上限，后续 A/B 应重点关注窗口内效率并在可用 9/15 时隙轮次复测。



## 6. 常用检查命令

```bash
# 串口抓取
python3 - <<'PY'
import os,termios,time,select
fd=os.open('/dev/ttyACM1',os.O_RDWR|os.O_NOCTTY)
a=termios.tcgetattr(fd); a[0]=a[1]=a[3]=0; a[2]=termios.CS8|termios.CREAD|termios.CLOCAL
a[4]=a[5]=termios.B115200; a[6][termios.VMIN]=0; a[6][termios.VTIME]=0
termios.tcsetattr(fd,termios.TCSANOW,a)
end=time.time()+3
while time.time()<end:
    r,_,_=select.select([fd],[],[],0.1)
    if r: print(os.read(fd,4096).decode(errors='replace'),end='')
PY

# 查看 USB
lsusb
ls -l /dev/ttyACM1 /dev/bus/usb/001/*

# 反查地址（异常/backtrace）
riscv64-unknown-elf-addr2line -f -e ekernel/melis30.elf 0x400xxxxx
```

## 7. 已验证 / 未决

- [x] 从 SD 卡启动 Melis 到 `app_entry`；D2 LED 已改为 active-low 独立线程心跳
- [x] USB 枚举 RTL8822CU Wi-Fi + BT 接口并读到 chip id 0x13
- [x] 串口在线升级（sfw）端到端写 SD 并软重启成功
- [x] FEL 在线写 SD 全量镜像成功
- [ ] SPI NOR（U8）无响应（读取全 0xFF），当前仅使用 SD 启动
- [x] devourer 8822C bring-up：`InitWrite done`、TX/RX、ACK responder、CCA gates、radio info 正常
- [x] lwIP IPv6 + `awdl0` netif + mDNS responder 启动
- [x] AirDrop TLS 证书加载，8770/8771 TLS listener 启动
- [x] BT 固件下载、HCI Reset/Read BD_ADDR（`BLE ready: bd_addr=...`）成功
- [x] iPhone → AWDL/AirDrop → SD 卡单张照片，手机显示「已发送」
- [ ] BLE 扫描模式独立验证


### 5.12 实验 98/99：大文件存储修复、TX 队列映射疑点与崩溃（2026-12-20）

实验 97 的 87.8 MB 上传在 11.4 MB 处 HTTP 400，根因是 `sdmmc_drv.c` 将 `UDISK` 最后分区硬限制为 20 MiB（`melis_part_init_bootcard`：`(20*1024*1024)/512` 扇区），导致 `/mnt/E` 可用空间只剩约 10.7 MiB。实验 98 将该上限改为 512 MiB（仅 `sdk/d1s-melis/ekernel/drivers/drv/source/sdmmc/sdmmc_drv.c` 一处内核改动），临时通过内核 shell `fmtudisk` 调用 `esFSYS_format("E:", "fat", 0)` 重格，之后已移除该临时命令并重烧干净镜像（`melis_pkg_nor.fex` CRC32 `9ad899f3`）。重格后 `df /mnt/E=511.6 MB`；注意重格清除了旧 `E:` 文件，桌面自动重建 `setting.bin/mixture.bin`，`airdrop` 目录需确认存在。

实验 98 用 87,820,487 B 文件实测：`/Upload -> HTTP/1.1 200 read=87817209 elapsed_ms=66340 write_rc=0`；`storage bytes=87820487 calls=671 fwrite_us=11685272 max_us=157266 close_rename_us=27474 fat_writes=808 fat_sectors=171619 commit=1 rc=0`，元数据 1208 B 成功，无 HTTP 400。全程 1.32 MB/s、`open_pct=61%`、`open_MBps=2.36`；前 32 s 500 ms 采样：5/16 阶段 0.77 MB/s（开窗 2.05）、9/16 阶段 1.41 MB/s（开窗 2.39）、15/16 阶段 2.26 MB/s（开窗 2.45），峰值 s18（15/16）空口 2.62 MB/s、以太网 2.56 MB/s（折算正文约 2.37 MB/s）。全程 `rx_retry=3388/38644=8.8%`、`crc_data=783`、`rxagg paggr=38701 maxrun=13 amsdu=24045`（平均 1.71 数据 MPDU/PPDU）、`tcpdiag oos=12577`、`tx=62542 tx_batches=25553`、`txrep drop=255/12446 (2.0%)`；主机 `poll_us=5.35 s bridge_us=3.86 s tap_us=6.64 s`（共 66.34 s）。

代码审查发现现有配置 `rtl8822cu_devourer.cpp` 里 `dcfg.tx.ep=0x05` 与 `dcfg.debug.tx_qsel=0x12` 将所有 TX 强制到 MGNT/HIGH 队列；3 个 bulk-OUT（0x05/0x06/0x08）实际可用，正常应数据 BE/TID0 → LOW → 0x08，管理 → HIGH → 0x05。该覆盖使 `SetAmpduMode` 无法在数据队列形成真正 A-MPDU（实验 97/98 的 `--tx-ampdu` 实际只改了自己的描述符/寄存器，未落到数据队列），也是当前 ACK 发射与 `open_MBps` 未提升的疑点。实验 99（CRC `258f2be9`）移除这两处覆盖并按 3 endpoint 路由，同时加入 `--no-amsdu`（按 nekodrop：接受 RX BA 时关 A-MSDU，避免大 MPDU/乱序和重传）。首次串口 OTA 后约 1 s 空闲线程 `tidle` 触发 `usbc_write_packet` load page fault / `rt_mutex_take` ISR 断言，冷上电后恢复稳定；该崩溃位于 USB0 gadget 路径，倾向偶发。恢复后三次 87,820,487 B 文件上传（`out/perf/upload99.log` 两次、`out/perf/upload99c.log` 一次）均 `/Upload -> HTTP/1.1 200`、`storage bytes=87820487 commit=1 rc=0`、元数据 1208 B 与对端 `close_notify` 正常，但耗时分别 71.40/76.45/74.03 s（全程 1.35/1.28/1.31 MB/s，`open_pct=59/66/62%`、`open_MBps=2.26/1.93/2.08`），均低于实验 98 的同口径 2.36；`rx_retry=4825/62503=7.7%`、`crc_data=1783`、`tcpdiag oos=10832`（upload1）、`rxagg` 确认 `amsdu=0`、平均数据 MPDU/PPDU 约 5.1（实验 98 为 1.71）。TX 队列路由生效（`[wifi] TX bulk-OUT eps=3: 0x05 0x06 0x08`），TX report 丢弃降至约 1.4%。结论：`--no-amsdu` 虽提高单 PPDU 的 MPDU 数，但多出约 40% 的空口 MPDU 开销且未改善 OOO/TCP 供数，回退 A-MSDU，保留 TX 队列路由。

实验 100（CRC `913f46a0`）恢复 A-MSDU、恢复 VHT80 2SS MCS0–9 map，并启用 lwIP `LWIP_TCP_SACK_OUT=1`（仅新增该 lwIP 配置项，无其他内核逻辑修改）：对端 SYN 携带 SACK_PERM 时 SYN-ACK 回显并在乱序时发送 SACK blocks。`awdl_bridge.c` 增加 TCP SACK option 解析与 `sack_perm/sack_acks/sack_blocks` 计数，用于确认协商与 SACK 输出确实发生；构建并串口 OTA 成功，未再出现启动崩溃，正在等待大文件上传对比 `tcpdiag oos`、重传与实际吞吐。


### 5.13 实验 100：SACK 验证与 RTL8852CU 原始空口对发（2026-12-20）

实验 100（CRC `913f46a0`）恢复 A-MSDU 与 VHT80 2SS MCS0–9 map，启用 lwIP `LWIP_TCP_SACK_OUT=1`（仅 lwIP 配置项），并在 `awdl_bridge.c` 解析 SYN-ACK 的 SACK_PERM 与纯 ACK 的 SACK option 计数。87,820,487 B 大文件从 iPhone 上传完成：`/Upload -> HTTP/1.1 200 read=87817173 elapsed_ms=70870 write_rc=0`，`storage bytes=87820487 commit=1 rc=0`，`peer close_notify` 正常；全程 70.88 s、1.34 MB/s、`open_pct=64%`、`open_MBps=2.07`。`[awdl] tcp ... sack_perm=1 ack_wnd_cnt=61651 ... sack_acks=10316 sack_blocks=11700` 证明 SACK 已协商并实际回传；`tcpdiag rx_segs=52805 dup=295 oos=8378`，相比实验 98 的 `oos=12577/dup=1284` 明显下降，但总吞吐与 `open_MBps`（实验 98 为 2.36）没有提升；`rx_retry=4315/61484=7.0%`、`crc_data=2158`、`rxphy data_ppdu_mpdu=4079,2375,2498,2232,999,243,152,79`、`tx=61553`、`txrep drop=39/5132 (0.8%)`。结论：SACK 减少了乱序重复但不改变 iPhone 空口供数节奏，问题不在 lwIP SACK。

同时发现 PC 端 `/mnt/workspace/rtl-wireless-disk` 的 `airdropd` 正在占用 RTL8852CU 并以相同 AWDL MAC `02:00:00:00:00:01` 在 ch149/80MHz 发送 MIF（会与板端同 MAC/同信道冲突，可能影响 iPhone 发现与界面“等待中”）；已停止该进程并用 `out/perf/upload101.log` 重新抓包复测。用户建议改用内核驱动；检查当前 Linux 6.8.0-149 仅提供 `rtw89_8852c.ko`（PCIe 8852CE，`modules.alias` 无 USB `0bda:c85a`）与 `rtw88_8822cu.ko`，没有 `rtw89_8852cu`/`rtw89_usb` 模块，且 `/usr/src` 无对应 USB 驱动源码，故无法把 8852CU 交给内核驱动。

作为替代，使用 PC RTL8852CU 用户态驱动（不依赖 AirDrop 发现，也不修改仓库）编写临时原始对发工具 `out/perf/rawblast_8852cu.cpp`：打开 RTL8852CU 于 ch149/80MHz，设置 station identity/关闭 BT coex，向板端 AWDL MAC `02:00:00:00:00:01` 连续发送固定长度单播 802.11 data 帧（非 QoS 单 MPDU，板端硬件 ACK；板端 `rxdata`/`rxbytes` 计数不受 TCP/存储影响）。各轮结果（板端增量按 5 s 报表统计，主机日志见 `out/perf/raw8852_tx_*.log`）：

| 帧长 | 主机发送 | 板端接收 | 交付率 | 说明 |
|---:|---:|---:|---:|---|
| 1400 B | 4.32 MB/s | 4.05 MB/s | 93.8% | 9285→8708 帧，3 s |
| 2304 B | 6.75 MB/s | 6.39 MB/s | 94.8% | 29340→27804 帧，10 s |
| 3500 B | 9.84 MB/s | 9.24 MB/s | 93.8% | 22516→21130 帧，8 s；满 5 s 段 13434 帧=9.40 MB/s |
| 6000 B | 15.56 MB/s | 12.07 MB/s | 77.6% | 15564→12077 帧，6 s；长帧错误/丢弃升高但板端绝对值达 12 MB/s |

板端 `poll_us` 在 5 s 段仅约 14–21 ms（3500 B 段 ~0.2 s/5 s 含轮询打印；poll 4%），`bridge` ~1–2 µs/帧；主机日志显示 8852CU 单 MPDU 发送节奏上限约 2.6–2.9k 帧/s（PCI/USB 在途常达 230–256），但 RTL8822CU 接收空口与主机入队本身可达到 **9–12 MB/s**（满窗），远高于 iPhone 上传时的 `open_MBps≈2.07`。因此后续重点应放在 iPhone/AWDL 发送端节奏（TCP cwnd/ACK/BA、AWDL 占空比、iPhone 侧 MPDU/PPDU 形成）与板端 ACK 时序，而不是 RTL8822CU PHY 空口上限。


### 5.14 实验 101/102：停止 PC 同 MAC 干扰后的复测（2026-12-20）

停止 `/mnt/workspace/rtl-wireless-disk/build/airdropd`（原与板端共用 AWDL MAC `02:00:00:00:00:01`、ch149/80 MHz 发 MIF）并重启抓包 `out/perf/upload101.log` 后，iPhone 再次上传同一 87,820,487 B 文件成功：`/Upload -> HTTP/1.1 200 read=87817184 elapsed_ms=69100 write_rc=0`，`storage bytes=87820487 commit=1 rc=0`，`close_notify rc=-30848`。总耗时 69.10 s、1.37 MB/s、`open_ms=45689/open_pct=66%`、`open_MBps=2.08`；`rx_retry=4170`、`crc=9610 crc_data=2059 crc_self=1261`、`tcpdiag rx_segs=52779 dup=293 oos=8361 drop=293`、`rxphy data_ppdu_mpdu=4303,2558,2497,2161,972,224,151,78`（平均约 2.58 数据 MPDU/PPDU）、`tx=61491`、`txrep drop=42/5072=0.8%`、`sack_acks` 增量约 10217。与实验 100 几乎一致，说明 PC 同 AWDL MAC 冲突并非吞吐主因（但可能解释 iPhone 界面“等待中”/发现异常）。上传期间另观察到一个仅 2 slot/149 的 AWDL peer `52:38:ef:04:94:ca` 与 iPhone（`36:3e:06:5e:1f:48`，9/5/15 slots）交替广播；记录备查。板端 CPU 仍在低占用：`poll_us=5.99 s`、`bridge_us=3.93 s`、`tap_us=6.46 s`（69 s）。

下一步：结合实验 101 原始对发结果（RTL8822CU 空口可收 9–12 MB/s），排查 iPhone 侧发送节奏/丢包重排的硬件原因，特别是用 PC RTL8852CU 的 monitor 抓包确认板端对 A-MPDU 是否实际回 BlockAck（控制帧 0x94）以及 TCP ACK 发射是否与 RX 冲突。


### 5.15 实验 103：PC monitor 下复测与 1SS MCS 实验（2026-12-20）

主机 `/dev/ttyACM0` 在 15:49 随 USB1 总线重置消失前，已完成一次 iPhone 上传抓包（`out/perf/upload103.log`）及 PC RTL8852CU monitor 记录（`/tmp/opencode/monitor102.log`）。本次 iPhone AWDL MAC 为 `a6:58:f3:e2:df:72`，上传 87,820,487 B：`/Upload -> HTTP/1.1 200 read=87817190 elapsed_ms=78060`，`storage commit=1 rc=0`，`close_notify` 正常；总耗时 78.06 s、1.22 MB/s、`open_pct=62%`、`open_MBps=1.94`。统计：`rxdata=33486 rxbytes=95493815`、`eth_frames=61544 eth_bytes=93167809`、`rx_retry=3612`、`seq_gap=10020`、`seq_ooo=5975`、`crc=11463 crc_data=1444 crc_self=849`、`tcpdiag rx_segs=53037 dup=399 oos=8101`、`tcpwnd avg=1016286 min=978800`、`rxphy data_ppdu_mpdu=3906,2308,2553,2196,1003,231,182,100`（平均 2.58 MPDU/PPDU）、`rate=0x3d/0x3c`（VHT2SS MCS7/6）、`tx=61605`、`txrep drop=46/4943 (0.9%)`、`sack` 正常增量。期间 iPhone 界面长时间显示“等待中”，但板端持续接收并完成落盘；确认 UI 状态不可作为失败判据。

PC monitor（RTL8852CU 被动监听 ch149/80MHz）观察到：空闲期 ch149 已有约 20–40 mgmt/s 与约 30–130 个控制帧/s（均被解析为 BA，ack=0，疑似邻居 AP/网络）；上传期 monitor 统计 `to_board` 约 33k（与板端 `rxdata=33.5k` 吻合），`from_board` 约 61k（与板端回传 TCP ACK `tx=61.6k` 吻合），另持续出现约 100–200/s 的邻居 BA 帧。板端还稳定看到第二个 AWDL peer `72:ad:da:d0:dd:a8`，subtype=0、仅 2 个 149 槽位。说明当前环境存在同信道邻居/干扰，可能贡献部分 CRC/重传；PC monitor 未能可靠捕获普通 ACK（可能被 Kestrel monitor RX 过滤或长度问题），后续如需确认 BA 响应需抓更详细帧。

为验证“2SS MCS7/6 在当前环境产生约 6–10% 重试/CRC 使 TCP cwnd 受限”的假设，实验 103 仅修改 `awdl_sched.c` 的 VHT80 Rx MCS map：`0xfa,0xff`（2SS MCS0–9）→ `0xfc,0xff`（1SS MCS0–7），强制 iPhone 发送单空间流；Tx map 保持 `0xfa,0xff`。镜像已构建打包，CRC32 `f78e6fa4`；但在刷写前主机 USB1 总线重置，USB 串口、板端 gadget 与 VirtualBox tablet 全部从 Bus001 消失（Bus002 RTL8852CU 仍在），`/dev/ttyACM0` 不存在，故尚未 OTA。待恢复串口后烧录并复测 `rate` 是否变为 1SS、`rx_retry/crc_self` 是否下降、`open_MBps` 是否提升。


### 5.16 实验 104：1SS MCS map 复测与接收重排组合（2026-12-20）

实验 103 镜像（CRC `f78e6fa4`，仅将 `awdl_sched.c` 的 VHT80 Rx MCS map 从 `0xfa,0xff` 改为 `0xfc,0xff`）通过串口 OTA 成功并稳定启动，随后完成一次 87,820,487 B 大文件上传（`out/perf/upload104.log`）：

- `/Upload -> HTTP/1.1 200 read=87817190 elapsed_ms=85510 write_rc=0`，`storage bytes=87820487 commit=1 rc=0`，对端 `close_notify rc=-30848`；总耗时 85.51 s、全程 1.11 MB/s、`open_pct=62%`、`open_MBps=1.78`（实验 103 为 78.06 s、1.22 MB/s、`open_pct=62%`、`open_MBps=1.94`）。
- `rate=0x33/0x32`（VHT 1SS MCS7/6），确认 MIF Rx MCS map 限制生效；`rx_retry=2096`（实验 103 3612，-42%）、`crc_data=697`（-52%）、`crc_self=3`（849，-99.6%）、`crc_long=1117`（2289，-51%），但 `seq_gap=16022`/`seq_ooo=13408`（实验 103 为 10020/5975）、`tcpdiag rx_segs=53857 dup=344 oos=7316 drop=344`（实验 103 `oos=8101`），`rxphy data_ppdu_mpdu=3571,2388,2573,2273,955,248,172,96`（平均 2.72 数据 MPDU/PPDU），`tx=61601`、`txrep drop=45/4931 (0.9%)`、`tcpwnd avg=1016210 min=952880 max=1022000`（通告窗口仍基本空闲）。
- 结论：1SS 确实显著降低 2SS MCS7/6 的 802.11 重传与 CRC 错帧，但吞吐反而下降约 8–12%，且 iPhone TCP OOS/队首乱序仍高；说明 2SS 高阶 MCS 的 CRC/重传不是当前 2 MB/s 窗内吞吐的主瓶颈。1SS 还会降低 PHY 上限（1SS MCS7 满窗远低于 9/16 时隙 10 MB/s 所需的 ~17.8 MB/s），故已恢复 VHT80 Rx/Tx map 均为 `0xfa,0xff`（2SS MCS0–9）。

另外，实验 104 上传结束约数秒后板端再次触发 `rt_object_get_type(&sem->parent.parent) == RT_Object_Class_Semaphore` 断言，调用栈 `0x400327ea → 0x40032af4 → 0x4003732e → 0x40034e0e → 0x400a9bb4 → 0x40071c1a → 0x40071d8a`，发生在 `TX A-MPDU hw off` 附近，随后串口无输出、`lsusb` 中板端 USB gadget 消失；与实验 99 后的偶发 USB0 gadget 崩溃同类。板卡需冷重启恢复，之后才能串口 OTA 新镜像。

实验 105（CRC `b9851472`，`out/build-exp105.log`、`out/pack-exp105.log`）据此恢复 2SS MCS0–9，并首次完整组合 nekodrop 验证的接收配方：

1. VHT80 Rx MCS map `0xfa,0xff`（2SS MCS0–9）。
2. ADDBA 回应关闭 A-MSDU：内核参数增加 `--no-amsdu`，日志 `resp_amsdu=0`，iPhone 改发单 MSDU MPDU。
3. 启用主机 802.11 RX 重排：移除 `--no-rxreorder`，设置 `--rx-reorder-timeout-ms 5`；目标是在 SSN 窗口内重排 802.11 重传 MPDU，使 TCP 不再看到 6–14% 的乱序段，从而避免 iPhone cwnd 被重复 ACK/SACK/乱序压低。此前实验 91/93/96 分别混入了 RX 聚合超时、ACK 合并或 3 ms/10 ms 重排、关闭 CRC 接收等变量，本实验保持其它参数与实验 104 一致，仅合并“无 A-MSDU + 5 ms 重排”这一变量组。
4. 保留 `--diag --ack-now --rx-workers 1 --tx-report 4 --tx-ampdu`。

同时新增 PC RTL8852CU 监听工具 `out/perf/monitor_seq.cpp`（编译产物 `out/perf/monitor_seq`），按 802.11 帧头统计按 `(源 MAC, TID)` 的 seq gap/ooo/retry/A-MSDU/A-MPDU，以及 ACK/BA/BAR 控制帧与上下行数据帧计数，用于验证板端 `seq_gap/seq_ooo` 异常究竟来自空口帧序、TID 交错还是板端接收顺序。

实验 105 尚未烧录（板端待冷启动恢复）；恢复后串口烧录并复测同一 87.8 MB 文件，重点观察 `[airdropd] RX policy` 是否显示 `amsdu=off reorder=host timeout_ms=5`、`rxreorder recv/delivered/timeouts/late`、`tcpdiag oos`、iPhone TCP 窗口/吞吐及 PC monitor 序列统计。


### 5.17 实验 105：无 A-MSDU + 主机 5 ms 重排；CRC 帧过滤与 MAC 永久缺口（2026-12-20）

实验 105（CRC `b9851472`）成功 OTA，启动日志确认 `RX policy: ba=accept amsdu=off reorder=host ack=immediate workers=1 agg=3/32 ack_pace_us=0 timeout_ms=5 master=follow`。同文件 87,820,487 B 上传完成（`out/perf/upload105.log`）：

- `/Upload -> HTTP/1.1 200 read=87817173 elapsed_ms=74520 write_rc=0`，`storage bytes=87820487 commit=1 rc=0`，总耗时 74.52 s、整段 1.27 MB/s（`rxbytes` 口径）、`open_pct=62%`、`open_MBps=2.03`。相比实验 104（85.51 s / 1.11 MB/s / `open_MBps=1.78`）恢复，但未超过 2SS 实验 103（78.06 s / 1.22 MB/s / 1.94）很多，也明显低于 9/15 时隙基线 66–69 s。本次全程 `slots=9`。
- 接收关键统计：`rxdata=61434 rxbytes=95218950`、`eth_frames=61172`、`amsdu=0`、`rx_retry=5981 (9.7%)`、`crc_data=1735`、`crc_self=1072`、`crc_long=2085`；`rxreorder recv=61638 delivered=61365 buffered=7960 dup=273 timeouts=471 late=7 maxdepth=31`；`tcpdiag rx_segs=54033 dup=54 oos=7074 drop=54`、`tcpwnd avg=1016163`（接收窗口仍空闲）；`rxphy data_ppdu_mpdu=1764,1642,1321,1073,1054,1671,1061,2608`（`maxrun=22`，A-MPDU 聚合充分）。
- 关键发现：主机重排把 802.11 重传乱序隐藏掉（`dup=273`），但仍有 **471 个永久序号缺口**（5 ms 超时后才能越过，`late=7`，说明这些帧之后没有被重传）。471/61646 = **0.76% 永久缺口**，每个缺口使后续约 15 个 TCP 段进入 lwIP `ooseq`（471×15 ≈ 7074），并反复触发 TCP 丢包恢复/降窗；这解释了 `tcpdiag oos` 仍约 7k、`tcpwnd` 始终空闲但 iPhone 发送节奏仍只有约 2 MB/s 窗内速率。
- 上传结束附近出现一次 `PANIC: hcd_ops_unlink_urb() not in ep->urb_list`（USB host controller），但 airdropd 仍继续运行并输出统计，未像实验 104 那样随后断言挂死。

根因假设：`rtl8822cu_devourer.cpp` 为保证诊断计数把 `dcfg.rx.keep_corrupted = true` 硬编码，导致 RCR 的 ACRC32/AICV 位一直打开；WMAC 会把 FCS 错误的 MPDU 也当作接收成功（甚至可能回 ACK/BA）并交给主机，随后 `enqueue_rx` 因 `dev->keep_corrupted=false` 丢弃它们。这样 iPhone 不再进行 MAC 层重传，形成永久空口缺口，只能等 TCP 超时/快速重传补救。实验 96 虽关闭过 RCR CRC 接收但当时使用 A-MSDU，`AWDL_RX_REORDER_MAX_FRAME=4096` 会把超长 A-MSDU（>4 KB）直接越序输出并造成重排超时，干扰了判断；本实验 `--no-amsdu` 后没有超长帧，更适合验证 RCR 过滤的影响。

实验 106（CRC `6ba12cd9`，`out/build-exp106.log`/`out/pack-exp106.log`）：仅修改 `drivers/rtl8822cu/rtl8822cu_devourer.cpp` 及 SDK 副本，使 `dcfg.rx.keep_corrupted = dev->keep_corrupted`（正常接收为 false，仅诊断 loopback/显式 `rx_keep_corrupted` 才打开），保持实验 105 的 2SS MCS0–9、`--no-amsdu`、主机 5 ms 重排及其余参数不变。预期 `usb crc=0`，坏 FCS 帧由 WMAC 拒绝，iPhone 在 MAC 层重传后由主机重排补齐，`rxreorder timeouts` 接近 0，`tcpdiag oos` 显著下降，从而释放 TCP cwnd。镜像已构建打包（`out/build-exp106.log`、`out/pack-exp106.log`）；USB 串口恢复后已串口 OTA 成功（`SFW_DONE size=1081344 crc=6ba12cd9`），启动确认 `RX policy: ba=accept amsdu=off reorder=host ack=immediate workers=1 agg=3/32 ack_pace_us=0 timeout_ms=5 master=follow`，抓包 `out/perf/upload106.log`，待发送复测。


### 5.18 实验 106：关闭 RCR 坏帧接收未消除永久缺口；实验 107 诊断缺口分布并关闭 TX report（2026-12-20）

实验 106（CRC `6ba12cd9`，串口 OTA 成功）把 RCR ACRC32/AICV 关闭（正常接收 `keep_corrupted=false`，仅 loopback/诊断打开），其余与实验 105 相同。上传 87,820,487 B 仍成功（`out/perf/upload106.log`）：`/Upload -> HTTP/1.1 200 read=87817173 elapsed_ms=79710 write_rc=0`，`storage bytes=87820487 commit=1 rc=0`，耗时 79.71 s、`open_pct=64%`、`open_MBps=1.86`（实验 105 为 74.52 s / 2.03）。

- `usb rx_ok=27820 rx_bytes=106068199 crc=0 icv=0 crc_data=0 crc_self=0 crc_long=0`，确认 RCR 坏帧接收已关闭，主机不再看到 CRC 错帧。
- 但 `rxreorder recv=61716 delivered=61342 dup=374 timeouts=425 late=17 maxdepth=36`；`tcpdiag rx_segs=54424 dup=33 oos=6682 drop=33`；`rx_retry=4581`；`txrep reports=4267 ok=4199 drop=68 drop_br=68`。永久缺口只从 471 降到 425，`oos` 仍 6682，说明**坏 FCS 帧被 RCR 接受并丢弃不是永久缺口主因**；实验 105 的根因假设被否定。
- 另有 `[awdl] tcp ... sack_acks=7363 sack_blocks=8082`，`tcpwnd avg` 仍约 1 MB 空闲；`rxagg paggr=61996 ppdus=54946 maxrun=23`，A-MPDU 正常。上传后同样出现 `PANIC: hcd_ops_unlink_urb() not in ep->urb_list`，但程序继续运行。

下一步实验 107（CRC `17b19a51`）：保持 2SS MCS0–9、`--no-amsdu`、主机 5 ms 重排和 RCR 严格模式，新增重排诊断并关闭 TX report 以区分两类永久缺口来源：

1. 在 `awdl_rx_reorder` 统计中新增 `missing`（timeout 时实际跳过的序号数）、`maxgap`、按 TID 的 recv/timeouts，以及当前 active session 的 peer MAC/TID 列表（排查同一 TID 是否混入多个源 MAC/会话导致 `seq_gap/seq_ooo` 异常）。
2. 去掉 `--tx-report 4`（不再请求 CCX TX report C2H），保留 `--tx-ampdu`；验证 TX report C2H 与 RX A-MPDU 混在 USB IN 聚合中是否引起周期性解析丢弃（若 `missing >> timeouts` 或 `maxgap > 1`，说明是成串丢帧/USB 聚合解析问题；若 `missing ≈ timeouts` 且 `maxgap=1`，则是单帧永久丢失，需继续查 BA/发送端重传）。
3. 镜像已构建打包（`out/build-exp107.log`、`out/pack-exp107.log`）并串口 OTA，抓包 `out/perf/upload107.log`。


### 5.19 实验 107：关闭 TX report 显著回升，永久缺口呈成串分布（2026-12-20）

实验 107（CRC `17b19a51`）保持实验 106 的 2SS MCS0–9、`--no-amsdu`、5 ms 主机重排、RCR 严格模式和 `--tx-ampdu`，仅去掉 `--tx-report 4` 并加入重排缺口统计。87,820,487 B 上传成功（`out/perf/upload107.log`）：

- `/Upload -> HTTP/1.1 200 read=87817173 elapsed_ms=63770 write_rc=0`，`storage bytes=87820487 commit=1 rc=0`，对端 `close_notify`。总耗时 **63.77 s**、`open_pct=64%`、`open_MBps=2.31`、`total_MBps=1.49`；这是实验 98（66.34 s）以来大文件最佳，说明 TX report（CCX C2H）开销/干扰使开窗效率下降约 15–20%。本次 iPhone 时隙在 5/9/15 间切换（`slots_min=5 slots_max=15`），`rate=0x3c/0x3b`（VHT2SS MCS6/5），RSSI 原始均值 77（约 -33 dBm）、SNR 均值 62。
- `rxdata=61421 rxbytes=95199378`、`eth_frames=61187`、`rx_retry=8986 (14.6%)`、`usb rx_ok=19389 rx_bytes=104499876 max_len=13898 crc=0 icv=0`、`tcpdiag rx_segs=54291 dup=72 oos=6815 drop=72`、`tcpwnd avg=1015971`（窗口仍空闲）。
- 新增重排诊断：`rxreorder recv=61650 delivered=61408 buffered=14230 dup=242 timeouts=420 missing=911 maxgap=17 late=3 resync=0 maxdepth=51`；`tids=0:61648/420,1:2/0`，`sessions=2` 均为同一 iPhone MAC `6a:f6:0d:69:ab:46`（tid0/tid1），排除多源 MAC/TID 污染。
- 关键：缺口不是单帧丢失，而是**成串缺口**：420 次超时共跳过 911 个序号（平均 2.17，最大连续 17）。这解释了 TCP OOS 仍约 6.8k 及 cwnd 受限。可能来源只有两类：① WMAC/PHY 在一整个 A-MPDU 或连续 MPDU 丢失后发送端未补发（BA/重传问题）；② RX USB 聚合中某个描述符解析失败导致丢弃后续帧（`RxParseAbort.h` 明确说明该路径会放弃剩余 bulk-IN 缓冲，而硬件已 ACK）。实验中 `usb rx_ok=19389` 对 61k 帧，约 3.2 帧/USB 传输，最大传输 13898 B（约 8 帧），单次传输中止最多产生约 8 个缺口，17 的连续缺口可由相邻两次中止/丢帧合并。

实验 108（CRC `7faac7a2`）：仅增加诊断，不改数据路径——在 `RtlJaguar3Device.cpp` 统计 RX 聚合描述符解析失败：区分良性全零 padding 与**非零 remainder 的解析中止**（计数 bad/zero/bad_bytes 及最后一次的 off/n/rem/dw0），并经 `devourer_j3_rx_parse_stats()` 在 `[perf] rxparse` 输出；同时在 `awdl_rx_reorder` 增加 timeout 缺口大小直方图 `gaphist=1,2,3,4,5-8,9-16,>16`。继续使用 `--tx-report` 关闭配置（其余同实验 107），用于直接确认成串缺口是否来自 USB RX 聚合解析中止。镜像已构建打包并串口 OTA 成功（`SFW_DONE crc=7faac7a2`），抓包 `out/perf/upload108.log`。


### 5.20 实验 108：确认非 USB 解析丢弃；实验 109 单帧路径对照（2026-12-20）

实验 108（CRC `7faac7a2`，串口 OTA 成功）仅增加 RX 聚合解析诊断和缺口直方图，数据路径同实验 107。87,820,487 B 上传成功（`out/perf/upload108.log`）：`/Upload -> HTTP/1.1 200 read=87817203 elapsed_ms=67140 write_rc=0`，`storage bytes=87820487 commit=1 rc=0`，对端 `close_notify`；本次全程 9/16 时隙，67.14 s、`open_pct=59%`、`open_MBps=2.39`、`total_MBps=1.41`。

- `rxdata=61507 rxbytes=95333570`、`rx_retry=4157 (6.7%)`、`tcpdiag rx_segs=54030 dup=25 oos=7076 drop=25`、`tcpwnd avg` 仍约 1 MB；`usb rx_ok=21144 rx_bytes=105670179 max_len=13898 crc=0 icv=0 timeouts=0 errs=0`。
- **`[perf] rxparse bad=0 zero=0 bad_bytes=0`**：整个传输没有任何 RX 聚合描述符解析中止（连零 padding 中止都为 0），彻底排除 USB bulk-IN 聚合解析丢弃剩余帧的假设。
- `rxreorder recv=61714 delivered=61337 dup=377 timeouts=414 missing=887 maxgap=14 late=0`，`gaphist=181,122,65,19,22,5,0`（缺口长度 1/2/3/4/5-8/9-16/>16 的次数）。缺口高度成串：单帧缺失仅占 44%，连续 2–4 帧超过 50%，最大 14；`late=0` 说明缺口从未在之后被补发。`sessions=2` 仍为单一 iPhone MAC 的 tid0/tid1（tid0 承载 61712 帧、414 次超时）。
- 结合 `rxreorder` 输出严格按每会话序号递进、且主机无解析/队列丢弃（`rxdrop=0`、`usb timeouts/errs=0`），成串永久缺口只可能来自：① iPhone 发送端在 A-MPDU/重传或 AWDL 时隙切换时直接丢弃部分已分配序号的 MAC 帧；② 本板 WMAC/硬件 BA 回执与实际接收不一致，导致发送端认为这些 MPDU 已确认而不再重传。为区分，实验 109 采用单帧路径对照。

实验 109（CRC `4f2ef6df`）：在 `airdrop_run.cpp` 增加 `--no-rxba`，拒绝 iPhone 的 RX ADDBA（status=37），使 iPhone 回到单 MPDU 非聚合路径，由硬件 ACK responder 逐帧 ACK/重传；保持 `--no-amsdu`、`--ack-now`、`--rx-workers 1`、`--tx-ampdu`、`--tx-report` 关闭、RCR 严格、2SS MCS0–9 不变。预期若成串缺口来自 A-MPDU/BA，`tcpdiag oos` 应显著降至很低；若吞吐反而明显提高，则说明当前 A-MPDU 接收路径弊大于利，可先以单帧路径继续优化。镜像已构建打包（`out/build-exp109.log`、`out/pack-exp109.log`）并串口 OTA 成功（`SFW_DONE crc=4f2ef6df`，启动 `RX policy: ba=decline ...`），抓包 `out/perf/upload109.log`。


### 5.21 实验 109：单帧路径反而更快，但 TCP 乱序/序号异常仍在（2026-12-20）

实验 109（CRC `4f2ef6df`）加入 `--no-rxba`，拒绝 iPhone 的 RX ADDBA（日志 `declined(37)`），回退单 MPDU 非聚合路径；其余同实验 108（2SS MCS0–9、`--no-amsdu`、5 ms 重排、`--tx-ampdu`、tx-report 关闭、RCR 严格）。87,820,487 B 上传成功（`out/perf/upload109.log`）：

- `/Upload -> HTTP/1.1 200 read=87817244 elapsed_ms=56400 write_rc=0`，`storage bytes=87820487 commit=1 rc=0`，`close_notify`；耗时 **56.40 s**、`open_pct=59%`、`open_MBps=2.82`、`total_MBps=1.69`，为目前大文件最快（文件净吞吐约 1.56 MB/s）。
- `rxphy data_ppdu_mpdu=61687,1,0,0,0,0,0,0` 确认每个数据 PPDU 只有 1 个 MPDU（单帧路径生效）；`rxdata=61688 rxbytes=95610004`、`eth_frames=61696`、`rx_retry=4318 (7.0%)`、`usb rx_ok=16939 rx_bytes=103478730 max_len=13898 crc=0`、`rxparse bad=0`、`rxreorder recv=0`（无 ADDBA 会话，重排旁路）。
- 但 `tcpdiag rx_segs=50023 dup=513 oos=11117 drop=513`，OOS 反而从约 7k 升至 **11.1k**；`seq_gap=12886 seq_ooo=8312`、`tcpwnd avg` 仍约 1 MB；`tx=59481 tx_coal=2218`（队列满时 ACK 合并生效）。说明单帧路径吞吐更高（回合/空口开销更低，开窗 2.82 MB/s），但仍存在大量帧序/丢包异常；设备记录 `rxagg paggr=61901` 与数据 PPDU=1 的矛盾，提示 `paggr` 描述符位不等于 A-MPDU，真正聚合以 `data_ppdu_mpdu` 直方图为准。
- 上传后主机 USB 拓扑再次变化：`ttyACM0`、CH340、VirtualBox tablet 与板端 gadget 消失，PC RTL8852CU 换到 Bus002；需重新恢复串口后再烧录下一实验。

实验 110（CRC `21319b57`）：保持 `--no-rxba` 单帧路径，并修改主机 `awdl_rx_reorder` 支持**隐式会话**：没有 ADDBA 时按首个数据帧的源 MAC/TID/序号自动创建 64 窗口重排会话，并把数据帧匹配条件放宽为非 QoS/QoS Data（均按 seqctrl 重排）；同时在桥接层加入上传期序列异常诊断 `[seqdiag] gap/ooo`（前 80 条：seq/last/d/tid/qos/retry/fc/len）。预期若单帧路径的大量 OOS 源于重传乱序而非永久丢帧，隐式重排可把 TCP OOS 大幅压低并进一步释放 cwnd；诊断同时解释单源同 TID 下 `seq_gap/seq_ooo` 偏高的原因。镜像已构建打包（`out/build-exp110.log`/`out/pack-exp110.log`，CRC `21319b57`）并串口 OTA 成功，抓包 `out/perf/upload110.log`。


### 5.22 实验 110：隐式重排与邻居帧过滤；真实永久缺口 0.74%，重传帧统计误报修正（2026-12-20）

实验 110（CRC `21319b57`，最终烧录版）在单帧 `--no-rxba` 路径上加入：
1. `awdl_rx_reorder` 对无 ADDBA 数据帧按源 MAC/TID/首帧序号隐式建立 64 帧会话，并放宽到 QoS/非 QoS Data；
2. 过滤 monitor 模式看到的邻居 AP/组播帧：仅处理 IBSS 单播（`(frame[1]&3)==0 && !(frame[4]&1)`），桥接序号统计仅跟踪发给本机 MAC 的 IBSS 单播帧；
3. 上传期 `[seqdiag]` 打印前 80 条 gap/ooo。

87,820,487 B 上传完成（`out/perf/upload110.log`）：`/Upload -> HTTP/1.1 200 read=87817173 elapsed_ms=79680 write_rc=0`，`storage bytes=87820487 commit=1 rc=0`，`close_notify`；本次 79.68 s、`open_pct=63%`、`open_MBps=1.88`、`total_MBps=1.19`。`rxdata=61665`、`rx_retry=17826 (29%!)`、`usb rx_ok=29086 rx_bytes=104891630 crc=0`、`rxparse bad=0`、`tcpdiag rx_segs=55534 dup=387 oos=5587 drop=387`。隐式重排把 TCP OOS 从实验 109 的 11117 降到 **5587**，统计 `rxreorder recv=61895 delivered=61770 dup=125 timeouts=223 missing=456 maxgap=12 late=0 resync=1/2 maxdepth=63 gaphist=123,41,24,19,14,2,0`。

关键诊断结论：

- `[seqdiag]` 全部样本均为 `fc=8800 qos=1 tid=0 retry=0`，且桥接层看到大量 `d=2` gap；这是**桥接序号统计跳过 Retry 帧更新**造成的假缺口：收到重传（Retry=1）成功帧时 `last_seq` 不更新，下一帧序号自然差 2。实验 110 中 `rx_retry=17826` 与 `seq_gap=18174` 基本相等，证实是统计口径问题，不是 802.11 真丢帧。
- `resync=2` 对应 `/Discover`/`/Ask` 连接结束到 `/Upload` 新 TLS 连接时 iPhone 802.11 序号从 206 重置为 0；隐式重排已自动 resync，不会影响上传。桥接层先前因此记到大量 `ooo`。
- 过滤邻居 AP/组播后，剩余永久缺口为 `missing=456`（456/61895=0.74%），`timeouts=223`，`late=0`；这些才是 TCP OOS 与 cwnd 的真正来源。实验 110 重传率异常升到 29%，可能与当时同信道干扰/速率回落到 MCS7/6 有关，吞吐因此低于实验 109。

实验 111（CRC `fbfecac0`）：保持单帧 `--no-rxba`、隐式 5 ms 重排与邻居过滤，做两项改动：
1. 去掉 `--ack-now`，切回 lwIP 延迟 ACK，目标把桥接 TX 的纯 TCP ACK 帧从约 1:1（6 万帧）降到约一半，降低同信道半双工竞争/碰撞与每帧重传压力；
2. 桥接 `last_seq` 对重排后已有序帧（含 Retry=1 帧）都更新，不再制造 `d=2` 假 gap，便于准确对照真实永久缺口。

镜像已构建打包（CRC `fbfecac0`）；上传后 USB 串口和板端 gadget 再次从 lsusb 消失，待恢复串口后串口 OTA。


### 5.23 实验 112：RTL8852CU 独立驱动移植与首轮上板 bring-up（2026-12-20）

按交接在 `rtl8852cu` 分支完成 RTL8822CU→RTL8852CU 独立驱动迁移（保留 RTL8822CU 旧驱动文件不动，通过 SDK `RTL_WIFI_DRIVER=8852cu|8822cu` 选择，默认 8852cu）：

- 新建 `drivers/rtl8852cu/`：`rtl8852cu_devourer.cpp/.h`（Kestrel `ChipVariant::C8852C` 后端 + 现有 RX ring/诊断/TSV 改写）、`port/rtl8852cu_{os.h,usb_melis.c/.h,awdl.c,usb.c,melis_rx_ring.h}`、`bt/rtl8852cu_{bt.c/.h,bt_melis.c/.h}`；全部符号改为 `rtl8852cu_*`，包装层补齐 `SetStationIdentity`/`AcceptBlockAck`/`EndBlockAck`/`SetBluetoothCoex`，RX 描述符 1 MHz 时间戳域 `get_tsf`（优先 `RxAtrib.tsfl` 外推，无帧时缓存 `ReadTsf`），Melis speed 枚举映射（SUPER 5→libusb 4），关闭顺序 `StopRxLoop→join→Stop()→delete`；默认数据速率采用 NekoDrop Kestrel USB 配方 VHT 2SS MCS7/80/SGI（可用 env 覆盖）。`main.c` 用 `RTL8852CU_DRIVER` 宏分支调用新 API、默认 PID `0xc85a`、默认设备名 `RTL8852CU-Drop`、默认 BT 路径 `/mnt/D/rtl8852cu_fw.bin`；`Kestrel station identity armed` 成功；`devourer_j3_rx_parse_stats` 在 Kestrel 下提供零值兼容桩。
- SDK `src/Makefile` 条件编译：8852cu 编入 `RtlAdapter` + Kestrel C++（`HalKestrel/KestrelFw/KestrelFwSched/RtlKestrelDevice`）+ `hal8852c_fw.o` + 18 个 halbb vendor C + 21 个 halrf vendor C，宏 `DEVOURER_HAVE_KESTREL=1 DEVOURER_HAVE_KESTREL_8852C=1 DEVOURER_LOG_MAX_LEVEL=DEVOURER_LL_INFO`，vendor C 使用 `-w -DCONFIG_RTL8852C=1 -DBB/RF_8852C_SUPPORT=1 -DPLATFOM_IS_LITTLE_ENDIAN=1`，未定义 `HALBB_DBCC/FW_OFLD/DBG_TRACE`；最终链接 `ekernel/Makefile` 的 `--gc-sections` 生效。旧 `RTL8822CU` 分支保留同样可编译选择。
- 构建：`out/build-rtl8852cu-4.log`（manual `source melis-env.sh; set +u; lunch d1s-wireless-disk; make -j4`；`scripts/build.sh` 在当前 SDK `envsetup.sh` + `set -u` 下因未定义 `ZSH_VERSION`/`CONFIG_SOC_SUN3IW2P2` 退出，属脚本环境问题，未改 SDK）。`rtl8852cu` 编译成功，`melis30.elf` text 3,559,584 / data 2,201,448 / bss 432,848；`nm` 确认最终镜像 `rtl8822cu_*` 符号 0 个、`rtl8852cu_*` 符号 62 个。
- 打包与串口 OTA：`pack -a sdcard`（不能用 `-a card`，`pack_img.sh` 实际识别 `sdcard`）生成 `melis_pkg_nor.fex` 1,359,872 B、CRC `55bccab9`（`out/pack-rtl8852cu-card.log`）；默认 `pack -a nor` 失败：8M NOR `bootA` 仍为 2048 sectors=1 MiB，新包 1,328 KiB 超限，后续如需 FEL/NOR 恢复要调整分区或压缩。`scripts/serial_flash.py` 写入 SD LBA 32800/73728/79872 三份并重启成功（`out/perf/flash112.log`，`SFW_DONE size=1359872 crc=55bccab9`）。
- 上板启动日志确认：`[rtl_usb] WiFi iface=2 vid=0bda pid=c85a speed=3 ep_in=0x84 ep_out=0x05`，4 条 bulk-OUT `0x05 0x06 0x07 0x09`，控制读 `0x00fc` `chip_id=0x52`；`Kestrel: die-id 0x52 (8852C), cut 1`；`Kestrel FWDL: image u2_nic (414160 bytes) via ep 0x07` → firmware booted attempt 1；BB/RF 使能/加载、halbb-G6 bring-up、DACK/RX-DCK/IQK ch6/20MHz、`TX ready mgmt ep 0x05 data 0x09`、WP-release drain、`InitWrite done`；`upd_addr_cam ... sma=02:00:00:00:00:01` → `[airdropd] Kestrel station identity armed (hardware ACK + RX BlockAck)`；`radio: RTL8852C (RTL8852CU/RTL8832CU) ch=6/20MHz rx=1`；TX/RX loop 启动。启动约 5 s 后已看到 `peers=2`、`AWDL ch=149`、开窗 `openms=3708 schedms=3341`，说明 Kestrel 固件/PHY/monitor RX/TX/TSF 与 AWDL 调度可工作。
- 已知问题：板端 `/mnt/D` 只有 `rtl8822cu_fw.bin`，没有 `rtl8852cu_fw(_v2).bin`；新 `rtl8852cu_bt_melis_open` 早期发送 HCI 0x0c03/0x1001/0xfc6d 在 ROM 上返回 `rc=-5`（固件下载前 ROM 不接受标准 HCI 命令），随后缺文件导致 BT 不可用；待下一轮改为先下载 8852CU BT 固件（或提供板端文件）并验证 BLE 唤醒。当前 Wi-Fi/AWDL 不受影响。
- 下一步：抓到 `out/perf/upload112.log`（已启动 `out/perf/capture_serial.py`）的首轮 87.8 MB 上传基线后，再针对 Kestrel 真机瓶颈优化；本轮未改应用层实验参数（仍为 `--diag --no-amsdu --rx-workers 1 --tx-ampdu --rx-reorder-timeout-ms 5 --no-rxba`，延迟 ACK 为实验 111 改动）。


### 5.24 实验 113：Kestrel bulk-OUT 卡死恢复与 BT 固件路径修正（2026-12-20）

实验 112 板端运行 `out/perf/bringup112-txstall.log` 暴露：Kestrel 启动后可工作的 MIF mgmt bulk-OUT（ep `0x05`）在累计约 1551 帧后开始全部超时（`send_packet bulk-OUT ep 0x05 async submit failed (wanted 475)`），随后 `MelisTransport::tx_async` 以 1s 超时逐帧同步阻塞，单核主循环退化到约 5 次/5s、`mif_tx`/`tx` 停滞。修复：
1. `MelisTransport::tx_sync` 对齐 libusb transport 的 wedge 处理：首次 TX 前和失败后调用 `rtl8852cu_usb_wifi_clear_halt(ep)`；失败（超时/STALL/短写）时记录 `rc/act/len` 日志并自动 clear_halt 重试一次，仍失败置 `tx_wedged_` 供下帧前再次恢复；`tx_async` 把超时限制为 ≤250ms，避免单帧把 AWDL 主循环卡 1 秒；失败日志限流（前 8 次 + 每 1000 次）。
2. `rtl8852cu_bt_melis_open` 不再在 ROM 阶段发送标准 HCI Reset/0x1001/0xfc6d（ROM 只接受 vendor 0xfc20，之前 `rc=-5` 是正常 ROM 行为）；改为直接加载 8852CU BT 固件（默认 `/mnt/D/rtl8852cu_fw_v2.bin`，失败回退 `/mnt/D/rtl8852cu_fw.bin`），加载失败时返回 NULL，让 main 明确报 Bluetooth unavailable 而不挂死 HCI；`rtl8852cu_bt_load_fw_file` 自动推导并追加 `rtl8852cu_config.bin`。
3. 主机已把 `/usr/lib/firmware/rtl_bt/rtl8852cu_fw_v2.bin`（112,953 B）和 `rtl8852cu_config.bin`（6 B）复制到 SDK `data/UDISK/` 并重新 `pack -a sdcard`（包 1,359,872 B，CRC `5c848156`，`out/pack-rtl8852cu-2.log`）；但串口 OTA 只写 kernel 包到 SD bootA/bootB/boot_cs，**不更新 ROOTFS/data_udisk.fex**，所以板端 `/mnt/D` 仍未拿到这两个文件；下次需完整 FEL 写卡或把固件内嵌/通过可写介质提供。
4. 构建 `out/build-rtl8852cu-8.log`（text 3,560,000 / data 2,201,448 / bss 432,432）。串口 OTA 前两次因旧固件日志字节被 `serial_flash.py` 的 A/N 解析误判失败（`out/perf/flash113.log`、`flash113b.log`、`flash113c.log` 第 3 次成功，`SFW_DONE size=1359872 crc=5c848156`）。新固件启动确认 `TX ep=0x07 clear_halt rc=0 (first)`、Kestrel bring-up 正常、station identity armed、RX loop 正常；`ble=0` 因上述 firmware 文件尚未进入 `/mnt/D`，`Bluetooth unavailable`。
5. 已重新启动 `out/perf/upload113.log` 采集，待用户打开 AirDrop 面板发送同一 87,820,487 B 文件；观察 mgmt `ep 0x05` 是否再触发 clear_halt 并在多次窗口后仍持续 TX，以及首轮 87.8 MB `[perf]` 基线。若 TX 仍周期性 wedge，再查 WP-release 页回收/RX 并发 worker 数。


### 5.25 实验 114：内嵌 8852CU BT 固件、BT clear_halt 与串口 OTA 日志避让（2026-12-20）

- 参考 `rtl-wireless-disk`（BT 从系统 `/lib/firmware/rtl_bt/rtl8852cu_fw_v2.bin` + `rtl8852cu_config.bin` 下载）的做法：把这两个文件生成 `drivers/rtl8852cu/bt/rtl8852cu_bt_fw_data.c/.h` 内嵌到 Melis 镜像，`rtl8852cu_bt_melis_open` 依次尝试显式路径、`/mnt/D/rtl8852cu_fw_v2.bin`、`/mnt/D/rtl8852cu_fw.bin`，都缺省时用内嵌固件；`rtl8852cu_bt_load_builtin_fw()` 走与文件版相同的 `RTBTCore` 解析 + `rtl8852cu_config.bin` 追加 + HCI 0xfc20 下载（不再依赖 `/mnt/D` 文件，因为串口 OTA 不更新 ROOTFS）。
- 本机构建 `out/build-rtl8852cu-12.log`（text 3,673,376 / data 2,201,448 / bss 433,744）；`pack -a sdcard` 生成 1,425,408 B CRC `8f9f1a51`。串口 OTA 成功（`out/perf/flash114c.log`）：内嵌固件下载尝试到达 HCI 0xfc20，但首个 fragment 返回 `wait complete failed rc=-5`（`fw fragment 0/286 idx=0x00 failed rc=-1 rlen=2 status=0`），说明控制命令发出后 BT 中断事件端点仍是 halt/未清状态；对照 `rtl-wireless-disk` 的 BT 打开流程已补 `rtl8852cu_usb_bt_clear_halt` 在 HCI 前清除 BT out/in/intr 三个端点，并已在 `out/build-rtl8852cu-12.log` 之后构建（待重新打包刷入验证）。同时初始化完成后把 devourer 日志级别降到 Warn（除非 `AIRDROP_DRIVER_LOG`），避免 Kestrel `tx.report` Info 每 100ms 刷串口并干扰 OTA/CPU。
- 串口 OTA 干扰定位：旧 `serial_flash.py` 的 `read_ack` 会把板端异步日志中的 `A/N` 字节误当 ACK（日志与 1.5Mbaud 帧窗口重叠时导致 chunk 随机失败）。已在 `scripts/serial_flash.py` 增加日志行过滤、帧前静默检测，并观察一次 5s 日志突发后在突发之间的安全窗口发送，避免与 SFW ACK 冲突；本次 `flash114c.log` 一次成功（约 40 KB/s，`SFW_DONE size=1425408 crc=8f9f1a51`）。

### 5.26 实验 115–123：RTL8852CU BT/BLE 初始化与首次真机 AirDrop 上传成功（2026-12-20）

- **BT USB/固件路径（实验 115–121）**：实测 Melis `usb_control_msg`/`usb_bulk_msg` 超时返回 `-116`（非 Linux `-110`），修正 `rtl8852cu_bt_melis` 超时映射并保留 raw_rc 日志；复合 RTL8852CU（WiFi iface2 + BT iface0）在未做 USB 复合设备 reset 前 BT HCI 控制请求超时，`rtl8852cu_usb_melis_reset()` 调 `usb_reset_device()` 后 BT 控制读 `C0/5` 返回 `0x52`，HCI 0x20/0、0xfc6d 正常；BT 必须先于 Kestrel WiFi init 启动。内嵌 `rtl8852cu_fw_v2.bin`（112,953 B）+ `rtl8852cu_config.bin`（6 B）通过 0xfc20 286 片下载成功，`out/perf/flash121.log`：ROM `hci_rev=0x000c lmp_subver=0x8852`、ROM version=1 → 下载后 `hci_rev=0x040d lmp_subver=0x7225`、`BLE ready: bd_addr=b3:4a:f9:06:ba:94`。串口 OTA 补 `rt_enter_critical()` 后 17/18 及后续多次 OTA 一次成功。
- **BLE 不出空口根因与修复（实验 122–123）**：原 Kestrel 驱动只启用了 `BTC_CFG` 基本位，HCI LE Set Adv 命令均返回成功但 iPhone 完全看不到设备；对照 Linux `rtw8852c_btc_init_cfg`/`rtw89_mac_coex_init_v1`，补 `HalKestrel::coex_mac_init_late()`（在 vendored BB/RF + RFK 之后执行）：
  - RF LUT trx-mask 页 group 0/2（共享天线 `0x5ff`，否则 `0x5df`）与 path A/B `WLSEL=0`；
  - `R_AX_SCOREBOARD`（0x00AC）写入 `ACTIVE|ON|BTLOG` 驱动位（保留 FW 位 + toggle + TP_MAJOR，期望约 `0x81004003`）；
  - `R_AX_BT_PLT`（0xC67C）写 `PLT_EN | TX_PLT_GNT_WL | RX_PLT_GNT_WL = 0x111`；
  - 新增 `kestrel_halbb_ctrl_btg()` 封装 vendor `halbb_ctrl_btg_8852c`，在每次 `set_channel` 后按 2.4G/5G 设置 BTG 共享路径（devourer 非 MP 模式原不会自动调用）。
  启动日志 `out/perf/flash123.log` 确认 `8852C late PTA ready (shared=1 rfe=0x01 ... PLT=0x00000111)`。
- **BT RF 自检与 HCI 事件掩码**：`bt_ble_init()` 补 HCI Set Event Mask（bit61 LE Meta）+ LE Set Event Mask（LE Advertising Report）；`bt_ble_scan_start()` 临时启用被动扫描，`airdrop_ble_poll()` 在 continuous 模式下每 100ms 轮询事件并打印前 32 条 adv_report 与 5s 汇总。`out/perf/flash123.log` 立即收到大量附近 BLE 广播（含 Apple `ff 4c 00`），证明 BT RF 收发正常；`adv enabled ... tx_power=0 dBm` 确认控制器广播状态。
- **首次真机 AirDrop 发现/上传成功**：补齐 late PTA 后 iPhone AirDrop 面板立即出现 `RTL8852CU-Drop`。用户发送 87,820,487 B 文件，日志 `out/perf/upload123.log`/`out/perf/after123.log`：`/Discover` 200、`/Ask` 200、`/Upload` 收到 `upload body=83892582 read_ms=52110`，最终 `peers=1 ok=2 fail=0 announced=87821695B`、`rxdata=61887 rxbytes=95789659 tx=32294 txfail=0`；板端 shell `ls -l /mnt/E/airdrop` 验证 `IMG_4274.MOV` = 87,820,487 B、`._IMG_4274.MOV` = 1,208 B。iPhone 界面在传输期间显示“等待中”，但文件完整落盘（与实验 103 一致，不作为失败判据）；传输后 iPhone 又发起一次 `/Discover`。抓包在完成瞬间有小段空档，未抓到完整 `[perf] summary`，按 52.1 s 收到 83.9 MB 估计全程约 54 s、约 1.6 MB/s。

### 5.27 实验 124–132：发现回归与两类 USB 故障（2026-12-21）

- 124：关闭扫描，硬件 RX BA 接受，87,820,487 B 上传成功，48.08 s。125：允许 A-MSDU 后没有收到 ADDBA，重启后有一次相关 mDNS 查询，未见 `/Discover`，末段 ep05 超时。126：10 s 广播、2.5 s 静默并刷新匿名字段无改善。127：恢复扫描，可收附近广播，曾出现 `-19`，区别于 `-116` 超时。
- 128：标准带名广播在 Android 和 iPhone BLE 扫描 App 可见，系统蓝牙设置页不适合作为扫描判据。129：v3 30 ms 未恢复发现，采集启动较晚。130：v3 加 RTLD，iPhone 扫描 RSSI −51 至 −46 dBm，AirDrop 仍不可见。131：恢复 v1 20 ms 并轮询 HCI；132：再换 BLE 随机静态地址，均未恢复。之前仅凭本机扫描推断 BT 发射、凭 GNT_VAL 区分成功失败均不可靠。
- `upload132.log`：从 ch6 跟随至 149/80，收到 952 个 action 帧时 `rxdata=0`，尚无 USB 发送失败；`mif_tx=1562` 后出现 `-116`。`upload130.log` 后段 ep05、ep09 都无法恢复，`clear_halt` 返回 0 仍无进展。先确认基带 TXON 与 mDNS sendto，再判断是否需要调整时隙。`master` 与 2fd2edb 的调度和桥接源码一致。
- 虚拟机内 `journalctl -k`：08:56:50、09:33:52 OHCI `0000:00:06.0` 报 `frame counter not updating; disabled` 和 `HC died`。两次执行 `sudo ./scripts/recover-usb.sh` 后串口均恢复。尚未证明编译负载是原因。OTA 前须停止串口读进程，避免抢走 ACK（131）。

### 5.28 发现诊断设计

- 133：恢复 124 的 BLE 配置，保持 132 的 BA 设置。空闲时每次统计读 8852C BB `0x1a40`（OFDM TXEN/TXON）、MAC RFMOD/TXSC、CCA、队列使能与 PTA。149/80 中心 155，预计 `rfmod=2 txsc=a4`。记录 mDNS 周期公告 sendto 结果，允许无问题、有答案的响应进入解析器。前者只证明本地发送，后者影响板端发现其他设备。
- 对照 NekoDrop `scripts/patch-awdl.py` 第 15 节：原 MIF 在 down≤48 时剩余 AW 长度写 0，5 GHz 从节点还把 AW 序号写入 AP alignment。独立测试覆盖 5 个边界用例。时序修正与 133 发射诊断分开验证。
- 133（`5d993318`）：`upload133.log` 里 ch6 上 `ofdm_on` 与 `mif_tx` 同增；切至 149/80 后 `rfmod=2 txsc=a4`，公告 `len=323 rc=0`，未见相关查询。`mif_tx=1300` 时 `ofdm_on` 已停在 1329，之后 `mif_tx=1533 tx=57` 时仍为 1329，随后 ep05 `-116`。同一次启动可见 `gnt=607/647`，无从按单次采样判定成败。
- 134（`8dea367e`）：只改变上述 TLV4 两字段。`upload134.log` 在 `mif_tx=760 tx=56` 时 `ofdm_on=1632`，已提交第 50 次公告，`rxact=1066`，仍不可见。本轮计数约为提交数两倍，计数只能用来观察进展。需独立接收端核对实际发射的 MIF 与 mDNS。

### 5.29 实验 135–158：ACK/BA 回归定位与恢复（2026-12-21）

- 135–139：确认 8852C host 写 ADDR_CAM 条目读回 `ac=3d030003,00000000,00000002,25000100,7394ff00,deadbeef,00004000,00000000`，`resp0=0000110a`；`out/perf/live139.log` 中 ADDBA 成功、`rxdata=6718`、上传 17.7 MB/16.6 s 后 TLS 关闭（HTTP 400），说明该阶段硬件 ACK/BA 仍工作。
- 140–148：加入 P-MAC TX path 强制、5 GHz EDCCA park、bring-up 早期 bulk-IN drain/连续 RX sink 接管、BSSID_CAM host 写等后，`out/perf/live148.log`/`live152.log` 出现 iPhone ADDBA 反复、数据帧 `retry=1`/重复、TLS 失败、上传约 20–40 KB/s；`live147.log` 用 1 RX worker 进一步恶化。`out/perf/flash149.log`/`flash150/151` 读回 BA CAM `00000003,00000100` 已写入；启动后 `halt=0x999/0x30000024` 与 `hcd_ops_unlink_urb not in ep->urb_list` 日志仍在。
- 153–158 对照回退：exp153 补 BSSID_CAM（读回 `bc=250000fd,7394ff00`）、exp154 改回 H2C addr_cam、exp155 恢复 host ADDR+BSSID、exp156 撤回 5 GHz EDCCA park、exp157 撤回 P-MAC、exp158 将 `RtlKestrelDevice.cpp` 退回基线（`InitWrite` 末尾才启动 WP-release drain；`StartRxLoop` 停掉 drain 后重新开标准 `bulk_read_async_loop(32768, 8, handler)`）。
- **根因判定**：早期 bulk-IN drain + `StartRxLoop` 连续 sink 接管（exp141 后引入）是 ACK/BA 失效与慢上传的回归来源；P-MAC 强制、5 GHz EDCCA park 非必要，已移除；当前保留 host 写 ADDR_CAM(bit14)+BSSID_CAM 与仅 6 GHz EDCCA park。
- **exp158 结果**：`out/perf/live158.log`（capture 返回 0）`/Upload -> HTTP/1.1 200 read=87817200 elapsed_ms=50000 write_rc=0`，`[storage] bytes=87820487 commit=1 rc=0`，元数据 1208 B `commit=1 rc=0`；净吞吐 1.92 MB/s，开窗 66%/2.87 MB/s；`rxdata=31800 rxbytes=96261269 tx=32203 txstats failed=0`，`rx_retry=1259`、`rxagg paggr=0 maxrun=32 amsdu=30316`，主机 `poll_us=5.07s bridge_us=3.89s tap_us=5.42s`。启动时仍见 `halt=0x30000024/derr=0x4000/haxi=2`，但本次 50 s 上传未出现 bulk-OUT 超时。
- 待优化（对照 `/mnt/PWorkspace/rtw88-wireless-disk` nekodrop 26 MB/s）：TX A-MPDU/ACK 合并、15/16 开窗利用、异步 URB RX ring 与单核主机 RX/TLS/存储路径开销；并持续验证长时稳定性。

### 5.30 实验 159–161：异步 TX 环、30 ms 重排回退与 TCP 段合并（2026-12-21）

- **实验 159（异步 TX URB ring，`out/perf/live159.log`）**：在 `drivers/rtl8852cu/port/rtl8852cu_usb_melis.c` 增加 32 槽 `usb_submit_urb` 异步 bulk-OUT 环（`4 KiB` 内 buffer/槽），`MelisTransport::tx_async` 改为非阻塞入队，HCD 完成回调清槽；`rtl8852cu_usb_wifi_bulk_out_async_stats` 汇总提交/失败。87,820,487 B 上传 HTTP 200/落盘，49.70 s，净吞吐 **1.93 MB/s**，开窗 63%/`open_MBps=3.06`；`tx=32,422`、`tx_batches=14,499`、`poll_us=5.21s`、`bridge_us=4.06s`、`tap_us=2.15s`、`txstats failed=0`；`rxdata=31,598 rxbytes=95,963,005`、`rx_retry=2281`、`rxagg ppdus=20,453 maxrun=25 amsdu=30,317`、`rxreorder recv=31,721 timeouts=32 missing=94 late=61`、`tcpdiag rx_segs=58,722 oos=2,384 dup=380`。`tap_us` 从 5.42 s 降到 2.15 s，但 iPhone 仍只送约 640 data MPDU/s、平均 2.2 MPDU/PPDU，吞吐未变。
- **实验 160（30 ms 重排回退，`out/perf/live160.log`）**：将 `--rx-reorder-timeout-ms` 从 5 改 30 导致严重退化：107.7 s 后在 ~85 MB 处 HTTP 400（`read=0`），iPhone 速率降到 `rate=0x14/0x13 bw=0`，`rx_retry=4530`、`missing=2232`、`tcpdiag oos` 激增；已回退为 5 ms，保留 30 ms 仅作反例记录。
- **实验 161（接收侧 TCP 段合并 / GRO，`out/perf/live161.log`）**：新增 `awdl_tcp_join.c/.h`，在 `awdl_bridge` 把同一 IPv6/TCP 流、ACK/PSH 数据、序号连续的段合并为单个更大 TCP 段（最多 16 段/32 KiB，重算 IPv6 长度与 TCP 校验和，保留最新 TCP 头/时间戳，PSH 或每轮 `rtl8822cu_dev_poll` 结束刷新），再交给 lwIP；同时把桥接队列纯 ACK 合并阈值从 `tx_count>=32` 改为 `tx_count>0`。上传 HTTP 200/落盘，49.55 s，净吞吐仍 **1.92 MB/s**，开窗 64%/`open_MBps=3.00`；但主机侧效果显著：`tx` 32,412→**3,526**、`tx_coal=142`、`tcpdiag rx_segs` 58,722→**6,550**、`bridge_us` 4.06→1.53 s、`poll_us` 5.21→2.40 s、`tap_us` 2.15→0.38 s；`brx join_segs=68,861 join_pkts=6,865 join_joined=61,996 join_direct=39 join_closed=24 join_full=727 join_forced=6,114`（平均 ~10 段/合并段），`rxagg ppdus=20,453→7,725 maxrun=42`（平均 MPDU/PPDU 约 2.2→5），`rx_phy data_ppdu_mpdu` 高档位显著增加。代价：`rx_retry=2,884`、`rxreorder timeouts=113 missing=237 late=163`、`tcpdiag oos=266 dup=42`；`tcpwnd avg=978,668`（窗口仍空闲）。结论：**减少 ACK 帧与增大 A-MPDU 聚合本身没有提高端到端吞吐**，瓶颈转到 iPhone 发送节奏/TCP ACK 时序（`[awdl] ackgen_avg_us=9,105`、`wait_avg_us=3,986`、`ack2rx_avg_us=5,874`；延迟 ACK 等第二个合并段才回 ACK）；下一次对照实验 162 验证 `--ack-now`（每个合并段立即 ACK）能否缩短 ACK 周期。
- **实验 162（`--ack-now`，`out/perf/live162.log`）**：上传只收到 5,669,839 B 后对端关闭（`/Upload -> HTTP 400 elapsed_ms=7350`、`storage commit=0`，正式文件未发布），随后异步 TX URB 环在一次完成错误后卡死（`send_packet bulk-OUT ep 0x05/0x09 async submit failed` 持续打印，`txstats submitted=2187 failed=1`、`mif_tx` 冻结），mDNS/ADDBA 发不出去，iPhone 关闭并重开共享界面后看不到设备。根因是 32 槽异步 URB 环无完成超时/回收路径，不是 iPhone；`--ack-now` 也未能证明收益。
- **实验 163（恢复同步 TX + 保留 TCP 合并，`out/perf/live163.log`）**：撤回异步 URB 环和 `--ack-now`，`tx_async` 回到 250 ms 上限的同步 bulk-OUT + `clear_halt` 恢复；修复 9 位 RX rate 日志。87,820,487 B 完整上传，`/Upload -> HTTP 200 read=87817273 elapsed_ms=51840`、`storage bytes=87820487 commit=1 rc=0`，元数据 1208 B `commit=1 rc=0`；51.84 s、净吞吐 1.69 MB/s（`total_MBps=1.83`）、`open_pct=64%`/`open_MBps=2.85`；`rx_retry=1531`、`rxreorder timeouts=75 missing=211 late=135`、`tx=3545`、`tcpdiag rx_segs=6502 oos=225`、速率 `0x119/0x117`（VHT 2SS MCS9/7）。设备发现恢复正常（`peers=1 ok=2`，`mif_tx` 正常增长），证明同步 TX+clear_halt 恢复稳定。
- **实验 164（MIF HT/VHT 对齐 OWL，`out/perf/live164.log`）**：将 80MHz MIF 的 HT TLV 从非标准 9 字节/0x016F 改为 OWL/nekodrop 标准 8 字节 `0x11EE/0x1B/0xFF,0xFF`，VHT TLV 放到帧尾并改 info `0x03800020`（不声明 RX-LDPC）。87,820,487 B 完整上传，`HTTP 200 read=87817192 elapsed_ms=52620`，`storage bytes=87820487 commit=1 rc=0`；52.62 s、`total_MBps=1.80`、`open_pct=58%`/`open_MBps=3.06`；`rx_retry=2407`、`rxreorder timeouts=147 missing=425 late=306`、`tcpdiag rx_segs=6297 oos=367`、速率 `0x119/0x118`。吞吐与重传均未改善（本次 iPhone 时隙 5/9/15 混合），说明 MIF 能力对齐不是当前 1.8 MB/s 瓶颈；下一步实验 165 将 MIF VHT Rx MCS map 限制为 2SS MCS0–7 观察能否降低重传/丢帧并释放 TCP cwnd。
- **实验 165（限制 VHT Rx MCS0–7，`out/perf/live165.log`）**：把 VHT80 Rx map 改为 `0xf0,0xff`（2SS MCS0–7），iPhone 速率降到 `0x114/0x113`（VHT2SS MCS4/3），但 `rx_retry` 升到 **7,736（24%）**、`rxreorder missing=270/timeouts=80`，上传 61.87 s、`total_MBps=1.53`/`open_MBps=2.32`，HTTP 200/`commit=1 rc=0`。降低 PHY 速率没有降低重传，反而更慢，已恢复 MCS map `0xfa,0xff`。同时 `tx_us=182s` 记录异常，推断单次 host 时钟跳变/同步 bulk-OUT 抖动，不作为结论。
- **下一步实验 166**：恢复 2SS MCS0–9，并在 lwIP 启用 `LWIP_TCP_TIMESTAMPS=1`（此前只启用 SACK，未回显时间戳；iPhone 数据段带时间戳选项，PC/Windows 侧正常回显，缺少 TS echo 会让对端 RTT/丢包恢复退化），验证能否提升 TCP 吞吐。
- **实验 166（TCP timestamps，`out/perf/live166.log`）**：恢复 VHT map `0xfa,0xff`，lwIP 启用 `LWIP_TCP_TIMESTAMPS=1`。87,820,487 B 完整上传，`/Upload HTTP 200 read=87817291 elapsed_ms=48970`、`storage bytes=87820487 commit=1 rc=0`，元数据正常；48.97 s、净吞吐 1.79 MB/s（`total_MBps=1.95`）、`open_pct=64%`/`open_MBps=3.04`；`rx_retry=2824`、`missing=449/timeouts=117`、`tcpdiag rx_segs=6140 oos=389`、`tcpwnd min=414148`、`rate=0x119/0x118`。吞吐小幅最好（48.97 s），但仍有周期性 500 ms 无数据样本（s2–s5、s15、s46、s52、s56、s58、s62），对应空口/ TCP 丢帧后的恢复停顿；`body_read_ms=48260 socket_ms=33460`（TLS/处理约 15 s）。下一步实验 167 重测 `--ack-now`（本次 TX 已改回同步带恢复，避免 exp162 异步环干扰），验证“立即回 ACK 缩短每 ACK 周期/RTT”并加入空闲率统计。
- **实验 167（`--ack-now` + idle 统计，`out/perf/live167.log`）**：上传仅 7,865,520 B 后在 13.5 s 返回 HTTP 400（`storage commit=0`，iPhone 显示“已拒绝”）；本次链路速率跌到 `0x114/0x113 bw=0`（20 MHz MCS4/3），`rx_retry=368`，`missing=200/3026`，在约 8.5 s 后不再收到数据；`idle_pct=75%`（CPU 空闲充足，排除 CPU 瓶颈）。随后板端继续出现 `bulk-OUT ep 0x05/0x09 rc=-116`，即使同步路径 + clear_halt 也无法恢复，说明该卡 TX 路径在链路异常/拒绝后可能进入 WDEV/队列卡死，不只是异步环的问题。两次 `--ack-now`（162/167）均中途失败，已撤回 `--ack-now`；另在 `RtlKestrelDevice` 补 `p.RxAtrib.physt=true` 以便后续看到 RSSI/SNR。
- **实验 168（撤回 `--ack-now` + `physt=true`，`out/perf/live168.log`，CRC `b88dfc22`）**：87,820,487 B 完整上传，`/Upload -> HTTP/1.1 200 read=87817165 elapsed_ms=40030 write_rc=0`、`storage bytes=87820487 commit=1 rc=0`、元数据 1208 B `commit=1 rc=0`，HTTP/TLS `peer close_notify`；40.03 s，净吞吐 **2.39 MB/s**（`total_MBps=2.39`），开窗 27.67 s（69%）/`open_MBps=3.47`，目前最佳完整上传。RSSI 有效：`rssi_cnt=31625 avg_raw=56 range 8..67 avg_dbm=-54`、`snr_cnt=31617 avg_raw=68 range 16..84`；`rate=0x119/0x117`（VHT2SS MCS9/7）；`rx_retry=1437`、`missing=225/timeouts=72`、`tcpdiag rx_segs=6523 oos=164 dup=36`、`tx=3475`、`txstats submitted=4517 failed=0`。**关键观察**：`idle_pct=36%`，单核 40 s 内忙约 25.6 s；`body_read_ms=39380`、`socket_ms=24990`，差值约 14.4 s 在 TLS 解密/记录处理（软件 AES-256-GCM，`-Os`）；异步 SD `fwrite_us=11.59 s`（87.8 MB ≈7.6 MB/s 写卡上限，单独线程）；开窗内 CPU 多数时间接近饱和，判断 3.5 MB/s 开窗平台的主因是主机单核 TLS/协议/写卡算力，而非 802.11 速率（RSSI -54 dBm，MCS9）。下一步实验 169：优化 mbedTLS GCM（8-bit GHASH + 直接 AES 路径、mbedTLS `-O2`、优先 AES-128-GCM）、加入线程/每 500 ms CPU 占用统计；另记录到 exp169 空闲 385 s（附近非 iPhone AWDL peer 触发切到 149/80 后）MGMT bulk-OUT 在约 1757 次提交后全部 `-116`（`clear_halt` 无效），疑似 mgmt 页池未回收，需后续加 TX 页释放/恢复处理。
- **实验 169/169b（mbedTLS GCM 优化 + CPU 统计，`out/perf/live169b.log`，CRC `3ea87bd8`）**：GCM 自测通过，TLS 成功优先协商 **AES-128-GCM-SHA256**；本次 CPU 空闲 **89%**，线程统计（102 s）：`airdropd 2.87 s`、`tcpip 0.09 s`、`drop_sd 0.31 s`、8 个 RX worker 合计约 7.5 s；`body_read_ms=102370 / socket_ms=101990`，TLS 解密/处理仅约 **0.38 s**（4.8 MB），说明上一轮定位的 CPU/GCM 瓶颈已解除。但无线侧异常：`rx_retry=1765/1875`（约 95%）、`rxreorder missing=588/timeouts=401`、`tcpdiag oos=328`、`data_ppdu_mpdu` 几乎全是 1 MPDU，速率 `0x100/0x113 bw=0`，102.45 s 仅收到 4.83 MB 后板端 5 s recv 超时回 HTTP 400（`commit=0`）；本次环境中额外出现另一个 AWDL peer `ba:10:c8:2f:4e:27`（ch6/ch149，2 slots，exp168 没有），需排除共道干扰/iPhone 发射状态，并给 lwIP 延迟 ACK 加快速刷新避免低 cwnd 下等 250 ms。随后用户再次点击发送，板端能收到 mDNS query 但 MGMT bulk-OUT `ep 0x05` 在累计约 1464 次 MIF 后持续 `-116`（与 exp169 空闲约 1557 次后卡死一致，疑似 MGMT 页池/队列未回收），mDNS 应答发不出去，iPhone 显示“等待中”。实验 170 将 MIF 限速到 2 次/s（原空闲 4/s、peer 开窗约 10/s）以降低 MGMT 队列消耗；刷机时 VirtualBox OHCI `0000:00:06.0` 再次 hang（`ohci-pci ... bad entry`），需先运行 `sudo scripts/recover-usb.sh` 恢复串口。
- **实验 170（MIF 限速 2/s，`out/perf/live170.log`，CRC `9e2eb35b`）**：87,820,487 B 完整上传成功：`/Upload -> HTTP/1.1 200 read=87817183 elapsed_ms=322200 write_rc=0`、`storage bytes=87820487 commit=1 rc=0`、元数据 1208 B `commit=1 rc=0`。但前 **291 s** 仅收到 12.6 MB（约 0.043 MB/s，`rx_retry≈94%`、单 MPDU/低速率），随后约 31 s 内快速收完 71 MB（约 2.3 MB/s，净总量 0.29 MB/s）；说明慢态并非 CPU/TLS（`idle_pct=85%`、`body_read_ms=321420 - socket_ms=313520 = 7.9 s` 含写卡等待）而是无线接收/ACK 链路状态，且本次在无板端干预下自行恢复。`rxagg frames=39239 ppdus=14636 maxrun=37 amsdu=29816`，`rxphy data_ppdu_mpdu=4042,789,262,192,190,258,445,1834`、RSSI `avg_raw=58(-52dBm)`、SNR `68`；`tcpdiag rx_segs=10319 rx_bytes=84778846 oos=1040 ack_delay=6283 ack_flush=4036`；`txstats submitted=8509 failed=0`；`mif_tx=712` 未再出现 ep0x05 卡死。另注意到本次同样出现附近非 iPhone AWDL peer `8a:21:d2:86:38:c8`（2 slots ch6/149），初始慢态与 exp169b 类似，不能排除外部 AWDL 设备/共道状态；但慢态在仅 iPhone 数据帧时也已存在，仍需从板端 RX/PHY/共存侧定位。
- **实验 171（延迟 ACK 20 ms 定时 + 共存快速钉 Wi-Fi + 信道刷新不破坏 BA + 上传诊断/一次性重调，CRC `17f51a4c`）**：
  - lwIP：`TCP_TMR_INTERVAL=20 ms` 让 `tcp_fasttmr()` 及时冲刷延迟 ACK（原来单段要等 250 ms）；`TCP_SLOW_INTERVAL=500 ms` 且 `tcp_tmr()` 按 500/20 分频调用 `tcp_slowtmr()`，保持 `tcp_ticks`/RTO/MSL 语义不变。
  - 驱动共存：自动模式改为收到**任意**新数据帧就把天线授权钉到 Wi-Fi 3 s（原阈值 ≥5 帧/100 ms ≈ >50 帧/s，慢速链路永远达不到会一直共享 BT）；状态切换打印 `[wifi] BT coex -> ...`。
  - Kestrel 信道切换：新增 `HalKestrel::refresh_channel_mac()`，`SetMonitorChannel` 只刷新 `WMAC_RFMOD/TX_SUB_CARRIER`，不再重跑 `set_station_identity` 覆盖 `AcceptBlockAck` 写入的 TMA；避免活动 BA 会话期间切换/重调信道破坏硬件 ACK/BA。
  - 诊断：上传期每 5 s 打印 `[upload]`（rx/eth/tx 增量、brx/retry 比例、PPDU 1..8+ MPDU 直方图、速率/bw、coex 状态）；结束打印 `[perf] rxretry`（按 retry=1 的 data 帧统计速率/bw 分布与 mgmt/ctrl 计数）；若上传开始 3 s 后仍持续 `retry≥60%`，对当前信道做一次同频全重调并打印 `[recover] upload retry storm ...`，用于验证板端 PHY/RF 状态假说。
  - **结果（`out/perf/live171.log`）**：87,820,487 B 完整上传，`HTTP 200 read=87817279 elapsed_ms=31350`、`storage commit=1 rc=0`、元数据 1208 B 正常；净吞吐 **3.06 MB/s**（`total_MBps=3.06`、`open_pct=65%`/`open_MBps=4.64`），目前最佳。开窗 20.66 s，`rate=0x119/0x118 bw=1`（40 MHz VHT2SS MCS9/8），`rx_retry=1444/31625`（4.6%），`data_ppdu_mpdu=592,254,225,182,136,299,206,2106`，无 `[recover]` 触发。`BT coex` 在 Discover/Upload 期间为 Wi-Fi-only（`coex=0`），仅空闲 3 s 后短暂回 HW-PTA/shared；未再出现 95% 重传慢态。`tcpdiag rx_segs=6560 ... ack_delay=3564 ack_flush=2996`（20 ms 快定时明显减少 250 ms 等待）。CPU `idle_pct=38%`，线程：TLS/HTTP 线程约 7.94 s、`airdropd` 4.88 s、8 个 RX worker 合计约 3.31 s、`drop_sd` 3.43 s、`tcpip` 0.62 s；`body_read_ms=30650 - socket_ms=22440 = 8.21 s`；SD 异步 `fwrite_us=10.19 s`（约 8.6 MB/s 写卡上限，仍为下一阶段 10 MB/s 的硬约束之一）。**重复验证（`out/perf/live171b.log`）**：同一镜像再次完整上传成功，`HTTP 200 read=87817213 elapsed_ms=37840`、`storage commit=1 rc=0`，37.84 s、净吞吐 **2.53 MB/s**（`open_pct=65%`/`open_MBps=3.85`），`rx_retry=283/31469`（0.9%）、`rate=0x119/0x118 bw=1`、PPDU 8+ MPDU 2147；同样从第一段就以 VHT40 MCS9 高速运行，未出现慢态。本次 TLS/HTTP 线程 7.85 s、main 5.34 s、RX worker 4.53 s、drop_sd 6.22 s、`tcpip` 0.51 s，`idle_pct=38%`，`body_read_ms=37050 - socket_ms=27930 = 9.12 s`；SD `fwrite_us=13.55 s`（本次写卡更慢）。两次连续上传均正常，确认 exp169/170 的慢态已被 exp171 的共存/定时/刷新修正稳定消除（或至少两次不同 iPhone 随机 MAC 会话均未复现）。下一步优化 TLS/GCM 与 SD/主机路径逼近 10 MB/s。
- **实验 172（CE 硬件 AES-128-CTR 卸载尝试，`out/perf/live172.log`，CRC `478f4447`；修复 `05c5c644`）**：开启 `CONFIG_DRIVERS_CE=y`，新增 `airdrop_crypto_hw.c`（`sunxi_ce_init` + NIST AES-128-CTR KAT，`mbedtls_gcm_update` 对 ≥4 块数据先/后做软件 GHASH、AES-CTR 交给 CE；失败自动回退软件 GCM）。首版 `live172.log` 自检失败（`[ce] AES-CTR selftest run failed`，原因：`key_length` 误填 `AES_KEYSIZE_128=128`，驱动要求字节数 16），自动回退后仍完成 87,820,487 B 上传：`HTTP 200 read=87817321 elapsed_ms=31420`、`commit=1 rc=0`、3.05 MB/s，链路重传 0.6%，验证回退安全。已改为 `key_length=16` 并重打包烧录（`flash172b.log`），待验证 CE 是否可用及 CPU/吞吐收益。
- **实验 172b（CE AES-CTR 自检通过但暴露 USB 同步 bulk-IN 超时竞态，`live172b.log`/`live172c.log`，CRC `05c5c644`）**：修正 `key_length=16` 后启动打印 `[ce] AES-128-CTR ready`，TLS 使用 CE 后数据可正常解密（上传到 58.7 MB/30.6 s 后板子重启；另一轮约 25 MB/10 s 触发断言）。日志显示 `[hcd_ops_unlink_urb] not in ep->urb_list`、`usb_start_wait_urb cancel timeout ep4in`，以及 EHCI 中断 `__usb_hcd_giveback_urb -> hal_sem_post -> rt_sem_release` 断言失败（sem 指针损坏/重复 giveback）。根因指向 Melis 同步 `usb_bulk_msg` 批量 IN 8 worker 在 500 ms 超时后 `usb_unlink_urb` 的 URB/sem 生命周期竞态；该路径在 exp171 软件 GCM 时未触发超时故未暴露。实验 173：在驱动端口用异步 bulk-IN URB ring（8 个 URB 常驻 in-flight，IRQ 回调仅标记+release sem，RX 线程处理后 resubmit，停止时 kill 并等待 giveback）替换同步 bulk-in workers；保留 CE 卸载验证。
- **实验 173（CE AES-CTR 卸载 + 异步 bulk-IN URB ring，`out/perf/live173.log`，CRC `7c9d4a95`）**：`[ce] AES-128-CTR ready` 自检通过；异步 RX 环彻底消除同步 bulk-IN 超时/取消竞态，全程无 assert/PANIC/USB 错误。87,820,487 B 完整上传：`HTTP 200 read=87829507 elapsed_ms=25530`、`storage commit=1 rc=0`，25.53 s、净吞吐 **3.76 MB/s**（`open_pct=61%`/`open_MBps=6.10`），`rx_retry=195/31495`（0.6%），`rate=0x119/0x100`、PPDU 8+ MPDU 1626。CPU：TLS/HTTP 线程 5.95 s（exp171 约 7.9 s，CE 节省约 2 s）、`airdropd` 4.91 s（poll_us 2.67 s / bridge_us 2.02 s / tap_us 0.66 s）、单 RX 线程 2.90 s（原 8 worker 合计 3.3–4.5 s）、`drop_sd` 3.76 s、`tcpip` 0.61 s；`idle_pct=31%`，`body_read_ms=24770 - socket_ms=15500 = 9.27 s`（含 CE 阻塞等待），SD `fwrite_us=9.44 s`（约 9.3 MB/s 写卡）。性能提升来自 CE 释放 CPU + 异步 RX 环去掉了每包创建 URB/sem 的开销；下一步优化 SD/HTTP 拷贝与 GHASH。
- **实验 174（POSIX fd 写卡 + HTTP 16 KiB 读块，`out/perf/live174.log`，CRC `d2eecc0e`）**：完整上传 `HTTP 200 read=87829352 elapsed_ms=33060`、`commit=1 rc=0`，33.06 s / 2.92 MB/s（`open_pct=58%`/`open_MBps=4.97`）。本次链路处于较低速率（`rate=0x116/0x117`，`rx_retry=4137/31784=13%`），但未进入 95% 慢态；TLS/HTTP 线程 5.84 s（较 exp173 5.95 s 略降）、main 5.26 s、RX 线程 4.17 s（重传/USB 包更多）、drop_sd 3.81 s（基本不变），`fwrite_us=9.93 s`。说明 POSIX fd 与 16 KiB HTTP 读块未显著改变 SD 线程 CPU；瓶颈仍需从 GHASH 与 SD 大块写入/拷贝优化入手。实验 175：4-block 并行 GHASH（H^1..H^4 表，已验证与顺序 GHASH 等价）+ SD 块 256 KiB×4（总池仍 1 MiB），镜像 CRC `83e5ebbd`。
- **实验 175（4 块 GHASH + 256 KiB SD 块，`out/perf/live175.log`，CRC `83e5ebbd`）**：完整上传 `HTTP 200 read=87817258 elapsed_ms=27920`、`commit=1 rc=0`，27.92 s / 3.45 MB/s（`open_pct=66%`/`open_MBps=5.19`）；本次链路 MCS6/7、`rx_retry=4494`。TLS 线程 CPU 6.49 s（高于 exp173/174 的 5.84–5.95 s），4-block GHASH 因 RISC-V 寄存器压力/表扩大反而回退；SD 256 KiB×4 写卡 `fwrite_us=9.99 s`、drop_sd 3.92 s 无改善，均已回退。
- **实验 176（GCM 分项计时 + CE 直传输入缓冲，`out/perf/live176.log`，CRC `1d4d3077`）**：恢复顺序 GHASH 与 128 KiB×8 SD 块；`[perf] gcrypto ghash_ms=2822 ce_ms=3603 sw_ms=4 ce_bytes=87822992 updates=6042`：88 MB TLS 记录中 GHASH 占 TLS 线程 CPU 约 **2.82 s**，CE 阻塞等待 3.60 s（约 24 MB/s 端到端记录吞吐），TLS 线程总 CPU 6.16 s、`body_read_ms-socket_ms=7.0 s`；main 5.18 s、RX 4.23 s（本次 USB 包/重传较多）、tcpip 0.59 s。CE 直传仅当输入 4 字节对齐生效，而 mbedTLS `ssl->in_msg = in_buf + 21` 通常 1 mod 4 对齐，故未命中。
- **实验 177（drop_sd 优先级 21→23，`out/perf/live177.log`，CRC `68b5300c`）**：完整上传 `HTTP 200 read=87817209 elapsed_ms=26310`、`commit=1 rc=0`，26.31 s / 3.67 MB/s（本次链路 MCS6/7、`rx_retry=3072`、`open_pct=58%`/`open_MBps=6.23`）。TLS 线程 CPU 5.93 s、main 5.29 s、RX 3.51 s、drop_sd 3.42 s、tcpip 0.61 s；`body_read_ms=19090`、`socket_ms=13470`、`feed_ms=7180`（TLS 线程在 SD 队列满时等待排空约 7 s，SD `fwrite_us=12.32 s`），`body_read_ms-socket_ms=5.62 s`。降低 drop_sd 优先级让 SD 慢写不再抢占 TLS/RX，但卡忙 busy-wait CPU（约 3.4 s）仍在其它线程阻塞时占用；gcrypto 计时遇系统时钟跳变出现一次 64 位回绕（下轮加保护）。
- **实验 178（lwIP PBUF_POOL 16 KiB×24 + 计时保护，`out/perf/live178.log` 待测，CRC `5c77d5f2`）**：原 lwIP 默认 PBUF 池约 1516 B×16，AWDL 合并后的 8–16 KiB 帧需 6–20 个 pbuf 串联并逐段拷贝；改为 `PBUF_POOL_BUFSIZE=16384`、`PBUF_POOL_SIZE=24`，使每帧 1–2 个 pbuf，降低 bridge/tcpip CPU；同时 gcrypto 对 ktime 差值做非负/上限保护。另记录 `ssl->in_msg = in_buf + 21`（1 mod 4），CE 直传输入优化多数未命中；`[perf] gcrypto`（exp176 有效样本）显示 GHASH 2.82 s、CE 等待 3.60 s。
- **实验 179（回退 PBUF 池 + 保留 gcrypto 计时保护，`out/perf/live179.log`，CRC `d653ad3e`）**：上传恢复稳定，完整上传 `HTTP 200 read=87829453 elapsed_ms=33200`、`commit=1 rc=0`，33.2 s / 2.65 MB/s（perf `total_MBps=2.91 open_MBps=4.59 open_pct=63`，`rx_retry=1986/32053`=6.2%，链路开窗偏低且 `seq_gap=1126`）。TLS 线程 CPU 6.16 s、main 5.48 s、RX 5.18 s、drop_sd 3.09 s、tcpip 0.61 s；`gcrypto ghash_ms=2186 ce_ms=2705 sw_ms=4 updates=6036`；`body_read_ms=27080 socket_ms=21760 feed_ms=6090`（TLS 在 SD 队列满时阻塞 6.1 s），storage `fwrite_us=14.25 s`（约 6.2 MB/s SD 写墙钟）。说明 exp178 崩溃确为 PBUF 池改动，回退后无异常。
- **实验 180（CE 异步 start/finish 与 GHASH 重叠，`out/perf/live180.log`，CRC `8b611ae9`）**：CE 驱动（`ce_common.c`）原本在 `CE_NO_IRQ` 下于 `do_aes_crypto()` 内忙等 `hal_ce_wait_finish()`，解密时 GHASH 与 CE 完全串行。新增最小 `do_aes_crypto_start()/do_aes_crypto_finish()` 拆分接口；`airdrop_crypto_hw.c` 新增 `airdrop_ce_aes_ctr128_begin()/finish()`（互斥锁内单飞）；GCM 解密先启动 CE CTR（调用前完成对齐源拷贝），随后 CPU 对密文执行 GHASH，最后等待 CE 完成并拷贝明文；加密与自检路径仍同步。**结果**：完整上传 `HTTP 200 read=87829468 elapsed_ms=23650`、`storage bytes=87820487 commit=1 rc=0`，23.65 s、主文件净吞吐 **3.71 MB/s**（perf `total_MBps=4.10`，开窗 `open_pct=56%`/`open_MBps=7.20`），为目前完整上传最短耗时。本次链路 `rate=0x119/0x118`、`rx_retry=1465/31899`（4.6%）、`seq_gap=139`、无 USB 错误/assert。TLS 线程 CPU 4.87 s（较 exp179 6.16 s 降 1.29 s）、main 5.06 s、RX 3.20 s、drop_sd 3.57 s、tcpip 0.65 s、idle_pct=29%；`gcrypto ghash_ms=2205 ce_ms=1598 sw_ms=4 ce_bytes=87823088 updates=6041`（ce_ms 仅计非重叠的 begin/finish 拷贝与启停）。`body_read_ms=15520 socket_ms=11300 feed_ms=8090`，说明 TLS 加速后主要阻塞在 SD 队列：storage `fwrite_us=13.69 s`（约 6.4 MB/s）、`max_us=343 ms`、`fat_sectors=171708`，SD 写墙钟成为下一阶段 10 MB/s 的主瓶颈；main `poll_us=2.93 s`/`bridge_us=2.06 s` 仍可优化。
- **实验 181（A-MSDU 子帧零拷贝解析 + 跳过每段 TCP 校验和验证 + 校验和展开，CRC `23cad200`）失败并回退**：/Upload TLS 握手阶段板子再次在 `mbedtls_mpi_exp_mod -> rt_calloc -> __internal_malloc`（slab `z_freechunk->c_next`）触发 `EXC_LOAD_PAGE_FAULT`，随后异常 CLI 重入 panic；与 exp178 崩溃位置一致。未拿到上传性能数据，已完整回退 `awdl_bridge/awdl_tcp_join` 改动以恢复稳定基线；堆损坏根因仍待定位。
- **实验 182（恢复镜像，CRC `97492797`，与 exp180 源码等价，`out/perf/live182.log`）**：完整上传 `HTTP 200 read=87829518 elapsed_ms=26530`、`commit=1 rc=0`，26.53 s / 主文件 3.31 MB/s（perf `total_MBps=3.66`，开窗 58% / 6.23 MB/s）；TLS CPU 4.87 s、main 5.22 s、RX 3.68 s、drop_sd 3.44 s，`gcrypto ghash_ms=2408 ce_ms=1703`，SD `fwrite_us=12.68 s`。确认回退后恢复稳定，但也说明 exp178/181 的堆损坏不能简单归因于单一接收路径改动。
- **实验 183（寄存器内 GHASH 多块处理，`out/perf/live183.log`，CRC `8c4c4458`）**：`gcm_ghash_blocks()` 将 128 位 GHASH 累加器保存在两个 64 位寄存器中连续处理整段记录，去掉每 16 字节块的 `ctx->buf` 往返存储和 `gcm_mult()` 函数调用，保持原字节表算法不变（宿主机随机向量已对比旧实现一致）。完整上传 `HTTP 200 read=87817210 elapsed_ms=24060`、`storage bytes=87820487 commit=1 rc=0`，24.06 s / 主文件 3.65 MB/s（perf `total_MBps=4.04`，开窗 `open_pct=60%`/`open_MBps=6.71`），链路 `rx_retry=1763/32098`（5.5%）、`seq_gap=115`/`seq_ooo=58`、无异常。`ghash_ms=2010`（exp182 2408、exp180 2205，降约 17%），`ce_ms=1610`，TLS 线程 CPU 4.67 s（exp180/182 4.87 s）、main 4.94 s、RX 3.32 s、drop_sd 3.17 s、tcpip 0.59 s、idle 33%。`body_read_ms=15650 socket_ms=11550 feed_ms=8380`，SD `fwrite_us=14.07 s`（读循环+TLS 仅 15.65 s，SD 写墙钟 14.07 s，1 MiB 队列仍使 TLS 等待 `feed_ms` 8.38 s）。下一步实验 184：把异步 SD 池从 128 KiB×8=1 MiB 扩到 128 KiB×24=3 MiB，吸收 AWDL 开窗突发、减少 TLS feed 阻塞。
- **实验 184（异步 SD 池 128 KiB×24=3 MiB，`out/perf/live184.log`，CRC `fba21d89`）**：完整上传 `HTTP 200 read=87817244 elapsed_ms=21600`、`storage bytes=87820487 commit=1 rc=0`，**21.60 s / 主文件净吞吐 4.07 MB/s**（perf `total_MBps=4.50`，开窗 `open_pct=67%`/`open_MBps=6.65`），目前完整上传最短耗时。`body_read_ms=19050 socket_ms=14500 feed_ms=2550`（exp183 feed_ms 8380，降 70%），storage `fwrite_us=16.56 s`、`max_us=524 ms`、`drain_us=66.8 ms`，`fat_sectors=171707`。链路 `rx_retry=1719/32032`（5.4%）、`seq_gap=286`/`seq_ooo=185`、无异常。CPU：TLS 4.69 s（`ghash_ms=2191`、`ce_ms=1809`）、main 5.08 s、RX 3.55 s、drop_sd 3.31 s、tcpip 0.45 s、idle 23%。3 MiB 队列有效吸收开窗突发；`feed_ms` 仍余 2.55 s，下一步实验 185 扩到 6 MiB 并观察结束排空与内存占用。
- **实验 185（异步 SD 池 128 KiB×48=6 MiB，CRC `43d3e111`）失败并回退**：启动 `[storage] async SD: 48 x 128 KiB` 正常，但上传在 `/Ask -> 200` 后的 `/Upload` TLS 握手阶段再次在 `mbedtls_mpi_exp_mod -> rt_calloc -> __internal_malloc`（slab zone index 32、`z_freechunk->c_next` 空指针）触发 `EXC_LOAD_PAGE_FAULT`，异常 CLI 重入 panic；同 exp178/181 崩溃位置一致。已回退 `SD_BLOCKS` 到 24（exp184 稳定配置）重建等价恢复镜像；当前判断该崩溃是随堆布局/分配历史触发的既有 slab 堆损坏问题，后续需用调试手段定位被破坏的 576 B 槽来源。
- **实验 186（恢复镜像 CRC `e4654585`，24 块 SD 池，`out/perf/live186.log`）**：完整上传 `HTTP 200 read=87817225 elapsed_ms=31240`、`commit=1 rc=0`，31.24 s / 主文件 2.81 MB/s（perf `total_MBps=3.06`，开窗 58%/5.21 MB/s，本轮 `rx_retry=3442/31701`=10.9%）；`body_read_ms=30530 socket_ms=26320 feed_ms=660`，SD 池 3 MiB 仍将队列阻塞压到 0.66 s；TLS 4.84 s、main 5.43 s、RX 4.30 s、drop_sd 3.32 s。确认回退后功能正常，链路速率波动导致耗时波动。
- **实验 187/188（TCP 合并校验和优化 + 8852C RX BW 3-bit 解析修复 + D1s TX MCS9，`out/perf/live188.log`，CRC `5ad7e35f`）**：合并了原 exp187 的小改动（`awdl_tcp_join` 跳过每段输入 TCP 校验和验证；链路 CRC/ICV 与 TLS 仍校验完整性，合并输出继续重算校验和；校验和循环 4×16-bit 展开）。同时修正 8852C RX 描述符带宽字段：硬件使用 3-bit `AX_RXD_BW_v1`（`dword1[31:29]`），旧代码按 2-bit 读取把 80MHz（编码 2）误报为 `bw=1`（40MHz）；因此此前日志中的 `bw=1` 实际就是 80MHz，旧文档中“VHT40/40MHz”判断需据此修正。另将 D1s 发送 data MCS 默认 7→9（仅影响 D1s→iPhone ACK/桥接 TX）。完整上传 `HTTP 200 read=87829588 elapsed_ms=34490`、`storage bytes=87820487 commit=1 rc=0`，34.49 s / 主文件 2.55 MB/s（perf `total_MBps=2.77`，开窗 `open_pct=58%`/`open_MBps=4.71`）；修正后 `rxretry` 显示 `bw=0,0,31338,0`（全部 80MHz），`rate=0x119/0x118`（VHT2SS MCS9/8）、`rx_retry=1225/31338`（3.9%）。CPU：TLS 4.52 s（`ghash_ms=1941`、`ce_ms=1630`）、main 4.87 s（`bridge_us=1474 ms`，较 exp184 2002 ms 降约 26%）、RX 3.97 s、drop_sd 3.46 s、tcpip 0.72 s、idle 51%；`body_read_ms=29170 socket_ms=25230 feed_ms=5280`，SD `fwrite_us=13.62 s`。本次 iPhone 发送速率已是 80MHz MCS9/8，耗时波动来自 AWDL 占空比/开窗供数而非 PHY MCS；VHT Rx MCS map 只能声明 MCS0-7/0-8/0-9 范围，接收端无法强制单个 MCS9。
- **实验 189（lwIP 接收窗口 1 MiB→2 MiB，`TCP_RCV_SCALE 4→5`，`out/perf/live189.log`，CRC `4eda8d2e`）**：`HTTP 200 read=87830847 elapsed_ms=22580`、`storage bytes=87820487 commit=1 rc=0`，22.58 s / 主文件 **3.89 MB/s**（perf `total_MBps=4.32`，开窗 `open_pct=62%`/`open_MBps=6.94`），`rx_retry=1813/32025`。关键改善：`tcpwnd avg=1762567 min=940193 max=2044000`（exp188 avg 602274 / min 30），接收窗口不再被 TLS/SD 短暂阻塞压到近零；`body_read_ms=20630 socket_ms=16580 feed_ms=1900`（exp188 feed 5280）。CPU：TLS 4.44 s（`ghash_ms=2090`、`ce_ms=1754`）、main 4.30 s（`bridge_us=1428 ms`）、RX 3.55 s、drop_sd 3.40 s、tcpip 0.53 s、idle 30%；SD `fwrite_us=15.41 s`。确认增大 TCP 接收窗口有效平滑开窗突发。
- **实验 190（A-MSDU 子帧零拷贝解析 + `awdl_tcp_join_offer_parts()`，`out/perf/live190.log`，CRC `b5b119a0`）**：在 exp189（含 exp187 校验和优化）基础上，重新启用 `parse_awdl_payload_parts()` 直接传递 14B Ethernet 头与 IPv6 body 指针，省去每个 A-MSDU 子帧先拷到静态 `eth` 缓冲的完整拷贝（此前 exp181 尝试时被 TLS 握手崩溃打断，本次在稳定基线重新验证通过）。完整上传 `HTTP 200 read=87817353 elapsed_ms=21980`、`storage bytes=87820487 commit=1 rc=0`，**21.98 s / 主文件 3.99 MB/s**（perf `total_MBps=4.49`，开窗 `open_pct=71%`/`open_MBps=6.27`），`rx_retry=726/32496`（2.2%）、`rate=0x119/0x114 bw=2`（80MHz VHT2SS MCS9/4）。CPU：main 3.94 s（`poll_us=1968 ms`、`bridge_us=1162 ms`，exp189 1428 ms/exp184 2002 ms；`tap_us=707 ms`）、TLS 4.67 s（`ghash_ms=2102`、`ce_ms=1500`）、RX 2.98 s、drop_sd 3.50 s、tcpip 0.67 s、idle 30%；`tcpwnd avg=1735127 min=746676`，`body_read_ms=19160 socket_ms=15220 feed_ms=2790`，SD `fwrite_us=14.93 s`。无异常，保留零拷贝解析与校验和优化。
- **实验 191（lwIP `PBUF_POOL_BUFSIZE` 8 KiB，`out/perf/live191.log`，CRC `e1eb86b6`）**：将默认约 1.5 KiB pbuf 池块改为 8 KiB（仍低于 Melis 16 KiB slab 大块阈值，避免 exp178 的 page allocator 路径），使 15–24 KiB 合并帧只需 2–3 个 pbuf。完整上传 `HTTP 200 read=87817215 elapsed_ms=21430`、`storage bytes=87820487 commit=1 rc=0`，**21.43 s / 主文件 4.10 MB/s**（perf `total_MBps=4.54`，开窗 `open_pct=60%`/`open_MBps=7.49`），`rx_retry=1795/31955`（5.6%）、`rate=0x118/0x119 bw=2`（80MHz VHT2SS MCS8/9）。CPU：TLS 4.79 s（`ghash_ms=2116`、`ce_ms=1606`）、main 4.00 s（`poll_us=2111 ms`、`bridge_us=1191 ms`、`tap_us=710 ms`）、RX 3.18 s、drop_sd 3.26 s、tcpip 0.62 s、idle 28%；`tcpwnd avg=1795692 min=910168`，`body_read_ms=20080 socket_ms=15900 feed_ms=1210`，SD `fwrite_us=14.75 s`。pbuf 8 KiB 未显著改变任务 CPU，但无回归且开窗吞吐最高；保留并进入下一步 TCP 窗口更新时间阈值调整。
- **实验 192（`TCP_WND_UPDATE_THRESHOLD=TCP_MSS*16`，CRC `30e498a0`，`out/perf/live192.log`）失败并回退**：将窗口更新时间阈值从 `TCP_WND/4` 改为约 16 MSS、想更早发窗口更新 ACK；上板后在 `/Upload` TLS 握手阶段触发 `EXC_LOAD_PAGE_FAULT`，回溯 `__internal_malloc -> rt_malloc -> rt_calloc -> _calloc_r -> mbedtls_mpi_grow`，仍是 slab 堆损坏（与 exp178/181/185 同位置），上传未完成。已把 SDK `lwipopts.h` 回退到实验 191 配置。
- **实验 193（A-MSDU 零拷贝 custom pbuf，CRC `dd7ba30a`，`out/perf/live193.log`）无收益并回退**：用 24×32 KiB 静态池把 join 帧以 `pbuf_alloced_custom` 交给 lwIP，去掉 `bridge_emit_eth()` 的 `pbuf_take` 拷贝；完整上传 22.67 s / 主文件 3.87 MB/s（perf 4.32，开窗 64%/6.67 MB/s），main 4.17 s、TLS 4.53 s、RX 3.37 s，`bridge_us=1242 ms`，与 exp191 持平/略退化，且无带宽收益，已回退。
- **实验 194（mbedTLS 输入缓冲对齐，CRC `98e0deb4`，`out/perf/live194.log`）**：`ssl->in_buf` 偏移 3 字节使 `ssl->in_msg`（in_buf+13）4 字节对齐，CE AES-CTR 直接用 TLS 输入缓冲而不再拷入 `ce_src_buf`；`gcrypto ce_ms` 1.619→1.017 s、TLS 线程 CPU 4.53→3.78 s。上传 24.58 s / 主文件 3.57 MB/s（本轮链路开窗 62%、`open_MBps=6.32`、`rx_retry=1335` 偏慢），端到端被链路波动掩盖；保留（CPU 实测收益明确）。
- **实验 195（TLS 零拷贝读 + 固定槽 RX 环，CRC `31373d83`，`out/perf/live195.log`）**：新增 `mbedtls_ssl_read_ptr()` 返回 `in_buf` 内解密记录指针（调用方消费后才推进下一条），`opendrop_server` 上传循环直接解析该指针，省掉 88 MB `mbedtls_ssl_read` 拷贝；`MelisRxRing` 改为 128×16 KiB 固定槽，`rtl8852cu_dev_poll`/`rtl8822cu_dev_poll` 用 `peek/consume` 零拷贝出队（8822CU 兼容同步更新，宿主 `test_melis_rx_ring` 通过），省掉 97 MB 整帧出队拷贝。完整上传 `HTTP 200 read=87829469 elapsed_ms=19860`、`storage bytes=87820487 commit=1 rc=0`，**19.86 s / 主文件 4.42 MB/s**（perf `total_MBps=4.95`，开窗 `open_pct=58%`/`open_MBps=8.47`），`rx_retry=476/32309`（1.5%）、`feed_ms=2250`；CPU：TLS 4.03 s（`ghash_ms=2117`/`ce_ms=1086`，exp191 4.79/2.116/1.606）、main 3.24 s（`poll_us=1749 ms`、`bridge_us=1177 ms`、`tap_us=693 ms`，exp191 4.00/2111/1191/710）、RX 2.54 s（exp191 3.18）、drop_sd 3.31 s、tcpip 0.70 s、idle 33%；`tcpwnd avg=1.72 MB min=680 KB`，SD `fwrite_us=14.14 s`。三项 CPU 优化合计减少约 2.2 s 任务 CPU，**新最佳**；保留并更新 SDK 补丁至实验 195。
- **实验 196（异步 SD 块对齐 + 128 KiB 传输，CRC `0231b8ad`，`out/perf/live196.log`）**：将异步 SD 缓冲池 `struct sd_block` 的 128 KiB 数据区按 64 B 对齐（池分配多留 63 B 并对齐指针），使 SD 驱动 `HAL_SDC_Request` 的地址/长度对齐检查通过、直接 IDMA 传输，不再每块经 `host->align_dma_buf` 反弹拷贝；同时 `CONFIG_SDC_DMA_BUF_SIZE` 64→128 KiB，`sunxi_sdmmc_read/write` 改用 `<= SDXC_MAX_TRANS_LEN` 使 128 KiB 请求一次完成。完整上传 `HTTP 200 read=87817244 elapsed_ms=19920`、`storage bytes=87820487 commit=1 rc=0`，19.92 s / 主文件 4.41 MB/s（perf `total_MBps=4.94`，开窗 60% / 8.14 MB/s）；本轮 `rx_retry=1394` 高于 exp195 的 476，端到端耗时基本持平。SD 分项实测明确改善：`fwrite_us=14.14→10.35 s`（约 8.5 MB/s）、`drop_sd` CPU `3.31→1.90 s`、TLS `feed_ms=2250→1080`、`drain_us=135 ms`；保留并提交 SDK 源码 `7f6b6f57`。
- **实验 197（USB bulk-OUT 异步 URB 环，CRC `65bd6021`，`out/perf/live197.log`）**：`rtl8852cu_usb_wifi_bulk_out_async()` 在 Wi-Fi bulk-OUT 上建立 16 槽 × 8 KiB 可重用 URB/对齐缓冲环；`MelisTransport::tx_async()` 提交前回收完成槽（`WIFI_TX_FREE/INFLIGHT/DONE` 原子状态），完成错误累计并使下一轮取消同端点未完成 URB + `clear_halt` 恢复；若环满则 1 ms 延迟+回收、250 ms 超时标记 wedge，避免重复实验 159/162 的无回收队列填满。`txstats` 通过 `rtl8852cu_usb_wifi_tx_ring_stats()` 报告 in-flight 与完成失败。完整上传 `HTTP 200 read=87830951 elapsed_ms=21560`、`storage bytes=87820487 commit=1 rc=0`，21.56 s / 主文件 4.07 MB/s（perf `total_MBps=4.56`，open 58% / 7.80 MB/s、`rx_retry=1392/32295`）。本路径收益：`tx_us=612.9→234.6 ms`、`tap_us=687.4→302.2 ms`（`tx=3018`、`tx_batches=2943`、`tx_drop=0`、`txstats submitted=3560 failed=0 inflight=0`），主线程 ACK 提交耗时降约 56–62%，无提交失败/恢复日志；本轮总时长受 AWDL 链路波动主导（TLS 3.94 s、main 3.35 s、RX 2.47 s、drop_sd 2.37 s、idle 43%），保留。
- **实验 198（异步 SD 256 KiB 块，CRC `cb829843`，`out/perf/live198.log`）**：保持 3 MiB 池改为 `SD_BLOCKS=12`、`STORAGE_BUFFER_SIZE=256 KiB`，并把 `CONFIG_SDC_DMA_BUF_SIZE` 128→256 KiB（`SDXC_MAX_TRANS_LEN` 随之 256 KiB），半倍减少应用/FatFs/SD 请求次数；缓冲仍 64 B 对齐直接 IDMA。启动确认 `[storage] async SD: 12 x 256 KiB`。完整上传 `HTTP 200 read=87817241 elapsed_ms=22680`、`storage bytes=87820487 commit=1 rc=0`，22.68 s / 主文件 3.88 MB/s（perf `total_MBps=4.33`，本轮 open 62% / `open_MBps=6.96` 偏低）。SD 分项继续改善：`fwrite_us=11.02→9.21 s`（约 9.5 MB/s）、`drop_sd` CPU `2.37→1.40 s`、`fwrite calls=336`（原 671）、`fat_writes=562`（原 897）、`feed_ms=1250`、`drain_us=177 ms`；保留并提交 SDK 源码。
- **实验 199（跳过 lwIP 入站 TCP 校验和二次校验，CRC `d3eb78ac`，`out/perf/live199.log`）**：`awdl_tcp_join_finish()` 已写入有效合并 TCP 校验和，且 AWDL Wi-Fi FCS/硬件 BA 与 TLS 记录 MAC 已保护完整性；在 `lwipopts.h` 的非硬件校验和分支显式定义 `CHECKSUM_CHECK_TCP=0`，只跳过 lwIP `tcp_input()` 对合并后约 88 MB 载荷的第二次校验和扫描（出站校验和生成不变）。完整上传 `HTTP 200 read=87830891 elapsed_ms=21430`、`storage bytes=87820487 commit=1 rc=0`，21.43 s / 主文件 4.10 MB/s（perf `total_MBps=4.55`，open 58% / `open_MBps=7.75`，`rx_retry=2007/32009`）。关键收益：`tcpip` 线程 CPU `730→420 ms`（-42%）；TLS 3.72 s、main 3.43 s、RX 3.13 s、drop_sd 1.27 s、idle 46%，`body_read_ms=19450 socket_ms=16490 feed_ms=1970`、SD `fwrite_us=9.79 s`。端到端受本轮链路重传波动影响，校验和跳过收益明确并保留。
- **实验 200（对齐 FCM36/RW610 参考 MIF 字段，CRC `765375c0`，`out/perf/live200.log`）**：分析 `zoeysenf/wireless-disk-fcm363` 分支 `feature/fcm363x-rw610-r2` 后确认其核心 AWDL 调度与 D1s 同源，主要可移植差异是 MIF：参考项目 5G leaf 仍广播 16/16 当前信道、`master_channel=当前信道`、`flags=0x1800`，标准 timing 写 `remaining=down-48` 并让 `next_aw_seq/ap_alignment` 同写 counter，VHT TLV 位于 HT 与 ARPA 之间；且上传期间每个开窗 slot 都发 MIF（我们因 RTL8852CU MGMT 端点限制仍保留 2/s）。本次先只对齐 MIF 字段：移除 D1s 自定义 `slave_5g` 分支（原 15/16 槽、slot8 改信道 6、`master_channel=6`、`flags=0x1000`、特殊内嵌 chanseq），保留 VHT80 2SS 与 opclass 128、保留 2/s 节流；新增 summary `slots_avg`。完整上传 `HTTP 200 read=87817258 elapsed_ms=17760`、`storage bytes=87820487 commit=1 rc=0`，**17.76 s / 主文件 4.94 MB/s**（perf `total_MBps=5.48`，`open_pct=58%` / `open_MBps=9.44`，此前最佳 19.86 s / 4.42 MB/s）；35 个 500 ms 采样全部 `slots=9`（`slots_min=slots_max=slots_avg=9.00`，此前常在 5/9/15 间切换），`rx_retry=418/31930`（1.3%）、`tcpwnd avg=1.83 MB min=947 KB`；TLS 3.84 s、main 3.10 s（`poll_us=1487 ms`、`bridge_us=1059 ms`、`tap_us=310 ms`）、RX 2.98 s、drop_sd 1.31 s、tcpip 0.42 s、idle 37%，SD `fwrite_us=9.50 s`、`feed_ms=1110`。**新最佳**，保留。
- **实验 200 复测 / 实验 201（快 MIF）/ 实验 202（retry-storm 门槛）**：`live200b.log` 复测 24.39 s / 3.60 MB/s（slots 全 9、`rx_retry=1478`、`open_MBps=6.72`、`seq_gap=1326`）。实验 201 在上传期间解除 500 ms MIF 节流（`mif_tx` 97→308）复测 20.45 s / 4.30 MB/s、`slots_avg=9.15`（仅首段 15 槽后 9 槽）、`open_MBps=8.24`，没有提升占空比，已回退；期间一次 iPhone 重复 TLS 连接失败在重新上电后恢复。复测 `live200c.log` 在 57.3 MB 时因 1 秒仅 8 帧/8 重传触发 `[recover]` 重调信道导致 HTTP 400 卡住；实验 202 将条件改为连续 2 个采样 `calls>=64 && retry>=80%` 且上传 >=5 s 才重调一次，完整上传 `HTTP 200 read=87829470 elapsed_ms=18270`、`commit=1 rc=0`，**18.27 s / 主文件 4.81 MB/s**（perf 5.32，开窗 67% / 7.88 MB/s，`slots_avg=10.83`，`rx_retry=4078` 12.8% 仍完成，无 `[recover]`），保留稳定性修复。
- **实验 203（正文链路遥测）/ 实验 204（TX end guard 11.5 ms，均已回退）**：实验 203 临时增加 `[perf] link`（`mask_or/mask_and/mask_drops/rx_gap_max_ms/addba_rx` 与 TX/USB 计数），完整上传 `HTTP 200 read=87817193 elapsed_ms=17730`、`commit=1 rc=0`，17.73 s / 主文件 4.95 MB/s（perf 5.59，open 76%），前半 9 槽→后半 15 槽（`slots_avg=12.08`、`mask_or=0xfeff`、`mask_and=0x1e1f`、`mask_drops=1`、`rx_gap_max_ms=400`、`addba_rx=0`、`tx_fail=0`）；遥测未改变性能且无独立收益，已取消遥测提交。实验 204 仅把 TX/ACK end guard 4→11.5 ms 复测：`HTTP 200 read=87817378 elapsed_ms=20310`、`commit=1 rc=0`，20.31 s / 主文件 4.32 MB/s（perf 4.79，open 60%，`slots_avg=9.40`，`mask_and=0x0607`、`rx_retry=1911`、`rx_gap_max_ms=520`），无收益已回退。代码与 SDK 回到实验 202 状态。
- **实验 205（跨时隙零间隙唤醒，已回退）**：在实验 202 上记录 `awdl_sched_rx_slot()`，时隙变化时跳过 1 tick 等待直接进入下一轮；完整上传 `HTTP 200 read=87829383 elapsed_ms=19390`、`commit=1 rc=0`，19.39 s / 主文件 4.53 MB/s（perf 4.96，open 58% / 8.46 MB/s），`slots_avg=9.15`、`rx_retry=3150`、`wakes_s=619`，无收益已回退（代码回到实验 202）。
- **实验 206（GHASH 单块字节循环完全展开，CRC `90225771`，`out/perf/live206.log`）**：把 `gcm_ghash_blocks()` 中固定 7+8 次字节迭代改为宏展开（算法/表不变），消除 GHASH 热路径的循环分支。完整上传 `HTTP 200 read=87830902 elapsed_ms=17020`、`storage bytes=87820487 commit=1 rc=0`，**17.02 s / 主文件 5.16 MB/s**（perf `total_MBps=5.74`，开窗 68% / 8.41 MB/s），为目前最佳；`ghash_ms=1721`（实验 202 2014、实验 205 1884）、`ce_ms=926`、TLS CPU 3.40 s（实验 202 4.26 s、实验 205 3.91 s）；main 2.97 s、RX 2.37 s、drop_sd 1.39 s、tcpip 0.27 s、idle 41%，SD `fwrite_us=8.90 s`、`slots_avg=10.76`（9→15→9）、`rx_retry=1197`；日志中上传前有一次重复 `TLS handshake/setup failed`，随后握手成功。保留并提交 SDK 源码 `f79f2b38`。
- **SDK 补丁固化（按类型拆分，含实验 196–206）**：4 个小补丁（共约 106 KB，校验值见 `patches/SHA256SUMS`）：`01-melis-kernel.patch`（23.5 KB）、`02-melis-drivers.patch`（16.7 KB）、`03-lwip-mbedtls.patch`（38.7 KB，含 exp194 CE 对齐、exp195 TLS 零拷贝读、exp199 跳过入站 TCP 校验和、exp206 GHASH 循环展开）、`04-board-project.patch`（26.7 KB，含 exp198 SD 256 KiB 配置）。`scripts/apply-sdk-patch.sh` 应用补丁并从顶层仓库复制 AirDrop/驱动/devourer 源码、从 `d1s-nezha` 复制基线资产；`MARKER_NAME=rtl8852cu-sdk-exp206.applied`。SDK 最新源码提交 `f79f2b38`；已在干净 `b289fdae` worktree 验证应用成功且 696 个 SDK 变更路径与提交一致；应用后不要运行 `scripts/new-board.sh`。私钥 `airdrop_key.pem` 不入库，运行时放 SD `/mnt/airdrop/`。


### 5.31 实验 207–264：RX 方向工作区并入与 D1S→iPhone 发送 3.5 MB/s（2026-12-23/24）

- 本分支此前的 207–236 工作区改动（RX 侧零拷贝/异步 SD/CE 等；详见 `git diff` 与 `docs/07-performance.md` 既有 RX 记录）随本次提交一起固化；实验 237/238 将 TCP 发送缓冲/接收窗口设为 2 MB 级并保持 80 MHz 信道，实验 239 关闭 TX A-MPDU 的 A/B 仍受 PC 侧项链路丢包影响，不作为 D1s 发送结论。
- 实验 240–244：修复多 peer 下 TX BA 被抢占（AWDL 偏好锁定 + 唯一 TX BA 会话只给目标 peer，其他 peer 走 plain），关闭 `[diag]`/`[seqdiag]` 热路径 UART 刷屏（70 s 5327 行→0，`poll_us 4.1 s/5 s→0.18 s/5 s`）；10 MiB 上传 12.78 s / 0.82 MB/s。
- 实验 247–248：新增 lwIP TX 计数器后发现 cwnd 慢启动到 429 KB 后被 8 次 fast-retransmit 减半到 30 KB；加 cwnd floor 后 cwnd 保持 368 KB，但 `dupacks=1753/fr=26/rtos=7`，吞吐反降（0.67 MB/s）→ 说明根因是丢帧/乱序，不是 cwnd 太小。
- 实验 249：**Kestrel AX TX descriptor 补 `WD_PAGE`（dword0 bit7，data+mgmt；USB store-forward 路径）**：`dupacks 1753→365`、`fr 26→4`、`rtos 7→1`，上传 8.91 s / 1.28 MB/s。同轮新增 URB 聚合诊断，发现主循环被逐帧 `tx_notify` 提前唤醒，每 URB 仅 ~2 帧。
- 实验 250：数据帧 `tx_notify` 阈值改为 txq≥9，`awdl_bridge_poll_tap` 对 <9 帧的 TCP 数据最多等 1.5 ms（ACK/mDNS 等小帧立即发），URB 聚合达到 8.4 帧/flush、7.2 帧/URB；另加每 16 个 dupack 重传头段。但仍有 RTO 停顿（1.05 MB/s）。
- 实验 251：**修复 SD 读路径**：`fread`+stdio 小缓冲/非对齐改为 POSIX `read` + 静态 256 KiB 64B 对齐 DRAM 缓冲（命中 `fat_file_read` 的批量 `esFSYS_pread` + SD IDMA 路径）；`read_ms 4461→947`（10 MiB ≈ 11 MB/s）。上传 6.13 s / 1.71 MB/s。80 MB 修复前基线（`IMG_4274.MOV` 87,820,487 B）82.99 s / 1.06 MB/s：`read_ms 42.6 s`、`tls_wait_ms 26.5 s`、`tls_wr_ms 13.8 s`。
- 实验 252–253：`TCP_SLOW_INTERVAL` 100 ms 触发虚假 RTO（5.36 s / 1.96 MB/s 但 4 次 RTO），回退 500 ms；USB TX ring 16→32；5.86 s / 1.79 MB/s。
- 实验 254–261 逐层定位“TCP 空洞但 802.11 正常”：
  - lwIP→linkoutput 全部 TCP 校验和正确（`ckbad=0`）、TCP seq 连续（`seqgap=0/0`）、`seqdup==tcprx`；
  - `bridge_tx`（802.11 QoS 编码后）校验和仍全对（`bck=ok/0`，`bdat≈tcpdata`）；`prepare_tx_frame` 生成 `WD+MPDU` 后 `kck` 全对、顺序连续（`bseqgap/kseqgap` 仅连接切换 1 次）；
  - host QoS 序号连续（`qbad=0`）；iPhone BA 的 SSN 与 host 序号对齐（落后 1..297，均值 60，`bdeep=0`），收到的 1243 个 BA bitmap 全部连续全 1（`ba_holes=0`）——即 802.11 层没有任何丢帧/空洞；
  - 结论：帧不是损坏/漏发在 802.11 上，而是 Kestrel MAC **在 iPhone 离开 AWDL 信道时静默丢弃其内部队列中尚未发出的帧**（Kestrel CLAUDE.md 已记录此行为），主机侧看不到，TCP 出现空洞并反复 dupack，直到 RTO 才恢复。
- 实验 262：TX 窗口 end guard 4000→15000 us（start 2000 us）后，前 8.7 MB `dupacks=0/fr=0/rtos=0`，末尾仅 374 dupacks/fr=4/rtos=1；上传 5.69 s / 1.84 MB/s。但 15 ms guard 把 `openms` 占空比降至 ~36%，且 525 KB sndbuf 不够跨时隙。
- 实验 263：guard 9 ms + 2 MB sndbuf + 4096 TXQ + 64 槽 ring：9 ms 边界仍丢帧（dupacks=2061/fr=23/rtos=6），且 cwnd floor 钉在 368 KB，退化到 0.97 MB/s。
- **实验 264（当前最佳）**：guard 恢复 15 ms，USB TX ring 回 16 槽（减少目标时隙末尾 MAC 内积压），保留 `TCP_SND_BUF 2.0 MB`/`TCP_SEG_NUM 4096`/`AWDL_TXQ_SIZE 4096`。10 MiB `send10m.bin`：`/Upload header`→最后进度 **2.995 s = 3.50 MB/s**（3.34 MiB/s；到 upload end 3.67 s = 2.86 MB/s）；`tls_wait_ms=0`，dupacks=33/fr=11/rtos=1；`read_ms=789`、`tls_wr_ms=2105`（CE 0.34 s + GHASH 0.21 s + mbedTLS/lwIP 拷贝 1.56 s），瓶颈已从无线/TCP 转到发送线程串行读+TLS 拷贝。
- 实验 265（已回退）：尝试在 `opendrop_client.c` 用双 256 KiB 缓冲预读线程隐藏 SD 读，并增加 `tls_bio_ms` 计时；上传启动后触发 `rt_mutex_take` line 716 断言（疑似 64 KB 线程栈/并发 FAT 读破坏锁对象），故全部回退到实验 264 代码后提交。
- 提交：本分支 `rtl8852cu` 固化 exp207–264 代码与文档；SDK 补丁 `01-melis-kernel.patch`/`03-lwip-mbedtls.patch` 更新为 exp264 状态（`SHA256SUMS` 已更新，`apply-sdk-patch.sh` 标记 `rtl8852cu-sdk-exp264.applied`）。


### 5.32 实验 265–283：Devourer 核对、FCM363 wire-phase、TCP RTO 与 A-MPDU 64（2026-12-24）

- **exp265–267b（预读修复）**：`opendrop_client_send_path` 的预读回调必须把 `&fc.pf`（而非 `&fc`）传给 `pf_read_cb`；修正 `p->mu` 偏移后 `rt_mutex_take` 断言消失。保留双 256 KiB 64B 对齐缓冲 + 256 KiB 栈预读线程（`read_ms≈0.18–0.36 s/10 MiB`）；exp267b 10 MiB `send10m.bin`：`/Upload header 7.184 → last progress 10.632`（3.448 s / 3.04 MB/s），upload end 11.76 s。
- **启动修复 exp269b**：未定义 `RT_LWIP_ETHTHREAD_MBOX_SIZE` 时 legacy lwIP `ethernetif.c` 选择硬编码 512 B `etx` 栈；在 `rtconfig.h` 增加 `#define RT_LWIP_ETHTHREAD_MBOX_SIZE 64`（强制 2048 B 栈）。80 MB `IMG_4274.MOV`（87,820,487 B）从 exp251b 82.99 s / 1.06 MB/s 改善到 51.25 s / 1.71 MB/s（header 3.814 → last progress 54.392，upload end 55.060）。
- **exp268/270/271（均回退）**：旧 QoS 序号复用（1.24 MB/s，`ba_holes=412`）、14 MB/s 主机 pace、关闭 `--tx-ampdu` 均在 2.5–5 MB 中止（`errno=113`），无收益；用户要求保留硬件 A-MPDU/BA。
- **exp272–275（FCM363 MIF/相位试验，均回退）**：每个开窗发送 MIF、raw `cur_aw_seq`、peer `phy_tx-target_tx` 直接减去等组合触发大量 BA 空洞/RTO（1.0–1.6 MB/s）；exp275 回退到 exp267b 行为后 10 MiB 为 7.065 s / 1.48 MB/s。
- **OpenIPC/devourer 文档/源码核对**：
  - Kestrel 的 **WP-release drain** 已在驱动中实现：`HalKestrel::set_host_rpr`（STF/TX page release，agg=121 tmr=255）在 bring-up 调用；`RtlKestrelDevice::InitWrite` 在无 RX loop 时启动 `start_wp_drain()`，`StartRxLoop` 接管 bulk-IN 并消费 `rpkt_type=7` release 报。因此不是缺失的 ~103 页回收路径。
  - Kestrel 的 `SetAmpduMode` 只影响每帧描述符（data QSEL、`AGG_EN`、`MAX_AGGNUM`、`AMPDU_DENSITY`）；MAC 聚合上限/时间由 `ptcl_init` 的 `R_AX_AMPDU_AGG_LIMIT` 设置（`PTCL_MAX_AGG_NUM=0x40`，max_time `0x3e`），不存在 GitHub 文档中 HalMAC 的 `REG_AMPDU_MAX_TIME/BURST_MODE` 寄存器需要补写。
  - **BAR 推进 BA 窗口**是可直接采用的字段：把 `AWDL_BA_BAR_INTERVAL_US` 从 1 s 改为 100 ms（`BAR_EVERY=1024`、`BAR_KEEP=16` 不变）；exp276a 10 MiB 4.124 s / 2.54 MB/s（3.17 MB/s 版本为 3.31 s），`ba_holes=0`；exp276c 80 MB **header 7.144 → last progress 50.597 = 43.453 s / 2.00 MB/s（按 87,031,808 B）/ 2.02 MB/s（按全文件）**，upload end 51.444 = 44.300 s（全文件 **1.98 MB/s**），`rtos=20`、`fr=67`、`tls_wait_ms=30187`。保留。
- **exp277–279（peer-present 扩展，关闭为诊断）**：按 FCM363 注释尝试在连续的 12 ms peer-RX 窗口内超出广告槽发送；先误用 `opendrop_server_upload_active()`（这是 iPhone→D1s 入站上传标志，asend 出站时恒 0），后改用 `g_send_busy`/`g_tx_ba.state==ACTIVE` 并增加 `presms/rxev/sbusy` 诊断。exp279a 显示传输中 `rxev=3158` 但 `presms` 仅 46 ms：iPhone 离开其广告 ch149 时隙后不再回 ACK，present 门控无法自持；`tx_open` 恢复为仅 `sched_tx_open`（保留诊断字段）。同时发现 SDK 实际编译 `projects/d1s-wireless-disk/src/awdl_sched.c` 而非 `apps/airdropd/src/awdl_sched.c`，此前相位改动未进入固件，已同步两副本。
- **exp280（正确 wire-phase）**：按 FCM363 `awdl_sync_wire_phase` 使用 **RX 描述符硬件时间戳 tsfl**（`p->seen`）并取 `delay=phy_tx-target_tx`：`phase = seen-(64-down)*1024-delay-(aw&60)*16384`，`peer_window elapsed += delay`，MIF live timing 同步使用该 phase。80 MB：header 6.563 → last progress 48.380 = **41.817 s / 2.08 MB/s**，upload end 50.264 = 43.701 s（**2.01 MB/s**）；比 exp276c 略好，`rtos=17`、`fr=100`。
- **exp281（TCP RTO 500 ms）**：lwIP `TCP_SLOW_INTERVAL=500 ms`，原 `pcb->rto=3` ticks = 1.5 s；在 `tcp_in.c` ACK 后/RTT 更新处设 `pcb->rto=1`（500 ms），`tcp.c` 初始 2 ticks、RTO 退避 `1<<backoff` 夹到 1–2 ticks（≤1 s）。前 40 MB 仅 10.8 s（**~3.9 MB/s**），但 51.38 MB 时 `tls write failed rc=-0x004e ... sock_errno=113`（lwIP `ERR_RTE`/EHOSTUNREACH）中止。
- **exp282（lwIP 路由/源地址回退）**：`tcp_out.c tcp_route()` 在 `netif_get_by_index`/`ip_route` 失败时打印 `[lwip] tcp_route FAIL` 与 netif 列表，单 netif 时回退 `netif_list`；`tcp_output_segment` 源地址选择失败回退 `netif_ip_addr6(netif,0)`；`ip6.c ip6_output_if` 无合适源地址时打印并回退 `netif_ip6_addr(netif,0)`。80 MB 完整成功：header 3.995 → last progress 30.544 = **26.549 s / 3.28 MB/s**（全文件 3.31），upload end 31.444 = **27.449 s / 3.20 MB/s**；未出现 `[lwip] tcp_route FAIL`（防瞬态失败保险）；`rtos=52`、`fr=315`、`ba_holes=7024`。
- **exp283（TX_AMPDU_MAX 64，当前最佳）**：`TX_AMPDU_MAX 32→64`，匹配 iPhone ADDBA window=64 与 Kestrel `R_AX_AMPDU_AGG_LIMIT` 的 64 上限；80 MB 完整成功（`SFW_DONE size=1474560 crc=ea7248c1`）：header 3.749 → last progress 27.673 = **23.924 s**（87,031,808 B → **3.638 MB/s**；按全文件 3.671 MB/s），upload end 28.623 = **24.874 s / 3.531 MB/s**（全文件）；`ba_bits_avg_x10=99`（9.9 MPDU/BA，exp282 6.7）、`ba_bits_max=64`、`ba_holes=503`、`rtos=47`、`fr=109`、`rtos`/RTO 停顿显著下降。比 exp282 末进度 26.549 s 快约 9.9%，比 exp276c 43.453 s 快约 45%，比 exp269b 51.25 s 快约 53%。
- **结论与限制**：10 MB/s 目标尚未达成；当前 80 MB 仍受 iPhone AWDL 时隙占空比（约 5–9/16，少量 15/16）、TCP 丢包/RTO（exp283 47 RTO/109 fast retrans）和每 URB 最多 9 块/USB 供数限制。TX A-MPDU、BAR 100 ms、wire-phase、RTO 500 ms、route fallback 均保留；present 扩展关闭；WP drain 已确认无需新增。**RX 回归尚未在共享 `awdl_sched.c` phase 与 lwIP RTO/route 改动后复测**（上次 RX 最佳 exp206：87.8 MB / 17.02 s = 5.16 MB/s），待安排。
- **提交**：SDK 补丁 `01-melis-kernel.patch`（`rtconfig.h` ETHTHREAD_MBOX_SIZE=64）与 `03-lwip-mbedtls.patch`（含新 `ipv6/ip6.c`、TCP RTO/route fallback）重新生成，`patches/SHA256SUMS` 更新；`scripts/apply-sdk-patch.sh` 标记 `rtl8852cu-sdk-exp283.applied`；`apps/airdropd/src/main.c` 与 SDK 工程源同步。
### 5.33 ?? 284?304?TX 6.93 MB/s?RX ??/??/???/TCP join ?? pbuf 9.08 MB/s?2026-12-24/25?

- **TX ??? exp284?297?80 MB `IMG_4274.MOV`?15 ??**?64 KiB/32 ??? URB?TCP ??? 30 ??pbuf ????????`awdl_output_ip6` ??? pbuf?mbedTLS `out_msg` 64 B ??? CE ????????chunk 16320 B?exp297 ?? TX ?? header?last progress **12.557 s / 6.931 MB/s**?upload end 13.712 s / 6.405 MB/s?`ba_holes=0`?exp296 13.440 s / 6.476?exp295 13.807 s / 6.303?exp294 15.885 s / 5.479???? TX A-MPDU/BA/BAR?MIF/??? `RT_LWIP_TCP_SND_BUF=1460*1400` ???
- **RX exp298?302??????? TCP ???**?`SD_BLOCKS 12?32?64`?3?8?16 MiB ?? SD ??? RX ????? `drop_sd` ??? 23?20 ? `wait_ms` 1963?0?`fwrite_us` 13.6?16.6 s?6.2?6.3 s?? 14 MB/s????? `-O2`?main/awdl_bridge/awdl_tcp_join/awdl_rx_reorder/awdl_sched/storage/opendrop*/airdrop_crypto_hw/?????? 1,490,944 B ??????`TCP_WND 2?4 MiB`?4,088,000 B?+ `TCP_RCV_SCALE 5?6`?`tcpwnd avg?3.8 MB`?RX 80 MB?exp297 ?? 18.100 s / 4.852 MB/s ? exp298 16.550 s / 5.306 ? exp299 13.370 s / 6.569 ? exp300 12.660 s / 6.937 ? exp302 11.260 s / 7.800?`open_pct=94%`?`total_MBps=8.73`??
- **RX exp303??? RX ?? TSF seqlock?**?`MelisRxRing` ?????/????????`std::atomic` head/tail???????????? peek ????`rtl8852cu_dev_poll` ?????? `rx_mu` ??`raw_get_tsf()` ? seqlock ????main ???? profiling?`[perf] main tsf_ms/sched_ms/flush_ms/reorder_ms/mdns_ms/airdrop_ms/webui_ms`???? iPhone 16 s ?? 9 ??`open_pct=59%`???? 17.580 s / 5.00 MB/s?`open_MBps=9.37`??????????? 15 ??? profiling ?? `flush_ms=628 ms` ? main ???????? 90 MB TCP checksum ?? + join ???pbuf ????
- **RX exp304?TCP join ?? lwIP PBUF_POOL ??**?`awdl_tcp_join` ???? 32 KiB ??????????? 32 KiB pbuf ??????????? IPv6 ???? TCP checksum ??? `pbuf_realloc` ???pbuf ??? `netif.input`?? lwIP ?? `CHECKSUM_CHECK_TCP=0` ?????????? 90 MB ????????`awdl_bridge` ?? `bridge_deliver_pbuf()`/`bridge_emit_pbuf()`?80 MB ???? **9.670 s / 9.080 MB/s**?`HTTP 200`?`read=87831085`?`commit=1 rc=0`??`open_pct=93%` ?? 15 ??`total_MBps=10.01`?`open_MBps=10.71`?`tcpwnd avg=3.815 MB`?`wait_ms=0`?`feed_ms=720`?`copy_ms=419`?`fwrite_us=6.18 s`?`flush_ms 628?271 ms`?`bridge_us=719`?`tap_us=236`?main 2.30?1.96 s?RX 2.24?1.75 s?SD 1.38 s?tcpip 0.26 s?idle 8%?server 3.82 s?`ghash_ms=2072`?`ce_ms=1263`??`rx_retry=1337`?4.3%??`rxreorder missing=151`??? exp302 ?? +16.4%??? exp297 ?? +87.2%?RX 9.08 MB/s ??? TX ?? 6.93 MB/s ? 31%?
- **??????**??? CPU ?????idle 8%??????? server GHASH/CE?main bridge/flush/tap?RX ??? SD ??9 ???? TX ????? `-O2`/RX ??? TX ?? ? exp297??????????????ACK ????? 60 KiB URB vector???? mDNS/WebUI/legacy poll ???????/???
- **??**?`7282f97`?exp297 TX??`79c946b`?exp298?302 RX???????exp303?304 RX ???/TSF ? TCP join ?? pbuf????????
