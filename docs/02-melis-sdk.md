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

```bash
# 1. 获取（本仓库脚本）
./scripts/fetch-sdk.sh

# 2. 进入环境
source env.sh
# 等价于 export MELIS_BASE=... && source sdk/d1s-melis/melis-env.sh

# 3. 选择工程
cd "$MELIS_DIR"
lunch d1s-wireless-disk     # 或 d1s-nezha

# 4. 编译
make -j$(nproc)             # env 内的 make 会打印耗时

# 5. 打包（默认 SPI NOR）
pack
# pack -a nand   # SPI NAND
# pack -a card   # SD 卡
```

产物：
- NOR：`sdk/d1s-melis/out/<board>/melis_<board>_uart0_8Mnor.img`
- SD：`sdk/d1s-melis/out/<board>/melis_<board>_uart0_8Mcard.img`（当前板子实际使用 SD 启动）
- 内核包：`sdk/d1s-melis/out/<board>/image/melis_pkg_nor.fex`（串口升级上传）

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
5. 当前板子 SPI NOR（U8）读取全 0xFF/无响应，实际使用 SD 卡启动；SD 写入后需断电冷启动退出 SPI 模式。
6. F133 UART0 24MHz 整数分频下 `921600` 实际为 `750000`；串口升级使用 `1500000`。
7. `pack -a card` 是错误参数；SD 镜像用 `pack -a sdcard`。
8. 内核已启用 C++（devourer）；Kbuild 中 C++ 标准提升为 `gnu++17 -fexceptions`，并添加 `drivers/rtl8822cu/port/cxx_compat` 兼容层。

## 烧录

### SD 卡启动与在线升级（当前实际流程）

- 首次/救砖：FEL（`1f3a:efe8`）下运行 `./scripts/fel_flash_sd.py`（全量）或 `./scripts/fel_flash_sd.py --pkg-only`（仅内核包），脚本自动构建 xfel/SPI payload 并在线写 SD；详见 [DEBUG.md](../DEBUG.md)。
- 日常更新：板端 `sfw` 命令 + `scripts/serial_flash.py`，通过 UART0 115200 握手后切 1500000 上传 `melis_pkg_nor.fex`，带帧 CRC/重传并写 SD `32800/bootA/bootB` 后自动重启。
- D2 LED：`PD22`，正常运行 1 秒闪一次（亮 100ms/灭 900ms）。

### SPI NOR 路径（当前不可用）

- **Windows**：PhoenixSuit（全志官方），选 `melis_*_uart0_8Mnor.img`。
- **Linux FEL**：
  ```bash
  ./scripts/flash.sh fel
  # 等价于 tools/packtool/sunxi-fel -p spiflash-write 0 <img>
  ```
- 进 FEL：按住 BOOT/FEL 键复位，USB 连接 PC。

串口：UART0，常见 115200 8N1。
