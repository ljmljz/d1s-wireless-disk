# DEBUG / 板卡调试手册

> 最后更新：2026-12-16 · 适用于 LCPI-PC-F133（D1s/F133）+ RTL8822CU + SD 卡
>
> 当前阶段：Melis 4.0 全链路已启动——Wi-Fi `InitWrite`、lwIP/AWDL bridge、mDNS、TLS、BLE（HCI 固件下载/BD_ADDR）均已就绪；待做 iPhone/AWDL 真机端到端验证。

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
  - BT 改用 `rtl8822cu_bt_melis_*`；TX 队列缩小为 64 项、1 个 worker；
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
- [ ] BLE advertise/scan 与 AWDL/AirDrop 真机端到端链路
