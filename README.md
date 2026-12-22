# ESP32-S3 AirDrop Bridge

研究 ESP32-S3 能否独立接收 iPhone 原生 AirDrop，并通过 USB CDC-NCM 网卡将文件以 HTTP 流式传给 Windows 上的 Edge 或 Chrome。目标是离线运行，Windows 无需无线网卡，桥接设备以有界缓冲流式处理。E15/R6 实验为验证落盘与下载完整性，将单个 64 KiB 主文件持久化到独立 raw Flash 分区，这是原定“仅 RAM、不保存完整文件”目标的实验性例外，最终架构取舍待定。**2026-12-21 范围扩展为双向 AirDrop**：ESP32 作为 Receiver 接收 iPhone 文件（项目最终主目标）之外，ESP32 作为 Sender 向 iPhone 原生 AirDrop 发送文件也纳入实验范围。Sender 方向已两次端到端送达内置小文件；Receiver 方向 E15 已走通 `Discover → Ask → 独立新连接 Upload(chunked x-dvzip) → 低层tinfl增量解压 → 增量ODC CPIO解析 → 有界流式raw Flash存储` 并以独立读回 SHA-256 确认。**2026-12-22 R6 首次把整条链路接到 Windows 浏览器**：同一 ESP32-S3 运行 TinyUSB CDC-NCM + 匿名实验 Receiver，iPhone 经原生 AirDrop 成功发送 65,536 B `s3-bridge-demo.bin`，设备完成回读校验并发布持久目录；Windows Chrome 实际打开 `http://192.168.73.1/` 点击下载，保存文件 65,536 B、SHA-256 与源完全一致，重启后仍可再次下载并校验一致。当前仍是单个 64 KiB 实验文件的 lab 原型：无文件系统/多文件/续传，组合固件内存紧张时 encoded body 上限降为 24 KiB，三次连续/取消重试/最终验收尚未通过。

已有实机基线：ESP32-S3-DevKitC-1 烧录与串口、BLE 广播/读取/重连、SoftAP 与 Wi-Fi/BLE 共存、USB CDC-NCM 在 Windows 11 系统驱动下的枚举、DHCP、Chrome 保存 64 KiB 附件及物理拔插恢复均通过。AWDL 被动接收、动作帧发送调用和 M2.3 双向 IPv6 三轮（20/19/18 个匹配 Echo Reply）通过；M3 USB 单项及与 AWDL Echo 并行也通过：USB 空载三轮 16/15/19 个匹配回复，并行下载三轮 18/14/18 个匹配回复，每轮 4 次 65,536 字节附件下载的 SHA-256 均匹配，下载前/中/后均有对端回复，USB 状态接口保持 200。

**Sender 方向（ESP32-S3 → iPhone，实验通过）**：`awdl_airdrop_sender` 镜像 1,138,288 B（ESP-IDF v6.1.1）在目标 iPhone（iOS 26.x，解锁亮屏并停留在控制中心“隔空投送”所有人（10 分钟）接收面板）上两次端到端送达内置 69 B `hello.png`。最终轮 `logs/sender_live_8_final.log`：BLE Continuity 广播唤醒 iPhone 发布 `_airdrop._tcp.local` 接收端 → mDNS 发现/选择（端口 8770、`flags=111611`）→ 绑定本机 AWDL 地址并建立 IPv6 TCP（4.76 s）→ TLS 1.2 握手（6.86 s）→ 同连接 `POST /Ask` 200、`POST /Upload` 200（12.10 s，`Sender` 匿名实验 profile）；用户确认 iPhone 弹出 `s3bridge` 原生接收提示，接受后文件到达相册/文件。前一版 `logs/sender_live_7_bind.log` 同样通过。**边界**：仅 Everyone 匿名实验 profile、单个内置小文件、单次尝试、无大文件流式/重试/多接收端选择，TLS 客户端不校验证书、不发送 Apple 身份。**当前开发板为 R6 静默基线回退镜像（981,648 B，sha256 06bee675…b6381fd，固定实例 `f85b1b920e78`，FINAL_FLIGHT_IMMEDIATE未设）；原生 USB 口作为 TinyUSB CDC-NCM 网卡，不再提供 COM5，CH343 调试串口为 COM4；原 Sender 成功日志与镜像保留但不在板卡，需恢复时另行经确认烧录。**

**Receiver 方向（iPhone → ESP32，进行中；M4 未按最终标准完整通过，M5–M7 尚未完成全部验收）**：M4-A/H1 确认真实 iPhone 发现并解析本机；E1–E11 逐步定位并解决 AWDL 窗口与响应时序，E8 起多次完成自签 TLS 1.2、chunked `POST /Discover` 与 158 B 匿名 binary plist 200，E11 单条 286 B 响应获 iPhone TCP ACK 完整覆盖。**E13–E15 已实机走通完整匿名接收链路**：`MBEDTLS_SSL_IN_CONTENT_LEN` 提到 8192 B 后，完整读取真实 `POST /Ask`（wire4419→decoded4406，binary plist `valid=1`）并回 111 B 200；iPhone 随后在独立新 TCP/TLS 连接发起 `POST /Upload`（`application/x-dvzip`、chunked，真实 body 5907/5894 等，E14e 有效轮次到 5894 B）；E14e 捕获完整 5894 B 真实 DVZIP 样本，证明旧 64 KiB CPIO 固定缓冲容量不足而非外层格式错误；E15 以低层增量 `tinfl`（32 KiB 字典环）→增量 ODC CPIO parser→sink 完成流式解码，并以 raw `storage` 分区写入单个主文件、忽略 AppleDouble sidecar、写时 SHA-256 + 回读校验通过后才回 Upload 200。**原生 UI 在匿名实验轮次已多次列出并被选中，E15 与 R6 用户确认 iPhone 显示“发送成功”；R6 进一步通过 USB CDC-NCM 在 Windows Chrome 完成实际下载保存和重启复读，详见下段。发现/握手仍偶发失败，Apple 身份验证未实现；无文件系统/多文件/续传，完整三次连续/取消恢复与最终验收（M5–M7）尚未通过。** Apple 身份、Contacts Only 等均未实现。

**E15 最终实机更新**：E14e完整样本+低层逐块诊断证明旧64 KiB CPIO上限不足（真实解压66,560 B、运行时退到8 KiB；ROM tinfl前两块DONE、block2仅HAS_MORE_OUTPUT）。E15改为低层增量tinfl（32 KiB字典环）直接喂增量ODC CPIO解析器；run47设备流式哈希主文件`./s3-bridge-demo.bin` 65,536 B=`f0a3a429…d7033`、AppleDouble sidecar229 B=`d3629345…3ccc`，与离线Python完全一致。E15 storage镜像（902,480 B、sha256 `653A04C36E5B03EE58E2A8001D2538ADFE02D2C6FF8B96F90F52203E1A480A1E`）把物理16 MB Flash镜像头改正确并新增独立2 MB `storage`分区(0x200000–0x400000)，未重写factory/NVS区域。存储sink忽略sidecar，只将主文件分块直接写raw分区，写时SHA-256、回读Flash再校验，全部通过才发送Upload 200。run49串口窗口捕到Ask四级，但用户看到发送成功发生在采集窗口后，未捕获到设备成功日志；随后esptool独立读回Flash `0x200000`起65536 B，SHA-256 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033` 与主文件完全一致。**单文件raw Flash持久化、iPhone成功界面及独立读回hash已验证；文件系统/枚举/下载到Windows浏览器仍未实现。**

**R6 实机更新（2026-12-22，单文件 USB NCM 端到端首轮通过）**：`storage` 分区最后 4 KiB CRC 保护目录记录（名称/长度/SHA-256）已按设计工作：新上传先失效旧目录，只有分块写入、回读哈希通过后才发布目录并回读比较。首版组合镜像 995,792 B（sha256 `9eece70b…a98a9874`）实机启动并枚举 USB NCM，但空闲最大连续块仅 94,208 B、活跃连接期间低至 69,632–73,728 B，小于 E15 原 96 KiB 工作区，因此不能按旧内存方案完成上传。优化镜像 `sdkconfig.usb_airdrop_storage.defaults` 缩窄 TinyUSB NTB 缓冲并把编码体上限在内存不足时回退为 24 KiB（字典仍 32 KiB，共 57,344 B），**首轮实机成功时板卡为该镜像：984,864 B，sha256 `82b9edda9743bd05dcb8978890d40432e66a9e71a71a6cd82bc2d88c0fc5c8e8`，经 CH343 UART COM4 烧录校验；其后板卡已换烧录固定实例稳定性候选，见下段**。

- **内存实测**：优化镜像启动可动态分配区域合计 293,612 B；初始化后空闲堆 150,504 B、最低 148,808 B、最大连续块 106,496 B；上传时回退日志 `AIRDROP-UPLOAD-WORKSPACE mode=compact body_limit=24576 dict=32768 free=131636 largest=81920`，该轮运行期最低空闲堆降到 59,220 B，完成后回到约 149 KB，无 panic/看门狗/分配失败。24 KiB encoded body 上限小于 E15 的 64 KiB，是当前组合固件的内存限制。
- **实机成功证据**：`logs/m4b_run54_r6_memfix_upload.log`（240 s）记录多次发现/TLS 重试后，iPhone `ea:93:60:95:eb:b3` 在约 48.8 s 查询 mDNS、182.13 s 完成 `/Discover` 200、204.15 s 完成 `/Ask` 四级（wire4419→decoded4406、plist `valid=1`、111 B 200）；新连接 connection=11 TLS 1.2 后，211.20 s 进入 compact 工作区，214.41 s 收齐 Upload `wire=5906→body=5893`，随后 `STORAGE-FILE result=ok ... bytes=65536 sha256=f0a3…d7033 readback=ok`、`STORAGE-META result=ok ... offset=0x1ff000`、`AIRDROP-UPLOAD-STORAGE-OK files=2 bytes=65765`、`AIRDROP-TLS-RESULT connection=11 tls=1 status=0`。用户确认 iPhone 显示发送成功；此前 E15 缺失的 Upload 成功串口行这次完整保留。
- **USB/Chrome/重启验证**：Windows 识别 `Espressif Systems USB net`（以太网 4，`192.168.73.2/24`，网关 `192.168.73.1`）。`GET /api/airdrop` 返回 `available=true,name=s3-bridge-demo.bin,size=65536` 及源哈希；`GET /airdrop-download` HTTP 200、chunked，curl 保存 65,536 B、SHA-256 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033`，设备日志 `STORAGE-DOWNLOAD result=ok`（`m4b_run55_r6_download.log`）。RTS/POWERON 复位后目录仍有效、再次下载哈希一致（`m4b_run56_r6_reboot_persist.log`），证明元数据/数据跨重启保留。真实 **Chrome 159.0.8154.113**（无头，通过 DevTools 操作）打开状态页后面板 `hidden=false`，读取到文件名/65536 B/SHA-256，实际点击 `/airdrop-download` 下载保存 65,536 B 哈希一致，设备记录 `STORAGE-DOWNLOAD result=ok`（`m4b_run57_r6_chrome_download.log`）。
- **边界**：发现/TLS 多次失败后才成功，界面出现时间不稳定且可能晚于初看；仍为匿名自签实验 profile、无 Apple 身份/Contacts Only，只有单个主文件与最近一次目录，无文件系统/多文件/Range 续传，上传与下载未加并发锁。**M6/M7 仍未完整通过**：仅一轮完整成功，缺三次连续端到端与正式取消/重试验收；一次 curl 限速 1 s 后客户端仅收 8,192 B 并报不完整，但设备已将 64 KiB 交给传输缓冲并记录两次 `STORAGE-DOWNLOAD result=ok`，不能把该试验当作服务端成功识别取消的证据。E15 整文件暂存偏离原定“不保存完整文件/仅 RAM”约束仍待取舍。详见 [变更记录](CHANGELOG.md)、[USB NCM 实验说明](experiments/usb_ncm/README.md) 与 [实验日志](docs/experiment-log.md)。

**R6 稳定性第一轮实机对照（2026-12-22）**：改动为纯ACK快路径74 B修复、握手/请求超时45→8 s/20→8 s、1000 Hz握手轮询1 tick、R6默认关闭全量TLS trace；主机 `ctest` 18/18。先以随机实例候选（`usb_ncm_r6_round1`，981,040 B，sha256 `1feb86c6…504c809e`）实机测试：随机第1轮于71.46 s完成一次Discover200但无Ask/Upload、用户未看到；第2轮因设备换成新实例`12e0a7622c17`而iPhone仍持旧实例`e74d6e68aca2`缓存、全程未查新实例，失败。经用户确认固定实例后关闭 `RANDOM_SERVICE_ID`，重编 **981,024 B**，sha256 `2eee96df751f6a2ba56efda4a4633a6fc00b8e5cea4c66efb3495fe62628ac96`（构建目录 `firmware/build/esp32s3/usb_ncm_r6_round1_fixed`），固定实例 `f85b1b920e78`，经COM4烧录校验；**该镜像为后续固定实例三轮对照时的板卡镜像，其后已换烧录诊断候选**。

- **固定实例三轮120 s冷启动**：第1轮用户120 s内未看到，串口只有mDNS PTR应答、两次TLS建立后HTTP `-80 received=0`，无Discover200；第2轮用户约60–120 s看到并尝试发送但失败/等待，串口两次Discover200（62.15 s、71.65 s）但无`/Ask`，多次TLS `-80`/`-26624`；第3轮用户约30–60 s看到并**发送成功**：30.073 s Discover200、48.913 s Ask四级通过、57.272 s compact工作区（free132576/largest77824）、58.338 s Upload `wire=5880→body5867`、58.895 s `STORAGE-FILE readback=ok`/`STORAGE-META ok`/`AIRDROP-UPLOAD-STORAGE-OK`。该轮启动heap158,284/min156,344/largest114,688，运行期min_heap66,244，无panic/分配失败/trace输出；API与curl下载65,536 B哈希一致，设备记录STORAGE-DOWNLOAD ok。**结果：界面看到2/3、Discover2002/3、完整发送1/3；可靠性未解决。** 成功轮时延低于旧优化镜像run54的单次成功，但样本小且有缓存/重试差异，不能归因单变量；证书仍RSA-2048，端口隔离/ECDSA/BLE与更大样本未做，M6/M7仍未通过。详见 [变更记录](CHANGELOG.md)、[实验日志](docs/experiment-log.md) 与 [USB NCM说明](experiments/usb_ncm/README.md)。

**握手失败摘要诊断实机首轮（2026-12-22，当时板卡镜像；后被静默候选覆盖）**：逐连接复核显示固定实例r1/r2/r3均经历服务器flight跨窗或队头阻塞。默认关闭的 `CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY` 以每连接88 B `.bss` 计数与最近4个BIO记录类型/长度，只在失败时输出一行`AIRDROP-TLS-FAIL-SUMMARY`。诊断候选 **982,592 B**，sha256 `3b320bed7cd93676b8763e2636a4a035ece95f3f79dc72ec6e3007c5e1dc03e6`，`firmware/build/esp32s3/usb_ncm_r6_diag`，固定实例`f85b1b920e78`、TLS_TRACE关闭、failure summary开启、APP `3689a28`，经用户确认由COM4烧录校验。首轮120 s冷启动全失败但取得18条摘要：7条TLS_UP后HTTP等待失败，服务器`tx=6/1433`已生成ServerHello/Certificate/SKE/SHD/CCS6/Finished45，但实际eth80/119 B最终flight到 `TLS_UP` 后约911–1008 ms才在下一AWDL周期发出，并与iPhone RST同轮；握手后未再收HTTP字节。另7条仅发前4帧1382 B、2条仅前2帧1035 B、2条BIO无收发（含8 s `-26624`），同时证明队头阻塞仍在。**结论：瓶颈直接落在最终服务器flight跨窗与iPhone约1 s超时竞争，不再是Finished未生成或纯ACK过滤；早期首flight丢包/占位也存在。** 评估更新见 [R6握手失败诊断与并发评估](docs/r6-handshake-concurrency-evaluation.md)，M6/M7仍未通过。

**逐帧UART日志静默候选三轮实机（2026-12-22，测试时板卡镜像；现回退为同行为重建镜像）**：新增默认关闭的`CONFIG_BRIDGE_AIRDROP_QUIET_FRAME_LOGS`，只抑制`AWDL-NETIF-TX`、`AWDL-NETIF-TX-FAST`、`AWDL-TCP-RX`逐帧同步日志；保留失败摘要、TLS/HTTP结果、窗口Echo/Advertisement、mDNS和错误日志。测试候选 **981,600 B**，sha256 `59d5285f8fd75a354953547d4318a7697e5001a61453dfaabd35340061f24cf2`，`firmware/build/esp32s3/usb_ncm_r6_quiet`，固定实例、FAILURE_SUMMARY开启、TLS_TRACE关闭、QUIET_FRAME_LOGS开启、APP `5fbf1e7`；主机`ctest`18/18、主E15/独立USB NCM重建通过，经用户确认由COM4烧录校验。三轮120 s冷启动用户均未看到`s3bridge`，无Ask/Upload；逐帧TX/RX日志均降为0条、无panic/分配失败。结果：r1 3次Discover200（86.82/101.51/111.99 s，16条TLS结果，13条失败摘要）、r2 4次Discover200（77.38/103.61/114.11/119.32 s，19条结果，15条摘要）、r3 **0次Discover200**（24条结果全失败，24条摘要）；共7次Discover200全在前两轮。出现更靠后的部分HTTP数据形态（收到99 B `POST /Discover` 头后`-80`，或收到部分application_data后`-26624`/`-80`），但仍多为`tx=6/1433`服务器已生成CCS6/Finished45后客户端未完成请求。**结论：静默只在前两轮对应Discover200出现，三轮UI/Ask/Upload均0，第3轮全失败；不能当作稳定修复，也不能据此确认因果。** 该构建目录后被新源码自动重编译覆盖，故回退使用独立`usb_ncm_r6_quiet_restore` 981,648 B（sha256 `06bee675…b6381fd`，行为等同静默基线，48 B差为新增分类器代码/构建元数据）；当前板卡为该回退镜像。

**最终服务器CCS/Finished即时提交实机阴性（2026-12-22，已回退）**：`CONFIG_BRIDGE_AIRDROP_NETIF_TX_FINAL_FLIGHT_IMMEDIATE`已实现并测试（ctest18/18、三配置构建），但实机结果否定该方案。经用户确认烧录`usb_ncm_r6_finalimm`（烧录时重编译APP`36f8967`，982,080 B，实际产物sha256 `5907da7f74fb2c34167f9e5300c3a1131b5e1249a485b6edb16f8372658fe829`；提交前编译hash `abcdd47f…a3baa3`）。首轮120 s冷启动：625行，逐帧TX/RX静默保持0，`AWDL-NETIF-FINAL-TX` **13条全部 `eth=119 raw=145 outside_window=1`**，驱动提交均成功；TLS结果16条（tls1 -80×12、tls0 -80×3、tls0 -26624×1），13次TLS_UP后HTTP等待约0.9–3.05 s仍`-80 received=0`，**0 Discover200/Ask/Upload，用户未见UI**。例conn1 25378.5 s FINAL-TX outside_window=1，27410.4 s -80，握手后无HTTP字节。**窗口外立即提交的最终Finished未被iPhone接受/ACK；历史E6非统一序号阴性在统一序号+严格post-flight限定下仍成立，不再重复。** 已把该选项移出基础defaults至显式`experiments/usb_ncm/sdkconfig.usb_r6_finalimm.defaults`；重新构建并烧录静默回退镜像981,648 B（`firmware/build/esp32s3/usb_ncm_r6_quiet_restore`，sha256`06bee675…b6381fd`，APP`36f8967-dirty`，sdkconfig确认FINAL_FLIGHT_IMMEDIATE未设、QUIET/FAILURE_SUMMARY开启），启动采集正常。**当前板卡为该静默回退镜像；M6/M7仍未通过。**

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
| [awdl_airdrop_tls](experiments/awdl_airdrop_tls/README.md) | Receiver E8–E15 实验记录：Discover/Ask 200、独立新连接真实 Upload、增量 tinfl→ODC CPIO→raw storage 单文件持久化与回读；2026-12-22 后续 R6 已在同一板卡完成 USB NCM+Chrome 单文件下载与重启复读（见 usb_ncm 说明），当前板卡为 R6 组合镜像 |
| [awdl_airdrop_sender](experiments/awdl_airdrop_sender/README.md) | Sender 方向实验：BLE 唤醒 → mDNS 发现阶梯 → AWDL IPv6 TCP/TLS 客户端 → `/Ask` 200 → 同连接 `/Upload` 200；两次实机向 iPhone 送达 69 B `hello.png`（Everyone 10 分钟、解锁亮屏接收态）；仅单文件/单次实验边界；成功日志与镜像保留，当前板卡为 R6 USB NCM+Receiver 组合镜像，Sender 不在板卡 |
| [usb_ncm](experiments/usb_ncm/README.md) | 验证 Windows 经原生 USB 网卡访问状态页和下载附件；2026-12-22 R6 组合固件已实机跑通 iPhone 原生 AirDrop 发送→ESP32 raw storage/持久目录→Chrome USB HTTP 下载哈希一致及重启复读（单文件首轮） |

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
