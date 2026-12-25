# M4-B AWDL TCP/TLS 接收端实验与 Receiver 协议扩展

目标：在 ESP32-S3 自有 AWDL 链路上为 iPhone Sender 的连接尝试提供 TCP 监听、TLS 1.2 自签实验会话，并逐层验证 `/Discover`、`/Ask`、`/Upload` 与文件接收。**本实验不使用、不伪造 Apple 身份、Apple 证书或 Apple 验证记录。** 截至 2026-12-22，匿名自签实验 profile 下的 E15 已实机走通单文件接收至 raw Flash 持久化与回读校验；**随后 R6 在同一板卡进一步完成 USB CDC-NCM/HTTP 与 Receiver 组合，实机完成一次 iPhone 上传→目录发布→Chrome 下载保存→重启复读闭环**（见 [USB NCM 实机说明](../usb_ncm/README.md)）。仍无文件系统/多文件/续传/下载锁，组合固件紧凑 encoded body 上限24 KiB，仅单轮成功，可靠取消/三次连续与最终验收未通过。

> **当前板卡（2026-12-22，即时提交阴性回退后）**：板卡当前为 **R6静默基线回退镜像** `firmware/build/esp32s3/usb_ncm_r6_quiet_restore/s3_bridge_usb_ncm.bin`（981,648 B，sha256 `06bee675…b6381fd`，启动APP `36f8967-dirty`，固定实例`f85b1b920e78`、trace关闭、failure summary/QUIET_FRAME_LOGS开启、FINAL_FLIGHT_IMMEDIATE未设置、握手/请求超时8 s、纯ACK快路74 B）。即时提交982,080 B、测试静默981,600 B、诊断982,592 B、固定981,024 B与优化984,864 B不再在板卡。原生USB为TinyUSB NCM，COM5不再存在，调试串口COM4。固定候选三轮仅1/3完整成功；诊断首轮18次TLS全失败；静默三轮UI/Ask均0、Discover200为3/4/0；即时提交首轮13/13 outside_window=1但iPhone不ACK/HTTP、0 Discover，已否定并回退。M6/M7未通过。

## 最新状态（E8–E15，截至 2026-12-22；优先于下文较早记录）

- **E8–E11：Discover 完整响应已实机验证。** 同窗门控 fast path、强制 P-256、CPU 240 MHz、PERF、延长 quiet、1 ms 请求轮询、单记录 HTTP 响应逐步解决 AWDL 窗口与日志瓶颈。E8 起用户多次看到原生 `s3bridge`；E8–E13 多次解出约 3918 B chunked `/Discover` 请求体并回 158 B binary plist 200；E11 conn5 单条 286 B 密文响应记录获 RX ACK 完整覆盖。
- **E12–E13：Ask 读取上限已定位并验证修复。** E12 解出 99 B `POST /Ask` 头后读取较大 TLS 记录返回 `-135`；E13 仅把 `MBEDTLS_SSL_IN_CONTENT_LEN` 从 4096 提到 8192 B。E13 观测构建起多次有效实机完成 `ASK_HEADER_RECEIVED`、`ASK_BODY_COMPLETE`（wire4419→decoded4406）、`ASK_PLIST_DECODED valid=1`、`ASK_RESPONSE_SENT status=200`，iPhone 随后在独立新 TCP/TLS 连接发起真实 `POST /Upload`。修复已由后续有效样本确认，不再是待验证项。
- **E14：真实 Upload 全量到达，定位旧解码缓冲容量不足。** `application/x-dvzip`、chunked，body 5894 B 等；E14e run46 保存真实 DVZIP 样本并用 Python zlib 逐块确认六块输出 66,560 B 合法 ODC CPIO。目标旧路径把 64 KiB/32 KiB 连续堆分配降级到 8 KiB，ROM tinfl 前两块 DONE、block2 仅 `HAS_MORE_OUTPUT`；问题是输出容量/固定缓冲设计，不是外层格式或 tinfl 算法错误。
- **E15：增量流式解码 + raw Flash 单文件持久化实证通过。** 新增 `BRIDGE_AIRDROP_UPLOAD_STREAM_VERIFY`（仅哈希、不直接回 200）与 `BRIDGE_AIRDROP_UPLOAD_STREAM_STORAGE`（默认 n）。E15 storage 构建一次预留 64 KiB body 上限 + 32 KiB tinfl 字典环，低层 `tinfl_decompress` 增量输出直接送入增量 ODC CPIO parser 与 storage sink；忽略 `._*` AppleDouble sidecar，只接受一个安全 basename 主文件，按声明大小擦除 raw `storage` 分区（`0x200000–0x400000`）起始范围、分块写、同步 SHA-256，finish 校验长度并回读 Flash 重新哈希，全部一致才回 Upload 200。run47 先验证设备端流式哈希：主文件 `./s3-bridge-demo.bin` 65,536 B = `f0a3a429…e76d7033`，sidecar 229 B = `d3629345…93ccc`，与离线 Python 一致。
- **E15 最终实机证据与边界**：run49 完整 Ask 四级后用户确认 **iPhone 显示“发送成功”**；采集窗口内未记录到 Upload/`AIRDROP-UPLOAD-STORAGE-*` 成功行，run50 `--no-reset` 补读 20 s 也无延迟日志。随后 esptool 独立读回物理 Flash `0x200000` 起 65,536 B，SHA-256 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033` 与源主文件一致，确认实际落盘。E15 镜像当时仅支持单个常规主文件/64 KiB encoded body/raw 起始槽位，无文件系统/多文件/下载接口；**其后 R6 组合固件已在同一板卡实机补齐 HTTP `/api/airdrop`、`/airdrop-download`、设备端STORAGE-DOWNLOAD日志、Chrome159下载与重启复读（见 usb_ncm README与实验日志run51–run58）**。当前组合固件活跃期内存紧张，STREAM_STORAGE在最大连续块<98,304 B时回退24 KiB encoded body+32 KiB字典；仅单文件单轮成功，发现/TLS多次重试，服务端可靠取消/三次连续与M6–M7最终验收未完成；Apple身份未实现；E15/R6整文件暂存偏离原定约束，取舍待定。
- **较早阴性/阶段记录**：下文 E1–E6、早期 UI 阴性轮次与 E13 首轮无 Ask 样本均为当时真实记录，不应覆盖或外推为 2026-12-22 的现状。完整轮次、配置、hash 与边界见 [实验日志](../../docs/experiment-log.md)、[验证矩阵](../../docs/awdl-validation.md) 与 [TLS 时序实验](../../docs/m4b-tls-timing-experiment.md)。

## 较早状态记录（E1–E6 / 默认构建；仅作历史，不代表 2026-12-22 当前状态）

- ✅ **AWDL IPv6/TCP 可达**：独立 `awdl_netif` 把 lwIP 的 IPv6/TCP 出站帧封入同步 AWDL，把入站 TCP 帧交给 lwIP；iPhone 的 SYN 获得 SYN-ACK 并完成三次握手。
- ⚠️ **TLS 1.2 自签实验会话在较早固件间歇建立**：公开自签 RSA-2048 证书曾与 iPhone 完成 `TLSv1.2 / TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384`，`peer_cert_bytes=0`（未请求客户端证书）。只说明传输层在对应实验变体可达，不等于 Apple 身份验证，也不代表当前代码稳定可重复。
- ✅ **较早固件解出入站 `POST /Discover HTTP/1.1`**：`m4b_run4_scheduled.log` 记录 `User-Agent: AirDrop/1.0`、`Connection: close`、`Transfer-Encoding: chunked`。⚠️ 产生该证据的固件未读 chunked 请求体即提前发送 158 B binary plist 200 并关闭，随后本机 RST；iPhone 是否接受未知。之后实现的有界 chunked 解码读至终止零块后才响应，当时尚未取得实机确认；后续 E8–E13 已多次实机完成完整 `/Discover` 200 闭环并获对端继续发 `/Ask`。
- ❌ **较早默认 Receiver 握手不稳定且无完整闭环（当时）**：早期默认 BATCH `0xd7c70` 有效复验 run11（9 个连接全 `tls=0`）与 IMMEDIATE `0xd7c80` run13（2 个连接全 `tls=0`）均 0 TLS/0 HTTP、用户未看到 UI。后续时序实验 E1–E6 的最好结果 E5 最终版（`awdl_airdrop_tls_split_quiet_batch`，run22）为 14 次连接中 4 次到达 `TLS_UP`、2 次解出 `/Discover`、1 次 `TLS_END status=0`，仍不稳定。E6 窗口外立即提交 post-flight 的实现未被 ACK，但其独立序号空间与发送时机混杂，不能下纯窗口时机的结论；详见 [m4b-tls-timing-experiment.md](../../docs/m4b-tls-timing-experiment.md)。
- ⚠️ **原生 UI 在早期诊断轮仅间歇阳性（历史）**：用户此前确认“M4-B 第二轮验证”（`m4b_run2_fast.log`，低延迟直发 + `TCP_NODELAY`、固定实例、无新 TLS/HTTP）与“M4-B 最终轮采集”（`m4b_run4_scheduled.log`，同步窗口批量发送、随机实例、TLS + 入站 `/Discover` 的提前 200/RST 旧版）时见过 `s3bridge`；“第三轮（新实例）”（`m4b_run3_fast.log`）及随后 run5–run8 未再出现；当时默认 BATCH/IMMEDIATE 也阴性，GATED 无匹配重测。这些是 E1–E6 当时的观察，不适用于后续：E8 起用户多次确认原生面板出现/选中 `s3bridge`，E15 确认“发送成功”。但展示仍非稳定可复现，匿名实验不代表 Apple 身份或最终通过。
- ℹ️ **当时新增的 Receiver `/Ask`、`/Upload` 路径（E1–E6 时期）**：`airdrop_protocol` 当时在 `/Discover` 之外增加自动 `/Ask` 200（111 B binary plist）与 `/Upload` 的 `Expect: 100-continue`、`Content-Length`/chunked、dvzip/CPIO 有界解码，body 与解码 CPIO 各 64 KiB；当时仅通过主机测试/构建，只解码元数据、不写文件、不接 USB/浏览器，尚未实机。后续 E13–E15 已在真实 iPhone 上验证 Ask/Upload 并新增 raw storage 单文件持久化，见上文最新状态。
- ℹ️ **共享组件新增 Sender 模块**：`airdrop_sender*.c` 默认不启用；在 Sender 实验配置中完成任务启动、mDNS 查询阶梯、IPv6 TCP/TLS 客户端与 `hello.png` 单文件发送，已两次实机送达。细节见 [component README](../../firmware/components/airdrop_protocol/README.md) 与 [Sender 实验](../awdl_airdrop_sender/README.md)；Sender 实机结果与 Receiver 的早期阴性/后续阳性分别记录。

## 固件组成

- [awdl_netif.c](../../firmware/components/awdl_research/awdl_netif.c)：独立 Ethernet 形态 ESP-NETIF，MTU 1460；lwIP 出站队列深度 10、入站队列深度 4；按入站源 IPv6/MAC 更新 lwIP ND6 邻居缓存（Sender 也用其绑定/邻居辅助）；RX 回调只把目的为本机链路本地地址的 IPv6/TCP 帧交给 lwIP；出站按发送调度提交。
- `awdl_echo.c`：M4-A 的 mDNS/MIF/BLE 参数；净空条件下按 `CONFIG_BRIDGE_AIRDROP_NETIF_TX_MODE` 在同步窗口调用批量 `awdl_netif_flush_tx()`（BATCH，默认，可编译开启初始 flight 分窗）或打开 250 ms 门控窗口 `awdl_netif_open_window()`（GATED）；IMMEDIATE 由独立 TX 任务立即发送。Sender 实验另外在每个窗口发发现查询并接收 mDNS 响应填充 peer 表。
- [airdrop_tls.c](../../firmware/components/airdrop_protocol/airdrop_tls.c)：单连接 mbedTLS 4.1.1 TLS 1.2 服务端，最多 64 次连接；接受套接字 `TCP_NODELAY`；握手超时 45 s、请求读取 20 s、响应发送 20 s；请求缓冲 16 KiB、头上限 4 KiB。路由：`POST /Discover` → 200 + 158 B 匿名 binary plist（`ReceiverComputerName=s3bridge`、`ReceiverModelName=ESP32-S3`、`ReceiverMediaCapabilities=b'{"Version": 1}'`，无 `ReceiverRecordData`）；`POST /Ask` → 200 + 111 B binary plist `{ReceiverComputerName, ReceiverModelName}`（自动接受、不解析字段）；`POST /Upload` → 独立有界流式接收与解码；其他 404。
- [airdrop_http.c](../../firmware/components/airdrop_protocol/airdrop_http.c)：`Transfer-Encoding` 精确 token 解析与有界 chunked 解码；Discover/Ask 请求体上限 8 KiB，读至终止零块及可选 trailer 才完成。
- [airdrop_upload.c](../../firmware/components/airdrop_protocol/airdrop_upload.c)：经典路径 `airdrop_dvzip_decode()`（`[u32 BE header][payload]`，高位 `0x80000000` stored 原样拷贝，否则 zlib；目标用 S3 ROM `tinfl_decompress_mem_to_mem`，主机测试用 `puff`）与 `airdrop_cpio_extract()`（76 B ODC 头、magic `070707`、跳过 `.`/`..`/目录与非普通文件、要求 `TRAILER!!!`、最多 4 文件、名 63 字符上限）；旧 `/Upload` 路径把 encoded body 限制 64 KiB 后整包解码，记录元数据并回 200。E15 新增 `airdrop_cpio_stream_init/feed/finish()` 增量 ODC CPIO 状态机、带文件名/声明大小/数据块的 sink 回调，以及 `airdrop_dvzip_stream_to_cpio()`：在 ESP 平台用低层 `tinfl_decompress()` 与调用者提供的 32 KiB 字典环增量解压并直接送入增量 CPIO 解析器，不创建完整 CPIO/文件堆副本；`BRIDGE_AIRDROP_UPLOAD_STREAM_STORAGE` 另由 `airdrop_storage.c/.h` 实现 raw `storage` sink（单主文件、忽略 `._*`、写时与回读 SHA-256）。主机 `tests/test_airdrop_cpio_stream.c` 覆盖增量解析；详见 [component README](../../firmware/components/airdrop_protocol/README.md)。
- `airdrop_sender*.c`（默认不启用）：纯 C `/Ask`/`/Upload` 构造、binary plist 解析、会话驱动、mDNS peer 表、mbedTLS 客户端、最小任务；见组件 README。
- [certs](../../firmware/components/airdrop_protocol/certs/README.md)：公开自签 RSA-2048 实验证书/私钥，CN=`s3bridge-lab-invalid`；仅限实验、禁止生产。
- `discover_response.inc`（158 B）与 `ask_response.inc`（111 B）：Python `plistlib` 生成并校验；`tests/test_ask_response.py` 校验 `/Ask` 夹具。

## 构建与烧录

ESP-IDF v6.1.1，从仓库根目录运行；`awdl_airdrop_tls` 为独立构建目录，烧录会替换板卡当前 E15 storage 镜像；Sender 成功镜像与日志保留但不在板卡，恢复需另行确认烧录。以下命令为默认 sdkconfig 基线构建示例，不是 E15 storage 配置：

```powershell
$py = "D:\Espressif\v6.1.1\tools\python\v6.1.1\venv\Scripts\python.exe"
$idf = "D:\Espressif\v6.1.1\esp-idf\tools\idf.py"
$args = '-B', 'build/esp32s3/awdl_airdrop_tls', '-DIDF_TARGET=esp32s3',
        '-DSDKCONFIG=build/esp32s3/awdl_airdrop_tls/sdkconfig',
        '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;../experiments/awdl_airdrop_tls/sdkconfig.defaults'
Push-Location firmware
& $py $idf @args build
& $py $idf @args -p COM5 flash monitor
Pop-Location
```

`experiments/awdl_airdrop_tls/sdkconfig.defaults`：AWDL_ECHO 模式、AirDrop 广告、`awdl_netif` 与 TLS 监听开启；主机 `s3bridge.local`、端口 8771、随机 12 位实例；`CONFIG_BRIDGE_AWDL_ECHO_GROUPS=0` 保持窗口任务常驻；默认关闭 BLE/NimBLE/共存以释放 RAM；mbedTLS 收发内容上限默认 4096 B、MSS 1440，Sender 默认 `n`。**默认配置不启用 E15 的实验性流式存储/验证选项**；E13–E15 成功镜像是使用同目录 `sdkconfig.e13_*`、`sdkconfig.e14*`、`sdkconfig.e15_stream_storage_p256_240m` 等实验配置另行构建的结果，大小/hash 见实验日志。

实验配置片段保存在同目录，覆盖 E1–E15（如 `sdkconfig.trace_batch`、`sdkconfig.quiet_batch`、`sdkconfig.split_quiet_batch`、`sdkconfig.fast_after_split_quiet_batch`，以及 `sdkconfig.e8_*` … `sdkconfig.e15_stream_storage_p256_240m` 等）。对应独立构建目录与镜像大小/哈希见时序实验文档和实验日志；这些都是实验变体，不能当作默认构建已默认启用。

## 发送调度与诊断开关

- `BRIDGE_AIRDROP_NETIF_TX_MODE`：默认 `BATCH`（同步窗口起始批量发送）；`IMMEDIATE`（独立高优先级任务立即发送）；`GATED`（同步窗口内 250 ms 门控即时发送，另由 `awdl_netif_open_window()` 打开）。启动日志 `AWDL-NETIF-TX-MODE mode=...`。
- `BRIDGE_AIRDROP_NETIF_TX_SPLIT_FLIGHT`（仅 BATCH）：未加密服务端握手帧每同步窗口最多首发 2 帧，`flight_seen[32]` 识别重传，500 ms `flight_hold_until_us` 保持跨周期；E5 实验变量。
- `BRIDGE_AIRDROP_TLS_TRACE` / `BRIDGE_AIRDROP_HANDSHAKE_QUIET_LOGS`：低开销 RAM 环形时序 trace、握手期临时静默 INFO；结果连接结束后输出 `TLS-TRACE-*`。`tools/capture_m4b.py` 与 `tools/analyze_m4b_trace.py` 用于采集/汇总。
- `BRIDGE_AIRDROP_NETIF_TX_IMMEDIATE_AFTER_FLIGHT`：E6 实验变量，窗口外立即提交 post-flight 帧；该实现未被 ACK，且使用独立 `fast_wifi_sequence=0x6000`/`fast_awdl_sequence=0x7000`（成功的 BATCH/E5 与 echo_task 共用序号），存在混杂，不应作为生产配置，也不应单凭此轮断言所有窗口外方案都无效。

## 关键日志

- `awdl_netif: AWDL esp-netif ready mtu=1460 own=... ipv6=fe80:... rx_queue=4 tx_queue=10`；`AWDL-NEIGHBOR source=... peer=... created=1`；`AWDL-NETIF-TX ... tcp_src=8771 tcp_dst=... flags=... driver=ESP_OK`。
- `airdrop_tls: AIRDROP-TLS-LISTEN ready port=8771 identity=lab-self-signed-invalid profile=...`；`AIRDROP-TLS-CONNECTED connection=... version=TLSv1.2 cipher=TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384 peer_cert_bytes=0 lab_self_signed=1`。
- `AWDL-NETIF-TX-MODE mode=batch|immediate|gated`；Sender 实验另有 `SENDER-*`，不属本 Receiver 证据。
- `airdrop_tls: AIRDROP-HTTP-REQUEST ...`；`AIRDROP-TLS-END connection=... http_status=0 notify=0`。`http_status` 为内部 `serve_http` 返回码（0 表示本机完成并提交响应、-2 为 404、-80 为对端重置/发送失败等），**不是 iPhone 接受响应的证明**。
- `/Upload` 经典路径的 `AIRDROP-UPLOAD-BODY`、`AIRDROP-UPLOAD-FILE index/... name=... bytes=...` 仅表示本机收到/解码出元数据，不等于文件已保存；E15 默认 `n` 时仍走此路径。
- E15 流式日志：`AIRDROP-UPLOAD-STREAM-START/RESULT` 属仅哈希验证 sink，不持久化且该路径本身不直接返回 200；持久化路径输出 `AIRDROP-UPLOAD-STORAGE-START`、`AIRDROP-UPLOAD-STORAGE-RESULT/OK`，以及 `airdrop_storage` 的 `STORAGE-INIT`、`STORAGE-FILE-START`、`STORAGE-FILE result=ok ... readback=ok`。`AIRDROP-UPLOAD-STORAGE-OK` 仅在流式解码、长度核对、回读 SHA-256 全部通过且 Upload 200 已发送后输出。run49 串口窗口未捕到这些成功行，证据为手机用户界面显示“发送成功”+ esptool 独立 Flash 回读哈希一致。

## 实机证据、时序定位与限制

2026-12-18 至 2026-12-21 的 Receiver 关键轮次（原始日志在 `logs/`，未纳入版本库）：

| 轮次/日志 | 固件/条件 | 结果与边界 |
| --- | --- | --- |
| `m4b_run1_tls.log` | 较早自签 TLS 接收端，同步窗口发送、未设 `TCP_NODELAY` | 2 次 TLS 1.2 完成（源端口 62683/62697），最后 flight 过慢被 RST，无 HTTP |
| `m4b_run2_fast.log` | 较早变体：低延迟直发 + `TCP_NODELAY`、固定实例 `f85b1b920e78`、BLE 关 | 2/2 mDNS 应答、93 Echo Reply，0 新 TLS/0 HTTP；用户确认此轮 UI 见过 `s3bridge`，展示归因不明 |
| `m4b_run3_fast.log` | 仅增加随机实例 `6f84bd175743`，仍低延迟直发 | 1 次匹配 PTR、34 SYN、143 TX `ESP_OK`、0 TLS/0 HTTP、27 RST；用户确认未显示 |
| `m4b_run4_scheduled.log` | 改回同步窗口批量发送 + `TCP_NODELAY` + 随机实例 `f04bf69356c7`、BLE 关 | 6/6 mDNS 应答、71 Echo Reply、24/24 TX `ESP_OK`；+47.654 s TLS 1.2，+48.624 s 解出 chunked `POST /Discover`；旧版提前 200 并 RST，用户确认此轮 UI 见过；不能证明响应被接受 |
| `m4b_run5`–`run8` | run5 加 chunked 解码；run6/7 尝试 250 ms GATED；run8 回退 BATCH 仅启动检查 | 均未再完成 TLS 或显示 UI；run8 无手机活动 |
| `m4b_run9`–`run14` | 编译期 BATCH `0xd7c70` / IMMEDIATE `0xd7c80` 有效复验与恢复 | BATCH run10 无目标 iPhone 为无效；BATCH run11 9 连接全 `tls=0`、0 HTTP；IMMEDIATE run13 2 连接全 `tls=0`、0 HTTP；两轮用户均未看到 UI；后恢复默认 BATCH（后续实验/最终 Sender 已覆盖板卡状态） |
| E1 run17 | BATCH + trace | 18 次连接 0 TLS；trace 环并发溢出；完整块显示 SH 在窗口内偏移 1.4–12.6 ms，非窗口丢失；INFO 日志逐帧拖慢 flight 到 35–47 ms |
| E2 run18/19 | 仅握手静默日志 | 11 次中 1 次 TLS + `/Discover`（run18 conn3，`status=0`）；相邻帧 28–34 µs；同窗初始四帧仍是强相关失败因素 |
| E5 run20–22 | 初始 flight 分窗，迭代重传识别与 500 ms 保持 | 最终 run22：14 连接中 4 TLS_UP、2 `/Discover`、1 `status=0`；最佳仍仅 1/14 完整闭环；暴露 CKE→Finished 入队 140–146 ms 与下一窗口 0.86–1.04 s 等待的第二瓶颈 |
| E6 run23 | E5 + 窗口外立即发送 post-flight | 8 连接中 1 TLS_UP、0 HTTP；conn6 立即提交的 CCS/Finished 未获 ACK，约 1.9 s 后 RST | E6 该实现负结果；fast path 使用独立序号空间而 BATCH/E5 与 echo_task 共用，窗口时机与序号/并发混杂，需统一序号后再验证 |

以上 E1–E6 与更早轮次为不同实验变体，不能合并声称当时默认固件达到某成功率；其中较早的 run4 同时抓到完整 TLS/Discover 入站请求与 UI 观察，但该版提前 200/RST，第二轮 UI 观察时该轮甚至无新 TLS。后续 E7–E15 的证据见上文“最新状态”与实验日志：E8 起多次闭环 Discover，E13–E15 完整通过 Ask、独立新连接 Upload 与 raw storage 单文件持久化；但仍为匿名自签实验 profile，Apple 身份验证、USB/浏览器转发、文件系统/下载接口未实现。

## 下一步验证（2026-12-22）

1. **产品架构与首版实机闭环（2026-12-25）**：Receiver 产品主线**不落盘**，只做有界 RAM 的端到端流式转发，由 Windows 浏览器保存最终文件。E15/R6 raw `storage` 单文件写入、回读校验和持久目录下载仅保留为实验/诊断证据，不属于产品路径。新 `CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_FORWARD` 路径用增量 chunked→dvzip/tinfl→CPIO→固定 32 KiB relay→`GET /airdrop-live`；主机 CTest 23/23、最终固件构建并烧录。真实 iPhone 隔空投送 `IMG_2604.JPG` 1,016,681 B 两轮经 USB NCM 实时保存到 Chrome，保存文件 SHA-256 `49A1D3AD…829155` 与源一致，iPhone 显示成功；主日志 `logs/r6_stream_live_round5.log`、`logs/r6_stream_live_round6_final.log`。最终候选 1,003,360 B / sha256 `EC33B6A2…FED8BE`。
2. **已验证的关键修复**：①httpd 栈溢出（静态 1 KiB 接收缓冲 + httpd 8 KiB 栈）；②真实 iPhone 归档已完整解码后未送达 HTTP 末尾零块，新增 dvzip/CPIO 语义完成判定并立即通知消费者与回 200；③消费者断开时 TLS 空等循环及时取消回 410；④tinfl 末输入耗尽后的零输入排空和极短切片零进度等待。
3. **取消/断线专项已通过，后续为压力专项**：`logs/r6_stream_cancel1.log` 验证 iPhone 手动取消后设备中止、浏览器流失败、`aborted/buffered=0` 且无成功残片，同周期重发成功；`logs/r6_stream_browser_cancel.log` 验证 Chrome 中途退出会立即触发 `consumer_abort`/`consumer_disconnect` 清理，新 Chrome 重发成功。四份保存副本哈希一致。仍可继续做更多轮/更大文件 soak、预置超时边界与发现/TLS/UI 时延专项；Apple 身份/Contacts Only 仍明确非目标。
4. **补齐证据**：当前 E15 成功缺少设备端 Upload 阶段串口行，仅有 run49 Ask 四级、用户确认“发送成功”和 esptool 独立回读/哈希实证；后续保留完整设备日志并补集 iPhone 型号/iOS 构建号等环境信息。
5. **身份与安全边界**：Apple 身份验证、Contacts Only、Apple 签名/证书校验、用户同意与 TransferID 绑定均未实现；不得伪造 Apple 身份、证书或验证记录，不把匿名 Everyone 自签实验等同于正式 AirDrop 兼容性。
6. **证据纪律**：不把 TLS 握手、UI 单次出现、仅 `/Ask` 200 或 Sender 实机送达等同于完整 Receiver/最终验收；更新总览见 [README](../../README.md)、[验证矩阵](../../docs/awdl-validation.md)、[实验日志](../../docs/experiment-log.md)。
