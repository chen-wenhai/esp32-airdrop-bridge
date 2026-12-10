# ESP32-C3 AirDrop Bridge
## 项目计划书与技术研究路线

**项目代号：** C3-AirDrop-Bridge\
**文档版本：** V1.0\
**制定日期：** 2026年12月9日\
**项目性质：** 开源协议研究 / 嵌入式无线通信实验 / 原型开发\
**首期主控：** ESP32-C3\
**开发策略：** 低成本、低速率、无完整文件存储、分阶段验证

---

# 一、项目背景与构想

## 1.1 项目起因

Windows 与 iPhone 之间的文件传输一直存在一定的不便。

Apple 设备之间可以通过系统自带的 AirDrop 进行文件传输，而 Windows 与 iPhone 之间通常需要借助第三方软件、云服务、数据线或局域网文件传输工具。

本项目希望研究一种不同的解决方式：

开发一个基于 ESP32-C3 的独立无线硬件中继器，使 iPhone 能够通过系统自带的 AirDrop 识别并向其发送文件，再由 ESP32-C3 将文件实时转发给 Windows。

整个过程中：

- iPhone 不安装任何第三方 App。
- Windows 不安装任何第三方应用程序。
- Windows 不运行专门的后台服务。
- ESP32-C3 不保存完整文件。
- 不依赖云服务器或互联网。
- 允许传输速度较慢。
- 尽量使用现有 ESP32-C3 开发板完成实验。

项目的核心价值不是传输速度，而是研究低成本 MCU 能否承担 AirDrop 接收和无线协议桥接任务。

## 1.2 核心产品构想

将 ESP32-C3 设计成一个独立的 AirDrop 接收中继器。

目标使用体验：

1. ESP32-C3 上电。
2. iPhone 打开系统 AirDrop。
3. iPhone 能够发现 ESP32-C3。
4. 用户选择 ESP32-C3 并确认发送。
5. ESP32-C3 接收文件数据。
6. ESP32-C3 不保存完整文件，而是通过有限 RAM 缓冲实时转发。
7. Windows 用户打开 Edge 或 Chrome。
8. 浏览器访问 ESP32-C3 提供的本地网页。
9. Windows 接收并保存文件。

最终希望实现：

**iPhone 原生 AirDrop → ESP32-C3 → Wi-Fi → Windows 浏览器**

# 二、项目目标与硬性约束

## 2.1 必须实现的目标

| 项目 | 要求 |
|---|---|
| iPhone 端 | 使用原生 AirDrop |
| iPhone 第三方 App | 不需要 |
| Windows 端 | 使用系统自带 Edge / Chrome |
| Windows 第三方软件 | 不需要 |
| Windows 后台服务 | 不需要 |
| 主控 | ESP32-C3 |
| 文件存储 | 不保存完整文件 |
| 数据缓存 | 允许少量 RAM 缓冲 |
| 传输方向 | 第一阶段 iPhone → Windows |
| 网络 | 优先使用 ESP32 自建 Wi-Fi |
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

iPhone 与 ESP32-C3 之间需要实现 AirDrop 兼容通信；ESP32-C3 与 Windows 之间使用 Wi-Fi 和 HTTP 流式传输。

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
│          ESP32-C3           │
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
               │ Wi-Fi
               │ HTTP / WebSocket
               │
┌──────────────▼──────────────┐
│          Windows            │
│                             │
│       Edge / Chrome         │
│       本地接收网页           │
│       用户保存文件           │
└─────────────────────────────┘
```

## 3.2 ESP32-C3 内部软件模块

建议采用模块化设计：

| 模块 | 主要职责 |
|---|---|
| BLE Manager | BLE 广播、发现及相关交互 |
| Wi-Fi Manager | Wi-Fi 初始化、信道及网络管理 |
| AWDL Research | AWDL 帧、同步及无线链路研究 |
| AirDrop Protocol | 设备发现、TLS、HTTP、文件传输协议 |
| Stream Manager | 文件数据流管理 |
| RAM Buffer | 有限内存缓存 |
| HTTP Server | 提供 Windows 浏览器访问接口 |
| Web Interface | 显示设备状态、传输进度 |
| Debug Logger | 串口日志、内存和协议状态监控 |

注意：AirDrop 不是简单的 BLE 文件传输协议。BLE 在部分设备发现和唤醒流程中发挥作用，AWDL 则承担 Apple 设备之间的 Wi-Fi 点对点通信。两者需要分别研究。

# 四、硬件选型

## 4.1 第一阶段硬件

| 硬件 | 用途 | 是否需要购买 |
|---|---|---|
| ESP32-C3 开发板 | 主控 | 已有 |
| Windows 电脑 | 浏览器和调试 | 已有 |
| iPhone | AirDrop 测试 | 已有 |
| USB 数据线 | 固件烧录、供电、串口日志 | 已有或现有 |
| 面包板 | 可选 | 暂不需要 |
| SD 卡模块 | 文件存储 | 不需要 |
| OLED | 状态显示 | 暂不需要 |

首期不增加额外硬件，先研究现有 C3 的能力。

## 4.2 ESP32-C3 的硬件限制

ESP32-C3 具有：

- 2.4GHz Wi-Fi。
- Bluetooth Low Energy。
- 32 位 RISC-V 处理器。
- 有限的片上 SRAM。
- Wi-Fi 原始数据帧相关接口。

需要特别注意：

1. ESP32-C3 不支持 Bluetooth Classic。
2. ESP32-C3 只有一套 2.4GHz 射频资源。
3. Wi-Fi 和 BLE 通过时分复用共存。
4. Wi-Fi 原始帧发送接口有数据帧类型限制。
5. ESP32-C3 没有 ESP32-S3 那样的原生 USB OTG MSC 能力。

因此，C3 是否能够完整实现 AWDL 是本项目最重要的待验证事项。

# 五、核心技术研究

## 5.1 第一项：AirDrop 设备发现

目标：

让 iPhone 的 AirDrop 设备列表中出现 ESP32-C3。

需要研究：

- BLE 相关发现及唤醒机制。
- AWDL 设备发现。
- DNS-SD / mDNS 服务发现。
- Apple 设备身份信息。
- IPv6 链路本地地址。
- AWDL 邻居关系。

成功标准：

iPhone 能在原生 AirDrop 界面中识别 ESP32-C3。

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

## 阶段 0：开发环境与项目准备

目标：搭建可重复的开发环境。

任务：

1. 确认 ESP32-C3 开发板具体型号。
2. 安装 ESP-IDF。
3. 配置 Python、串口驱动和编译环境。
4. 创建 Git 项目仓库。
5. 建立固件、日志、文档和测试目录。
6. 确认能够正常烧录和查看串口输出。

交付成果：

- 可正常运行的 ESP32-C3 工程。
- 基础日志系统。
- 项目目录结构。

## 阶段 1：BLE 与 Wi-Fi 基础实验

目标：验证 C3 的双无线功能。

任务：

1. BLE 广播。
2. iPhone 普通蓝牙设备扫描。
3. BLE GATT 基础服务。
4. Wi-Fi AP 建立。
5. Windows 连接 ESP32-C3 热点。
6. 浏览器访问 ESP32 网页。
7. 同时运行 BLE 和 Wi-Fi。
8. 记录内存、连接状态和丢包情况。

成功标准：

- iPhone 能发现普通 BLE 广播。
- Windows 能访问 ESP32 网页。
- BLE 与 Wi-Fi 能够基本共存。

注意：这只是无线基础验证，不代表 AirDrop 已经兼容。

## 阶段 2：Wi-Fi 原始帧与 AWDL 可行性研究

目标：判断 ESP32-C3 是否能够满足 AWDL 所需的无线底层条件。

任务：

1. 阅读 ESP-IDF Wi-Fi 驱动文档。
2. 验证 Promiscuous Mode。
3. 验证原始帧接口。
4. 研究现有 AWDL 开源项目的无线驱动接口。
5. 对比 C3 与 S3 的硬件限制。
6. 建立协议能力与硬件能力对照表。

成功标准：

形成一份明确的 C3 AWDL 可行性报告。

如果发现硬件驱动存在不可绕过的限制，记录具体限制，而不是继续盲目开发。

## 阶段 3：AirDrop 设备发现

目标：尝试让 ESP32-C3 出现在 iPhone 原生 AirDrop 列表中。

任务：

1. 研究 Apple AirDrop 的发现机制。
2. 阅读 espDrop、OWL、omdrop 相关代码。
3. 研究 AWDL 邻居和 DNS-SD。
4. 研究 BLE 唤醒相关行为。
5. 实现最小必要协议模块。
6. 使用真实 iPhone 进行测试。

成功标准：

iPhone 原生 AirDrop 能发现 ESP32-C3。

这是项目第一个关键里程碑。

## 阶段 4：AirDrop 文件接收

目标：iPhone 能够向 ESP32-C3 发送真实文件。

任务：

1. 实现必要的 AirDrop 接收协议。
2. 完成设备发现和连接。
3. 完成 TLS 会话。
4. 完成文件接收请求。
5. 处理数据分块。
6. 处理必要的归档和压缩格式。
7. 将数据交给 RAM 流式转发模块。

成功标准：

iPhone 通过原生 AirDrop 向 ESP32-C3 发送文件，ESP32 能够完成接收流程。

首期优先使用小型图片进行测试。

## 阶段 5：Windows 浏览器实时接收

目标：不安装 Windows 软件，直接通过浏览器获取文件。

任务：

1. ESP32-C3 提供本地网页。
2. 浏览器访问设备地址。
3. 建立文件接收通道。
4. 采用 HTTP 流式传输或 WebSocket 配合流式下载。
5. 使用浏览器支持的文件写入机制。
6. 处理传输完成和异常中断。

成功标准：

Windows 浏览器能够实时接收并保存文件。

浏览器必须提前打开并准备接收，避免依赖 Windows 额外后台程序。

## 阶段 6：完整流程联调

目标：完成完整单向传输。

测试流程：

1. ESP32-C3 上电。
2. Windows 连接 ESP32 的 Wi-Fi。
3. Windows 打开浏览器接收页面。
4. iPhone 打开 AirDrop。
5. 发现 ESP32-C3。
6. 选择接收设备。
7. 确认发送。
8. ESP32-C3 实时转发。
9. Windows 浏览器接收文件。
10. 校验文件完整性。

成功标准：

在不安装第三方 App、不安装 Windows 软件、不保存完整中间文件的情况下，完成 iPhone 到 Windows 的文件传输。

# 七、无完整文件存储设计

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

当 Windows 浏览器读取速度低于 iPhone 发送速度时，ESP32-C3 如何处理？

建议采用有界缓冲策略：

- 缓冲区满时暂停或限制下游读取。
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
| C3 无法完整实现 AWDL | 很高 | 首先做底层能力验证 |
| AirDrop 发现机制复杂 | 很高 | 参考 espDrop 和 OpenDrop |
| C3 内存不足 | 高 | 静态内存、流式处理 |
| Wi-Fi/BLE 共存不稳定 | 高 | 分阶段测试射频共存 |
| AWDL 与 HTTP AP 同射频冲突 | 高 | 先验证并行网络可行性 |
| TLS 资源消耗较大 | 高 | 控制缓冲区及连接数量 |
| 浏览器无法直接写入目标文件 | 中高 | 研究 File System Access API |
| Windows 浏览器中途关闭 | 中 | 增加超时及异常清理 |
| iOS 版本协议差异 | 中高 | 建立不同版本测试记录 |

特别重要：

ESP32-C3 只有一套 2.4GHz 射频资源。AirDrop 的 AWDL 链路与 Windows 侧 Wi-Fi 网络同时运行时，可能发生信道、时隙和驱动资源冲突。

因此，不能提前保证最终的双链路架构一定能够在 C3 上实现。它必须成为独立的技术验证项目。

# 九、开源项目与技术资料

以下项目作为研究参考，不代表已经可以直接移植到 C3。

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

注意：目前主要针对 ESP32-S3，不能直接认为支持 C3。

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

ESP32-C3 数据手册：

https://www.espressif.com/sites/default/files/documentation/esp32-c3_datasheet_en.pdf

Wi-Fi 原始帧接口：

https://docs.espressif.com/projects/esp-idf/en/latest/esp32c3/api-guides/wifi-driver/wifi-vendor-features.html

Wi-Fi 与 BLE 共存：

https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-guides/coexist.html

# 十、开发管理与里程碑

## 10.1 里程碑定义

| 里程碑 | 验收成果 | 优先级 |
|---|---|---|
| M0 | C3 编译和烧录环境 | 必须 |
| M1 | BLE + Wi-Fi 基础共存 | 必须 |
| M2 | 原始帧能力验证 | 必须 |
| M3 | AWDL 可行性报告 | 必须 |
| M4 | iPhone 原生 AirDrop 发现 C3 | 核心 |
| M5 | iPhone 成功向 C3 发送文件 | 核心 |
| M6 | Windows 浏览器实时接收 | 核心 |
| M7 | 完整端到端流式中继 | 最终目标 |

## 10.2 每个阶段必须留下的记录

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
5. 不把其他芯片上的实验成果直接当作 C3 的能力。
6. 每个实验保留可重复运行的测试程序。
7. 每完成一个里程碑，更新本计划书。
8. 所有关键协议结论必须有实际测试或可靠资料支撑。

# 十一、第一阶段的具体执行清单

下一次开始开发时，按照以下顺序执行：

- [ ] 确认 ESP32-C3 开发板具体型号。
- [ ] 安装 ESP-IDF。
- [x] 创建项目目录。
- [ ] 编译并烧录 Hello World。
- [x] 实现 BLE 广播（待上板验证）。
- [ ] 使用 iPhone 扫描普通 BLE 设备。
- [x] 实现 Wi-Fi AP（待上板验证）。
- [ ] 使用 Windows 连接 ESP32-C3。
- [x] 实现简单 HTTP 网页（待上板验证）。
- [ ] 同时运行 BLE 与 Wi-Fi。
- [ ] 测量内存和无线共存情况。
- [x] 建立项目日志。

第一阶段不涉及 AirDrop 协议实现，先建立可靠的 C3 无线开发基础。

# 十二、最终验收标准

项目最终成功需要同时满足以下条件：

**iPhone 端**

- 使用系统原生 AirDrop。
- 不安装第三方 App。
- 能够识别 ESP32-C3。
- 能够向 ESP32-C3 发送文件。

**ESP32-C3 端**

- 独立运行。
- 不依赖电脑运行 AirDrop 协议。
- 不保存完整文件。
- 仅使用有限 RAM 缓冲。
- 能够完成无线接收和实时转发。

**Windows 端**

- 不安装任何第三方程序。
- 不运行专门的后台服务。
- 只使用 Edge 或 Chrome。
- 能够接收并保存文件。

**最终目标：实现一套低成本、无第三方应用依赖、无完整中间文件存储的 iPhone 到 Windows 原生 AirDrop 无线中继方案。**

---

# 十三、项目当前决策快照

这是后续开发必须遵循的当前决策：

| 决策项目 | 当前决定 |
|---|---|
| 项目名称 | ESP32-C3 AirDrop Bridge |
| 主控芯片 | ESP32-C3 |
| 是否更换 S3 | 暂不更换 |
| 是否购买其他硬件 | 第一阶段不购买 |
| iPhone 传输方式 | 原生 AirDrop |
| Windows 传输方式 | Edge / Chrome 浏览器 |
| iPhone 是否安装 App | 不允许 |
| Windows 是否安装软件 | 不允许 |
| 是否需要后台服务 | 不需要 |
| 中间是否保存文件 | 不允许 |
| 是否允许 RAM 缓冲 | 允许 |
| 是否要求高速 | 不要求 |
| 首期传输方向 | iPhone → Windows |
| 首期网络方式 | ESP32-C3 Wi-Fi |
| 首期开发目标 | BLE + Wi-Fi 基础验证 |
| 最重要的技术难点 | C3 是否能实现 AWDL 和 AirDrop 兼容 |

## 项目定位

这不是一个普通的 Wi-Fi 文件传输工具，也不是一个 BLE 文件传输工具。

它是一项以 ESP32-C3 为核心的嵌入式无线协议兼容性实验。

**我们的第一目标不是尽快做出产品，而是验证：一块资源有限的 ESP32-C3，能否成为 iPhone 原生 AirDrop 与 Windows 浏览器之间的独立无线桥梁。**

即使最终发现 C3 在 AWDL 某个环节存在无法绕过的硬件限制，这个实验仍然能够形成有价值的技术结论。
