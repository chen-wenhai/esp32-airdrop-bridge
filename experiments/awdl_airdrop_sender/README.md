# Sender 实验固件（ESP32-S3 → iPhone 原生 AirDrop）

本实验在 `awdl_airdrop_tls` 的 AWDL 收发、AirDrop mDNS 广告与 Receiver TLS 监听之上，额外启用最小 Sender 任务：向 `_airdrop._tcp.local` 发出 PTR 查询，等待 iPhone 回复的 mDNS 响应，重建 peer 后在同一 TLS 连接上执行 `POST /Ask` → `POST /Upload`，发送内置的 69 B `hello.png`。

## 构建与烧录

```powershell
$py = "D:\Espressif\v6.1.1\tools\python\v6.1.1\venv\Scripts\python.exe"
$idf = "D:\Espressif\v6.1.1\esp-idf\tools\idf.py"
$args = '-B', 'build/esp32s3/awdl_airdrop_sender', '-DIDF_TARGET=esp32s3',
        '-DSDKCONFIG=build/esp32s3/awdl_airdrop_sender/sdkconfig',
        '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;../experiments/awdl_airdrop_sender/sdkconfig.defaults'
Push-Location firmware
& $py $idf @args build
& $py $idf @args -p COM5 flash monitor
Pop-Location
```

构建目录独立于默认 `awdl_airdrop_tls`，首次配置时会合并本目录的 `sdkconfig.defaults`；可检查 `build/esp32s3/awdl_airdrop_sender/sdkconfig` 中 `CONFIG_BRIDGE_AIRDROP_SENDER=y`、`CONFIG_BRIDGE_AIRDROP_NETIF=y`、`CONFIG_BRIDGE_AIRDROP_ADVERTISE=y`。

## 预期日志与判读

| 日志 | 含义 |
| --- | --- |
| `SENDER started (ESP32 -> iPhone native AirDrop)` | 任务已创建，peer 表已清空。 |
| `SENDER-MDNS-QUERY frame=125 driver=ESP_OK` | 在已同步 AWDL peer 窗口内发出了 37 B 的 `_airdrop._tcp.local` PTR 查询（每 4 组记录一次）。没有 AWDL 同步 peer 时 `groups=0`，不会发查询。 |
| `SENDER-MDNS-RX peers=… complete=… instance=… records=…` | 收到新的 mDNS 响应并使其纳入 peer 表（或首次出现/切换完整 peer）时打印；用于判断 iPhone 是否回复、记录是否齐全。 |
| `SENDER-PEER instance=… host=… port=… flags=…` | 从 iPhone 的 mDNS 响应中补齐了 PTR/SRV/TXT/AAAA，选中了 Receiver 端点。 |
| `SENDER-TCP connected peer=… port=…` | 到 Receiver SRV 端口的 IPv6 TCP 连接成功。 |
| `SENDER-TLS connected` | mbedTLS TLS 1.2 客户端握手成功（Everyone 匿名实验 profile，不校验证书）。 |
| `SENDER-RESULT ok=1 ask=200 upload=200 transfer=… sender=…` | 期望结果：iPhone 接受 `/Ask` 并接收 `/Upload`。`ok=0` 时查看 `ask`/`upload` 状态码。 |
| `SENDER-RESULT peer_timeout peers=…` | 60 s 内没有完整 peer（iPhone 未亮屏/未打开 AirDrop、mDNS 响应未被解析或未收到）。 |

## 当前实测状态（2026-12-21）

- 烧录到 COM5 后启动正常，`SENDER started`、堆稳定、无崩溃。
- 较早一次 20 s 采集（`logs/sender_boot_probe.log` 的上一版本）中观察到 AWDL 同步 peer，日志出现 6 次 `SENDER-MDNS-QUERY frame=125 driver=ESP_OK`。
- 未观察到 `SENDER-MDNS-RX`、`SENDER-PEER`、`SENDER-TCP`、`SENDER-TLS` 或 `SENDER-RESULT`；端到端发送、iPhone 原生接收提示与文件送达均**未验证**。
- 一次 10 s 采集与带 `SENDER-MDNS-RX` 诊断的 25 s 采集（`logs/sender_boot_probe2.log`，镜像 905,152 B）均未观察到 AWDL peer（`sync_samples=0`、`groups=0`），因此没有查询/响应日志：查询发送依赖先与 iPhone 的 AWDL 同步，iPhone 需亮屏并打开 AirDrop 接收面板。

## 边界

- 仅单次尝试、单个 69 B 文件、CPIO 512 B 有界缓冲；无重试、无流式大文件、无多实例定向查询。
- 收到响应但尚未选到完整 peer 时的 60 s 超时后任务退出，需要复位重试。
- TLS 客户端不验证对端证书、不发送客户端证书，仅为 Everyone 匿名实验 profile，不是 Apple 身份，不能用于 Contacts Only。
- 与 Receiver 实验共用同一固件：本镜像同时保留 Receiver 的 TLS 监听与 `/Ask`、`/Upload` 解码路径，但 Receiver 路径仍未被 iPhone 实机验证。
