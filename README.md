# ESP32-S3 AirDrop Bridge

研究 ESP32-S3 能否独立接收 iPhone 原生 AirDrop，并通过 USB CDC-NCM 网卡将文件以 HTTP 流式传给 Windows 上的 Edge 或 Chrome。目标是离线运行，Windows 无需无线网卡，桥接设备以有界缓冲流式处理。E15 实验为验证落盘完整性，暂将单个 64 KiB 主文件持久化到独立 raw Flash 分区，这是原定“仅 RAM、不保存完整文件”目标的实验性例外，最终架构取舍待定。**2026-12-21 范围扩展为双向 AirDrop**：ESP32 作为 Receiver 接收 iPhone 文件（项目最终主目标）之外，ESP32 作为 Sender 向 iPhone 原生 AirDrop 发送文件也纳入实验范围。Sender 方向已两次端到端送达内置小文件；Receiver 方向截至 E15 已实机完整走通 `Discover → Ask → 独立新连接 Upload(chunked x-dvzip) → 低层tinfl增量解压 → 增量ODC CPIO解析 → 有界流式raw Flash存储`。目标端流式解码两文件字节数/SHA-256与离线Python一致；用户界面报告发送成功；esptool独立读回开发板物理Flash新增storage分区65536 B，SHA-256与主文件完全一致。当前完成的是单个64 KiB文件的原始分区持久化实验，尚无文件系统/浏览下载接口，USB CDC-NCM转Windows浏览器流式保存与最终验收尚未通过。

已有实机基线：ESP32-S3-DevKitC-1 烧录与串口、BLE 广播/读取/重连、SoftAP 与 Wi-Fi/BLE 共存、USB CDC-NCM 在 Windows 11 系统驱动下的枚举、DHCP、Chrome 保存 64 KiB 附件及物理拔插恢复均通过。AWDL 被动接收、动作帧发送调用和 M2.3 双向 IPv6 三轮（20/19/18 个匹配 Echo Reply）通过；M3 USB 单项及与 AWDL Echo 并行也通过：USB 空载三轮 16/15/19 个匹配回复，并行下载三轮 18/14/18 个匹配回复，每轮 4 次 65,536 字节附件下载的 SHA-256 均匹配，下载前/中/后均有对端回复，USB 状态接口保持 200。

**Sender 方向（ESP32-S3 → iPhone，实验通过）**：`awdl_airdrop_sender` 镜像 1,138,288 B（ESP-IDF v6.1.1）在目标 iPhone（iOS 26.x，解锁亮屏并停留在控制中心“隔空投送”所有人（10 分钟）接收面板）上两次端到端送达内置 69 B `hello.png`。最终轮 `logs/sender_live_8_final.log`：BLE Continuity 广播唤醒 iPhone 发布 `_airdrop._tcp.local` 接收端 → mDNS 发现/选择（端口 8770、`flags=111611`）→ 绑定本机 AWDL 地址并建立 IPv6 TCP（4.76 s）→ TLS 1.2 握手（6.86 s）→ 同连接 `POST /Ask` 200、`POST /Upload` 200（12.10 s，`Sender` 匿名实验 profile）；用户确认 iPhone 弹出 `s3bridge` 原生接收提示，接受后文件到达相册/文件。前一版 `logs/sender_live_7_bind.log` 同样通过。**边界**：仅 Everyone 匿名实验 profile、单个内置小文件、单次尝试、无大文件流式/重试/多接收端选择，TLS 客户端不校验证书、不发送 Apple 身份。**当前 COM5 保留的是 E15 storage Receiver 实验镜像（902,480 B，sha256 653A04C3…A480A1E），不再是 Sender 镜像；原 Sender 成功日志保留，需恢复时须另行经确认烧录。**

**Receiver 方向（iPhone → ESP32，进行中；M4 未按最终标准完整通过，M5–M7 未打通）**：M4-A/H1 确认真实 iPhone 发现并解析本机；E1–E11 逐步定位并解决 AWDL 窗口与响应时序，E8 起多次完成自签 TLS 1.2、chunked `POST /Discover` 与 158 B 匿名 binary plist 200，E11 单条 286 B 响应获 iPhone TCP ACK 完整覆盖。**E13–E15 已实机走通完整匿名接收链路**：`MBEDTLS_SSL_IN_CONTENT_LEN` 提到 8192 B 后，完整读取真实 `POST /Ask`（wire4419→decoded4406，binary plist `valid=1`）并回 111 B 200；iPhone 随后在独立新 TCP/TLS 连接发起 `POST /Upload`（`application/x-dvzip`、chunked，真实 body 5907/5894 等，E14e 有效轮次到 5894 B）；E14e 捕获完整 5894 B 真实 DVZIP 样本，证明旧 64 KiB CPIO 固定缓冲容量不足而非外层格式错误；E15 以低层增量 `tinfl`（32 KiB 字典环）→增量 ODC CPIO parser→sink 完成流式解码，并以 raw `storage` 分区写入单个主文件、忽略 AppleDouble sidecar、写时 SHA-256 + 回读校验通过后才回 Upload 200。**原生 UI 在匿名实验轮次已多次列出并被选中，E15 用户确认 iPhone 显示“发送成功”；但发现/握手仍偶发失败，Apple 身份验证未实现，无文件系统/多文件/列表/读取下载接口，USB CDC-NCM → Windows 浏览器流式保存与最终验收（M5–M7）未通过。** Apple 身份、Contacts Only 等均未实现。

**E15 最终实机更新**：E14e完整样本+低层逐块诊断证明旧64 KiB CPIO上限不足（真实解压66,560 B、运行时退到8 KiB；ROM tinfl前两块DONE、block2仅HAS_MORE_OUTPUT）。E15改为低层增量tinfl（32 KiB字典环）直接喂增量ODC CPIO解析器；run47设备流式哈希主文件`./s3-bridge-demo.bin` 65,536 B=`f0a3a429…d7033`、AppleDouble sidecar229 B=`d3629345…3ccc`，与离线Python完全一致。E15 storage镜像（902,480 B、sha256 `653A04C36E5B03EE58E2A8001D2538ADFE02D2C6FF8B96F90F52203E1A480A1E`）把物理16 MB Flash镜像头改正确并新增独立2 MB `storage`分区(0x200000–0x400000)，未重写factory/NVS区域。存储sink忽略sidecar，只将主文件分块直接写raw分区，写时SHA-256、回读Flash再校验，全部通过才发送Upload 200。run49串口窗口捕到Ask四级，但用户看到发送成功发生在采集窗口后，未捕获到设备成功日志；随后esptool独立读回Flash `0x200000`起65536 B，SHA-256 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033` 与主文件完全一致。**单文件raw Flash持久化、iPhone成功界面及独立读回hash已验证；文件系统/枚举/下载到Windows浏览器仍未实现。**

**R6 下载原型（2026-12-22，代码/交叉编译与主机测试，未烧录）**：`storage` 分区最后 4 KiB 新增 CRC 保护的持久目录记录（名称/长度/SHA-256），新上传先使旧目录失效，仅在长度和回读 SHA-256 全部通过后发布；纯 C `airdrop_download.c/.h` 提供固定 128 B 记录编解码与任意分块流式回读。共享 HTTP 服务新增 `/api/airdrop` 与 `/airdrop-download`，从 raw storage 以 1024 B 块回读、边读边重算 SHA-256，状态页在文件可用时显示下载入口。`experiments/usb_ncm` 新增 `CONFIG_USB_NCM_AIRDROP_RECEIVER` 组合实验，把 USB CDC-NCM/HTTP 与 AWDL AirDrop Receiver 放在同一固件中；组合映像 995,792 B（sha256 `9eece70b…a98a9874`），独立 USB NCM 与 E15 主配置也重新编译通过，主机 ctest 17/17。**尚未烧录 COM5，未做 USB/iPhone/浏览器实机下载、掉线/取消/重试或内存余量验证；当前板卡仍是原 E15 storage 镜像，旧的 65,536 B 数据没有新目录记录，只有用新固件重新完成一次接收后才能通过该原型下载。** 实现只暴露最近一次完整校验的单个主文件，无文件系统/多文件/列表/范围续传，上传/下载并发未加锁；此阶段不改变 M5–M7 未通过的判定。详见 [变更记录](CHANGELOG.md)、[USB NCM 实验说明](experiments/usb_ncm/README.md) 与 [组件说明](firmware/components/airdrop_protocol/README.md)。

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
| [awdl_airdrop](experiments/awdl_airdrop/README.md) | M4-A 发现诊断实验：AirDrop mDNS、MIF 内嵌服务记录与 BLE 广播；已实测 iPhone 缓存并后续查询本机记录、向 8771 发起 SYN（本配置不含 TCP/TLS；较早 M4-B 轮次 UI 间歇出现 `s3bridge`，E8–E15 已多次出现并走通至单文件 raw 落盘，详见 Receiver 实验说明） |
| [awdl_airdrop_tls](experiments/awdl_airdrop_tls/README.md) | Receiver 实验：E8–E13 完成 Discover/Ask 200；E14 收到独立新连接真实 `/Upload` 并定位容量问题；E15 增量 tinfl→ODC CPIO→raw `storage` 单文件持久化，回读 SHA-256 一致（用户确认 iPhone 发送成功，未保留 Upload 成功串口行）。仍无文件系统/多文件/下载接口/USB 转发，Apple 身份未实现，M5–M7 未通过；当前板卡为 E15 storage 镜像 |
| [awdl_airdrop_sender](experiments/awdl_airdrop_sender/README.md) | Sender 方向实验：BLE 唤醒 → mDNS 发现阶梯 → AWDL IPv6 TCP/TLS 客户端 → `/Ask` 200 → 同连接 `/Upload` 200；两次实机向 iPhone 送达 69 B `hello.png`（Everyone 10 分钟、解锁亮屏接收态）；仅单文件/单次实验边界；成功日志保留，当前 COM5 为 E15 storage Receiver 镜像，Sender 镜像不在板卡 |
| [usb_ncm](experiments/usb_ncm/README.md) | 验证 Windows 经原生 USB 网卡访问状态页和下载附件；2026-12-22 新增未烧录的 USB NCM + AirDrop Receiver 组合下载原型（raw storage 持久目录、`/airdrop-download`） |

上述配置共用 `firmware/` 下的 ESP-IDF 工程。构建产物和本地配置各自保存在 `firmware/build/esp32s3/<实验名>/`。

## 项目文档

- [项目计划书](PROJECT_PLAN.md)
- [架构与模块边界](docs/architecture.md)
- [S3 实机验证矩阵](docs/awdl-validation.md)
- [硬件与串口确认](docs/hardware.md)
- [协议研究](docs/protocol-research.md)
- [双向 AirDrop 开源实现对照研究](docs/open-source-airdrop-research.md)
- [M4-B TLS 握手时序实验](docs/m4b-tls-timing-experiment.md)
- [实验日志](docs/experiment-log.md)
- [变更记录](CHANGELOG.md)
