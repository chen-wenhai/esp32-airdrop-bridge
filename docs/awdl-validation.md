# S3 实机验证矩阵

分别验证 S3 与 iPhone 的双向 AWDL 链路，以及 Windows 经 USB 网卡下载，再验证两条链路能否同时工作。实机已完成 M0、M1 无线基线、M2.1 被动接收，以及 **M2.3 双向 IPv6**：三轮各 65 秒内收到 20/19/18 个真实 iPhone Echo Reply，源地址与请求 identifier/序号核对一致。M3 的 USB 单项已通过枚举、IP 和 HTTP 下载校验；M3 的浏览器界面、拔插恢复及 USB 与 AWDL 并行工况 A/B/C 仍待验证。 [实验日志](experiment-log.md)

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

2026-12-17 实测进展：Windows 原生 USB 口枚举为 `UsbNcm Host Device`，加载 `usbncm.inf` 并取得 `192.168.73.2/24`；状态页与 `/api/status` 返回 200，`/demo-download` 连续 5 次均为 65,536 字节且 SHA-256 匹配，单次 0.17–0.25 秒。浏览器界面保存与 USB 拔插恢复仍待验证。

USB 单项和 M2.3 均通过后，使用同一个 AWDL 探测程序、iPhone 和信道设置。保持 SoftAP 关闭，只改变 USB 网卡及 Windows 下载负载。

| 工况 | 操作 | 通过证据 |
| --- | --- | --- |
| A · 独立基线 | 停用 USB 网卡，重复 M2.3 | 三轮均有匹配的 iPhone 响应 |
| B · USB 空载 | Windows 通过 USB 网卡获取地址，打开状态页后保持空闲，重复 IPv6 探测 | 三轮均有匹配响应，USB 接口保持连通 |
| C · USB 下载 | Windows 反复保存 64 KiB 附件，在每轮至少一次下载进行时发起 IPv6 探测 | 三轮均能在下载前、下载期间和下载后关联对端响应。每轮至少一个完整附件长度及 SHA-256 匹配，期间无掉线或重启 |

若 64 KiB 下载在实机上短到无法覆盖探测时点，延长测试数据源的持续时间或控制 Windows 端读取速度，使用对应的预期长度和哈希重新验证。下载和对端响应必须有重叠的时间证据。

## 结果判定

- USB 单项和 A 至 C 通过后，进入 M4 原生发现和 M5 文件接收。
- USB 单项失败时，按设备枚举、IP 地址、HTTP 下载逐层定位。USB 单项和 A 通过而 B 或 C 可重复失败时，对比匹配响应、USB 链路、下载耗时与可用堆，定位并行负载下的故障。
- A 无法确认时，保留 S3 独立 AWDL 为当前研究重点。先取得对端正对照并定位失败层，文件接收协议留在后续阶段。

每次结果写入 [实验日志](experiment-log.md)，至少记录工况编号、轮次、实际信道、请求和匹配响应计数、下载长度与 SHA-256、内存低点、掉线情况和日志来源。公开记录时使用设备代号，保留能关联请求与响应的相对时间和序号。
