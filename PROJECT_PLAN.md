# ESP32-S3 AirDrop Bridge
## 项目计划书与技术研究路线

**项目代号：** S3-AirDrop-Bridge\
**文档版本：** V1.6\
**制定日期：** 2026年12月9日\
**更新日期：** 2026年12月25日\
**项目性质：** 开源协议研究 / 嵌入式无线通信实验 / 原型开发\
**首期主控：** ESP32-S3\
**开发策略：** 低成本、低速率、产品主线不把完整文件写入 Flash（有界 RAM 流式转发）、分阶段验证；E15/R6 单文件 raw Flash 暂存仅保留为实验/诊断能力，不属于产品路径

---

# 一、项目背景与构想

## 1.1 项目起因

Windows 与 iPhone 之间的文件传输一直存在一定的不便。

Apple 设备之间可以通过系统自带的 AirDrop 进行文件传输，而 Windows 与 iPhone 之间通常需要借助第三方软件、云服务、数据线或局域网文件传输工具。

本项目希望研究一种不同的解决方式：

开发一个基于 ESP32-S3 的独立无线硬件中继器，使 iPhone 能够通过系统自带的 AirDrop 识别并向其发送文件，再由 ESP32-S3 将文件实时转发给 Windows。

整个过程中：

- iPhone 不安装任何第三方 App。
- Windows 不安装任何第三方应用程序。
- Windows 不运行专门的后台服务。
- ESP32-S3 不保存完整文件（产品硬约束；E15/R6 raw Flash 单文件暂存仅为实验/诊断，见 7.1 与当前快照）。
- 不依赖云服务器或互联网。
- 允许传输速度较慢。
- 首轮使用 ESP32-S3 开发板，具体板型和内存配置以上板记录为准。

项目的核心价值不是传输速度，而是研究低成本 MCU 能否承担 AirDrop 接收和无线协议桥接任务。

## 1.2 核心产品构想

将 ESP32-S3 设计成一个独立的 AirDrop 接收中继器。

目标使用体验：

1. ESP32-S3 上电。
2. 用 USB 数据线将 Windows 连接至开发板的原生 USB 口，在 Edge 或 Chrome 打开接收页并准备接收。
3. 在 iPhone 的「文件」App 选择文件，通过原生 AirDrop 选择桥接设备并确认发送。
4. 桥接设备通过有限 RAM 缓冲实时转发，浏览器接收并保存文件。

最终希望实现：

**iPhone 原生 AirDrop → ESP32-S3 → USB CDC-NCM 网卡 → Windows 浏览器（HTTP）**

> **2026-12-25 架构决定与实机闭环**：用户明确受限于存储空间，Receiver 产品主线必须**不落盘**，只做有界 RAM 的端到端流式转发，由 Windows 浏览器保存最终文件。E15/R6 raw `storage` 单文件及持久目录下载仅保留为实验/诊断证据，不属于产品路径；不再规划文件系统、多文件目录、列表或删除。Apple 身份验证、Contacts Only 明确不属于本项目目标。**同日最终不落盘流式候选已在真实 iPhone + Windows Chrome 实机闭环连续两轮成功**：`IMG_2604.JPG` 1,016,681 B → 增量 chunked→dvzip/tinfl→ODC CPIO → 固定 32 KiB relay/背压 → USB HTTP `GET /airdrop-live` → Chrome 保存，SHA-256 `49A1D3AD…829155` 与源完全一致；iPhone 显示成功。最终候选 `idf-build-stream/s3_bridge_usb_ncm.bin` **1,003,360 B / sha256 `EC33B6A269C76CD5F51594CFB110E33847D1F3B0B8E4732BB25EB42FEBFED8BE`**，已烧录 COM4；主日志 `logs/r6_stream_live_round6_final.log`，无 `STORAGE-`/panic/WDT/ALLOC/overflow/STALL，`GET /airdrop-download` 404。主机 CTest 23/23。实机发现并修复 httpd 栈溢出与末尾零块未到达的语义完成处理。**随后取消/断线专项也已通过**：iPhone 手动取消与 Chrome 中途退出都在同一上电周期清理为 `aborted/buffered=0`、无成功残片，并立即重试成功；四份 `IMG_2604` 保存副本哈希全部一致（`logs/r6_stream_cancel1.log`、`logs/r6_stream_browser_cancel.log`）。更长时间/更大文件 soak 与更细时延统计尚未做。
>
> **2026-12-22 历史进度**：项目为**双向 AirDrop**。Receiver 主方向已从 E15 的匿名单文件 raw Flash 持久化推进到 R6 首轮端到端实机：USB NCM + AirDrop Receiver 组合固件接收 iPhone 原生发送的 65,536 B 测试文件，完成 `/Discover`、`/Ask`、`/Upload`、紧凑工作区 tinfl/ODC CPIO、raw `storage` 写入/回读与 CRC 目录发布；Windows Chrome159 经 USB HTTP 实际点击下载保存且 SHA-256 与源一致，重启后仍可复读。**当时为无文件系统/多文件的单文件实验原型；组合固件在活跃连接期内存紧张，encoded body 上限自动回退为 24 KiB；发现/握手多次重试后才成功且 UI 出现时延不稳定；仅一轮完整成功，可靠取消/重试和三次连续验收未完成，M4 未按原最终标准完整通过、M5–M7 未完成最终验收。** E15/R6 把完整主文件写入独立 Flash 分区只是实验例外，2026-12-25 已确定产品主线不落盘。Sender 方向保持两次匿名单文件实机送达的独立成果，不替代 Receiver 验收。详见 [实验日志](docs/experiment-log.md)、[实机验证矩阵](docs/awdl-validation.md) 与 [变更记录](CHANGELOG.md)。

# 二、项目目标与硬性约束

## 2.1 必须实现的目标

| 项目 | 要求 |
|---|---|
| iPhone 端 | 使用原生 AirDrop |
| iPhone 第三方 App | 不需要 |
| Windows 端 | 使用系统自带 Edge / Chrome |
| Windows 第三方软件 | 不需要 |
| Windows 后台服务 | 不需要 |
| 首轮验证主控 | ESP32-S3（ESP32-S3-DevKitC-1，16 MB Flash、8 MB 内置 PSRAM）；单板 AWDL + USB 并行已在 M3 实测通过 |
| 文件存储 | 产品主线不允许保存完整文件；只允许有界 RAM 缓冲。E15/R6 raw Flash 单文件仅为实验/诊断，不属于产品路径（见 7.1 与当前快照） |
| 数据缓存 | 允许少量 RAM 缓冲 |
| 传输方向 | 第一阶段 iPhone → Windows |
| Windows 网络 | USB CDC-NCM 点对点连接，首测 Windows 11，无需无线网卡 |
| 传输速度 | 不作高性能要求 |
| 开发方式 | 开源代码基础上自主研究 |

## 2.2 暂不考虑的功能

第一阶段不考虑：

- Windows 向 iPhone 发送文件。
- 多台 iPhone 同时传输。
- 通讯录模式 AirDrop 兼容。
- 大规模文件并发传输。
- 图形化设备屏幕。
- 锂电池及便携外壳。
- 云端中转。
- 高速文件传输优化。

优先解决最基础的单向文件接收。

# 三、总体技术架构

## 3.1 目标架构

iPhone 与 ESP32-S3 之间使用 AWDL 承载 AirDrop。ESP32-S3 与 Windows 之间使用 USB CDC-NCM 承载 HTTP 流式传输。USB 主方案下关闭 SoftAP，保留现有热点作为无线实验基线。

```text
┌─────────────────────────────┐
│           iPhone            │
│                             │
│       原生 AirDrop           │
│       无第三方 App           │
└──────────────┬──────────────┘
               │
               │ Apple AirDrop
               │ AWDL / IPv6 / TLS
               │
┌──────────────▼──────────────┐
│          ESP32-S3           │
│                             │
│  1. AirDrop 设备发现         │
│  2. AWDL 无线链路            │
│  3. AirDrop 接收协议         │
│  4. 数据解密与解析           │
│  5. 有限 RAM 缓冲            │
│  6. HTTP 流式转发            │
│                             │
│       不保存完整文件         │
└──────────────┬──────────────┘
               │
               │ USB CDC-NCM
               │ HTTP 附件下载
               │
┌──────────────▼──────────────┐
│          Windows            │
│                             │
│       Edge / Chrome         │
│       本地接收网页           │
│       用户保存文件           │
└─────────────────────────────┘
```

## 3.2 ESP32-S3 内部软件模块

建议采用模块化设计：

| 模块 | 主要职责 |
|---|---|
| BLE Manager | BLE 广播、发现及相关交互 |
| Wi-Fi Manager | Wi-Fi 初始化、信道及网络管理 |
| USB 网卡（计划） | 原生 USB CDC-NCM、Windows 点对点网络和 USB 链路状态 |
| AWDL Research | AWDL 帧、同步及无线链路研究 |
| AirDrop Protocol | 设备发现、TLS、HTTP、文件传输协议 |
| Stream Manager | 文件数据流管理 |
| RAM Buffer | 有限内存缓存 |
| HTTP Server | 提供 Windows 浏览器访问接口 |
| Web Interface | 显示设备状态、传输进度 |
| Debug Logger | 串口日志、内存和协议状态监控 |

注意：AirDrop 不是简单的 BLE 文件传输协议。BLE 在部分设备发现和唤醒流程中发挥作用，AWDL 则承担 Apple 设备之间的 Wi-Fi 点对点通信。两者需要分别研究。

> **历史补充（2026-12-22，架构取舍已于 2026-12-25 确定）**：Wi-Fi SoftAP、BLE 与 AWDL 基线均已上板验证；Windows USB CDC-NCM 网卡与流式附件下载、AWDL+USB 并行已通过（M3）。Receiver 在 E15 匿名单文件持久化基础上，R6 已把 USB CDC-NCM/HTTP 与 AirDrop Receiver 组合同板实机：iPhone 原生发送65,536 B经紧凑工作区 tinfl/ODC CPIO写 raw `storage`、回读并发布CRC目录，`/api/airdrop` 可查，Chrome159实际点击下载并由设备端校验输出，重启后仍可下载同哈希文件。活跃期内存紧张时encoded body上限降为24 KiB，多次TLS重试后才成功；可靠取消检测、三次连续和最终验收未完成。**2026-12-25 已确定产品主线不落盘，raw storage 仅保留为实验/诊断；Apple 身份与 Contacts Only 不在产品范围内。** Sender方向两次单文件实机送达为独立成果。详见实验日志、验证矩阵与变更记录。

# 四、硬件选型

## 4.1 第一阶段硬件

| 硬件 | 用途 | 状态 |
|---|---|---|
| ESP32-S3-DevKitC-1 | 主控 | 已确认：芯片 v0.2、16 MB Flash、8 MB 内置 PSRAM；M0–M3 及 Sender 单文件实验使用同一块板 |
| Windows 电脑 | 浏览器和调试 | 已有 |
| iPhone | AirDrop 测试 | 已有 |
| USB 数据线 | 原生 USB 传输数据，开发阶段可另接 USB 转串口用于烧录和日志 | 按实机配置 |
| 面包板 | 可选 | 暂不需要 |
| SD 卡模块 | 文件存储 | 不需要 |
| OLED | 状态显示 | 暂不需要 |

首期验证单块 ESP32-S3 开发板的能力。

## 4.2 ESP32-S3 的硬件能力与限制

ESP32-S3 具有：

- 2.4GHz Wi-Fi。
- Bluetooth Low Energy。
- 双核 32 位 Xtensa LX7 处理器。
- 片上 SRAM，部分芯片和模组提供 PSRAM。
- Wi-Fi 原始数据帧相关接口。

需要特别注意：

1. ESP32-S3 不支持 Bluetooth Classic。
2. ESP32-S3 只有一套 2.4GHz 射频资源。
3. Wi-Fi 和 BLE 通过时分复用共存。
4. Wi-Fi 原始帧发送接口有数据帧类型限制。
5. ESP32-S3 使用原生 USB OTG 口提供 CDC-NCM 网卡。当前 DevKitC-1 使用独立的 USB 转串口口烧录和记录日志。

因此，S3 是否能够完整实现 AWDL 曾是最重要的待验证事项。截至 2026-12-22：S3 的 AWDL 被动接收、同步发送、双向 IPv6、mDNS、自签实验 TLS 1.2 与 AirDrop 匿名单文件接收持久化均已实机走通；但产品所需的经 USB CDC-NCM 到 Windows 浏览器的不落盘有界流式转发及最终验收仍未通过。Apple 身份验证与 Contacts Only 不属于本项目目标；E15/R6 raw Flash 全文暂存仅为实验/诊断，不再是产品方案。

# 五、核心技术研究

## 5.1 第一项：AirDrop 设备发现

目标：

让 iPhone 的 AirDrop 设备列表中出现 ESP32-S3。

需要研究：

- BLE 相关发现及唤醒机制。
- AWDL 设备发现。
- DNS-SD / mDNS 服务发现。
- Apple 设备身份信息。
- IPv6 链路本地地址。
- AWDL 邻居关系。

成功标准：

iPhone 能在原生 AirDrop 界面中识别 ESP32-S3。

这一步不能用普通 BLE 扫描成功代替。

## 5.2 第二项：AWDL 无线链路

研究内容：

- IEEE 802.11 原始帧接收。
- 原始帧发送。
- AWDL 管理帧。
- AWDL 同步机制。
- 信道及时间片行为。
- IPv6 链路通信。

重点研究 ESP-IDF：

- Wi-Fi Promiscuous Mode。
- `esp_wifi_80211_tx()`。
- Wi-Fi 信道管理。
- BLE/Wi-Fi 共存机制。

特别注意：ESP-IDF 的原始帧接口不能发送所有类型的帧，不能直接假定它能够完整承载 AWDL。

## 5.3 第三项：AirDrop 文件接收协议

需要研究：

- DNS-SD。
- TCP。
- TLS 1.2。
- HTTP 请求与响应。
- Binary Property List。
- `/Discover`。
- `/Ask`。
- `/Upload`。
- CPIO 数据结构。
- DVZip 数据格式。

研究重点是先实现能够触发 iPhone 原生接收确认的协议交互，再逐步完成文件接收。

## 5.4 第四项：实时数据转发

设计有限 RAM 缓冲机制。

示意：

```text
AirDrop 数据输入
       │
       ▼
  RAM 环形缓冲区
       │
       ▼
 HTTP 流式输出
       │
       ▼
 Windows 浏览器
       │
       ▼
 用户保存文件
```

要求：

- 不使用 SD 卡。
- 不创建完整文件副本。
- 不使用完整文件大小的 RAM 缓冲。
- 支持数据分块。
- 支持流量控制。
- 支持传输状态统计。
- 断开后清理未完成的数据。

如果 AirDrop 协议层必须处理加密、压缩或归档格式，可以使用小块缓冲进行增量解析。

# 六、分阶段开发计划

> 以下阶段 0–6 最初按 Receiver 主目标（iPhone → ESP32 → Windows）编写，验收定义保留；截至 2026-12-22 的实机状态见 10.2 节。另一个方向的 Sender 实验单独记录，不改变 M5–M7 的最终验收口径。

## 阶段 0：开发环境与项目准备

目标：搭建可重复的开发环境。

任务：

1. 确认 ESP32-S3 开发板具体型号。
2. 安装 ESP-IDF。
3. 配置 Python、串口驱动和编译环境。
4. 创建 Git 项目仓库。
5. 建立固件、日志、文档和测试目录。
6. 确认能够正常烧录和查看串口输出。

交付成果：

- 可正常运行的 ESP32-S3 工程。
- 基础日志系统。
- 项目目录结构。

## 阶段 1：BLE 与 Wi-Fi 基础实验

目标：验证 S3 的双无线功能。

任务：

1. BLE 广播。
2. iPhone 普通蓝牙设备扫描。
3. BLE GATT 基础服务。
4. Wi-Fi AP 建立。
5. 使用具备 Wi-Fi 的客户端连接 ESP32-S3 热点。
6. 浏览器访问 ESP32 网页。
7. 同时运行 BLE 和 Wi-Fi。
8. 记录内存、连接状态和丢包情况。

成功标准：

- iPhone 能发现普通 BLE 广播。
- 无线客户端能访问 ESP32 网页并下载测试附件。
- BLE 与 Wi-Fi 能够基本共存。

注意：这只是无线基础验证，不代表 AirDrop 已经兼容。

## 阶段 2：AWDL 双向链路与 USB 下载并行验证

保持 SoftAP 关闭，独立验证固定信道上的接收、同步及 S3 与目标 iPhone 的双向 IPv6，分别记录驱动返回、空口观察和对端响应。同时可启动独立的 USB CDC-NCM 实验，验证 Windows 枚举、点对点 IP、状态页和附件校验。两项可复现后，在相同的 AWDL 工况下接入 USB，再叠加 Windows 下载，核对两条链路能否同时工作。

按 [实机验证矩阵](docs/awdl-validation.md) 核对证据。M2 验收 S3 的独立 AWDL 链路，M3 验收 USB 单项和两条链路并行。M2 受阻时用同一块 S3 和同一台 iPhone 对比 espDrop 的探测配置，并记录 SDK 版本和板卡要求。M3 受阻时按 USB 枚举、IP、HTTP 和并行条件分层定位。确定可用拓扑后进入原生发现和接收协议实现。

## 阶段 3：AirDrop 设备发现

目标：在阶段 2 验证的拓扑上，让桥接设备出现在目标 iPhone 的原生 AirDrop 列表中。固定 iPhone 型号、iOS 版本和发现模式，记录实际出现的 AirDrop Code 提示。

任务：

1. 研究 Apple AirDrop 的发现机制。
2. 阅读 espDrop、OWL、omdrop 相关代码。
3. 研究 AWDL 邻居和 DNS-SD。
4. 研究 BLE 唤醒相关行为。
5. 实现最小必要协议模块。
6. 使用真实 iPhone 进行测试。

成功标准：

iPhone 原生 AirDrop 能发现 ESP32-S3。

这是项目第一个关键里程碑。

## 阶段 4：AirDrop 文件接收

目标：iPhone 能够向 ESP32-S3 发送真实文件。

任务：

1. 实现必要的 AirDrop 接收协议。
2. 完成设备发现和连接。
3. 完成 TLS 会话。
4. 完成文件接收请求。
5. 处理数据分块。
6. 处理必要的归档和压缩格式。
7. 将数据交给 RAM 流式转发模块。

成功标准：

iPhone 通过原生 AirDrop 向 ESP32-S3 发送文件，ESP32 能够完成接收流程。

首期选用一台已记录型号和系统版本的 iPhone，通过「文件」App 发送一个固定的 64 KiB 测试文件。根据该发送路径测到的确认流程和封装格式增量解析文件，分别记录上传字节数、文件字节数和 SHA-256。

## 阶段 5：Windows 浏览器实时接收

目标：不安装 Windows 软件，直接通过浏览器获取文件。

任务：

1. ESP32-S3 提供本地网页。
2. 浏览器访问设备地址。
3. 建立文件接收通道。
4. 通过普通 HTTP 附件下载流式发送文件。
5. 用浏览器自身的保存功能写入 Windows 端。
6. 处理传输完成和异常中断。

成功标准：

Windows 浏览器经 USB 网卡实时接收并保存文件。USB CDC-NCM 单项与并行下载已在 M3 实机通过（Chrome 保存 64 KiB 模拟附件、哈希匹配、物理拔插恢复）；E15 已把真实 iPhone 单文件流式写入 raw Flash，R6 组合固件已通过 USB NCM HTTP 在 Chrome159 实际下载保存，设备端重算哈希一致且重启后可复读。但内存紧凑上限24 KiB、仅单文件/一轮成功，可靠取消与三次连续复验未完成，M5–M7 最终验收仍待完成。

浏览器必须提前打开并准备接收，避免依赖 Windows 额外后台程序。

## 阶段 6：完整流程联调

目标：完成完整单向传输。

测试流程：

1. ESP32-S3 上电。
2. Windows 通过开发板的原生 USB 口接入 CDC-NCM 网卡，确认该接口拥有点对点 IP 地址。
3. Windows 打开浏览器接收页面。
4. iPhone 打开 AirDrop。
5. 发现 ESP32-S3。
6. 选择接收设备。
7. 确认发送。
8. ESP32-S3 实时转发。
9. Windows 浏览器接收文件。
10. 校验文件完整性。

成功标准：

用同一台 iPhone 和同一个 64 KiB 文件连续完成三次原生 AirDrop 经 USB 到 Windows 的传输，每次文件长度和 SHA-256 一致。再中途取消一次，验证浏览器报告失败、会话清理且重新发起成功。Windows 无可用 Wi-Fi，桥接服务离线运行，数据仅经过有界 RAM 缓冲。

# 七、无完整文件存储设计

> **2026-12-22 状态例外**：本节原原则保留为最终目标基线。E15 实机为验证完整性，使用独立 raw `storage` 分区（`0x200000–0x400000`）暂存了单个 64 KiB 主文件并经回读校验；这偏离原定“不将完整文件写入 SPI Flash”的约束，属于实验性例外，是否保留到最终方案需另行确认，不能被视作最终架构已接受。

## 7.1 设计原则

本项目不保存完整文件。

允许：

- 网络协议内部缓存。
- TLS 加密记录缓存。
- 小块文件数据缓存。
- 环形缓冲区。
- 必要的协议解析状态。

禁止：

- 将完整文件写入 SPI Flash。
- 将完整文件写入 SD 卡。
- 为了中转而创建完整文件副本。

## 7.2 流量控制

需要解决：

当 Windows 浏览器读取速度低于 iPhone 发送速度时，ESP32-S3 如何处理？

建议采用有界缓冲策略：

- 缓冲区满时暂停从上游读取，让下游继续排空缓冲。
- 尽可能通过传输协议的流量控制让上游减速。
- 不能减速时，允许传输失败并报告错误。
- 不允许无限占用 RAM。

## 7.3 数据完整性

需要实现：

- 文件总长度统计。
- 分块序号或传输状态。
- 传输结束标志。
- SHA-256 文件校验。
- 异常中断识别。

注意：浏览器写入目标文件时，也要考虑文件尚未完成的情况。

# 八、主要技术风险

| 风险 | 严重程度 | 解决思路 |
|---|---|---|
| S3 无法建立可重复的 AWDL 链路 | 很高 | 先验证对端响应和双向 IPv6，受阻时在同一块 S3 上用 espDrop 对照 |
| AirDrop 发现机制复杂 | 很高 | 参考 espDrop 和 OpenDrop |
| S3 内存不足 | 高 | 静态内存、流式处理 |
| Wi-Fi/BLE 共存不稳定 | 高 | 分阶段测试射频共存 |
| Windows 对 CDC-NCM 的支持 | 高 | 首测 Windows 11 系统驱动及插拔重连，记录实际系统版本 |
| AWDL 与 USB 下载并行时的资源竞争 | 高 | 比较独立、USB 空载和 USB 下载工况，记录响应、下载结果和内存低点 |
| TLS 资源消耗较大 | 高 | 控制缓冲区及连接数量 |
| 浏览器收到截断响应 | 中 | 使用普通 HTTP 附件，校验长度并测试中断重试 |
| Windows 浏览器中途关闭 | 中 | 增加超时及异常清理 |
| iOS 版本协议差异 | 中高 | 建立不同版本测试记录 |

特别重要：

ESP32-S3 的 Wi-Fi 与 BLE 共享 2.4 GHz 射频。Windows 侧走 USB，消除了热点客户端在同一射频上的竞争。AWDL、BLE 与 USB/HTTP 并行时的调度和 RAM 开销仍需实测。

因此，不能提前保证最终的双链路架构一定能够在 S3 上实现。它必须成为独立的技术验证项目。

# 九、开源项目与技术资料

以下项目提供研究和对照基线。比较时记录板型、ESP-IDF、目标系统版本、传输方向和 Windows 侧链路。

## 9.1 espDrop

GitHub：

https://github.com/Krydix/espDrop

研究价值：

- 面向嵌入式设备的 AirDrop/AWDL 实现。
- ESP32-S3 与真实 iPhone 的实验。
- AirDrop DNS-SD 发现。
- IPv6 链路通信。
- TLS 和 AirDrop 文件接收。
- 有限内存流式发送研究。

这是本项目最值得优先阅读的参考仓库。

espDrop 的 ESP32-S3 实测为独立 AWDL 提供正对照。本项目仍需验证目标 iPhone 的入站传输，以及 AWDL 与 Windows USB 下载的并行结果。

## 9.2 omdrop-owl-windows

GitHub：

https://github.com/dantdmdarealguy/omdrop-owl-windows

研究价值：

- Windows 与 Apple 设备 AirDrop 通信。
- ESP32 无线射频桥接。
- AWDL 实现。
- 文件接收和发送。
- 802.11 原始帧接口。

注意：它仍然需要 Windows 侧运行程序，不符合本项目最终无软件安装的要求，但非常适合研究 AWDL 无线实现。

## 9.3 AirBridge

GitHub：

https://github.com/tianrking/AirBridge

研究价值：

- ESP32-S3 AWDL 实现。
- 浏览器与 ESP32 通信。
- Web Serial。
- Windows 端文件接收。
- 流式传输和校验。

注意：该项目目前的开发目标是 ESP32-S3，部分浏览器及真实设备传输能力仍在验证中。

## 9.4 ESP-IDF 官方文档

ESP32-S3 数据手册：

https://documentation.espressif.com/esp32_s3_datasheet_en.pdf

Wi-Fi 原始帧接口：

https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/wifi-driver/wifi-vendor-features.html

Wi-Fi 与 BLE 共存：

https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-guides/coexist.html

# 十、开发管理与里程碑

## 10.1 里程碑定义

| 里程碑 | 验收成果 | 优先级 |
|---|---|---|
| M0 | S3 编译和烧录环境 | 必须 |
| M1 | BLE + Wi-Fi 基础共存 | 必须 |
| M2 | SoftAP 关闭时，S3 与目标 iPhone 可重复建立 AWDL 双向 IPv6 | 技术决策 |
| M3 | Windows USB 网卡单项通过，并验证 AWDL 与 USB HTTP 下载并行 | 架构决策 |
| M4 | iPhone 原生 AirDrop 发现 S3 | 核心 |
| M5 | iPhone 成功向 S3 发送文件 | 核心 |
| M6 | Windows 浏览器经 USB 网卡保存流式下载，完成截断与重试测试 | 核心 |
| M7 | 原生 AirDrop 单文件中继三次通过完整性校验，取消后可重试 | 最终目标 |

## 10.2 每个阶段必须留下的记录

**截至 2026-12-22 的实机状态（以最新日志为准）：**

- **M0–M3 通过**：ESP32-S3-DevKitC-1 烧录/串口与 BLE、SoftAP、BLE/Wi-Fi 共存基线已完成；M2.1 被动接收、M2.2 发送调用零失败、M2.3 三轮匹配 IPv6 Echo Reply（20/19/18）通过；M3 USB CDC-NCM 单项（Chrome 保存 64 KiB 模拟附件、SHA-256 匹配、物理拔插恢复）与 AWDL 并行三轮通过（USB 空载 16/15/19 个、下载并行 18/14/18 个匹配回复，每轮 4 次下载完整，下载前/中/后均有回复）。
- **M4 Receiver：匿名实验单文件链路已走通至 R6 实机首轮，未按原最终标准完整通过**：M4-A/H1 已实机确认发现与 TCP 尝试；E8–E13 解决 AWDL 窗口/响应时序并使 `MBEDTLS_SSL_IN_CONTENT_LEN=8192` 生效，多次完成自签 TLS 1.2、chunked `/Discover` 200、完整 `/Ask`（wire4419→decoded4406，plist valid）200；E14–E15 在独立新连接收完真实 `/Upload`（`application/x-dvzip`、chunked），目标端增量 tinfl→ODC CPIO→raw storage 落盘单文件并回读验证。R6 组合固件进一步完成一次完整实机端到端：iPhone用户确认 `s3bridge` 出现、发送成功；串口记录紧凑工作区(24 KiB body+32 KiB字典)、Upload wire5906→body5893、回读及目录发布、`AIRDROP-UPLOAD-STORAGE-OK`、tls=1 status=0；USB NCM `/api/airdrop` 可查询，curl与Chrome159实际点击下载保存65,536 B且SHA-256一致，RTS重启后仍可下载同哈希，设备日志STORAGE-DOWNLOAD ok。仍为匿名自签实验profile，Apple身份验证未实现；发现/握手多次重试后才成功、UI出现时间不稳定；组合固件活跃期内存紧张，encoded body紧凑上限24 KiB，仅最近单文件无文件系统/多文件/续传/下载锁，仅一轮成功且可靠取消/服务端截断与三次连续复验未完成。E15/R6完整文件落盘仅为实验/诊断，2026-12-25 已确定产品主线不落盘，该路径不计入产品验收。
- **Sender 方向实验实机通过**：2026-12-21 在 iOS 26.x iPhone（解锁亮屏、控制中心 AirDrop 接收面板选“所有人（10 分钟）”、分享表单关闭）上两次收到内置 69 B `hello.png`。流程为 Apple Continuity BLE 唤醒广播 → iPhone 在 AWDL 上以 mDNS 发布接收端（端口 8770、`flags=111611`）→ Sender 发现阶梯收齐 PTR/SRV/TXT/AAAA 并绑定本机 AWDL 地址连接 IPv6 TCP → mbedTLS TLS 1.2 → 同一连接 `POST /Ask` 200 → `POST /Upload` 200；最终轮 `logs/sender_live_8_final.log` 在 12.10 s 报 `SENDER-RESULT ok=1 ask=200 upload=200`，用户确认 `s3bridge` 原生提示并收到文件。**边界**：Everyone 匿名实验 profile、单个小文件、单次尝试、无重试/大文件流式/多接收端选择，TLS 客户端不校验证书，Contacts Only/Apple 身份未验证；最终 Sender 镜像 1,138,288 B 与成功日志均保留，但当前板卡是 R6 USB NCM + AirDrop Receiver 组合镜像（原生USB为NCM、调试UART为COM4），Sender不在板卡上。该结果属于 Sender 方向，不代表 Receiver 的 M4、M5–M7 或 Apple 身份验证通过。
- **下一步（2026-12-25 更新）**：产品主线**不落盘、有界 RAM 的端到端流式转发**已实现并完成两次真实 iPhone/Chrome 实机闭环（`logs/r6_stream_live_round5.log`、`logs/r6_stream_live_round6_final.log`）；最终候选 `EC33B6A2…FED8BE` 已在 COM4。已验证真实 zlib/tinfl 增量、固定内存、USB HTTP chunked 到 Windows 保存与源 SHA-256 一致、无 raw storage 写入；主机 CTest 23/23。修复项：httpd 栈溢出；完整 CPIO/dvzip 已结束但 iPhone 未送达 HTTP 末尾零块时的语义完成并立即响应。**后续可选专项**：更多轮/更大文件 soak 压力、时延统计、更细的浏览器取消文件系统差异检查。取消/断线后的清理与同周期重试专项已通过（`logs/r6_stream_cancel1.log`、`logs/r6_stream_browser_cancel.log`）。Apple 身份与 Contacts Only 明确不在范围内。完整证据与边界见 [实验日志](docs/experiment-log.md)、[实机验证矩阵](docs/awdl-validation.md) 与 [TLS 时序实验](docs/m4b-tls-timing-experiment.md)。

每次实验记录：

- 日期。
- 固件版本。
- ESP-IDF 版本。
- 开发板型号。
- iPhone 型号及 iOS 版本。
- Wi-Fi 工作模式。
- BLE 工作状态。
- 内存使用量。
- 实验现象。
- 串口日志。
- 是否成功。
- 失败原因。
- 下一步实验。

## 10.3 项目开发原则

1. 不提前购买不必要的硬件。
2. 每个阶段先完成最小可运行程序。
3. 先验证硬件能力，再编写复杂协议。
4. 尽量复用成熟开源实现。
5. 不把其他芯片上的实验成果直接当作 S3 的能力。
6. 每个实验保留可重复运行的测试程序。
7. 每完成一个里程碑，更新本计划书。
8. 所有关键协议结论必须有实际测试或可靠资料支撑。

# 十一、第一阶段的具体执行清单

下一次开始开发时，按照以下顺序执行：

- [x] 确认开发板为 ESP32-S3-DevKitC-1，检测到 16 MB Flash 和 8 MB 内置 PSRAM。
- [x] 安装 ESP-IDF（当前为 v6.1.1；早期实验曾用 v5.5.6）。
- [x] 创建项目目录。
- [x] 为 ESP32-S3 交叉编译官方 Hello World。
- [x] 烧录 Hello World 并检查串口输出。
- [x] 实现 BLE 广播（已上板并实测读取）。
- [x] 使用 iPhone 扫描普通 BLE 设备并读取 GATT 特征。
- [x] 实现 Wi-Fi AP（已上板实测）。
- [x] 使用 iPhone 连接 ESP32-S3 热点并下载测试附件。
- [x] 实现简单 HTTP 网页（已上板实测）。
- [x] 同时启动 BLE 广播与 Wi-Fi，验证 iPhone 能经热点下载。
- [x] 测量内存和无线共存情况（M1–M3 与后续日志记录堆/内部块及 BLE、Wi-Fi、AWDL 并行；Receiver/Sender 的最终资源边界仍按各实验继续记录）。
- [x] 建立项目日志。

第一阶段不涉及 AirDrop 协议实现，先建立可靠的 S3 无线开发基础。

# 十二、最终验收标准

项目最终成功需要同时满足以下条件。以下（含 M5–M7）针对 **Receiver 主目标：iPhone 原生 AirDrop → ESP32-S3 → USB CDC-NCM → Windows 浏览器**；2026-12-21 已通过的 Sender 实验（ESP32 → iPhone 单文件）是双向范围中的独立成果，不代替这些条件。

**iPhone 端**

- 使用系统原生 AirDrop。
- 不安装第三方 App。
- 能够识别 ESP32-S3。
- 能够向 ESP32-S3 发送文件。

**ESP32-S3 端**

- 独立运行。
- 不依赖电脑运行 AirDrop 协议。
- 不保存完整文件。
- 仅使用有限 RAM 缓冲。
- 能够完成无线接收和实时转发。

**Windows 端**

- 不安装任何第三方程序。
- 不运行专门的后台服务。
- 只使用 Edge 或 Chrome。
- 在没有可用无线网卡的 Windows 上，通过 USB CDC-NCM 使用系统驱动接收并保存文件。

最终目标是通过单块 ESP32-S3 接收 iPhone 原生 AirDrop，经 USB 转发给 Windows 浏览器，并使用有界 RAM 完成流式传输。

---

# 十三、项目当前决策快照

这是后续开发必须遵循的当前决策：

| 决策项目 | 当前决定 |
|---|---|
| 项目名称 | ESP32-S3 AirDrop Bridge |
| 主控芯片 | ESP32-S3 |
| ESP32-S3 模组 | ESP32-S3-DevKitC-1（芯片 v0.2），16 MB Flash、8 MB 内置 PSRAM |
| 首期硬件 | 已使用单块 ESP32-S3-DevKitC-1 完成 M0–M3、Sender 两次单文件送达，以及 Receiver E15 匿名单文件 raw Flash 落盘实证；最终 Receiver USB/浏览器转发验收仍未通过 |
| iPhone 传输方式 | 原生 AirDrop |
| Windows 传输方式 | Edge / Chrome 浏览器 |
| iPhone 是否安装 App | 不允许 |
| Windows 是否安装软件 | 不允许 |
| 是否需要后台服务 | 不需要 |
| 中间是否保存文件 | 产品主线不允许把完整文件保存到 Flash；只允许有界 RAM 缓冲。E15/R6 raw storage 单文件暂存仅为实验/诊断，不属于产品路径 |
| 是否允许 RAM 缓冲 | 允许 |
| 是否要求高速 | 不要求 |
| 首期传输方向 | iPhone → Windows |
| Windows 主链路 | ESP32-S3 原生 USB CDC-NCM 网卡 |
| 项目范围 | 双向 AirDrop：Receiver（iPhone → ESP32 → Windows）为最终主目标；Sender（ESP32 → iPhone）为实验分支 |
| 已完成实机里程碑 | M0–M3（无线基线、AWDL+USB 并行）、Sender 单文件端到端实验（Everyone 匿名 profile，两次送达 69 B `hello.png`）、Receiver E15 匿名单文件链路：Discover→Ask→Upload→增量解压/CPIO→raw Flash 持久化与独立回读校验一致 |
| 当前 Receiver 状态 | **R6 单文件端到端实机已两次成功（不同镜像各一次）**：旧优化镜像 run54 首次完成 iPhone发送→compact工作区→STORAGE/META→USB API→curl/真实Chrome159下载→重启复读；稳定性第一轮固定实例候选 fixed-r3 再次完整成功（Discover30.073 s、Ask48.913 s、Upload完成58.895 s、min_heap66,244 B、STORAGE-DOWNLOAD ok）。但固定实例三轮冷启动仅1/3完整成功、界面看到2/3、Discover2002/3；随机实例轮换会与iPhone旧实例缓存冲突。仍存在：紧凑encoded body上限24 KiB、TLS/HTTP失败与UI延迟、仅单文件/最近目录无FS/多文件/续传/下载锁；M6取消/三次连续与M7最终验收未通过，Apple身份未实现 |
| 当前板卡镜像（2026-12-23 实验B） | **Experiment B：仅mDNS RX日志异步化** `usb_ncm_r6_mdns_async_logs_candidate`（988,624 B，sha256 `0ed9212f…a489`，`TLS_DUAL_SLOT/UI_LATENCY_PROBE/MDNS_LATENCY_PROBE/MDNS_ASYNC_LOGS=y`）。交错A1/B1/A2/B2/A3/B3各3轮、RTS冷启动60s：两臂UI均0/3合格（仅A2“等很久才出现”，其余无目标/无可共享），0 Ask/Upload，无panic/WDT/ALLOC-FAIL。B的RX→入队全部<1ms（A为8–68ms），提交相对Echo actual典型20–35ms（A 54–138ms）；但HTTP200仍晚到（A 0/1/2，B 2/1/1；最短查询→HTTP200约5.24–5.29s，其余7–42s）。accept→Discover200稳定约3.05–3.19s（TLS约2.2s+后段约0.93–0.97s）。异步化有效但不足；下一步先加精确窗口usable_end/TCP指标纯观测，再单变量优化TLS/HTTP等待或发现波动，详见设计文档§11.10。 |
| 上一板卡镜像（2026-12-23 深化诊断轮，已非当前） | **R6 双槽+mDNS/HTTP深化诊断候选** `firmware/build/esp32s3/usb_ncm_r6_ui_deep_probe_candidate/s3_bridge_usb_ncm.bin`（988,496 B，sha256 `cbc801fe3adb1adbfad55087cefc94353f81e06e4f51dc6de00ee3392f6f0aff`，`DUAL_SLOT=y`、`UI_LATENCY_PROBE=y`、`MDNS_LATENCY_PROBE=y`、固定实例）。已COM4烧录校验；8 s启动正常。60 s采集`logs/r6_ui_deep_probe_round1.log`：用户未看到`s3bridge`，提示无共享对象；HTTP200=0、ASK/UPLOAD=0，无panic/ALLOC-FAIL。mDNS 6次查询RX→入队30–68ms（入队前同步UART日志阻塞）、回复提交相对Echo actual起点+57–123ms，错过peer窗口，尽管driver均ESP_OK；iPhone首次查询即带PTR Known-Answer TTL4500，PTR/公告可达，查询应答太晚未助解析。TLS_UP 5次（conn1/2/7/8/9），conn1/2/7成功TLS后均只收到合法99 B `/Discover`请求头，无chunked body，req_done=0/resp_attempt=0；conn3/4握手-80，conn5/6超时。首查询→首accept→首header约5.28s，与UI 5秒超时吻合。**下一步优先移出mDNS入队前日志并记录usable_end/窗口内调度，再验证body；暂不调TLS。** 详见设计文档§11.8。 |
| 上一板卡镜像（2026-12-23 UI-latency探针轮，已非当前） | **R6 双槽+UI延迟探针候选** `firmware/build/esp32s3/usb_ncm_r6_dual_probe_candidate/s3_bridge_usb_ncm.bin`（986,672 B，sha256 `b9f2a68084cdbb40baf996a7dc4cb2c2fe9c057e441e2e9ab461ec7cb3ad275f`，`DUAL_SLOT=y`、`UI_LATENCY_PROBE=y`、固定实例）。经用户同意由COM4烧录并校验；8 s启动正常（shared TLS ready=1 slots=2、mode=dual-slot、heap150,888/min146,760/largest106,496 B）。60 s探针采集`logs/r6_dual_probe_ui_round1.log`：用户未看到`s3bridge`并提示无共享对象；8次TLS_UP但0个Discover200、Ask/Upload0；目标peer约7.97s首现→首次accept14.34s，成功握手约1.63–3.25s/次；conn5握手36.505s→完整Discover请求42.155s（+5.65s），36ms后RST未能发200；conn2/7仅收到99B请求头，conn3/4/6无HTTP请求；两槽确有约40ms/547ms重叠仍失败；无panic/ALLOC-FAIL，最低堆约99,284 B。**当前不满足UI5秒门禁；下一步优先修正mDNS应答窗口内确定性送达与首次Discover全链路，详见设计文档§11.6。** |
| 上一板卡镜像（双槽候选，已非当前） | **R6 opt-in 双槽 TLS 候选** `firmware/build/esp32s3/usb_ncm_r6_dual_candidate/s3_bridge_usb_ncm.bin`（984,800 B，sha256 `81b1fe0c3342690a31635bb139337e51566a077c4cec7d10b272f36dfba7f20f`，`DUAL_SLOT=y`、固定实例 `f85b1b920e78`、失败摘要/逐帧静默/短轮询/存储流式开、FINAL_FLIGHT_IMMEDIATE/TLS_TRACE未设，复位镜像含 `close(fd)` 修正）。经用户明确授权由 COM4 烧录，esptool 校验数据哈希；8 s 启动采集 `logs/r6_dual_candidate_boot8.log`（150 行）显示 `TLS-SHARED-CONFIG ready=1 session_slots=2`、`AIRDROP-TLS-LISTEN mode=dual-slot ready port=8771`、USB NCM 就绪、无 panic/复位/分配失败，约5.8 s 时 `heap=151,032 B`、`min_heap=146,904 B`、`largest_internal_block=106,496 B`。另经用户就绪确认做约120 s冷启动：第一轮 `r6_dual_candidate_round1_cold.log` 用户未操作仅作空闲烟测；第二轮 `r6_dual_candidate_round2_cold.log`（609行）用户反馈 iPhone 看到 `s3bridge` 并发送成功，前三次握手 `status=-80` 后 `conn4 slot0` Discover200、`conn5 slot1` Ask200、`conn6 slot1` Upload 65,536 B `s3-bridge-demo.bin`，STORAGE-FILE readback=ok、STORAGE-META ok、`tls=1 status=0`；随后 `/api/airdrop` 与下载校验 SHA-256 均为 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033`。上传期紧凑工作区 `body_limit=24576 dict=32768`，全程最低 `min_heap=62,428 B`（比旧固定实例成功轮66,244 B低约3,816 B），无 panic/看门狗/ALLOC-FAIL；两槽均实际被调度（slot0 conn1/2/4、slot1 conn3/5/6），但低开销日志未确认出现真正的并发重叠，也无 `evicted_upload`。**这是双槽候选的首个有效单轮协议链路成功；仍匿名自签、单文件、初始三次握手失败后重试成功，缺三次连续/取消重试/统计对照，M4 未按最终口径完整通过、M5–M7 未完成最终验收。** 用户随后明确 UI 硬门禁：从点选隔空投送起约5秒内必须出现可选目标，否则提示无人可共享（Ask/Upload整个传输不计入该5秒）；round2 目标 peer 约0.85s出现、首次mDNS公告约1.59s，但前三次握手失败、首次TLS成功约15.31s、首个`/Discover 200`约16.34s，故不满足UI门禁，下一步先做低开销UI-latency诊断与首次握手/Discover优化（见设计文档§11）。 静态回退镜像仍为 `firmware/build/esp32s3/usb_ncm_r6_quiet_restore/s3_bridge_usb_ncm.bin`（981,648 B，sha256 `06bee675919a3ec303e8e2622f12eeafbd417b5404a3d00ebd122ef32b6381fd`）；原生USB为TinyUSB NCM、调试UART COM4、COM5不存在；Sender镜像/日志保留但不在板卡 |
| 最重要的技术难点（Receiver） | 把当前“先完整收包再解码/落盘”的实验原型改成**真正不落盘的端到端有界流式转发**：TLS/chunked 入站与 dvzip/tinfl、ODC CPIO、USB HTTP 下载同时推进；下游变慢时把背压传回 AirDrop 上传，不能继续吃入或静默丢弃；移除完整请求体（当前 PSRAM 4 MiB）缓冲并控制 RAM；任一端取消/断开时清理并可重试；用多 MB 真实文件验证浏览器保存字节与源 SHA-256 一致且 raw storage 无写入；同时逐步改善发现/握手稳定性与 UI 出现时延。Apple 身份与 Contacts Only 明确不在范围内 |

> **2026-12-22 R6 实机结果**：见 [实验日志](docs/experiment-log.md) run51–run58 与 [变更记录](CHANGELOG.md)。首版组合镜像995,792 B可启动与枚举USB NCM，但最大连续块不足以容纳原96 KiB工作区；内存优化后的984,864 B镜像（TinyUSB NTB缩小、STREAM_STORAGE路径在 largest<98,304时回退24 KiB encoded body+32 KiB字典=57,344 B）启动heap150,504 B/min148,808 B/largest106,496 B，上传时heap最低59,220 B且无失败。完整串口证据已取得：Discover/Ask四级、Upload `wire=5906→body=5893`、STORAGE-FILE回读ok、STORAGE-META ok、Upload200及tls=1 status=0；用户确认iPhone发送成功。下载经设备日志、curl、Chrome159无头实际点击、RTS重启后复读均验证65,536 B和SHA-256一致。**仍只完成一轮成功，紧凑body上限24 KiB且多次TLS重试后才成功；curl限速中断只证明客户端重试，不证明服务端感知取消；M4/M5–M7最终验收未通过。**
>
> **R6 稳定性第一轮实机结果（2026-12-22）**：见 [实验日志](docs/experiment-log.md) 稳定性小节与 [CHANGELOG](CHANGELOG.md)。 `ctest`18/18；随机实例候选981,040 B（sha256 `1feb86c6…504c809e`）先烧录测试：随机第1轮Discover200 71.463 s但无Ask/Upload；第2轮iPhone只查旧实例`e74d…`不查新实例`12e0…`，确认随机轮换与mDNS缓存冲突。经用户确认固定实例后，关闭RANDOM_SERVICE_ID重编981,024 B（sha256 `2eee96df…62628ac96`）并烧录。固定实例三轮120 s冷启动：r1无Discover/无UI；r2于62.15/71.65 s两次Discover200、用户60–120 s看到但发送失败无Ask；r3于30.073 s Discover200、48.913 s Ask四级、57.272 s compact工作区、58.895 s STORAGE/OK，用户30–60 s看到且发送成功，随后curl下载哈希一致、设备STORAGE-DOWNLOAD ok。**界面看到2/3、Discover2002/3、完整端到端1/3；第一轮代码未解决可靠性，且成功轮时延缩短受样本缓存/顺序差异影响不能作严格因果结论。** 证书仍RSA-2048、端口隔离/ECDSA/BLE未动；M6/M7未通过。
>
> **R6 失败摘要诊断实机首轮（2026-12-22，`r6_diag_round1_cold.log`，120 s全失败）**：固定实例诊断候选已烧录，18条摘要全部保留。**7条TLS_UP后HTTP失败**均`tx=6/1433`，`last_tx=16:338,16:9,14:6,16:45`——服务器已生成完整flight与CCS6/Finished45；但AWDL实际eth80/119 B CCS/Finished到TLS_UP后约911–1008 ms才发出（下一周期），与客户端RST同轮，握手后`rx_age≈http_ms`再无HTTP数据。**7条仅发首4帧1382 B**无客户端CKE、2条仅首2帧1035 B、2条BIO零收发（含8 s `-26624`），同时证明首flight失败/队头阻塞。**主瓶颈已实证为最终服务器flight跨窗与iPhone约1 s超时竞争，而非Finished未生成；单连接排队仍待解决。** 下一步优先单变量降低关键路径同步逐帧UART日志（保留失败摘要），测final flight提交到实际空口延迟；之后在统一序号下评估调度/及时发送与并发队列，ECDSA/端口隔离分开。更新评估见 [R6握手失败诊断与并发评估](docs/r6-handshake-concurrency-evaluation.md)，M6/M7未通过。
>
> **R6 逐帧日志静默候选三轮实机（2026-12-22，测试时镜像；现为同行为回退重建）**：用户确认后烧录981,600 B sha256 `59d5285f…f24cf2` APP `5fbf1e7`，固定实例`f85b1b920e78`、FAILURE_SUMMARY开/TLS_TRACE关/QUIET_FRAME_LOGS开。三轮120 s冷启动用户均未见UI、Ask/Upload均0、无panic/分配失败；逐帧TX/TX-FAST/TCP-RX日志均0（Echo/Advert/mDNS/摘要保留）。r1：16条TLS结果，3次Discover200(86.820/101.510/111.990 s)，13条摘要；r2：19条结果，4次Discover200(77.385/103.608/114.105/119.322 s)，15条摘要；r3：24条结果全失败，0次Discover200，24条摘要。前两轮出现收到99 B `POST /Discover` 头后-80或部分application_data后超时的新形态，但仍多为`TLS_UP`后`tx=6/1433`含CCS6/Finished45而客户端未完成请求。**静默三轮UI/Ask0/3、Discover200 2/3轮共7次但第3轮全失败；不能视为稳定修复或已证因果。** 旧构建目录后被自动重编译覆盖，故回退用独立`usb_ncm_r6_quiet_restore` 981,648 B/06bee675…b6381fd（FINAL_FLIGHT_IMMEDIATE未设，行为同静默基线），当前板卡为该回退镜像。
>
> **R6 最终flight即时空口提交实机阴性（2026-12-22，已回退）**：`CONFIG_BRIDGE_AIRDROP_NETIF_TX_FINAL_FLIGHT_IMMEDIATE`实现/测试通过后经用户确认烧录`usb_ncm_r6_finalimm`（烧录时重编译APP36f8967，982,080 B，实际产物sha256 `5907da7f…2658fe829`；提交前编译hash `abcdd47f…a3baa3`）。首轮120 s：625行，逐帧TX/RX仍静默0条；`AWDL-NETIF-FINAL-TX`13条全部`eth=119 raw=145 outside_window=1`，驱动提交成功；TLS结果16条（tls1 -80×12、tls0 -80×3、tls0 -26624×1），13次TLS_UP后HTTP等待约0.9–3.05 s仍`-80 received=0`，0 Discover200/Ask/Upload、用户未见。**窗口外最终CCS/Finished未被iPhone接收/ACK，统一序号下仍复现历史E6阴性；该方案无效，不再尝试。** 已移出基础defaults至显式`sdkconfig.usb_r6_finalimm.defaults`；重新构建并烧录静默回退镜像981,648 B/06bee675…b6381fd（APP36f8967-dirty，FINAL_FLIGHT_IMMEDIATE未设），启动日志正常。当前板卡为该回退镜像；后续转向并发/队头阻塞或握手轮次/证书等其它单变量，M6/M7未通过。

## 项目定位

这不是一个普通的 Wi-Fi 文件传输工具，也不是一个 BLE 文件传输工具。

它是一项以 ESP32-S3 为核心的嵌入式无线协议兼容性实验。

首要验证目标仍是单块 ESP32-S3 能否同时维持 iPhone 的 AWDL 链路和 Windows 的 USB HTTP 下载，并最终把 iPhone 发来的文件实时转发到浏览器。Sender 方向的实机通过证明了目标 iPhone 的 Everyone 接收态可经 BLE 唤醒、AWDL 发现与自签 TLS 1.2 接收 S3 发来的文件，但它不能说明与 iPhone 作为发送方时 `awdl_netif` 服务端的稳定握手、完整 Discover 接受或文件接收已经成功。

即使最终发现 S3 在 AWDL 某个环节存在无法绕过的硬件限制，这个实验仍然能够形成有价值的技术结论。
