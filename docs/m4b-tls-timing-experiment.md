# M4-B TLS 握手时序单变量实验

## 1. 目标与边界

本实验只回答一个核心问题：**在本文件初始 E1 所针对的默认 BATCH 固件中，TLS ServerHello 是否在 iPhone 可接收的 AWDL 窗口内真正提交给无线驱动；如果没有，延迟发生在 Wi-Fi 接收、lwIP 队列、AWDL 发送调度还是客户端确认阶段。**

保持以下内容不变：

- mDNS 公告、查询与响应内容；
- MIF 内嵌服务记录与 AWDL 调度参数；
- TLS 证书、TLS 1.2 配置、`/Discover` 请求/响应与 chunked 解码逻辑；
- 默认构建行为（新增 Kconfig 默认均为 `n`）。

证据边界：`TX_PRE`/`TX_POST` 是 `esp_wifi_80211_tx()` 调用前后的本机单调时钟，只证明固件在何时把帧提交给 Wi-Fi 驱动以及驱动返回值；没有空口抓包，不等同于 PHY 实际发射时刻或 iPhone 已收到。`WIN_READY` 的窗口长度由对端 MIF 的 `aw_period_tu * presence_mode * 1024 us` 推导，`WIN_SCHED` 是加上 `WINDOW_GUARD_US=4000 us` 后的计划起点；窗口可用终点需结合 guard 判断，日志中的 `winlen` 是该 EAW 槽长度。

## 2. 已确认的当前前提

来自 `firmware/build/esp32s3/awdl_airdrop_tls/sdkconfig` 与源码审计：

- `CONFIG_FREERTOS_HZ=100`，`pdMS_TO_TICKS(2)` 为 0；
- 控制台 UART 115200，默认日志级别 INFO；
- BATCH 模式下，`awdl_echo` 在同步窗口内调用 `awdl_netif_flush_tx()`，逐帧调用 `submit_frame()`；每帧发送后 `submit_frame()` 同步执行 `ESP_LOGI("AWDL-NETIF-TX ...")`；
- `awdl_echo` 的 Wi-Fi 接收回调中，`observe_tcp_packet()` 对入站 TCP 段同步执行 `ESP_LOGI("AWDL-TCP-RX ...")`；
- `echo_task` 的 `DATA_GAP_MS=2` 与 GATED `tx_task` 的 `pdMS_TO_TICKS(2)` 在 100 Hz 下均为 0；GATED `tx_task` 优先级 12，高于 TLS 任务优先级 6。

这些是待验证的怀疑点，不是已证明的根因。

## 3. 低开销时序取证

新增 `awdl_tls_trace`（`CONFIG_BRIDGE_AIRDROP_TLS_TRACE=y`）：

- 使用 160 条有界 RAM 环形缓冲，不在握手过程中打印任何取证日志；
- 连接结束后在 `airdrop_tls` 结果日志之后统一输出 `TLS-TRACE-BEGIN` / `TLS-TRACE ...` / `TLS-TRACE-END`；
- 事件字段：`t`（`esp_timer_get_time()` 单调微秒）、`kind`、`win`（当前 AWDL 计划窗口起点）、`winlen`、`arg`、TCP 五元组摘要、flags、seq、ack、TCP payload 长度、TLS 记录类型 `tls` 与握手类型 `hs`。

事件定义：

| kind | 采集位置 | 含义 |
| --- | --- | --- |
| `RX` | `awdl_echo_observe_rx` 进入后、交给 lwIP 前 | 入站 IPv6/TCP 帧；`tls=0x16 hs=0x01` 为 ClientHello；带 ACK 的入站段用于核对客户端确认 |
| `INJECT` | `awdl_netif` RX 任务调用 `esp_netif_receive()` 后 | 帧已注入 lwIP，`arg` 为返回值 |
| `ENQ` | `awdl_netif` `driver_transmit()` 入队后 | lwIP 把出站帧交给 AWDL netif 队列，`arg` 为入队后的队列深度（-1 表示入队失败） |
| `WIN_SCHED` | `echo_task` 算出下一个窗口后 | 计划窗口起点与 EAW 槽长度 |
| `WIN_READY` | `wait_until_us()` 返回后 | 实际开始窗口发送的时刻，`arg` 为相对计划起点的迟到微秒数 |
| `TX_PRE` | `esp_wifi_80211_tx()` 调用前 | 即将提交到无线驱动，携带对应 TCP/TLS 字段 |
| `TX_POST` | `esp_wifi_80211_tx()` 返回后 | 驱动调用结束，`arg` 为 `esp_err_t` 数值 |
| `WIN_END` | BATCH `awdl_netif_flush_tx()` 返回后 | 本次窗口批量 flush 结束，`arg` 为取出的帧数 |
| `TLS_UP` | `mbedtls_ssl_handshake()` 返回 0 后 | TLS 握手完成 |
| `TLS_END` | 连接处理结束 | 握手/HTTP 结果，`arg` 为状态码；随后输出环形缓冲 |

ServerHello 的定位：出站 `TX_PRE`/`TX_POST` 事件中 `tls=0x16 hs=0x02`（ServerHello）；若一个 TCP 段包含多个握手消息，`hs` 仅表示该段首个握手类型，仍可用 seq/ack 与 TLS 记录长度进一步核对。

## 4. 单变量实验矩阵

规则：每一行只相对其“父实验”改变一个变量；不得同时改变发送模式、日志开关、tick 延迟或 AWDL 调度参数。

| 编号 | 构建/配置 | 相对父实验的唯一变化 | 目的 | 状态 |
| --- | --- | --- | --- | --- |
| E0 | 历史默认 BATCH `0xd7c70`（run11）与 IMMEDIATE `0xd7c80`（run13） | 无（历史参考，不含 trace） | 当前固件成功率基线 | 已完成，见 CHANGELOG |
| E1 | `awdl_airdrop_tls_trace_batch`：BATCH + `TLS_TRACE=y` + `QUIET_LOGS=n` | 仅加入 RAM 时序取证（默认行为不变） | 建立基线四时间点与窗口关系 | run17 有效轮：18 次连接，0 次 TLS 完成；干净连接 4/5/6 见第 8 节 |
| E2 | `awdl_airdrop_tls_quiet_batch`：BATCH + `TLS_TRACE=y` + `QUIET_LOGS=y` | 相对 E1 仅开启握手期间 INFO 静默 | 验证 UART 同步日志是否显著改变握手成功率/时隙 | run18+run19：11 次新连接，1 次 TLS 成功并解出 `/Discover`，10 次失败；帧间隔降至约 30 µs |
| E3 | 待定：E2 + 修复 `echo_task` 的 2 ms 零 tick 延迟 | 相对 E2 仅改延迟实现 | 验证 `DATA_GAP_MS` 实际为 0 的影响 | 未实现，待 P0 结果 |
| E4 | 待定：GATED 忙等对照（同一 GATED 基线 vs 仅改 `tx_task` 优先级/轮询等待） | 在 GATED 内仅改忙等变量 | 验证高优先级 `tx_task` 是否抢占 TLS | 未实现，待 P0 结果 |
| E5 | `awdl_airdrop_tls_split_quiet_batch`：E2 + `NETIF_TX_SPLIT_FLIGHT=y` | 相对 E2 仅限制每个 BATCH 窗口最多首次发送两个未加密服务端握手帧（SH/Cert/SKE/SHD 类型），重传不占额度，并用 500ms 保持确保余下帧进入下一 AWDL 周期 | 验证同窗打包 SH+Cert+SKE+SHD 是否导致失败 | 已构建并烧录；最终版 run22：14 次连接，4 次 TLS 握手完成，2 次解出 `/Discover` 请求，1 次 `status=0` 完整结束 |
| E6 | `awdl_airdrop_tls_fast_after_split`：E5 最终版 + `NETIF_TX_IMMEDIATE_AFTER_FLIGHT=y` | 相对 E5 仅让初始 SKE/SHD 发出后的 ACK/CCS/Finished/应用数据绕过 BATCH 队列立即提交 | 验证握手后帧在窗口外立即发送能否被 iPhone 接收并降低 Finished 等待 | run23 负结果：8 次连接，1 次 `TLS_UP`、0 次 HTTP；窗口外快速帧未被确认 |

E5 是在 E1/E2 时序证据指向“同窗打包整段 flight”后新增的单变量对照；E3/E4 仍未实现、未烧录。

## 5. 判定标准

对每个有效连接（目标 iPhone 进入 AWDL、出现入站 TCP 到 8771）按以下顺序判定：

1. **客户端到达**：`RX` 中 `tls=0x16 hs=0x01` 为 ClientHello；`INJECT.t - RX.t` 为 Wi-Fi 回调到 lwIP 注入延迟。
2. **lwIP 队列等待**：找到包含 ServerHello 的 `ENQ`（`tls=0x16 hs=0x02`）；计算其到下一次 `WIN_READY`/`TX_PRE` 的等待。若 `ENQ` 晚于本窗口 `WIN_END`，则只能等下一个窗口，指向 BATCH flush 时机。
3. **窗口内提交**：对 ServerHello 的 `TX_PRE`/`TX_POST`，计算 `t - win` 与 `winlen`、`arg`（驱动结果）及同批各帧之间的 `TX_PRE(n+1) - TX_POST(n)` 间隔。若 ServerHello 的提交时间已超出窗口或帧间间隔接近一条 UART 日志的传输时间，分别支持窗口调度或日志阻塞假设。
4. **客户端确认**：查找入站 `RX` 中 flags 含 ACK（`0x10`）且 `ack >= ServerHello.seq + payload_len` 的段；计算 `ACK.t - TX_POST.t`。若 ServerHello 在窗口内成功提交但长期没有确认，则问题更偏向客户端接收/确认路径，而不是 lwIP 入队或 BATCH flush。
5. **TLS 结果**：`TLS_UP` 是否存在、`TLS_END.arg` 的状态码与连接次数；与 E1/E2 比较。

预期证据模式（非预设结论）：

- 若 E1 中 `TX_PRE` 逐帧间隔约 8–12 ms（115200 下一条 INFO 日志的传输时间量级）且 E2 明显缩短间隔/提高 TLS 成功率，支持 UART 同步日志阻塞；
- 若 E1/E2 中 ServerHello 的 `ENQ` 总在窗口 `WIN_END` 之后，或 `TX_PRE - win` 接近/超过 `winlen - guard`，支持 BATCH flush 窗口错位；
- 若 ServerHello 在窗口内以 `ESP_OK` 提交且间隔很短，但 ACK 缺失或超时，优先转向客户端接收/确认与 TLS flight 内容核对；
- 若 E2 无改善且 GATED 对照出现 TLS 任务被抢占的证据，再进入 E4。

## 6. 构建、烧录与采集

已在 ESP-IDF v6.1.1 下构建：

```powershell
# 在已激活 ESP-IDF v6.1.1 的 PowerShell 中，从项目根目录：
$dir = 'build/esp32s3/awdl_airdrop_tls_trace_batch'
idf.py -C firmware -B $dir -DIDF_TARGET=esp32s3 `
  -DSDKCONFIG=$dir/sdkconfig `
  '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;../experiments/awdl_airdrop_tls/sdkconfig.defaults;../experiments/awdl_airdrop_tls/sdkconfig.trace_batch' `
  build
```

quiet 对照只需把构建目录与最后一个 defaults 文件分别替换为 `awdl_airdrop_tls_quiet_batch` 与 `sdkconfig.quiet_batch`。

当时构建产物：

| 变体 | 镜像大小 | 配置差异 |
| --- | ---: | --- |
| 默认 `awdl_airdrop_tls` | 883,824 B | `TLS_TRACE=n`，与历史 `0xd7c70` 同大小 |
| E1 `awdl_airdrop_tls_trace_batch` | 886,928 B | `TLS_TRACE=y`，`QUIET_LOGS=n`，BATCH |
| E2 `awdl_airdrop_tls_quiet_batch` | 887,024 B | `TLS_TRACE=y`，`QUIET_LOGS=y`，BATCH |
| E5 `awdl_airdrop_tls_split_quiet_batch` | 888,064 B（run22 镜像为 888,032 B） | 在 E2 基础上增加 `NETIF_TX_SPLIT_FLIGHT=y`，BATCH（含重传识别与 500ms 跨周期保持） |
| E6 `awdl_airdrop_tls_fast_after_split` | 888,672 B | 在 E5 最终版基础上增加 `NETIF_TX_IMMEDIATE_AFTER_FLIGHT=y` |

采集注意：

- 每轮只烧录一个变体，烧录后等待启动日志确认 `AWDL-NETIF-TX-MODE mode=batch` 与随机实例 ID；
- 先确认目标 iPhone 进入 AWDL、日志出现目标 MAC 的 mDNS/TCP 活动，再计入有效轮次；
- 每轮保留原始串口日志（含 `TLS-TRACE-*`、`AIRDROP-TLS-RESULT`、`AWDL-NETIF-TX-MODE`）；无效轮（无目标活动）单独记录，不计入成功率；
- 两个变体之间保持 iPhone 位置、AirDrop 面板状态、采集时长与是否重新打开 AirDrop 面板等条件尽量一致；
- 实验结束后恢复默认 `awdl_airdrop_tls` 镜像到板卡。

## 7. 主机测试与当前状态

- 主机测试：`ctest --test-dir tests/build --output-on-failure`，**9/9 通过**（原 8 项 + 新增 `awdl_tls_trace`）。
- 固件构建：默认、E1、E2、E5 均零警告通过；E5 为 887,616 B。
- run15 为无效轮（仅非目标 peer）；run17 为 E1 有效轮；run18/run19 为 E2 两轮；E5 run20 采集中。详细结果见第 8 节。

## 8. 首轮实机结果（2026-12-21）

### E1 run17（`m4b_run17_e1_trace_batch_live.log`）

- 启动：`mode=batch`，随机实例 `2a74811c0d9a`，目标 iPhone `ea:93:60:95:eb:b3` 在 +1.406 s 被选中（RSSI −15 dBm）。
- 180 秒：20 条 `AWDL-MDNS-Q`、5 个 mDNS 应答、171 条 `AWDL-TCP-RX`、18 个 `AIRDROP-TLS-RESULT`（16 个 status `-80`、2 个 `-26624`）、**0 次 TLS 完成、0 次 HTTP**。
- 18 个 `TLS-TRACE` 块；因 iPhone 同时发起多条 TCP 尝试，共享环形缓冲在两个块中溢出（connection 7 dropped=132、connection 16 dropped=118），并发期间事件可能混入其他端口。分析工具按 `AIRDROP-TLS-RESULT` 的客户端端口过滤后，**connection 4/5/6** 具备完整的 ClientHello→INJECT→ServerHello ENQ→WIN_READY→四帧 TX→ACK 证据。

干净连接的关键时间点（单位 ms；偏移相对 `WIN_READY` 所在窗口起点 `win`）：

| connection | ServerHello 入队 → TX_PRE | SH TX_PRE 偏移 | SH→Cert 间隔 | Cert→SKE 间隔 | SKE→SHD 间隔 | 四帧 TX 总跨度 | 客户端 ACK |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| 4 | 969.208 ms | 12.119 ms | 10.651 ms | 21.803 ms | 10.472 ms | 44.486 ms | 仅 ServerHello 的 RST+ACK（约 1.058 s 后） |
| 5 | 847.027 ms | 1.437 ms | 10.653 ms | 24.651 ms | 10.802 ms | 46.881 ms | ServerHello 纯 ACK 7.997 ms；Certificate 及之后无 ACK |
| 6 | 1023.962 ms | 12.626 ms | 10.297 ms | 10.823 ms | 10.728 ms | 35.084 ms | 仅 ServerHello 的 RST+ACK（约 3.104 s 后） |

结论（E1）：

- **ServerHello 没有错过 AWDL 窗口**：三例的 `TX_PRE` 都在 64 ms EAW 槽的 guard 后窗口内（可用终点约 61.536 ms），驱动均返回 `ESP_OK`。
- ServerHello 入队后约 0.85–1.02 s 才到下一个同步窗口发送，这是 BATCH 等待下一个窗口，不是“丢窗”。
- 四帧虽然同窗，但相邻帧间隔约 **10.3–10.8 ms**，与 115200 UART 逐帧打印 `AWDL-NETIF-TX` 的耗时量级一致；iPhone 最多只确认 ServerHello（一例确认到 ServerHello），从未确认 Certificate 之后的数据，TLS 全部失败。日志阻塞假设获得强相关证据。

### E2 run18 + run19（`m4b_run18_e2_quiet_batch_live.log`、`m4b_run19_e2_quiet_batch_live.log`）

- run18：启动 `mode=batch`、实例 `4f3989b12a73`；目标 iPhone 在 +72.080 s 出现（RSSI −21 dBm）；7 次连接中 **connection 3 TLS 1.2 握手成功**，解出 `POST /Discover HTTP/1.1`、`User-Agent: AirDrop/1.0`、chunked body 3918 B，`AIRDROP-TLS-END ... http_status=0 notify=0`、`AIRDROP-TLS-RESULT ... tls=1 status=0`；其余 6 次失败（`-80`）。
- run19（不重启续采）：4 次新连接全部失败（`-80`），0 次 TLS 完成。E2 合计 11 次新连接：**1 成功、10 失败**。
- 静默日志后帧间隔显著缩短：run18 conn1/conn4、run19 conn12/conn14/conn15 的 `SH→Cert` 约 34 µs、`Cert→SKE` 约 30–31 µs、`SKE→SHD` 约 28 µs（个别窗口有其他连接插入时略大），驱动调用约 123–130 µs；整段 flight 约 0.6–1.7 ms。
- **但帧间隔缩短并未保证成功**：run18 conn1 中 SH/Cert 分别在 35.018/36.599 ms 收到纯 ACK，SKE/SHD 直到约 3.146 s 后才收到 RST+ACK（flags 0x14）；run19 conn12/conn14/conn15 同样只确认 ServerHello 或 ServerHello+Certificate，随后无有效 ACK 并失败。这些失败连接仍把 **SH+Cert+SKE+SHD 四帧全部放在同一 AWDL 窗口**。
- 唯一成功的 run18 connection 3 不同：原始日志显示 SH/Cert 在约 87.247 s 的窗口发出，SKE/SHD 在下一个窗口 88.081655 s 才发出；SKE/SHD 的 `TX_PRE` 偏移分别为 0.117 ms 与 1.808 ms，间隔约 131 µs，客户端约 20.6/21.0 ms 后分别纯 ACK，随后 `TLS_UP` 成功并完成 `/Discover`。

阶段性判断：**UART 同步日志是显著放大帧间隔的因素，但不是唯一决定因素；更关键的相关性是整段未加密服务端握手 flight 是否被 BATCH 打包进同一个 AWDL 窗口。** 目前样本仍小（E2 成功 1/11），需要 E5 分窗单变量实验验证。

### E5 run20–run22（`NETIF_TX_SPLIT_FLIGHT` 单变量迭代）

E5 相对 E2 只改变 BATCH 的握手 flight 分窗策略；mDNS/MIF/TLS 内容、窗口调度、quiet 日志与 trace 均不变。实现经过三次迭代：

- **run20（初版，887,616 B）**：13 次连接，2 次 `TLS_UP`（connection 1/2），但 0 次 HTTP 请求，均 `http_status=-80`。原始日志显示重传的 SH/Cert 再次占用了每窗口两帧额度，使后续 CCS/Finished 被延后，客户端重传 ClientKeyExchange 后 RST。该版本的分窗实现有缺陷，不计入最终 E5 结论。
- **run21（加入已见序列号识别重传，887,968 B）**：6 次连接，1 次 `TLS_UP`（connection 4），仍无 HTTP。trace 显示首窗 37.073053 s 发 SH/Cert 后，约 6 ms 后又出现一次由对端 MIF 刷新导致的重算“窗口”37.079098 s，SKE/SHD 实际仍在同一物理时隙附近发出，未被客户端确认；约 3.14 s 后重传 SKE/SHD 才被 ACK 并完成握手，随后 Finished 又因下一窗口过晚而 RST。
- **run22（最终版，加入 500ms `flight_hold_until_us` 跨周期保持，888,032 B）**：14 次连接，**4 次 TLS 握手完成**（connection 1/2/3/7），**2 次收到并解出 `/Discover` 请求**（connection 1/7），**1 次完整 `status=0`**（connection 1：`TLS_END http_status=0 notify=0`）；connection 7 解出请求但结束为 `http_status=-80 notify=-78`；其余 3 次握手完成者未收到 HTTP 请求；另 10 次 TLS 未完成（其中 3 次 `-26624` 出现在末尾，可能已离开目标活动窗口）。

run22 成功连接 1 的时序（`esp_timer_get_time()` 微秒，换算为秒）：

- ClientHello RX 2.495419 s → INJECT 2.497097 s（延迟 1.678 ms）；ServerHello ENQ 2.539286 s，等待 976.310 ms 后进入首窗 `win=3.514583 s`：发 ACK、ServerHello、Certificate；ServerHello `TX_PRE` 偏移 1.013 ms，`TX_POST` 后客户端约 3.530 s 仅 ACK 到 ServerHello。
- 下一周期 `win=4.566792 s`（相隔约 1.052 s）：发 ServerKeyExchange（偏移 0.195 ms）与 ServerHelloDone（偏移 0.825 ms）；客户端 4.616732/4.620489 s 纯 ACK，4.621512 s 发 ClientKeyExchange（TLS handshake 0x10）。
- 服务端 4.770–4.776 s 入队 ACK、ChangeCipherSpec（0x14, len 6）与 Finished（0x16 len 45），`TLS_UP t=4.776544 s`。
- 下一周期 `win=5.615368 s` 发出 CCS/Finished；客户端 5.646772/5.648723 s ACK，5.652159 s 起发送 TLS 应用数据（`POST /Discover`）；服务端解出 4029 B wire / 3918 B chunked body，`TLS_END t=5.687238 s arg=0`，`TLS_RESULT tls=1 status=0`。

run22 失败连接 2 的对照：

- 首窗 9.806277 s 发 SH/Cert，下一周期 10.855172 s 发 SKE/SHD；客户端 10.866713/10.867504 s ACK，10.874230 s 发 ClientKeyExchange；服务端 11.015504/11.018601 s 入队 CCS/Finished，`TLS_UP t=11.019053 s`。
- 下一周期 11.911864 s 才发出 Finished；客户端 `TLS_END t=11.939686 s arg=-80`，距 ClientKeyExchange 约 1.065 s、距 Finished 提交约 28 ms，未给有效 ACK。连接 3/7 同样在 `TLS_UP` 后于 HTTP 阶段失败。

**新增定位（第二瓶颈）**：把初始 flight 分窗后，TLS 握手完成率提高（E1 0/18、E2 1/11、E5 最终版 4/14）；但服务端在收到 ClientKeyExchange 后需约 140–146 ms 才生成 CCS/Finished，再等到下一个 channel-6 周期（约 0.86–1.04 s 后）才能发出。iPhone 对 ClientKeyExchange 的等待/重传窗口约 1 s，Finished 的到达处于临界甚至超时，导致多数 `TLS_UP` 之后仍被 RST、`/Discover` 不能稳定完成。这是当前“TLS 不稳定”的第二条已定位时序链路，尚待单独实验解决。

### E6 run23（`m4b_run23_e6_fast_after_split_live.log`，负结果）

- 配置：E5 最终版 + `CONFIG_BRIDGE_AIRDROP_NETIF_TX_IMMEDIATE_AFTER_FLIGHT=y`，镜像 888,672 B；启动确认 `mode=batch`、实例 `4c69893a7416`、目标 iPhone +1.292 s 出现（RSSI −34 dBm）。
- 结果：240 s 内 8 次连接，**1 次 `TLS_UP`（conn6）、0 次 HTTP、0 次 `AWDL-NETIF-TX-FAST` 可见日志（握手期 quiet 抑制）**；其余 7 次失败（含 3 次 `-26624`）。
- conn6 trace：ClientKeyExchange RX 89.508904 s；服务端 89.660797/89.665711 s 分别入队 CCS（len 6）与 Finished（len 45），`ENQ arg=0` 后同一微秒级 `TX_PRE` 立即提交（89.660938/89.665855），确实绕过了下一同步窗口（`win` 仍显示上一窗口 90.540386 s 尚未到）。`TLS_UP t=89.666997 s` 后客户端没有对 CCS/Finished 的有效 ACK；91.580750 s 发来 RST+ACK（flags 0x14，ack=4171499184，仅到 SKE/SHD 末尾，不含 CCS/Finished），`TLS_END t=91.589242 s arg=-80`。
- conn2/conn7：SKE/SHD 分窗后客户端 ACK 到 SHD（conn2 14.721446/14.736661 s；conn7 95.824181/95.833196 s），但未发 ClientKeyExchange，约 1.03–1.04 s 后 RST/超时；这两例没有触发 fast-path TX（客户端未给服务端 post-flight 数据）。
- 判定：**E6 这一实现立即提交的 post-flight 帧未被 iPhone 确认**，不能降低 Finished 等待，默认/后续实验不采用该路径。**解释限制（2026-12-21 代码复核补充）**：E6 fast path 为绕开与 echo_task 的并发而使用独立 `fast_wifi_sequence=0x6000` / `fast_awdl_sequence=0x7000`，而成功的 BATCH/E5 路径与 echo_task 共用其序号；IMMEDIATE/GATED 的独立 TX 任务同样使用另一组 `net_wifi_sequence=0x2000` / `net_awdl_sequence=0x4000`。因此本轮“未 ACK”尚不能完全归因于窗口外空口时机，序号命名空间/并发因素没有单独控制。它否定的是 E6 这个未做序号统一的实现；若要断言纯窗口约束，还需在统一序号分配下重做对照。在结论明确前仍保守地保持同步窗口内发送。

### 当前状态（截至 E6 结束时；仅作历史，最新状态见第 10 节）

- 截至 E6 结束时默认/E1/E2/E5 最终版/E6 均零警告构建，当时主机测试 9/9 通过；后续 Receiver `/Ask`、`/Upload` 与 Sender 模块扩展后宿主测试为 **15/15 通过**。当时默认 `awdl_airdrop_tls` 镜像 888,560 B，Sender 实验镜像 1,138,288 B。
- **板卡状态更新（历史）**：E6 结束曾恢复默认 `awdl_airdrop_tls`（`mode=batch`）；随后 Sender 实验在 COM5 两次端到端成功后，当时板卡保留最终 `awdl_airdrop_sender` 实验镜像，不再是默认 Receiver 镜像，也不是 E5/E6 变体。此后 Receiver E7–E15 继续推进；后续实验镜像依次覆盖板卡，2026-12-22 当前为 R6 逐帧日志静默候选 `usb_ncm_r6_quiet`（981,600 B，APP`5fbf1e7`，固定实例`f85b1b920e78`、trace关闭、failure summary开启、QUIET_FRAME_LOGS开启、原生USB为NCM、调试UART COM4），见第10/11节与 USB NCM 实验说明。
- 尚未执行 E3（2 ms 零 tick 延迟修复）与 E4（GATED 忙等/抢占）。当前证据表明：稳定 `/Discover` 的剩余关键是**降低 ClientKeyExchange 后服务端 CCS/Finished 到下一次有效发送的等待**；同时应补一个统一 Wi-Fi/AWDL 序号分配的对照，排除 IMMEDIATE/GATED/E6 与 BATCH 之间除发送时机外的序号空间差异。Sender 方向通过不改变本实验 Receiver 的阴性/不稳定结论。

### 采集/分析限制

- 共享环形缓冲在并发 TCP 尝试时会混入其他端口事件或溢出；分析时必须以 `AIRDROP-TLS-RESULT ... port=` 过滤。E1 的 `connection 4/5/6`、E2 run18 的 `connection 1/3/4` 与 run19 的 `connection 12/14/15` 具备关键 TX 证据；缺少 ClientHello 的块不用于推断 ClientHello→注入延迟。
- `QUIET_LOGS` 的握手活动标志是全局的；多个 TCP 尝试重叠时，一个连接的结果可能暂时恢复日志，随后另一个入站 TCP 段又静默。E2 中 connection 3 的早期 SH/Cert 因此仍带有 INFO 日志，但后续 SKE/SHD 窗口为静默状态。该限制不改变 E2 对照方向，但说明 E2 不是“全程零日志”。
- 本实验仍没有空口抓包；`TX_PRE/POST` 只代表驱动提交边界。
- **发送序号空间不一致（2026-12-21 复核）**：BATCH/E5 的网卡帧使用 `echo_task` 的同一组 `wifi_sequence=0`、`awdl_sequence=0` 计数并共享递增；IMMEDIATE/GATED 的内部 TX 路径从 `0x2000/0x4000` 起，E6 fast path 从 `0x6000/0x7000` 起，均独立于 echo_task；mDNS 应答任务也另有 `0x900/0x900`。因此 E0/E1/E2/E5 与 IMMEDIATE/GATED/E6 的对比并非严格只改变“发送时机”，序号/并发仍可能是混杂变量。现有数据不足以量化其贡献；下一轮 Receiver 时序实验应把统一序号分配列为单独单变量或先消除的混杂项。

## 9. E7–E13 实机续篇：从握手窗口到 `/Ask` 入站上限（2026-12-21 晚）

本序列在用户逐次确认烧录下推进。共同目标不是改 AirDrop 字段，而是用可回退编译选项逐步消除同步窗口与主机侧延迟瓶颈。完整日志位于 `logs/`。

| 实验 | 相对前一版的变量 | 固件/大小 | 实测 | 新定位 |
| --- | --- | --- | --- | --- |
| E7 `m4b_run24_e7_unified_fast_live.log` | E6 相同 fast path，但启用统一 Wi-Fi/AWDL 序号分配器（Kconfig `BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE=y`），分配+构帧+radio提交在互斥锁内串行；默认 n 时保持旧行为；180 s | `awdl_airdrop_tls_unified_fast` 893,792 B | 13 次连接、4 次 `TLS_UP`、0 HTTP、15 个 FAST 帧驱动 OK | 统一序号后窗口外立即提交的 CCS/Finished 仍未被确认；不再是单纯序号混杂，后续改同窗门控 |
| E8 `m4b_run25_e8_same_window_p256_240m_live.log` | 相对 E7：`NETIF_TX_SAME_WINDOW_POST_FLIGHT=y`（只在当前可用窗口内即时提交，否则回 BATCH 队列）；`TLS_FORCE_P256=y`（默认组序首项 X25519 → 仅 secp256r1）；CPU 240 MHz；app/mbedTLS `-O2`；180 s | `awdl_airdrop_tls_e8_same_window` 897,232 B | 11 次连接、4 次 `TLS_UP`（conn1/7/10/11）、2 次完整 `/Discover` 200 `status=0`（conn1/10），用户见原生 `s3bridge`；SKE 记录长度 305→338 B 证实现 P-256 | 握手稳定性突破；但响应密文记录发出太晚，客户端未 ACK 完整体；新瓶颈转向 HTTP 回复时序 |
| E9 `m4b_run28_e9_live_foreground.log` | E8 + `QUIET_HTTP_RESPONSE=y`：quiet 延至响应提交后，请求摘要延至响应后；110 s | `awdl_airdrop_tls_e9_quiet_http` 897,632 B | 10 次连接、5 次 `TLS_UP`、4 次完整 Discover 200 `status=0`（conn3/8/9/10） | UART 请求摘要移出临界窗口提高重复性；conn3 响应仍比当前窗口物理结束晚约6 ms，排到下周期 |
| E10 `m4b_run29_e10_short_poll_live.log` | E9 + `TLS_SHORT_REQUEST_POLL=y` 且 `FREERTOS_HZ=1000`，serve_http WANT_READ 从10 ms 改1 ms；120 s | `awdl_airdrop_tls_e10_short_poll` 897,600 B | 13 次连接、8 次 `TLS_UP`、5 次完整 Discover 200 `status=0`（conn1/5/9/10/13） | conn13 响应头记录 128 B（t=108,671,816us）获客户端 ACK 到 seq+128，但 body 第二条187 B记录 t=108,674,044us 未被 ACK；需合并头体 |
| E11 `m4b_run30_e11_single_record_live.log` | E10 + `HTTP_SINGLE_RECORD_WRITE=y`：200 头体合并384 B栈缓冲、单次 tls_write_all；120 s | `awdl_airdrop_tls_e11_single_record` 897,632 B | 6 次连接、4 次 `TLS_UP`、3 次 Discover 200 `status=0`（conn1/3/5）；conn6 TLS_UP 后 `-135` | conn5 单条286 B密文记录 t=30,041,626us，RX ACK t=30,048,232us ack=seq+286 完整覆盖；Discover 响应送达已实证；未解析 `/Ask` 的原因转到 conn6 |
| E12 `m4b_run31_e12_read_diag_live.log` | E11 + `TLS_READ_DIAGNOSTICS=y`：仅错误路径打印 `status/received/header/chunked/prefix_hex`；100 s | `awdl_airdrop_tls_e12_read_diag` 897,552 B | 6 次连接、5 次 `TLS_UP`；conn5 Discover成功；conn6 `TLS_UP` 后 `AIRDROP-HTTP-READ-ERR status=-135 received=99 header=99 chunked=1 prefix_hex=504f...`；另两次连接 `-80 received=0` | **决定性**：99 B明文解码为 `POST /Ask HTTP/1.1`、`User-Agent: AirDrop/1.0`；下一次读请求体返回 `-135`。iPhone 确实发起 `/Ask`；根因缩至入站 TLS记录/缓冲区 |
| E13 `m4b_run32_e13_in8192_live.log` | E12 + 仅 `MBEDTLS_SSL_IN_CONTENT_LEN=8192`（此前4096；OUT仍4096）；110 s | `awdl_airdrop_tls_e13_in8192` 897,568 B，sha256 `165B3239…43DB249` | 11次连接、6次 `TLS_UP`、3次 Discover200 `status=0`（conn1/3/7）；3次读取错误均 `-80 received=0`；无 `-135`、无 `/Ask`、无 `/Upload`；用户本轮未见 `s3bridge` | 无有效 Ask 样本，**未验证**。E13 作为待验证候选根因基线，不记通过；第二轮采集请求被拒绝后停止实机 |

**E12 根因证据细节。** `-135` 在 mbedTLS 4.1.1 即 `PSA_ERROR_INVALID_ARGUMENT`，在 SSL 层映射为 `MBEDTLS_ERR_SSL_BAD_INPUT_DATA`。E12 conn6 首条 TLS 记录解出99 B HTTP头，后续TCP载荷为1400+1400+1400+248 B，对应更大的第二条TLS记录；密文包含TLS记录头与AEAD开销，不能把密文总长直接等同明文，但“第二条记录超过4096 B入站内容上限”与失败发生在头部之后的读取完全吻合。Discover 的第二条约3.96 KB小于4096 B，因而通过。E13 仅把上限提至8192 B，是最小单变量验证。

**E13 观测构建（截至该轮记录仅编译未烧录；随后已烧录并验证，见第 10 节）。** 新建 `awdl_airdrop_tls_e13_obs`，协议行为与E13相同，启用 `BRIDGE_AIRDROP_ASK_STAGE_LOGS=y`：启动打印编译生效的 `TLS_CONFIG IN_CONTENT_LEN=8192 OUT_CONTENT_LEN=4096 IN_CONFIG=8192 OUT_CONFIG=4096 FREERTOS_HZ=1000`；在响应已交给TLS/lwIP 后延后输出 `ASK_HEADER_RECEIVED`、`ASK_BODY_COMPLETE`（wire与decoded字节数）、`ASK_PLIST_DECODED`（复用有界binary plist顶层字典校验）、`ASK_RESPONSE_SENT` 及单调时间戳，避免新增UART日志再次挤掉响应窗口。镜像899,936 B，sha256 `08AE62755F971CC9341A1D5B10AFCEFB069D337174A0276914E95CCDAE8EE54A`。`ASK_RESPONSE_ACKED` 不伪造固件日志：mbedTLS无TCP ACK回调，阶段5由trace中TX seq与随后RX ACK覆盖离线判断；TCP ACK仅代表传输接收，不代表iPhone业务接受。原E11/E12/E13镜像、hash、日志均保留。

**边界与下一步（截至 E13 首次采集时；后续验证见第 10 节）。** 发现/响应字段不再修改；连接仍单任务顺序处理，无证据支持现在重构多worker。当时计划只有E13在有效 `/Ask` 实机样本上达到：请求头识别、完整请求体chunked解码、二进制plist校验、200响应提交，才进入E14验证新TCP/TLS连接的 `/Upload`（100-continue、chunked、dvzip/CPIO与真实大小），再进入E15文件保存；这些后续步骤已在 E13 观测构建/E14/E15 实机推进，结果见第 10 节与 [实验日志](experiment-log.md)。

## 10. 后续结论与当前状态（2026-12-22，E13–E15）

- **E13 修复已由实机确认**：E13 首轮无有效 Ask 样本只是历史。E13 观测构建起（run34 等有效轮次）已连续达到 `ASK_HEADER_RECEIVED`（99 B）→`ASK_BODY_COMPLETE`（wire4419→decoded4406）→`ASK_PLIST_DECODED valid=1`→`ASK_RESPONSE_SENT status=200`；E14/E15 继续完整走通，并观察到 iPhone 在独立新连接发起 `POST /Upload`。`MBEDTLS_SSL_IN_CONTENT_LEN=4096→8192` 的候选根因已确认有效，不再是待验证项。
- **E14–E15 后续进展**：E14 收完真实 `/Upload`（`application/x-dvzip`、chunked，body 5894 B 等），E14e run46 捕获完整真实样本并证明问题在旧固定解码缓冲输出容量不足。E15 改用低层增量 `tinfl_decompress`（32 KiB 字典环）→增量 ODC CPIO parser→sink；`BRIDGE_AIRDROP_UPLOAD_STREAM_STORAGE` 实验路径将单个主文件流式写入 raw `storage` 分区，忽略 AppleDouble sidecar，写时与回读 SHA-256 一致且长度匹配后才回 Upload 200。run47 设备端哈希与离线 Python 一致；run49 用户确认 iPhone 显示“发送成功”，但串口窗口未保留 Upload 成功行；随后 esptool 独立读回物理 Flash `0x200000` 起 65,536 B，SHA-256 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033` 与源主文件一致。
- **当前板卡与边界（2026-12-22，静默三轮后更新）**：测试静默三轮时板卡为 R6逐帧日志静默候选 `firmware/build/esp32s3/usb_ncm_r6_quiet/s3_bridge_usb_ncm.bin`（981,600 B，sha256 `59d5285f8fd75a354953547d4318a7697e5001a61453dfaabd35340061f24cf2`，启动APP `5fbf1e7`，固定实例`f85b1b920e78`、trace关闭、FAILURE_SUMMARY开启、QUIET_FRAME_LOGS开启、握手/请求超时8 s/8 s、纯ACK快路74 B）；原生USB为TinyUSB NCM，COM5不再存在，调试UART COM4。诊断候选982,592 B、固定候选981,024 B、旧优化984,864 B、Sender/E15 storage等保留但不在板卡。诊断首轮18次TLS全失败；静默三轮每轮120 s用户均未见UI、Ask/Upload0，逐帧日志均0条，r1/r2/r3分别3/4/0次Discover200、16/19/24条TLS结果、13/15/24条失败摘要；TLS_UP后失败仍`tx=6/1433`含CCS6/Finished45，部分收到99 B Discover头或部分app data后-80/-26624，第3轮全失败。仍为匿名自签profile，Apple身份未实现；内存上限24 KiB、单文件/无FS/续传/下载锁仍在，M4未按原最终标准完整通过、M5–M7未完成最终验收。详见 [实验日志](experiment-log.md) 与 [USB NCM 实机说明](../experiments/usb_ncm/README.md)。
- **后续方向**：E1–E13 的时序取证与历史阴性结论保持有效，本文件不再把 E13 当作待验证基线。Receiver 主线转为 E15 raw storage 的有界读取/HTTP 下载与 USB CDC-NCM 浏览器保存（含取消/重试/三次复验），同时决定是否保留完整文件暂存，再推进文件系统/多文件/大文件、并发重试与稳定性；详见 [实验日志](experiment-log.md)。

## 11. R6 组合固件的稳定性复盘与第一轮候选（2026-12-22，仅代码/主机测试/交叉编译，未烧录）

- **日志复核**：`m4b_run54_r6_memfix_upload.log` 中 connection1 TLS完成后约20.29 s以 `-26624` 结束（与20 s请求超时一致）；connection4/5在前一连接释放后约47.2 s/45.3 s结束（与45 s握手超时一致）。每条连接结束后的 `TLS-TRACE` 共最多160行 dump 由主机时间戳测得约0.2–2.2 s（conn10 2.225 s、conn5 2.117 s、conn1 1.642 s），会占用115200 baud UART并跨越约1–2个AWDL周期。以上只证明耗时相关，不等同单变量因果；需关闭trace后的对照组验证。
- **纯 ACK 快路径缺陷**：`awdl_netif.c` 原 `parse_tls_frame_info()` 要求 `length >= 14+40+20+6=80 B`，而纯ACK/SYN帧只有14+40+20=74 B，导致 `fast_post_flight_active` 期间这些帧无法走同窗快发，只能等下一轮BATCH flush；报告对conn7/8的窗口余量分析与此吻合。第一轮抽出纯C `awdl_tcp_meta.c/.h`，最小长度74 B，仅payload≥6且前缀 `0x16 0x03` 时读取handshake type，并新增 `test_awdl_tcp_meta` 主机测试。
- **第一轮候选项**：握手超时45→8 s、请求读取20→8 s（响应20 s、Upload30 s不变）；1000 Hz配置下握手 `WANT_READ/WANT_WRITE` 改 `vTaskDelay(1)`（默认100 Hz仍10 ms tick）；R6组合默认关闭 `CONFIG_BRIDGE_AIRDROP_TLS_TRACE`。`fast_post_flight_active`/`flight_hold_until_us` 仍为全局状态，按客户端端口隔离、RSA-2048→ECDSA-P256证书以及随机service_id/BLE对照留待后续单变量，避免混因。
- **烧录与随机实例混杂**：主机 `ctest` 18/18；随机实例候选 `usb_ncm_r6_round1` 981,040 B（sha256 `1feb86c6…504c809e`）烧录后，round1 日志 `r6_s1_round1_cold.log`首mDNS应答16.82 s、Discover200 71.46 s但无后续Ask/Upload，用户120 s内未看到UI；round2 `r6_s1_round2_cold.log`设备随机实例变为`12e0a7622c17`，iPhone却10次查询上一轮旧实例`e74d6e68aca2`、从不查询新实例，20条TLS结果18失败、无Discover200。故关闭随机实例，仅改 `RANDOM_SERVICE_ID=n` 重编固定实例候选981,024 B（sha256 `2eee96df…62628ac96`，`firmware/build/esp32s3/usb_ncm_r6_round1_fixed`）并重烧；仍使用第一轮ACK/超时/轮询/trace关闭改动。
- **固定实例三轮120 s冷启动**：使用 `r6_s1_fixed_round1/2/3.log`，同iPhone/位置，用户观察界面：r1首mDNS应答29.972 s、0次Discover200、2次TLS_UP随后HTTP `-80 received=0`，用户未看到；r2首应答12.769 s、Discover200两次62.152/71.655 s、5次TLS_UP(其中3次HTTP `-80`)但0次Ask，用户60–120 s看到、发送失败；r3首应答15.300 s、Discover200 30.073 s、Ask四级48.913 s、compact工作区57.272 s(`free132576 largest77824`)、Upload body完成58.338 s(`wire5880→body5867`)、STORAGE/OK58.895 s，用户30–60 s看到并发送成功；运行期最低heap66,244 B，无trace输出。随后curl下载65,536 B哈希一致，设备 `STORAGE-DOWNLOAD result=ok`。
- **结论/限制**：固定实例 **UI可见2/3、Discover2002/3、完整发送1/3**；随机实例两轮不纳入固定成功率。成功轮时间较旧run54(182.13 s Discover/215.24 s Upload)缩短、运行期min_heap59,220→66,244 B，但轮次少、iPhone mDNS缓存与连接尝试历史不同，不能作严格因果归因。诊断候选首轮0 Discover200、18次失败确认服务器最终CCS/Finished跨下一窗口与RST赛跑；静默候选三轮逐帧日志为0但Discover200为3/4/0、UI与Ask均为0/3，第3轮全失败，不能视为稳定修复。下一步优先在统一序号下单独验证最终服务器CCS/Finished即时空口提交（限定握手post-flight），再评估并发队列，ECDSA/端口隔离后续单变量。静默测试时板卡为981,600 B；随后最终服务器CCS/Finished即时空口提交候选首轮13/13 `AWDL-NETIF-FINAL-TX outside_window=1`、驱动成功但iPhone不ACK/不发HTTP，0 Discover200/Ask/UI，已否定并回退重建静默基线981,648 B（sha256 `06bee675…b6381fd`，FINAL_FLIGHT_IMMEDIATE未设）为当前板卡。M6/M7最终验收仍未通过。
- **逐连接复核补充**：`r6_s1_fixed_round1.log`的port49440在101.262 s收到ClientHello后服务器1013+170 B帧于102.327 s、412+83 B帧于103.364 s发出；104.381 s收到客户端126 B后104.458 s报TLS_UP，但80/119 B服务器出帧迟至105.525 s（下一窗口）可见，同时HTTP读`-80 received=0`。`fixed_round2`的port53098从36.921 s SYN后等待无ClientHello，直到46.950 s `-26624`才释放；期间port53099的SYN42.114 s、lwIP SYN-ACK/ClientHello 43.194 s，但单线程TLS服务器到47.415 s（前连接释放后）才发送其ServerHello/Certificate，延迟约4.22 s，随后47.493 s `-80`。r3成功轮也有重传与跨窗：Ask连接65477 SYN40.467 s→TLS_UP44.729 s（约4.26 s），但响应落在48.913 s并成功。**现有证据优先指向单连接顺序处理造成的队头阻塞及服务器flight跨窗/重传，而非已证实的全局fast/hold串扰；trace关闭时不能确定80/119 B具体记录类型或RSA签名的唯一贡献。** 建议先做低开销失败里程碑计数/并发握手评估，再单变量ECDSA与端口状态；M6/M7仍未通过。
