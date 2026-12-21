# 双向 AirDrop 开源实现对照研究

日期：2026-12-21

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

### 6.1 已对齐、无需重做的部分

| 项 | 当前工程 | 参考实现 | 判断 |
| --- | --- | --- | --- |
| mDNS flags | 136 (`0x88`) | luftlift/OpenDrop 136 | 一致；不需要为了 UI 改 TXT/flags |
| 端口 | 8771 | luftlift/OpenDrop Receiver 8771 | 一致 |
| `/Discover` 响应 | `ReceiverComputerName=s3bridge`、`ReceiverMediaCapabilities={"Version": 1}` Data、`ReceiverModelName=ESP32-S3`，158 B binary plist | luftlift/OpenDrop/espDrop receiver-oracle 同三字段 | 字段已对齐；当前问题是完整响应到达/被接受，不是缺字段 |
| TLS 身份 | 公开自签 RSA-2048 实验证书，TLS 1.2 | luftlift 临时自签证书；OpenDrop 自签 | Everyone 模式接收不要求 Apple 身份；Contacts Only/共享链接另论，不伪造 Apple 身份 |
| chunked 请求体 | 已有有界 chunked 解码（8 KiB 解码体） | iOS18 Discover/Ask/Upload 均可能 chunked | 基础已有，需扩展到 `/Ask`、`/Upload` 与大 body 流式 |

### 6.2 缺失部分（按最小可验证顺序）

1. **先让 `/Discover` 200 真正被 iPhone 接受**：当前默认固件仍未稳定完成 TLS；E1–E6 已定位到日志/同窗打包/Finished 等待等时序瓶颈。协议层参考不能绕过物理/TLS 时序问题。建议继续在同步窗口内解决，或参考 espDrop 同平台 Sender 的 `awdl_tx_lab`/PSRAM TX 队列思路做进一步单变量实验。
2. **实现 `/Ask` 处理器**：
   - 接受 `POST /Ask`，完整读取 chunked（或 Content-Length）binary plist；
   - 解析尽量宽容：`TransferID`、`TransferType`、`SenderComputerName`、`SenderModelName`、`BundleID`、`Files` 等字段可缺省；
   - 返回 200 `Content-Type: application/x-apple-plist`，binary plist `{ReceiverModelName, ReceiverComputerName}`；
   - 原型阶段可自动接受（与 luftlift 一致）；若要安全设计，可先记录待确认状态再决定是否返回 200。
   - **注意**：`/Ask` 是 Receiver 接受文件请求的步骤；`/Discover` 只是设备能力/名称交换。没有 `/Ask` 200，iPhone Sender 不会进入 `/Upload`。
3. **实现 `/Upload` 处理器**：
   - 同时接受 `application/x-dvzip`（现代 iOS）与 `application/x-cpio`（旧版/兼容）；
   - 若请求头有 `Expect: 100-continue`，必须在读取 body 之前先发送并 flush `HTTP/1.1 100 Continue\r\n\r\n`，否则 iPhone 会等待而死锁；
   - 完整读取 chunked 流直到真正 `0` 终止块（不能把解析错误的 chunk-size 当终止）；
   - dvzip：逐块读 `u32 BE` 长度/标志，支持 zlib 压缩块与高位 stored 块（后者是 espDrop Sender 已硬件验证的兼容点），解压拼接为 ODC CPIO；
   - ODC CPIO：magic `070707`，跳过 `.`/`..`/目录项，按文件名/大小提取；
   - 首期用固定小文件（如 64 KiB）验证，内存受限时采用有界流式/边解边转发，不保存完整文件；完成后返回 200 空 body（`Connection: close` 可接受）。
4. **连接生命周期**：
   - luftlift 支持 keep-alive 多请求/多连接；现代 iPhone→Mac 对照显示 `/Ask` 接受后可能新开 `/Upload` 连接，也可能同连接复用（方向/配置相关）。Receiver 应允许同一 TLS 连接多请求，同时继续 `accept` 新连接；
   - 不要像当前 `/Discover` 实现那样在收到头/部分 body 就提前关闭；必须读到完整请求体并发送完响应，避免 RST；
   - 后续在 `airdrop_tls.c` 的单连接顺序处理上扩展路由，而不是重写 TLS。

### 6.3 建议的里程碑（区分角色）

| 阶段 | 本项目（ESP32 Receiver，iPhone Sender）的成功标志 | 参考实现对应 |
| --- | --- | --- |
| R1 发现 | iPhone 原生分享面板列出 ESP32 | 已达成（mDNS/TCP 已有证据） |
| R2 TLS | iPhone 与 ESP32 完成 TLS 1.2 会话（当前间歇） | luftlift `tls.rs` 自签 ServerConfig；espDrop Sender 证明自签在 Everyone 可用 |
| R3 Discover | ESP32 返回 200 binary plist，iPhone 接受并继续发 `/Ask` | luftlift `handle_discover`；当前响应字段已对齐，需时序/闭环 |
| R4 Ask | ESP32 收到 iPhone `/Ask`，解析并返回 200 binary plist | luftlift `handle_ask`；这是接受请求的关键一步 |
| R5 Upload | ESP32 收到 `/Upload`（x-dvzip/x-cpio，chunked/100-continue），完整解码出文件 | luftlift `handle_upload` + dvzip/CPIO；`opendrop-patch` 记录真实 iPhone 验证 |
| R6 保存/转发 | 文件字节完整、可经 USB 浏览器保存 | 本项目 M5–M7；luftlift 只写本地目录 |

### 6.4 双向里程碑

Receiver 方向（iPhone → ESP32）：

| 阶段 | 成功标志 | 参考实现对应 |
| --- | --- | --- |
| R1 发现 | iPhone 原生分享面板列出 ESP32 | 已达成（mDNS/TCP 已有证据） |
| R2 TLS | iPhone 与 ESP32 完成 TLS 1.2 会话（当前间歇） | luftlift `tls.rs` 自签 ServerConfig |
| R3 Discover | ESP32 返回 200 binary plist，iPhone 接受并继续发 `/Ask` | luftlift `handle_discover`；当前字段已对齐，需时序/闭环 |
| R4 Ask | ESP32 收到 iPhone `/Ask`，解析并返回 200 binary plist | luftlift `handle_ask` |
| R5 Upload | ESP32 收到 `/Upload`（x-dvzip/x-cpio，chunked/100-continue），完整解码出文件 | luftlift `handle_upload` + dvzip/CPIO |
| R6 保存/转发 | 文件字节完整、可经 USB 浏览器保存 | 本项目 M5–M7 |

Sender 方向（ESP32 → iPhone）：

| 阶段 | 成功标志 | 参考实现对应 |
| --- | --- | --- |
| S1 发现/选择 | 获取 iPhone Receiver 的 IPv6/端口（mDNS/MIF 或 BLE 唤醒后的 `_airdrop._tcp`）；处理临时 AWDL 地址 | espDrop `docs/send-flow.md`、`airdrop_mdns.c`、`peer_table` |
| S2 TLS 客户端 | ESP32 作为 TLS 客户端与 iPhone Receiver 完成 TLS 1.2（自签客户端证书/不校验证书） | espDrop `airdrop_tls.c`、`docs/lab/2026-08-24-airdrop-tls-connect.json` |
| S3 Discover（可选） | 需要时发送空 binary plist `POST /Discover`，解析 Receiver 响应 | espDrop `airdrop_http.c` |
| S4 Ask | 新 Sender TLS 连接上首个请求为 `POST /Ask`（文件元数据 + TransferID）；iPhone 弹出原生接收提示并由用户接受；收到 200 binary plist | espDrop `airdrop_ask.c`、`2026-08-24-airdrop-ask.json` |
| S5 Upload | 仅在接受后、在同一 TLS 连接上以同一 TransferID 发送 `POST /Upload`（x-dvzip、chunked、ODC cpio + zlib/stored） | espDrop `airdrop_upload.c`、`2026-08-24-airdrop-upload.json` |
| S6 验证 | iPhone 收到文件并确认，HTTP 200；流式来源可扩展到真实 JPEG | espDrop `2026-08-25-airdrop-host-relay.json` |

## 7. 下一步建议

1. **不要继续改 mDNS TXT/flags**：当前 flags/端口/Discover 三字段与参考一致；先把精力放在 TLS/HTTP 闭环。
2. **Receiver 方向**：以 luftlift 为行为规范，按 `/Ask`→`/Upload` 顺序扩展 `airdrop_protocol`：先 `/Ask` 200，再 `Expect: 100-continue`、dvzip/CPIO 解码；每步保留主机测试。
3. **Sender 方向**：以 espDrop 为同平台参考，独立实现 `airdrop_sender` 状态机：先做纯 C 报文构造（`/Discover`、`/Ask`、`/Upload`、TransferID）与主机测试，再接 mDNS 浏览/选择、TLS 客户端与 AWDL 发送。Sender 方向不应复用 Receiver 的 TLS 服务端/端口监听角色。
4. **共享层**：binary plist 编解码、chunked、dvzip/ODC CPIO、HTTP 头部/响应解析可做成独立模块，供 Receiver 与 Sender 共用；方向特定的 TLS 角色、连接拓扑与 UI 状态分开。
5. **补一个最小真实抓包对照**：若条件允许，用 opendrop-rs/opendrop-patch 在 Linux 上接收一次 iPhone 文件，保存 `/Ask` 与 `/Upload` 原始 body，作为 Receiver 字节级 fixture；同时可用 espDrop lab JSON 的字段/长度作为 Sender fixture。当前本地已克隆源码但未运行 Rust/Linux 实机验证。
6. **许可合规**：这些参考均为 GPL；继续采用“阅读行为规范 + 独立 C 实现”，如要复用代码需先确认许可证策略。
