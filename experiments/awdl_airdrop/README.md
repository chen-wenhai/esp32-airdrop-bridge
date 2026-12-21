# M4 AirDrop 发现实验（M4-A 服务发现接受性已实测；后续 M4-B 实验轮次仅间歇观察到原生 UI，当前最终固件待复验）

目标：让目标 iPhone 的原生 AirDrop 面板列出 ESP32-S3。本目录是 2026-12-18 的发现实验：**M4-A/H1 已由分层诊断实机确认**——iPhone 在 Known-Answer 中回传本机 PTR（TTL 120）、继续查询本机实例 SRV/TXT/AAAA，并向 8771 发起 TCP SYN；**本配置不含 TCP/TLS 服务端，M4-B/H2 的阶段进展由独立的 [awdl_airdrop_tls](../awdl_airdrop_tls/README.md) 实验取得**。后续 M4-B 实验轮次中，用户此前确认第二轮与最终轮采集时原生 UI 出现过 `s3bridge`，但最新补充第三轮（仅增加随机实例）没有出现、最终轮之后各轮也未再出现；阳性与阴性均对应较早实验固件变体，当前 HEAD 最终固件尚未复验 UI，因此 M4-C/H3 与 M4 尚未按当前最终固件通过。不要把公告发送或 SYN 到达等同于 AirDrop 应用层通信成功。

> 2026-12-18 诊断轮口径（历史记录）：本实验覆盖底层 AWDL/IPv6、mDNS/DNS-SD 与 BLE 广播；**本配置的 AirDrop 接收端 TCP/TLS/Discover 应用层尚未建立**。诊断轮已排除“iOS 未接受 mDNS 服务记录”的早期假设，定位首个缺口是 AWDL 上没有 TCP 监听/SYN-ACK；后续 M4-B 实验已补上 TCP/TLS 与入站 `/Discover`，并出现两次用户 UI 观察，见下文与 [M4-B 实验说明](../awdl_airdrop_tls/README.md)。按 [实机验证矩阵](../../docs/awdl-validation.md) 的 M4-A/B/C 分别取证。

## 固件行为

基于已通过的 `awdl_echo` 窗口调度和 `awdl_link` MIF 构造，额外启用：

1. `CONFIG_BRIDGE_AIRDROP_ADVERTISE`：每组窗口在 MIF 后发送一次 AWDL 承载的 IPv6/UDP mDNS 公告（DNS 239 字节，802.11 帧 327 字节），并在收到针对本机的 mDNS 查询时由独立 `mdns_responder` 任务经 4 深度队列应答。`airdrop_advert` 完整解析问题与 Known-Answer/PTR/SRV/TXT/AAAA 记录（含压缩名），按查询类型掩码构造应答；PTR 查询答 PTR + 附加 SRV/TXT/AAAA，SRV/TXT/AAAA/ANY 查询将对应记录放入 answer 段，其余为 additional。支持标准组播/QU 应答和 RFC 6762 旧式单播（源端口非 5353：复制事务 ID、回显问题、TTL=10、清除 cache-flush），并修复最小 37 字节 DNS PTR 查询（45 字节 UDP 数据报）被旧阈值丢弃的问题。
2. MIF 内嵌 AirDrop 服务响应 TLV：PTR/SRV/TXT（`_airdrop._tcp.local`、服务实例 `f85b1b920e78`、目标主机 `s3bridge`、Advertised port `8771`）。
3. `CONFIG_BRIDGE_BLE_AIRDROP`：NimBLE 非连接旧式 BLE 广播，22 字节 Apple manufacturer data（company `0x004c`、Continuity type `0x05`、version 1、四个零短哈希），限时 120 秒。
4. 诊断日志：`AWDL-MDNS-RX/Q/RR/QUERY/REPLY` 记录来源、问题、Known-Answer、完整 AirDrop 记录与应答结果；`AWDL-TCP-RX` 只读记录发往本机链路本地地址的 TCP 段（尤其目的端口 8771），不生成 SYN-ACK。`AWDL-MDNS-SUMMARY` 在达到组数上限时输出统计。

mDNS 公告内容：`f85b1b920e78._airdrop._tcp.local` PTR（answer），SRV 指向 `s3bridge.local:8771`、TXT `flags=136`、AAAA 为本机链路本地地址 `fe80::fa5b:1bff:fe92:0e78`（三条 additional，SRV/TXT/AAAA cache-flush）。服务 ID 由 STA MAC `f8:5b:1b:92:0e:78` 生成。

## 构建与烧录

使用 ESP-IDF v6.1.1，在已激活环境的 PowerShell 中从仓库根目录运行。当前同时启用 BLE 的版本用 `awdl_airdrop_ble` 构建目录：

```powershell
$py = "D:\Espressif\v6.1.1\tools\python\v6.1.1\venv\Scripts\python.exe"
$idf = "D:\Espressif\v6.1.1\esp-idf\tools\idf.py"
$args = '-B', 'build/esp32s3/awdl_airdrop_ble', '-DIDF_TARGET=esp32s3',
        '-DSDKCONFIG=build/esp32s3/awdl_airdrop_ble/sdkconfig',
        '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;../experiments/awdl_airdrop/sdkconfig.defaults'
Push-Location firmware
& $py $idf @args build
& $py $idf @args -p COM4 flash
Pop-Location
```

`experiments/awdl_airdrop/sdkconfig.defaults` 固定：AWDL_ECHO 模式、信道 6、500 组探测（诊断轮覆盖约 5 分钟发现窗口）、广告主机 `s3bridge`、端口 8771、BLE 广播 120,000 ms、NimBLE 1 连接、软件共存。`sdkconfig.defaults` 指 `firmware/sdkconfig.defaults`。修改默认组数后需删除生成的 `build/esp32s3/awdl_airdrop_ble/sdkconfig` 再构建才能让新默认值生效。

## 关键日志

- `ble_airdrop: advertising Apple AirDrop Everyone profile for 120000 ms: mfg_len=22 company=004c type=05 version=1 hashes=zero`
- `awdl_echo: AirDrop advertiser active host=s3bridge.local port=8771 flags=136 service_id=f85b1b920e78`
- `AWDL-ADVERT-TX group=... dns=239 frame=327 driver=ESP_OK host=s3bridge port=8771 flags=136`
- `AWDL-MDNS-QUERY wanted=1 unicast=0 from=ea:93:60:95:eb:b3`
- `AWDL-MDNS-RX kind=query ... qd=... an=...`、`AWDL-MDNS-Q name=... type=... class=... qu=... match=...`、`AWDL-MDNS-RR section=... owner=... type=... ttl=... data/port/text=...`
- `AWDL-MDNS-QUERY wanted=1 unicast=... legacy=... mask=0x... queued=1 dropped=0 queries=...`
- `AWDL-MDNS-REPLY unicast=0 legacy=0 txid=0x0000 mask=0x1 dns=239 frame=327 driver=ESP_OK queries=... responses=... failures=0 dropped=0`
- `AWDL-TCP-RX src_port=... dst_port=8771 flags=0xc2 seq=... ack=0 bytes=0 from=... tcp=... syn=... to_port=...`（仅入站观测，当前固件无监听）
- `AWDL-ECHO-TX ... mif=387(ESP_OK)` 表示 MIF 已带内嵌 AirDrop 服务 TLV（无广告时 292 字节）。

## 2026-12-18 实测结果

- 目标 iPhone `ea:93:60:95:eb:b3` 保持 AirDrop 面板亮屏前台并靠近开发板，多轮复位采集；Echo Reply 正常（例如 75、57 个），说明 AWDL 收发仍可用。
- Wi-Fi-only 带 MIF 内嵌服务与 mDNS：iPhone 发来多次针对 `_airdrop._tcp.local` 的查询；发现并修复 `awdl_echo` 任务栈溢出（5,120 → 10,240 字节）后稳定完成 80 组。加入高频 `mdns_responder` 后又发现并修复 `pdMS_TO_TICKS(1)==0` 导致的忙等/任务看门狗，改为 `vTaskDelay(1)`。
- 最终 BLE + mDNS + MIF 稳定运行 90 秒：BLE 广播启动成功；80/80 广告帧 `ESP_OK`；目标 iPhone 的 11 次 mDNS 查询被识别，产生 9 次应答（同 tick 到达的查询合并应答），每次应答在 0–20 ms 内、驱动 `ESP_OK`；57 个 Echo Reply；无复位、无栈溢出、无看门狗。可用堆最低 176,688 B、最大内部连续块 139,264 B（BLE 启用后内存明显降低）。
- **用户确认 iPhone 原生 AirDrop 面板始终未出现 `s3bridge`、AirDrop Code 或其他设备提示。M4 未通过。**（该句为当时首轮诊断记录；后续较早 M4-B 实验固件第二轮与最终轮采集时用户观察到 `s3bridge`，但第三轮及之后未再出现；当前默认 BATCH `0xd7c70` 有效复验 run11 与 IMMEDIATE `0xd7c80` run13 均未完成 TLS/未显示，见 M4-B 实验说明。）

### 分层诊断轮（当天稍晚，`m4a_run2_phone.log`、`m4a_run3_tcp.log`）

- 构建：ESP-IDF v6.1.1 `awdl_airdrop_ble` 零告警，镜像 1,037,232 B（0xfd3b0）、应用分区余 49%，COM5 烧录哈希校验通过；7 项主机测试全部通过（含新增压缩名、截断/循环指针、Known-Answer、定向应答、旧式单播、最小 UDP 查询提取测试）。
- **M4-A 达成**：iPhone `ea:93:60:95:eb:b3` 在多轮 PTR 查询的 Known-Answer 中回传本机 `f85b1b920e78._airdrop._tcp.local` PTR（自 +40.571 s 起 TTL 120），并直接查询本机实例 TXT 两次（+41.611 s、+42.651 s）；另一轮 +87.521 s 查询本机实例 SRV 与 `s3bridge.local` AAAA。该证据证明 iPhone 收到、解析、缓存并继续解析本机记录，不仅是驱动发送成功。mDNS 解析 malformed=0、队列 dropped=0；6 个匹配查询均 `driver=ESP_OK`。
- **M4-B 断点**：诊断轮 +39.461 s 至 +110.771 s 收到 iPhone 对 8771 的 **46 个 TCP SYN**（13 个源端口，首包 flags 0xc2、重试 0x02），全部到达本机接收路径。没有 AWDL TCP 监听，因此无 SYN-ACK，也无 TLS ClientHello、`/Discover`、HTTP 或 `/Upload`。采集窗口内 101 个 Echo Reply、无复位/看门狗/解析错误。
- **真实 iPhone 对照**：同轮 iPhone 自身发出 `957afbe2b208._airdrop._tcp.local`，TXT `flags=111611`、TTL 4500、端口 8770、目标 UUID `.local`、附加 NSEC(type 47)，并通告 `_services._dns-sd._udp.local PTR -> _airdrop._tcp.local`。本机匿名基线 `flags=136/8771/TTL120` 已被当前 iPhone 接受用于后续解析与 TCP 尝试，但 flags/端口/TTL 与 UI 展示的关系未知，不能把本轮视为所有 iOS 版本的兼容性结论。
- 该诊断轮当时用户仍未在原生 AirDrop 面板看到 S3，M4-C/H3 当时未通过；该句为当时记录，后续较早 M4-B 实验固件第二轮与最终轮采集时观察到 `s3bridge`，但第三轮与之后未再出现；当前默认 BATCH `0xd7c70` run11 与 IMMEDIATE `0xd7c80` run13 有效复验均未完成 TLS/未显示，GATED 待本轮匹配重测。BLE 可见性/角色仍未独立验证，但本轮 iOS 的 mDNS 接收、后续解析与 TCP 尝试证据不依赖 BLE 结论。完整时间线见 [实验日志](../../docs/experiment-log.md)。

## 待定位方向

- 已由本轮证据解决：iOS 是否收到/解析本机 PTR 及后续记录、本机 mDNS 应答是否进入 iPhone 缓存、是否会出现 SRV/TXT/AAAA 后续请求、iOS 是否尝试连接广告的 8771 端口。答案均为是。
- **本配置之后的进展**：独立 [awdl_airdrop_tls](../awdl_airdrop_tls/README.md) 实验已加入 `awdl_netif` 与 `airdrop_protocol`，在较早实验固件实机打通 8771 TCP 三次握手、自签 TLS 1.2 与入站 `POST /Discover HTTP/1.1`（`User-Agent: AirDrop/1.0`、chunked）明文请求；该配置本身仍仅用于 M4-A 发现诊断，不含 TCP/TLS 服务端。后续 M4-B 实验轮次中，用户此前确认第二轮与最终轮采集时原生 UI 出现过 `s3bridge`：第二轮 `m4b_run2_fast.log` 无新 TLS/HTTP 完成（固定实例、低延迟直发 + `TCP_NODELAY`），最终轮 `m4b_run4_scheduled.log` 使用随机实例、改回同步窗口批量发送并完成 TLS 1.2 + 入站 `/Discover`（旧版提前 200/RST）。但补充第三轮（`m4b_run3_fast.log`，只增加随机实例、仍为低延迟直发，未完成 TLS）没有出现，最终轮之后的 run5–run8（加入 chunked 解码、门控发送实验、回退批量发送及启动检查）也没有再出现。**当前 HEAD 默认 BATCH `0xd7c70` 与 IMMEDIATE `0xd7c80` 已烧录并有效复验（run11/run13）：目标 iPhone 可达 mDNS/TCP，但均 0 次完成 TLS、0 HTTP，用户未看到 `s3bridge`；GATED 尚无本轮匹配重测；板卡已恢复默认 BATCH**。当前待闭环点首先是排查当前固件 TLS 握手不稳定并补 GATED 匹配对照，用单变量证据区分随机实例、TX 时序、缓存与展示关系；M4 验收外的完整 200 响应、Apple 身份约束与文件接收另作后续。
- TLS 阶段需使用明确标注为实验用途、非 Apple 身份的自签证书（或每设备独立生成的测试证书），分别报告“TLS 会话建立”“HTTP `/Discover` 请求结构与响应”“Apple 身份验证结果”；自签 TLS 成功或不含 Apple 校验记录只说明传输层连通，不等于 Apple Discover 身份验证通过。
- 仍需实验区分：UI 展示的触发时点及其与 mDNS 记录、缓存、先前会话、TCP/TLS 或 Discover 交互的关系（第二轮无新 TLS 也显示，最终轮有 TLS + `/Discover`，但两轮均为较早实验变体）；BLE 角色/载荷是否影响展示；匿名 `flags=136` 还是当前真实接收者 `flags=111611`、4500/TTL、NSEC 记录组合才是 UI 必需；当前最终固件是否仍能显示；以及 iPhone 型号/iOS 构建号的记录。
- 可进一步核对：对 iPhone 查询的 Known-Answer 做抑制判断（当前仅解析和记录、仍会应答）；决定是否补充 IPv4 A 查询策略；评估查询应答与 AWDL Echo 调度共用信道 6 的时延（诊断轮部分 Echo 组出现 2–5 ms 迟到，首轮 SYN 与多行 ESP_LOGI 同时出现，后续需压缩回调日志以降低干扰）。
