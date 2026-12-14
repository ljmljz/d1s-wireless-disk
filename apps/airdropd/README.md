# airdropd

AirDrop 接收守护进程入口：

- 初始化 `components/airdrop` 并进入轮询循环；
- 协议栈（AWDL/mDNS/HTTP/cpio/DVZip/storage/BLE/BA/发送端）已在宿主侧实现；
- 板级 glue 需要在 `airdrop_init()` 前调用 `airdrop_set_radio()`，
  有 BT 时再调用 `airdrop_set_bt()`，有 TCP+TLS transport 时调用
  `airdrop_set_transport(platform_airdrop_transport())`；
- Web 端默认监听 `:8080`：`GET /` 选择附近 Apple 设备并上传文件，设备通过
  `airdrop_send_file()`/`airdrop_send_file_path()` 转发给 iPhone（大文件流式）；
- AirDrop 接收端默认监听 `:8771`（`opendrop_server`）；证书放 SD 卡
  `/mnt/airdrop/airdrop_cert.pem` + `airdrop_key.pem`（可用
  `scripts/gen-airdrop-cert.sh` 生成）；无证书时退回明文便于 bring-up；
- `scripts/new-board.sh` 会在新工程 defconfig 打开 `CONFIG_NETWORK/LWIP/MBEDTLS`；
- `platform_sleep_ms()` / `platform_uptime_ms()` 由板级/RTOS 实现；
- 后续在 Melis 中作为模块运行（见 `Kbuild.melis`）。

## 编译（宿主机冒烟测试）

```bash
make -C tests
./tests/test_airdrop
```

Melis 集成（P4 阶段）时，把 `components/airdrop` 与 `apps/airdropd` 加入
`sdk/d1s-melis/emodules/`，并让 `airdropd` 依赖 SDK 的 syscall/minic 库。
`Kbuild.melis` 已列出组件源文件；启用 `CONFIG_MBEDTLS` 后自动传入 `-DAIRDROP_USE_MBEDTLS`。
