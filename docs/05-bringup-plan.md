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

- [x] 串口 UART0 出现完整启动日志、进入 shell / 基础命令可用
- [x] 64MB DRAM 正常；SPI NOR（`XM25QH128DHIQU`，16 MiB，`0x204018`）写入 16M 镜像并作为默认启动介质
- [x] 历史 SD 启动信息清除；SD 卡数据分区（FAT16 UDISK）在 NOR 启动时挂载 `/mnt/E`

## P2 · 存储与 USB

- [x] 板级配方：SDC0/TF 座为可移除 SD 卡（PF6 检测），SDC1 禁用
- [x] SD 卡识别/分区/挂载（minfs rootfs；UDISK FAT 视卡内容）
- [x] SD 原始读写（64KB 分块）+ 串口在线升级写三分区并重启
- [x] USB1 Host EHCI highspeed 正常
- [x] 插入 RTL8822CU 枚举成功：`0bda:c82c`，Wi-Fi iface2 / BT iface0，chip id 0x13
- [x] 当前 USB 2.0 highspeed（speed=3）枚举

## P3 · RTL8822CU vendor driver

- [x] 通过 devourer `ITransport` 接入 Melis USB 同步 control/bulk API
- [x] 寄存器控制 + 批量 IN/OUT 通路（EP0 `0xC0/0x40 req5`，bulk EP）
- [~] devourer 8822C 编译链接完成；固件下载/FW ready/EFUSE/RF 校准待上板验证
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
