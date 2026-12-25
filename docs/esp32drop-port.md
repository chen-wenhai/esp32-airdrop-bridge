# ESP32Drop 机制研究与 R6 复刻记录

**参考上游：** [s-iwaki-d/ESP32Drop](https://github.com/s-iwaki-d/ESP32Drop)，固定于提交
`92bdc1221924ca522f3ccbebbd9353612ce5b2d7`（2026-09-07，0BSD）。
**本地只读解包：** `.ref/ESP32Drop-main/`（`.ref/` 已被 `.gitignore` 排除）。
**完整研究记录：** `.ref/reports/radio.md`（无线/BLE/AWDL/mDNS）、`.ref/reports/airdrop.md`（TLS/HTTP/协议）、`.ref/reports/gap.md`（与本仓库逐项差距）。

## 1. 结论：上游快且稳的不是单点，而是四层一致

### 1.1 接收端完全没有 BLE

ESP32Drop 的接收构建不编译 BLE（`ESP32Drop.h:36-40`、`ad_cycle.cpp:232-244`）。
BLE 24 B 广播只用于 **ESP32 → Apple** 发送方向唤醒对方。对“iPhone → ESP32”的
接收方向，移植 BLE 是错误方向；本候选保持 `CONFIG_BT_ENABLED=n`。

### 1.2 AWDL：作为已有 Apple mesh 的 leaf，严格锁窗口

- 固定 2.4 GHz **信道 6**、100% 驻留监听；隐藏 AP 仅作为可发包的接口，
  60 s beacon interval，不提供普通 AP 服务（`awdl_port_esp32.cpp:2079-2113`）。
- 只接收 PSF，用 `awdl_gauge.h` 的网格约束 + `awdl_peer.h` 的全局 PLL 估计
  窗口相位；`awdl_elect.h` 选出真实 root；**从不发 PSF、不选自己、没有外部
  master 就不发**。自己只发广播 MIF 和 IPv6 DATA。
- AWC=1,048,576 µs，AW=16,384 µs；16 个 65,536 µs 槽；连续 ch6 run 头去
  1 ms、尾去 12 ms。MIF 锚定 `run_open + k*15 ms`，约 3.8 个/s
  （`awdl_tick.h:37-49,189-329`）。
- `awdl_cad`（core1 prio2）负责 election/MIF/数据 drain；`awdl_proc`（core1
  prio3）是帧路径；用户任务在 prio1，绝不能被高优先级用户任务饿死
  （`awdl_port_esp32.cpp:8-15,2298-2311`）。
- netif TX 是 16 帧队列，只在 `in_ch6_window_now()` 内逐帧检查 deadline
  后提交；`esp_wifi_80211_tx(..., true)` 使用驱动系统序号，raw TX 失败
  由 TX-done 回调按 AWDL 序号放回队首，最多重试 7 次
  （`awdl_port_esp32.cpp:1746-1796,1834-1927`）。
- RX 把 `for_us / sol_node / all_nodes` 的 IPv6 帧全部交给 lwIP（含
  ICMPv6/NDP），并在收到 `for_us` 时合成邻居发现刷新 ND6（500 ms 节流）；
  链接 MTU 设 1280（MSS≈1220），避免 1500 B raw 帧被驱动拒绝
  （`awdl_port_esp32.cpp:814-885,911-980,2003-2049`）。

### 1.3 mDNS 与 MIF 的分工

- **没有周期组播 mDNS 公告**。只在 RX tap 听到合格查询时，由帧任务当场构造
  一份固定 12 RR 的 authoritative response：`_airdrop` PTR/SRV(8770)/TXT
  (`flags=1019`)/AAAA + host NSEC + instance NSEC + `_applicationServicePairing`
  与 `_appSvcPrePair` 各 PTR/SRV/TXT。L3 目的仍是 `ff02::fb:5353`，**L2 单播
  给查询者 MAC**，用 `awdl_tx_ip6_now()` 立即注入，不等 netif 队列
  （`ad_port_esp32.cpp:226-331,363-515`）。
- 上游记录：35 轮 mDNS 完全静默仍有 228 条 TCP、6 次 Upload。**候选列表
  主要由每条 MIF 内的 3 个 `service_response` TLV 建立**；TXT 必须是
  `flags=1019`，PTR/SRV/TXT 三个 TLV 长度分别为 24/43/33
  （`awdl_frame.h:29-34,167-216`）。
- mDNS 应答仍做 `ad_dnssd_asks_us` 精确匹配与 Known-Answer 抑制；解析失败
  时偏向回答，不能因过滤让设备静默不可见（`ad_dnssd.h:145-278`）。

### 1.4 TLS/HTTP：一个 EC 会话 + header-first 200

- 一个静态 `mbedtls_ssl_context` 只在初始化时 `ssl_setup`，每个被采用连接
  `mbedtls_ssl_session_reset()` 复用约 34 KiB I/O 缓冲；4 项 server session
  cache 供 sharingd 重试时 abbreviated handshake（`ad_port_esp32.cpp:700-799,791-795`）。
- 证书首选 **ECDSA P-256**（named curve prime256v1），RSA-2048 仅 fallback。
  原因：ECDSA 签名约 10–30 ms，RSA-2048 约 300 ms；服务器响应必须在一个
  ~52 ms ch6 窗口内完成并发出，RSA 签名跨窗后 iPhone 直接放弃。
- 监听器 `MAXC=12`：accept backlog 全部 drain 到 pending 表；`select` 100 ms
  tick，只对可读 fd 做 `MSG_PEEK`，采用 **最新出生且可读** 的 fd；active
  仅当静默 >1.2 s 且有更新候选时才被抢占；握手 deadline 15 s；握手成功后
  立即关闭其他 racing 连接，再进入同步 HTTP 阶段（`ad_port_esp32.cpp:1521-1747`）。
- `/Discover`、`/Ask` **只读完 HTTP 头就回 200**，不等 body：
  - Discover：发 200 + `Connection: close`，之后最多 400 ms 尽力 drain body，
    避免 close-with-unread 触发 RST 丢掉尚未发出的 200。
  - Ask：发 200 + `Connection: close`，不解析 body，持续读掉直到
    `select(listen_fd,0)` 可读（sharingd 已读 200 并新建 `/Upload`）或 EOF
    或 30 s cap；这是为了不把 ~129 KiB body 拖到 45 s ASK timeout。
  - 首次 HTTP 请求等待预算 10 s（`ad_serve.h:80-299`）。
- `/Upload` 上游在 PSRAM 里边收边解；我们已有 raw flash 流式存储，保留自己的
  `/Upload` 实现，不搬上游 6 MiB PSRAM 解码。

## 2. 对照我们旧 R6 的已证根因

| 根因 | 旧 R6 证据 | 上游对应 | 本候选处理 |
|---|---|---|---|
| HTTP 等完整 body 才回 200 | `serve_http` 只有 `header_bytes!=0 && body_complete` 才响应；日志中 99 B Discover 头后 iPhone -80，`resp_attempt=0` | 头到即回 200，随后 drain | **已改**：新 `serve_http_early.inc`，仅头部触发 |
| `/Ask` 也等 body 且 8 KiB 解码缓冲 | 旧代码解码整个 Ask body，真实 ~122–214 KiB 必失败 | 从不解析 Ask body，立即 200 后 drain 到 Upload 到达 | **已改** |
| RSA-2048 证书 | 旧日志协商 `TLS-ECDHE-RSA-...`；RSA 签名约 300 ms | ECDSA P-256 首选，session cache 4 | **已改**：换 EC 凭据 + cache4 |
| 无 session 复用、每连接重建 SSL | 每连接 `mbedtls_ssl_setup/free` | 单 ssl reset 复用缓冲 | **已改**（single-active 路径） |
| 单 active 抢占过激、pending 2 s 超时 | 任何可读 pending 都杀 active；2 s 静默直接 close；backlog 4 | 12 pending，仅静默>1.2 s 抢占，15 s 握手 deadline，成功后 cull | **已改**：select 循环对齐；backlog=12；lwIP fds 24 |
| SPLIT_FLIGHT 强制每窗最多 2 帧 + 500 ms hold | 握手常 tx=4/1382 后跨窗失败 | 整队单窗 drain | **已改**：新 overlay 关闭 SPLIT_FLIGHT 及两个子开关 |
| MIF `service_response` TXT 为空 | 旧 MIF TXT 仅 `{0}`，与 mDNS `flags=1019` 不一致；MIF 字段为旧语义 | 固定 PTR/SRV/TXT，TXT `flags=1019`，leaf/root/self-TSF/version 0x93 | **已改**：新增 `awdl_build_mif_frame_esp32drop()` 并在 R6 广告路径使用 |
| MIF 密度仅 ~1/s | 旧 echo 每 1.05 s 窗只发 1 个 MIF | 15 ms 网格约 3.8/s | **未改**：仍是下一阶段 P2 风险项 |
| 下行 ACK/SYN-ACK/TLS 帧要等下一窗开头 | 旧 echo 只在窗初 flush；窗口中途产生帧无唤醒；flush 在 MIF 前 | cadence 由 transmit/TX-done notify，MIF 后逐帧 drain | **部分**：关闭拆 flight 后整队可同窗发出；尚未加入窗口内 TX-done 唤醒/重试 |
| NDP/MTU/邻居刷新 | 旧 netif 仅喂 TCP；MTU1460→raw1500 | 全 IPv6 喂 lwIP + 合成 NS 刷新 ND6，MTU1280 | **未改**：下一阶段 P4 |
| mDNS 周期公告/批处理队列 | 旧 R6 仍有周期 advert、responder prio7 批量门控 | RX tap 内即时单播，无周期公告 | **未改**：当前候选保留旧 mDNS，MIF 已改为核心发现面 |

## 3. 本候选实际改动清单

1. `firmware/components/airdrop_protocol/serve_http_early.inc`（新增）：
   header-first `/Discover`/`/Ask` 200、Discover 400 ms drain、Ask 30 s/peer-waiting
   drain、首次 HTTP 10 s、保留 `/Upload` 流式路径。
2. `firmware/components/airdrop_protocol/airdrop_tls.c`：
   - 旧 `serve_http` 仅留在 `#if 0` 的历史块中（不再编译）；
   - single-active 路径：15 s 握手 deadline、32 KiB task stack、单 SSL context
     reset 复用、4 项 session cache、backlog 12、`tls_listener_backlog_fd` 供 Ask drain；
   - select racing listener：12 pending、100 ms select、MSG_PEEK、newest、
     active 静默 >1.2 s 才抢占、握手成功 cull 其余、计数日志（ACCEPT 不逐条打，
     ADOPT/PREEMPT/CULL/DEADLINE/PENDING-EVICT 才打）。
3. `firmware/components/airdrop_protocol/airdrop_http.{c,h}`：
   新增纯函数 `airdrop_http_classify_request()` / `airdrop_http_responds_before_body()`，
   供固件和主机测试共享；`tests/test_airdrop_http.c` 增加 99 B Discover 头、
   Ask 头、Upload、404 与边界测试。
4. `firmware/components/airdrop_protocol/certs/s3bridge_lab_{cert,key}.pem`：
   换成上游同款公开实验 ECDSA P-256 凭据（0BSD），说明见 certs/README.md。
5. `firmware/components/awdl_research/awdl_link.{c,h}`：
   新增 `awdl_build_mif_frame_esp32drop()`：按上游 `awdl_frame.h` 的 401 B
   布局输出 leaf election、root metric/counter、self TSF、TXT `flags=1019`、
   ht content 8、version `0x93/0x01`；SRV port 用我们的 `service->port`；
   seq_ctrl 用统一 TX 序号；仅填充 `remaining_aw_length`/`next_aw_seq`
   两个 live 字段。旧 `awdl_build_mif_frame[_service]()` 保留给历史测试。
6. `firmware/components/awdl_research/awdl_echo.c`：
   R6 广告路径改用新 MIF builder；其余 echo/mDNS 调度暂未改。
7. `experiments/usb_ncm/sdkconfig.usb_r6_esp32drop.defaults`（新增 overlay）：
   在 `sdkconfig.defaults + usb_airdrop_storage.defaults` 之后叠加：
   DUAL_SLOT + SINGLE_ACTIVE_PREEMPT + UI_LATENCY_PROBE + 既有 mDNS 扩展/批处理
   开关；`BRIDGE_AIRDROP_PORT=8770`（与上游 MIF/mDNS 一致）；关闭
   SPLIT_FLIGHT / IMMEDIATE_AFTER_FLIGHT / SAME_WINDOW_POST_FLIGHT；
   `LWIP_MAX_SOCKETS=24`、`LWIP_TCP_ACCEPTMBOX_SIZE=12`。

## 4. 构建与主机验证结果

- 主机 `ctest`：**20/20 通过**（包含新增 `esp32drop_header_first_routes` 与
  `test_mif_esp32drop_layout` 的 TLV 链、TXT flags、SRV port、leaf/root、
  self TSF、version 0x93、容量/非法 service 拒绝检查）。
- 固件候选：
  `firmware/build/esp32s3/usb_ncm_r6_esp32drop_candidate/s3_bridge_usb_ncm.bin`
  - 大小 **983,760 B**（0xF02D0），app 分区余量 52%
  - SHA-256 `4CC35B9434952FD6D1D88D6FE98CA17227611802BCDE5299606500C682FD876B`
  - 构建日志 `logs/r6_esp32drop_build.log`；实际 sdkconfig 确认
    `CONFIG_BRIDGE_AIRDROP_PORT=8770`、`SINGLE_ACTIVE_PREEMPT=y`、
    `LWIP_MAX_SOCKETS=24`、`LWIP_TCP_ACCEPTMBOX_SIZE=12`，SPLIT_FLIGHT 三个
    宏均未启用。
- **首轮实机已烧录并完成（2026-12-24）**：`logs/r6_esp32drop_flash.log`
  `Hash of data verified`；`logs/r6_esp32drop_boot8.log` 初始化正常，空闲
  heap=105,308/min=102,744/largest=63,488 B，无 panic/WDT。
- **90 s 实机轮 `logs/r6_esp32drop_round1.log`（1146 行）**：
  - 用户确认 **看到 `s3bridge` 并选中发送了文件**；
  - `AWDL-ECHO-TX` 新 MIF **401 B** 全部 `mif=401(ESP_OK)`；
  - 4 次 ADOPT / 4 次 `TLS-ECDHE-ECDSA-WITH-AES-256-GCM-SHA384` TLS_UP，
    **0 次握手失败/抢占/逐出**；
  - 2 次 `/Discover`：`AIRDROP-HTTP-200 ... early=1 headers=99 wire=99`，
    分别在 accept 后约 2.12 s（TLS_UP 1.19 s + 0.92 s 等待）和约 0.98 s
    （TLS_UP 0.90 s + headers→200 约 2 ms）；随后 `DISCOVER-DRAIN binned=3930`；
  - 1 次 `/Ask`：`AIRDROP-HTTP-200 ... early=1 headers=99`，随后
    `ASK-DRAIN binned=4419 why=eof ms=161`（本轮 Ask body 仅 4,419 B，读到 EOF）；
  - `/Upload` 连接 TLS_UP 后失败于
    `AIRDROP-UPLOAD-ALLOC-FAIL what=body requested=57344 free=100052 largest=53248`：
    旧代码把 24,576 B encoded body 与 32,768 B inflate dictionary 合并成
    57,344 B 连续块，当时最大连续块 53,248 B；未进入 STORAGE/下载。
  - 空闲 heap 105,296–106,964 B，min_heap 92,448 B；唯一 ALLOC-FAIL 为
    Upload 工作区，无 panic/WDT。
- **Upload 修复候选（已构建，用户选择先不烧录）**：
  `firmware/build/esp32s3/usb_ncm_r6_esp32drop_uploadfix_candidate/s3_bridge_usb_ncm.bin`
  - 大小 **983,792 B**（0xF02F0），SHA-256
    `8D8302C19AACC544596BA8D36F7B11B28E21D13F6A96C4E03609BF51F988A577`
  - `serve_upload()` 将 body 与 dict 拆为两个独立 `malloc`（24,576 B + 32,768 B），
    不再要求 57,344 B 连续块；构建日志 `logs/r6_esp32drop_uploadfix_build.log`。
  - 当前 COM4 板卡仍是首轮候选 `usb_ncm_r6_esp32drop_candidate`（983,760 B /
    `4CC35B94…FD876B`）。

### 4.1 后续两轮实机结果（2026-12-24）

**fastmdns 中间轮**（`usb_ncm_r6_esp32drop_fastmdns_candidate`，983,696 B）：
- mDNS responder 改为立即回复、同目标 50ms 内重复查询合并；echo_task 在等待旧
  peer 窗口时若收到新 peer 的 MIF 立即重算窗口。
- 首个 mDNS 查询→回复从 318.9 ms 降至 **2.55 ms**；首查询→首个 TCP accept 从
  3.14 s 降至 **2.08 s**。
- 但窗口内没有即时 TX drain 时，1.2 s 抢占杀掉了仍在等待下一窗的合法连接：
  conn1 preempt、conn2 TLS_UP 后未收到 HTTP 请求，conn3 才成功；首个 Discover200
  到首查询后 9.66 s。Upload 的 body/dict 两次 malloc 仍因最大连续块不足失败。

**txdrain 最终轮**（当前板卡 `usb_ncm_r6_esp32drop_txdrain_candidate`，984,208 B，
sha256 `B7CEC91D…D6E9C`，`logs/r6_esp32drop_txdrain_round1.log`）：
- 新增 `tx_drain_task`：echo_task 先发 MIF，再发布窗口可用截止
  `actual + window_len - 12 ms` 并通知；lwIP `driver_transmit` 入队即通知；drain
  任务在窗口内即时调用 `awdl_netif_flush_tx(...,16)`，不再等下一窗。
- Upload compact 工作区改回单块连续分配并把 encoded body 上限降为 **16 KiB**
  （16,384 + 32,768 = 49,152 B，小于实测最大块 51,200–53,248 B）。
- 结果：mDNS 回复 1.85 ms；**首个查询→首次 Discover200 = 4.2127 s**
  （查询 8.527847 s→accept 10.634357 s→TLS_UP 11.816446 s→首字节
  12.736513 s→200 响应 12.740518 s）；无抢占/握手失败/失败摘要。
- Ask 200 到达，`ASK-DRAIN binned=4419 why=eof ms=101`；但本轮 Ask TLS 握手
  8.74 s（异常偏长，无失败摘要，待查）。
- Upload：accept 25.5784→TLS_UP 26.3283（0.75 s）→首字节 26.3339→响应
  27.1390 s；`UPLOAD-BODY wire=5903 body=5890`；
  `STORAGE-FILE result=ok name="s3-bridge-demo.bin" bytes=65536 sha256=f0a3…d7033 readback=ok`；
  `STORAGE-META result=ok`；`AIRDROP-UPLOAD-STORAGE-OK files=2 bytes=65765`；
  `tls=1 status=0 reason=http_done`。
- USB HTTP 只读核对：`/api/airdrop` 返回 available=true/65536 B/同哈希；
  `/airdrop-download` HTTP 200 下载 65,536 B，SHA-256 与源完全一致。
- 用户确认：**“更快了，发送成功”**。本轮无 panic/WDT/ALLOC-FAIL；运行期
  min_heap=33,780 B，空闲 heap≈102 KB/largest≈55 KB；16 KiB compact body 上限
  小于此前24 KiB，较大真实文件仍需后续 PSRAM/更优流式方案。
- **三次独立冷启动稳定性轮（2026-12-24，同一 txdrain 候选）**：
  `logs/r6_esp32drop_stability_r1.log`、`r2.log`、`r3.log`，每轮 75 s，均由用户
  实际打开分享面板、选择 `s3bridge` 并发送测试文件。

| 轮次 | 首查询→Discover200 | accept→Discover200 | Ask accept→200 | Upload accept→响应 | 结果 |
|---|---:|---:|---:|---:|---|
| 1 | **1.324 s** | 1.058 s | 0.934 s | 1.416 s | Discover/Ask/Upload/存储/下载全通过；1 条副连接 234 ms 握手失败 |
| 2 | **2.331 s** | 1.265 s | 1.075 s | 0.707 s | 全通过，0 失败摘要 |
| 3 | **3.166 s** | 1.066 s | 1.073 s | 0.766 s | 全通过，0 失败摘要 |

- 三轮均为 `STORAGE-FILE result=ok bytes=65536 sha256=f0a3…d7033 readback=ok`、
  `STORAGE-META result=ok`、`AIRDROP-UPLOAD-STORAGE-OK`，无 panic/WDT/ALLOC-FAIL。
  第 3 轮后 USB `/api/airdrop` 与 `/airdrop-download` 再次核对：HTTP 200、65,536 B、
  SHA-256 一致。
- 首查询→Discover200 三轮 **1.32 / 2.33 / 3.17 s，全部 ≤5 s**；上一轮偶发 Ask 握手
  8.74 s 在本三轮的 `hs_ms` 为 **0.847 / 0.414 / 0.425 s**，未复现。Discover 的
  accept→200 约1.06–1.27 s（主要为一个窗口的 TLS/请求等待），首查询到 accept 的
  0.27–2.10 s 波动是总时延差异主要来源（iOS DNS-SD 步骤/用户操作时刻未打点）。
- 运行期 `min_heap` 分别约 **31.4 / 33.2 / 34.5 KB**，空闲 largest 约53–55 KB；
  compact encoded body 上限16 KiB，内存余量仍偏紧。当前 COM4 板卡为 txdrain 候选。

### 4.2 后续稳定性增强试验：组合与 NDP/MTU 单变量均退化，已回退 txdrain

- **组合候选 `usb_ncm_r6_esp32drop_txreliable_candidate`**（978,304 B，
  `985C6E4E…36B1`）：启用 AP隐藏接口+本机MAC+`en_sys_seq=true`、TX-done重试
  （7次/64槽）、NDP/MTU。启动正常（`TX probe AP mode local_mac=fa:5b:1b:92:0e:79`、
  `AWDL-TX-DONE-RETRY ready=1`），但首查询→首个有效Discover200 **13.85 s**，
  2次握手失败+1次抢占、Upload因 `largest=47,104 < 49,152` 分配失败；netif统计
  `radio_fail=7`（NDP导致lwIP组播TX被驱动拒绝）、`done_fail=53`、`retry_drop=42`。
  多变量同时引入，不能用于判断单一机制；按用户选择先回退 txdrain。
- **NDP/MTU 单变量候选 `usb_ncm_r6_esp32drop_ndp_candidate`**（984,960 B，
  `F4680F4F…F8E6`）：只启用 `NETIF_RX_NDP_MTU`（MTU/mtu6=1280、全部
  for_us/sol_node/all_nodes IPv6喂lwIP、500ms ND6刷新、组播TX本地丢弃）。
  启动正常；75 s实机 `logs/r6_esp32drop_ndp_round1.log` 仍退化：首查询
  27.812403→首个有效Discover200 37.451395=**9.64 s**；1次抢占+2条失败摘要，
  之后 Upload 成功落盘（65536/f0a3…d7033 readback=ok）。netif统计
  `mcast_drop=7 rx_inject=304 neighbor=1/29/0 tx_enq=110 radio_ok=110 radio_fail=0`，
  无panic/WDT/ALLOC-FAIL，min_heap=32,428 B。NDP单变量未显示收益且有退化迹象；
  单轮不能排除iPhone/环境波动，但当前不应启用。
- **已回退**：两次回退都重新烧录 `usb_ncm_r6_esp32drop_txdrain_candidate`
  （984,208 B / `B7CEC91D…D6E9C`）并 Hash verified；`logs/r6_txdrain_rollback2_boot8.log`
  启动显示 STA MAC `f8:5b:1b:92:0e:78`、`AWDL-TX-DRAIN ready=1`、无TX-DONE重试、
  heap101,056/min99,364/largest59,392 B，无panic。**当前 COM4 板卡为 txdrain。**
- **后续试验纪律**：先复测 txdrain 基线排除环境漂移；每次只开一个开关
  （例如仅 `TX_AP_SYSTEM_SEQ`，暂不开 retry/NDP；或仅 MTU1280 不喂 ND）；
  出现退化立即回退。大文件/PSRAM 按用户要求在前述稳定前不计划。
- **基线复测**：`logs/r6_txdrain_baseline_recheck.log` 再次 3 连接全成功、0失败摘要；
  Discover accept→200 1.0707s、Ask 1.0613s、Upload 1.4487s，STORAGE ok；
  用户操作查询33.572208→Discover200 35.682631=2.1104s；证明环境未漂移。
- **AP/system-seq 单开关**：修正AP下周期性组播公告后（候选977,040 B，
  `1CEBE495…3C15`）实机 `logs/r6_esp32drop_ap_round1.log` 仍退化：lwIP启动期组播TX
  被AP驱动拒绝（`radio_fail=7`、invalid frame control）；conn1握手失败+抢占；
  Discover accept→200 3.001s；Upload `ALLOC-FAIL requested49152 largest45056`
  （AP模式降低连续块）。无panic/WDT。结论：当前IDF驱动/组播/内存布局下不启用
  AP/system-seq；已再次回退 txdrain（`logs/r6_txdrain_rollback3_flash.log` /
  `_boot8.log`，STA MAC、TX-DRAIN ready、heap101,056/min97,916/largest59,392 B）。
  可选实验overlay仅保留作分析，不应烧录。

### 4.3 大文件里程碑：PSRAM 上传工作区 + 12 MiB storage（2026-12-24）

- 基线冻结提交 `302a976`。后续 overlay：
  `sdkconfig.usb_r6_psram.defaults`（SPIRAM Octal 80MHz、CAPS_ALLOC、内存测试）、
  `sdkconfig.usb_r6_psram_large.defaults`（12MiB storage分区表 +
  `MBEDTLS_SSL_IN_CONTENT_LEN=16384`）。
- **硬件**：`octal_psram vendor id 0x0d (AP)`、density64Mbit、`Found 8MB PSRAM device`、
  `Speed:80MHz`、`SPI SRAM memory test OK`；`psram total=8,388,608 free=8,385,432
  largest=8,257,536 B`。启用PSRAM后内部最大块从59,392降至51,200 B，因此上传工作区必须
  放PSRAM；启用16KiB TLS IN后内部最大块43,008 B。
- **代码改动**：`serve_upload()` 在 `CONFIG_SPIRAM` 下用
  `heap_caps_malloc(4MiB+32KiB, MALLOC_CAP_SPIRAM)`，失败回退内部compact；释放用
  `heap_caps_free`。`airdrop_storage.c` flash写/hash使用512B内部RAM bounce buffer。
  `TLS_STREAM_MAX_OUTPUT_BYTES` 8MiB；`TLS_UPLOAD_TIMEOUT_MS` 300s。
  `firmware/partitions_16mb_large.csv`：storage `0x200000..0xE00000` 12MiB，
  元数据偏移0xBFF000。
- **故障定位**：大文件首次 `status=-135`（PSA_ERROR_INVALID_ARGUMENT /
  MBEDTLS_ERR_SSL_BAD_INPUT_DATA），因为8KiB TLS IN装不下iPhone的16KiB记录；
  第二次收857KB后30s超时（约28KB/s）；分别通过IN=16384与300s超时修复。
- **实机成功**（`logs/r6_txdrain_psram_large_round4.log`，当前板卡
  `usb_ncm_r6_txdrain_psram_large_candidate` 997,584 B / `4773C75C…335C`）：
  - `AIRDROP-UPLOAD-WORKSPACE mode=psram body_limit=4194304 dict=32768`；
  - `UPLOAD-BODY wire=853819 body=853691`；Upload accept→响应34.136s；
  - `STORAGE-INIT size=12582912`、`STORAGE-FILE-START name="IMG_2604.JPG" declared=1016681`；
  - `STORAGE-FILE result=ok bytes=1016681 sha256=49a1d3ad…9155 readback=ok`；
    `STORAGE-META ok offset=0xBFF000`、`UPLOAD-STORAGE-OK files=2 bytes=1018376`；
  - USB `/api/airdrop` HTTP200 available=true；`/airdrop-download` HTTP200
    1,016,681 B / 2.41s，SHA-256 `49a1d3ad3b326f1c9f1854d8da3eb28f7ace45ac38a18edd9cca38c548829155` 一致；
  - 该轮有1条竞速副连接握手失败(-29312)，主链3条连接全成功；无抢占/panic/WDT/ALLOC-FAIL。
- **限制**：PSRAM encoded body 4MiB、streamed archive 8MiB、storage约12MiB；
  ~28KB/s；仍单文件/最近一次记录；无多文件列表/续传/取消；需继续用更大/不同真实文件
  验证并做多轮稳定性。

### 4.4 大文件低影响优化：控制缓冲移入 PSRAM（2026-12-24）

- 发现启用PSRAM+TLS16K后内部最大连续块由txdrain 59,392 B降至43,008 B；其中
  `request_buffer[16384]` 与 `decoded_body[8192]` 两个CPU缓冲常驻内部BSS。
- 在 `CONFIG_SPIRAM` 下将二者改为指针，于 `airdrop_tls_listener_start()` 用
  `heap_caps_malloc(..., MALLOC_CAP_SPIRAM)` 分配（失败回退内部堆），
  `sizeof(request_buffer)` 全部替换为 `TLS_REQUEST_BYTES`。
- 启动日志 `TLS-CONTROL-BUFFERS location=psram request=16384 decoded=8192`；
  `largest_internal_block` 恢复 **59,392 B**，空闲PSRAM free=8,360,848 B。
  Upload期间 `largest_internal=51,200 B`（旧版36,864–43,008 B）。
- 实机 `logs/r6_psram_opt_round1.log`：大文件仍成功，IMG_2604.JPG 1,016,681 B /
  sha256 49a1…9155 readback=ok，USB下载2.45s哈希一致；成功主连接
  `accept=23.530539→TLS_UP=24.668745→Discover200=24.720390`，
  **accept→200=1.1899s**，回到txdrain的1.06–1.27s水平。但本轮前两条竞速尝试失败
  （conn1被抢占/超时、conn2无HTTP），ADOPT=8/TLS_UP=6/HTTP200=4、1次抢占、3条失败
  摘要，导致首个成功Discover200相对首查询仍晚；残余波动转向iPhone竞速连接/窗口对齐。
- 当前候选997,904 B / `FB65F1B5…4946`。后续若要继续压早段时延，建议只调抢占阈值
  （1200ms→2500–3000ms）或关闭主动抢占做A/B，不再增加内部RAM占用。

### 4.5 抢占阈值 A/B：1200 → 3000 ms（2026-12-24）

- 新增 Kconfig `BRIDGE_AIRDROP_TLS_PREEMPT_SILENCE_MS`（默认1200），overlay
  `sdkconfig.usb_r6_psram_opt_preempt3s.defaults` 只改3000；候选
  `usb_ncm_r6_psram_preempt3s_candidate` 997,904 B / `64E30A2A…8BD5`。
- 三轮实机 `logs/r6_preempt3s_round1.log` / `round2.log` / `round3.log`：
  **PREEMPT=0/0/0，Discover/Ask/Upload/STORAGE 3/3成功**，无panic/WDT/ALLOC-FAIL；
  r1/r2失败摘要0，r3仅1条副连接 `-80`（非抢占）。
- 首查询→Discover200：**6.288 / 3.181 / 3.156 s**；成功主连接accept→200：
  3.147 / 2.125 / 2.115 s（r1首连握手2.194s+HTTP等待0.95s）。阈值消除了抢占误杀，
  但窗口对齐导致的首握手长时延仍存在；首成功Discover不在每轮都≤5s。
- 运行期内部最大块保持59,392 B，upload期间51,200–55,296 B，PSRAM工作区正常。
- 结论：保留3000ms候选（当前COM4）；下一瓶颈是窗口对齐/首握手，不是阈值。

### 4.6 方案二第一阶段：ESP32Drop 纯 C 时序核心移植与混合接管（2026-12-24）

- 上游 `awdl/core/*.h` 0BSD 原样置入 `firmware/components/awdl_research/esp32drop_core/`；
  新 `awdl_cadence.c/.h` 在PSRAM原始环收集RX action帧（带硬件 `rx_ctrl.timestamp`），
  单任务运行 `ga_on_frame`/`awdl_pll_feed`/`elect_choose`/`awdl_winstate_next`/
  `awdl_tick_step`。Kconfig `BRIDGE_AIRDROP_CADENCE_V2`，overlay
  `sdkconfig.usb_r6_psram_cadence2.defaults`。
- **Shadow 观测**（`logs/r6_cadence2_shadow_round1.log`）：75s内对可见peer锁定
  `gauge_locked=1/PLL locked=1`、`health=30`、`pll_n=39/pll_out=0`、
  `mask=0x0100 slot=8`、`tick_mif=76`、`late=1/served=20/21`；核心可运行。
- **纯 cadence**（`logs/r6_cadence2_tx_round1.log`）：旧任务停用、tick直接发MIF并drain，
  `Discover accept=27.546477→20028.529907`=**0.983s**，Ask2.061s、Upload0.709s、
  STORAGE OK；但停用旧echo_task后丢失周期mDNS公告，首查询→200约13.6s。恢复
  `out.do_announce`调用原公告后`round2.log`仍出现首连接-80失败、首成功到60.466s：
  核心锁定前无TX，纯cadence暂不可接受。
- **Hybrid fallback**：未锁定前保留旧echo/txdrain路径；核心 `gauge_locked &&
  pll_locked && selection && mask` 后旧路径停发，cadence直接发MIF/announce并按
  `out.drain_max/drain_until_us`逐帧drain。原始环移到PSRAM。
  - 仅PSF喂gauge（`hybrid_round1.log`）：端到端成功，但核心直到上传结束后才接管，
    首查询→200约10.5s，1条副连接-80；largest_internal boot47,104/upload36,864。
  - 稀疏PSF适配（`hybrid_round2.log`，当前板卡候选
    `usb_ncm_r6_cadence2_tx_candidate` **1,016,928B / `0ADAA84C…DF00`**）：本环境
    iPhone首几秒几乎只发MIF、PSF极稀疏；按上游注释MIF-vs-PSF偏置约-9µs，让MIF与
    PSF的有效sync参数都进gauge/PLL（其余常量不改）。20.47s target开始活动，26.8s
    `gauge_locked=1 health=21 pll_locked=1 pll_n=26 pll_out=0`、`mask=0x0100 slot=8`；
    旧路径发5组后cadence接管：`cadence_mif=118`、`drain=37/37`、`mif_err=0`。
  - **端到端结果**：ADOPT3/TLS_UP3/HTTP2002/UPLOAD-STORAGE-OK1，失败摘要0、抢占0、
    无panic/WDT/Guru/ALLOC-FAIL；首查询20.476413→Discover200 25.710991=**5.235s**；
    Discover accept21.541840→TLS_UP24.792004→20025.710991（旧路径，accept→200 4.169s）；
    Ask accept27.783968→20029.079596（1.296s，cadence接管后）；Upload accept29.211355→
    响应30.710002（1.499s）；STORAGE-OK bytes65765。
  - 内存：启动largest_internal47,104B、结束45,056B；`min_heap`含PSRAM工作区
    4,093,112B；PSRAM total8,388,608。内部最大块较无cadence 59,392B低约12KB
    （核心状态+5KB任务栈+旧echo/txdrain 14KB栈），仍高于早期失败阈值。
- **结论**：纯C核心已实机锁定/接管并端到端完成，但首目标总时延5.235s，尚未稳定优于
  preempt3s（3.18/3.16/6.29s）；瓶颈是稀疏PSF下核心锁定晚于首连接。当前板卡保留
  hybrid候选继续优化lock acquisition；回退用preempt3s `64E30A2A…8BD5` 或
  txdrain基线 `B7CEC91D…D6E9C`。下一主攻：加快gauge/PLL锁定或让锁定前首连接利用
  已测窗口，并恢复内部最大块≥50KB。

### 4.7 方案二继续调参：降低锁定门限四轮A/B与回退（2026-12-24）

- 在hybrid上临时将 `GA_MINPEAK24→12`、`PLL_LOCK_MIN_N20→8`，候选
  `usb_ncm_r6_cadence2_tx_candidate` 1,016,928B / `C8455617…8C32`（git vendored
  常量已恢复24/20，未验证调参不作为默认）。
- 四轮75s `logs/r6_cadence2_hybrid_round3.log`…`round6.log` 首查询→Discover200：
  **4.185 / 3.108 / 12.750 / 7.320 s**（均值6.84s），均端到端成功但稳定性/均值不及
  preempt3s 3.181/3.156/6.288s（均值4.21s）：
  - r3/r4核心约11.8s接管且首Discover由cadence处理，accept→200约2.07–2.09s，Ask约
    2.08–2.09s、Upload约0.76–0.84s；r3零失败摘要、r4一条副连接-29312。
  - r5 cadence已接管，但前两条iPhone竞速连接在server flight已发（accept+6/+14ms）后
    客户端未回Finished（-26880/-80，1次抢占），第3条才成功；Ask1.285s/Upload1.398s。
  - r6 election选中idx1 `62:3b:50:2b:44:00` 但无chanseq→`have_lock=0 mask=0`，cadence
    不接管，旧echo路径发64组处理；无panic/WDT/ALLOC。
- **回退**：当前COM4恢复 `usb_ncm_r6_psram_preempt3s_candidate`（997,904B /
  `64E30A2A…8BD5`）；`logs/r6_rollback_preempt3s_aft_cadence_flash.log` Hash verified，
  `_boot8.log`正常（largest_internal59,392B）。方案二cadence代码/overlay保留实验，
  不作为板上默认。
- **后续定位**：①cadence接管后首握手偶发客户端不回Finished：检查drain deadline
  `tx_worst_us=7073`+guard12ms是否让flight在窗口尾部不发出，或15ms MIF节奏干扰；
  ②election选到无chanseq master时缺上游`ch6_mask_measured`回退；③恢复内部最大块
  ≥50KB（当前hybrid启动47,104B、upload约36,864–40,960B）。

### 4.8 只读首连接诊断与最终时序决策（2026-12-24）

- 基于preempt3s稳定大文件基线新增默认关闭的被动诊断 `BRIDGE_AIRDROP_HANDSHAKE_TRACE`：
  `AWDL-DIAG-RX-TCP`（RX段）、`AWDL-DIAG-TX-ENQ`（lwIP→队列）、`AWDL-DIAG-TX-RADIO`
  （实际提交驱动）均只打时间戳，不改窗口/队列/TLS/抢占。候选
  `usb_ncm_r6_handshake_trace_candidate` 999,232B / `33FCCAEB…60D6`，ctest20/20。
- 两轮75s实机 `logs/r6_handshake_trace_round1.log` / `round2.log` 均0失败摘要、0抢占、
  端到端成功、无panic/WDT/ALLOC：
  - r1：SYN→SYNACK实际提交31.7ms；ClientHello完成→首次TLS写15.452776；ServerHello/
    Certificate实际radio提交15.547797/15.578528（窗口尾部/下窗）；hs_done16.611480；
    accept→200 **2.082s**；hs→HTTP首字节790ms；用户触发前最后mDNS查询
    first_rx15.286446→accept15.355224=68.8ms→Discover200 **2.151s**。
  - r2：SYN→SYNACK25.4ms；ADOPT17.994121→首次TLS读18.059189→首次TLS写18.106923；
    ServerHello/Certificate提交18.219895/18.234477；CCS/Finished提交18.946914/18.962530；
    hs_done19.200071；accept→200 **1.315s**；触发查询17.947306→accept17.994121=46.8ms
    →Discover200 **1.362s**。
- **关键修正**：此前“首查询→Discover200”把用户打开前iPhone后台空闲mDNS查询算进去；
  实际用户触发查询到目标出现仅 **1.36–2.15s**。延迟主要是服务器flight/HTTP请求等待
  下一AWDL窗口（约0.1–0.9s量级），不是PSF/gauge锁定、不是PSRAM/TLS16K、不是抢占。
- **最终决策**：收益窗口已很小，停止时序核心移植/重写；保留preempt3s大文件候选作为
  最终时序基线，当前COM4已恢复64E30A2A…8BD5并通过启动检查（largest_internal59,392B）。
  诊断Kconfig默认关闭保留。**2026-12-25 产品架构决定**：不再转多文件目录/列表/删除；产品主线改为不落盘、有界 RAM 的端到端流式转发，本落盘候选仅保留为实机/大文件实验基线。

## 5. 实机验证步骤与首轮结果

1. 首轮 `usb_ncm_r6_esp32drop_candidate` 已烧录，启动采集实际看到：
   - `AIRDROP-TLS-LISTEN mode=single-active-preempt ready port=8770`
   - `AIRDROP-TLS-SELECT mode=upstream-racing pending_max=12 preempt_silence_ms=1200 handshake_timeout_ms=15000`
   - `TLS-SHARED-CONFIG ready=1 session_slots=2 auth=ecdsa-p256 session_cache=4`
   - 无 panic/看门狗；heap/min_heap/largest=105,308/102,744/63,488 B。
2. 冷启动 iPhone 分享面板点「隔空投送」，同时采集 ≥60 s：
   - 看 `AWDL-ECHO-TX ... mif=401(ESP_OK)`：新 MIF 401 B 被驱动接受；
   - 看 `AIRDROP-TLS-ADOPT ... accepted=N pending=...`：确认 iPhone 真的建立
     TCP 且被 accept/adopt（即使 TLS 失败也有计数）；
   - 看 `AIRDROP-TLS-CONNECTED ... cipher=TLS-ECDHE-ECDSA-...`：应协商
     ECDSA 套件而非旧 ECDHE-RSA；
   - 看 `AIRDROP-HTTP-200 route=/Discover ... early=1 headers=99 ...`：只到
     头部就回 200 的直接证据；随后 `AIRDROP-HTTP-DISCOVER-DRAIN`；
   - 用户选中后实际看到 `/Ask` 的 `AIRDROP-HTTP-200 ... early=1`、
     `AIRDROP-HTTP-ASK-DRAIN binned=4419 why=eof ms=161`；本轮 body 小，iPhone
     读到 200 后关闭连接，下一连接 `ADOPT accepted=4` 进入 `/Upload`。
   - 首轮 `/Upload` 在 workspace 分配失败（见 §4）；待用户确认烧录 uploadfix 后，
     再验证 `AIRDROP-UPLOAD-STORAGE-START/RESULT/OK`、`STORAGE-FILE readback=ok`、
     `STORAGE-META ok`、`/api/airdrop` 与下载 SHA-256。
3. 首轮已经证明「MIF 401 B + ECDSA/header-first/select listener」组合能让
   iPhone 进入连接、Discover、Ask、Upload。待 uploadfix 验证 Upload 完整闭环后，
   再做 3 次独立冷启动，统计「点隔空投送 → 目标出现 ≤5 s」、Discover200 时延、
   Ask/Upload 成功率；若目标是进一步压缩 5 s UI 门禁，再优先做 MIF 3–4 次/窗、
   TX-done/窗口内唤醒与 NDP/MTU 的 P2/P3/P4。

## 6. 已知边界与后续优先级

- **仍是单 MIF/窗、旧 echo 调度**：未移植 `awdl_tick` 的 15 ms 网格、PSF
  gauge/PLL/election；MIF 的 live 字段仍来自 peer schedule 外推，未达上游
  PLL 精度。上游 iOS 候选列表依赖 MIF 频度；若新候选仍停在 mDNS 查询阶段，
  下一步应做 MIF 3–4 次/窗或完整 cadence。
- **未移植 TX-done 重试/窗口内唤醒**：仅关闭了 SPLIT_FLIGHT，使一个完整
  server flight 可在窗初一次 flush 至多 10 帧；窗口中途产生的 ACK/响应仍要
  等下一窗，且 raw TX 失败无 TX-done 重试。
- **未移植 NDP 喂 lwIP/MTU1280**：旧 awdl_netif 仍只喂 TCP，NDP/ICMPv6 与
  邻居刷新未对齐上游。
- **mDNS 仍是旧批量门控 responder**：未搬到 RX tap 即时单播；上游认为其是
  次要优化，本候选先验证 MIF 字节与 TLS/HTTP 主链。
- **上传仍是 raw flash 单文件 64 KiB 流式路径**：没有 PSRAM/6 MiB 解码，
  Ask 的 drain 只丢弃不解析；不改变既有的单文件/匿名自签/Apple 身份未实现边界。
