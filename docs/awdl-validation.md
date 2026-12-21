# S3 实机验证矩阵

分别验证 S3 与 iPhone 的双向 AWDL 链路，以及 Windows 经 USB 网卡下载，再验证两条链路能否同时工作。实机已完成 M0、M1 无线基线、M2.1 被动接收、**M2.3 双向 IPv6**（三轮 20/19/18 个匹配 Echo Reply）、**M3 USB 单项及并行**，以及 M4 的多层阶段结果：M3 中 Chrome 真实保存 64 KiB 附件并哈希匹配、物理拔插后恢复；A 基线三轮 20/19/18；B USB 空载三轮 16/15/19；C USB 下载三轮 18/14/18，每轮 4 次完整下载均哈希匹配且下载前/中/后均有回复。**M4 尚未按当前最终固件通过**：M4-A/H1 已实机确认 iPhone 在 Known-Answer 回传本机 PTR、继续查询实例 SRV/TXT/AAAA 并向 8771 发起 TCP SYN；M4-B/H2 在较早实验接收端完成 TCP 三次握手、TLS 1.2 自签实验会话并解出明文 `POST /Discover HTTP/1.1`（`User-Agent: AirDrop/1.0`、`Transfer-Encoding: chunked`）；M4-C/H3 仅有间歇性 UI 观察——用户此前确认“M4-B 第二轮验证”与“M4-B 最终轮采集”时原生 AirDrop UI 出现过 `s3bridge`，但“M4-B 第三轮（新实例）”没有出现，最终轮采集之后各轮也没有再出现。**第二轮与最终轮使用的是较早的实验固件变体（第二轮日志无新 TLS/HTTP 完成，最终轮是提前 200 后 RST 的旧版）；当前 HEAD 默认 BATCH 0xd7c70 已烧录并完成有效实机复验（`m4b_run11_batch_live.log`）：目标 iPhone 可达 mDNS/TCP，但 9 个连接均未完成 TLS、0 HTTP、用户未看到 `s3bridge`；IMMEDIATE 0xd7c80 对照（`m4b_run13_immediate_live.log`）同样未完成 TLS、未显示；GATED 仅有历史 run7 阴性记录，板卡已恢复默认 BATCH**；因此这些观察只说明较早特定实验构建曾间歇性被 iPhone 列出，当前源码不能显示，也不证明完整 Discover 200 响应被采纳、Apple 身份验证、`/Ask`、`/Upload` 或文件接收通过。 [实验日志](experiment-log.md)

## 测试准备

- 使用自有开发板、iPhone、Windows 电脑和 USB 数据线。记录 S3 板型、芯片版本、Flash 和 PSRAM 容量、串口、固件提交、ESP-IDF 版本、iPhone 型号及 iOS 构建号、Windows 和浏览器版本。
- 第一轮从 2.4 GHz 信道 6 开始。对比各工况时保持距离、设备位置、iPhone Wi-Fi/BLE 开关、AirDrop 界面与发现模式一致。出现 AirDrop Code 提示时记下是否出现和出现阶段。
- 每个 AWDL 工况独立做三轮，每轮至少 60 秒。记录各轮实际起止时间、主信道、有效样本和失败现象。用独立抓包设备时同时记录其位置及监听信道，证据要能区分本地发送和对端响应。
- 每轮统计启动和传输期间的当前可用堆、最低可用堆、最大内部连续块。对应时间轴记录相关链路的接入、掉线、重连、下载失败和设备重启。

## M0 / M1 · 上板基线

| 步骤 | 操作 | 通过条件 |
| --- | --- | --- |
| M0 | 用实际串口烧录官方 ESP32-S3 Hello World，打开串口监视器 | 启动日志能确认芯片和 Flash 容量，正常打印 Hello World |
| M1.1 | 运行 [BLE 单项](../experiments/ble_scan/README.md)，用 BLE 调试工具扫描、读取特征并重连 | 完成一次可复现的发现、读取和重连，记录堆内存 |
| M1.2 | 运行 [Wi-Fi AP 单项](../experiments/wifi_ap/README.md)，用无线客户端连接热点并保存模拟附件 | 浏览器加载状态页并保存 64 KiB 测试附件。Windows 经 USB 的下载校验见 M3 |
| M1.3 | 运行 [BLE 与 Wi-Fi 共存](../experiments/ble_wifi_coexist/README.md)，在连接热点时重复 BLE 读取和下载 | 两项均能完成，记录失败次数、掉线和内存低点作为后续对比基线 |

## M2 · SoftAP 关闭时的 AWDL 双向链路

| 步骤 | 操作 | 通过条件 |
| --- | --- | --- |
| M2.1 被动接收 | 用 [固定信道帧计数](../experiments/wifi_raw_frame/README.md) 建立基线，再用同一配置观察 iPhone 打开原生 AirDrop 列表后的变化 | S3 已在信道 6 复现三轮 PSF/MIF 接收及同步参数解析。当前日志按采集窗口汇总，保留信道、时间戳和信号强度 |
| M2.2 链路同步与发送 | 运行 [AWDL 发送探测](../experiments/awdl_tx/README.md)，保持 SoftAP 关闭，对自有 iPhone 发送受控动作帧 | 分别记录驱动返回、发送完成和空口证据，获得可用于下一步的对端与链路状态 |
| M2.3 双向 IPv6 | 在同一 AWDL 链路上发起可关联的 IPv6 请求，核对 iPhone 源地址和响应标识。若目标场景不应答 ICMPv6，选用已在对照端复现的双向 IPv6 交互 | 三轮各有一次可关联的真实对端响应。仅有发送回调、广播帧或邻居表项时，仍标记为待验证 |

M2.2 的发送路径由 [AWDL 发送探测](../experiments/awdl_tx/README.md) 提供：station 模式、固定信道、周期发送受控动作帧，同时保留被动接收计数。2026-12-17 已烧录上板，三轮约 62 秒采集的 `built/sent` 为 605/605、606/606、605/605，`failed` 均为 0，堆保持稳定；接收侧同时捕获到外部对端的 AWDL PSF/MIF 与信道序列，但这些不是本机帧的空口证据。随后 M2.3 的真实 Echo Reply 证明同一块 S3 的 AWDL 出站链路与对端响应均可达，提供了对端侧正向证据；原始 `awdl_tx` 广播 PSF 本身未被独立抓包观察，因此该广播探测仍只记录驱动接受。若没有目标 iPhone 的有效正对照，记录为证据不足。重复失败时优先定位信道、收发、同步及数据交付，必要时在同一块 S3 上用 espDrop 的探测配置做对照，并记录该配置的 SDK 和内存要求。

M2.3 的同步发送与数据面由 [AWDL 同步 IPv6 Echo 探测](../experiments/awdl_echo/README.md) 提供：解析对端 MIF 的同步、选举 v2、版本与逐字 16 时隙信道计划，在其 channel-6 窗口内发送回显同一计划的 MIF、NS 和 ICMPv6 Echo Request，并在接收侧按 BSSID/LLC/AWDL 数据头/ICMPv6 类型与 identifier 匹配回包。2026-12-17 首轮对 `82:9f:18:25:88:aa`（RSSI −69 dBm）无回包；打开目标 iPhone AirDrop 后 `auto` 选中 `ea:93:60:95:eb:b3`（−24 至 −27 dBm），最终三轮各 65 秒收到 20、19、18 个匹配 Echo Reply，源地址均为该 MAC 派生的 `fe80::e893:60ff:fe95:ebb3`，三轮同时收到 20、18、16 个 Neighbor Advertisement。三轮均远满足“各有一次真实可关联响应”，因此 M2.3 通过。待补记录为 iPhone 型号及 iOS 构建号；该结果不代表 mDNS、TCP/TLS 或 AirDrop 文件协议可用。

## M3 · USB 网卡单项与 AWDL 并行

[USB 单项](../experiments/usb_ncm/README.md)可先于 M2.3 进行。保持 SoftAP 关闭，在无可用 Wi-Fi 的 Windows 11 电脑上接入 S3 原生 USB 口。确认设备管理器识别 CDC-NCM 网卡并加载系统驱动，Windows 从该接口获得 IPv4 地址，浏览器能通过该接口打开状态页并下载 64 KiB 测试附件。核对长度及 SHA-256，记录地址、驱动、耗时及 USB 插拔后恢复下载的结果。

2026-12-17 实测：Windows 原生 USB 口枚举为 `UsbNcm Host Device`，加载 `usbncm.inf` 并取得 `192.168.73.2/24`；状态页与 `/api/status` 返回 200，`/demo-download` 连续 5 次均为 65,536 字节且 SHA-256 匹配，单次 0.17–0.25 秒。2026-12-18 补齐：无头 Chrome 159.0.8154.59 渲染状态页并点击下载，浏览器报告完成、落盘 65,536 字节且 SHA-256 匹配；物理拔插原生 USB 后重新枚举、DHCP 恢复 `192.168.73.2`，页面与下载均恢复（200、65,536 字节、哈希匹配、约 0.289 秒）。M3 USB 单项通过。

USB 单项和 M2.3 均通过后，使用同一个 AWDL 探测程序、iPhone 和信道设置。保持 SoftAP 关闭，只改变 USB 网卡及 Windows 下载负载。

| 工况 | 操作 | 通过证据 |
| --- | --- | --- |
| A · 独立基线 | 停用 USB 网卡，重复 M2.3 | 三轮均有匹配的 iPhone 响应 |
| B · USB 空载 | Windows 通过 USB 网卡获取地址，打开状态页后保持空闲，重复 IPv6 探测 | 三轮均有匹配响应，USB 接口保持连通 |
| C · USB 下载 | Windows 反复保存 64 KiB 附件，在每轮至少一次下载进行时发起 IPv6 探测 | 三轮均能在下载前、下载期间和下载后关联对端响应。每轮至少一个完整附件长度及 SHA-256 匹配，期间无掉线或重启 |

若 64 KiB 下载在实机上短到无法覆盖探测时点，延长测试数据源的持续时间或控制 Windows 端读取速度，使用对应的预期长度和哈希重新验证。下载和对端响应必须有重叠的时间证据。

2026-12-18 并行实测（组合固件在 USB NCM 之外同时运行 `awdl_echo`，目标 iPhone `ea:93:60:95:eb:b3`，信道 6，每轮 65 秒）：

| 工况 | 轮次结果 | USB / 下载证据 | 最低可用堆（B） | 最大内部连续块（B） | 判定 |
| --- | --- | --- | ---: | ---: | --- |
| A 独立基线 | 2026-12-17 单用途 `awdl_echo`（无 USB NCM 代码）三轮回复 20 / 19 / 18 | 原生 USB 未提供 NCM；日志无 `usb_ncm` | 278,220–280,224 | 245,760 | 通过 |
| B USB 空载 | 回复 16 / 15 / 19；每轮 20 组发送三帧均被驱动接受 | 每轮启动后状态页/status 200，空闲 65 秒后 /api/status 仍 200 | 244,188–244,756 | 204,800 | 通过 |
| C USB 下载 | 回复 18 / 14 / 18；每轮 4 次节流约 1.5 秒的下载均 200、65,536 字节、SHA-256 匹配；回复分布在下载前/中/后：C1 1/7/10、C2 2/6/6、C3 2/8/8；下载期间 Echo TX：7/10/10 | 轮末 /api/status 均 200，无掉线或异常复位 | 243,208–244,320 | 204,800 | 通过 |

C1 第 12 组在并行下载负载下发送时点迟到 1,165 µs，仍被驱动接受并收到对应 Echo Reply；其余观测迟到均较小。B/C 每轮启动期仅见固定的 2 MB 镜像头/16 MB 实物 Flash 与 TinyUSB 默认描述符提示，无运行时错误。M3 里程碑通过，详细时间戳、JSON、串口日志与浏览器结果为 2026-12-18 记录，见 [实验日志](experiment-log.md)。

## M4 · 原生 AirDrop 发现与接收端协议（进行中，当前最终固件尚未通过验收）

目标：用户自己的 iPhone 在原生 AirDrop 面板中看到 ESP32-S3，并能明确指认其名称。**用户此前确认“M4-B 第二轮验证”和“M4-B 最终轮采集”时 iPhone 原生 AirDrop UI 出现过 `s3bridge`；但“M4-B 第三轮（新实例）”没有出现，最终轮采集之后各轮也没有再出现。** 因而只有间歇性的正面观察，且对应较早的实验固件变体；**当前 HEAD 默认 BATCH 0xd7c70 已烧录并有效复验（run11）：mDNS/TCP 可达但未完成 TLS、用户未看到 `s3bridge`；IMMEDIATE 0xd7c80 对照（run13）同样阴性；GATED 尚无本轮匹配重测；板卡已恢复默认 BATCH。M4-C 对当前固件与主里程碑 M4 尚未通过。** 下一步先排查当前固件 TLS 握手不稳定并完成模式对照，再继续目标外研究。早期 M4-A 发现诊断轮当时未见 UI 的历史记录保留于下文，不再代表最新状态。

2026-12-18 已做工作与实测：[awdl_airdrop 实验](../experiments/awdl_airdrop/README.md) 在 `awdl_echo` 调度上加入匿名 `_airdrop._tcp.local` mDNS 公告（PTR/SRV/TXT flags=136/AAAA）、查询解析与低延迟应答、MIF 内嵌 PTR/SRV/TXT 服务记录、BLE Continuity `0x05` 广播。最终稳定运行 90 秒：80/80 公告帧与 Echo 组驱动 OK，目标 iPhone 的 11 次 mDNS 查询产生 9 次即时应答、57 个 Echo Reply，无复位/看门狗；但用户确认 iPhone AirDrop 面板始终未出现 `s3bridge` 或类似提示。修复了过程中实际暴露的 `awdl_echo` 栈溢出（5,120→10,240 B）与 mDNS 应答任务忙等看门狗（`pdMS_TO_TICKS(1)==0`→`vTaskDelay(1)`）。

### 2026-12-18 分层诊断实机结果（M4-A 达成，M4-B 断点明确）

新增完整 mDNS 报文解析（问题、PTR/SRV/TXT/AAAA/未知记录、压缩名、Known-Answer）、按 QTYPE 掩码定向应答、RFC 6762 旧式单播事务 ID/问题回显/TTL≤10、4 深度应答队列、TCP SYN 只读观测，并修复最小 37 字节 PTR 查询因旧 IPv6 长度阈值被丢弃的问题。固件在 ESP-IDF v6.1.1 下零告警构建，镜像 1,037,232 字节、分区余 49%；7 项主机测试全部通过；COM5 烧录校验通过。实机日志 `m4a_run3_tcp.log`（115 秒采集，`awdl_airdrop_ble`，500 组窗口，BLE 开启）：

- 对端 iPhone `ea:93:60:95:eb:b3` 在 +30.591 s 被选为目标（RSSI −30 dBm）；采集窗口内收到 101 个匹配 Echo Reply，无复位、看门狗、栈溢出或 mDNS 解析错误。本机 mDNS 响应 6/6 提交驱动 `ESP_OK`，查询队列无丢弃。
- **iPhone 已接收、解析并缓存 S3 的 DNS-SD**：+39.521 s 起 iPhone 查询 `_airdrop._tcp.local` PTR；其 Known-Answer 段包含本机 `_airdrop._tcp.local PTR -> f85b1b920e78._airdrop._tcp.local`（TTL 120，之后多轮重复）。+41.611 s 与 +42.651 s iPhone 直接查询 `f85b1b920e78._airdrop._tcp.local` 的 TXT；另一轮 `m4a_run2_phone.log` 在 +87.521 s 查询同一实例 SRV 与 `s3bridge.local` AAAA。该证据越过“驱动发送成功”，证明确实到达 iOS mDNS 解析器并被纳入后续解析。
- **iPhone 已尝试连接广告端口**：+39.461 s 起至 +110.771 s，收到来自 `ea:93:60:95:eb:b3`、目的端口 8771 的 46 个 TCP SYN 段（首包 flags `0xc2`，重试 `0x02`），来自 13 个临时源端口 `62754, 62755, 62756, 62757, 62759, 62761, 62762, 62763, 62764, 62766, 62767, 62768, 62769`。全部为本机观察到的入站 SYN，没有非 SYN 的后续 TCP 段。固件尚无 AWDL TCP 监听，故没有 SYN-ACK、TLS ClientHello 或 `/Discover`。
- **同期真实 iPhone 的 AirDrop mDNS 公告已作为对照记录**：其自身实例 `957afbe2b208._airdrop._tcp.local`、TXT `flags=111611`、TTL 4500、TCP 端口 8770、目标 `<UUID>.local`、附加 NSEC(type 47)。本机仍使用 OpenDrop 历史匿名基线 `flags=136`/8771；该差异不阻碍 iPhone 后续查询与 TCP 尝试，不能据此断言其对所有 iOS 版本或 UI 展示等价。
- 还观察到 iPhone 查询 `s3bridge.local` 的 A(type 1)；本机仅提供 IPv6 链路本地 AAAA，未伪造 A 记录，iPhone 仍向 S3 的链路本地 IPv6 发起 TCP SYN。

**判定：** M4-A/H1 已在服务发现接受性层面达成——iOS 发现并解析了 S3 的 DNS-SD 记录，且继续到 TCP 连接尝试。M4-B/H2 尚未建立，当前直接断点是 AWDL 上缺少 TCP 监听与 SYN-ACK；M4-C/H3 原生 UI 仍以用户面板明确显示 S3 为唯一通过标准。BLE 广播启动成功仍不等同于 iPhone BLE 侧可见性/角色已被独立验证；本轮证据不依赖该点。

### 2026-12-18 M4-B 阶段结果：AWDL TCP/TLS 1.2 与入站 `/Discover` 请求

新增 [awdl_airdrop_tls 实验](../experiments/awdl_airdrop_tls/README.md)、`awdl_netif` 与 `airdrop_protocol` 实验组件：独立 Ethernet 形态 ESP-NETIF 接入 lwIP，端口 8771 监听 IPv6/TCP；mbedTLS 4.1.1 TLS 1.2 服务端使用公开自签 RSA-2048 实验证书（CN=`s3bridge-lab-invalid`，非 Apple 身份，不含 Apple 验证记录）；关闭 BLE 释放 RAM；每次启动随机 12 位 DNS-SD 实例 ID；仅实现匿名 `/Discover`，不实现 `/Ask`、`/Upload` 或文件写入。当时全部 7 项主机测试通过；该轮最终固件在 ESP-IDF v6.1.1 下编译成功，镜像 0xd7ae0（883,424 B），应用分区剩余 57%；后续将 chunked 解码提取为独立模块并新增测试后为 8/8，再加入可切换发送调度模式后默认 BATCH 构建为 0xd7c70（883,824 B，余 56%）。随后已烧录复验：run11 默认 BATCH 未完成 TLS、用户未显示；run13 IMMEDIATE 同样阴性；板卡已恢复默认 BATCH。实机证据：

- **TCP 三次握手与 TLS 1.2 已建立**：`m4b_run1_tls.log` 中 iPhone 与旧版服务器有 2 次完整 `AIRDROP-TLS-CONNECTED`（connection 3 源端口 62683；connection 9 源端口 62697），均为 `TLSv1.2 / TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384`、`peer_cert_bytes=0`；但当时服务器最后一段 TLS flight 发送延迟，iPhone 随后 RST，未发送 HTTP。76 个网络出站帧均 `ESP_OK`、无复位/看门狗。
- **入站 AirDrop 请求已解出**：`m4b_run4_scheduled.log`（同步窗口批量发送 + `TCP_NODELAY` + 随机实例 `f04bf69356c7`）中，iPhone 从源端口 62780 连接 8771；服务器时钟 +47.654 s 报 `AIRDROP-TLS-CONNECTED`（`TLSv1.2`、同 cipher、自签实验证书、未请求客户端证书），+48.624 s 解出 `POST /Discover HTTP/1.1`、`User-Agent: AirDrop/1.0`、`Connection: close`、`Transfer-Encoding: chunked`。该轮 6/6 mDNS 应答 `ESP_OK`、71 个 Echo Reply、24/24 网络出站帧 `ESP_OK`，最低可用堆 153,984 B、最大内部连续块 131,072 B，无复位/看门狗。
- **完整响应闭环未证实**：产生 `m4b_run4_scheduled.log` 的固件收到 HTTP 头即返回 200 并关闭，未读取 chunked 请求体，最终本机以 RST 结束；iPhone 是否采纳 158 B 响应、是否继续 `/Ask` 均未知。随后已实现有界 chunked 解码（8 KiB，读至零块后再应答）并编译入最终固件；后续 `m4b_run5_discover.log` 等轮次因 AWDL 可发送窗口与 RSA 签名就绪时刻错位，未再次达到 `AIRDROP-TLS-CONNECTED`，因此**最终 chunked 解码与完整 200 应答仅有构建证据，无实机闭环证据**。
- **身份与 UI 边界（经用户观察与最新实机阴性补充更新）**：公开自签实验证书已足以在较早有效轮次让该 iPhone 完成 TLS 1.2 并发送明文 `/Discover`，但未验证 Apple 身份/证书约束，未出现 `/Ask`、`/Upload` 或文件传输。用户此前确认“M4-B 第二轮验证”（`m4b_run2_fast.log`）与“M4-B 最终轮采集”（`m4b_run4_scheduled.log`）时原生 UI 出现过 `s3bridge`；“M4-B 第三轮（新实例，`m4b_run3_fast.log`）”没有出现，最终轮采集之后各轮（`m4b_run5_discover.log`、`m4b_run6_gated.log`、`m4b_run7_gated.log`、`m4b_run8_final.log`）也没有再出现。第二轮使用固定实例 `f85b1b920e78`、低延迟直发 + `TCP_NODELAY`，2/2 mDNS 应答、93 个 Echo Reply，但**没有新的 `AIRDROP-TLS-CONNECTED` 或 HTTP 请求**（仅 1 个来自旧源端口 57477 的 flags `0x19` 段）；第三轮只增加随机实例（`6f84bd175743`），仍为低延迟直发 + `TCP_NODELAY`，日志仅 1 次匹配 mDNS PTR 应答、34 个 SYN、143 个 TX，但 0 次 TLS 连接/HTTP、27 个 RST，UI 未出现；最终轮改回同步窗口批量发送，随机实例 `f04bf69356c7` 完成 TLS 1.2 + 入站 `/Discover`，但仍是收到头部即提前发 200 并 RST 的旧版，采集时出现 UI。最终轮之后先加入 chunked 解码器（run5），再尝试 250 ms 门控发送（run6/7），最后回退为同步窗口批量发送（run8 仅启动检查、无手机活动）；run5–run8 均 0 次 TLS 连接/HTTP，UI 未再出现。**这些 UI 观察均非当前 HEAD 最终固件**，且结果不一致、不可重复。**当前默认 BATCH 0xd7c70 有效复验（run11）目标 iPhone 可达 mDNS/TCP，但 9 个连接 `tls=0`、0 HTTP、用户未看到 `s3bridge`；IMMEDIATE 0xd7c80 对照（run13）同样未完成 TLS/未显示；GATED 尚无本轮匹配重测，历史 run7 也为阴性。** 因此 UI 展示不能归因于“完整 200 响应被接受”，不能断言自签证书或随机实例是展示的必要或充分条件，也不能推断当前代码会显示；可能与 mDNS、缓存、先前会话及握手时序的组合有关，展示触发时点与所需协议层未知。多轮也表明该原型在 AWDL 单信道固定窗口下的 TCP/TLS 握手可靠性仍受发送时序限制。

**判定：** M4-B/H2 为**阶段进展、尚未完成**——较早实验固件已实机打通 TCP 监听/SYN-ACK、TLS 1.2 基础会话与入站 `/Discover` 请求；当前 BATCH/IMMEDIATE 复验反而未完成 TLS；完整 Discover 请求体解码后的 200 响应是否被 iPhone 接受、Apple 身份验证、`/Ask`/`/Upload` 与可重复性均未验证。**M4-C/H3 仅有较早实验固件的间歇性 UI 观察（原生 UI 出现 `s3bridge`）；当前默认 BATCH 0xd7c70 有效复验（run11）目标 iPhone 可达 mDNS/TCP 但未完成 TLS、用户未看到 `s3bridge`；IMMEDIATE 0xd7c80 对照（run13）同样阴性；GATED 尚无本轮匹配重测；当前固件的 H3 验收与主里程碑 M4 尚未通过。** 下一步先排查当前固件 TLS 握手不稳定并完成模式对照；M4 验收外的完整响应/身份研究及 M5 文件接收仍未开始。

### 修正后的诊断状态（2026-12-18）

- **不再使用的表述**：「已经实现 AirDrop 协议通信，只是 iOS UI 不显示」。目前有 TCP 三次握手、TLS 1.2 自签实验会话与入站 `/Discover` 明文请求，但没有完整 Discover 响应被采纳的证据、没有 `/Ask`/`/Upload` 或文件传输；曾出现的本机 HTTP 200 由 S3 实验服务发出，不能据此推断 iPhone 接受。Windows 经 USB 访问的状态页 200 与 AirDrop 应用层无关。
- **准确表述**：M4-A/H1 已实测确认；M4-B/H2 在较早实验固件已打通到“iPhone 通过自签 TLS 1.2 发来 `POST /Discover`”，但完整 chunked 请求体解析、200 响应接受、Apple 身份验证和 `/Ask` 未证实；M4-C/H3 仅在第二轮与最终轮采集时有间歇性 UI 观察（`s3bridge`），第三轮（新实例）与最终轮之后均未出现；当前 HEAD 默认 BATCH 0xd7c70 有效复验（run11）与 IMMEDIATE 0xd7c80 对照（run13）均未完成 TLS/未显示 UI，GATED 无本轮匹配重测，M4 尚未按当前源码通过。
- **不能过度推断**：早期“iOS 在 mDNS/DNS-SD 阶段即未接受设备”的假设已被 Known-Answer 与后续查询否定。UI 出现在第二轮（该轮日志无新 TLS 完成）与最终轮（TLS + 入站 `/Discover`），却在只增加随机实例的第三轮及后续轮次消失，说明展示既不能简单归因于 TLS/Discover 响应接受，也不是“随机实例即可显示”；当前 BATCH/IMMEDIATE 有效复验也未完成 TLS，说明单次模式选择本身不足以恢复握手。不能由自签 TLS 或一次 UI 出现推断 Apple 身份验证通过或展示可重复，更不能把较早实验变体的 UI 观察外推到当前最终固件。仍需区分 mDNS、缓存、TLS 握手时序与身份/展示逻辑的各自贡献。

| 层级 | 当前实测状态 | 严格结论 |
| --- | --- | --- |
| BLE | 非连接 Continuity `0x05` 广播启动并运行 120 秒；最终轮无错误 | 驱动/协议栈启动成功；尚未验证接收者角色、iPhone 端接收与采集情况 |
| AWDL | Echo Reply（M2.3 三轮 20/19/18；M4 中 75/57 等）与 Neighbor Advertisement 成功 | 链路与 IPv6 单播可达 |
| mDNS | 初轮识别查询并应答；分层诊断轮 iPhone Known-Answer 回传本机 PTR，并直接查询本机实例 SRV/TXT/AAAA；6/6 应答驱动 `ESP_OK`、0 丢弃 | **已证明 iPhone 收到、解析、缓存并继续解析本机记录**；仅“驱动接受发送”仍是更弱证据 |
| DNS-SD | PTR/SRV/TXT/AAAA 报文及 MIF 内嵌 PTR/SRV/TXT 已发送；本机 flags=136、端口 8771；同期真实 iPhone 公告 flags=111611、端口 8770、TTL 4500 | iOS 已接受本机服务用于后续解析与连接尝试；较早 M4-B 第二轮与最终轮采集时曾观察到 UI `s3bridge`，第三轮（随机实例）与最终轮之后未再出现；当前 BATCH run11/IMMEDIATE run13 目标 iPhone 仍可达 mDNS/TCP，但未完成 TLS/未显示 UI |
| TCP | `awdl_airdrop_tls` 实现 AWDL ESP-NETIF 与 8771 监听；`m4b_run4_scheduled.log` 中 iPhone 源端口 62780 与 S3 完成三次握手并进入 TLS；早期只读轮曾无监听 | **已实机建立 TCP 连接**；但多轮握手完成率受 AWDL 窗口/签名时序影响，可靠性有限 |
| TLS | 自签实验证书完成 TLS 1.2（run1 两次、run4 一次），cipher `TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384`，未请求客户端证书 | **传输层 TLS 会话已建立**；不是 Apple 身份验证，未验证 UI/Ask 所需证书或身份条件 |
| Discover | `m4b_run4_scheduled.log` 解出 `POST /Discover HTTP/1.1`、`User-Agent: AirDrop/1.0`、`Transfer-Encoding: chunked`；旧版提前发 200 后 RST，最终 chunked 解码器未获实机复验 | **入站请求已解出；完整请求体→200 响应的接受闭环待验证** |
| Ask / Upload | 未实现 | 未进入文件传输 |
| 原生 UI | 用户确认较早 M4-B 第二轮与最终轮采集时曾出现 `s3bridge`；第三轮（新实例）没有出现，最终轮之后各轮也没有再出现；当前 HEAD 默认 BATCH 0xd7c70 有效复验（run11）目标 iPhone 可达 mDNS/TCP 但未完成 TLS、用户未看到 `s3bridge`；IMMEDIATE 0xd7c80（run13）同样阴性；GATED 无本轮匹配重测；早期 M4-A 诊断轮当时未见 | **仅间歇性、不可重复的观察；当前源码 M4-C/H3 尚未通过，M4 未验收** |

### 分层验证计划：M4-A / M4-B / M4-C

原提议的新「M5/M6/M7」与本项目主计划已有的 M5 文件接收、M6 浏览器保存、M7 最终联调编号冲突。为保持里程碑编号稳定，将三个验证目标记为 **M4 的子阶段 M4-A/B/C**，分别对应假设 H1/H2/H3；主计划 M5–M7 定义不变。

| 子阶段 | 假设 | 要区分的独立事实 | 当前判定 | 下一步验收证据 |
| --- | --- | --- | --- | --- |
| M4-A · 服务发现接受性 | H1：iOS 能发现并解析 S3 的 AirDrop DNS-SD 服务记录 | ESP32 发送响应成功 / iPhone 收到 / iPhone 成功解析 DNS-SD / iPhone 后续继续请求相关记录 / iPhone 发起 TCP | **达成**：iPhone Known-Answer 携带本机 PTR TTL 120，后续查询本机实例 TXT/SRV 与主机 AAAA，并向 8771 发 SYN。BLE 侧可见性/角色未独立验证，不影响该 H1 结论 | 保留完整 QNAME/QTYPE/QTXT/原因与 Known-Answer 日志；与真实 Apple 接收者（flags=111611/8770/TTL4500）对照 |
| M4-B · 接收端协议能力 | H2：S3 具备完成 AirDrop 接收端身份验证和 Discover 交互的能力 | AWDL 上 TCP 监听 / TLS 会话 / Discover 请求与响应的数据结构 / 设备身份与证书要求 | **阶段进展、未完成**：TCP 监听/SYN-ACK、TLS 1.2 自签实验会话、入站 `/Discover` 明文请求已实机打通；完整 chunked 请求体解码与 200 响应接受未实机闭环，Apple 身份验证未验证，`/Ask`/`/Upload` 未实现 | 在成功 TLS 会话中验证 chunked 解码、完整 200 响应被接受及后续请求；评估握手时序可靠性；分别报告 TLS 与 Apple 身份验证结果，不将 TLS 连通等同身份通过 |
| M4-C · 原生 UI 验证 | H3：满足系统发现条件后，iOS 将 S3 纳入原生 AirDrop 设备列表 | BLE 观察 / mDNS 查询及后续交互 / TCP 尝试 / TLS 会话 / Discover 请求 / UI 设备记录 | **间歇性观察、不可重复，当前源码尚未通过**：较早第二轮（固定实例、低延迟直发 + `TCP_NODELAY`，无新 TLS/HTTP）与最终轮（随机实例、同步窗口批量发送，TLS 1.2 + 入站 `/Discover`，旧版提前 200/RST）采集时用户看到 `s3bridge`；第三轮（仅增加随机实例）未出现，最终轮之后的 run5–run8 也未再出现，均未再完成 TLS/Discover。**当前默认 BATCH 0xd7c70 有效复验（run11）：目标 iPhone 可达 mDNS/TCP，但 9 个连接 `tls=0`、0 HTTP、用户未看到 `s3bridge`；IMMEDIATE 0xd7c80 对照（run13）：目标 iPhone 可达、2 个连接 `tls=0`、未显示；GATED 无本轮匹配重测，历史 run7 阴性。** 展示触发与缓存/TLS 握手时序/协议层关系仍需研究 | 先排查当前固件 TLS 握手不稳定并完成 GATED 匹配对照；在可重复完成 TLS/Discover 后再复验 UI 与记录对应日志；完整响应/身份研究及 M5 不属当前 M4 验收范围 |

证据纪律：不因 ESP32 驱动返回 `ESP_OK` 推断对端接受；不因 H1 某子项成功推断 H2 或 H3；不因 TLS 握手成功推断 Apple Discover 身份验证成功；不因 H2 基础设施建立推断 UI 必然展示。涉及 Apple 私有身份机制，只以合法取得的测试设备身份与公开协议资料为边界，不以伪造 Apple 身份为目标。

## 结果判定

- M4 尚未按当前最终固件通过：M4-A 已达成，M4-B 在较早实验固件为阶段进展（TCP/TLS 1.2 与入站 `/Discover` 请求已打通），M4-C 仅有较早实验固件的间歇性 UI 观察，第三轮（新实例）及最终轮之后均未再出现；当前 HEAD 默认 BATCH 0xd7c70 有效复验（run11）与 IMMEDIATE 0xd7c80 对照（run13）均未完成 TLS、未显示 UI，GATED 无本轮匹配重测。下一步优先排查当前固件 TLS 握手稳定性并完成模式对照；M4 验收外的完整 Discover 响应闭环、Apple 身份验证、`/Ask`/`/Upload` 与 M5 文件接收仍未开始。
- USB 单项失败时，按设备枚举、IP 地址、HTTP 下载逐层定位。USB 单项和 A 通过而 B 或 C 可重复失败时，对比匹配响应、USB 链路、下载耗时与可用堆，定位并行负载下的故障。
- A 已确认而 B 未通过时，按 TCP SYN/SYN-ACK、TLS 握手、`/Discover` 请求与响应、Apple 身份验证逐层定位。先完成实验证书下的 TLS/Discover 基础连通，文件接收协议留在后续阶段。

每次结果写入 [实验日志](experiment-log.md)，至少记录工况编号、轮次、实际信道、请求和匹配响应计数、下载长度与 SHA-256、内存低点、掉线情况和日志来源。公开记录时使用设备代号，保留能关联请求与响应的相对时间和序号。
