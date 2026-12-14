# 05 · Bring-up 计划与验收

## 阶段总览

```
P0 环境/骨架 ──> P1 LCPI 基线 ──> P2 SD卡+USB ──> P3 8822CU 驱动
                                                   │
                                                   ├─ S3 Go ──> P4 AWDL+AirDrop ──> P5 产品化
                                                   └─ S3 No-Go ─> 换网卡/桥接
```

## P0 · 环境与骨架（已完成）

验收：

- `./scripts/fetch-sdk.sh` 成功；
- `source env.sh` 后 `riscv64-unknown-elf-gcc` 可用；
- `lunch d1s-wireless-disk && make && pack` 出镜像；
- `./scripts/new-board.sh` 生成独立工程（不改 `d1s-nezha`）；
- `make -C tests && ./tests/test_airdrop` 通过。

## P1 · LCPI-PC-F133 基线

- [ ] 烧录 `melis_d1s-wireless-disk_uart0_8Mnor.img`，串口出现 Melis 启动日志
- [ ] 进入 shell / 基础命令可用
- [ ] 确认 64MB DRAM、SPI NOR（16MB）与文件系统

## P2 · 存储与 USB

- [x] 板级配方：SDC0/TF 座为可移除 SD 卡（PF6 检测），SDC1 禁用
- [ ] SD 卡插入识别、分区与文件系统挂载（FAT32/exFAT）
- [ ] SD 卡读写/热插拔测试
- [ ] USB1 Host 供电与枚举（先插 U 盘验证 HCD）
- [ ] 插入 RTL8822CU，确认 VID:PID（`0bda:c82c` 等）
- [ ] 确认 USB 2.0 / 3.0 枚举速度与稳定性

## P3 · RTL8822CU vendor driver

- [ ] 把 `usb_intf.c` / `usb_ops_linux.c` 接到 Melis USB core
- [ ] 寄存器控制 + 批量 IN/OUT 通路
- [ ] 固件下载（`hal8822c_fw.c` 内嵌数组）、FW ready
- [ ] EFUSE MAC、RF 校准
- [ ] STA 扫描/连接/上网
- [ ] **S3 AWDL raw 能力验证（Go/No-Go）**

### S3 验收（思路）

```c
/* 伪代码 */
raw.set_monitor(1);
raw.set_channel(2437, 20);      /* AWDL ch6 */
raw.get_tsf(&tsf0);
/* 注入 vendor action frame，观察对端/抓包与 ACK */
raw.tx_frame(probe, sizeof(probe), 0);
/* 监听 5 秒，统计管理帧 */
```

通过标准：

- 能收到非本 BSS 的 beacon/probe；
- 注入帧能被对端（或抓包设备）看到；
- 能在 6/44/149 间切换；
- TSF 单调且精度满足 sync（< 1 ms 级）；
- 注入不导致固件崩溃/掉线。

不通过：换 USB MT7612U / 继续完善 injection 补丁 / 桥接方案。

## P4 · AirDrop

- [ ] AWDL election/sync/channel 状态机运行
- [ ] mDNS `_airdrop._tcp` 可被 macOS `dns-sd -B` 看到
- [ ] `/Discover` `/Ask` `/Upload` 流程
- [ ] iPhone “所有人”模式可发送文件
- [ ] 归档解析 + 写入 SD 卡 + UI 状态

## P5 · 产品化

- [ ] 开机自启、看门狗、异常恢复
- [ ] 吞吐/功耗/发热
- [ ] OTA / 恢复模式
- [ ] iOS/macOS 版本兼容矩阵

## 每阶段必做

1. 更新 `TODO.md`；
2. 保存构建/测试日志到 `out/`；
3. 记录硬件改动（USB 口、SD 卡、引脚）；
4. 对协议逻辑补宿主机单测。
