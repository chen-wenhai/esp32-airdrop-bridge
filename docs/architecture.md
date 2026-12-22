# 软件架构

## 当前固件

| 组件 | 输入和职责 | 输出 |
| --- | --- | --- |
| `main` | 根据实验配置初始化 NVS、启动所需组件 | 启动、堆内存和实验诊断日志 |
| `ble_manager` | 初始化 NimBLE、维护普通广播和一个 GATT 连接 | BLE 设备名和只读测试特征 |
| `wifi_manager` | 根据实验启动 SoftAP 或固定信道被动监听 | AP 地址与连接数，或分类型帧计数 |
| `http_server` | 读取可选的热点客户端计数，通过流缓冲发送分块测试数据；可选注册有界文件下载 provider | `GET /` 状态页、`GET /api/status` JSON、`GET /demo-download` 附件；provider 存在时增加 `GET /api/airdrop` 与 `GET /airdrop-download` |
| `awdl_research` | AWDL 帧解析/组帧、对端时钟与信道窗口调度、mDNS 发现/应答与只读 TCP 观测；`awdl_netif` 把 lwIP IPv6/TCP 帧接入同步 AWDL 收发，可把入站源 IPv6/MAC 写入 ND6 邻居缓存；可选 BLE Continuity 唤醒广播 | 链路证据、发现日志、实验性 IPv6/TCP 收发 |
| `airdrop_protocol` | 双向实验协议组件：Receiver 8771 TCP/TLS 1.2 监听（mbedTLS 4.1.1、公开自签实验证书、匿名 `/Discover`、`/Ask` 自动 200、`/Upload` 有界解码；E15 实验开关另提供增量 tinfl→ODC CPIO→哈希验证或 raw `storage` 单文件持久化；R6 已实机验证尾部 4 KiB 持久目录/有界回读/SHA-256复核，并在最大连续块<98,304 B时回退24 KiB encoded body +32 KiB字典工作区）；Sender 纯 C 报文/plist/会话驱动、mDNS peer 表、mbedTLS 客户端与最小发送任务 | Receiver TLS/HTTP 与流式解码日志；E15 raw storage 主文件及回读校验日志；R6 目录记录/下载校验日志；Sender `SENDER-*` 日志与单文件发送结果 |

SoftAP 和独立的 [USB 网卡实验](../experiments/usb_ncm/README.md)复用 HTTP 服务。Wi-Fi 被动接收回调仅更新计数，日志由主任务定时输出。两种 Wi-Fi 工作方式通过实验配置互斥。

`awdl_airdrop_tls` 在 `awdl_echo` 上叠加 `awdl_netif` 与 `airdrop_protocol`：lwIP 的 IPv6/TCP 出站帧经 `awdl_build_data_from_ethernet` 封入 AWDL，由发送调度在同步 channel-6 窗口提交（BATCH 批量、IMMEDIATE 独立任务立即发送、GATED 同步窗口内 250 ms 门控立即发送；BATCH 可开实验性初始 flight 分窗）；入站 TCP 帧经独立 ESP-NETIF 交给 lwIP。**最新 Receiver 基线（2026-12-22，E15）**：E7 用 `awdl_txseq` 统一 Wi-Fi/AWDL 序号并串行分配+提交；E8 增加同窗门控 fast path、强制 P-256、CPU 240 MHz/PERF 后多次完成完整 Discover 200；E9–E11 延长 quiet、1 ms poll、单条 286 B TLS 响应记录后获 iPhone 完整 TCP ACK；E13 将 `MBEDTLS_SSL_IN_CONTENT_LEN` 提到 8192 B，随后 E13 观测与 E14–E15 实机完整读取真实 `/Ask`（wire4419→decoded4406，plist valid=1）并回 200；E14–E15 在独立新连接收到真实 `/Upload`（`application/x-dvzip`、chunked），以低层增量 `tinfl`（32 KiB 字典环）→增量 ODC CPIO parser→sink 流式处理。`BRIDGE_AIRDROP_UPLOAD_STREAM_STORAGE` 实验路径（默认 `n`）只接受一个安全 basename 常规主文件，忽略 AppleDouble `._*` sidecar，按声明大小擦除 raw `storage` 分区起始槽位、分块写入并计算 SHA-256，回读 Flash 哈希/长度一致后才发送 Upload 200；不挂载文件系统、无整文件堆副本。E15 独立 esptool 读回 65,536 B 主文件 SHA-256 与源一致，用户确认 iPhone“发送成功”；E15 串口窗口未保留 Upload 成功行，随后 R6 组合固件在同一板卡上实机补齐了完整串口证据与 USB 浏览器下载闭环（见下段）。仍为匿名自签实验 profile，Apple 身份验证未实现，发现/握手偶发失败；R6 当前仅单主文件 raw 实验、紧凑模式下 encoded body 上限24 KiB，无文件系统/多文件/Range续传/下载锁，三次连续与可靠取消未完成；整文件暂存与原定“不保存完整文件”约束的取舍待定。详见 [时序实验](m4b-tls-timing-experiment.md) 与 [实验日志](experiment-log.md)。

`awdl_airdrop_sender` 在同一接收固件能力之上启用 `CONFIG_BRIDGE_AIRDROP_SENDER`（默认 n）、`CONFIG_BRIDGE_BLE_AIRDROP`（20 s）、NimBLE 与软件共存。`awdl_echo` 在每个同步窗口发送匿名公告后，按 `airdrop_sender_next_query()` 的发现阶梯发 mDNS 查询（QU=1 PTR，再按缺失项追问 SRV/TXT/AAAA，收齐完整 peer 后停止）；`airdrop_sender_task` 轮询 `airdrop_sender_peer` 表选择唯一完整 iPhone Receiver，绑定本机 AWDL 链路本地地址并以 `scope_id` 连接其 SRV 端口（实测 8770），经 `airdrop_sender_tls` 做 TLS 1.2 客户端握手（Everyone 匿名实验 profile，不校验证书/不发客户端证书），由 `airdrop_sender_session` 在同一连接执行 `/Ask`→`/Upload` 发送内置 69 B `hello.png`，单次尝试后退出。2026-12-21 两次实机成功（`logs/sender_live_7_bind.log`、`logs/sender_live_8_final.log`），用户确认原生接收提示并收到文件；仅单文件实验边界。成功日志与 1,138,288 B 镜像保留，但当前板卡为 R6 USB NCM + AirDrop Receiver 组合镜像（原生 USB 为 TinyUSB NCM，COM5 不存在，调试 UART 为 COM4），Sender 不在板卡，恢复需另行确认烧录。详见 [Sender 实验](../experiments/awdl_airdrop_sender/README.md)。

**R6 USB NCM + AirDrop Receiver 组合（2026-12-22 已实机验证单文件首轮）**：`airdrop_download.c/.h` 是纯 C 的有界目录/流式读取核心：记录固定 128 B（magic `S3AIRDF1`、version、安全 basename、长度、SHA-256、CRC-32），目标端写入 `storage` 分区最后一个 4 KiB 扇区，数据槽仍从偏移 0 开始。新上传在擦写数据前先失效目录；`airdrop_storage_sink_finish()` 在长度与回读哈希通过后写目录并回读比较。`airdrop_storage_stream_file()` 用 1024 B 栈块回读、边读边重算 SHA-256，末尾不符即报错；上层 `http_server` 在 provider 的发送失败时不发终止 chunk，客户端应丢弃不完整文件。`experiments/usb_ncm` 的 `CONFIG_USB_NCM_AIRDROP_RECEIVER` 同时运行 TinyUSB CDC-NCM/HTTP 与 AWDL Receiver：`/api/airdrop` 返回可用文件摘要，`/airdrop-download` 提供 chunked 附件下载，状态页显示下载入口。首版组合镜像995,792 B可启动但活动连接期最大连续块仅约69–74 KiB；内存优化版将 TinyUSB NTB 缓冲缩为每方向2×2,048 B，并在 `serve_upload` 完整96 KiB工作区放不下时回退为24 KiB encoded body+32 KiB字典=57,344 B（STREAM_STORAGE路径；主E15 64 KiB配置仍保留完整工作区）。优化组合镜像984,864 B，sha256 `82b9edda…c5c8e8`，已实机完成：iPhone上传65,536 B→`STORAGE-FILE readback=ok`→`STORAGE-META ok`→目录失效/发布→curl/Chrome159实际点击下载65,536 B哈希一致→RTS重启后仍可下载同哈希；设备日志包含Ask四级与Upload成功行、下载校验成功行。当前只暴露最近一次完整校验的单个主文件，无文件系统/多文件/范围续传/下载锁；紧凑模式encoded body上限24 KiB导致大文件受限，发现/TLS需多次重试。一次限速curl取消只证明客户端不完整和重试成功，设备已把64 KiB交给传输缓冲并记录两次成功，**服务端取消识别、三次连续与M6–M7最终验收未通过**。

**稳定性第一轮/失败摘要实机对照（2026-12-22）**：`awdl_research/awdl_tcp_meta.c/.h` 抽出纯 C Ethernet/IPv6/TCP/TLS 元数据分类，最小长度由80 B降至74 B，使纯 ACK/SYN 可被 `awdl_netif` 的 `fast_post_flight_transmit()` 接受；只有 payload≥6 B 且前缀 `0x16 0x03` 才解析 TLS handshake type。`airdrop_tls.c` 握手超时45→8 s、HTTP请求读取20→8 s；1000 Hz配置下握手轮询由10 ms降至1 tick（响应20 s、Upload 30 s不变）。R6组合配置关闭 `BRIDGE_AIRDROP_TLS_TRACE`。首版随机实例候选981,040 B（sha256 `1feb86c6…504c809e`，`firmware/build/esp32s3/usb_ncm_r6_round1`）第1轮71.46 s一次Discover200无后续、第2轮因随机新实例与iPhone旧缓存不匹配失败。关闭`RANDOM_SERVICE_ID`后固定实例`f85b1b920e78`候选981,024 B（sha256 `2eee96df…62628ac96`，`firmware/build/esp32s3/usb_ncm_r6_round1_fixed`）三轮：r1无Discover/无UI；r2两次Discover200（62.15/71.65 s）无Ask、界面可见但发送失败；r3于30.073 s Discover200、48.913 s Ask四级、57.272 s compact工作区、58.895 s STORAGE/OK成功，**界面可见2/3、Discover2002/3、完整端到端1/3，可靠性未解决**。随后先烧录失败摘要诊断候选 `firmware/build/esp32s3/usb_ncm_r6_diag/s3_bridge_usb_ncm.bin` 982,592 B（sha256 `3b320bed…5e1dc03e6`，固定实例、TLS_FAILURE_SUMMARY开启、TLS_TRACE关闭）：首轮120 s 18次TLS全部失败，其中7次TLS_UP后HTTP失败均证明mbedTLS已发CCS6/Finished45（`tx=6/1433`），但AWDL实际eth80/119 B最终flight在TLS_UP后约911–1008 ms才发出（下一周期），与iPhone RST同轮；另`tx=4/1382`无客户端CKE×7、`tx=2/1035`×2、`tx=rx=0`×2（含8 s `-26624`）证明首flight失败与单连接占位仍在。**证据将主瓶颈指向最终服务器flight跨窗与iPhone约1 s超时竞争，其次是队头阻塞；RSA签名/全局fast-hold串扰未被证实为首因，随后又烧录逐帧日志静默候选 `firmware/build/esp32s3/usb_ncm_r6_quiet/s3_bridge_usb_ncm.bin` 981,600 B（sha256 `59d5285f…f24cf2`，APP`5fbf1e7`，固定实例、FAILURE_SUMMARY与QUIET_FRAME_LOGS开启、TLS_TRACE关闭）并做三轮120 s冷启动：逐帧TX/TX-FAST/TCP-RX日志均0条，用户三轮均未见UI、Ask/Upload0；r1/r2/r3分别3/4/0次Discover200、16/19/24条TLS结果（失败摘要13/15/24），前两轮出现收到99 B Discover头或部分app data后-80/-26624的新形态，仍多为`TLS_UP`后`tx=6/1433`含CCS6/Finished45而客户端未完成请求。**静默三轮不能视为稳定修复或已证因果。** 随后实现并实机测试最终服务器CCS/Finished即时空口提交候选（`FINAL_FLIGHT_IMMEDIATE`，982,080 B，统一序号、严格post-flight限定）：首轮13条`AWDL-NETIF-FINAL-TX`全部`outside_window=1`、驱动提交成功，但iPhone不ACK/不发HTTP，16条TLS结果全失败、0 Discover200/Ask/UI；证明窗口外立即发送无效，已从基础defaults移出至显式opt-in。**已回退重建并烧录静默基线`usb_ncm_r6_quiet_restore`981,648 B（sha256 `06bee675…b6381fd`，APP36f8967-dirty，FINAL_FLIGHT_IMMEDIATE未设，行为同静默基线），为当前板卡镜像。** 后续转向并发握手/队头阻塞、握手轮次或ECDSA证书等其它单变量；并发状态机、ECDSA与端口隔离仍未实现/未通过，M6/M7最终验收未通过。

## 目标数据路径

```text
iPhone 原生 AirDrop → AWDL → AirDrop 接收 → 有界数据流 → HTTP → USB CDC-NCM → Windows 浏览器
```

| 后续组件 | 接口边界 |
| --- | --- |
| [awdl_research](../firmware/components/awdl_research/README.md) | 验证驱动、信道同步和邻居链路，输出可用于后续实验的链路证据 |
| [airdrop_protocol](../firmware/components/airdrop_protocol/README.md) | 现有组件已实现 Receiver 自签 TLS/Discover、自动 `/Ask` 200 与 `/Upload` 兼容路径：默认固定有界解码仅记录元数据；E15 实验性增量 tinfl→ODC CPIO 流式路径可哈希验证或写 raw `storage` 单文件并回读校验；R6 已实机验证 128 B 持久目录、1024 B 分块回读/SHA-256 复核及紧凑工作区回退，供 `http_server` 的 AirDrop 下载 provider 使用。下一步恢复/扩大大文件内存方案、补可靠取消/重试/三次连续验收、处理下载并发锁与多文件 |
| USB 网卡 | 在 S3 的原生 USB OTG 口通过 TinyUSB 提供 CDC-NCM，接入 ESP-NETIF，并报告链路与 IP 状态 |

USB 链路使用点对点 IPv4 网络。原型优先通过 DHCP 为 Windows 分配地址，USB 接口无需默认网关和互联网转发。HTTP 服务复用现有状态页和流式下载接口，链路状态由当前接收端网络接口提供。USB 模式关闭 SoftAP，设备侧 Wi-Fi 用于 AWDL，BLE 仍与 Wi-Fi 共享射频。M3 已实测 Windows 11 系统驱动、DHCP 与 Chrome 保存 64 KiB 模拟附件，并在 USB 下载与 AWDL Echo 并行三轮中保持下载完整和对端响应。**截至 2026-12-22**：R6 组合固件已实机完成单文件 USB NCM + AirDrop 闭环：iPhone 上传、Web API/Chrome 下载与重启复读均哈希一致；优化后启动空闲堆150,504 B/min148,808/largest106,496 B，上传期最低空闲59,220 B且无分配失败，但活跃期最大连续块不足96 KiB，触发24 KiB紧凑body回退。当前仅一轮成功，无三次连续、可靠取消/服务端截断、大文件/文件系统/多文件；M5–M7最终验收未通过。E15/R6暂存完整文件偏离原定“不保存完整文件/仅 RAM”约束，最终取舍待定。AirDrop Sender端实现与日志保留但不在板卡，尚未与USB/浏览器链路集成。 [ESP32-S3 USB Device 文档](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/peripherals/usb_device.html) · [Windows 内置 USB 类驱动](https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/supported-usb-classes)

[stream_manager](../firmware/components/stream_manager/README.md) 已提供独立的单路缓冲核心，支持固定 RAM、FIFO、背压、长度校验和取消。接入 AirDrop 接收与 HTTP 下载时，由会话控制方管理上下游连接、串行化缓冲操作并通知等待方。

模拟下载以 256 字节为一块生成数据，与 HTTP 发送共用一次同步调用链。每个请求使用 256 字节环形缓冲和 256 字节工作块。写入连接失败时取消传输；所有数据成功发送后才发送 HTTP 结束块。

浏览器先准备下载。发送侧产出数据块后写入有界缓冲，缓存满时上游暂停读取，超时或断开时取消同一会话并释放缓存。验收记录发送和接收长度及 SHA-256。设备侧采用固定容量的协议和数据缓冲，避免为完整文件建立中间副本。
