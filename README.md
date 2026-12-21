# ESP32-S3 AirDrop Bridge

研究 ESP32-S3 能否独立接收 iPhone 原生 AirDrop，并通过 USB CDC-NCM 网卡将文件以 HTTP 流式传给 Windows 上的 Edge 或 Chrome。目标是离线运行，Windows 无需无线网卡，桥接设备仅使用有界 RAM 缓冲。

现有固件提供 BLE 广播和只读 GATT、Wi-Fi SoftAP 和 HTTP 状态页、BLE/Wi-Fi 共存、独立的被动 Wi-Fi 帧计数，以及按观察到的 AWDL 对端信道计划发送 IPv6 Echo 探测的 `awdl_echo` 实验。状态页可流式下载 64 KiB 模拟文件。USB CDC-NCM 网卡已在 Windows 11 实机枚举，并通过 Chrome 保存附件与物理拔插恢复验证；USB 工程可选在同一固件中启用 AWDL Echo，并行验证结果见下。`awdl_airdrop` 实验已实测 AWDL/IPv6、mDNS 公告/应答、MIF 内嵌服务记录与 BLE 广播；**实机已确认 iPhone 接收并缓存本机 PTR、主动查询本机实例 SRV/TXT/AAAA，并向 8771 发起 TCP SYN**，证明服务发现被 iOS 接受并进入连接阶段。进一步的 `awdl_airdrop_tls` 实验通过独立 AWDL ESP-NETIF 完成 TCP 三次握手、TLS 1.2 自签实验会话，并解出 iPhone 的明文 `POST /Discover HTTP/1.1`（`User-Agent: AirDrop/1.0`，`Transfer-Encoding: chunked`）；固件已加入有界 chunked 请求体解码与匿名 binary plist 200 响应，但该完整响应闭环尚未在下一轮成功握手中复验。**较早实验固件上用户确认的 UI 阳性为：M4-B 第二轮验证与最终轮采集时出现过 `s3bridge`；第三轮（新实例，`m4b_run3_fast.log`）没有出现，最终轮采集之后的各轮（`m4b_run5`–`m4b_run8`）也没有再出现。** 此后当前源码默认 BATCH `0xd7c70` 已烧录并完成有效实机复验（`m4b_run11_batch_live.log`）：目标 iPhone 可达 mDNS/TCP，但未完成 TLS（9 个连接均 `tls=0`），用户没有看到 `s3bridge`；IMMEDIATE `0xd7c80` 对照（`m4b_run13_immediate_live.log`）同样未完成 TLS、未显示。GATED 仅有历史 run7 阴性记录，当前板卡已恢复默认 BATCH。现有观察不稳定、非可重复，不能宣布当前代码仍能显示或 M4 已按当前固件通过。完整 `/Discover` 200 响应采纳、Apple 身份验证、`/Ask`、`/Upload`、文件接收仍未通过，不能表述为 AirDrop 文件协议或完整接收端已成功。

ESP32-S3-DevKitC-1 已通过烧录和串口验证。iPhone 已验证 BLE 读取和重连，以及热点单项和共存配置下的测试附件下载。AWDL 已验证被动接收；`awdl_tx` 发送调用三轮零失败；`awdl_echo` 的 M2.3 双向 IPv6 三轮收到真实 Echo Reply 并已通过。M3 也已通过：USB 单项经 Chrome 下载、哈希校验与拔插恢复验证；USB 空载三轮 16/15/19 个匹配回复；USB 下载并行三轮 18/14/18 个匹配回复，下载前/中/后均有回复且每轮 4 次附件全部哈希匹配。M4 进行中、当前源码尚未通过验收：M4-A 已实机确认 iPhone 缓存 S3 的 PTR、继续查询本机实例 SRV/TXT/AAAA 并向 8771 发起 TCP SYN；M4-B 实验接收端已在较早固件打通 TCP 三次握手、自签 TLS 1.2 与入站 `/Discover` 明文请求，完整响应闭环/Apple 身份验证仍待研究；**M4-C 仅在较早实验固件的第二轮验证与最终轮采集时由用户观察到 `s3bridge`，第三轮（仅改为随机实例）没有出现，最终轮之后各轮也未再出现；当前默认 BATCH `0xd7c70` 的有效复验（run11）与 IMMEDIATE `0xd7c80` 对照（run13）均未完成 TLS、用户未看到 UI；GATED 当前模式尚无匹配重测**。下一步先分析当前固件 TLS 握手可靠性并完成发送模式对照，再推进目标外的前置研究。详见 [实验日志](docs/experiment-log.md)。

## 运行现有 SoftAP 共存实验

当前构建环境为 ESP-IDF **v6.1.1**，全部实验配置已在该版本下交叉编译通过；早期实验记录基于 v5.5.6。打开已激活工具链的 ESP-IDF PowerShell，在项目根目录运行以下命令。串口请替换为实际的 COM 号。板型和串口识别见 [硬件说明](docs/hardware.md)。[ESP-IDF Windows 工程指南](https://docs.espressif.com/projects/esp-idf/en/v6.1.1/esp32s3/get-started/windows-start-project.html)

```powershell
idf.py --version
.\tools\experiment.ps1 -Experiment ble_wifi_coexist
.\tools\experiment.ps1 -Experiment ble_wifi_coexist -Port COM5 -Task flash-monitor
```

1. 用支持 Wi-Fi 的测试设备连接热点 `S3-Bridge-Lab`，实验口令为 `S3BridgeLab`。
2. 在浏览器打开 `http://192.168.4.1/`，实际地址以串口日志为准。页面显示热点客户端数、当前可用堆和最低可用堆。
3. 使用 BLE 调试工具检查同名广播和只读 GATT 特征。实验工具只用于测量，最终 iPhone 端验收使用原生 AirDrop。

状态页上的 **下载测试文件（64 KiB）** 可用于验证浏览器保存和无线中断后的重试。预期文件名和完整性校验值见 [Wi-Fi AP 实验](experiments/wifi_ap/README.md)。

串口监视器按 `Ctrl+]` 退出。修改热点参数可运行 `.\tools\experiment.ps1 -Experiment ble_wifi_coexist -Task menuconfig`，在 **S3 AirDrop Bridge** 菜单中设置，再重新编译并烧录同一实验配置。

## 实验

| 配置 | 用途 |
| --- | --- |
| [ble_scan](experiments/ble_scan/README.md) | 由外部 BLE 中央设备扫描 S3 广播并读取 GATT |
| [wifi_ap](experiments/wifi_ap/README.md) | 验证 SoftAP、HTTP 页面和状态接口 |
| [ble_wifi_coexist](experiments/ble_wifi_coexist/README.md) | 对比单无线和共存时的连接、HTTP 请求与堆内存 |
| [wifi_raw_frame](experiments/wifi_raw_frame/README.md) | 固定信道被动统计管理帧和数据帧 |
| [awdl_tx](experiments/awdl_tx/README.md) | 固定信道发送受控 AWDL 动作帧并保留被动接收 |
| [awdl_echo](experiments/awdl_echo/README.md) | 按对端 MIF 时钟与信道计划发送 MIF/NS/ICMPv6 Echo 并匹配回包 |
| [awdl_airdrop](experiments/awdl_airdrop/README.md) | M4-A 发现诊断实验：AirDrop mDNS、MIF 内嵌服务记录与 BLE 广播；已实测 iPhone 缓存并后续查询本机记录、向 8771 发起 SYN（本配置不含 TCP/TLS；后续 M4-B 轮次仅第二轮与最终轮采集时观察到原生 UI `s3bridge`，第三轮与之后未再出现） |
| [awdl_airdrop_tls](experiments/awdl_airdrop_tls/README.md) | M4-B 实验接收端：AWDL ESP-NETIF、TCP/TLS 8771、自签实验证书与匿名 `/Discover`；较早固件实机完成 TLS 1.2、解出 chunked `/Discover`；当前默认 BATCH `0xd7c70`（run11）与 IMMEDIATE `0xd7c80`（run13）有效实机复验均未完成 TLS、未出现 UI；原先仅在第二轮与最终轮采集时出现 `s3bridge`；当前板卡已恢复 BATCH，完整响应闭环/身份验证仍待研究 |
| [usb_ncm](experiments/usb_ncm/README.md) | 验证 Windows 经原生 USB 网卡访问状态页和下载附件 |

上述配置共用 `firmware/` 下的 ESP-IDF 工程。构建产物和本地配置各自保存在 `firmware/build/esp32s3/<实验名>/`。

## 项目文档

- [项目计划书](PROJECT_PLAN.md)
- [架构与模块边界](docs/architecture.md)
- [S3 实机验证矩阵](docs/awdl-validation.md)
- [硬件与串口确认](docs/hardware.md)
- [协议研究](docs/protocol-research.md)
- [开源 AirDrop Receiver 研究](docs/open-source-airdrop-research.md)
- [实验日志](docs/experiment-log.md)
- [变更记录](CHANGELOG.md)
