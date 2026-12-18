# 变更记录

## 2026-12-18 · 用户两次确认 M4-B 实验轮次原生 UI 显示 `s3bridge`；当前最终固件仍待复验

- **用户明确确认**：在“M4-B 第二轮验证”和“M4-B 最终轮采集”两次测试中，iPhone 原生 AirDrop UI 都出现了 `s3bridge`。这是 H3 的两次正面用户观察，证明目标 iPhone 在对应实验配置/构建上能列出该名称；但**两次都不是当前 HEAD 最终固件**，因此不能据此宣布当前代码仍能显示或 M4 已按当前固件通过。
- 两次观察对应的串口日志：第二轮验证 `m4b_run2_fast.log` 使用固定实例 `f85b1b920e78`、低延迟直发 + `TCP_NODELAY` 变体，BLE 关闭；日志有 2 次匹配 mDNS PTR 查询与 2/2 `ESP_OK` 应答、93 个 Echo Reply，但本轮**没有新的 `AIRDROP-TLS-CONNECTED` 或 HTTP 请求**，仅见 1 个来自旧源端口 57477 的 flags `0x19` 段；UI 出现可能与 mDNS 记录、此前会话缓存或二者组合有关，不能从本轮推断展示所需协议层。最终轮采集 `m4b_run4_scheduled.log` 使用随机实例 `f04bf69356c7`、BLE 关闭，日志有 6/6 mDNS 应答、TCP 三次握手、TLS 1.2 自签实验会话、入站 `POST /Discover` 明文请求（随后旧版提前应答并 RST）；用户在同轮确认 UI 显示 `s3bridge`。
- **当前固件边界**：产生 `m4b_run4_scheduled.log` 的是尚未读取 chunked 请求体、提前发 200 并 RST 的旧版；之后才实现有界 chunked 解码器并编译为当前最终固件（0xd7ae0 / 883,424 B）。最终固件在后续轮次未再次完成 TLS 握手，`m4b_run8_final.log` 仅为无手机活动的启动检查，因此**当前最终固件没有 UI 展示确认**。下一步先烧录当前最终固件，在实机确认 TLS/Discover 与原生 UI 是否仍出现 `s3bridge`，再决定是否通过 M4-C/H3 与 M4；M4 当前尚未按最终固件验收通过。
- **边界不变**：原生 UI 列出 S3 不证明完整 `/Discover` 200 响应被 iPhone 采纳，不证明 Apple 身份验证或 iCloud 身份证书通过，也不等于 `/Ask`、`/Upload` 或文件接收可用；自签证书会话与 UI 在同一最终轮出现，但第二轮无新 TLS 完成也显示 UI，不能断言证书是展示的必要条件或充分条件，也不能把实验变体的展示外推到当前代码。M5 文件接收仍需实现并验证完整 Discover/Ask/Upload、同意边界与有界数据流。更新 README、项目计划书、验证矩阵、协议研究与实验日志。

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
