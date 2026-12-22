# 双向 AirDrop 开源实现对照研究

日期：2026-12-21（工程状态同步至 2026-12-22）

## 1. 结论先行

**项目范围更新（2026-12-21）：两个方向都需要。** ESP32 既作为 **Receiver** 接收 iPhone 发来的文件（再经 USB 转发 Windows），也作为 **Sender** 向 iPhone 原生 AirDrop 发送文件。下面的事实纠偏仍然成立：不同开源项目证明的是不同方向，不能混用。

1. **espDrop 的实机成果是「ESP32-S3 作为 Sender → iPhone 作为 Receiver」**。iPhone 上出现的原生提示是“接收来自 ESP32 的 `hello.jpg`”；`/Ask` 与 `/Upload` 都是 ESP32 发给 iPhone 的。espDrop 的 `docs/receive-flow.md` 是「iPhone → ESP32」接收方向的目标设计，当前仓库没有完成该方向的实现与硬件验证。
2. **opendrop-rs 的 `luftlift` 是 Receiver 方向参考**：iPhone 作为 Sender，Linux 上的 `luftlift` 作为 Receiver，iPhone 主动发 `/Discover`、`/Ask`、`/Upload`，`luftlift` 返回 200 并保存文件。其 `filin` 是 Linux monitor-mode 网卡上的 AWDL 链路，不是 ESP32 固件。
3. **OpenDrop 是经典基线，不是现代 iOS 的完整 Receiver 参考**：它支持 send/receive，但原版 Receiver 依赖 `Content-Length`、只接受 `application/x-cpio`，面对 iOS 18 的 chunked `/Discover`/`/Ask` 与 `application/x-dvzip` 会失败；opendrop-rs 的 `opendrop-patch` 正是补上这三点后才完成 iPhone 15 Pro Max（iOS 18.6.2）→ Linux 的实机接收。
4. **OWL 只解决 AWDL 链路层**，且 GitHub 已归档（API `archived: true`）、README 声明不再维护；它不含 `/Discover`、`/Ask`、`/Upload`，不能回答 Receiver 应用层问题。

因此，双向项目应分别取用参考：

- **Receiver 方向（iPhone → ESP32）主参考**：`opendrop-rs` 的 `luftlift` Receiver 状态机与 `opendrop-patch` 的现代 iOS 兼容点；
- **Sender 方向（ESP32 → iPhone）主参考**：espDrop 的 `/Ask`、`/Upload`、wire 格式、头部顺序、TransferID 连续性、同连接拓扑与 ESP32-S3 工程实现；
- **交叉验证**：OpenDrop 的经典流程与字段；
- **底层参考**：OWL 的 AWDL 调度/选举设计。

两个方向的 UI 现象不同，验收时必须分开记录：

- **Receiver 方向**：iPhone 是 Sender；用户在 iPhone 原生分享面板选择 ESP32 并发送，ESP32 返回 `/Ask` 200 表示接受，随后 iPhone 发起 `/Upload`。iPhone 显示的是发送端选择/确认界面，不应等待“iPhone 接收提示”。
- **Sender 方向**：ESP32 是 Sender；ESP32 主动发现/唤醒 iPhone Receiver 并发送 `/Ask`，iPhone 弹出**原生接收提示**，用户接受后 ESP32 在同一连接/同一 TransferID 上发送 `/Upload`。

**最新工程状态（2026-12-22）：** 上述方向区分已被本项目自己的实机结果再次确认。Sender 方向按 espDrop 同方向思路独立实现，已两次在目标 iPhone（iOS 26.x，解锁亮屏并停留 Everyone 10 分钟接收面板）上送达内置 69 B `hello.png`：BLE 唤醒 → mDNS 发现阶梯 → AWDL IPv6 TCP/TLS 1.2 客户端 → 同连接 `/Ask` 200 → `/Upload` 200（`logs/sender_live_7_bind.log`、`logs/sender_live_8_final.log`）；仅单文件匿名实验，不含 Apple 身份验证、流式大文件或重试。Receiver 方向自 E8 起解决 AWDL 同窗时序后，E13–E15 已实机走通匿名自签 TLS 1.2、`/Discover` 200、完整 `/Ask`、独立新连接 `/Upload`、低层增量 tinfl/ODC CPIO 解码与 raw Flash 单文件持久化；当前首要缺口是有界读取/下载到 USB 浏览器的 R6/M5–M7，以及文件系统/多文件、大文件流式与 Apple 身份边界，不再是应用层协议未曾跑通。下面第 6、7 节已按此更新。

> **Receiver 续篇（截至 2026-12-22，E15 → R6 实机）**：E8–E11 实机完成自签 TLS 1.2、chunked `/Discover` 与200；E13 将 `MBEDTLS_SSL_IN_CONTENT_LEN` 提到8192 B后，E13观测与E14–E15实机完整读取真实 `/Ask`（wire4419→decoded4406，plist valid=1）并回111 B 200；iPhone在独立新TCP/TLS连接发来真实 `/Upload`（`application/x-dvzip`、chunked），E14e捕获5894 B真实DVZIP并定位旧固定缓冲不足；E15用低层增量tinfl→ODC CPIO→raw storage sink只落盘单个主文件，忽略AppleDouble sidecar，写时与回读SHA-256一致才回Upload200，run49用户确认成功且esptool读回65,536 B哈希一致。**R6组合固件（2026-12-22）进一步实机同板跑通USB CDC-NCM/HTTP与Receiver：** iPhone发送成功后串口记录Discover/Ask四级、compact工作区(24 KiB encoded body上限+32 KiB字典)、Upload与STORAGE-FILE/STORAGE-META/OK；Chrome159实际点击下载65,536 B与重启后再次下载均与源SHA-256一致，设备日志STORAGE-DOWNLOAD ok。当前仍为匿名实验profile、单文件单轮，紧凑body上限24 KiB，无文件系统/多文件/续传/下载锁；可靠取消/服务端截断与三次连续及M5–M7最终验收未完成，整文件暂存偏离原定约束取舍待定。详见实验日志与USB NCM实机说明。

## 2. 核实版本与许可

以下均为 2026-12-21 实际浅克隆并逐文件检查的结果（本地缓存在 `research/repos/`，已被 `.gitignore` 排除）：

| 项目 | 核实提交 | 提交日期 | 许可证 | 实际定位 | 已证实方向 | 不能据此推断 |
| --- | --- | --- | --- | --- | --- | --- |
| espDrop | `d80c71432e5e56ce0a6c8e1e9b2171d5028483ae`（唯一分支 `main`） | 2026-08-25 | GPL-3.0-or-later | ESP32-S3（ESP-IDF 5.4.1）上的 AirDrop/AWDL **Sender** 与 TapDrop 研究固件 | ESP32-S3 → iPhone：TLS 1.2、`/Discover` 200、`/Ask` 触发原生接收提示、接受后同连接 `/Upload` JPEG 并到达 iPhone | 不等于 ESP32 能作为 Receiver 接收 iPhone；Receiver 仅设计文档；NFC TapDrop 未硬件验证 |
| opendrop-rs | `dccc798e244363eb92d35e3c52e9a913188dda91` | 2026-06-27 | GPL-3.0 | `filin`（Linux AWDL）+ `luftlift`（AirDrop 应用层，含 send/receive/find） | **Apple → luftlift**：真实 iPhone（README 称 iOS 18）向 Linux Receiver 发文件；`opendrop-patch` 记录 iPhone 15 Pro Max iOS 18.6.2 → Linux 的 0.30 MB JPEG 接收 | 不能直接用于 ESP-IDF C；发送到空闲 iPhone 不支持；共享网页链接需 Apple 签名身份 |
| OpenDrop | `11fe7ba7861093b302bc0637e8cb10adf2d29337` | 2026-08-17 | GPL-3.0 | Python 经典 send/receive 实现，依赖 macOS 或 Linux+OWL | 经典 `/Discover`→`/Ask`→`/Upload` 与 Receiver 自动接受流程 | 原版未适配 iOS 18 的 chunked Discover/Ask 与 x-dvzip；不是现代完整 Receiver |
| OWL | `0ee3263f944ea721c355f826aa90d636d012a512` | 2026-10-12 | GPL-3.0 | Linux/macOS 用户态 AWDL 链路层（选举、同步、信道、awdl0） | AWDL peer/sync/channel 参考 | 无 AirDrop 应用协议；已归档、不再维护 |

许可证提醒：四个项目均为 GPL 系列。当前工程此前采用“参考行为、未复制 GPL 源码”的边界；后续如直接复制或改写其源码进固件，需要重新评估许可证义务，不能只当作可随意拷贝的示例代码。

## 3. espDrop：强在 ESP32 Sender，不是 Receiver

### 3.1 实际证据

espDrop 的 README 与实验 JSON 明确写明：

- 目标机：ESP32-S3 revision 0.2，16 MiB Flash、8 MiB PSRAM。
- 目标方向：ESP32-S3 发现 iPhone 的 AirDrop Receiver（mDNS `_airdrop._tcp`，端口 8770），连接后发送 `/Ask`。
- `docs/lab/2026-08-24-airdrop-ask.json`：
  - scope：`attended one-file Everyone-mode AirDrop /Ask from ESP32-S3 to a stock iPhone`
  - 请求：`POST /Ask`、`hello.jpg`、`public.jpeg`、712 B、首个请求在新建 sender TLS 连接上；
  - 用户观察到 iPhone 原生接收提示并明确接受；
  - 响应：HTTP 200、442 B wire、359 B body、chunked、binary plist，含 `ReceiverComputerName`、`IDSSessionID`、`ReceiverPseudonym`、`ReceiverPushToken`。
- `docs/lab/2026-08-24-airdrop-upload.json`：
  - 同一 TLS 连接、同一 `TransferID` `1BE2D7FB-3F6E-4ED3-AF50-0D778B3A674A`；
  - `POST /Upload`、`Content-Type: application/x-dvzip`、chunked；
  - 445 B JPEG → 10,240 B ODC cpio → zlib 469 B → dvzip payload 473 B；
  - HTTP 200、空 body；用户确认 `hello.jpg` 到达 iPhone。
- `docs/lab/2026-08-25-airdrop-host-relay.json`：
  - Rust CLI 经 USB 把真实 53,359 B JPEG 流经 ESP32-S3，再经原生 AirDrop 到 iPhone；
  - `uploadHttpStatus=200`、`uploadPayloadBytes=61444`、用户确认文件到达。
- `docs/lab/2026-08-24-macos-iphone-anonymous-send.json` 与 `...-iphone-macos-anonymous-receive.json` 是 macOS/iPhone 原生对照，不是 ESP32 Receiver 的证据。

### 3.2 espDrop 的 Receiver 部分尚未实现

- `docs/receive-flow.md` 开头是 `Receive flow: iPhone to ESP32-S3`，内容为状态机设计（AVAILABLE→DISCOVERED→ASK_PENDING→ACCEPTED→RECEIVING→VERIFYING→COMPLETE）与输入/存储规则，是**目标设计文档**。
- `docs/unknowns.md` 明确写：
  - `ESP-to-iPhone /Discover, /Ask, and /Upload are now captured and accepted; the opposite direction remains open.`
  - `Prove bounded streaming receive to microSD` 未勾选；
  - TapDrop 的 NFC/GPIO、100 次 tap、模糊判定等均未完成。
- `core/src/airdrop_receiver_oracle.c` 只是一个 bounded lab TLS 监听器，收到 `POST /Discover` 后返回 `{ReceiverMediaCapabilities, ReceiverComputerName, ReceiverModelName}`，不处理 `/Ask`、`/Upload`、不保存文件；`docs/unknowns.md` 的旧记录也说明其原生 macOS discoverability 未确认。
- 仓库只有 `main` 分支，没有隐藏的 Receiver 实现分支；当前 HEAD 仍是早期项目文档引用的 `d80c714`，没有更新版 Receiver 可拉取。

### 3.3 espDrop 可复用的 wire 细节（但注意方向）

作为 Sender，espDrop 发出的 `/Ask` 头与 plist 结构如下（`core/src/airdrop_ask.c`）：

```text
POST /Ask HTTP/1.1
Host: <host>:<port>
Content-Type: application/octet-stream
Connection: keep-alive
Accept: */*
User-Agent: AirDrop/1.0
Accept-Language: en-us
Accept-Encoding: br, gzip, deflate
Content-Length: <n>
```

body 是 binary plist，根键：

```text
BundleID, ConvertMediaFormats, Files, SenderComputerName,
SenderID, SenderModelName, TransferID, TransferType
```

其中 `Files` 每项含 `ConvertMediaFormats`、`FileBomPath`、`FileIsDirectory`、`FileName`、`FileSize`、`FileType`；`TransferID` 是 `{id: UUID}`，`TransferType` 是 `{files: {}}`。这是 **ESP32 发给 Apple Receiver** 的形状；iPhone 作为 Sender 发给我们时，字段可以不同（见下一节：luftlift 甚至把 Ask 字段都当可缺省）。

`/Upload` 头（`core/src/airdrop_upload.c`）：

```text
POST /Upload HTTP/1.1
User-Agent: AirDrop/1.0
TotalBytes: <n>
Content-Type: application/x-dvzip
SenderPseudonym: <...>
SenderPushToken: <...>
TransferID: <UUID>
Connection: keep-alive
Transfer-Encoding: chunked
```

body 是 ODC cpio 经 dvzip 分块包装；espDrop 发送端实现同时支持 zlib 压缩块与 `0x80000000` 高位标记的 stored 块。

**结论**：espDrop 证明了“ESP32-S3 用自签实验证书完成 TLS 1.2，并向 iPhone Receiver 发出被接受的原生 AirDrop 发送请求”是可行的；它没有证明“ESP32-S3 作为 Receiver 接收 iPhone 文件”可行。用户总结中“iPhone 显示原生接收提示→接受→/Upload”属于 espDrop 的 Sender 方向，不应直接套到本项目 Receiver 目标上。

## 4. opendrop-rs / luftlift：同方向的 Receiver 参考

### 4.1 真实接收证据

- README 明确：`files have been received from an iPhone (iOS 18) to Linux over AWDL via this stack`；支持方向是 `Apple → luftlift`，并明确 `Sending to an idle iPhone isn't supported`（因为不发送 BLE 唤醒）。
- `opendrop-patch/README.md` 记录 iPhone 15 Pro Max（iOS 18.6.2）→ Linux Receiver 的完整流程，并列出原版 OpenDrop 失败的三点：
  1. iOS 18 的 `/Discover`、`/Ask` POST body 是 `Transfer-Encoding: chunked` 且没有 `Content-Length`；
  2. `/Upload` 的 `Content-Type` 是 `application/x-dvzip`，不是旧版 `application/x-cpio`；
  3. dvzip 是 `[u32 big-endian length][zlib stream]` 序列，需先解压拼接成 ODC CPIO。
- `docs/dev/LUFTLIFT_UPLOAD_DECODE.md` 记录了真实 iPhone 上传的调试：早期只解出前导 `.` 目录项、真实文件丢失；修复点包括完整读取多 chunk body、跳过 CPIO 目录项。`restart-handoff.md` 称 `iPhone did full Discover/Ask/Upload cycle 29`。这些是开发过程记录，最终当前 HEAD 的 README 宣称端到端已验证；本次未在 Linux/真实硬件上复跑 Rust 测试，只做了源码审计。

### 4.2 luftlift Receiver 状态机（源码对应）

| 阶段 | luftlift 实际行为 | 源码位置 |
| --- | --- | --- |
| 广播 | `_airdrop._tcp.local.`，端口 8771，TXT `flags=136`（`0x88` = `SUPPORTS_MIXED_TYPES | SUPPORTS_DISCOVER_MAYBE`）；每 10 s 主动 re-announce，避免 A/SRV 120 s TTL 过期 | `mdns.rs` |
| TLS | rustls 服务端；每次启动生成临时自签证书；`with_no_client_auth()`，不验证客户端证书 | `tls.rs`、`main.rs` |
| `/Discover` | 任何 `POST /Discover` 都返回 200 `application/x-apple-plist`，binary plist：`ReceiverMediaCapabilities`（Data，内容 `{"Version": 1}`）、`ReceiverComputerName`、`ReceiverModelName`，可选 `ReceiverRecordData` | `handlers.rs::handle_discover`、`plist_impl.rs::build_discover_response` |
| `/Ask` | 解析 binary/XML plist；所有字段都可缺省；记录 `TransferID`、`TransferType`、`SenderComputerName`、`SenderModelName`、`BundleID`、`Files`；**自动接受**，返回 200 binary plist `{ReceiverModelName, ReceiverComputerName}`；解析失败也只 warn，仍返回 200 | `handlers.rs::handle_ask`、`plist_impl.rs::parse_ask_request/build_ask_response` |
| `/Upload` | 接受 `application/x-dvzip` 或 `application/x-cpio`；支持 `Expect: 100-continue`（先 flush 100 Continue 再读 body）；chunked body 完整读取；dvzip→CPIO→提取文件，跳过 `.`/`..`/目录项；写输出目录；返回 200 空 body + `Connection: close` | `handlers.rs::handle_upload`、`server.rs`、`dvzip.rs`、`cpio.rs` |
| 连接 | HTTP/1.1 keep-alive，可在同一连接循环处理多个请求（兼容 pipelined Upload）；多线程 accept 多个连接 | `server.rs::handle_tls_connection/serve_forever` |

关键源码事实：

- `handlers.rs::handle_ask` 不检查本地用户同意，也不校验 `TransferID`；`handle_upload` 不校验“Upload 必须对应已接受的 Ask”。这是最小化/自动接受实现，不是 Apple 级安全状态机。
- `plist_impl.rs` 注释明确：真实 iOS Sender 的 `/Ask` 甚至可能不带 `TransferID`，所以解析器把所有字段设为可选；不要把 espDrop Sender 的 `TransferID={id: UUID}` 形状当作 iPhone→ESP32 的硬性要求。
- `mdns.rs` 的 `flags=0x88` 注释说 0x80 `DISCOVER_MAYBE` 缺失时 iOS Sender 可能不展示 Receiver；我们当前 `flags=136` 正好一致。
- `tls.rs` 注释说明 Apple 在 Everyone 模式接受自签证书；Contacts Only 与 Apple 签名身份不在该最小 Receiver 的证明范围内。
- `dvzip.rs` 当前解码器按 `[u32 BE len][zlib stream]` 解压；espDrop Sender 的 stored dvzip 使用长度高位 `0x80000000` 标记，luftlift 该解码器未显式处理 stored 位，属于我们实现 Receiver 时应补齐的兼容点。
- `cpio.rs` 解析 ODC CPIO（magic `070707`），真实 iPhone 归档前导 `.` 目录项必须跳过，否则会报 `Is a directory`。

### 4.3 与 ESP32 的关系

- `luftlift` 是纯应用层参考；它运行在 `awdl0` 普通 IPv6 链路上，不处理 ESP32 的 AWDL 窗口/RF 时序。因此它不能直接解决我们 E1–E6 遇到的 TLS 握手时序问题，但能明确告诉我们“TLS 通了之后应用层还需要做什么”。
- `filin` 的 TSFT 硬件时间戳同步、election、channel 等实现可供 `awdl_link.c` 对照，但它是 Linux AF_PACKET/TAP 架构，不能直接移植到 ESP-IDF。
- `luftlift` 的 Receiver 是自动接受；本项目可在首轮原型中采用相同策略以打通协议，之后再在本地状态机里加入“人工接受”/`TransferID` 绑定（这是额外安全设计，不是 Apple 互通的必需条件）。

## 5. OpenDrop 与 OWL 的定位

### 5.1 OpenDrop（经典基线）

- `README.md`：同时提供 `send` 与 `receive`；`receive` 自动接受所有收到的文件并保存到当前目录；Receiver flags 在 `config.py` 为 `SUPPORTS_MIXED_TYPES | SUPPORTS_DISCOVER_MAYBE` = `0x88`（136）。
- `server.py`：
  - `handle_discover`：用 `int(self.headers["Content-Length"])` 读请求，返回 binary plist（三字段与上面一致，可选 `ReceiverRecordData`）；
  - `handle_ask`：读取 Content-Length，返回 binary plist `{ReceiverModelName, ReceiverComputerName}`；
  - `handle_upload`：只接受 `application/x-cpio`，要求 chunked；支持 `Expect: 100-continue`；解包用 libarchive，未支持 dvzip。
- 结论：OpenDrop 的 Receiver 逻辑与现代 iPhone Sender 的差异正是 `opendrop-patch` 修补的三点；可作为经典字段/连接语义的交叉验证，但不应作为我们实现现代 iPhone 接收的唯一模板。

### 5.2 OWL（AWDL 底层）

- GitHub API：`archived: true`；README：`no longer maintained`；许可证 GPL-3.0。
- 仓库只有 AWDL 链路层：`election.c`、`sync.c`、`channel.c`、`schedule.c`、`peers.c`、`rx.c`、`tx.c`、`daemon/` 的 Linux/macOS 平台适配；没有 AirDrop HTTP/plist/CPIO。
- 对本项目的意义：可用于对照 `awdl_link.c` 的 election/presence/channel window 处理；不能帮助 `/Ask`/`/Upload`。当前我们的固定信道单对端实现已经能完成 mDNS/TCP/TLS（间歇），底层调度研究优先级应低于 Receiver 应用协议实现。

## 6. 当前 ESP32 工程的差距与最小改造路线

### 6.1 已对齐或已实现、无需重做的部分

| 项 | 当前工程（2026-12-22 最新） | 参考实现 | 判断 |
| --- | --- | --- | --- |
| mDNS flags/端口 | Receiver `flags=136`、8771；Sender 能解析真实 iPhone Receiver `flags=111611`、8770 | luftlift/OpenDrop Receiver 136/8771；实测 iPhone Receiver 111611/8770 | 角色不同；不再为 UI 盲改 TXT/flags |
| `/Discover` 响应 | 158 B binary plist，三字段与参考一致 | luftlift/OpenDrop/espDrop receiver-oracle 同三字段 | 字段已对齐；E8–E15 已多次完整到达并被接受，部分轮次仍无发现/握手失败，属稳定性问题，不是缺字段 |
| `/Ask` 与 `/Upload` 处理器 | `/Ask` 自动 200（111 B plist）；`/Upload` 支持 `Expect: 100-continue`、Content-Length/chunked、x-dvzip/x-cpio、stored/zlib dvzip、ODC CPIO。默认旧路径 64 KiB 有界仅元数据；E15/R6 实验路径增量 tinfl（32 KiB 字典环）→增量 CPIO→哈希验证或 raw storage 单主文件（内存充足64 KiB encoded body上限；R6实测活跃期回退24 KiB，写后回读校验） | luftlift `handlers.rs` 与 `opendrop-patch` 现代兼容点 | **E13–E15/R6 已在真实iPhone实机通过**完整Ask、独立新连接Upload、raw Flash持久化；R6另完成USB NCM HTTP在Chrome159下载保存哈希一致与重启复读（单文件首轮）。仍无文件系统/多文件/续传/下载锁；紧凑body上限24 KiB，可靠取消/三次连续未完成，全文暂存偏离原定约束取舍待定 |
| TLS 身份 | Receiver 公开自签 RSA-2048 实验证书；Sender mbedTLS 客户端 Everyone profile，不校验证书/不发客户端证书 | luftlift/espDrop 实验自签；espDrop Sender 已硬件验证其 Everyone 行为 | 仅 Everyone 匿名实验；Contacts Only/Apple 身份与证书验证均未实现，不伪造 Apple 身份 |
| chunked 请求体 | Discover/Ask 头后 8 KiB 解码体；Upload 的 encoded body 上限 64 KiB（Content-Length 或 chunked） | iOS 18 的 Discover/Ask/Upload 均可能 chunked | E15 已把 body 收完后的解压/CPIO 提取改为低层增量流式，但 encoded body 仍整包读入 ≤64 KiB 缓冲；更大文件需进一步有界化 |
| Sender 最小闭环 | 纯 C 报文、plist、会话驱动、mDNS peer 表、TLS 客户端、BLE 唤醒、任务均已实现 | espDrop Sender 同角色 | **2026-12-21 两次实机送达内置 69 B `hello.png`**；仅单文件单次，扩展性功能未做 |

### 6.2 当前剩余缺口（2026-12-22）

1. **接收稳定性**：E8–E15 已多次实机走通匿名链路，但发现、TLS 握手和响应仍偶发失败；后续记录失败阶段与成功率，继续在同步窗口约束下优化调度/日志/重试，不能把单次成功当作稳定可重复。
2. **有界下载/转发（R6/M5–M7，首要缺口）**：E15 写入 raw `storage` 的单文件尚无可供浏览器读取/下载的接口，也未交给 `stream_manager` 或 USB CDC-NCM HTTP。下一步应为已校验文件增加有界读取/下载（或经确认改成不落盘的直通流式），经 USB 浏览器保存并校验长度/SHA-256，覆盖中断、取消、超时与重试；同时明确整文件暂存与原定“不保存完整文件/仅 RAM”约束的取舍。
3. **文件管理与大文件**：当前仅一个安全 basename 主文件、raw `storage` 起始槽位、64 KiB encoded body 上限；AppleDouble sidecar 被忽略不保存。尚无文件系统、目录/文件名持久记录、多文件或列表；真实大文件需进一步有界化 encoded body、流式存储/转发与失败清理。
4. **连接生命周期与并发**：`airdrop_tls.c` 仍单连接顺序处理、最多 64 次连接；E13–E15 已观察 `/Ask` 后独立新连接 `/Upload`。后续需评估多客户端、并发、超时重试及是否保留连接复用；当前实验为自动接受，不验证用户同意或 TransferID 绑定。
5. **Sender 分支工程化**：69 B 单文件 Everyone 路径已两次通过，仍缺用户拒绝/取消分支、超时重试、多接收端/缓存处理、BLE 选中后提前停止、真实大文件流式输入与格式/压缩选择；Contacts Only 与 Apple 身份能力未实现。

### 6.3 建议的里程碑（区分角色）

以下 R1–R6 是 Receiver 工程的验收口径，不替代主计划 M 编号；S1–S6 是 Sender 实验分支的验收口径。状态截至 2026-12-22，证据见 [实验日志](experiment-log.md) 与 [验证矩阵](awdl-validation.md)。

| 阶段 | 本项目 Receiver（iPhone Sender → ESP32）成功标志 | 参考实现对应 | 最新状态 |
| --- | --- | --- | --- |
| R1 发现 | iPhone 原生分享界面发现并连接 ESP32 | mDNS/PTR/SRV/TXT/AAAA；luftlift `mdns.rs` | **已达成**：iPhone 缓存 PTR、查询本机实例、向 8771 发 TCP SYN |
| R2 TLS | 稳定完成 TLS 1.2 会话，可重复 | luftlift `tls.rs` 自签 ServerConfig | **匿名实验多次达成，非稳定可重复**：E8–E15 多次完成自签 TLS 1.2，但部分连接/轮次仍失败；Apple 身份验证未实现 |
| R3 Discover | ESP32 返回 200 binary plist，iPhone 接受并继续发 `/Ask` | luftlift `handle_discover` | **已达成（匿名实验）**：E8–E13 多次完整 chunked Discover→158 B binary plist 200，iPhone 后续发 `/Ask`；发现/TLS 偶发失败，单轮通过不等于稳定 |
| R4 Ask | ESP32 收到 iPhone `/Ask`，返回 200 binary plist，iPhone 继续 `/Upload` | luftlift `handle_ask` | **已达成（匿名实验）**：E13 obs/E14/E15 完整读取真实 `/Ask`，plist `valid=1`，回 111 B 200，iPhone 继续在独立新连接发 `/Upload` |
| R5 Upload | ESP32 收到 `/Upload`（x-dvzip/x-cpio，100-continue/chunked），有界解码出文件名/字节 | luftlift `handle_upload` + dvzip/CPIO；`opendrop-patch` | **已达成（匿名单文件实验）**：E14–E15 收到新连接真实 `/Upload`（x-dvzip、chunked）；E15 增量 tinfl→ODC CPIO→raw storage 落盘单个 64 KiB 主文件并回读校验（串口未留 Upload 成功行，由用户界面+独立 Flash 读回证明） |
| R6 保存/转发 | 文件字节完整、有界转发并经 USB 浏览器保存校验 | 本项目 M5–M7；luftlift 只写本地目录 | **单文件首轮实机通过，最终验收未完成**：E15 保存 raw `storage`；R6 实机经紧凑工作区上传65,536 B、回读/目录发布后，USB HTTP由真实Chrome159无头点击下载保存，curl/设备日志/重启复读均哈希一致（匿名单文件）。仍缺三次连续、可靠取消/服务端截断、>24 KiB encoded body支持；整文件暂存偏离原定约束待定 |

### 6.4 双向里程碑

Receiver 方向（iPhone → ESP32，项目最终主目标）仍按上表 R1–R6；Sender 方向（ESP32 → iPhone）的实验状态如下：

| 阶段 | 成功标志 | 参考实现对应 | 最新状态（2026-12-21） |
| --- | --- | --- | --- |
| S1 发现/选择 | BLE 唤醒 iPhone Receiver；AWDL mDNS 获取实例/IPv6/端口并选唯一完整 peer | espDrop `send-flow.md`、`airdrop_mdns.c`、`peer_table` | **实机达成**：20 s BLE Continuity 唤醒；QU=1 PTR 起步的发现阶梯 4 次查询即收齐唯一 peer（端口 8770、`flags=111611`、UUID host、AAAA） |
| S2 TLS 客户端 | 在 AWDL 链路上建立 IPv6 TCP，与 iPhone Receiver 完成 TLS 1.2（Everyone 匿名 profile，不校验证书） | espDrop `airdrop_tls.c` 与实机 JSON | **实机达成**：绑定本机 AWDL 地址+scope 3 后 TCP 4.76 s、TLS 6.86 s；两次成功 |
| S3 Discover（可选） | 需要时发送空 binary plist `POST /Discover` | espDrop `airdrop_http.c` | **未在 Sender 任务执行**：该路径 `/Ask` 直发；不影响单文件成功 |
| S4 Ask | 同连接 `POST /Ask`（文件元数据 + TransferID）→ iPhone 原生接收提示 → 用户接受 → 200 plist | espDrop `airdrop_ask.c`、lab JSON | **两次实机达成**：iPhone 弹出 `s3bridge`，用户接受；`ask=200` |
| S5 Upload | 接受后同连接同 TransferID `POST /Upload`（x-dvzip、chunked、ODC CPIO + stored dvzip） | espDrop `airdrop_upload.c`、lab JSON | **两次实机达成**：`upload=200`，用户收到 69 B `hello.png` |
| S6 验证/扩展 | 文件到达并确认；进一步支持真实大文件流式、取消/拒绝/重试、多接收端 | espDrop host-relay 53 KB JPEG | **仅最小单文件通过**：固定 69 B `hello.png`、单次尝试、无流式/重试/多 peer；不将实验通过写作通用实现 |

## 7. 下一步建议

1. **Receiver 首要任务是打通下载/转发（R6/M5–M7）**：E13–E15 已走通匿名接收协议与单文件 raw 持久化；下一步在明确是否保留完整文件暂存后，为 E15 raw storage 提供有界读取/HTTP 下载（或改回不落盘直通），经 USB CDC-NCM 让 Windows Edge/Chrome 流式保存，校验长度/SHA-256，覆盖中断、取消、重试并完成三次复验。同时保留稳定性复测，记录发现/握手的偶发失败。
2. **Receiver 文件管理与边界**：当前仅单主文件/64 KiB encoded body/raw 起始槽位，无文件系统/目录/列表/多文件；AppleDouble sidecar 被忽略不保存。后续补多文件与名称/目录管理、超过 64 KiB 的真实大文件有界流式上传、边界/错误状态清理、并发/超时/重试及稳定性。Apple 身份、Contacts Only、用户同意与 TransferID 绑定仍属未实现边界，不伪造 Apple 身份。
3. **Sender 分支下一步**：以已两次通过的 69 B 单文件路径为回归基线，补拒绝/取消、超时重试、多接收端/BLE 提前停止、真实大文件流式输入与自适应压缩。它是有价值的双向能力实证，但不应挤占 Receiver USB/浏览器转发主线的优先级，也不应与 Receiver 的 `/Ask`、`/Upload` 实机状态混记。
4. **共享层**：binary plist 编解码、chunked、dvzip/ODC CPIO、HTTP 状态/头部解析可继续供双向复用（例如 Receiver 的 `/Upload` 解码与 Sender 的 CPIO/ stored dvzip 已各自覆盖）；方向特定的 TLS 角色、连接拓扑与 UI 状态保持分开。
5. **真实样本与字节级 fixture**：E14e run46 已在本地受控捕获并保存 5894 B 真实 DVZIP 样本（`logs/upload_capture/`，被 gitignore），Python zlib 与目标端流式路径均已用其验证；E15 设备端增量输出与离线结果一致。后续可为更大文件、多文件及边界/错误样本继续采集真实 iPhone→ESP32 数据，并保留 E15 Upload 成功串口日志。
6. **许可合规**：参考项目为 GPL；继续采用“阅读行为规范 + 独立 C 实现”，如要复用代码需先确认许可证政策。现有固件未复制 GPL 源码。
7. **文档同步**：本文件为研究与差距对照视角；最新实机状态以 [实验日志](experiment-log.md)、[验证矩阵](awdl-validation.md) 和仓库顶层 [README](../README.md)、[PROJECT_PLAN](../PROJECT_PLAN.md) 为准。
