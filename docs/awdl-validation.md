# S3 实机验证矩阵

> **2026-12-25 最新实机状态（优先于下方历史记录）**：产品主线已转为**不落盘端到端流式转发**。最终候选 `idf-build-stream/s3_bridge_usb_ncm.bin` **1,003,360 B / sha256 `EC33B6A269C76CD5F51594CFB110E33847D1F3B0B8E4732BB25EB42FEBFED8BE`** 已烧录 COM4，`FORWARD=y`、raw `storage` 关闭，ELF 中无 storage sink 符号。真实 iPhone 原生隔空投送 `IMG_2604.JPG`（1,016,681 B）经 `GET /airdrop-live` 实时保存到 Windows Chrome，最终轮 `logs/r6_stream_live_round6_final.log` 与前一诊断镜像 `logs/r6_stream_live_round5.log` 连续两轮成功：iPhone 显示发送成功，Windows 文件 1,016,681 B、SHA-256 `49A1D3AD3B326F1C9F1854D8DA3EB28F7ACE45AC38A18EDD9CCA38C548829155` 与源完全相同；两轮全程无 `STORAGE-`/panic/WDT/ALLOC/overflow/STALL，`GET /airdrop-download` 为 404，`GET /api/airdrop-live` 为 `complete,received=delivered=1016681,buffered=0`。主机 CTest **23/23**。实机中定位并修复 httpd 栈溢出（静态1 KiB缓冲+8 KiB栈）以及完整归档已解码但 iPhone 未送达 HTTP 末尾零块时的语义完成/立即回200。取消/断线专项随后也已通过：iPhone 手动取消（`logs/r6_stream_cancel1.log`）与 Chrome 中途退出（`logs/r6_stream_browser_cancel.log`）均清理为 `aborted/buffered=0`、无成功残片，并在未重启板卡的同一上电周期直接重试成功；Downloads 四份保存照片（`IMG_2604.JPG` 至 `(3).JPG`）全部 1,016,681 B、SHA-256 `49A1D3AD…829155`。更大文件/更长时间 soak 与更细时延统计尚未做。下方提及的旧板卡镜像、E15/R6 落盘实验结果均保留为历史，不再代表当前板上状态。

分别验证 S3 与 iPhone 的双向 AWDL 链路、AirDrop 收发实验，以及 Windows 经 USB 网卡下载和两条链路并行。截至 **2026-12-22** 的最新实测状态：

- **M0、M1、M2、M3 通过**。M2.3 双向 IPv6 三轮收到 20/19/18 个匹配 Echo Reply；M3 USB 单项经 Chrome 保存 64 KiB 附件、哈希匹配与物理拔插恢复，USB 空载（16/15/19 个匹配回复）与并行下载（18/14/18 个匹配回复，每轮 4 次下载哈希完整、下载前/中/后均有回复）三轮通过。
- **Receiver 方向（iPhone → ESP32 → Windows）：匿名单文件端到端首轮已实机走通，最终验收仍未通过。** M0–M3 与 Sender 实验见下；Receiver 的 M4-A/H1 服务发现达成；E8–E13 已多次实机完成自签 TLS 1.2、chunked `/Discover` 200，`MBEDTLS_SSL_IN_CONTENT_LEN=8192` 生效后完整接收真实 `/Ask`（wire4419→decoded4406，plist `valid=1`）并提交 111 B 200。E14 在独立新 TCP/TLS 连接收到真实 `/Upload`（`application/x-dvzip`、chunked）；E14e 捕获完整 5894 B DVZIP 样本并证明旧 64 KiB 固定缓冲容量不足；**E15 以低层增量 tinfl（32 KiB 字典环）→增量 ODC CPIO parser→storage sink 流式写入 raw `storage` 分区，只保留一个安全 basename 主文件、忽略 AppleDouble sidecar，写时 SHA-256 + 回读 Flash 校验通过后才回 Upload 200**。用户确认 iPhone 显示“发送成功”；esptool 独立读回 `0x200000` 起 65,536 B，SHA-256 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033` 与源主文件 `./s3-bridge-demo.bin` 一致。**2026-12-22 R6 进一步在同一块开发板上完成单文件端到端实机首轮**：USB NCM + AirDrop Receiver 组合固件经 iPhone 原生发送 65,536 B，设备在紧凑工作区内完成 Upload 解码/raw存储/回读与目录发布并回200，Windows Chrome159经 USB HTTP 实际点击下载保存，SHA-256 与源一致，重启后仍可复读下载。当前组合固件活动期内存紧张，紧凑模式 encoded body 上限24 KiB；仍无文件系统、名称目录、多文件列表、范围续传或下载锁，发现/握手多次重试后才成功且界面出现时间不稳定；**M4 未按原最终标准完整通过、M5–M7 尚未完成三次连续/可靠取消重试等全部验收；Apple 身份验证与 Contacts Only 不属于本项目目标；E15/R6 全文暂存仅为实验/诊断，2026-12-25 已确定产品主线不落盘，真正端到端流式转发尚待实现。**
- **Sender 方向（ESP32 → iPhone）单文件实验实机通过**：在 Everyone（10 分钟）匿名实验 profile、iPhone 解锁亮屏且控制中心隔空投送接收面板开启时，BLE 唤醒 → mDNS 发现 → AWDL IPv6 TCP → TLS 1.2 → 同连接 `/Ask` 200 → `/Upload` 200，两次经用户确认在 iPhone 原生提示接受后收到内置 69 B `hello.png`。仅实验性单文件边界，不替代 Receiver 主目标，也不证明 Apple 身份验证或 Contacts Only。
- 当前开发板为 **R6 静默基线回退镜像** `firmware/build/esp32s3/usb_ncm_r6_quiet_restore/s3_bridge_usb_ncm.bin`（981,648 B，sha256 `06bee675919a3ec303e8e2622f12eeafbd417b5404a3d00ebd122ef32b6381fd`，启动APP `36f8967-dirty`：固定实例`f85b1b920e78`、随机实例关闭、TLS_TRACE关闭、FAILURE_SUMMARY/QUIET_FRAME_LOGS开启、FINAL_FLIGHT_IMMEDIATE未设置、握手/请求超时8 s/8 s、纯ACK快路74 B），在最终flight即时空口提交阴性后重新构建、经COM4烧录校验并8 s启动确认正常。此前即时提交982,080 B、测试静默981,600 B、诊断982,592 B、固定实例981,024 B与首次成功优化984,864 B等均不在板卡。原生USB为TinyUSB NCM（Windows `Espressif Systems USB net`，`192.168.73.2/24`），COM5不再存在，调试UART COM4。Sender与旧实验产物/日志保留但不在板卡。
- **R6 实机证据（2026-12-22，run51–run58与稳定性/诊断/静默对照）**：详见 [实验日志](experiment-log.md)。首版995,792 B启动heap139,480/largest94,208 B，活跃期largest低至69,632–73,728 B；内存优化版缩窄TinyUSB NTB并将工作区在largest<98,304 B时回退为24,576 B body+32,768 B字典=57,344 B，启动heap150,504/min148,808/largest106,496 B。run54完整记录Discover、Ask四级、Upload wire5906→5893、STORAGE-FILE回读ok、STORAGE-META ok、OK、tls=1 status=0；上传期heap最低59,220 B，无panic/ALLOC-FAIL；用户确认发送成功。run55/57设备STORAGE-DOWNLOAD ok，curl与真实Chrome159下载65,536 B哈希一致；run56重启后仍可下载一致。run58限速curl只收8,192 B并重试成功，但设备已把64 KiB写进传输缓冲并两次记录ok，不能作服务端取消识别证据。**稳定性第一轮**：随机实例候选第1轮71.46 s完成Discover但无后续发送，第2轮iPhone只查上一轮旧实例导致失败；固定实例三轮120 s冷启动，r1无Discover/无UI，r2在62.15/71.65 s两次Discover200但无Ask、UI可见而发送失败，r3于30.073 s Discover200、48.913 s Ask四级、58.895 s Upload+STORAGE-META/OK成功。**固定实例UI可见2/3、Discover2002/3、完整发送1/3，总体仍不可靠。** **失败摘要首轮**：18次TLS全失败，7次TLS_UP后HTTP失败均`tx=6/1433`且已生成CCS6/Finished45，但实际eth80/119 B在TLS_UP后约911–1008 ms的下一个AWDL周期才发出，与RST同轮、握手后无HTTP；7次只发首4帧1382 B无客户端CKE、2次仅发首2帧1035 B、2次零收发（含8 s `-26624`）。**静默三轮**：逐帧TX/TX-FAST/TCP-RX日志均0，r1/r2/r3分别3/4/0次Discover200、16/19/24条TLS结果、13/15/24条失败摘要；用户三轮均未看到s3bridge，Ask/Upload均0，r3 24条结果全失败；前两轮出现收到99 B Discover头或部分application_data后-80/-26624的新形态，但TLS_UP失败仍为`tx=6/1433`含CCS/Finished。**日志静默未构成稳定修复；直接证据仍指向最终服务器flight跨窗与iPhone约1 s超时竞争，另有首flight失败与单连接占位；ECDSA/端口隔离未证实为首要。** **最终flight即时空口提交首轮**：统一序号、严格post-flight限定下13条`AWDL-NETIF-FINAL-TX`全部`outside_window=1`、驱动提交成功，但iPhone不ACK/不发HTTP，16条TLS结果全失败、0 Discover200/Ask/UI，方案已否定并回退。并发握手尚未实现；R6仍仅匿名单文件非连续成功，M6/M7最终验收未通过。

## 测试准备

- 使用自有开发板、iPhone、Windows 电脑和 USB 数据线。记录 S3 板型、芯片版本、Flash 和 PSRAM 容量、串口、固件提交、ESP-IDF 版本、iPhone 型号及 iOS 构建号、Windows 和浏览器版本。目前 iPhone 具体型号和 iOS 构建号仍未采集（已知目标机为 iOS 26.x 系列）。
- 第一轮从 2.4 GHz 信道 6 开始。对比各工况时保持距离、设备位置、iPhone Wi-Fi/BLE 开关、AirDrop 界面与发现模式一致。出现 AirDrop Code 提示时记下是否出现和出现阶段。
- 每个 AWDL 工况独立做三轮，每轮至少 60 秒。记录各轮实际起止时间、主信道、有效样本和失败现象。用独立抓包设备时同时记录其位置和监听信道；当前项目没有独立空口抓包设备，驱动 `ESP_OK` 不等于对端接收。
- 每轮统计启动和传输期间的当前可用堆、最低可用堆、最大内部连续块。对应时间轴记录相关链路的接入、掉线、重连、下载失败和设备重启。

## M0 / M1 · 上板基线

| 步骤 | 操作 | 通过条件 |
| --- | --- | --- |
| M0 | 用实际串口烧录官方 ESP32-S3 Hello World，打开串口监视器 | 启动日志能确认芯片和 Flash 容量，正常打印 Hello World |
| M1.1 | 运行 [BLE 单项](../experiments/ble_scan/README.md)，用 BLE 调试工具扫描、读取特征并重连 | 完成一次可复现的发现、读取和重连，记录堆内存 |
| M1.2 | 运行 [Wi-Fi AP 单项](../experiments/wifi_ap/README.md)，用无线客户端连接热点并保存模拟附件 | 浏览器加载状态页并保存 64 KiB 测试附件。Windows 经 USB 的下载校验见 M3 |
| M1.3 | 运行 [BLE 与 Wi-Fi 共存](../experiments/ble_wifi_coexist/README.md)，在连接热点时重复 BLE 读取和下载 | 两项均能完成，记录失败次数、掉线和内存低点作为后续对比基线 |

ESP32-S3-DevKitC-1（芯片 v0.2，16 MB Flash、8 MB 内置 PSRAM）已通过烧录与串口验收；M1 的 BLE 广播/GATT 读取/断开重连、SoftAP 页面与模拟附件下载、BLE/Wi-Fi 共存均已实机完成。

## M2 · SoftAP 关闭时的 AWDL 双向链路

| 步骤 | 操作 | 通过条件 |
| --- | --- | --- |
| M2.1 被动接收 | 用 [固定信道帧计数](../experiments/wifi_raw_frame/README.md) 建立基线，再用同一配置观察 iPhone 打开原生 AirDrop 列表后的变化 | S3 已在信道 6 复现三轮 PSF/MIF 接收及同步参数解析。当前日志按采集窗口汇总，保留信道、时间戳和信号强度 |
| M2.2 链路同步与发送 | 运行 [AWDL 发送探测](../experiments/awdl_tx/README.md)，保持 SoftAP 关闭，对自有 iPhone 发送受控动作帧 | 分别记录驱动返回、发送完成和空口证据，获得可用于下一步的对端与链路状态 |
| M2.3 双向 IPv6 | 在同一 AWDL 链路上发起可关联的 IPv6 请求，核对 iPhone 源地址和响应标识 | 三轮各有至少一次可关联的真实对端响应 |

M2.2 的发送路径由 `awdl_tx` 提供：station 模式、固定信道、周期发送受控动作帧并保留被动接收计数。2026-12-17 三轮约 62 秒的 `built/sent` 为 605/605、606/606、605/605，`failed=0`、堆稳定；接收侧同时捕获外部 AWDL PSF/MIF 与信道序列，但这些不是本机帧的空口证据。随后 M2.3 的真实 Echo Reply 证明同一块 S3 的 AWDL 出站链路与对端响应可达；`awdl_tx` 广播 PSF 本身仍只记录驱动接受。

M2.3 的同步发送与数据面由 `awdl_echo` 提供：解析对端 MIF 的同步、选举 v2、版本与 16 时隙信道计划，在其信道窗口发送回显同一计划的 MIF、NS 和 ICMPv6 Echo Request，并按 BSSID/LLC/AWDL/ICMPv6 类型和 identifier 匹配回包。2026-12-17 打开目标 iPhone AirDrop 后选中 `ea:93:60:95:eb:b3`（−24 至 −27 dBm），三轮各 65 秒收到 20、19、18 个匹配 Echo Reply，源地址均为 `fe80::e893:60ff:fe95:ebb3`，同时收到 20、18、16 个 Neighbor Advertisement，驱动计数无失败/复位，**M2.3 通过**。

## M3 · USB 网卡单项与 AWDL 并行

[USB 单项](../experiments/usb_ncm/README.md)保持 SoftAP 关闭，Windows 11 从 S3 原生 USB 口识别 `UsbNcm Host Device`（`USB\VID_303A&PID_4000`，Microsoft `usbncm.inf`），获得 `192.168.73.2/24`，设备侧 `192.168.73.1`。状态页与 `/api/status` 返回 200，`/demo-download` 连续 5 次均为 65,536 字节且 SHA-256 为 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033`，单次 0.17–0.25 秒。2026-12-18 无头 Chrome 159.0.8154.59 真实点击下载并保存，65,536 字节、耗时 570 ms、哈希匹配；物理拔插原生 USB 后重新枚举并恢复 DHCP、状态页与同哈希下载（约 0.289 秒）。**M3 USB 单项通过。**

USB 单项和 M2.3 均通过后，在同一 AWDL 探测程序、iPhone、信道 6 和 65 秒轮次下改变 USB 网卡与下载负载：

| 工况 | 操作 | 通过证据 |
| --- | --- | --- |
| A · 独立基线 | 停用 USB 网卡，重复 M2.3 | 三轮均有匹配的 iPhone 响应 |
| B · USB 空载 | Windows 通过 USB 网卡获取地址，打开状态页后保持空闲，重复 IPv6 探测 | 三轮均有匹配响应，USB 接口保持连通 |
| C · USB 下载 | Windows 反复保存 64 KiB 附件，在每轮至少一次下载进行时发起 IPv6 探测 | 三轮均能在下载前、下载期间和下载后关联对端响应。每轮至少一个完整附件长度及 SHA-256 匹配，期间无掉线或重启 |

2026-12-18 并行实测（组合固件在 USB NCM 之外同时运行 `awdl_echo`）：

| 工况 | 轮次结果 | USB / 下载证据 | 最低可用堆（B） | 最大内部连续块（B） | 判定 |
| --- | --- | --- | ---: | ---: | --- |
| A 独立基线 | 2026-12-17 单用途 `awdl_echo`（无 USB NCM 代码）三轮回复 20 / 19 / 18 | 原生 USB 未提供 NCM；日志无 `usb_ncm` 行 | 278,220–280,224 | 245,760 | 通过 |
| B USB 空载 | 回复 16 / 15 / 19；每轮 20 组发送三帧均被驱动接受 | 每轮启动后状态页/status 200，空闲 65 秒后 `/api/status` 仍 200 | 244,188–244,756 | 204,800 | 通过 |
| C USB 下载 | 回复 18 / 14 / 18；每轮 4 次节流约 1.5 秒的下载均 200、65,536 字节、SHA-256 匹配；回复分布下载前/中/后 C1 1/7/10、C2 2/6/6、C3 2/8/8；下载期间 Echo TX 7/10/10 | 轮末 `/api/status` 均 200，无掉线或异常复位 | 243,208–244,320 | 204,800 | 通过 |

C1 第 12 组在并行下载负载下发送时点迟到 1,165 µs，仍被驱动接受并收到对应 Echo Reply。组合固件相对单用途 M2.3 固件的最大内部连续块由 245,760 B 降至 204,800 B，最低可用堆约 243–245 KB，运行稳定。**M3 里程碑通过**；该结果为 USB 上的模拟附件下载，不是 AirDrop 文件转发。

## M4 · Receiver 方向：匿名单文件链路已由 E15 实机走通（原最终标准未完整通过）

目标：用户自己的 iPhone 在作为发送方时，于原生 AirDrop 分享界面发现并选择 `s3bridge`，向 ESP32-S3 发送文件，最终经 USB 转发到 Windows 浏览器。**M4 现状（2026-12-22）**：M4-A 已达成；M4-B/H2 在匿名自签实验 profile 下已实机走通 E8–E15 的 Discover→Ask→独立新连接 Upload→单文件 raw Flash 持久化与回读校验，但 Apple 身份验证未实现、发现/握手偶发失败，按原最终标准未完整通过；M4-C/H3 在 E8–E15 多次观察到原生面板出现/选中，E15 用户确认 iPhone 显示“发送成功”，但展示仍非稳定可复现，且仅为匿名实验 profile。

- 2026-12-18 `awdl_airdrop`：在 `awdl_echo` 上加入匿名 `_airdrop._tcp.local` mDNS 公告（PTR/SRV/TXT flags=136/AAAA）、查询解析与低延迟应答、MIF 内嵌 PTR/SRV/TXT 以及可选 NimBLE Continuity `0x05` BLE 广播。修复 `awdl_echo` 栈溢出（5,120→10,240 B）和 mDNS 应答任务忙等看门狗（`pdMS_TO_TICKS(1)==0`→`vTaskDelay(1)`）。早期 90 秒轮次 80/80 公告与 Echo 组驱动 OK、iPhone 11 次查询得到 9 次即时应答、57 个 Echo Reply，但用户当时未看到 `s3bridge`；后来完整 `awdl_airdrop_ble`（500 组、115 秒）日志确认 iOS 继续解析与连接。

### M4-A/H1 · 服务发现接受性（达成）

2026-12-18 分层诊断在 `awdl_airdrop_ble`（镜像 1,037,232 B）上实测：

- 目标 iPhone `ea:93:60:95:eb:b3` 从 +39.521 s 起在 `_airdrop._tcp.local` PTR 查询的 Known-Answer 中回传本机 `f85b1b920e78._airdrop._tcp.local` PTR（TTL 120，多轮重复）；+41.611 s、+42.651 s 直接查询本机实例 TXT；另一轮 +87.521 s 查询本机实例 SRV 与 `s3bridge.local` AAAA。mDNS 响应均 `ESP_OK`、查询队列 0 丢弃、无解析错误或复位。
- iPhone 在 +39.461 s 起向本机链路本地地址的 TCP 端口 8771 发起 46 个 SYN（13 个源端口含重试）。当时固件无 AWDL TCP 监听，因此没有 SYN-ACK；该证据已越过“驱动发送成功”，证明 iOS 收到、解析、缓存了本机 DNS-SD 记录并尝试连接。
- 同期真实 iPhone 自身公告为实例 `<随机>._airdrop._tcp.local`、TXT `flags=111611`、TTL 4500、端口 8770、目标 UUID `.local` 并附加 NSEC(type 47)；本机当时使用 `flags=136`/8771/TTL120。差异不阻碍查询与 SYN，但不能据此断言对所有 iOS 版本或 UI 展示等价。另观测到 iPhone 查询 `s3bridge.local` A(type 1)，本机未伪造 IPv4 A 记录，iPhone 仍连接其 IPv6 链路本地地址。

**判定：M4-A/H1 达成**——iPhone 已收到、解析、缓存本机 DNS-SD 并进入 TCP 连接阶段。BLE 侧可见性/接收者角色未独立验证，不影响该结论。

### M4-B/H2 · 接收端协议能力（E15 匿名单文件链路已实证；Apple 身份未实现）

新增 `awdl_netif`（独立 Ethernet 形态 ESP-NETIF，把 lwIP IPv6/TCP 帧接入同步 AWDL 收发、学习入站源 IPv6/MAC 邻居）与 `airdrop_protocol` 实验组件，端口 8771、mbedTLS 4.1.1 TLS 1.2 服务端、公开自签 RSA-2048 实验证书（CN=`s3bridge-lab-invalid`，非 Apple 身份）。较早有效证据：

- `m4b_run1_tls.log`：较早接收端两次完整 `AIRDROP-TLS-CONNECTED`（`TLSv1.2 / TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384`、`peer_cert_bytes=0`、`lab_self_signed=1`），但服务器最后一段 TLS 记录过慢，未收到 HTTP 即被 RST。
- `m4b_run4_scheduled.log`（同步窗口批量发送 + `TCP_NODELAY` + 随机实例 `f04bf69356c7`）：+47.654 s 完成 TLS 1.2；+48.624 s 解出 `POST /Discover HTTP/1.1`、`User-Agent: AirDrop/1.0`、`Connection: close`、`Transfer-Encoding: chunked`。6/6 mDNS 应答、71 个 Echo Reply、24/24 出站帧 `ESP_OK`、最低可用堆 153,984 B、最大内部连续块 131,072 B，无复位/看门狗。产生该证据的固件未读取 chunked 请求体即提前发送 158 B binary plist 200 并关闭，随后本机 RST；iPhone 是否接受响应未知。
- 之后实现 8 KiB 有界 chunked 解码（`airdrop_http`）并编译入固件，但后续轮次未再次稳定完成 TLS，因此**完整 `/Discover` 200 响应闭环仅有构建/代码证据，未被实机确认**。该公开自签实验证书被用于 TLS 握手不等于 Apple 身份验证通过。

**时序单变量实验（E1–E6，2026-12-21）**：证据与完整时序见 [m4b-tls-timing-experiment.md](m4b-tls-timing-experiment.md)。

| 实验 | 变量/配置 | 有效实机结果（连接数与关键计数） | 结论 |
| --- | --- | --- | --- |
| E1 run17 | BATCH + TLS trace | 18 次连接结果；目标可达、0 TLS；trace 环并发溢出 | ServerHello `TX_PRE` 在窗口内（偏移 1.4–12.6 ms），未丢窗；同窗逐帧 INFO 日志放大间隔 |
| E2 run18/19 | 相对 E1 仅握手期静默日志 | 11 次连接中 1 次 TLS 完成并解出 `/Discover`（run18 conn3，`status=0`）；其余失败 | 日志是放大因素但非唯一原因；初始四帧是否同窗打包是更强相关因素 |
| E5 run20–22 | 相对 E2 仅增同步窗口内分窗发送（每窗最多 2 帧初始握手），迭代重传识别与 500 ms 跨周期保持 | 最终版 run22 14 次连接：4 次 TLS 握手完成（conn1/2/3/7）、2 次解出 `/Discover`（conn1/7）、1 次完整 `status=0`（conn1）；其余 10 次 TLS 未完成 | 分窗提高握手率但不稳定；暴露第二瓶颈：CKE 后服务端 CCS/Finished 约需 140–146 ms，下一同步窗口在约 0.86–1.04 s 后，常越过 iPhone 约 1 s 等待 |
| E6 run23 | E5 最终版 + 验证分窗初始 flight 后的 post-flight 帧在下一同步窗口外立即发送 | 8 次连接：1 次 `TLS_UP`（conn6）、0 HTTP；conn6 立即提交 CCS/Finished 后客户端无有效 ACK，约 1.9 s 后 RST | E6 该实现未被确认；但 fast path 用独立序号 `0x6000/0x7000`，BATCH/E5 共用 echo 序号，存在混杂；保守保留窗口内发送并先做统一序号对照 |
| GATED / E3 / E4 | GATED 模式；2 ms 零 tick 延迟；GATED 忙等/抢占 | 当时默认 BATCH 与 IMMEDIATE 有效复验均 0 TLS；GATED 仅有历史 run7 阴性记录；E3/E4 未做 | 尚无证据支持 GATED 或延迟修复（E8 之后的成功路径见下） |

**Receiver 续篇 E7–E15（2026-12-21 晚至 2026-12-22，详见 [时序实验](m4b-tls-timing-experiment.md) 与 [实验日志](experiment-log.md)）**：

| 编号 | 变量 | 实测结果 | 判定 |
| --- | --- | --- | --- |
| E7 | E6 + 统一序号/串行提交 | 13连接、4 `TLS_UP`、0 HTTP；15 FAST帧驱动OK | 窗口外立即提交仍不闭环 |
| E8 | + 同窗门控、P-256、240MHz、PERF | 11连接、4 `TLS_UP`、2次完整 Discover200 `status=0`；用户见 `s3bridge`；SKE 305→338 B | 握手/Discover多次闭环；响应记录未获ACK |
| E9 | + 延长quiet、延后请求摘要 | 10连接、5 `TLS_UP`、4次 Discover200 `status=0` | 响应仍晚约6ms，排到下一窗口 |
| E10 | + 1000Hz、1ms请求轮询 | 13连接、8 `TLS_UP`、5次 Discover200 `status=0`；conn13头记录ACK、体记录未ACK | 需合并头体记录 |
| E11 | + 单次 TLS写头体为286B单记录 | 6连接、4 `TLS_UP`、3次 Discover200 `status=0`；conn5单记录获完整ACK；conn6 `-135` | **Discover完整响应送达实证**；Ask读取失败待查 |
| E12 | E11 + 读取错误诊断 | conn5 Discover成功；conn6 `received=99 header=99 chunked=1`，hex=`POST /Ask HTTP/1.1...`，随后 `-135` | **确认iPhone实际发来Ask**；故障定位到请求体TLS记录读取 |
| E13 | E12 + IN_CONTENT_LEN 8192 | E13 首轮无有效 Ask 样本；E13 obs 与 E14–E15 完整 Ask 四级（wire4419→decoded4406、plist valid=1、200） | **修复已由后续有效实机样本验证** |
| E14e | 真实 Upload 完整采样 + 低层 tinfl 诊断 | run46 收到 5894 B 真实 body；Python zlib 六块共输出 66,560 B 合法 ODC CPIO；目标旧固定缓冲降级至 8 KiB，ROM tinfl 前两块 DONE、block2 仅缺输出空间 | 证实外层/解压格式正常；旧 64 KiB 固定容量不足，未落盘 |
| E15 | 增量 tinfl（32 KiB 字典环）→增量 ODC CPIO→哈希验证 / raw storage sink | run47 主文件 65,536 B 与 sidecar 229 B 流式哈希与离线一致；run49 Ask 四级后用户确认 iPhone“发送成功”，串口窗口未捕到 Upload 成功行；esptool 读回 Flash 0x200000 起 65,536 B，SHA-256 `f0a3a429…e76d7033` 与源主文件一致 | **匿名单文件 raw Flash 持久化实证通过**；无文件系统/多文件/下载接口/USB 转发，Apple 身份未实现 |

**TLS/Discover/Ask/Upload 判定更新（2026-12-22）**：M4-A/H1 达成；E8–E13 已实机多次完成自签 TLS 1.2、chunked `/Discover` 200、完整 `/Ask` 200；`MBEDTLS_SSL_IN_CONTENT_LEN=4096→8192` 的修复已在 E13 观测构建与 E14–E15 多次有效 Ask 样本上确认。E14–E15 收到独立新连接的真实 `/Upload`，E15 完成低层增量 tinfl→增量 ODC CPIO→raw storage 单文件写入与回读校验，用户确认 iPhone 显示“发送成功”。但这是匿名自签实验 profile，Apple 身份验证未实现；发现/握手仍偶发失败；仅常规单主文件、64 KiB body 上限、raw 起始槽位，无文件系统/多文件/列表/下载接口/USB 浏览器转发，且全文暂存偏离原定“不保存完整文件”约束（取舍待定）。**R6（同日）** 进一步在同一板卡实机完成 USB NCM + AirDrop Receiver 组合：iPhone 上传 65,536 B 时串口完整记录 Ask 四级、compact 工作区、Upload、`STORAGE-FILE readback=ok`、`STORAGE-META ok`、`AIRDROP-UPLOAD-STORAGE-OK` 与 `tls=1 status=0`；curl 和真实 Chrome159 无头实际点击均下载保存 65,536 B 且 SHA-256 与源一致，设备记录 `STORAGE-DOWNLOAD result=ok`，RTS 重启后仍可下载同哈希文件。但紧凑模式 encoded body 上限24 KiB、仅单文件/单轮成功、发现和多次TLS失败后才完成；因此 M4 未按原最终标准完整通过，M5–M7 尚未完成可靠取消/服务端截断、三次连续等全部验收。

### M4-B 后协议扩展（截至 E15：Discover/Ask/Upload 与单文件 raw 落盘已实机；USB/浏览器转发未实现）

- `airdrop_protocol` 现实现 `/Discover` 匿名 200（158 B binary plist）、`/Upload` 兼容路径：检测 `Expect: 100-continue` 先发送并 flush 100 Continue；`application/x-dvzip`/`application/x-cpio`；支持 `Content-Length` 或 chunked；默认旧路径解析 dvzip（`[u32 BE header][payload]`，stored 原样拷贝，否则 zlib）并提取 ODC CPIO（跳过 `.`/`..`/目录及非普通文件、要求 `TRAILER!!!`），body 与解码 CPIO 各 64 KiB 有界、超限 413、坏载荷 400，仅记录元数据。E15 实验开关（默认 `n`）提供低层增量 `tinfl`（32 KiB 字典环）→增量 ODC CPIO parser→带文件名 sink：`BRIDGE_AIRDROP_UPLOAD_STREAM_VERIFY` 仅哈希验证；`BRIDGE_AIRDROP_UPLOAD_STREAM_STORAGE` 仅接受一个安全 basename 主文件、忽略 AppleDouble `._*` sidecar，按声明大小擦除 raw `storage` 分区起始范围、分块写入并同步 SHA-256，finish 校验长度并回读 Flash 重新哈希，全部一致才回 Upload 200；无文件系统、无整文件堆副本。
- **E15 证据与边界（2026-12-22）**：run47 增量流式解码主文件 `./s3-bridge-demo.bin` 65,536 B（SHA-256 `f0a3a429…e76d7033`）与 AppleDouble sidecar 229 B（`d3629345…93ccc`）均与离线 Python 一致；run49 完整 Ask 四级后用户确认 iPhone 显示“发送成功”，但采集窗口内未保留 Upload/`AIRDROP-UPLOAD-STORAGE-*` 成功串口行（run50 `--no-reset` 补读 20 s 也无延迟日志）。随后 esptool 独立读回物理 Flash `0x200000` 起 65,536 B，SHA-256 与源主文件完全一致。当前没有文件系统/目录/多文件/列表/读取下载接口，不接 USB CDC-NCM/Windows 浏览器，Apple 身份未实现；E15 把完整主文件写入 raw Flash 仅为实验/诊断，2026-12-25 已确定产品主线不落盘。
- Sender 方向同时新增纯 C 报文构造、plist 解析、会话状态机、mDNS 对端表、mbedTLS 客户端和任务，详见下一节及 [component README](../firmware/components/airdrop_protocol/README.md)。

### M4-C/H3 · 原生 UI（匿名实验下多次出现并完成发送，展示仍非稳定可复现）

- 较早轮次中，用户确认 `s3bridge` 出现在“M4-B 第二轮验证”与“M4-B 最终轮采集”时，但“第三轮（新实例）”及随后 run5–run8 未再出现；之后 E8–E15 又多次观察到出现/选中并实现发送（见上及实验日志）。早期阳性是间歇性的，且不能让早期单次 UI 观察替代后续协议证据。
  - 第二轮（`m4b_run2_fast.log`）：固定实例 `f85b1b920e78`、低延迟直发 + `TCP_NODELAY`，2/2 mDNS 应答、93 Echo Reply，但 0 次新 `AIRDROP-TLS-CONNECTED`、0 HTTP（仅旧源端口 57477 的一个 flags `0x19` 段）。UI 出现不能归因于该轮新完成的 TLS/Discover，精确展示时点未记录。
  - 第三轮（`m4b_run3_fast.log`，仅增加随机实例，仍为低延迟直发 + `TCP_NODELAY`）：随机实例 `6f84bd175743`，34 SYN、143 个 TX `ESP_OK`、0 TLS、0 HTTP、27 RST；用户确认 UI 没有出现。首个 SYN 早于 mDNS 应答，提示复用缓存。
  - 最终轮（`m4b_run4_scheduled.log`，改回同步窗口批量发送 + `TCP_NODELAY` + 随机实例 `f04bf69356c7`）：完成 TLS 1.2 与入站 `/Discover`，旧版提前 200 并 RST，采集时 UI 出现 `s3bridge`。这是较早诊断轮中唯一同时有完整 TLS/Discover 入站请求与 UI 观察的轮次，单次样本不能证明因果。
- 最终轮之后 run5–run8 均未再出现：run5 加入 chunked 解码（`39df387a632e`，5 mDNS 应答、41 TX、0 TLS/HTTP）；run6/7 尝试 250 ms 门控发送（`b88be10e060a` 7 TX；`56e86c1a048b` 1 mDNS 应答、45 SYN、93 TX、18 RST，均 0 TLS/HTTP）；run8 回退同步窗口批量发送，仅启动检查无手机活动。
- 后续对当时默认 BATCH `0xd7c70` 的有效复验（`m4b_run11_batch_live.log`）：随机实例 `46ca7ec784ba`，目标 iPhone +8.944 s 出现（−31 dBm），15 条 mDNS-Q、5 个应答 `ESP_OK`、59 条 TCP-RX（12 个 SYN 相关）、80 个 TX `ESP_OK`，但 0 TLS、0 HTTP，9 个连接 `tls=0`（8 个 `-80`、1 个 `-26624`），用户未看到 `s3bridge`。首轮 run10 未检测到目标 iPhone，为无效轮。
- IMMEDIATE `0xd7c80` 对照（`m4b_run13_immediate_live.log`）：随机实例 `87c5221a54f7`，目标 iPhone +8.944 s 出现（−34 dBm），13 条 mDNS-Q、5 个应答 `ESP_OK`、26 条 TCP-RX（4 个 SYN 相关）、可见 31 个 TX `ESP_OK`，仍 0 TLS/HTTP，2 个 `tls=0`（`-80`、`-26624`），用户未看到。当时 GATED 构建无匹配重测，历史 run7 为阴性。
- run14 恢复默认 BATCH 后，后续 Receiver 时序实验 E1–E6 使用独立构建（历史）；此后 E8 起用户多次确认原生面板出现并选中 `s3bridge`，E13 obs 显示“正在发送”，E14 转为失败，E15 用户确认显示“发送成功”并完成落盘，详见实验日志。板卡镜像与协议现状见顶部与 E15 条目。

**判定（2026-12-22）：M4-C/H3 在匿名自签实验 profile 下已多次出现原生 UI 列出/选中，并在 E15 增加用户确认的“发送成功”观察；但发现与展示仍非稳定可复现，且不代表 Contacts Only、Apple 身份验证或最终产品验收。主里程碑 M4 未按原最终标准完整通过。**

### 分层验证计划：M4-A / M4-B / M4-C

M4 子阶段与主计划 M5–M7 编号保持独立，不把子阶段改名为 M5–M7：

| 子阶段 | 假设 | 独立事实 | 判定（2026-12-22） |
| --- | --- | --- | --- |
| M4-A · 服务发现接受性 | iOS 能发现并解析 S3 的 AirDrop DNS-SD | 驱动返回 / iPhone 收到 / 解析 / 后续查询 / TCP 尝试 | **达成**：iPhone Known-Answer 回传本机 PTR、主动查询 SRV/TXT/AAAA 并向 8771 发 SYN |
| M4-B · 接收端协议能力 | S3 具备完成 AirDrop 接收端身份验证与 Discover/Ask/Upload 交互的能力 | TLS / Discover 完整请求响应 / Ask / Upload / 身份 | **匿名实验链路达成，原最终标准未完整通过**：E8–E15 已实机完成自签 TLS、Discover/Ask 200、独立新连接 Upload 与单文件 raw Flash 持久化/回读校验；Apple 身份验证未实现，发现/握手偶发失败，仅单文件 64 KiB、无下载/USB 转发 |
| M4-C · 原生 UI 验证 | 满足条件后 iOS 将 S3 列为 AirDrop 接收设备 | BLE、mDNS、TCP、TLS、Discover、UI 时点 | **匿名实验 profile 下已观察达成**：E8–E15 多次出现/选中，E15 用户确认“发送成功”；展示非稳定可复现，仅 Everyone 接收态，不代表 Contacts Only 或 Apple 身份 |

证据纪律：不因驱动 `ESP_OK` 推断对端接受；不因 H1 某子项推断 H2/H3；不因 TLS 握手推断 Apple Discover 身份验证成功；不因一次 UI 出现推断当前代码或展示可重复。Apple 身份机制仅使用合法取得的测试设备身份与公开协议资料，不伪造 Apple 身份。

## S · Sender 方向：ESP32-S3 → iPhone 原生 AirDrop（最小单文件实验通过）

目标与条件：ESP32 作为 Sender 发现并唤醒处于 Everyone 接收态的 iPhone Receiver，在 AWDL 上连接其临时 IPv6/端口，完成 TLS 1.2 客户端与同连接 `/Ask`→`/Upload`，由用户在 iPhone 原生接收提示中确认后收到内置 69 B `hello.png`。实测条件为 ESP-IDF v6.1.1、ESP32-S3-DevKitC-1（v0.2，16 MB Flash）、COM5、AWDL 信道 6、目标 iPhone（iOS 26.x）解锁亮屏并停留在控制中心“隔空投送”→“所有人（10 分钟）”接收面板、分享表单/相册关闭，距离使 RSSI 为 −39 至 −43 dBm。最终 Sender 镜像 **1,138,288 B**（`0x115e70`），启用 `BRIDGE_AIRDROP_SENDER`、`BRIDGE_BLE_AIRDROP`（20 s）、`BT_ENABLED`/NimBLE、BLE/Wi-Fi 共存，关闭随机服务实例；Receiver TLS 监听同时保留。

| 阶段 | 实测证据 | 状态 |
| --- | --- | --- |
| S1 BLE 唤醒与 mDNS 发现/选择 | 上电发 20 s Apple Continuity BLE 广播（company `0x004c`、type `0x05`、version 1、零短哈希）；每个 AWDL 同步窗口先 QU=1 PTR 查询并追问 SRV/TXT/AAAA。最终轮仅 4 次查询后 +3.71 s 得到完整唯一接收端 `0023b1678c26._airdrop._tcp.local`（SRV 端口 8770、`flags=111611`、AAAA 同源 IPv6）；PTR 归并忽略 `_services._dns-sd._udp.local` 伪实例 | 达成（Everyone 接收态；BLE 广播是 iPhone 应答必要条件） |
| S2 AWDL IPv6 TCP + TLS 1.2 客户端 | 绑定本机 AWDL 链路本地地址并预学 ND6 邻居；+4.76 s `SENDER-TCP connected`，+6.86 s `SENDER-TLS connected`；mbedTLS 4.1.1，Everyone 匿名实验 profile，不校验证书、不发客户端证书 | 达成（实验 profile，不是 Apple 身份） |
| S3 `/Discover` | 该单文件路径未发送独立 `/Discover`，直接 `/Ask`→`/Upload` | 可选，未在 Sender 路径执行 |
| S4 `/Ask` | 同一连接 `POST /Ask`（binary plist，元数据 + TransferID）返回 HTTP 200，解析 `ReceiverPseudonym`/`ReceiverPushToken`；iPhone 弹出 `s3bridge` 原生接收提示并由用户接受 | 两次实机达成 |
| S5 `/Upload` | 用户接受后同连接 `POST /Upload`（stored dvzip + ODC CPIO + chunked，同一 TransferID）返回 HTTP 200；最终轮 +12.10 s `SENDER-RESULT ok=1 ask=200 upload=200 transfer=D93BD7DB-0FB3-492D-B480-CBC5F3411B16 sender=374152775a98` | 两次实机达成 |
| S6 文件到达与资源 | 用户两次确认看到提示、接受并在 iPhone 收到 `hello.png`；单轮 60 s 全程无 panic/abort，BLE+Wi-Fi 共存启动堆约 70,868 B、最低 49,068 B（较早轮更低至 46,768 B）、BLE 结束后回升约 77,608 B、最大内部连续块 31,744 B | 最小单文件验证达成；非大文件流式 |

两次成功记录：

- `logs/sender_live_7_bind.log`（100 s，前一版镜像 1,138,224 B）：+2.54 s 收到 `1ebc76f86a84._airdrop._tcp.local` 应答；+3.66 s TCP 连接；+8.50 s TLS 握手；+14.81 s `SENDER-RESULT ok=1 ask=200 upload=200 transfer=55552496-B7C2-49B4-9E05-72C9950B0B88 sender=b280723c8c70`。用户确认提示并接受，收到 `hello.png`。
- `logs/sender_live_8_final.log`（60 s，最终镜像 1,138,288 B）：+3.71 s 收齐 mDNS（`peers=1 complete=1 records=7`）；+4.76 s TCP；+6.86 s TLS；+12.10 s `SENDER-RESULT ok=1 ask=200 upload=200 transfer=D93BD7DB-0FB3-492D-B480-CBC5F3411B16 sender=374152775a98`。用户再次确认提示、接受并收到 `hello.png`。

关键负结果与定位（原始日志保留）：无 BLE 时纯 PTR 查询（组播或 QU/组播交替）iPhone 无任何 mDNS 应答（`sender_live_1/2.log`）；iPhone 打开分享表单时成为发送方，只发查询/连入 S3 Receiver（`sender_live_3.log`，并旁证 1 次 Receiver `AIRDROP-TLS-CONNECTED` 后 `http_status=-80`，未完成 HTTP）；加 BLE 后 iPhone 约 7.9 s 发布接收端，但 `connect()` errno 118（`sender_live_4_ble.log`），只设 `sin6_scope_id` 仍失败（`sender_live_5_scope.log`）；最终通过绑定本机 AWDL 地址 + 写入 ND6 邻居 + mDNS 发现阶梯成功。

**判定：Sender 方向最小端到端路径实验通过（两次独立实机），不是完整产品验收。** 边界：仅 Everyone 10 分钟匿名实验 profile；iPhone 必须解锁亮屏且处于接收态；仅内置 69 B 单文件、固定 `hello.png`/`public.png`、单次尝试；无 Contacts Only、Apple 身份/证书校验、用户拒绝/取消处理、重试、多接收端选择、真实大文件/流式输入、自适应压缩或 USC/浏览器中转。Receiver 的 `/Ask`、`/Upload` 与 USB 转发不因该实验通过而视作通过；Receiver 的匿名实验实证另见 E13–E15，USB 转发仍未完成。

## 结果判定

- **总体（2026-12-22）**：M0–M3 通过；Receiver 在匿名自签实验 profile 下完成 E15 单文件 raw Flash 持久化/回读，并由 R6 组合固件在两个不同镜像各完成一次单文件端到端实机链路（旧优化镜像run54、稳定性固定实例候选r3）：iPhone 原生上传→ESP32 紧凑工作区解码/存储/目录→USB CDC-NCM HTTP→Chrome159/curl下载保存与重启复读，长度/SHA-256一致。稳定性第一轮固定实例三次冷启动仅1/3完整发送成功；r1、r2分别出现握手/HTTP失败及无Ask，证实可靠性仍未解决。组合固件内存紧张时 encoded body 上限24 KiB；可靠性/UI出现时延不稳定，无文件系统/多文件/续传/下载锁，可靠取消/服务端截断与三次连续复验未完成，Apple身份未实现；M4未按原最终标准完整通过、M5–M7尚未完成最终验收。Sender最小单文件Everyone实验通过两次，受条件与单次小载荷边界限制。
- **Receiver 下一步（2026-12-22）**：优先把 E15 raw storage 中已校验的单文件经有界读取/HTTP 下载接入 USB CDC-NCM，在 Windows Edge/Chrome 流式保存并验证长度/SHA-256，补取消/断线清理与三次复验（M6–M7）；R6 组合 USB NCM+Receiver 已完成单文件实机首轮：iPhone 上传、raw storage/目录校验、curl 与 Chrome159 实际下载保存哈希一致、RTS 重启后仍可下载（见顶部 run51–run58）；但仅一轮成功、活跃期内存紧张使 encoded body 上限降至24 KiB，且可靠取消/服务端截断与三次连续复验尚未完成；同时先决定是否保留完整文件暂存，以解决其与原定“不保存完整文件/仅 RAM 缓冲”约束的偏离。之后再补文件系统/多文件/目录/列表、真实大文件（>64 KiB）流式上传、并发与超时重试，以及发现/握手偶发失败的稳定性；Apple 身份与 Contacts Only 属独立未实现边界，不得伪造或把匿名实验等同于 Apple 身份验证通过。
- **Sender 下一步**：在同一 69 B 单文件路径上补用户拒绝/取消分支、超时重试、多接收端/缓存实例处理，再拓展到有界流式真实大文件；BLE 广告可在选中 peer 后提前停止；Contacts Only/Apple 身份另属未实现。
- USB 单项失败时按设备枚举、IP 地址、HTTP 下载逐层定位；USB 单项和 A 通过而 B/C 失败时对比匹配响应、USB 链路、下载耗时与可用堆。
- 每次结果写入 [实验日志](experiment-log.md)，至少记录工况编号、轮次、实际信道、请求/响应计数、下载长度与 SHA-256、内存低点、掉线情况和日志来源。公开记录使用设备代号，保留可关联请求/响应的相对时间和序号。原始日志位于 `logs/`，被 `.gitignore` 排除，不纳入版本库。
