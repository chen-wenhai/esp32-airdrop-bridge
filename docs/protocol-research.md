# 协议研究

> **2026-12-22 理论导读**：停止继续叠加实机变量，先读 [AirDrop 发现与通信协议理论模型](airdrop-protocol-theory.md)。该文按“源码事实 / 本项目实机证据 / 第三方声明 / 理论推断”重新梳理 BLE、AWDL 分槽窗口、DNS-SD、TLS 1.2、`/Discover→/Ask→/Upload` 与 DVZip/CPIO 的完整关系，并解释 R6 为何首先指向**单线程阻塞队头阻塞**与**最终服务器 flight 跨过 channel-6 窗口**，而不是继续改字段或盲目加实验。下文保留历次实机证据与演进记录。

## S3 驱动能力对照

接口对照基于项目早期采用的 ESP-IDF v5.5.6 文档与头文件，以及 espDrop 的公开提交 `d80c71432e5e56ce0a6c8e1e9b2171d5028483ae`。当前构建环境为 ESP-IDF v6.1.1，全部实验配置已交叉编译通过。以下平台能力来自 SDK 声明和参考实现，仍以 [实机验证矩阵](awdl-validation.md) 的结果为准。

| 能力 | 当前代码或参考证据 | S3 验证项 |
| --- | --- | --- |
| 接收管理帧和数据帧 | 项目通过 `esp_wifi_set_promiscuous_rx_cb()` 计数并解析 AWDL PSF/MIF。被动配置使用 `WIFI_MODE_NULL`，解析器已有主机样本结果 | 已实机捕获目标 iPhone AWDL 同步帧与定向数据帧（Echo Reply、NA、mDNS、TCP） |
| 发送原始帧 | `esp_wifi_80211_tx()` 要求 STA、AP 或 STA+AP 模式，支持部分管理帧和非 QoS 数据帧。帧长度为 24 至 1500 字节，建立 Wi-Fi 连接后要求使用驱动序号 | M2.2 驱动调用三轮零失败；M2.3 与本项目的 Echo、mDNS/TCP/TLS 实测证明对应管理/数据帧可经 AWDL 到达目标 iPhone |
| IPv6/TCP 数据交付 | 独立 Ethernet 形态 `awdl_netif` 经 `esp_netif_receive()` 注入入站帧；`awdl_netif_learn_neighbor()` 将源 IPv6/MAC 写入 lwIP ND6 邻居缓存；Sender 绑定本机 AWDL 链路本地地址连接 | Receiver 入站可达且在较早固件完成 TCP 三次握手；Sender 出站绑定、连接与双向 TLS 1.2 已两次实机通过 |
| AWDL 与 USB 下载并行 | USB CDC-NCM 承载 Windows 侧 HTTP，SoftAP 关闭。AWDL 与 BLE 仍共用 2.4 GHz 射频 | M3 三轮实机通过：USB 空载与节流下载并行期间均保持匹配 AWDL 响应，下载完整且链路稳定 |
| AirDrop Sender（ESP32→iPhone） | 独立实现 Sender 构造/会话/peer/TLS 客户端与最小任务；参考 espDrop 的 Everyone wire 行为 | 两次实机向 iPhone 送达 69 B `hello.png`，`/Ask`、`/Upload` 均 HTTP 200 |
| AirDrop Receiver（iPhone→ESP32） | 以 luftlift/opendrop-patch 为 Receiver 行为规范；已实现 `/Discover`、`/Ask` 与 `/Upload` 兼容/流式路径 | E8–E13 实机完成自签 TLS/Discover/Ask；E14–E15 收到真实 `/Upload` 并完成增量 tinfl→ODC CPIO→raw `storage` 单文件持久化与回读；2026-12-22 R6 组合固件进一步实机完成 iPhone 上传65,536 B→raw storage/目录→USB NCM HTTP→Chrome159下载保存哈希一致与重启复读。仍为匿名自签单文件单轮实验，紧凑body上限24 KiB，无文件系统/多文件，Apple身份未实现 |

> **2026-12-22 Receiver 最新证据（E15 → R6 实机）**：E8–E11 已实机多次完成自签 TLS 1.2、chunked `/Discover` 与 158 B binary plist 200；E12 解出 99 B `POST /Ask` 头并定位后续读取 `-135`；E13 将 `MBEDTLS_SSL_IN_CONTENT_LEN` 从 4096 提至 8192 B 后，E13 观测与 E14–E15 在有效实机样本上完整达到 `/Ask` 请求头、chunked 体（wire4419→decoded4406）、binary plist `valid=1`、200 提交，iPhone 随后在独立新 TCP/TLS 连接发起真实 `/Upload`（`application/x-dvzip`、chunked）。E14e 捕获完整 5894 B 真实 DVZIP 样本并证明旧 64 KiB 固定缓冲容量不足；E15 以低层增量 tinfl（32 KiB 字典环）→增量 ODC CPIO parser→sink 流式处理，storage 路径忽略 AppleDouble sidecar，只落盘一个主文件到 raw `storage` 分区起始槽位，写时与回读 SHA-256 一致才回 Upload 200。run49 串口保留 Ask 四级、用户确认 iPhone“发送成功”，但串口窗口未捕到 Upload 成功行；esptool 独立读回 65,536 B 与源一致。**R6 已于 2026-12-22 实机完成首轮端到端**：USB NCM+Receiver组合固件记录 `/Ask` 四级、compact工作区（24,576 B encoded body上限+32,768 B字典，因活跃期最大连续块不足98,304 B）、Upload wire5906→body5893、STORAGE-FILE回读ok、STORAGE-META ok、Upload200和tls=1 status=0；用户确认iPhone发送成功；USB HTTP `/api/airdrop`/`/airdrop-download` 经设备日志、curl及Chrome159实际点击下载65,536 B哈希一致，RTS复位后仍可下载一致。当前仅匿名单文件单轮成功、紧凑body上限24 KiB、无文件系统/多文件/范围续传/下载锁，取消/服务端截断与三次连续验收未完成；Apple身份未实现，全文暂存与原定约束取舍待定。最新证据见 [实验日志](experiment-log.md)、[验证矩阵](awdl-validation.md) 与 [USB NCM 实机说明](../experiments/usb_ncm/README.md)；下文按日期记录较早证据，不代表当前状态。

## 2026-12-18 原生发现观察

- 独立实现匿名 Everyone 配置的 AirDrop mDNS 公告：服务 `_airdrop._tcp.local`、实例 `<12位十六进制>._airdrop._tcp.local`、SRV 目标 `s3bridge.local`、端口 8771、TXT `flags=136`、AAAA 本机链路本地地址。公告作为 AWDL 承载的 IPv6 组播 UDP 发送；MIF 内嵌 PTR/SRV/TXT 响应，并可发 Apple Continuity `0x4c 00 05 ...` BLE 广播。
- **分层诊断轮（`m4a_run3_tcp.log` 与 `m4a_run2_phone.log`）确认 iOS 收到、解析、缓存并继续解析本机 DNS-SD**：目标 iPhone `ea:93:60:95:eb:b3` 在 `_airdrop._tcp.local` PTR 查询的 Known-Answer 中回传本机 `f85b1b920e78._airdrop._tcp.local`（TTL 120，多轮重复）；随后直接查询本机实例 TXT 两次（另一轮查询 SRV 与 `s3bridge.local` AAAA）；+39.461 s 起向本机链路本地地址 TCP 8771 发起 46 个 SYN（13 个源端口含重试）。mDNS 响应均 `ESP_OK`、查询队列 0 丢弃，无解析错误或复位。这满足 M4-A/H1“iOS 发现并解析 S3 的 AirDrop DNS-SD 服务记录”。
- **当时断点**：纯发现配置没有 AWDL TCP 监听，SYN 无 SYN-ACK。后续 M4-B 实验把断点推进到 TCP/TLS 与入站 `/Discover`。
- **真实 Apple 接收者与发送者公告对照**：iPhone 自身在 AWDL 上发出 `957afbe2b208._airdrop._tcp.local`，TXT `flags=111611`、TTL 4500、SRV 端口 8770、目标为 UUID `.local`，附加 NSEC(type 47)，并通告 `_services._dns-sd._udp.local PTR -> _airdrop._tcp.local`。本机 Receiver 使用历史匿名基线 `flags=136`/8771/TTL120；Sender 实机成功时 iPhone Receiver 公告同样是端口 8770、`flags=111611`、host 为临时 UUID `.local`、AAAA 为 AWDL 链路本地地址。该基线已被 iPhone 用于后续连接，但 TTL/TXT/端口/附加记录差异是否影响原生 UI 展示仍未确定。

## 2026-12-18 M4-B 实测：自签 TLS 1.2 与入站 `/Discover`（较早固件）

- **随机 DNS-SD 实例表现不稳定**：`awdl_airdrop_tls` 启用 `BRIDGE_AIRDROP_RANDOM_SERVICE_ID`，每次启动随机 12 位实例 ID。最终轮 `f04bf69356c7` 完成 PTR/实例 TXT 解析并发起 TCP；第三轮 `6f84bd175743` 仅 1 次匹配 PTR 应答、SYN 早于应答出现，后续无针对新实例的 TXT/SRV，0 TLS、未显示 UI。随机实例可促使部分轮次重新解析，但不保证清缓存或展示。
- **TCP 与 TLS 1.2 实际可达**：`m4b_run1_tls.log`（初版同步窗口发送、未设 `TCP_NODELAY`）报告 2 次完整 `AIRDROP-TLS-CONNECTED`（connection 3 源端口 62683、connection 9 源端口 62697），均为 `TLSv1.2 / TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384`、`peer_cert_bytes=0`；但服务器最后一段 TLS flight 发送过慢，iPhone 未发 HTTP 即 RST。后改为同步窗口批量发送 + `TCP_NODELAY` 后 `m4b_run4_scheduled.log` 在随机实例 `f04bf69356c7` 上完成握手，源端口 62780 → 目的 8771。公开自签 RSA-2048 证书（CN=`s3bridge-lab-invalid`）可用于该 iPhone 的 Everyone TLS 1.2 握手，但这不证明 Apple 身份验证通过。
- **明文 AirDrop 请求结构（实测）**：TLS 1.2 会话内解出 `POST /Discover HTTP/1.1`、`User-Agent: AirDrop/1.0`、`Connection: close`、`Transfer-Encoding: chunked`。客户端随后发送 TLS 记录级 128/1400/1400/1159 B；该轮未见客户端证书或 ALPN 证据。
- **当时响应闭环未证实**：产生 `m4b_run4_scheduled.log` 的固件收到 99 B 头即发送 200（158 B binary plist）并关闭，未读 chunked 请求体，最终本机 RST；iPhone 是否接受 200、是否继续 `/Ask` 未知。随后加入 8 KiB 有界 chunked 解码（读至零块后才应 200），但后续轮次未稳定完成 TLS，因此最终响应路径仅有构建/代码证据。

## 2026-12-18 用户 UI 观察、轮间改动与边界

- **间歇性 UI 阳性**：用户此前确认“M4-B 第二轮验证”和“M4-B 最终轮采集”时，目标 iPhone 原生 AirDrop UI 出现过 `s3bridge`；随后补充“M4-B 第三轮（新实例）”没有出现，最终轮采集之后各轮也未再出现。两次阳性对应较早实验固件变体，不可重复，不能外推到当前源码。
  - 第二轮 `m4b_run2_fast.log`：固定实例 `f85b1b920e78`、低延迟直发 + `TCP_NODELAY`、BLE 关闭；2/2 mDNS PTR 查询应答 `ESP_OK`、93 个 Echo Reply，但 0 次新 `AIRDROP-TLS-CONNECTED`、0 HTTP，仅 1 个旧源端口 57477 的 flags `0x19` 入站段。UI 出现不能归因于本轮新 TLS/Discover；精确时点未记录。
  - 第三轮 `m4b_run3_fast.log`：只增加随机实例 `6f84bd175743`，仍为低延迟直发 + `TCP_NODELAY`；1 次匹配 PTR 应答、34 SYN、143 个 TX `ESP_OK`、0 TLS/HTTP、27 RST；UI 未出现。
  - 最终轮 `m4b_run4_scheduled.log`：改回同步窗口批量发送（`awdl_netif_flush_tx` 每窗口一次至多 10 帧，与 Echo 共用序号）+ `TCP_NODELAY` + 随机实例 `f04bf69356c7`、BLE 关闭；6/6 mDNS 应答、71 Echo Reply、24/24 TX `ESP_OK`、最低可用堆 153,984 B；完成 TLS 1.2 并解出入站 `/Discover`，但旧版提前 200 后 RST。用户确认同轮 UI 出现过；这是唯一同时有完整 TLS/Discover 请求与 UI 观察的轮次，单次样本不能证明因果。
- **最终轮之后（run5–run8）**：run5（`39df387a632e`，含 chunked 解码）5 次 mDNS 应答、41 TX、0 TLS/HTTP；run6/7 尝试 250 ms 门控即时发送（`b88be10e060a` 7 TX；`56e86c1a048b` 1 mDNS 应答、45 SYN、93 TX、18 RST、0 TLS/HTTP）；run8 回退同步窗口批量发送，仅启动检查无手机活动。用户确认各轮均未再出现 `s3bridge`。
- **当时默认 Receiver 复验（阴性）**：默认 BATCH `0xd7c70`（883,824 B）`m4b_run11_batch_live.log`（随机实例 `46ca7ec784ba`）目标 iPhone +8.944 s 出现（−31 dBm），15 mDNS-Q、5 应答 `ESP_OK`、59 TCP-RX（12 SYN 相关）、80 TX `ESP_OK`，但 0 TLS/0 HTTP，9 个连接 `tls=0`（8 个 `-80`、1 个 `-26624`），用户未看到 `s3bridge`。IMMEDIATE `0xd7c80`（883,840 B）`m4b_run13_immediate_live.log`（随机实例 `87c5221a54f7`）目标 iPhone +8.944 s 出现（−34 dBm），13 mDNS-Q、5 应答 `ESP_OK`、26 TCP-RX、可见 31 TX `ESP_OK`，仍 0 TLS/HTTP、2 个 `tls=0`（`-80`、`-26624`），未显示。GATED 当前无匹配重测，历史 run7 阴性。
- **结论**：UI 展示既不能简单归因于 TLS/Discover 响应接受，也不是“随机实例即可显示”；当前失败也不只是 UI 不显示——目标 iPhone 可到达 mDNS/TCP，但默认 BATCH/IMMEDIATE 均未完成 TLS。

## 2026-12-21 接收端时序单变量实验（E1–E6）

新增 `awdl_tls_trace` 有界环形取证与 quiet 握手日志开关；每次只切换一个变量，详见 [m4b-tls-timing-experiment.md](m4b-tls-timing-experiment.md)。

- **E1（BATCH + trace，run17）**：18 次连接结果、0 TLS；trace 环并发溢出。能够完整关联的连接中 ServerHello `TX_PRE` 在窗口内偏移 12.119/1.437/12.626 ms，均在 65.536 ms EAW 槽的可用区内，不是 ServerHello 错过窗口；同窗四帧 TLS flight 逐帧 INFO 日志拉长到 35–47 ms，客户端最多 ACK ServerHello。
- **E2（只静默握手期日志，run18/19）**：11 次连接中 1 次 TLS 握手完成并解出 `/Discover`（run18 conn3，`http_status=0`）；相邻帧缩短至约 28–34 µs。日志是放大因素但不是唯一原因；整段未加密初始 flight 是否同窗打包是更强相关因素。
- **E5（相对 E2 仅增初始 flight 分窗，run20–22）**：`awdl_netif` 对未加密服务端握手帧每 BATCH 窗口最多首发 2 帧，`flight_seen[32]` 跟踪重传，500 ms `flight_hold_until_us` 防止数毫秒后重算“第二窗口”提前放行余下帧。最终 run22 14 次连接：4 次 TLS 握手完成（conn1/2/3/7）、2 次解出 `/Discover`（conn1/7）、1 次完整 `status=0`（conn1），其余 10 次未完成。
- **第二瓶颈**：run22 conn1 成功链中 ServerHello/Certificate 在窗口 3.514583 s，SKE/SHD 在下一周期 4.566792 s；客户端 4.621512 s 发 ClientKeyExchange；服务端 4.770–4.776 s 入队 CCS/Finished 并 `TLS_UP`，下一周期 5.615368 s 发出；客户端 5.6468 s ACK 并于 5.652159 s 发 `/Discover`，服务端解出 3918 B chunked body，`TLS_END status=0`。失败 conn2：CKE 10.874230 s → Finished 入队 11.0155–11.0186 s（约 140 ms）→ 下一周期 11.911864 s 才送达 → 客户端 11.939686 s RST（CKE→结束约 1.065 s）。即 CKE 后服务端生成 CCS/Finished 需约 140–146 ms，再等下一 channel-6 周期约 0.86–1.04 s，常越过 iPhone 约 1 s 的等待。
- **E6（run23，负结果，解释有混杂）**：在 E5 最终版上增加窗口外立即发送 post-flight 帧。8 次连接中 1 次 `TLS_UP`（conn6）、0 HTTP；conn6 在 89.6607/89.6657 s 入队 CCS/Finished 后立即 `TX_PRE`（绕过下一窗口 90.540386 s），客户端无 ACK，91.580750 s RST+ACK 仅覆盖到 SHD，未含 CCS/Finished。**E6 这个实现立即提交的帧未被确认，不能降低 Finished 等待。** 但代码复核发现：E6 fast path 使用独立 `fast_wifi_sequence=0x6000` / `fast_awdl_sequence=0x7000`，IMMEDIATE/GATED 也使用独立 `0x2000/0x4000`，而成功的 BATCH/E5 与 `echo_task` 共用序列计数；序号空间/并发因素与发送时机混杂，不能仅据此断言纯窗口外时机必然失败。保守策略仍是留在同步窗口内发送，先做统一序号分配的对照再消除该混杂。
- **未完成对照（截至 E6 当时；后续 E8 起已由同窗门控等方案走通，见文首最新证据与实验日志）**：当时 GATED 构建无匹配重测；E3（2 ms 零 tick 延迟）与 E4（GATED 忙等/抢占）未实现/测试。后续需在统一序号分配或明确控制该混杂后，评估缩短 CKE 后 CCS/Finished 到有效发送的等待。

## 2026-12-21 Receiver 协议扩展与 Sender 实测

- **Receiver 实现（E13–E15 已实机验证匿名单文件路径）**：`airdrop_tls.c` 路由 `/Discover`、`/Ask` 自动 200（111 B binary plist：`ReceiverComputerName='s3bridge'`、`ReceiverModelName='ESP32-S3'`），`/Upload` 检测 `Expect: 100-continue` 时先发送并 flush 100 Continue；Content-Type 允许 `application/x-dvzip`/`application/x-cpio`（否则 406），支持 Content-Length 或流式 chunked。默认旧路径以 body/解码 CPIO 各 64 KiB 有界缓冲调用 `airdrop_upload_decode()`，仅记录元数据并回 200；E15 实验开关提供低层增量 `tinfl_decompress`（32 KiB 字典环）→增量 ODC CPIO parser→sink：`STREAM_VERIFY` 仅哈希验证，`STREAM_STORAGE` 只接受一个安全 basename 常规主文件、忽略 `._*` sidecar、按声明大小擦除 raw `storage` 分区起始范围、分块写并同步 SHA-256，finish 校验长度并回读哈希一致后发送 Upload 200。当前 body 仍受 64 KiB 上限，不支持多主文件/文件系统/目录/列表/读取下载，也未接 USB CDC-NCM/浏览器；Apple 身份与 Contacts Only 不属于本项目目标；E15/R6 全文暂存仅为实验/诊断，2026-12-25 已确定产品主线不落盘。
- **Sender 端到端通过**：2026-12-21 在目标 iPhone（iOS 26.x，解锁亮屏、控制中心 Everyone 10 分钟接收面板、分享表单关闭）上两次送达内置 69 B `hello.png`（最终轮 `logs/sender_live_8_final.log`，`SENDER-RESULT ok=1 ask=200 upload=200`，transfer `D93BD7DB-0FB3-492D-B480-CBC5F3411B16`，sender `374152775a98`；前一轮 `sender_live_7_bind.log` 同样成功）。流程：BLE Continuity 20 s 唤醒广播 → 每同步窗口 mDNS 查询阶梯（QU=1 PTR，再按缺失项追问 SRV/TXT/AAAA；忽略 `_services._dns-sd._udp.local` 的 PTR）→ 选唯一完整 peer（实例 `0023b1678c26._airdrop._tcp.local`、端口 8770、`flags=111611`、主机为 UUID `.local`、AAAA 为 iPhone AWDL 链路本地）→ 将源 IPv6/MAC 预学入 ND6 → `bind()` 本机 AWDL 链路本地地址 + scope=3 → TCP/TLS 1.2（mbedTLS 客户端，Everyone 实验 profile，不校验证书、不发客户端证书）→ 同一连接 `/Ask` 200 → `/Upload` stored dvzip+ODC CPIO+chunked 200。无 BLE 唤醒时处于空闲接收态的 iPhone 不应答 AWDL mDNS 查询；打开分享表单会使 iPhone 变为发送方，只发查询并连接 S3。
- **Sender 边界**：仅 Everyone 10 分钟匿名 profile；仅内置固定 69 B PNG、单次尝试；无拒绝/取消/重试/多接收端/大文件流式；未验证 Contacts Only、Apple 身份/证书或接收端在非接收态的唤醒。Source code 中 Sender 默认关闭（`CONFIG_BRIDGE_AIRDROP_SENDER=n`），实验配置见 `experiments/awdl_airdrop_sender`；历史成功镜像 1,138,288 B 与日志保留，当前板卡为 R6 USB NCM + AirDrop Receiver 组合镜像（调试COM4、原生USB为NCM），并非Sender固件。

## 后续协议证据

| 能力/剩余项 | 当前状态与后续需留下的证据 |
| --- | --- |
| Receiver 发现与握手稳定性 | E8–E15 已多次实机完成自签 TLS 1.2、chunked `/Discover` 200、`/Ask` 200 与 `/Upload`；部分轮次仍无发现或握手失败。后续记录多轮成功率与失败阶段，不把单轮成功视为稳定可复现 |
| Receiver `/Ask` 与 `/Upload` | E13–E15 已实机：真实 iPhone 在独立新连接发送 `/Upload`（`application/x-dvzip`、chunked），完整 Ask 四级通过，E15 以增量 tinfl→ODC CPIO→raw storage 落盘单主文件并经独立回读校验。后续记录多文件、超限/大文件与错误恢复行为 |
| Receiver 流式转发（R6/M5–M7） | **单文件首轮实机通过，最终验收未完成**：R6 组合固件已从 raw storage 经有界回读+末尾 SHA-256 复核、USB NCM HTTP 在 Chrome159 实际下载保存65,536 B且哈希一致，重启后仍可复读；设备端保留Ask/Upload/STORAGE/Download成功日志。当前仅一轮、紧凑body上限24 KiB，缺可靠取消/服务端截断、三次连续等验收；仍需明确整文件暂存取舍并扩展到大文件/多文件 |
| Apple 身份边界 | 不伪造 Apple 身份、证书或验证记录；Everyone 实验与 Contacts Only/Apple 签名身份分别报告；以合法取得的测试身份为限 |
| Sender 扩展 | 拒绝/取消/超时重试、多接收端选择、BLE 广播提前停止、大文件流式与真实格式输入；同样区分 Everyone 与 Apple 身份能力 |

Espressif 公开接口文档列出了 `esp_wifi_80211_tx()` 支持的帧类别，并说明加密帧及 QoS 帧不受支持。被动计数只能作为接收能力的初步证据。ESP32-S3 的 Wi-Fi 与 BLE 共享 2.4 GHz 射频，官方共存表将 SoftAP 有客户端时配合 BLE 的表现标为可能不稳定，需按实验对比；Sender 20 s BLE 广播与 AWDL/TLS 共存已两次实测成功，但接收方向仍需单独验证。 [Wi-Fi 驱动文档](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/wifi-driver/wifi-vendor-features.html) · [v5.5 射频共存文档](https://docs.espressif.com/projects/esp-idf/en/release-v5.5/esp32s3/api-guides/coexist.html)

参考项目：espDrop 提供 S3 Sender 实机正对照；opendrop-rs/luftlift 是同方向 Receiver 行为参考；OpenDrop 为经典基线且原版不兼容现代 iOS chunked/x-dvzip；OWL 仅 AWDL 链路层且已归档。详细对照见 [open-source-airdrop-research.md](open-source-airdrop-research.md)。 [espDrop](https://github.com/Krydix/espDrop) · [omdrop-owl-windows](https://github.com/dantdmdarealguy/omdrop-owl-windows) · [AirBridge](https://github.com/tianrking/AirBridge)
