# 变更记录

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
