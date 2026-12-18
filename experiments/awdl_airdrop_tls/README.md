# M4-B AWDL TCP/TLS `/Discover` 接收端实验（传输层与入站请求已打通；UI 仅间歇观察到，第三轮与之后未再出现，当前最终固件待复验）

目标：在 ESP32-S3 自有 AWDL 链路上为 iPhone 的 AirDrop 连接尝试提供真实 TCP 监听、TLS 1.2 实验会话和匿名 `/Discover` 接收端，逐层记录 TCP、TLS、明文 HTTP 请求、响应与后续 Apple 身份/UI 行为。**本实验不使用、不伪造 Apple 身份、Apple 证书或 Apple 验证记录；只接受匿名发现，不实现 `/Ask`、`/Upload` 或文件写入。**

## 当前状态（2026-12-18）

- ✅ **AWDL IPv6/TCP 可达**：新增独立 `awdl_netif`，把 lwIP 的 IPv6/TCP 出站帧封入 AWDL，把入站 TCP 帧交给 lwIP；iPhone 的 SYN 获得 SYN-ACK，完成 TCP 三次握手。
- ✅ **TLS 1.2 基础会话已实机建立**：iPhone 作为 TLS 客户端与 S3 的公开自签实验证书完成 `TLSv1.2 / TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384` 握手；未请求客户端证书（`peer_cert_bytes=0`）。该结果仅说明传输层连通与匿名实验证书可被用于握手，**不等于 Apple 身份验证通过**。
- ✅ **已解密入站 AirDrop 请求**：`m4b_run4_scheduled.log` 记录 `AIRDROP-TLS-CONNECTED` 后解出：
  `POST /Discover HTTP/1.1`、`User-Agent: AirDrop/1.0`、`Connection: close`、`Transfer-Encoding: chunked`。
- ⚠️ **完整 `/Discover` 响应未被验证接受**：产生上述证据的固件当时尚未读取 chunked 请求体，收到头部即发送 158 B binary plist 200 响应并关闭；连接随后由本机以未读数据 RST 收尾，iPhone 是否采纳响应未知。最终固件已实现有界 chunked 解码（8 KiB）、读至零块后再发送 `Content-Length: 200`，但后续实机轮次因 AWDL 窗口与 RSA 签名时序波动未再次完成 TLS 握手，因此**最终响应处理代码仅有构建与代码审查，未完成实机闭环**。
- ⚠️ **原生 UI 仅间歇出现，且阳性均对应较早实验固件变体**：用户此前确认“M4-B 第二轮验证”（`m4b_run2_fast.log`，低延迟直发 + `TCP_NODELAY`，固定实例，无新 TLS/HTTP 完成）与“M4-B 最终轮采集”（`m4b_run4_scheduled.log`，同步窗口批量发送 + `TCP_NODELAY`，随机实例，TLS 1.2 + 入站 `/Discover`，随后旧版提前 200 并 RST）时，iPhone 原生 AirDrop UI 出现过 `s3bridge`；但最新补充“M4-B 第三轮（新实例）”（`m4b_run3_fast.log`，只增加随机实例，仍为低延迟直发 + `TCP_NODELAY`，未完成 TLS）**没有出现**，最终轮采集之后的各轮（run5–run8）也**没有再出现**。此前实机轮次/启动检查镜像为 `0xd7ae0`；当前 HEAD 源码在提取独立 chunked 解码模块并加入可切换发送调度后，默认 BATCH 构建为 `0xd7c70`（尚未烧录），尚未在实机复验 UI 展示。因此这些观察不可重复，不能断言当前代码仍能显示，M4-C/H3 与 M4 尚未按当前源码通过。
- ❌ 完整 `/Discover` 200 响应被采纳、`/Ask`、`/Upload`、Apple 身份验证与文件接收均未通过；不得声称 M4-B 完整协议闭环、M4 或 M5 已完成。

## 固件组成

- [awdl_netif.c](../../firmware/components/awdl_research/awdl_netif.c)：独立 Ethernet 形态 ESP-NETIF，MTU 1460；lwIP 出站队列深度 10，入站队列深度 4；对端 IPv6 邻居在 RX 任务首次见到时插入 lwIP NDP 缓存；RX 回调只把目的为本机链路本地地址的 IPv6/TCP 帧交给 lwIP。
- `awdl_echo.c`：保留 M4-A 的 mDNS/MIF/BLE 参数（本实验关闭 BLE）；按 `CONFIG_BRIDGE_AIRDROP_NETIF_TX_MODE` 在同步窗口调用批量 `awdl_netif_flush_tx()`（BATCH，默认）或打开 250 ms 门控窗口 `awdl_netif_open_window()`（GATED），IMMEDIATE 模式由独立 TX 任务立即发送。TCP/TLS 的吞吐与握手时延受该调度影响。
- [airdrop_tls.c](../../firmware/components/airdrop_protocol/airdrop_tls.c)：单连接 mbedTLS 4.1.1 服务端，接受最多 64 次连接；接受套接字设置 `TCP_NODELAY`，握手超时 45 s、请求读取 20 s、响应发送 20 s；请求缓冲 16 KiB、头上限 4 KiB。只对 `POST /Discover HTTP/1.` 返回 200 + 固定匿名 binary plist（`ReceiverComputerName=s3bridge`、`ReceiverModelName=ESP32-S3`、`ReceiverMediaCapabilities=b'{"Version": 1}'`）；其他路径返回 404，不产生 `ReceiverRecordData`。
- [airdrop_http.c](../../firmware/components/airdrop_protocol/airdrop_http.c) / [airdrop_http.h](../../firmware/components/airdrop_protocol/include/airdrop_http.h)：从 TLS 任务提取出的纯 C `Transfer-Encoding` 头解析与有界 chunked 解码模块；chunked 解码体上限 8 KiB，读到终止零块及可选 trailer 后才返回 COMPLETE，由 `airdrop_tls.c` 调用；不引入新的协议路径。
- [s3bridge_lab_cert.pem](../../firmware/components/airdrop_protocol/certs/s3bridge_lab_cert.pem) 与 [s3bridge_lab_key.pem](../../firmware/components/airdrop_protocol/certs/s3bridge_lab_key.pem)：公开、自签、RSA-2048、CN=`s3bridge-lab-invalid`，仅用于实验；私钥随源码公开，禁止生产使用。
- [discover_response.inc](../../firmware/components/airdrop_protocol/discover_response.inc)：Python `plistlib` 生成的 158 B 匿名响应，已用 `plistlib.loads` 校验。

## 构建与烧录

ESP-IDF v6.1.1，从仓库根目录运行；`awdl_airdrop_tls` 为独立构建目录：

```powershell
$py = "D:\Espressif\v6.1.1\tools\python\v6.1.1\venv\Scripts\python.exe"
$idf = "D:\Espressif\v6.1.1\esp-idf\tools\idf.py"
$args = '-B', 'build/esp32s3/awdl_airdrop_tls', '-DIDF_TARGET=esp32s3',
        '-DSDKCONFIG=build/esp32s3/awdl_airdrop_tls/sdkconfig',
        '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;../experiments/awdl_airdrop_tls/sdkconfig.defaults'
Push-Location firmware
& $py $idf @args build
& $py $idf @args -p COM5 flash
Pop-Location
```

配置：AWDL_ECHO 模式、AWDL AirDrop 广告、`awdl_netif` 与实验 TLS 监听开启；端口 8771；每次启动随机 12 位十六进制 DNS-SD 实例 ID（主机仍为 `s3bridge.local`、IPv6 仍由 STA MAC 派生）；`CONFIG_BRIDGE_AWDL_ECHO_GROUPS=0` 表示探测与发送窗口无组数上限；关闭 BLE 与软件共存以释放 RAM 给 lwIP/mbedTLS；mbedTLS 输入/输出记录上限均 4096 B。上次实机轮次/启动检查镜像为 0xd7ae0（883,424 B）；当前源码默认 BATCH 构建为 0xd7c70（883,824 B，应用分区剩余 56%），IMMEDIATE 构建为 0xd7c80（883,840 B），GATED 构建为 0xd7ce0（883,936 B），均尚未烧录；三种模式构建均无本项目源代码告警。

发送调度模式（`BRIDGE_AIRDROP_NETIF_TX_MODE`）：默认 `BATCH` 对应 run4 的同步窗口批量发送；`IMMEDIATE` 对应 run2/run3 的独立高优先级立即发送任务；`GATED` 对应 run6/run7 的同步窗口内 250 ms 门控即时发送。切换时仅改该 choice，保持实例 ID 策略、`TCP_NODELAY`、chunked 解码和其他配置不变；启动日志会输出 `AWDL-NETIF-TX-MODE mode=...`。三种模式均未做单变量实机对照。

## 关键日志

- `airdrop_tls: AIRDROP-TLS-LISTEN ready port=8771 identity=lab-self-signed-invalid profile=anonymous-discover-only`
- `awdl_netif: AWDL esp-netif ready mtu=1460 own=... ipv6=fe80:... rx_queue=4 tx_queue=10`
- `awdl_netif: AWDL-NEIGHBOR source=... peer=... created=1`
- `awdl_netif: AWDL-NETIF-TX eth=... raw=... next=6 tcp_src=8771 tcp_dst=... flags=0x12 driver=ESP_OK`
- `airdrop_tls: AIRDROP-TLS-CONNECTED connection=1 version=TLSv1.2 cipher=TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384 peer_cert_bytes=0 lab_self_signed=1`
- `airdrop_tls: AIRDROP-HTTP-REQUEST wire_bytes=... header=... chunked=1 body=... body_prefix=... decrypted_request="..."`
- `airdrop_tls: AIRDROP-TLS-END connection=... http_status=0 notify=0`；`http_status` 为内部 `serve_http` 返回码（0 表示本机已提交 200，-2 表示 404，-80 表示对端重置等），不是 iPhone 接受响应的证明。

## 实机证据与限制

- 发现路径：使用 `CONFIG_BRIDGE_AIRDROP_RANDOM_SERVICE_ID=y`，本机启动随机实例，iPhone 仍查询 `_airdrop._tcp.local` 并通过后续解析/连接到达该实例，说明 iOS 能跟踪随机实例而不仅依赖固定 MAC 派生标签；BLE 在本实验关闭，不参与该轮发现。
- `m4b_run1_tls.log`（初版同步窗口发送，未设 `TCP_NODELAY`）：设备收到多轮 SYN，SYN-ACK/服务器 TLS flight 时间戳可见；服务器报告 2 次 `AIRDROP-TLS-CONNECTED`（connection 3，源端口 62683，+17.344 s；connection 9，源端口 62697，+89.684 s），后均因服务器最后的 TLS 记录发送延迟而收到 RST，未解出 HTTP。76 个出站帧全部 `ESP_OK`，无复位/看门狗。
- `m4b_run4_scheduled.log`（同步窗口一次批量发送 + `TCP_NODELAY` + 随机实例 `f04bf69356c7`）：TCP 源端口 62780 → 目的 8771；服务器 +47.654 s 报 `AIRDROP-TLS-CONNECTED`；+48.624 s 解出 `POST /Discover HTTP/1.1`（`User-Agent: AirDrop/1.0`、`Connection: close`、`Transfer-Encoding: chunked`）。客户端随后发送 TLS 记录级 128/1400/1400/1159 B；旧版服务器立即回 200 并关闭，最终本地 RST，响应是否被采纳未知。该轮 6/6 mDNS 查询应答 `ESP_OK`、71 个匹配 Echo Reply、24/24 网络出站帧 `ESP_OK`、运行稳定（最低可用堆 153,984 B、最大内部连续块 131,072 B）。**用户确认同轮原生 UI 出现 `s3bridge`**；但该轮固件是提前 200 并 RST 的旧版，不能说明完整响应被接受，也不代表当前最终固件仍能显示。
- `m4b_run2_fast.log`（低延迟直发 + `TCP_NODELAY` 实验变体，固定实例 `f85b1b920e78`，BLE 关闭）：2/2 mDNS PTR 查询应答 `ESP_OK`、93 个 Echo Reply；**没有新的 `AIRDROP-TLS-CONNECTED` 或 HTTP 请求**，仅 1 个旧源端口 57477 的 flags `0x19` 入站 TCP 段。**用户确认同轮原生 UI 出现 `s3bridge`**；该轮 UI 不能归因于本轮新完成的 TLS/Discover 响应，可能与 mDNS、缓存或先前会话有关，准确展示时点未记录。
- `m4b_run3_fast.log`（第二轮→第三轮只增加随机实例，TX 仍为低延迟直发 + `TCP_NODELAY`，随机实例 `6f84bd175743`）：仅 1 次匹配 mDNS PTR 应答（+43.244 s），但首个 SYN 在 +2.264 s 已出现，可能复用此前缓存的 host/IP/端口；34 个 SYN、143 个 `AWDL-NETIF-TX` 均 `ESP_OK`，0 次 `AIRDROP-TLS-CONNECTED`、0 次 HTTP，27 个 flags `0x14` RST，多个 `AIRDROP-TLS-RESULT tls=0`。**用户确认本轮原生 UI 没有出现 `s3bridge`**；仅随机实例并未保证重新解析或显示。
- **最终轮之后（run5–run8）未再出现**：run4 后先给 `airdrop_tls` 加入有界 chunked 解码器（8 KiB，读至终止零块后才发 200；run5 `39df387a632e`，5 次 mDNS 应答、41 个 TX，0 次 TLS/HTTP）；随后 run6/7 尝试“同步窗口内 250 ms 门控即时发送”任务（run6 `b88be10e060a`，7 个 TX；run7 `56e86c1a048b`，1 次 mDNS 应答、45 个 SYN、93 个 TX、18 个 RST；均 0 次 TLS/HTTP）；最后回退为同步窗口批量发送作为当前 HEAD 最终固件（run8 `57792bbfdd9e` 仅启动检查、无手机活动）。用户确认最终轮之后各轮也未再出现 `s3bridge`。run5 从未到达 `AIRDROP-TLS-CONNECTED`/`/Discover`，新 chunked 响应路径未执行，后续未显示不能归因于 chunked 解码器或 200 响应；更直接的观察是完整 TLS 握手不再稳定完成，AWDL 窗口时序与缓存仍是主要嫌疑，但未做单变量对照。多轮之间观察到 TCP 握手能否完成受窗口发送时机影响明显，属本原型当前可靠性限制。

## 下一步验证

1. **先复验当前最终固件能否显示**：烧录当前 HEAD 源码默认 BATCH 构建的固件（独立 chunked 解码模块 + 可切换发送调度，`0xd7c70`，尚未烧录），在手机原生 AirDrop 面板亮屏并靠近开发板时采集，确认能否再次完成 TCP/TLS 1.2 与 `/Discover`，以及 UI 是否仍出现 `s3bridge`；记录 UI 展示时点相对 mDNS 应答、缓存、TLS 握手与 Discover 交互的位置。只有复验确认后才更新 M4-C/H3 与 M4 验收状态。
2. 在获得完整 TLS 握手的会话中确认最终固件读出 chunked 请求体（预期 `chunked=1 body>0`、`body_prefix=62706c6973743030` 即 `bplist00`），记录 `http_status=0`、客户端对完整 200 响应的 ACK/FIN，以及是否继续发送 `/Ask` 或其它请求。
3. `airdrop_http` 主机测试已覆盖 chunked 分片、扩展、多块、trailer、容量上限与错误长度（主机测试 8/8 通过）；TLS 任务内部的握手与 HTTP 响应状态机仍未做主机级替换测试，下一步可补 mbedTLS 传输层模拟测试。
4. 复验当前固件 UI 后，比较匿名 `flags=136/8771/TTL120` 与真实 Apple 接收者 `flags=111611/8770/TTL4500/NSEC` 的影响，并区分 mDNS、缓存、TLS/Discover 与身份/展示逻辑的贡献。
5. 用已保留的 BATCH/IMMEDIATE/GATED 模式做单变量重复对照解释第三轮与最终轮差异：固定随机实例策略与 `TCP_NODELAY`，只切换 `BRIDGE_AIRDROP_NETIF_TX_MODE`，并记录前一轮残留缓存、PTR 后是否有 TXT/SRV 查询、TLS 握手与 UI 出现时点；不要同时改动随机实例、TX 调度和响应处理后再归因。
6. 不通过伪造 Apple 身份、证书或验证记录绕过身份层；若 UI 仍需 Apple 身份，应结论为需合法测试身份或路线调整，并保持证据边界。
