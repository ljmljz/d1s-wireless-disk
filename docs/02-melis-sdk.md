# 02 · Melis 4.0 SDK 与工具链

## 来源

- SDK：<https://github.com/DongshanPI/D1s-Melis>（Allwinner Melis 4.0，RT-Thread 内核）
- 工具链：SDK 的 git submodule `toolchain`
  - <https://e.coding.net/weidongshan/allwinner-d1s/toolchain.git>
- 原始官方仓库 `Tina-Linux/d1s-melis` 已不可访问；使用上述 fork。

## 本仓库已落地版本

| 组件 | 版本 / commit |
|------|----------------|
| SDK | `b289fdae` (2023-03-17, "add toolchain submodules") |
| 工具链 | `86d9ef61` |
| GCC | `riscv64-unknown-elf-gcc (T-HEAD RISCV Tools V1.10.2 B20201104) 8.4.0` |
| 安装位置 | `sdk/d1s-melis/toolchain/riscv64-elf-x86_64-20201104/` |

> 上游 fork 只带 **`d1s-nezha`** 一个工程（没有 `d1s-evb-board` / `d1s-mq`）。
> 本项目目标板是 **LCPI-PC-F133**，以 `d1s-nezha` 为基线派生 `d1s-wireless-disk`，
> 并由 `scripts/new-board.sh` 配好 SDC0（TF 座，SD 卡存储）、禁用 SDC1，保留 USB1 Host 给 RTL8822CU。
> 当前默认从板载 16 MiB SPI NOR（`XM25QH128DHIQU`，`0x204018`）启动，SD 卡仅作 AirDrop 数据存储。

## 目录

```
sdk/d1s-melis/
├── ekernel/        # RT-Thread 内核
├── elibrary/       # 中间件库
├── emodules/       # 可加载模块
├── livedesk/       # 桌面/UI 框架
├── drivers/        # 外设驱动
├── projects/       # 板级工程（lunch 选择）
├── tools/packtool/ # pack / sunxi-fel / dragon 等
├── toolchain/      # RISC-V 工具链（submodule）
├── melis-env.sh    # source 后提供 lunch/pack/make
└── envsetup.sh
```

## 标准流程

### 方式 A：直接应用本项目补丁（推荐，含实验 206）

```bash
# 1. 获取干净 SDK
./scripts/fetch-sdk.sh

# 2. 应用 SDK/板级/驱动全部源码补丁（自动创建 d1s-wireless-disk 工程，
#    并从 d1s-nezha 复制主题/数据等未入库的基线资产）
./scripts/apply-sdk-patch.sh

# 3. 进入环境并编译、打包（16 MiB SPI NOR 默认）
source env.sh
cd "$MELIS_DIR"
lunch d1s-wireless-disk
make -j$(nproc)                        # 默认 RTL8822CU；RTL8852CU 用 RTL_WIFI_DRIVER=8852cu
pack -a nor -n 16                         # 完整 16M NOR 镜像（默认启动设备为 SPI NOR）
```

- 补丁按类型拆分（针对 SDK `b289fdae`，校验值见 `patches/SHA256SUMS`）：
  `01-melis-kernel.patch`（架构/内核/文件系统/控制台/linker）、
  `02-melis-drivers.patch`（SD 256 KiB 传输/边界修正、CE/USB）、`03-lwip-mbedtls.patch`
  （lwIP/mbedTLS/GCM、GHASH 循环展开、CE 输入对齐、TLS 零拷贝读与跳过入站 TCP 校验和）、`04-board-project.patch`
  （板级配置/libc/链接脚本/Makefile，含 256 KiB SD 缓冲配置）、`05-nor-boot-sd-storage.patch`
  （16 MiB NOR `bootA` 扩到 4096 扇区/2 MiB；NOR UDISK 改名 `NORUDISK` 让出 `E:`；NOR 启动时解析 SD 卡 20 MiB 处 bootcard MBR 并挂载 FAT16 UDISK；修复 SD bootcard 分区卸载）。
  本分支的 02/04 另含 USB Display `usbdisp` gadget（替换默认 ADB gadget）与项目默认无线驱动 `RTL_WIFI_DRIVER=8822cu` 配置。
  新源码不塞进补丁，由脚本从本仓库顶层目录复制到 `projects/d1s-wireless-disk/src/`
  （并复制 8822CU 固件；8852CU BT 固件已在源码中）。
- 已在干净的 `b289fdae` worktree 上验证 `apply-sdk-patch.sh` 应用成功（原 01–04 与 SDK 提交 `f79f2b38` 一致，05 为 2026-12-28 新增增量）；主工作树已完成实验 196–206 构建与完整上传，并已用 05 构建出 16M NOR 启动镜像。
- **应用补丁后不要运行 `new-board.sh`**，否则会用未修改的 `d1s-nezha` 覆盖工程。
- 补丁不含 `airdrop_key.pem` 私钥；运行时将证书/私钥放到 SD 卡 `/mnt/airdrop/`。

### 方式 B：从基线自行生成工程（无补丁，仅供基线开发）

```bash
# 1. 获取（本仓库脚本）
./scripts/fetch-sdk.sh

# 2. 生成 baseline 工程（不要与方式 A 混用）
./scripts/new-board.sh

# 3. 进入环境
source env.sh
# 等价于 export MELIS_BASE=... && source sdk/d1s-melis/melis-env.sh

# 4. 选择工程
cd "$MELIS_DIR"
lunch d1s-wireless-disk     # 或 d1s-nezha

# 5. 编译
make -j$(nproc)             # env 内的 make 会打印耗时

# 6. 打包（当前 16 MiB SPI NOR 默认流程）
pack -a nor -n 16
# pack -a nand         # SPI NAND
# pack -a sdcard       # 历史 SD 启动卡镜像（当前 SD 启动已禁用）
```

产物：
- **16M NOR 裸镜像（当前默认烧录对象）**：`sdk/d1s-melis/out/<board>/melis_<board>_uart0_16Mnor.fex`（完整 16,777,216 B，用 `xfel spinor write 0` 写入）
- PhoenixCard 格式（不是裸镜像，勿直接写 NOR）：`sdk/d1s-melis/out/<board>/melis_<board>_uart0_16Mnor.img`
- `pack` 不带 `-a/-n` 仍按 SDK 默认生成 `8Mnor` 产物；顶层 `./scripts/pack.sh` 无参数时已默认 `-a nor -n 16`
- 内核包：`sdk/d1s-melis/out/<board>/image/melis_pkg_nor.fex`（约 1.13 MB，供 NOR 打包；历史串口 `sfw` 仅写 SD 槽）

## 已验证

在本仓库环境中已实际执行：

- `lunch d1s-nezha` + `make` + `pack` -> 镜像约 7.6 MB
- `./scripts/new-board.sh` 生成 `d1s-wireless-disk`
- `lunch d1s-wireless-disk` + `make` + `pack` -> 镜像约 7.6 MB
  （板级配置：SDC0/TF 座 4-bit SD 卡、可移除；SDC1 禁用；USB1 Host）

日志：`out/build-baseline.log`、`out/pack-baseline.log`、
`out/build-board.log`、`out/pack-board.log`。

## 已知坑

1. `melis-env.sh` 里的 `lunch` 会把 `${MELIS_BASE}/../toolchain/...` 加进 PATH（路径少一层），
   但真正编译用的 `scripts/toolchain.mk` 使用的是正确路径，因此不影响构建。
2. `prebuilt/` 为空；工具链必须来自 submodule（或手动放到
   `toolchain/riscv64-elf-x86_64-20201104/`）。
3. `pack` 依赖 32 位库（`dragon` 是 32 位程序）。`scripts/setup-host.sh` 会安装。
4. Melis **不支持 SPI NAND**（坏块管理缺失），请用 SPI NOR / SD。
5. 当前板子使用 16 MiB SPI NOR（`XM25QH128DHIQU`，JEDEC `0x204018`），旧 U8 无响应问题已通过换焊 Flash 解决；默认从 NOR 启动。必须用 `pack -a nor -n 16` 生成完整 `melis_16Mnor.fex`，`bootA` 已扩到 4096 扇区（2 MiB）。
6. F133 UART0 24MHz 整数分频下 `921600` 实际为 `750000`；串口升级使用 `1500000`。
7. `pack -a card` 是错误参数；SD 镜像用 `pack -a sdcard`（历史 SD 启动卡，当前 SD 启动已禁用，写卡后需断电冷启动退出 SPI 模式）。
8. 内核已启用 C++（devourer）；Kbuild 中 C++ 标准提升为 `gnu++17 -fexceptions`，并添加 `drivers/rtl8822cu/port/cxx_compat` 兼容层。

## 烧录

### SPI NOR 启动与固件更新（当前默认流程）

- 镜像：`sdk/d1s-melis/out/d1s-wireless-disk/melis_16Mnor.fex`（完整 16 MiB 裸镜像，不是带 `IMAGEWTY` 头的 PhoenixCard `.img`）。
- 进 FEL：板子运行时串口 shell 执行 `reboot efex`，或按住 BOOT/FEL 键复位/上电；Linux VM `lsusb` 确认 `1f3a:efe8`。
- **Linux FEL（推荐）**：
  ```bash
  ./scripts/flash.sh fel
  # 等价手工命令：
  out/tools/xfel/xfel spinor
  out/tools/xfel/xfel spinor write 0 sdk/d1s-melis/out/d1s-wireless-disk/melis_16Mnor.fex
  ```
  脚本使用 `out/tools/xfel/xfel`（xfel v1.4.0，`spinor write`）；不要用 `tools/packtool/sunxi-fel`（不支持 F133）。写入后复位/上电，从 NOR 启动。多轮已验证写入成功，日常可省略回读。
- 启动日志确认：`BOOT0 is starting!` → `nor_scan` → `nor flash init ok`；插 SD 卡时 `melis_part_init_bootcard: PhoenixCard burn is mbr` → `devname=UDISK` → `rawpart ... -> E` → `fat,mount on E.`，`[airdropd] started: ... save=/mnt/E/airdrop`。
- D2 LED：`PD22`，正常运行 1 秒闪一次（亮 100ms/灭 900ms）。

### SD bootcard 布局（历史/备用，SD 启动已禁用）

- SD 卡上 boot0/启动包已清零，避免 SD 启动优先级高于 NOR；保留 20 MiB 处 Allwinner MBR、ROOTFS（MINFS）与 FAT16 UDISK（NOR 启动时挂载 `/mnt/E`）。
- `./scripts/fel_flash_sd.py`（全量/`--pkg-only`）与 `./scripts/serial_flash.py`（`sfw`）只维护 SD 启动槽，**不更新 NOR 固件**；恢复 boot0 会使 SD 卡重新可启动，需再次清零。

串口：UART0，常见 115200 8N1。
