# DEBUG / 板卡调试手册

> 最后更新：2026-12-20 · 适用于 LCPI-PC-F133（D1s/F133）+ RTL8822CU + SD 卡
>
> 当前阶段：实验 82（接受 RX ADDBA + A-MSDU、立即 ACK、1 worker、绕过主机重排、主线程 3 帧批量 TX）同图 `/Upload` 1.30 秒 ≈ **1.48 MB/s**（9/16 时隙、`open_MBps=2.52`），为当前最佳。实验 85 延迟 ACK（`tx=815`）1.81 秒 ≈ 1.06 MB/s，实验 86/87 lwIP 直收无继续提速；实验 88 镜像 iPhone TLV18 无效；实验 89 让 iPhone 接受 D1s 为 root（`depth=1 metric=65535`）后 iPhone 仍只给 9/16 时隙，确认占空比由 iPhone 调度决定。当前板上为实验 90（CRC `1379d887`，回退直收与 force-master，`--diag --ack-now --no-rxreorder --rx-workers 1`，`master=follow`），抓包日志 `out/perf/upload90.log`。见 [10 MB/s 瓶颈与实验计划](docs/07-performance.md)。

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
