# AirDrop 发现与通信协议理论模型

日期：2026-12-22（首版，源码与现有实机日志研究；未改固件、未烧录）

> **2026-12-23 用户实机确认的 UI 顺序（高可信实机观察）**：iPhone 在共享面板点选「隔空投送」后，`/Discover` 必须在目标 `s3bridge` 出现且可选中之前完成；用户看到目标并选中发送后，才发生 `/Ask` → `/Upload`。因此 `/Discover` 不是可选的背景探测，而是 UI 约 5 秒门禁的一部分；正常顺序为 **点隔空投送 → mDNS/AWDL 发现 → TLS + `/Discover 200` → 目标出现/可选中 → 用户选择并发送 → `/Ask` → `/Upload`**。这与 round2 日志一致：首个成功 `/Discover 200` 约16.34 s 后才进入 Ask/Upload；首握手三次失败、首次 TLS 成功约15.31 s，无法在5秒内给出目标。

> **对通用九步 AirDrop 流程的落地方校正**：通用资料常把流程写作 BLE 广播/接收端响应→AWDL→mDNS→TLS→`/Discover`→目标显示→用户选择→`/Ask`→`/Upload`。其中 **`/Discover` 先于目标显示、用户选择后才 `/Ask → /Upload`** 与本项目目标方向一致；但两点需校正：① **Role-specific BLE**：本项目是 iPhone 作 Sender、S3 作 Receiver，S3 的 R6 配置关闭 BLE（`CONFIG_BT_ENABLED=n`）仍被 iPhone 看到并成功接收；BLE 唤醒主要属于 S3 作 Sender → 空闲 iPhone Receiver 的方向，不在 S3 Receiver 的关键路径上。② **Everyone 下的 `/Discover` 不是完整 Apple 身份认证**：本项目用公开自签证书和最小 `ReceiverComputerName/ModelName/MediaCapabilities` 响应即可使目标出现并接收 Upload；`/Discover` 是展示前的发现/分类/校验交换，Contacts Only/Apple ID 身份认证是独立未实现边界。隐私保护身份认证可参考 PrivateDrop（USENIX Security 2021），但它是隐私/身份工作，不是延迟或 5 秒 UI 超时的规范。

## 0. 目的、方法与证据口径

本文暂停新的实机试错，专门回答三个问题：

1. iPhone 使用原生「隔空投送」时，怎样发现目标、怎样被目标发现？
2. iPhone 与对端之间完整的协议交互是什么，哪些细节是互通的硬要求，哪些只是某种角色/系统版本的实现选择？
3. 这些协议事实如何解释本项目 R6 的失败，哪些根因可以排除、哪些仍待验证？

本文的证据分级：

- **源码事实**：直接读取指定提交的源码/文档得到的逻辑与常量，附文件与行号。
- **实机证据（本项目）**：本仓库日志/实验记录中实际观察到的行为，只适用于记录的板卡、镜像和 iPhone 状态。
- **第三方实机声明**：开源项目作者在 README/lab 记录中声称的真机结果；本轮没有复跑其硬件。
- **理论推断**：由以上事实推导、尚无本项目单变量实机证实的解释。

主要来源及版本：

| 来源 | 版本/读取方式 | 用途 |
|---|---|---|
| 本项目 | `D:\Desktop\esp32-airdrop-bridge`，`HEAD cc3a5cd` | 当前 Receiver/Sender 代码与实机日志 |
| espDrop | 本地缓存 `research/repos/espDrop`，提交 `d80c71432e5e56ce0a6c8e1e9b2171d5028483ae` | ESP32-S3 上 AWDL/BLE/Sender 行为与文档 |
| opendrop-rs / luftlift | 本地缓存 `research/repos/opendrop-rs`，提交 `dccc798e244363eb92d35e3c52e9a913188dda91` | iPhone→主机 Receiver 流程 |
| OpenDrop | 本地缓存 `research/repos/opendrop`，提交 `11fe7ba7861093b302bc0637e8cb10adf2d29337` | 经典 Receiver 基线 |
| OWL | 本地缓存 `research/repos/owl`，提交 `0ee3263f944ea721c355f826aa90d636d012a512` | AWDL 同步、选举、调度模型 |
| NekoDrop | 远端 `main` 分支公开源码，2026-12-22 通过 `raw.githubusercontent.com/zheznanohana/nekodrop/main/...` 读取 | 2026-12 仍在维护的 Windows 原生双向实现；其硬件/驱动机制**不能直接外推到 ESP32-S3** |

> 许可提醒：上述参考项目均为 GPL 系许可（NekoDrop 为 GPL-2.0）。本轮只做行为与理论对照，没有复制其源码进本项目。

---

## 1. 一句话总图

AirDrop 不是一个单独的发现协议，而是至少五层协作：

```text
用户动作/蓝牙广播（意图 + Contacts 短哈希）
        ↓
AWDL 点对点 Wi-Fi 链路（PSF/MIF、选举、可用性窗口、信道序列、IPv6 数据帧）
        ↓
DNS-SD / mDNS over AWDL（_airdrop._tcp.local 的实例、端口、flags、IPv6）
        ↓
TCP + TLS 1.2（Everyone 匿名实验可用自签证书；Apple 身份是另一层）
        ↓
HTTP/1.1 over TLS：/Discover → /Ask → /Upload
        ↓
/Upload：chunked application/x-dvzip → zlib 分块 → ODC CPIO → 文件
```

**关键结论：**

1. **方向决定谁发现谁。** 本项目主目标（Receiver）是 **iPhone 作为 Sender**：用户打开分享面板并选择 AirDrop，iPhone 主动在 AWDL 上浏览 `_airdrop._tcp.local`、解析并连接接收端。S3 作为 Receiver 必须出现在它的 mDNS 发现结果中并接受 TCP/TLS/HTTP。反过来，S3 作为 Sender 要送到处于空闲接收态的 iPhone，才需要先发 BLE Continuity 广播把 iPhone 的 AWDL/mDNS 接收服务唤醒。
2. **BLE 是唤醒/意图与联系人匹配层，不是数据传输通道，也不是本项目 Receiver 方向 UI 出现的唯一开关。** opendrop-rs 的 luftlift Receiver 不发送 BLE 唤醒广播，仍能接收 iPhone 主动发送的文件；其 mDNS 注释按其经验说 Apple 设备只在共享面板打开时公告，而它持续公告以便发送方选择。espDrop 后续实机又证明：主动发送正确的 BLE 唤醒广播，可以让共享面板关闭但处于接收态的 iPhone 也公布接收服务（§2.2）。
3. **AWDL 的时间是分槽的。** S3 只支持 2.4 GHz，不能跟随 Apple 对端跳到 5 GHz 信道（如 44、149），只能在对方信道序列中的 channel-6 可用性窗口收发。一个窗口约 65.536 ms，16 槽整轮约 1.048 s。错过当前窗口通常要等约 0.9–1.0 s 的下一个 channel-6 窗口，这会直接撞上 iPhone 的握手/RST 时间边界。
4. **“驱动返回 ESP_OK”只代表提交成功，不代表空口送达。** 本项目最终 flight 即时空口提交实验 13/13 `outside_window=1` 且驱动成功，但 iPhone 未 ACK、未继续 HTTP；静默/诊断日志里同类现象则是在窗口外等待下一窗口后与 RST 同轮。
5. **应用层协议已经打通，可靠性问题主要是调度与并发结构问题。** 匿名实验已实机完成 `/Discover 200`、完整 `/Ask` 与 `/Upload`、DVZip/CPIO 解码、SHA-256 校验和 USB Chrome 下载。反复失败集中在“某个连接迟迟不交 ClientHello/HTTP 请求”与“服务器最终 flight 跨窗”，不是缺少 `/Discover` 字段或 `/Ask` 响应的应收字段。
6. **R6 的瓶颈至少有两类，应分开治理：** ① 单线程阻塞式 `accept → TLS 握手 → HTTP` 造成的队头阻塞（HOL）；② 固定 channel 6 + RSA-2048/多帧服务器 flight 的窗口竞态。日志降噪只是降低放大项，未触及以上两个结构。

---

## 2. 角色、状态与发现方式

### 2.1 iPhone 作为发送方（本项目 Receiver 主目标）

```text
iPhone 用户：文件/照片 → 共享 → AirDrop → 选择接收端 → 发送
```

- 用户打开 AirDrop 共享面板时，iPhone 进入 AWDL 发送态并主动发现附近接收端。
- 参考实现 luftlift 的 Receiver 运行 `mdns-sd` 公告 `_airdrop._tcp.local`、端口 8771；注释写明“Apple 设备只在共享面板打开时公告；我们在 receive 期间持续公告”（`research/repos/opendrop-rs/crates/luftlift-rs/src/mdns.rs:1-4`, `27-44`, `207-209`）。
- 本项目 2026-12-18 的分层诊断实机确认：iPhone 在 `_airdrop._tcp.local` 查询的 Known-Answer 中回传本机实例，随后查询本机实例 TXT/SRV/AAAA，并向本机 AWDL 链路本地地址的 8771 端口发 SYN（`docs/protocol-research.md:21-23`）。
- 该角色下，S3 的 Receiver **不需要**先用自己的 BLE 广播去唤醒 iPhone；iPhone 已经因用户打开共享面板而处于发送发现态。S3 需要的是：AWDL 链路同步存在、在对方能收的时隙正确公告/应答 mDNS、TCP 监听可达、TLS/HTTP 及时完成。

### 2.2 iPhone 作为接收方（本项目 Sender 分支）

- 用户可以把 iPhone 置于「所有人（10 分钟）」的接收态，或者打开 AirDrop 面板。espDrop 的实机记录：在 iPhone 解锁亮屏、Everyone 模式且共享面板关闭时，S3 侧发出 Continuity BLE 唤醒广播，iPhone 约 12.8 s 后发布完整的 `_airdrop._tcp` 接收端记录（`research/repos/espDrop/docs/ble-discovery.md:19-28`）。
- espDrop 记录 iPhone 必须唤醒亮屏；同一台锁屏 iPhone 即使收到 BLE 也不会出现在 macOS 的 AirDrop 发送列表（同文件 `59-66`）。
- luftlift 也明确：`Sending to an idle iPhone isn't supported`，因为它不发 BLE 唤醒（见 `research/repos/opendrop-rs/opendrop-patch/README.md` 与项目既有研究）。
- 本项目 Sender 实机：20 s BLE 唤醒 → AWDL mDNS 查询阶梯拿齐唯一 Receiver（端口 8770、`flags=111611`、host 为临时 UUID `.local`、AAAA 为 AWDL 链路本地地址）→ 绑定本机 AWDL 地址连接 → TLS 1.2 → 同连接 `/Ask 200` → `/Upload 200`，69 B `hello.png` 两次送达（`docs/protocol-research.md:53-57`）。

### 2.3 BLE AirDrop 广播的精确负载

- espDrop：legacy、非可连接 Apple 厂商广播，Continuity type `0x05`，18 字节 AirDrop 记录，版本 `1`，四个 short hashes（Everyone 唤醒实验里四个都是 0）。（`research/repos/espDrop/docs/ble-discovery.md:19-28`）
- NekoDrop `beacon.rs` 的 `payload()`：Company ID `0x004C`，厂商数据前缀 `05 12`（type 5、长度 18），随后 18 字节为 8 个 0、版本 `0x01`、8 字节哈希（未知身份时随机生成）、尾随 `0x00`。`GAP = 2.5 s`：先 stop 制造真正的静默间隔，再 start 形成上升沿；发送端获取 beacon 时也会 `repulse`。
- **理论判断：** Contacts Only 下这些哈希用于对端与联系人匹配；Everyone 下零哈希可唤醒正确配置的 iPhone。BLE 广播不是“设备名”，也不能单独证明对方是可用 AirDrop 接收端。接收端/发送端都应把它作为触发或匹配线索，而不是数据面。

---

## 3. AWDL 链路层：为什么时序是硬约束

### 3.1 链路建立与帧类型

OWL 是 MobiCom 2018 AWDL 逆向研究的开源实现。论文摘要给出核心模型：每个 AWDL 节点公告一个 **Availability Window（AW）序列**，表示它何时可通信；节点选举 master 来同步这些序列；AW 之外可离开 channel 去连 AP 或省电（Stute et al., arXiv:1808.03156）。

espDrop 在本板/目标 iPhone 上的实机记录补充了当前 Apple 固件的细节：

- 目标 iPhone 在 channel 6 上发 AWDL action 帧：BSSID `00:25:00:ff:94:73`，Apple OUI `00:17:f2`，action type 8；PSF 与 MIF 同时出现（`research/repos/espDrop/docs/awdl.md:134-154`）。
- 一个 live MIF 的同步参数观测为：AW period 16 TU、presence mode 4、action frame period 110 TU、master channel 6；MIF 内还有 election v1/v2 与 16 槽 channel sequence（同上 `148-154`）。
- OWL 初始同步同样为 `aw_period=16 TU`、`presence_mode=4`，扩展可用区间（EAW）为 `16 × 4 = 64 TU = 65.536 ms`；信道序列长度 16（`research/repos/owl/src/sync.c:23-31`, `src/channel.h:25-31`）。
- 本项目 `awdl_next_channel_window_us()` 使用对端公告的 `aw_period_tu × presence_mode × AWDL_TU_US` 计算下一个指定信道的窗口，并在 `awdl_link.c:224-256` 实现；echo 任务只调度 channel 6，且加 `WINDOW_GUARD_US=4000` 保护（`awdl_echo.c:35-38`, `886-907`）。这解释了本项目实机中关键事件约每隔 0.9–1.0 s 才有一次可用 channel-6 窗口。
- espDrop 记录一个 live iPhone 的 channel sequence 为 `44,44,44,0,0,0,0,0,6,44,44,0,0,0,0,0`（`docs/awdl.md:245-263`）。ESP32-S3 是 2.4 GHz 芯片，只能停/发在 channel 6，无法跟对方去 44/149；因此它的有效机会只是对方 16 槽序列中值为 6 的槽。若对端序列中只有少数槽是 channel 6，连续两次机会间隔就近 1 秒。
- **纠正旧假设：** espDrop 实机发现，如果 ESP 在对外宣称的 MIF 里把自己写成“全 channel 6 序列”，只在本机调度时使用对端序列，Apple 对端会拒绝；必须把观察到的对端原始 channel sequence 保留并放回自己对外公告的 MIF 相应位置，才完成 iPhone→ESP 的双向 IPv6 验证（`docs/awdl.md:245-265`）。这是链路兼容性事实，不等于 R6 当前失败原因，但属于必须遵守的协议细节。
- 本项目也实现了 OWL 的 unicast 数据封装：`awdl_netif.c:271-298` 把 lwIP Ethernet 帧转为 AWDL 数据帧（Apple SNAP OUI `00:17:f2`），仅由 echo 任务在同步窗口内 flush。驱动只允许非 QoS 数据帧；QoS、加密帧等不在 `esp_wifi_80211_tx()` 支持范围（`docs/protocol-research.md:9-11`）。

### 3.2 可用性窗口、ACK 与“发送成功”的边界

- AWDL 数据帧仍是 IEEE 802.11 帧；unicast 需要空口接收与 ACK，重传由 Wi-Fi 驱动/TCP 各自承担。OWL 的调度器 `schedule.c:43-46` 明确区分 multicast EAW（slot 0 或 10），NekoDrop `mdns.rs` 注释也写明“AWDL drops multicast sent outside the right slot, so one announcement is not enough”。这意味着**mDNS 组播公告不能随意在任何时刻发**；在错误时隙发出的组播可能被对端直接忽略。
- 对 unicast，`schedule.c:57-79` 的 `awdl_can_send_unicast_in()` 同时检查和 peer 是否同信道、是否接近 slot 边界 guard；这比本项目目前“每次在 echo 任务中预定的同步窗口里 flush 队列”要完整。OWL 的 channel hop 模型能跟到 44/149；ESP32-S3 只能等 channel 6，因此单位时间可用窗口更少。
- **统一序号与驱动返回值：** 本项目已把 Wi-Fi/AWDL 发送序号统一到 `awdl_txseq`；驱动返回 `ESP_OK` 仅说明 `esp_wifi_80211_tx()` 接受帧。R6 最终 flight 即时空口实验 13/13 全部 `outside_window=1`、driver OK，却没有任何客户端 ACK/HTTP 进展（`CHANGELOG.md:3-8`；`docs/r6-handshake-concurrency-evaluation.md:11`）。这说明需要区分“提交成功”“实际在窗口内出帧”“iPhone 收到并 ACK”三个层级。
- **仍属推断的部分：** 本轮没有抓到 iPhone 侧 pcap，不能把每次失败严格拆成“802.11 没收到帧”还是“收到了但在 TCP/TLS 状态机丢弃/超时”。但“可用窗口约束 + 驱动返回值不等于空口送达”足以解释为何窗口外立即发送和跨窗等待都不可靠。

---

## 4. DNS-SD / mDNS 发现细节

### 4.1 服务与记录结构

所有参考实现都围绕以下名字和记录（项目既有实机也一致）：

```text
服务类型: _airdrop._tcp.local
接收端实例: <instance>._airdrop._tcp.local
主机名: <host>.local
记录:
  PTR  _airdrop._tcp.local -> <instance>._airdrop._tcp.local
  SRV  <instance>._airdrop._tcp.local -> <host>.local, port
  TXT  <instance>._airdrop._tcp.local -> "flags=<decimal>"
  AAAA <host>.local -> <AWDL link-local IPv6>
  可选 NSEC <host>.local -> 声明只有 AAAA、无 A（NekoDrop）
传输: AWDL 上 IPv6 组播 ff02::fb:5353（UDP）
```

精确差异表：

| 实现 | 实例 / host / 端口 | TXT flags | 记录 TTL | 公告/刷新策略 | 证据 |
|---|---|---|---|---|---|
| 本项目 S3 Receiver（R6） | 固定实例 `f85b1b920e78`；host `s3bridge`；端口 8771 | `136`（`0x88`） | 全部 120 s（`airdrop_advert.c:8`, `185`） | 每次 `echo_task` 同步到 peer channel-6 窗口时发一次公告（`awdl_echo.c:930-975`）；查询应答由 `mdns_responder_task` 立即发送（`518-548`） | 本仓库源码与 R6 实机 |
| luftlift Receiver | 实例 `<name>-<pid>`；host `<name>`；端口 8771 | `0x88=136`，注释明确：`0x08` MIXED_TYPES、`0x80` DISCOVER_MAYBE；缺 `0x80` 时 iOS 可能不展示接收端 | A/SRV 120 s；PTR/TXT 4500 s | 每 10 s 重新 `register` 刷新，避免 120 s TTL 到期后在发送方列表消失 | `research/repos/opendrop-rs/crates/luftlift-rs/src/mdns.rs:19-44`, `27-44`, `130-171` |
| NekoDrop Receiver | 随机 6 字节 hex 实例；host `<id>.local`；端口 8771（默认，端口被占可换备用） | `0x3fb=1019`（多于经典 `0x88`；额外 bit 语义该文件未注释） | PTR/TXT 4500 s；SRV/AAAA/NSEC 120 s | 每 2 s 主动公告；对 QU 查询先单播回答，并限 100 ms 最小间隔；同时支持组播回答 | 远端 `receiver.rs` 的 `DEFAULT_PORT`/`DEFAULT_FLAGS`/`Receiving::start`；`mdns.rs` 的 `ANNOUNCE_PERIOD`/`TTL_SERVICE`/`TTL_HOST`/`Service::response`/`MIN_REPLY_GAP` |
| iPhone Receiver（S3 Sender 实测） | 临时实例如 `0023b1678c26`；host 为临时 UUID `.local`；端口 8770 | `111611`（`0x1b3fb`） | 抓包曾见 PTR TTL 4500、TXT 4500、SRV 4500、AAAA 14 等，随记录不同 | Apple 设备只在共享面板/接收服务活跃时公告 | `docs/protocol-research.md:23`, `53-57` |

### 4.2 由此得到的推论

1. **Receiver 端口不是硬编码协议常量，而是由 SRV 公布。** 本项目的 S3/Receiver 与 luftlift 用 8771；iPhone 自己的 Receiver 实测公布 8770。Sender 必须解析 SRV；本项目 Receiver 用 8771 已被 iPhone Sender 接受并发起 TCP，因此 8771 对这个角色是正确的兼容选择。
2. **`flags=136` 已足以进入 iPhone Sender 的发现流程。** 本项目在 R6 之前和 R6 中都看到 iPhone 对本机 12 位实例做缓存、TXT/SRV/AAAA 查询、向 8771 发 SYN、完成 Discover/Ask/Upload。NekoDrop 用 `0x3fb` 是事实，但没有证据表明缺少额外位就是 R6 握手失败的根因；这属于待单变量验证的发现层因素，不应与 TLS 时序混改。
3. **实例稳定性影响缓存。** 随机实例每次重启更换会与 iPhone mDNS 缓存中的旧实例冲突：本项目随机实例轮次中 iPhone 持续查询旧实例 `e74d…`，新实例 `12e0…` 未被查询；改固定实例后能继续走通（`CHANGELOG.md:55-68`；`docs/protocol-research.md:27`）。NekoDrop README 提到的社区修正也把稳定 AWDL 地址/修正缓存列为核心（`github.com/paynehe3023/nekodrop-airdrop-fixes`）。因此测试中固定实例、固定主机是合理控制变量。
4. **持续刷新与 TTL 是发现稳定性的设计点。** 参考实现普遍 PTR/TXT TTL 4500 s、host 记录 120 s，并每 2–10 s 重复公告；本项目所有记录 TTL 均为 120 s，且只在 echo 同步任务里公告。若 iPhone 某次广播/应答刚好落在错误时隙未收到，本项目的公告频率是否足够、TTL 是否更短，需要用抓包与日志联合验证，不能直接断定是唯一根因。
5. **本项目 `mdns_responder_task` 立即发送查询响应，没有显式等下一个 AWDL 窗口。** 对 QU 单播，iPhone 可能仍停在 channel 6 当前窗口内接收，但若查询处理跨过窗口边界，立即发送的响应能否到达并不确定；而组播应答在错误时隙可能被丢弃（OWL/NekoDrop 注释）。这是一个具体的代码级假设，下一步应通过时间戳对照而非直接改逻辑。

---

## 5. 应用层流程：iPhone 作为发送方 → 本项目 Receiver

以下把本项目实机观察与参考源码合流，标注“本项目观察”和“参考实现行为”。

### 5.1 连接建立与 TLS 1.2

- iPhone 通过 mDNS 得到 S3 的链路本地 IPv6 与 SRV 端口 8771 后，发起 TCP。早期 M4 观察到一个实例解析后出现大量 SYN/重试（46 个 SYN、13 个源端口），说明 iPhone 会并行/多次试连；本项目 `listener_task` 只按顺序 `accept`（`airdrop_tls.c:1296-1344`），所有后续连接都排在已 accept 的连接后面。
- TLS 结果：本项目实机握手成功时记录 `TLSv1.2 / TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384`；RSA-2048 自签实验证书 `CN=s3bridge-lab-invalid`；服务器不验证客户端证书（`airdrop_tls.c:1183-1214`，`VERIFY_NONE`）。OpenDrop/luftlift 同样在 Everyone 模式下使用临时自签证书、`with_no_client_auth()`（`luftlift-rs/src/tls.rs:21-43`）。
- espDrop 在 Sender 方向使用 mbedTLS 客户端发送自签客户端证书并接受 iPhone 的自签证书；它也记录 TLS 1.2 ECDHE-RSA-AES256-GCM-SHA384、握手飞跨 AWDL 窗口时 6 s 控制超时但 12 s 探针成功（`research/repos/espDrop/docs/awdl.md:81-89`）。这从另一方向证实：**TLS flight 跨窗是 AWDL 上的普遍现象，不是本项目独有**。
- 本项目服务器握手记录序列：mbedTLS 生成 ServerHello(96)+Certificate(约 939)+ServerKeyExchange(338)+ServerHelloDone(9)=约 1382 B 的初始 flight；客户端回 ClientKeyExchange 等；服务器再发 CCS(6)+加密 Finished(约 45) 共 51 B 记录。失败摘要 `last_tx=16:338,16:9,14:6,16:45` 显示 mbedTLS 确实生成了最终 flight，但空口约 911–1008 ms 后才发出（`docs/r6-handshake-concurrency-evaluation.md:38-46`；`docs/r6-handshake-concurrency-evaluation.md:11`）。最终 flight 的迟到比“没有生成”更符合证据。
- **初始 flight 被分窗**（E5 的 `SPLIT_FLIGHT`：每个窗口最多先发 2 帧）曾提高某些轮成功率，但代价是增加往返轮次；R6 的普通 BATCH `flush_tx` 一次窗口最多 10 帧，受 `TLS_SAFE`/队列限制。本项目当前配置为静默基线：`FINAL_FLIGHT_IMMEDIATE` 未设，trace 关闭、失败摘要开启。

### 5.2 `/Discover`

- **请求**：`POST /Discover HTTP/1.1`，实测头包含 `User-Agent: AirDrop/1.0`、`Connection: close`（本项目 iPhone Sender 抓包）、`Transfer-Encoding: chunked`，请求体可为空/二进制 plist；现代 iOS 对 `/Discover`、`/Ask` 多用 chunked 而无 Content-Length（`docs/protocol-research.md:29`；`research/repos/opendrop-rs/opendrop-patch/README.md:11-17`）。
- **处理要求**：必须先读完整 HTTP 头并解码 chunked body；只收到 99 B 头就回 200/关闭会导致客户端 RST，本项目早期即如此，后来先完成 chunked 解码才回复（`docs/protocol-research.md:30`, `37-38`）。
- **响应**：本项目返回 200，binary plist，字段：
  - `ReceiverMediaCapabilities`：Data，内容 `{"Version": 1}`（luftlift 同样用该 JSON 字节串；`plist_impl.rs:66-84`）
  - `ReceiverComputerName`
  - `ReceiverModelName`
  - 可选 `ReceiverRecordData`
  - 本项目 Content-Type 为 `application/octet-stream`、`Connection: close`、Content-Length 158 B（`airdrop_tls.c:1110-1119`，R6 日志）；luftlift 用 `application/x-apple-plist`（`handlers.rs:57-63`）。两者都被 iPhone 接受过，说明 Content-Type 不是当前失败点。
- **参考扩展**：NekoDrop 会返回 `StatusCode`（联系人等场景 100/200）并支持更大的 Apple PFMediaCapabilities v3 JSON；luftlift 只返回三字段+可选记录也实机可用。这些属于媒体转码/联系人扩展，不是匿名文件接收的最小必需集。
- **响应后**：本项目回复后关闭该 TLS 连接；iPhone Sender 在实机里会在新连接继续 `/Ask`（R6 同轮 conn3=`/Discover`, conn4=`/Ask`, conn5=`/Upload`）。luftlift 则支持同一连接 keep-alive 循环处理请求；NekoDrop 同样在连接循环里读下一个请求。

### 5.3 `/Ask`

- **请求**：`POST /Ask HTTP/1.1`，通常 chunked binary plist。本项目 E13 读取到完整 4419 B wire → 4406 B decoded body，plist valid，随后回 200。
- **字段（参考 espDrop Sender 的 iPhone Receiver 形状，不等于 iPhone Sender 必带字段）**：
  - `TransferID: {id: UUID}`（espDrop 的形状）
  - `TransferType: {files: {}}` 或 `{links: {}}`
  - `SenderID`、`BundleID`、`SenderComputerName`、`SenderModelName`
  - `Files: [{FileName, FileType, FileSize, FileBomPath, FileIsDirectory, ...}]`
  - `Items`、`ConvertMediaFormats`、可选 `FileIcon`（预览数据）
  - 依据：`research/repos/espDrop/docs/airdrop-protocol.md:54-71`; `research/repos/espDrop/docs/send-flow.md:46-58`, `81-109`; NekoDrop `sender.rs::ask_body`。
- **真实 iPhone Sender 的差异**：luftlift 的 `parse_ask_request()` 明确把所有字段设为可选，注释说真实 iOS sender 的 `/Ask` 甚至可能不带 `TransferID`；它只读取存在的字段、不因缺字段拒绝（`plist_impl.rs:99-140`）。NekoDrop `handle_ask` 的 `TransferID` 允许是 `{id: ...}` 字典或字符串，缺失时生成请求内部 key。因此 Receiver 不应把 espDrop Sender 的字段形状当作 iOS Sender 的硬性校验规则。
- **本项目实现**：`serve_http()` 识别 `/Ask` 后直接回 200 binary plist `{ReceiverComputerName, ReceiverModelName}`（111 B），不要求用户确认、不解析/绑定 TransferID（匿名自动接受实验 profile）。`airdrop_tls.c:1082-1165`；README/计划说明自动接受是原型策略。
- **同意与连接生命周期**：
  - 原生 UI 需要等待用户同意。NekoDrop `handle_ask` 在等待用户接受期间持续读取 socket，若 sender 在 `/Ask` 后断开则报告 `ask_abandoned`；同意则发 200，拒绝 401 并关闭（`receiver.rs::handle_ask`）。
  - espDrop 的 Sender 实机在 iPhone Receiver 上观察到：`/Ask` 后用户接受才返回 200 plist（含 IDS session、pseudonym、push token 等），随后同一连接用**同一个 TransferID** 发 `/Upload`。
  - **连接拓扑随方向/profile 不同**：espDrop 文档记录匿名 native Mac→iPhone 发送把 `/Upload` 作为同一 HTTP 连接里的 HTTP/1 stream 2；但反向的 iPhone→Mac 匿名发送则对 `/Upload` 新建了独立 TCP/TLS flow（`research/repos/espDrop/docs/airdrop-protocol.md:83-98`）。本项目 iPhone Sender→S3 Receiver 的 R6 也观察到 `/Upload` 在新连接上（conn5）。所以 Receiver 不能假设只有一个连接、也不能假设 Upload 一定复用 Ask 连接；应同时支持“同连接 keep-alive”与“新连接”，并把“刚接受的 Ask”与会话状态关联起来。
- **NekoDrop 观察**：部分 iPhone Sender 在 `/Ask` 后关闭/重置连接，随后才在另一连接 `/Upload`；其 `engine.rs` 注释与 `receiver.rs` 结束处处理该情况。本项目 R6 成功轮未复现关闭，但属于需要兼容的行为。

### 5.4 `/Upload`

- **请求头**：本项目真实 iPhone 发送 `POST /Upload`、`Content-Type: application/x-dvzip`、`Transfer-Encoding: chunked`；可带 `Expect: 100-continue`。完整样本 E14e 5894 B wire；R6 紧凑模式记录 `wire=5906 → body=5893`。
- **100-continue**：如果 `Expect: 100-continue`，服务器必须在读 body 前立即发送 `HTTP/1.1 100 Continue` 并 flush；否则发送端可能等 100、服务器等 body 而死锁。luftlift `server.rs:214-229` 特别注释必须 flush TLS 缓冲；本项目 `serve_upload()` 在 `airdrop_tls.c:658-665` 实现了相同顺序；NekoDrop `receiver.rs::handle_upload` 同理。
- **`application/x-dvzip` 格式**：一系列 `[u32 big-endian block_len][zlib stream]`，逐块解压并顺序拼接，得到内部 ODC CPIO 归档（magic 字符 `070707`）。`research/repos/opendrop-rs/crates/luftlift-rs/src/dvzip.rs:6-56`；`opendrop-patch/README.md:23-28`。espDrop Sender 还使用长度最高位 `0x80000000` 标记 stored 块；其文档说真实 iPhone 同时接受 zlib-compressed 与 stored dvzip（`espDrop/docs/send-flow.md:128-166`）。luftlift 的简单解码器不显式处理高位存储标记；本项目 E15 解码器支持 stored/zlib（`docs/protocol-research.md:55`）。
- **ODC CPIO 细节**：固定 76 字节 ASCII-octal 头，无对齐填充；真实 Apple 归档开头有 `.` 目录条目（mode `040755`），然后是 `.webfile`/主文件，可能带 AppleDouble `._name` sidecar；最后 `TRAILER!!!`。目录项不能当文件保存。`research/repos/opendrop-rs/crates/luftlift-rs/src/cpio.rs:7-25`, `68-117`；`handlers.rs:243-294` 的真实 iPhone 形状回归测试。
- **本项目处理**：E15/R6 采用低层 `tinfl_decompress`（32 KiB 字典环）逐块输出→增量 ODC CPIO parser→sink；存储路径忽略 `._*` sidecar，按声明长度擦写 raw `storage` 分区起始槽，写时算 SHA-256，结束后回读校验长度/哈希一致才发 Upload 200（`docs/architecture.md:16`, `20`）。E14e 用 5894 B 真实样本证明旧 64 KiB 固定缓冲无法容纳 66,560 B CPIO，改用流式后走通。R6 状态日志 `AIRDROP-UPLOAD-BODY wire=5906 body=5893`、`STORAGE-FILE readback=ok`、`AIRDROP-UPLOAD-STORAGE-OK`、`tls=1 status=0`。
- **响应**：读取完整 chunked body 的终止零块（及 trailer）并完成解码/校验后，才发送 200 空 body 并关闭。R6 成功后 iPhone 显示发送成功。NekoDrop 还观察到“某个 iPhone 在归档已完整时未发送末尾 0-length chunk 就关闭连接”的宽容场景（`http.rs` 顶部注释、`receiver.rs::stream_upload` 的 `ended` 分支）；本项目 `serve_upload()` 当前要求 `UPLOAD_CHUNK_DONE`，对没有终止块的发送端会报错（`airdrop_tls.c:620-627`, `765-769`）。这对当前已成功的 iPhone 不构成故障，但属于跨版本兼容风险，需保留为理论项。
- **终止与内存**：R6 上传关闭后通过 Chrome/curl 从 USB NCM HTTP 下载 65,536 B 并校验哈希一致，重启仍可读——这证明应用层 `/Upload` 与持久化/下载链路已工作；但仍不能证明可靠取消/重试（`curl` 限速时设备已把 64 KiB 全部交给传输缓冲并记录成功），也不能证明大文件/多文件。

### 5.5 Receiver 方向完整时序图（含本项目观察的拓扑）

```text
iPhone (Sender, share sheet open)                 ESP32-S3 Receiver (AWDL + TLS listen)
        │                                                  │
        │ BLE AirDrop adv (intent)                         │ announce _airdrop._tcp in ch6 window
        │ AWDL sync / PSF/MIF                              │
        │──── mDNS PTR/QU/TXT/SRV/AAAA queries ───────────►│ (peer ch6 slots only)
        │◄─── PTR/SRV/TXT/AAAA answers ────────────────────│
        │                                                  │
        │──── TCP SYN → 8771 ─────────────────────────────►│ accept (目前单线程)
        │◄─── SYN-ACK ─────────────────────────────────────│
        │──── ClientHello ────────────────────────────────►│ mbedTLS 握手
        │◄─── ServerHello, Certificate, SKE, SHD ──────────│ (分帧/可跨窗)
        │──── CKE, CCS, Finished ─────────────────────────►│
        │◄─── CCS, Finished ───────────────────────────────│ (必须当前窗口内送出，否则等 0.9–1 s)
        │──── POST /Discover (chunked) ────────────────────►│ (conn3 in R6)
        │◄─── 200 binary plist ────────────────────────────│ Connection: close
        │                                                  │
        │──── [新] TCP/TLS + POST /Ask (chunked plist) ────►│ (conn4 in R6)；自动接受 200
        │◄─── 200 {ReceiverComputerName, ReceiverModelName}│
        │                                                  │
        │──── [新] TCP/TLS + POST /Upload x-dvzip chunked ─►│ (conn5 in R6)
        │     Expect: 100-continue?                        │── 100 Continue (若请求)
        │──── archive bytes (chunked) ────────────────────►│ tinfl→CPIO→storage，回读校验
        │◄─── 200 empty, close ────────────────────────────│ 仅在成功校验后
```

（注：同一 Sender 在同一连接复用的变体也被 luftlift/NekoDrop/原生 Mac 证据支持；Receiver 必须兼容二者。）

---

## 6. Sender 分支：S3 向 iPhone 发送的完整交互（独立成果）

这条路径不是 R6 的阻塞项，但理解它有助于分清方向差异。

1. **条件**：目标 iPhone 解锁亮屏、AirDrop 接收态设为「所有人（10 分钟）」；可关闭共享面板。Everyone 下无需 short hash 匹配。
2. **BLE 唤醒**：S3 以 Apple company `0x004c`、Continuity `0x05/0x12`、版本 1、零哈希广播；espDrop 的实机在约 12.8 s 后看到 iPhone 公布 `_airdrop._tcp` 完整 endpoint；NekoDrop 也实现 stop/start 上升沿与可选 standby，并在收到文件或传输中暂停广播以让出射频。
3. **mDNS 发现阶梯**：S3 在 AWDL 同步窗口发 PTR 查询（首个/部分用 QU 请求单播应答），按缺失记录追问 SRV/TXT/AAAA，收集唯一完整 peer。本项目 Sender 实机成功日志显示实例 `0023b1678c26._airdrop._tcp.local`、端口 8770、`flags=111611`、目标 host 为临时 UUID `.local`、AAAA 为 iPhone AWDL 地址。
4. **TCP/TLS 客户端**：S3 绑定本机 AWDL link-local 地址并带 scope 连接 iPhone；mbedTLS 客户端做 TLS 1.2，Everyone 实验不验证服务端证书、不发/不要求 IPKI。实机 TCP 4.76 s、TLS 6.86 s，两次成功。
5. **`/Ask`**：espDrop 第一请求在新建 TLS 连接上的 `/Ask`；成功实机 iPhone 弹出原生提示，用户接受后返回 200 binary plist（含 Receiver 名称、IDS session、pseudonym、push token）；本项目的 Sender 只判断 200 并取所需。`/Discover` 在 Sender 路径不是强制：espDrop 状态机说“若接收端 flags 要求则 `/Discover`”，其成功 `/Ask` 路径跳过 `/Discover`；本项目 Sender 也直接 `/Ask` 并成功。不能把 `/Discover` 当作所有 Sender 的强制前缀。
6. **`/Upload`**：用同一 `TransferID`；espDrop 和本项目 Sender 在已接受的同一 TLS 连接上继续 `/Upload`；匿名 iPhone→Mac 的反向 control 则新开了 Upload flow（见 §5.3）。`hello.png` 69 B 两次成功；espDrop 另外用 stored dvzip + 大 JPEG 的 host relay 验证 61,444 payload 字节。未见支持拒绝/取消、重试、多接收端/大文件流式的通用实现。

---

## 7. 本项目 R6 的失败与协议理论的对应

### 7.1 已可排除或降级为放大项的解释

| 假说 | 证据 | 判断 |
|---|---|---|
| “没实现 `/Discover`/`/Ask` 或字段不对” | E13–E15/R6 实机均走到 Discover 200、Ask plist valid、Ask 200、独立连接 Upload；R6 端到端成功轮用户确认发送成功并经 USB 下载校验 | **排除为主因**（字段形状不是当前阻塞项） |
| “窗口外立即提交最终 flight，只需统一序号即可” | `FINAL_FLIGHT_IMMEDIATE` 在统一序号下 13/13 `outside_window=1`、driver OK；无 iPhone ACK/HTTP，16 条 TLS 全失败，0 Discover/Ask/UI | **已证伪**（且方案已移出基础 defaults） |
| “只是逐帧 UART 日志拖慢” | 静默帧日志候选三轮：TX/FAST/RX 日志 0，但仍 Ask/Upload 0、UI 0/3，仅前两轮共 7 次 Discover 200 | **不是充分修复**；是放大项/干扰项 |
| “随机实例只是小问题” | 随机实例轮 iPhone 查询旧实例、不查新实例；固定实例后可连通 | 是**发现层缓存干扰**；固定实例是当前稳定基线 |
| “只缩短超时就能修” | 固定实例成功轮 `SYN→TLS_UP` 仍有 3.3–4.26 s；单连接被无 ClientHello 占住时其他 SYN 等待 | 只缩超时可能误杀慢成功，不能解决问题根因 |
| “ECDSA 改证书就能解决全部” | 证据表明最终 flight 已生成且常跨窗；RSA 签名/记录大小可能放大耗时（旧 trace RSA 约 493 ms），但没有单变量实机证据证明它是唯一主因；且 ECDSA 接受性未验证 | **未证实，暂列后续单独变量** |

### 7.2 证据最强的结构性原因

**A. 单线程阻塞式连接处理导致队头阻塞（HOL）。**

- 本项目 `listener_task` 每 `accept()` 一个连接就同步 `handle_connection()`，内部阻塞式跑完整 mbedTLS 握手、`/Discover` 或 `/Ask` 或 `/Upload`、最后才 `close()` 并接受下一个（`airdrop_tls.c:1167-1344`）。连接预算 64 个，但同一时刻只有一个在服务。
- R6 固定实例 r2 实测：port53098 的 SYN 后无 ClientHello，单线程 TLS 处理占住直到约 10 s 后 `-26624`；期间 port53099 已在 lwIP 完成自动 SYN-ACK，ClientHello 也已到达，但服务器到旧连接释放后才开始处理，延迟约 4.22 s（`docs/r6-handshake-concurrency-evaluation.md:15-20`）。
- 失败摘要中 `tx=rx=0` 或 `tx=4/1382` 的连接就是应用层还没把数据交给 mbedTLS，或客户端不再继续；它们占位时后续连接无法前进。
- 对照：luftlift 的 `serve_forever()` 对每个 TCP 连接 `thread::spawn`，线程内可循环处理多个请求（`server.rs:140-189`, `210-260`）；NekoDrop 每个 accept 后 `tokio::spawn(serve_tls)`，也是每连接独立任务并可多请求循环（`receiver.rs::start`, `serve_tls`）。PC 资源与 ESP32-S3 不同，**不能直接照搬线程/任务数**，但“等待一个连接时不能阻止其它连接前进”是协议/交互层面的事实需求。

**B. 最终服务器 flight 跨过 channel-6 可用性窗口，与 iPhone 约 1 s 的等待竞速。**

- 诊断轮 7 次 `TLS_UP` 后 HTTP 失败，全部 `tx=6/1433 rx=9/1622`、`last_tx=16:338,16:9,14:6,16:45`；说明 mbedTLS 已发送 CCS/Finished，但服务器 AWDL 数据帧（eth80/119 B 或 raw）实际到约 911–1008 ms 后才出帧，然后 `http_wait` 以 `-80 received=0` 结束，多个连接与客户端 RST 同轮（`docs/r6-handshake-concurrency-evaluation.md:38-46`）。
- E5 成功链中 SKE/SHD 在下一窗口发出（3.514→4.566 s，约 1.052 s）；客户端 CKE 4.621 s 后，服务器 CCS/Finished 在 5.615 s 才发出（约 0.86–1.04 s 后），客户端有时已不再等待（`docs/protocol-research.md:49-51`）。
- 这与 AWDL 模型完全一致：固定 channel 6 的 S3 只有对端序列中的 channel-6 窗口可用；生成最终 flight 若在窗口结束后完成加密/入队，或在 RTS 前窗口内未及发出，就需等整轮 16 槽（约 1.048 s）的下一次机会，超过 iPhone 的握手容忍。
- 本轮的统一序号即时提交只测试了“窗口外是否可强发”，得到阴性；它并没有验证“让最终 flight 落在同一个可用窗口内”或“减少握手往返/时间”是否可行。后者才是理论指向的方向，但仍需单变量设计。
- espDrop 作为 Sender 也遇过 AWDL 握手跨窗（6 s 控制超时、12 s 成功；`docs/awdl.md:81-89`）；PC 上的 OWL/NekoDrop 能跳 44/149 并持续调度，S3 不能跳，因此不能拿“PC 上跑通了 HTTP”推断 ESP32 时间预算充足。

**C. 单连接阻塞 + 跨窗二者互相放大。** 一个无进展连接挡住后面的握手；够幸运抢到窗口的前一个连接又可能在最终 flight 丢窗。固定实例三轮中 1/3 完整成功、失败形态同时存在这两类，R6 静默/诊断/最终 flight 实验也都同时观察到“占位连接”和“跨窗最终 flight”。这解释了为什么单点日志优化或单点发送策略都未达到三次连续。

### 7.3 发现层与资源层的次要/待验证因素

- **mDNS 公告时机与应答调度**：参考实现反复公告、区分 TTL、组播仅合适 EAW；本项目公告在 echo 窗口内、立即应答在窗口外。它可能解释 UI 出现时延和部分轮次无 Discover/Ask，但现有日志没有把每个 mDNS 响应与 iPhone 查询/可用窗口逐包对齐，**仍属待验证的次要机制**。
- **TLS flags/加密算法/证书选择**：`0x88` 已被 iPhone 接受，NekoDrop 用 `0x3fb` 可能对应更多现代能力（未逐位证实）；ECDSA 是否会被该 iOS 接受、握手记录是否显著缩短未验证。与并发/窗口分开测量。
- **内存与工作区**：R6 紧凑模式 24 KiB encoded body + 32 KiB 字典=57,344 B；完整 64 KiB+32 KiB 需要 98,304 B，活跃期最大连续块不足时触发压缩上限。它限制大文件，但 R6 单文件 64 KiB 已成功，不能当作握手失败主因。后续大文件需重新设计边收边解压/流式存储与传输缓冲，并与原定“无完整文件落盘”约束一并决策。
- **可靠取消**：E15/R6 将整个主文件落盘至 raw Flash；R6 限速 curl 取消时设备已把 64 KiB 全部交给传输缓冲并记录成功。因此现有日志只证明客户端中断后重试完整，不证明服务器识别“应用层取消”并清理中间状态；`/Upload` 读超时与中断清理路径仍需设计和验证。
- **Apple 身份/Contacts Only**：Everyone 实验不校验证书，不伪造 Apple 身份；Contacts Only 使用 iCloud 派生的 2048-bit RSA AirDrop 身份、BLE short hash、长期 hash、证书与接收端记录（`espDrop/docs/airdrop-protocol.md:100-115`）。本项目 Sender/Receiver 都未实现，不能把 Everyone 通过写成 Contacts Only 兼容。

---

## 8. 从理论导出的下一步（先设计，不烧录）

### 8.1 立即策略

- **冻结实机实验**：在用户明确确认前，不烧录新候选、不再相加变量。
- **完成协议基线文档化与对照**：本文 + 既有 `docs/open-source-airdrop-research.md` / `docs/protocol-research.md` 形成静态基线；后续所有实机实验必须先给出基于源码的假设、唯一变量、预期日志指纹和失败回退条件。
- **不做没有判据的修改**：例如不因 NekoDrop 用 `0x3fb` 就直接改 `flags`；不因某个开源项目用 ECDSA/多线程就直接照搬到 S3。

### 8.2 无需硬件即可推进的理论/主机工作

1. **把本文状态机固化为主机测试 fixtures**：覆盖 `/Discover` `/Ask` 的 chunked 多分片、`Expect: 100-continue` 与 flush、Upload 多 zlib block/ODC CPIO、同连接 keep-alive 与新建连接 Upload、`/Ask` 等待期间 sender 断开、已完整归档但无终止 chunk 的兼容策略。测试仅使用合成或仓库已保留的样本，不改固件。
2. **设计有界并发状态机（先纸面+主机原型）**：目标是“等待一个连接时其它 ClientHello/HTTP 仍能推进”，而非盲目增加线程。先评估：2 槽非阻塞 `mbedtls_ssl_context` 是否可行、共享只读 `mbedtls_ssl_config`/cert/key 的线程/重入约束、每槽 BIO/socket/缓冲内存、与 Upload 单活动写锁的协调；若内存不允许，评估“无进展连接让出/回收”机制。此方向在 `docs/r6-handshake-concurrency-evaluation.md` 已列为方案 B/D，尚未实现；首版细化见 [R6 有界握手并发与窗口调度设计](r6-bounded-concurrency-design.md)。
3. **设计窗口内完成关键 flight 的调度实验**：先基于 E1–E6、R6 日志与 OWL 调度模型画出每个连接的事件时间线，明确“完成 crypto→入队→实际出帧”各耗时。可研究的单变量包括（每次仅一个，且先做可回退设计）：
   - 更早触发/减少握手往返的选项（例如仅在已有证据支持时评估 ECDSA 作为单独变量；需先确认 iOS Everyone 接受性）；
   - 合理限制每窗口并发发送的帧类型/顺序，让最终 CCS/Finished 在窗口余量内优先于非关键日志/填充；
   - 对关键握手阶段的有界调度策略（例如按端口的 hold 状态隔离）——但不得重走已被否定的窗口外即时提交。
4. **把可观测性做成低开销判据**：保留失败摘要与关键里程碑，不恢复热路径逐行 UART；可在主机侧定义按连接/窗口的时间戳插桩方案，用于下一次经批准的实验，不靠单次 UI 现象宣称因果。

### 8.3 何时才允许下一次实机

只有同时满足：

- 有明确的源码/理论依据和唯一改动点；
- 主机 `ctest`/新增 fixtures 通过，且三种相关构建均编译通过；
- 固化对照环境（固定实例、同一 iPhone/位置、固定接收态、相同日志级别）；
- 预注册判据，例如连续 3 次冷启动中完整 Discover/Ask/Upload、各阶段失败分类、UI 出现、三次传输哈希一致；若只测握手阶段则不以“某轮看到 UI”作为通过；
- 用户明确确认烧录，并保留一键回退到当前静默基线镜像与记录。

最终目标仍按原验收：三次连续同一 64 KiB 文件原生 AirDrop 经 USB 到 Windows 的端到端完整性、取消后清理与重试、服务离线有界 RAM，以及整文件暂存取舍的明确决策。当前 R6 仅一轮成功，M4 未按最终口径完整通过，M5–M7 未通过。

---

## 9. 未解问题与需要保留的边界

1. **iPhone Sender 精确计时与 ACK 责任层**：本项目没有 iPhone 侧 pcap；具体每次 RST 是握手超时、应用层超时、AP/PSK 规则还是 TCP 重传导致，需外部抓包或更多记录；不能把 1 s 当作所有 iOS 版本的固定常量。
2. **S3 上共享 TLS config 与并发真实内存**：mbedTLS 4.1.1 共享只读 config/cert/key 是否可在 2 槽状态机安全复用、运行期堆峰值与连续块下限，尚未实测；不能先写“支持并发”再撞内存。
3. **mDNS 时隙与 TTL 的因果**：`0x88` vs `0x3fb`、TTL 120 vs 4500、每窗口公告 vs 每 2 s/10 s 公告，哪个影响 UI 出现及 Discover 成功率，尚无本项目单变量数据；属于后续独立实验。
4. **证书算法**：ECDSA-P256 自签是否被目标 iOS Everyone 接受、相对 RSA-2048 对跨窗的改善幅度；旧 trace 的 RSA 约 493 ms 是旧镜像测量，不能与 R6 当前未 trace 的数字等价。
5. **跨版本连接/分块差异**：NekoDrop 报告的 `/Ask` 后关闭连接、完整归档无终止 chunk，以及 `x-cpio` 兼容分支，需留作协议矩阵；本项目目标 iPhone 实测路径只覆盖特定 iOS 26.x profile。
6. **Sender 的范围**：两次 69 B 成功只证明 Everyone 匿名最小单文件；53 KB（或 espDrop host relay 61 KB）等外部结果不自动等于本项目固件已支持；大文件自适应压缩/多文件/取消/重试/多接收端仍未完成。
7. **NekoDrop 的定位**：它是 2026-12 仍然活跃的 Windows + 自研/OWL 用户态网卡实现，可提供现代 iOS 协议行为与工程修正线索；它不是 ESP32-S3，依赖 PC 驱动、channel hop、多线程/大内存，不能将其吞吐、并发或 Contacts Only 能力当作 S3 的能力证据。

---

## 10. 参考链接（外部）

- Apple Platform Security：AirDrop security — https://support.apple.com/guide/security/airdrop-security-sec2261183f4/web
- Stute et al., *One Billion Apples' Secret Sauce: Recipe for the Apple Wireless Direct Link Ad hoc Protocol*, arXiv:1808.03156 — https://arxiv.org/abs/1808.03156
- OWL — https://github.com/seemoo-lab/owl
- espDrop — https://github.com/Krydix/espDrop
- opendrop-rs（含 luftlift/opendrop-patch）— https://github.com/seemoo-lab/opendrop-rs
- OpenDrop — https://github.com/seemoo-lab/opendrop
- NekoDrop — https://github.com/zheznanohana/nekodrop
- NekoDrop 社区修正线索 — https://github.com/paynehe3023/nekodrop-airdrop-fixes

（内部证据：[实验日志](experiment-log.md)、[实机验证矩阵](awdl-validation.md)、[协议研究](protocol-research.md)、[开源实现对照](open-source-airdrop-research.md)、[R6 握手失败与并发评估](r6-handshake-concurrency-evaluation.md)、[R6 有界握手并发设计](r6-bounded-concurrency-design.md)、[变更记录](../CHANGELOG.md)。）
