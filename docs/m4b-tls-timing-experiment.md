# M4-B TLS 握手时序单变量实验

## 1. 目标与边界

本实验只回答一个核心问题：**在当前默认 BATCH 固件中，TLS ServerHello 是否在 iPhone 可接收的 AWDL 窗口内真正提交给无线驱动；如果没有，延迟发生在 Wi-Fi 接收、lwIP 队列、AWDL 发送调度还是客户端确认阶段。**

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

当前构建产物：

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
- 判定：**在下一个同步 channel-6 窗口之外立即提交的 post-flight 帧未被 iPhone 接收/确认**；E6 方案不能降低 Finished 等待，反而增加无效发送。后续方向必须保持在同步窗口内，或缩短 ClientKeyExchange 后到下一窗口的等待（例如让 CKE 更晚落入窗口/提前发送有效 ACK，但需评估丢帧风险），不再采用窗口外立即发送。

### 当前状态

- 默认/E1/E2/E5 最终版/E6 全部零警告构建；主机测试仍 9/9 通过。
- 本轮实机结束后已恢复默认 `awdl_airdrop_tls` 镜像到 COM5，启动确认 `mode=batch`、TLS 监听就绪；未把实验 E5/E6 留在板卡。
- 尚未执行 E3（2 ms 零 tick 延迟修复）与 E4（GATED 忙等/抢占）。当前证据表明：稳定 `/Discover` 的剩余关键是**在同步窗口约束内降低 ClientKeyExchange 后服务端 CCS/Finished 的等待**；窗口外立即发送已被 E6 否定。

### 采集/分析限制

- 共享环形缓冲在并发 TCP 尝试时会混入其他端口事件或溢出；分析时必须以 `AIRDROP-TLS-RESULT ... port=` 过滤。E1 的 `connection 4/5/6`、E2 run18 的 `connection 1/3/4` 与 run19 的 `connection 12/14/15` 具备关键 TX 证据；缺少 ClientHello 的块不用于推断 ClientHello→注入延迟。
- `QUIET_LOGS` 的握手活动标志是全局的；多个 TCP 尝试重叠时，一个连接的结果可能暂时恢复日志，随后另一个入站 TCP 段又静默。E2 中 connection 3 的早期 SH/Cert 因此仍带有 INFO 日志，但后续 SKE/SHD 窗口为静默状态。该限制不改变 E2 对照方向，但说明 E2 不是“全程零日志”。
- 本实验仍没有空口抓包；`TX_PRE/POST` 只代表驱动提交边界。
