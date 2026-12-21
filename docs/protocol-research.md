# 协议研究

## S3 驱动能力对照

接口对照基于项目早期采用的 ESP-IDF v5.5.6 文档与头文件，以及 espDrop 的公开提交 `d80c71432e5e56ce0a6c8e1e9b2171d5028483ae`。当前构建环境为 ESP-IDF v6.1.1，全部实验配置已交叉编译通过。以下平台能力来自 SDK 声明和参考实现，仍以 [实机验证矩阵](awdl-validation.md) 的结果为准。

| 能力 | 当前代码或参考证据 | S3 验证项 |
| --- | --- | --- |
| 接收管理帧和数据帧 | 项目通过 `esp_wifi_set_promiscuous_rx_cb()` 计数并解析 AWDL PSF/MIF。被动配置使用 `WIFI_MODE_NULL`，解析器已有主机样本结果 | 先确认能捕获目标 iPhone 的 AWDL 同步帧，再记录定向数据帧与对端响应 |
| 发送原始帧 | `esp_wifi_80211_tx()` 要求 STA、AP 或 STA+AP 模式，支持部分管理帧和非 QoS 数据帧。帧长度为 24 至 1500 字节，建立 Wi-Fi 连接后要求使用驱动序号 | 分别核对发送接口、帧类型和连接前后的行为。记录 API 返回、空口观察和对端响应 |
| IPv6 数据交付 | espDrop 在 S3 上创建独立网络接口，经 `esp_netif_receive()` 注入接收数据，并依赖 lwIP 私有邻居表 | 验证 S3 对双向 IPv6 的真实交付。移植前确认邻居处理能否改用公共接口，或是否需要锁定 SDK 版本 |
| AWDL 与 USB 下载并行 | USB CDC-NCM 承载 Windows 侧 HTTP，SoftAP 关闭。AWDL 与 BLE 仍使用同一套射频资源 | 对比独立 AWDL、USB 空载和 USB 下载，记录响应、耗时与可用内存 |
| AirDrop 接收会话 | espDrop 记录了 S3 向 iPhone 的发件实测，接收研究另有 iPhone 向 Mac 的对照观察，其中确认和上传可跨连接 | 等双链路结果确定后，再用目标 iOS 版本验证发现、确认、上传及实际封装 |

[ESP-IDF v5.5.6 Wi-Fi 头文件](https://github.com/espressif/esp-idf/blob/v5.5.6/components/esp_wifi/include/esp_wifi.h) · [v5.5 S3 Wi-Fi 指南](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-guides/wifi.html) · [espDrop 网络适配源码](https://github.com/Krydix/espDrop/blob/d80c71432e5e56ce0a6c8e1e9b2171d5028483ae/core/src/awdl_netif.c) · [espDrop 接收研究](https://github.com/Krydix/espDrop/blob/main/docs/receive-flow.md)

## 2026-12-18 原生发现观察

- 已独立实现并实机发送匿名 Everyone 配置的 AirDrop mDNS 公告：服务 `_airdrop._tcp.local`，实例 `<12位十六进制>._airdrop._tcp.local`，SRV 目标 `s3bridge.local`、端口 8771，TXT `flags=136`，AAAA 为本机链路本地地址。公告作为 AWDL 承载的 IPv6 组播 UDP 发送，UDP 校验和经独立主机测试。初轮另发带 PTR/SRV/TXT 服务响应 TLV 的 MIF，并启动 Apple Continuity manufacturer data（`4c 00 05 12` ... version1、零短哈希）BLE 广播。
- **分层诊断轮（`m4a_run3_tcp.log` 与 `m4a_run2_phone.log`）已把结论从“发送成功”推进到 iOS 实际接受发现记录**：目标 iPhone `ea:93:60:95:eb:b3` 在 `_airdrop._tcp.local` PTR 查询的 Known-Answer 中回传本机 `f85b1b920e78._airdrop._tcp.local`（TTL 120，多轮重复）；随后直接查询本机实例的 TXT 两次（另一轮查询 SRV 与 `s3bridge.local` AAAA）；并在 +39.461 s 起向本机链路本地地址的 TCP 端口 8771 发起 SYN（诊断轮 46 个 SYN、13 个源端口，含重试）。mDNS 响应均由驱动 `ESP_OK` 提交，查询队列 0 丢弃，无解析错误或复位。这满足 M4-A/H1 的“iOS 发现并解析 S3 的 AirDrop DNS-SD 服务记录”。
- **当时的断点**：纯发现配置没有 AWDL 上的 TCP 监听，iPhone 的 SYN 没有收到 SYN-ACK，因此未完成 TCP 三次握手、TLS 或 `/Discover`。后续 M4-B 实验已把该断点推进到 TCP/TLS 1.2 与入站 `/Discover` 明文请求，见下一节；当时原生面板仍未把 S3 列为设备，后续两次用户 UI 观察与当前固件边界见“用户两次 UI 观察”一节。
- **真实 Apple 接收者对照（同轮被动抓取）**：iPhone 自身发出 `957afbe2b208._airdrop._tcp.local`，TXT `flags=111611`、TTL 4500、SRV 端口 8770、目标为 UUID `.local`，附加 NSEC(type 47)，并同时通告 `_services._dns-sd._udp.local PTR -> _airdrop._tcp.local`。本机仍使用 OpenDrop 历史匿名基线 `flags=136`/8771/TTL120；该基线已被当前 iPhone 接受并触发 TCP 尝试，但 TTL/TXT/端口/附加记录差异是否影响原生 UI 展示尚未知，不能直接等同于现代 Apple 接收者 profile。
- **协议研究已知事实与未知**：观测到 iPhone 使用标准 DNS-SD 多问查询、Known-Answer 抑制、PTR→实例 TXT/SRV 与主机 AAAA 解析、TCP 目的端口 8771；同时出现 `s3bridge.local` A(type 1) 查询，但 AWDL 路径为 IPv6 链路本地，本机没有 IPv4 A 记录且未伪造，仍收到 iPhone 对 IPv6 地址的 SYN。espDrop `d80c714` 的 receiver-oracle 使用自签实验证书与 `/Discover` 响应，但公开文档称原生 macOS discoverability 与后续 TLS 请求尚未硬件确认；不能把其代码或 self-signed TLS 连通等同于 iPhone 原生 UI 通过，也不能伪造 Apple 身份。

## 2026-12-18 M4-B 实测：自签 TLS 1.2 与入站 `/Discover`

- **iPhone 对随机 DNS-SD 实例的表现并不稳定**：`awdl_airdrop_tls` 关闭 BLE、每次启动随机 12 位实例 ID。最终轮 `f04bf69356c7` 中 iPhone 完成 PTR/实例 TXT 解析并发起 TCP，说明固定 MAC 派生实例不是发现的必要条件；但第三轮 `6f84bd175743` 只得到 1 次匹配 PTR 应答，SYN 在应答之前已出现，后续没有针对新实例的 TXT/SRV 查询，且未完成 TLS/未显示 UI。随机实例可促使部分轮次重新解析，但不保证清除缓存或带来展示。
- **TCP 与 TLS 1.2 实际可达**：`m4b_run1_tls.log` 中旧版服务器先后报告 2 次完整 `AIRDROP-TLS-CONNECTED`（`TLSv1.2`，`TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384`），但服务器最后的 TLS 记录发送过慢，iPhone 未发 HTTP 即 RST。`m4b_run4_scheduled.log` 在同步窗口批量发送、`TCP_NODELAY` 后，于连接源端口 62780 完成握手；公开自签 RSA-2048 证书（CN=`s3bridge-lab-invalid`，`lab_self_signed=1`）可被该 iPhone 接受用于 TLS 1.2 握手，且 iPhone 随后发来应用数据。
- **明文 AirDrop 请求结构（实测）**：TLS 1.2 会话内解密出 `POST /Discover HTTP/1.1`、`User-Agent: AirDrop/1.0`、`Connection: close`、`Transfer-Encoding: chunked`。客户端随后发送 TLS 记录级 128/1400/1400/1159 B（含 chunked 请求体）；本轮没有请求客户端证书（`peer_cert_bytes=0`），也没有协商 ALPN 的证据。该结果给出比 OpenDrop 历史模型更具体的当前 iPhone 入站请求头与 chunked 传输事实。
- **响应闭环未证实**：旧版在只收到 99 B 头时就发送 `Content-Length` 200 匿名 binary plist 并关闭，未消费 chunked 请求体；最终本机因未读数据 RST，无法判断 iPhone 是否接受 200、是否发 `/Ask`。最终代码已加入有界 chunked 解码（8 KiB）并读至终止零块后再应答，但后续实机轮次未再次完成 TLS 握手，因此最终响应处理仅有构建证据。
- **当前可靠性与身份边界**：TCP/TLS 会话建立依赖 AWDL 对端可发送窗口与 ESP32 RSA 私钥运算/多段 TLS flight 就绪时机；单次成功不等于可重复。自签证书通过 TLS 层并触发 `/Discover` 不等于 Apple 身份验证通过；尚未验证 `/Ask`、`/Upload`、Apple ID Validation Record 或 iCloud 身份证书；原生 UI 展示条件见下节用户观察，仍不能把自签证书或 UI 出现视为身份验证通过。涉及 Apple 私有身份只以合法取得的测试身份与公开资料为边界，不伪造 Apple 身份。

## 2026-12-18 用户 UI 观察、轮间改动与当前最终固件边界

- **用户的间歇性观察（含最新阴性补充）**：用户此前确认“M4-B 第二轮验证”和“M4-B 最终轮采集”时目标 iPhone 原生 AirDrop UI 出现过 `s3bridge`；最新补充“M4-B 第三轮（新实例）”没有出现，最终轮采集之后各轮也没有再出现。阳性只说明该 iPhone 在对应实验配置/构建上曾列出本机，不能证明展示可重复，更不能外推到当前最终固件；H3 对当前固件尚未通过。
- **第二轮验证（`m4b_run2_fast.log`）**：固定实例 `f85b1b920e78`、低延迟直发 + `TCP_NODELAY` 实验变体、BLE 关闭。日志有 2 次匹配 mDNS PTR 查询、2/2 应答 `ESP_OK`、93 个 Echo Reply，但**没有新的 `AIRDROP-TLS-CONNECTED` 或 HTTP 请求**，仅 1 个来自旧源端口 57477 的 flags `0x19` 入站 TCP 段。因此该轮 UI 出现不能归因于本轮新完成的 TLS 或 `/Discover` 响应接受；可能与 mDNS 记录、此前会话缓存或二者组合有关，展示的准确时点未记录。
- **轮间改动 A：第二轮 → 第三轮（新实例，`m4b_run3_fast.log`）只增加随机实例**：新增 Kconfig `BRIDGE_AIRDROP_RANDOM_SERVICE_ID`（默认 n）；`awdl_echo` 启用后用 `esp_random()` 生成 6 个非全零字节并映射为 12 位十六进制实例 ID，未启用仍由 STA MAC 派生；IPv6 链路本地地址、主机 `s3bridge.local`、端口 8771、flags 136 不变；`experiments/awdl_airdrop_tls/sdkconfig.defaults` 打开该项，因此 build3 全量重编（1083 步）。**此区间未改 TX 调度、TCP/TLS/HTTP 逻辑**，第三轮仍为低延迟直发 + `TCP_NODELAY`。第三轮随机实例 `6f84bd175743`：仅 1 次匹配 mDNS PTR 应答（+43.244 s），但首个 SYN 在 +2.264 s 已到达，说明 iPhone 很可能复用此前缓存的 host/IP/端口；共 34 个 SYN、143 个 `AWDL-NETIF-TX` 均 `ESP_OK`，但 0 次 `AIRDROP-TLS-CONNECTED`、0 次 HTTP，27 个发往 iPhone 的 flags `0x14` RST，多个 `AIRDROP-TLS-RESULT tls=0`（status 如 `-26624`、`-80`）。**用户确认本轮 UI 没有出现 `s3bridge`**；仅随机实例并未保证重新解析、握手完成或展示。
- **轮间改动 B：第三轮 → 最终轮采集（`m4b_run4_scheduled.log`）改回同步窗口批量发送**：移除 `awdl_netif_tx` 立即发送任务，恢复 `awdl_netif_flush_tx(self_mac, &wifi_sequence, &awdl_sequence, 10)` 并在 `awdl_echo` 的 `wait_until_us(scheduled)` 之后、对端 channel-6 窗口开始时一次批量发出（最多 10 帧），与 Echo 共用 Wi-Fi/AWDL 序号；删除 netif 私有序号。`TCP_NODELAY` 与随机实例保留；chunked 解码器此时尚未加入。该轮是唯一同时有完整 TLS/Discover 与 UI 观察的轮次；从代码意图看，同步窗口批量发送让 lwIP 排队的多帧 TLS flight 在同一对端窗口一起发出，可能是握手完成的原因，但只是单次样本、未做受控对照。
- **最终轮采集（`m4b_run4_scheduled.log`）**：随机实例 `f04bf69356c7`、同步窗口批量发送 + `TCP_NODELAY`、BLE 关闭。日志有 6/6 mDNS 应答、71 个 Echo Reply、TCP 源端口 62780 → 8771、+47.654 s `AIRDROP-TLS-CONNECTED`（TLS 1.2，自签实验证书）、+48.624 s 解出入站 `POST /Discover HTTP/1.1`（`User-Agent: AirDrop/1.0`、`Connection: close`、`Transfer-Encoding: chunked`）；用户确认同轮 UI 显示 `s3bridge`。但该轮固件尚未读取 chunked 请求体，收到 99 B 头即发送 200 并关闭，随后入站数据未读导致本机 RST；因此 UI 观察不能证明 200 响应被 iPhone 采纳，也不能证明自签证书或完整响应是展示的充分/必要条件。
- **最终轮之后（run5–run8）未再出现**：run4 后先给 `airdrop_tls` 加入有界 chunked 解码器（8 KiB，读至终止零块后才发 200；run5 `39df387a632e`，5 次 mDNS 应答、41 个 TX，0 次 TLS/HTTP）；随后 run6/7 实验“同步窗口内 250 ms 门控即时发送”任务（run6 `b88be10e060a`，7 个 TX；run7 `56e86c1a048b`，1 次 mDNS 应答、45 个 SYN、93 个 TX、18 个 RST；均 0 次 TLS/HTTP）；最后回退为同步窗口批量发送作为当前 HEAD 最终固件（run8 `57792bbfdd9e` 仅启动检查、无手机活动）。**用户确认最终轮之后各轮也未再出现 `s3bridge`**。run5 从未到达 `AIRDROP-TLS-CONNECTED`/`/Discover`，新 chunked 响应路径未执行，故后续未显示不能归因于 chunked 解码器或 200 响应；更直接的观察是完整 TLS 握手不再稳定完成，AWDL 窗口时序与缓存仍是主要嫌疑，但未做单变量对照。
- **当前最终固件复验结果（阴性）**：当前 HEAD 源码为“`TCP_NODELAY` + 随机实例 + 独立 chunked 解码模块 + 可切换 BATCH/IMMEDIATE/GATED 发送调度”；默认 BATCH 镜像 `0xd7c70`（883,824 B）已烧录。`m4b_run11_batch_live.log`（随机实例 `46ca7ec784ba`）中目标 iPhone `ea:93:60:95:eb:b3` 在 +8.944 s 出现（RSSI −31 dBm），15 条 `AWDL-MDNS-Q`、5 个 mDNS 应答 `ESP_OK`、59 条 `AWDL-TCP-RX`（12 个 SYN 相关记录）、80 个 `AWDL-NETIF-TX` 为 `ESP_OK`；但 **0 次 `AIRDROP-TLS-CONNECTED`、0 次 HTTP**，9 个连接 `AIRDROP-TLS-RESULT tls=0`（8 个 status `-80`、1 个 `-26624`），用户确认**未看到 `s3bridge`**。IMMEDIATE 镜像 `0xd7c80` 的 `m4b_run13_immediate_live.log`（随机实例 `87c5221a54f7`）中目标 iPhone 在 +8.944 s 出现（RSSI −34 dBm），13 条 mDNS-Q、5 个应答 `ESP_OK`、26 条 TCP-RX（4 个 SYN 相关记录）、可见 31 个 TX `ESP_OK`；仍为 **0 次 TLS/HTTP**，2 个连接 `tls=0`（status `-80`、`-26624`），用户确认**未看到 `s3bridge`**。GATED 当前构建尚无本轮匹配重测；历史 run7 同为阴性。首轮 `m4b_run10_batch_live.log` 未检测到目标 iPhone（0 Echo Reply/0 mDNS/0 SYN），判为无效轮次，不计入 UI 阴性。当前板卡已恢复默认 BATCH `0xd7c70`，启动日志 `mode=batch`（`m4b_run14_restore_batch_boot.log`，随机实例 `ca3a322f32f5`）。此前 run5–run7 亦未达到 `AIRDROP-TLS-CONNECTED`，故当前源码无 TLS/Discover 闭环或 UI 展示确认，M4-C/H3 对当前源码与 M4 里程碑均尚未通过验收。
- **结论与边界**：匿名 mDNS/自签实验 profile 在该 iPhone 的第二轮与最终轮采集时被观察到原生 UI 列出 `s3bridge`，但只增加随机实例的第三轮没有出现、最终轮之后也没有再出现；当前 BATCH 与 IMMEDIATE 有效复验也未显示，展示不可重复，触发时点、mDNS 缓存与先前会话的贡献、证书/Discover 响应的因果关系均未确定。当前失败不只是 UI 不显示：目标 iPhone 已到达 mDNS/TCP，但默认 BATCH 与 IMMEDIATE 在当前轮次都未完成 TLS 握手；单一切换发送模式不足以恢复。Apple 身份验证、完整 Discover 200 响应被接受、`/Ask`、`/Upload` 与文件接收均未验证；不伪造 Apple 身份或验证记录。下一步优先排查 AWDL 窗口/重传/日志下 TLS 握手稳定性并补 GATED 匹配对照；完整响应/身份及 M5 属 M4 验收外后续研究。

## 后续协议证据

| 待验证项 | 需要留下的证据 |
| --- | --- |
| Wi-Fi 被动接收 | 固定信道、已知测试流量与管理帧和数据帧计数 |
| 公共原始帧接口 | 驱动版本、支持的帧类别及受控试验结果 |
| AWDL 链路 | 信道和时序能力、邻居状态及 IPv6 链路连通性 |
| 原生设备发现 | iPhone 型号、iOS 版本和原生 AirDrop 列表中的发现记录 |
| AirDrop 接收 | 发起与确认会话、TLS 资源占用及真实小文件接收 |
| 浏览器中继 | 并行链路行为、有界内存峰值、断线清理、文件长度和 SHA-256 |

Espressif 公开接口文档列出了 `esp_wifi_80211_tx()` 支持的帧类别，并说明加密帧及 QoS 帧不受支持。被动计数只能作为接收能力的初步证据。ESP32-S3 的 Wi-Fi 与 BLE 共享 2.4 GHz 射频，官方共存表将 SoftAP 有客户端时配合 BLE 的表现标为可能不稳定，需按实验对比。 [Wi-Fi 驱动文档](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/wifi-driver/wifi-vendor-features.html) · [v5.5 射频共存文档](https://docs.espressif.com/projects/esp-idf/en/release-v5.5/esp32s3/api-guides/coexist.html)

参考项目分别用于调研嵌入式 AWDL、外部射频桥和浏览器侧实现。espDrop 提供 S3 独立链路对照，AirBridge 提供 USB 串口传输参考。本项目的 USB CDC-NCM 网卡和 HTTP 下载按实机矩阵单独验收。 [espDrop](https://github.com/Krydix/espDrop) · [omdrop-owl-windows](https://github.com/dantdmdarealguy/omdrop-owl-windows) · [AirBridge](https://github.com/tianrking/AirBridge)
