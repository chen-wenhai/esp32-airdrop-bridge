# Sender 实验固件（ESP32-S3 → iPhone 原生 AirDrop）

本实验在 `awdl_airdrop_tls` 的 AWDL 收发、AirDrop mDNS 广告与 Receiver TLS 监听之上，启用最小 Sender 任务，并启用 Apple Continuity BLE AirDrop 唤醒广播与 Wi-Fi/BLE 共存。**已实机端到端通过**：ESP32-S3 向 iPhone 发送内置 69 B `hello.png`，iPhone 显示原生接收提示，用户接受后文件到达。

> **2026-12-25 更新**：本目录记录的独立自动发送 `hello.png` 实验是最早的原型；新的产品路径已集成到 USB NCM 实时接收固件（`experiments/usb_ncm`，构建目录 `idf-build-duplex`），同一固件支持接收与网页发送。浏览器选择本地文件（最大 4 MiB，暂存 PSRAM）后由板卡经 AWDL/TLS 发送，并显示寻找/连接/等待接受/进度/成功或失败。该双向最终镜像已在真实 iPhone 上通过网页发送 3,000 B 文件和接收 `IMG_2604.JPG` 回归；详情与边界见 [USB NCM 双向章节](../usb_ncm/README.md#同固件双向-airdrop-与网页发送2026-12-25-最终双向固件已烧录并实机通过)。下文独立实验的构建、日志与边界仅作为历史原型记录。

## 实机成功的条件

- 目标 iPhone（已实测 iOS 26.x）解锁、保持亮屏；
- 控制中心长按网络卡片 → 隔空投送 → 选择 **所有人（10 分钟）**；
- 分享表单/相册保持关闭，只停留在接收面板；
- 开发板（COM5，AWDL 信道 6）与 iPhone 靠近（实测 RSSI −39 至 −43 dBm）。

## 流程

1. 板卡启动时发出 20 s 的 Apple Continuity BLE AirDrop 唤醒广播（company `0x004c`、type `0x05`、version `1`、四个全零短哈希，`ble_airdrop.c`）。
2. AWDL 与目标 iPhone 同步后，Sender 每个同步窗口发一条 mDNS 查询：先 `_airdrop._tcp.local` PTR（QU=1 请求单播应答），收到部分记录后按缺失项轮流追问 SRV/TXT/AAAA（QU 与组播交替）。
3. iPhone 约 2.5–4 s 后以 mDNS 响应发布接收端：实例 `<随机12位>._airdrop._tcp.local`、SRV 端口 8770、`flags=111611`、AAAA 为 iPhone AWDL 链路本地地址；板卡把响应源 IPv6+MAC 写入 ND6 邻居缓存，并只用 `_airdrop._tcp.local` PTR 归并实例（忽略 `_services._dns-sd._udp.local` 的类型 PTR）。
4. 选中完整 peer 后停止 mDNS 查询。`connect_tcp()` 绑定本机 AWDL 链路本地地址（scope id 3）并连接 iPhone 的 IPv6:8770（实测 4.8 s 内连上）。
5. mbedTLS TLS 1.2 客户端握手（实测 6.9–8.5 s），随后同一连接上 `POST /Ask`（binary plist）→ 读取 ReceiverPseudonym/ReceiverPushToken → `POST /Upload`（stored dvzip + ODC CPIO，chunked），两步均要求 HTTP 200。
6. iPhone 弹出 s3bridge 的隔空投送接收提示；用户点“接受”后上传完成，`hello.png` 保存到相册/文件。

## 构建与烧录

ESP-IDF v6.1.1，从仓库根目录运行；`awdl_airdrop_sender` 为独立构建目录。注意本实验需要 BLE 与 Wi-Fi/BLE 共存，配置已在 `sdkconfig.defaults` 中启用；若复用旧构建目录导致 sdkconfig 未更新，请删除 `build/esp32s3/awdl_airdrop_sender/sdkconfig` 后重新构建。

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

可检查 `build/esp32s3/awdl_airdrop_sender/sdkconfig` 中 `CONFIG_BRIDGE_AIRDROP_SENDER=y`、`CONFIG_BRIDGE_AIRDROP_NETIF=y`、`CONFIG_BRIDGE_AIRDROP_ADVERTISE=y`、`CONFIG_BRIDGE_BLE_AIRDROP=y`、`CONFIG_BRIDGE_BLE_AIRDROP_DURATION_MS=20000`、`CONFIG_BT_ENABLED=y`、`CONFIG_BT_NIMBLE_ENABLED=y`、`CONFIG_ESP_COEX_SW_COEXIST_ENABLE=y`，且 `CONFIG_BRIDGE_AIRDROP_RANDOM_SERVICE_ID` 未启用。

## 日志判读

| 日志 | 含义 |
| --- | --- |
| `advertising Apple AirDrop Everyone profile for 20000 ms: mfg_len=22 company=004c type=05 version=1 hashes=zero` | BLE 唤醒广播已启动（约 20 s 后 `AirDrop BLE advertisement complete reason=13`）。 |
| `SENDER-MDNS-QUERY name=… type=… qu=… dns=37 frame=125 driver=ESP_OK` | 在已同步 AWDL peer 窗口内发出的查询；选中完整 peer 后不再出现。早期失败固件日志是旧格式 `SENDER-MDNS-QUERY frame=125 driver=ESP_OK`。 |
| `SENDER-MDNS-RX peers=1 complete=1 instance=… records=7` | 收到 iPhone mDNS 响应并归并出唯一完整接收端。 |
| `SENDER-PEER instance=… host=… ipv6=[fe80:…] port=8770 flags=111611` | 选中的接收端；host 为 iPhone 临时 UUID host，端口来自 SRV。 |
| `SENDER-TCP connect dst=… port=8770 scope=3 link=1 ip6_state=48` / `SENDER-TCP bind result=0 errno=0` | 绑定本机 AWDL 链路本地地址并设置 netif scope。 |
| `SENDER-TCP connected peer=… port=8770` | TCP 三次握手完成。 |
| `SENDER-TLS connected` | mbedTLS TLS 1.2 客户端握手成功（Everyone 匿名实验 profile，不校验证书）。 |
| `SENDER-RESULT ok=1 ask=200 upload=200 transfer=… sender=…` | **通过**：Ask 与 Upload 均 HTTP 200，等待用户接受发生在 Ask 阶段。 |
| `SENDER-RESULT peer_timeout peers=…` | 180 s 内没有完整 peer（iPhone 未处于 Everyone 接收状态、锁屏、BLE 唤醒时 iPhone 未就绪，或 mDNS 未被解析）。 |

## 已实测成功的日志

| 日志 | 时长 | 结果 |
| --- | --- | --- |
| `logs/sender_live_7_bind.log` | 100 s | 2.54 s 选到 `1ebc76f86a84._airdrop._tcp.local`（端口 8770、`flags=111611`）；3.66 s TCP 连上；8.50 s TLS 握手完成；14.81 s `SENDER-RESULT ok=1 ask=200 upload=200 transfer=55552496-B7C2-49B4-9E05-72C9950B0B88 sender=b280723c8c70`。用户确认收到 `hello.png`。 |
| `logs/sender_live_8_final.log` | 60 s | 最终清理版镜像（1,138,288 B）：仅 4 次查询后 3.71 s 收到 `0023b1678c26._airdrop._tcp.local` 响应；4.76 s TCP；6.86 s TLS；12.10 s `SENDER-RESULT ok=1 ask=200 upload=200 transfer=D93BD7DB-0FB3-492D-B480-CBC5F3411B16 sender=374152775a98`。用户再次确认看到提示、接受并收到 `hello.png`。 |

成功轮次无 panic/abort；BLE+Wi-Fi 共存下启动堆约 70.8 KB、最低约 46.8 KB、BLE 广播结束后约 77.6 KB，最大内部连续块 31,744 B。原始日志保存在工作区 `logs/`，不纳入版本库。

## 早期负结果（保留作诊断依据）

- `sender_live_1/2.log`：未启用 BLE 唤醒，iPhone 不回复任何 mDNS 查询（`peers=0`）；`sender_live_3.log` 中 iPhone 打开分享表单后只作为发送方发查询/连入我们的 Receiver（该轮还首次记录到 `AIRDROP-TLS-CONNECTED connection=1`，随后 `http_status=-80`，Receiver HTTP 未完成）。
- `sender_live_4_ble.log`：BLE 唤醒成功，iPhone 约 7.9 s 发布接收端，但 TCP 缺少 scope id/邻居项返回 errno=118。
- `sender_live_5_scope.log`：仅加 scope=3 仍 EHOSTUNREACH。
- `sender_live_6_diag.log`：iPhone 未处于空闲接收状态，板卡选中了其他 AWDL peer，未命中 iPhone；该轮仅用于后续 bind 诊断日志验证。

## 边界

- 仅验证 **Everyone（10 分钟）** 匿名实验 profile；BLE 唤醒是 iPhone 在 AWDL 发布接收端的必要条件，iPhone 必须解锁亮屏。Contacts Only、Apple 身份验证/证书校验均未实现。
- TLS 客户端不验证对端证书、不发送客户端证书；自签实验证书/身份公开，不可用于生产。
- 仅单文件（内置 69 B `hello.png`，CPIO 512 B 缓冲）、单次尝试；无流式大文件、无重试、无多接收端选择、无用户拒绝后的状态处理；等待 peer 上限 180 s，超时需复位。
- 本 Sender 成功镜像（1,138,288 B）构建早于 Receiver E13–E15 的入站上限、`/Ask` 校验与流式存储扩展；其共享源码当时包含 Receiver TLS 监听/自动应答，但**不是** E15 storage 或 R6 组合镜像。2026-12-22 当前板卡为 R6静默基线回退镜像（981,648 B，固定实例`f85b1b920e78`、调试UART COM4、原生USB为NCM，FINAL_FLIGHT_IMMEDIATE未设），Sender 成功镜像与日志保留但不在板卡；Sender 通过不代表 Receiver、Apple 身份或 USB 浏览器转发完成。Receiver `/Upload` 实机、单文件 raw 落盘与 R6 下载闭环证据见 [实验日志](../../docs/experiment-log.md)、[awdl_airdrop_tls](../awdl_airdrop_tls/README.md) 与 [usb_ncm](../usb_ncm/README.md)。
