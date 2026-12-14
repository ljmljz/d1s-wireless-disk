# third_party（参考实现，不入库）

由 `scripts/fetch-airdrop-refs.sh` 下载：

| 目录 | 上游 | 许可 | 用途 |
|------|------|------|------|
| `owl/` | seemoo-lab/owl | GPL-3.0 | AWDL 链路层参考 |
| `opendrop/` | seemoo-lab/opendrop | GPL-3.0 | AirDrop 应用层参考 |
| `esp32drop/` | s-iwaki-d/ESP32Drop | 0BSD | 嵌入式 AirDrop 参考 + 测试向量 |
| `esp-owl/` | archef2000/esp-owl | - | OWL 的 ESP32 移植参考 |
| `nekodrop/` | zheznanohana/nekodrop | GPL-2.0 | Windows 原生 AirDrop；**高吞吐实现参考**（Block Ack / A-MPDU / HE80 / MTU 1500 / 双 TAP / 重排序） |

> 这些目录被 `.gitignore` 忽略。不要把 GPL 代码直接复制进闭源固件；
> 复用前先确认许可策略。`patches/` 用于保存我们对参考实现做的补丁。

## nekodrop 重点文件

- `docs/HOW-IT-WORKS.md`：整体架构、模式、吞吐数据
- `docs/TESTING.md`：可复现的吞吐测试方法
- `docs/MT7922.md`：RX/TX Block Ack、A-MPDU、slot 调度、窗口/缓冲区调优
- `docs/RTL8922AE.md`、`docs/CARDS.md`：Realtek 平台经验
- `rust/crates/nekodrop-airdrop/`：Rust AirDrop 引擎
- `rtw89radio/`、`radiocommon/`：Realtek 无线后端思路

本项目的移植/优化笔记见 `../docs/07-performance.md`。
