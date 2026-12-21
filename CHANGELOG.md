# 变更记录

## 2026-12-21 · 新增 M4-B 握手时序取证与握手期静默日志单变量构建（E1 仅无效轮，未实机验证）

- **背景**：当前 BATCH `0xd7c70` 与 IMMEDIATE `0xd7c80` 有效轮均未完成 TLS；审计确认 FreeRTOS 为 100 Hz、控制台 UART 115200、默认 INFO，BATCH 在窗口内逐帧 `esp_wifi_80211_tx()` 后同步打印 `AWDL-NETIF-TX`，Wi-Fi RX 回调同步打印 `AWDL-TCP-RX`，而 `pdMS_TO_TICKS(2)` 在 100 Hz 下为 0。为把“ServerHello 是否在 AWDL 窗口内发出”的猜测变成时序证据，先只做低开销取证与日志静默两个单变量配置，不改 mDNS、MIF、TLS 协议内容或发送调度算法。
- **时序取证**：新增 [awdl_tls_trace.c](firmware/components/awdl_research/awdl_tls_trace.c) / [awdl_tls_trace.h](firmware/components/awdl_research/include/awdl_tls_trace.h)，以 160 条有界 RAM 环形缓冲记录入站 TCP（含 ClientHello 与 ACK）、lwIP 注入、`driver_transmit()` 入队、`esp_wifi_80211_tx()` 调用前后、AWDL 窗口计划/实际开始/批量结束、TLS 握手完成/结果；连接结束后才在 `AIRDROP-TLS-RESULT` 之后统一输出 `TLS-TRACE-*`，避免取证日志在握手过程中占用 UART。`TX_PRE/POST` 只证明提交给驱动的时刻与返回值，不是空口抓包。
- **单变量开关**：`Kconfig.projbuild` 新增 `BRIDGE_AIRDROP_TLS_TRACE`（默认 n）与 `BRIDGE_AIRDROP_HANDSHAKE_QUIET_LOGS`（默认 n，依赖前者）。quiet 开启时，从入站 TCP 到广告端口起至 TLS 握手完成/失败止，临时把 `awdl_echo`、`awdl_netif`、`wifi_manager`、`bridge` 日志级别提到 WARN，随后恢复 INFO；`airdrop_tls` 与 `awdl_tls_trace` 保持可见。新增 `experiments/awdl_airdrop_tls/sdkconfig.trace_batch`（E1）与 `sdkconfig.quiet_batch`（E2），E2 相对 E1 只多开 quiet 开关，两者均为 BATCH。
- **验证**：新增 [test_awdl_tls_trace.c](tests/test_awdl_tls_trace.c)，覆盖 TCP/TLS 解析、异常帧、事件字段、握手活动期、环形缓冲上限与负数状态格式；主机测试 **9/9 通过**。ESP-IDF v6.1.1 下三套固件零警告构建：默认 `awdl_airdrop_tls`（trace 关闭）883,824 B，与 `0xd7c70` 同大小；E1 `awdl_airdrop_tls_trace_batch` 886,928 B；E2 `awdl_airdrop_tls_quiet_batch` 887,024 B。新增 [m4b-tls-timing-experiment.md](docs/m4b-tls-timing-experiment.md) 固化事件定义、四时间点判定标准与单变量矩阵；新增 `tools/capture_m4b.py`、`tools/analyze_m4b_trace.py` 采集/汇总工具。
- **实机边界**：E1 已烧录 COM5，启动确认 `mode=batch`、随机实例 `754b599255b7`、TLS 监听就绪；`m4b_run15_e1_trace_batch_live.log` 75 秒内只出现非目标 AWDL 对端 `0a:ab:21:39:ee:a3`（RSSI −68 dBm），0 条 mDNS 查询/应答、0 条 `AWDL-TCP-RX`、0 个 `TLS-TRACE` 块、0 次 TLS/HTTP，判为**无效轮**，不计入成功率。E2 尚未烧录；当前板卡运行 E1。M4-C/H3、完整 Discover 200 响应闭环、Apple 身份验证、`/Ask`、`/Upload`、文件接收与 M5–M7 均未通过；需要目标 iPhone `ea:93:60:95:eb:b3` 进入 AWDL/AirDrop 面板后先取得 E1 有效轮，再按单变量顺序测试 E2。

## 2026-12-21 · 当前默认 BATCH 0xd7c70 与 IMMEDIATE 0xd7c80 有效实机复验均未完成 TLS、未出现 UI

- **默认 BATCH 当前构建 0xd7c70**：烧录 COM5 后启动日志确认 `AWDL-NETIF-TX-MODE mode=batch`（`m4b_run9_batch_boot.log`，随机实例 `3776e3425430`）。首轮 `m4b_run10_batch_live.log` 只出现其他 AWDL 对端、0 个 Echo Reply/0 mDNS 应答/0 SYN，未检测到目标 iPhone，判为**无效轮次**（服务随机实例 `f7677ca877d9`）。
- **BATCH 有效轮 `m4b_run11_batch_live.log`**（随机实例 `46ca7ec784ba`）：目标 iPhone `ea:93:60:95:eb:b3` 在 +8.944 s 被选为 peer（RSSI −31 dBm）；15 条 `AWDL-MDNS-Q`、5 个 `AWDL-MDNS-REPLY` 均 `ESP_OK`、59 条 `AWDL-TCP-RX`（12 个 SYN 相关记录）、80 条 `AWDL-NETIF-TX` 为 `ESP_OK`；但 **0 次 `AIRDROP-TLS-CONNECTED`、0 次 HTTP**，9 个连接均 `AIRDROP-TLS-RESULT tls=0`（8 个 status `-80`、1 个 `-26624`）。用户确认本轮**没有看到 `s3bridge`**。
- **IMMEDIATE 对照 `0xd7c80`**：启动日志 `AWDL-NETIF-TX-MODE mode=immediate`（`m4b_run12_immediate_boot.log`，随机实例 `b5b318e8f6b3`）。有效 live 轮 `m4b_run13_immediate_live.log`（随机实例 `87c5221a54f7`）：目标 iPhone 在 +8.944 s 出现（RSSI −34 dBm）、13 条 mDNS-Q、5 个 mDNS 应答 `ESP_OK`、26 条 `AWDL-TCP-RX`（4 个 SYN 相关记录）、31 个可见 TX `ESP_OK`（另 1 条为串口截断/交织的日志行）；仍为 **0 次 `AIRDROP-TLS-CONNECTED`、0 次 HTTP**，2 个连接 `tls=0`（status `-80`、`-26624`），用户确认**没有看到 `s3bridge`**。GATED 暂无本轮匹配重测；历史 run7（`56e86c1a048b`，含 chunked 解码的门控变体）同为 0 TLS/HTTP、未显示。
- **结论与恢复**：在当前真实目标 iPhone 的有效轮次中，默认 BATCH 与 IMMEDIATE 均未完成 TLS，也没有 UI 展示；此前较早实验变体的两次 UI 观察仍不可重复。不能将早期一次阳性视为当前源码通过；M4-C/H3 与 M4 仍未通过。对照后已重新烧录默认 BATCH `0xd7c70` 到 COM5，启动确认 `mode=batch`（`m4b_run14_restore_batch_boot.log`，随机实例 `ca3a322f32f5`）。下一步优先分析 TLS 握手在 AWDL 窗口/重传/日志下的时序失败并做 GATED 匹配对照，之后才进入 M5 前置研究。

## 2026-12-18 · 将 M4-B 发送调度保留为三种可切换实验模式（三种构建通过；默认镜像 0xd7c70 尚未烧录）

- **背景**：第二轮→第三轮只增加随机实例，第三轮→最终轮改回同步窗口批量发送；最终轮之后又尝试过门控发送再回退批量发送。为支持后续单变量复验，把这些调度保留为编译期可切换模式，而不是每次重新手改源码。
- **Kconfig**：在 [Kconfig.projbuild](firmware/main/Kconfig.projbuild) 新增 `choice BRIDGE_AIRDROP_NETIF_TX_MODE`，默认 `BRIDGE_AIRDROP_NETIF_TX_BATCH`；`BRIDGE_AIRDROP_NETIF_TX_IMMEDIATE` 对应第二轮/第三轮的独立高优先级 `tx_task` 立即发送；`BRIDGE_AIRDROP_NETIF_TX_GATED` 对应第六/第七轮的同步窗口内 250 ms 门控即时发送。`TCP_NODELAY`、随机实例、chunked 解码与响应内容均不随模式变化；`awdl_echo.c` 仅在 BATCH/GATED 模式下调用相应窗口入口，IMMEDIATE 模式无需窗口调用。
- **实现**：[awdl_netif.c](firmware/components/awdl_research/awdl_netif.c) 将组帧/提交/日志提取为共享 `submit_frame()`；BATCH 仍由 `awdl_netif_flush_tx()` 在 echo 同步窗口批量发送，IMMEDIATE/GATED 使用独立 TX 任务及 netif 私有序号；GATED 增加 `awdl_netif_open_window()` 并由 echo 任务打开 250 ms 窗口。启动日志新增 `AWDL-NETIF-TX-MODE mode=batch|immediate|gated`，便于后续日志归属。
- **验证**：ESP-IDF v6.1.1 下三种模式均构建成功且本项目源代码无编译警告：默认 BATCH `0xd7c70`（883,824 B，应用分区余 56%）、IMMEDIATE `0xd7c80`（883,840 B）、GATED `0xd7ce0`（883,936 B）；三个独立构建目录的 `sdkconfig` 分别只启用对应模式。主机测试仍为 **8/8 通过**（本次未改协议模块）。
- **边界**：三种模式的新镜像**均未烧录、未做实机验证**；板子上次运行的仍是 `0xd7ae0`。M4-C/H3、完整 Discover 200 响应闭环、Apple 身份验证、`/Ask`、`/Upload`、文件接收与 M5 均未完成，M4 尚未按当前源码通过验收。

## 2026-12-18 · 提取 chunked 解码为纯 C 模块并新增主机测试（8/8 通过；当时构建镜像 0xd7c20 尚未烧录）

- 将 HTTP `Transfer-Encoding` 解析与有界 chunked 请求体解码从 `airdrop_tls.c` 提取到独立的 [airdrop_http.c](firmware/components/airdrop_protocol/airdrop_http.c) / [airdrop_http.h](firmware/components/airdrop_protocol/include/airdrop_http.h)；TLS 任务调用相同语义的纯 C 接口，仍为 8 KiB 上限、读至终止零块（及可选 trailer）后才返回 COMPLETE，并在 `POST /Discover` 完成请求体后才发送匿名 200。头检测改为按逗号分隔 token 精确匹配 `chunked`（不区分大小写），避免把 `notchunked` 等误判为 chunked；协议路径与响应内容未变。
- 新增 [test_airdrop_http.c](tests/test_airdrop_http.c) 并接入 [tests/CMakeLists.txt](tests/CMakeLists.txt)，覆盖大小写/多值头、多块、十六进制大小写、chunk extension、trailer、嵌入 NUL、逐前缀增量解析、输出容量上限、8192 B 最大解码体、溢出/截断/错误分隔符等。主机测试 **8/8 通过**（原有 7 项 + `airdrop_http`）；ESP-IDF v6.1.1 `awdl_airdrop_tls` 增量构建成功，镜像 `0xd7c20`（883,744 B，应用分区余 57%），本组件无编译警告。
- **边界**：新镜像仅完成主机测试与交叉编译，**尚未烧录、未做实机验证**；上次实机轮次/启动检查使用的镜像仍为 `0xd7ae0`。此前 UI、TLS/Discover 与完整响应闭环的观察及限制全部不变；M4-C/H3 与 M4 仍未按当前源码通过验收，M5 文件接收尚未开始。

## 2026-12-18 · UI 仅在第二轮与最终轮采集时被用户观察到；第三轮（新实例）及最终轮之后均未再出现，当前最终固件待复验

- **用户观察（含最新更正）**：用户此前确认“M4-B 第二轮验证”和“M4-B 最终轮采集”时 iPhone 原生 AirDrop UI 出现过 `s3bridge`；最新补充“M4-B 第三轮（新实例）”没有出现，最终轮采集之后的各轮也没有再出现。因此现有 UI 观察是间歇性、非可重复的，不能宣布当前代码仍能显示或 M4 已按当前固件通过；M4-C/H3 与 M4 验收仍待当前最终固件复验。
- **第二轮验证 → `m4b_run2_fast.log`**：在首轮基础上改为“低延迟直发 + `TCP_NODELAY`”：`awdl_netif` 用独立高优先级 `tx_task` 立即发送（不再等同步窗口），`awdl_echo` 更早把 TCP 段交给 lwIP，`airdrop_tls` 在接受套接字设置 `TCP_NODELAY`。固定实例 `f85b1b920e78`，2/2 mDNS 应答、93 个 Echo Reply，但本轮 **0 次 `AIRDROP-TLS-CONNECTED`、0 次 HTTP**，仅 1 个旧源端口 57477 的 flags `0x19` 段；用户观察到 `s3bridge`。首轮（同一固定实例）曾完成 2 次 TLS 握手，因此第二轮 UI 可能与先前会话/缓存或 mDNS 有关，不能归因于本轮新完成的 TLS/Discover 响应。
- **第二轮 → 第三轮（新实例，`m4b_run3_fast.log`）只增加随机实例**：新增 Kconfig `BRIDGE_AIRDROP_RANDOM_SERVICE_ID`（默认 n）；`awdl_echo` 启用后用 `esp_random()` 生成 6 个非全零字节并映射为 12 位十六进制实例 ID，未启用仍由 STA MAC 派生；IPv6 链路本地地址、主机 `s3bridge.local`、端口 8771、flags 136 不变；`experiments/awdl_airdrop_tls/sdkconfig.defaults` 打开该项，因此 build3 全量重编（1083 步）。**此区间未改 TX 调度、TCP/TLS/HTTP 逻辑**，第三轮仍用低延迟直发 + `TCP_NODELAY`。第三轮随机实例 `6f84bd175743`：仅 1 次匹配 mDNS PTR 应答（+43.244 s），但首个 SYN 在 +2.264 s 已到达，说明 iPhone 很可能复用了此前缓存的 host/IP/端口；共 34 个 SYN、143 个 `AWDL-NETIF-TX` 均 `ESP_OK`，但 0 次 `AIRDROP-TLS-CONNECTED`、0 次 HTTP，27 个发往 iPhone 的 flags `0x14` RST，多个 `AIRDROP-TLS-RESULT tls=0`（如 status `-26624`、`-80`）。**用户确认本轮原生 UI 没有出现 `s3bridge`**；仅随机实例并未保证重新解析或展示。
- **第三轮 → 最终轮采集（`m4b_run4_scheduled.log`）改回同步窗口批量发送**：移除 `awdl_netif_tx` 立即发送任务，恢复 `awdl_netif_flush_tx(self_mac, &wifi_sequence, &awdl_sequence, 10)` 并在 `awdl_echo` 的 `wait_until_us(scheduled)` 之后、对端 channel-6 窗口开始时一次批量发出（最多 10 帧），与 Echo 共用 Wi-Fi/AWDL 序号；删除 netif 私有序号。`TCP_NODELAY` 与随机实例保留；chunked 解码器此时尚未加入。最终轮随机实例 `f04bf69356c7`：6/6 mDNS 应答、71 个 Echo Reply、24/24 TX `ESP_OK`；+47.654 s `AIRDROP-TLS-CONNECTED`（TLS 1.2），+48.624 s 解出 `POST /Discover HTTP/1.1`（`Transfer-Encoding: chunked`）。旧版收到 99 B 头即提前发 200 并关闭，随后入站数据未读导致本机 RST；用户在该轮采集时观察到 `s3bridge`。这是唯一同时有完整 TLS/Discover 与 UI 观察的轮次，但只是单次样本，窗口对齐可能是握手完成的原因，不能证明展示因果。
- **最终轮之后（run5–run8）未再出现**：run4 后先给 `airdrop_tls` 加入有界 chunked 解码器（8 KiB，读至终止零块后才发 200；run5 `39df387a632e`），随后 run6/7 实验“同步窗口内 250 ms 门控即时发送”任务（run6 `b88be10e060a`，run7 `56e86c1a048b`），最后回退为同步窗口批量发送作为当前 HEAD 最终固件（run8 `57792bbfdd9e` 仅启动检查、无手机活动）。run5 为 5 次 mDNS 应答、41 个 TX，0 次 TLS/HTTP；run6 为 7 个 TX，0 次 TLS/HTTP；run7 为 1 次 mDNS 应答、45 个 SYN、93 个 TX、18 个 RST，0 次 TLS/HTTP；run8 无活动。**用户确认最终轮采集之后各轮也未再出现 `s3bridge`**。run5 从未到达 `AIRDROP-TLS-CONNECTED`/`/Discover`，新 chunked 响应路径未执行，故后续未显示不能归因于 chunked 解码器或 200 响应；更直接的观察是完整 TLS 握手不再稳定完成，AWDL 窗口时序/缓存仍是主要嫌疑。
- **当前边界（该条目记录时）**：当时 HEAD（`047a5ca` 文档提交之上，固件代码来自 `f41334c`）为“同步窗口批量发送 + `TCP_NODELAY` + 随机实例 + chunked 解码器”，镜像 `0xd7ae0` / 883,424 B；`m4b_run8_final.log` 只验证启动，没有 TLS/Discover/UI 确认。后续提取模块后的构建状态见顶部条目。原生 UI 列出 S3 不证明完整 `/Discover` 200 响应被接受、Apple 身份验证或文件接收；两次正面观察也不足以断言证书/响应的必要性或充分性，且已被第三轮与后续阴性结果证明不可重复。M5 文件接收尚未开始。更新 README、项目计划书、验证矩阵、协议研究与实验日志。

## 2026-12-18 · M4-B 实验接收端：AWDL TCP/TLS 1.2 与入站 `/Discover` 请求打通

- 新增 `awdl_netif`：在 `awdl_research` 内建立独立 Ethernet 形态 ESP-NETIF，把 lwIP IPv6/TCP 出站帧封入 AWDL，把目的为本机链路本地地址的入站 TCP 帧转交 lwIP；RX 任务按源 IPv6/源 MAC 写入 lwIP NDP 邻居缓存；`awdl_echo` 在同步 channel-6 窗口批量发送 lwIP 队列。新增 `awdl_build_data_from_ethernet` 与主机回环测试，全部 7 项主机测试通过。
- 新增 `airdrop_protocol` 实验组件与 `awdl_airdrop_tls` 配置：8771 端口 IPv6/TCP 监听、mbedTLS 4.1.1 单连接 TLS 1.2 服务端、公开自签 RSA-2048 实验证书/私钥（CN=`s3bridge-lab-invalid`，非 Apple 身份）、匿名 158 B binary plist `/Discover` 响应；仅允许匿名 `/Discover`，`/Ask` 与 `/Upload` 返回 404/不实现。关闭 BLE 释放 RAM；每次启动随机 12 位 DNS-SD 实例 ID；`CONFIG_BRIDGE_AWDL_ECHO_GROUPS=0` 保持窗口任务常驻。
- **实机打通 TCP 与 TLS 1.2**：`m4b_run1_tls.log` 记录两次完整 `AIRDROP-TLS-CONNECTED`（`TLSv1.2 / TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384`，`peer_cert_bytes=0`），但服务器最后一段 TLS 记录发送过慢，iPhone 随后 RST，未发出 HTTP。改为同步窗口批量发送、`TCP_NODELAY` 与随机实例后，`m4b_run4_scheduled.log` 在连接源端口 62780 上于服务器时钟 +47.654 s 完成 TLS 1.2，并在 +48.624 s 解出 `POST /Discover HTTP/1.1`、`User-Agent: AirDrop/1.0`、`Connection: close`、`Transfer-Encoding: chunked`。
- **尚未闭环**：产生上述证据的固件尚未读取 chunked 请求体即提前发送 200 并关闭，最终本地 RST，iPhone 是否接受响应未知。随后已实现有界 chunked 解码器（8 KiB 解码体，读至零块后再应答）并编译入最终固件（0xd7ae0 / 883,424 B，分区余 57%），但后续轮次因 AWDL 对端窗口与 RSA 运算时序错位未再次完成 TLS 握手，最终响应处理未取得实机闭环证据。自签证书可让 iPhone 完成 TLS 并发出 `/Discover`，不等于 Apple 身份验证或文件协议成功；截至该条目记录时 UI 尚未确认，后续两次用户 UI 观察见顶部条目（均对应较早实验固件变体，当前最终固件仍待 UI 复验）。M4 尚未按当前最终固件通过，`/Ask`、`/Upload` 或文件接收未通过。

## 2026-12-18 · M4-A 实机确认服务发现被接受，断点定位到 TCP 监听

- 完善独立实现的 mDNS 发现层：完整解析问题与 PTR/SRV/TXT/AAAA 记录、压缩名与已知答案；按查询类型定向应答（PTR/SRV/TXT/AAAA/ANY 掩码），支持标准组播/QU 应答和 RFC 6762 旧式单播事务 ID、问题回显与 TTL 上限；修复旧实现会丢弃最小 37 字节 `_airdrop._tcp.local` PTR 查询（IPv6/UDP 负载 45 字节）的阈值错误。
- `awdl_airdrop_ble` 增加 `AWDL-MDNS-RX/Q/RR/QUERY/REPLY` 与 `AWDL-TCP-RX` 分层日志及汇总；发现实验改为 500 组窗口，查询队列 4 深度，并保留 BLE Continuity 广播。全部 7 项主机测试通过，固件在 ESP-IDF v6.1.1 下零告警构建，镜像 1,037,232 字节，应用分区剩余 49%，COM5 烧录哈希校验通过。
- **实机确认 H1/M4-A 服务发现接受性**：iPhone `ea:93:60:95:eb:b3` 在 mDNS 查询的 Known-Answer 中回传本机 `f85b1b920e78._airdrop._tcp.local` PTR（TTL 120），主动查询本机实例的 TXT，并在前一轮查询本机实例的 SRV 与 `s3bridge.local` AAAA。说明 iPhone 不仅收到，而且解析、缓存并继续解析了 S3 的 DNS-SD 记录；不再是“仅驱动返回成功”或“对端是否接受未知”。
- **实机定位 M4-B 断点**：iPhone 向 S3 链路本地地址的 TCP 端口 8771 发起 46 个 SYN（来自 13 个源端口，含重试），当前固件没有 AWDL 上的 TCP 监听，因此无 SYN-ACK、无 TLS、无 `/Discover`。原生 AirDrop 面板仍未列出 S3，M4 未通过；下一步在 AWDL 上实现真实 TCP 监听和带自签实验证书的 TLS/Discover 接收端，不将 TLS 连通或 HTTP 200 等同于 Apple 身份验证或原生 UI 通过。

## 2026-12-18 · 修正 M4 诊断口径并拆分分层验证假设

- 正式修正表述：不是 AirDrop 协议通信已成功而 UI 不显示；当前是底层 AWDL/IPv6、mDNS 报文收发取得实测进展，AirDrop 接收端应用层（TCP/TLS/Discover/Ask/Upload）尚未建立，原生 UI 未显示。缺少 TLS 服务不能单独用来断言 UI 不显示的直接原因。
- 将下一阶段拆为 H1/H2/H3，并映射为本项目 M4-A（服务发现接受性）、M4-B（接收端协议与身份/Discover 能力）、M4-C（原生 UI）三个子阶段，保持主计划 M5–M7 定义不变。
- 更新 README、项目计划书、验证矩阵、实验日志与 awdl_airdrop 说明，明确驱动成功、对端接收、解析、TLS、Discover、身份验证与 UI 展示的证据边界。

## 2026-12-18 · M4 原生 AirDrop 发现尝试（未通过）

- 新增独立实现的 `airdrop_advert`（匿名 Everyone mDNS 公告与查询解析）、AWDL IPv6/UDP 组帧/UDP 校验和、MIF 内嵌 AirDrop PTR/SRV/TXT 服务响应、`awdl_airdrop` 发现配置及可选 NimBLE BLE Continuity `0x05` 广播；新增/扩展主机测试全部通过。
- 发现并修复 `awdl_echo` 任务栈溢出（5,120→10,240 B）与 `mdns_responder` 的 `pdMS_TO_TICKS(1)==0` 看门狗忙等；最终固件在 90 秒内 80/80 广告与 Echo 组驱动 OK、目标 iPhone 11 次 mDNS 查询得到 9 次即时应答、57 个 Echo Reply、稳定无错误。
- 用户在 iPhone 解锁亮屏、AirDrop 面板前台并靠近开发板的多次尝试中始终未看到 `s3bridge`/AirDrop Code，因此 M4 未通过；记录完整诊断和后续方向，更新 README、验证矩阵、实验日志、实验说明与计划书。

## 2026-12-18 · M3 USB 单项完成与并行工况通过

- USB NCM 工程新增可选 `CONFIG_USB_NCM_AWDL_ECHO` 组合构建与默认配置；Wi-Fi 初始化容忍 USB 工程已创建 netif/default event loop。组合镜像在 ESP-IDF v6.1.1 下零警告编译、烧录校验通过。
- USB 单项补齐：真实无头 Chrome 159 打开状态页并保存 64 KiB 附件，落盘哈希匹配；物理拔插原生 USB 后重新枚举、恢复 DHCP、状态页和哈希匹配的下载。
- M3 并行三轮通过：A 单用途基线（2026-12-17）回复 20/19/18；B USB 空载回复 16/15/19，轮末 USB HTTP 均 200；C USB 下载回复 18/14/18，每轮 4 次节流下载全部 200、65,536 字节、SHA-256 匹配，下载前/期间/后均有回复且期间有 Echo TX，轮末 USB 仍为 200、无异常复位。
- 组合固件最低可用堆 243,208–244,756 B、最大内部连续块 204,800 B。M3 里程碑通过，后续进入 M4 原生 AirDrop 发现。

## 2026-12-17 · M2.3 AWDL 双向 IPv6 三轮通过

- 打开目标 iPhone AirDrop 后，`awdl_echo` 自动选中 `ea:93:60:95:eb:b3`（−24 至 −27 dBm），修正回复日志格式并重新烧录。
- 三轮各 65 秒独立采集，每轮 20 组 MIF/NS/Echo 均驱动接受；收到匹配 Echo Reply 20、19、18 个及 Neighbor Advertisement 20、18、16 个，源 IPv6 均由对端 MAC 派生，identifier 与序号核对一致。
- M2.3 通过；尚缺 iPhone 型号与 iOS 构建号记录。本结果仅覆盖链路层双向 IPv6，不代表 mDNS/TCP/TLS/AirDrop 文件接收可用。

## 2026-12-17 · AWDL 数据面与同步 IPv6 Echo 探测

- 新增独立实现的 `awdl_data`（AWDL 数据帧编解码、IPv6/ICMPv6 Echo 与 NS 构造、Echo Reply 匹配）、`awdl_link`（完整 MIF TLV 解析、对端时钟与窗口调度、MIF 构造）和 `awdl_echo` 固件任务。
- 新增 `awdl_echo` 实验配置、Kconfig 目标/组数选项及 `test_awdl_data`、`test_awdl_link` 主机测试；全部主机测试通过，固件在 ESP-IDF v6.1.1 下编译零警告并烧录校验通过。
- 首轮实机对自动选中的有效 AWDL 对端发送 20 组 MIF/NS/Echo，60 次驱动调用全部接受、时点迟到 2–4 µs；未收到任何 AWDL 数据回包或 Echo Reply，M2.3 仍未通过。

## 2026-12-17 · AWDL 发送探测上板初测

- 经 COM4 烧录 `awdl_tx`，哈希校验通过；启动日志确认目标 esp32s3、ESP-IDF v6.1.1、信道 6、探测周期 100 ms。
- 三轮约 62 秒采集，每轮约 605 次发送调用全部返回成功、无失败，可用堆最低 284,676 B，最大内部连续块 241,664 B。
- 接收侧解析到外部 AWDL PSF/MIF 与 16 时隙信道序列；本机发送的空口证据和对端接收/响应仍待补，M2.2 不标记为通过。

## 2026-12-17 · USB CDC-NCM 单项实机验证

- 开发板经原生 USB 口在 Windows 上枚举为 `UsbNcm Host Device`，加载 `usbncm.inf` 并获得 `192.168.73.2/24`。
- 状态页、`/api/status` 返回 200；`/demo-download` 连续 5 次下载均为 65,536 字节且 SHA-256 匹配。
- 浏览器界面保存、拔插恢复与 UART 日志待补；`awdl_tx` 因仅连接原生 USB 口、无串口可用而未烧录。

## 2026-12-16 · ESP-IDF v6.1.1 环境核查

- 当前构建环境切换为 ESP-IDF v6.1.1；六个实验配置全部交叉编译通过，项目源码无编译警告。
- 修正 `wifi_manager` 的无效组件依赖：移除不存在的 `esp_mac`，`esp_mac.h` 由公共组件 `esp_hw_support` 提供。
- `awdl_tx` 首次完成交叉编译，确认发送路径符号已链接入镜像；尚未烧录上板，M2.2 继续待实机验证。
- `usb_ncm` 依赖锁文件随组件管理器更新至 IDF 6.1.1，TinyUSB 组件版本不变。

## 2026-12-14 · AWDL 发送探测实验

- 新增 `awdl_tx` 实验配置和 `awdl_frame` 组帧器，在固定信道按周期发送受控 AWDL 动作帧。
- 发送路径改用 station 模式，以满足 `esp_wifi_80211_tx()` 的模式前提；接收仍使用原有混杂回调。
- 串口输出发送计数与最近错误码，并保留接收侧 AWDL 计数和同步摘要。
- 新增组帧器主机回环测试。固件本轮未编译和烧录，M2.2 仍待上板验证。

## 2026-12-14 · 有界流缓冲、USB 网卡和 AWDL 接收证据

- 新增 `awdl_research` 解析器和主机测试，`wifi_raw_frame` 输出 AWDL PSF/MIF 计数与同步摘要。
- 新增 `stream_manager` 有界 RAM 单路缓冲，状态页提供 64 KiB 模拟文件的分块下载。
- 新增 `usb_ncm` 独立实验，经原生 USB OTG 提供 CDC-NCM 网卡和 DHCP 地址分配。
- 补充 [S3 实机验证矩阵](docs/awdl-validation.md) 和 M2.1 三轮被动接收记录。

## 2026-12-10 · 目标硬件调整

- 将默认构建目标和上板验收切换至 ESP32-S3，实验构建按芯片目标隔离。
- 以 espDrop 的 S3 探测配置作为独立 AWDL 对照，继续验证自建热点并行。

## 2026-12-10 · 工程初始化

- 创建 ESP-IDF 固件工程与独立实验配置。
- 加入普通 BLE 广播、只读 GATT、SoftAP、HTTP 状态页与堆内存日志。
- 加入共存实验和固定信道被动帧计数。
- 收录项目计划书、模块边界、硬件说明、协议研究与实验记录。
