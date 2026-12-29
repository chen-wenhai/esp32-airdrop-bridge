# ESP32-S3 AirDrop Bridge

ESP32-S3 离线 AirDrop 桥：iPhone 原生 AirDrop ⇄（AWDL / TLS 1.2）⇄ ESP32-S3 ⇄ USB CDC-NCM ⇄ Windows 浏览器（Edge / Chrome）。Windows 无需无线网卡；接收方向走固定 RAM 的有界流式转发，不落盘。

## 当前状态（2026-12-29）

- **板上固件（COM4）**：R12–R16 组合候选（含 R14 多文件 CPIO 包装路径修复、R16 Sender 写入/BLE/日志），ESP-IDF v6.1.1 构建，镜像 **1,276,048 B / SHA-256 `675D824A19A432B3CE054905F15B9DF46A76A79A9FD2ED7F8C54CE440DD0618C`**，已通过 COM4 烧录与 esptool 哈希校验；`LWIP_TCP_WND_DEFAULT=65535`、`LWIP_TCP_SND_BUF_DEFAULT=32768`。固件备份在本地 `logs/r16_fix_candidate_1276048.bin`；本轮构建目录/临时产物已清理，分支尚未 push/合并。
- **接收（iPhone → Windows）**：真实 `IMG_2604.JPG`（1,016,681 B）两次经 Edge 保存成功，耗时 26.748 s / 27.121 s，平均约 37.1 / 36.6 KiB/s，设备状态均为 `complete`。页面待机只轮询状态；iPhone 上传时弹出文件名/大小/120 秒倒计时确认框，点击“确认接收”后才通过 `/airdrop-live` 流式保存。
- **发送（Windows → iPhone）**：状态页选择/拖放本地文件（≤4 MiB，仅暂存 PSRAM），BLE 唤醒 iPhone 后经 AWDL/TLS `/Ask → /Upload` 发送。`send_test_164k.png`（164,684 B）实测约 65.4 s / 2.5 KiB/s；发送缓冲 64/64 实验更慢（约 78.8 s）已回退到 64/32。
- **R14 多文件 Relay（当前板上，部分真机验证）**：CPIO 中每个主文件按顺序单独进入原有 32 KiB relay，状态页逐文件确认/下载并显示各自状态；支持空文件、重复文件名、AppleDouble 过滤、每归档最多 8 个 CPIO 常规条目（含 sidecar）。**真机发现并修复**：真实 iPhone 三图片归档使用 `./NSIRD_隔空投送_J1xmEH/IMG_2602.JPG` 包装目录路径，旧规则拒绝 `/` 导致元数据前 `corrupt`；修复后首个文件 `IMG_2602.JPG` 953,924 B 已正确弹出确认并传输。**完整三文件接收尚未成功**：首个文件收到 153,154 B 后 AWDL/iPhone 停止发送，300 s 超时 `aborted`；后续重试出现 iPhone 找不到目标/等待中，日志记录 AWDL 握手抢占/失败与 Discover 后无 Ask，属于已知 AWDL/iPhone 链路稳定性遗留，待继续处理。
- **R15 Sender 完善（当前板上，部分真机验证）**：独立有界 Binary Plist（UTF-16 响应字段解码为 UTF-8）、UTI 映射模块；Web Sender 协作取消、`rejected/cancelled/uncertain` 终态与页面取消按钮。**真机已验证**：两次 Windows→iPhone 发送成功（12,420 B 与 150,970 B，均 `ask=200 upload=200`）；20/20 次暂存→启动→取消循环成功，20 次 BLE controller 清理均 `stop=0 deinit=ESP_OK`。**尚未真机验证**：iPhone 拒绝、Upload 响应丢失的 `uncertain`、实际上传中取消；多文件发送仅完成[设计](docs/r15-sender-multifile-design.md)，当前仍只发送单文件。
- **R16 性能优化（当前板上，部分真机测量）**：Sender HTTP chunk prefix/payload/CRLF 合并为单次 transport 写入（4080 B 切片，复用 4096 B scratch，无新增堆；主机 fixture 写调用 10→6）；BLE 唤醒在选定目标/取消/发现失败后提前停止并释放 NimBLE；新增一次性 `SENDER-UPLOAD-BEGIN/SENT` 日志与 [analyze_sender_perf.py](tools/analyze_sender_perf.py)。**真机测量（单样本）**：150,970 B Sender Upload wall 55.644 s ≈ **2.65 KiB/s**，payload BEGIN→SENT 47.083 s ≈ **3.13 KiB/s**；选定目标后确认 `SENDER-BLE stop after_peer=1` 并立即 cleanup。小文件 BEGIN→SENT 仅 34 ms 是 TLS/socket 缓冲吸收、不能当作空口吞吐；尚不足以判断统计上的性能提升，亦未做功耗测量。TCP_NODELAY/TCP 窗口/ACK/AWDL TX 参数保持既有实机基线未盲调。
- **质量状态**：主机 CTest **35/35**（含 R14 包装目录路径、R15 Plist/UTI/取消/分类、R16 写入合并）、页面脚本 `node --check`、MSVC 14.44 ASan 除既有 `awdl_link` C4701 外 **34/34**、ESP-IDF v6.1.1 构建并烧录成功。真机已验证单文件双向（发送两次成功、接收 `IMG_2604.JPG` 1,016,681 B complete）、取消/BLE 清理 20/20；多文件接收仅完成首个文件确认与部分传输，未完成三文件端到端；中文/长文件名发送回归、拒绝/不确定状态、连续 20 次混合发送与 10 分钟长期稳定性仍待验证。
- **已知瓶颈**：接收采样呈 AWDL 突发（瞬时峰值约 138 KB/s、间隔为 0 B/s）；真机多文件首个文件在约 153 KB 后 AWDL/iPhone 停止发送，重试时 AWDL 握手出现 3 s 抢占/失败并在 Discover 后无 Ask。R16 写入合并/BLE 提前释放的真机吞吐收益尚未在多次对照中量化。

## 功能与边界

- **产品主线**：接收方向不写 Flash、只做有界 RAM 流式转发（E15/R6 的 raw Flash 单文件持久化、回读校验和持久目录下载仅保留为实验/诊断能力，不扩展文件系统、多文件目录、列表或删除）。R14 已支持归档内多文件的逐文件确认/流式转发与安全包装目录路径，但真实设备完整多文件链路仍受 AWDL 稳定性影响、尚未验收；产品主线仍不使用 Flash 文件系统。
- **发送**：仍为单文件、仅 PSRAM 暂存、不写 Flash；同一时刻与接收互斥。R15 已加入发送中协作取消与明确终态，真机验证了正常发送与取消清理（拒绝/不确定尚未真机验证）；多文件发送仅设计，尚未实现。
- **身份与限制**：仅匿名自签 ECDSA P-256 实验证书，不含 Apple 身份、Apple 根证书签名或 Contacts Only；不支持断点续传、多文件队列；多文件发送未实现。实际使用中 AWDL 发现/握手偶有失败，需要重试或重新亮屏/打开隔空投送。
- 历史验收矩阵和早期里程碑的正式验收项未全部关闭，详见 [S3 实机验证矩阵](docs/awdl-validation.md) 与 [历史状态与实机里程碑](docs/status-history.md)。

## 目录结构

| 路径 | 内容 |
| --- | --- |
| `firmware/` | ESP-IDF 公共组件与早期独立固件入口（`main/app_main.c`）：`airdrop_protocol`（Receiver/Sender 协议与流式转发）、`awdl_research`（AWDL 帧/调度/mDNS/网卡，名称沿用历史但为主线组件）、`http_server`（状态页与 API）、`ble_manager`、`wifi_manager`、`stream_manager` |
| `experiments/usb_ncm/` | **当前产品构建入口**：USB CDC-NCM 双向固件源码、Kconfig 与各阶段 `sdkconfig.*.defaults` overlay |
| `experiments/*`（其余） | 早期单点实验：BLE 扫描、SoftAP、原始帧、AWDL Echo/TX、AirDrop 发现/TLS/Sender；各自包含 README 与配置 |
| `tests/` | 主机端 C 单元/集成测试、Python plist 测试、fixtures、`third_party/` 测试替身；入口为 `tests/CMakeLists.txt` |
| `tools/` | 串口采集、离线分析脚本与旧实验构建助手；详见 [tools/README.md](tools/README.md) |
| `docs/` | 架构、协议研究、实机验证、设计评估、历史实验日志与归档，索引见下 |
| `logs/` | 本地串口/构建/下载证据与固件备份（`.gitignore` 忽略，不随仓库分发） |
| `.ref/`、`research/repos/` | 上游参考报告/源码的本地缓存（`.gitignore` 忽略） |

## 构建与烧录

环境：ESP-IDF **v6.1.1**（PowerShell 已加载工具链）。当前双向固件由 `experiments/usb_ncm` 工程按固定 overlay 链构建，产物输出到 `idf-build-duplex/`（生成物不纳入版本控制）：

```powershell
$build = "$PWD\idf-build-duplex"
$defs = "sdkconfig.defaults;sdkconfig.usb_airdrop_storage.defaults;sdkconfig.usb_r6_esp32drop.defaults;sdkconfig.usb_r6_psram.defaults;sdkconfig.usb_r6_psram_large.defaults;sdkconfig.usb_r6_psram_opt_preempt3s.defaults;sdkconfig.usb_r6_stream.defaults;sdkconfig.usb_r6_duplex.defaults"
idf.py -C experiments/usb_ncm -B $build -DSDKCONFIG="$build\sdkconfig" "-DSDKCONFIG_DEFAULTS=$defs" build
idf.py -C experiments/usb_ncm -B $build -DSDKCONFIG="$build\sdkconfig" "-DSDKCONFIG_DEFAULTS=$defs" -p COM4 flash monitor
```

- 使用 UART 口烧录/查看日志，原生 USB 口枚举为 USB NCM 网卡（Windows 获得 `192.168.73.x`，设备地址 `192.168.73.1`）。
- overlay 叠加关系记录在 `experiments/usb_ncm/sdkconfig.usb_r6_stream.defaults` 头部及 `sdkconfig.usb_r6_duplex.defaults` 注释；详细接线、接口与历史实测见 [USB NCM 实验说明](experiments/usb_ncm/README.md)。
- `idf.py -C experiments/usb_ncm build` 不带 overlay 时是早期单项 USB NCM 实验配置，不是当前产品固件。

主机测试：

```sh
cmake -S tests -B tests/build
cmake --build tests/build --config Debug
cmake -E chdir tests/build ctest -C Debug --output-on-failure
```

可选 sanitizer 构建（默认关闭，不影响普通测试）：`-DBRIDGE_HOST_SANITIZERS=ON`。MSVC 工具集启用 `/fsanitize=address`（需带 ASan 运行时的工具集，如本机 14.44）；GCC/Clang 启用 `-fsanitize=address,undefined` 并需对应 `libasan`/`libubsan`。另含 `fuzz_smoke` 测试目标（确定性随机/变异输入快速烟测）。

## 使用（当前双向固件）

1. 浏览器打开 `http://192.168.73.1/`。
2. **接收**：保持页面打开；iPhone 隔空投送选择 `ESP32 Bridge` 并发送后，页面弹出待确认窗口，点击“确认接收”选择保存位置，设备开始流式转发。
3. **发送到 iPhone**：页面选择或拖入 ≤4 MiB 文件 → 点击“发送到 iPhone” → 按页面提示让 iPhone 解锁亮屏、隔空投送设为“所有人（10 分钟）”；在 iPhone 弹窗中点击“接受”。页面显示寻找/连接/等待接受/发送进度/完成或失败原因。

## 实验配置

早期实验共用 `firmware/` 与 `experiments/` 下的配置，保留用于复现对应日志：

| 配置 | 用途 |
| --- | --- |
| [ble_scan](experiments/ble_scan/README.md) | 外部 BLE 中央设备扫描 S3 广播并读取 GATT |
| [wifi_ap](experiments/wifi_ap/README.md) | SoftAP、HTTP 状态页与状态接口 |
| [ble_wifi_coexist](experiments/ble_wifi_coexist/README.md) | 单无线与 Wi-Fi/BLE 共存对比 |
| [wifi_raw_frame](experiments/wifi_raw_frame/README.md) | 固定信道被动统计管理帧/数据帧 |
| [awdl_tx](experiments/awdl_tx/README.md) | 固定信道发送受控 AWDL 动作帧并保留被动接收 |
| [awdl_echo](experiments/awdl_echo/README.md) | 按对端 MIF 时钟与信道计划发送 MIF/NS/ICMPv6 Echo |
| [awdl_airdrop](experiments/awdl_airdrop/README.md) | M4-A AirDrop mDNS/BLE 发现诊断（不含 TCP/TLS） |
| [awdl_airdrop_tls](experiments/awdl_airdrop_tls/README.md) | Receiver E8–E15：TLS/Discover/Ask/Upload、tinfl 解码与 raw storage 实验记录 |
| [awdl_airdrop_sender](experiments/awdl_airdrop_sender/README.md) | Sender 方向早期独立实验：BLE 唤醒 → AWDL/TLS → `/Ask`、`/Upload` |
| [usb_ncm](experiments/usb_ncm/README.md) | **当前产品构建**；含 USB NCM、AirDrop 双向、实时流式与网页发送的完整记录 |

旧实验可用 `tools/experiment.ps1` 构建（仅覆盖 ble_scan、wifi_ap、wifi_raw_frame、awdl_tx、awdl_echo、ble_wifi_coexist，见 [tools/README.md](tools/README.md)）。

## 文档索引

**当前主线**

- [软件架构与模块边界](docs/architecture.md)
- [硬件与串口确认](docs/hardware.md)
- [USB NCM / 双向固件说明与实测记录](experiments/usb_ncm/README.md)
- [AirDrop 协议组件说明](firmware/components/airdrop_protocol/README.md)
- [AWDL 组件说明](firmware/components/awdl_research/README.md)
- [流管理器说明](firmware/components/stream_manager/README.md)

**研究、设计与验证（含历史记录）**

- [AirDrop 协议理论](docs/airdrop-protocol-theory.md)
- [协议研究](docs/protocol-research.md)
- [双向 AirDrop 开源实现对照研究](docs/open-source-airdrop-research.md)
- [ESP32Drop 移植记录（R6）](docs/esp32drop-port.md)
- [R6 有界并发设计（§11）](docs/r6-bounded-concurrency-design.md)
- [R6 握手失败诊断与并发评估](docs/r6-handshake-concurrency-evaluation.md)
- [M4-B TLS 握手时序实验](docs/m4b-tls-timing-experiment.md)
- [S3 实机验证矩阵](docs/awdl-validation.md)
- [实验日志（2026-12-10 至 12-22）](docs/experiment-log.md)
- [历史状态与实机里程碑（归档）](docs/status-history.md)
- [项目计划书（立项阶段）](PROJECT_PLAN.md)
- [变更记录](CHANGELOG.md)
