# airdropd

AirDrop 接收守护进程入口：

- 初始化 `components/airdrop` 并进入轮询循环；
- 协议栈（AWDL/mDNS/HTTP/cpio/DVZip/storage/BLE/BA/发送端）已在宿主侧实现；
- 板级 glue 需要在 `airdrop_init()` 前调用 `airdrop_set_radio()`，
  有 BT 时再调用 `airdrop_set_bt()`，有 TCP+TLS transport 时调用
  `airdrop_set_transport(platform_airdrop_transport())`；
- Web 端默认监听 `:8080`：`GET /` 选择附近 Apple 设备并上传文件，设备通过
  `airdrop_send_file()` 转发给 iPhone；
- `platform_sleep_ms()` / `platform_uptime_ms()` 由板级/RTOS 实现；
- 后续在 Melis 中作为模块运行（见 `Kbuild.melis`）。

## 编译（宿主机冒烟测试）

```bash
make -C tests
./tests/test_airdrop
```

Melis 集成（P4 阶段）时，把 `components/airdrop` 与 `apps/airdropd` 加入
`sdk/d1s-melis/emodules/`，并让 `airdropd` 依赖 SDK 的 syscall/minic 库。
`Kbuild.melis` 为待接入模板。
