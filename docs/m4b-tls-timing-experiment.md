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
| E1 | `awdl_airdrop_tls_trace_batch`：BATCH + `TLS_TRACE=y` + `QUIET_LOGS=n` | 仅加入 RAM 时序取证（默认行为不变） | 建立基线四时间点与窗口关系 | 已构建并烧录；run15 为无效轮（仅非目标 peer，无 mDNS/TCP/TLS-TRACE），待目标 iPhone 有效轮 |
| E2 | `awdl_airdrop_tls_quiet_batch`：BATCH + `TLS_TRACE=y` + `QUIET_LOGS=y` | 相对 E1 仅开启握手期间 INFO 静默 | 验证 UART 同步日志是否显著改变握手成功率/时隙 | 已构建，待实机 |
| E3 | 待定：E2 + 修复 `echo_task` 的 2 ms 零 tick 延迟 | 相对 E2 仅改延迟实现 | 验证 `DATA_GAP_MS` 实际为 0 的影响 | 未实现，待 P0 结果 |
| E4 | 待定：GATED 忙等对照（同一 GATED 基线 vs 仅改 `tx_task` 优先级/轮询等待） | 在 GATED 内仅改忙等变量 | 验证高优先级 `tx_task` 是否抢占 TLS | 未实现，待 P0 结果 |
| E5 | 待定：BATCH flush 时机单变量对照 | 相对 E1/E2 仅改 flush 时点或上限 | 验证 ServerHello 是否错过窗口 | 仅在时序证据指向该处时设计 |

当前轮只执行 E1 与 E2；E3–E5 在看到 E1/E2 证据前不实现、不烧录。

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

当前构建产物（均未烧录）：

| 变体 | 镜像大小 | 配置差异 |
| --- | ---: | --- |
| 默认 `awdl_airdrop_tls` | 883,824 B | `TLS_TRACE=n`，与历史 `0xd7c70` 同大小 |
| E1 `awdl_airdrop_tls_trace_batch` | 886,928 B | `TLS_TRACE=y`，`QUIET_LOGS=n`，BATCH |
| E2 `awdl_airdrop_tls_quiet_batch` | 887,024 B | `TLS_TRACE=y`，`QUIET_LOGS=y`，BATCH |

采集注意：

- 每轮只烧录一个变体，烧录后等待启动日志确认 `AWDL-NETIF-TX-MODE mode=batch` 与随机实例 ID；
- 先确认目标 iPhone 进入 AWDL、日志出现目标 MAC 的 mDNS/TCP 活动，再计入有效轮次；
- 每轮保留原始串口日志（含 `TLS-TRACE-*`、`AIRDROP-TLS-RESULT`、`AWDL-NETIF-TX-MODE`）；无效轮（无目标活动）单独记录，不计入成功率；
- 两个变体之间保持 iPhone 位置、AirDrop 面板状态、采集时长与是否重新打开 AirDrop 面板等条件尽量一致；
- 实验结束后恢复默认 `awdl_airdrop_tls` 镜像到板卡。

## 7. 主机测试与当前状态

- 主机测试：`ctest --test-dir tests/build --output-on-failure`，**9/9 通过**（原 8 项 + 新增 `awdl_tls_trace`）。
- 三套固件构建：默认、E1、E2 均零警告通过。
- **实机状态（2026-12-21）**：E1 已烧录到 COM5，`m4b_run15_e1_trace_batch_live.log` 为 75 秒无效轮：启动确认 `mode=batch`、随机实例 `754b599255b7`、TLS 监听就绪、初始可用堆 171,864 B / 5.5 秒最低 170,304 B；全程只选中非目标 AWDL 对端 `0a:ab:21:39:ee:a3`（RSSI −68 dBm），0 条 `AWDL-MDNS-Q`/`AWDL-MDNS-REPLY`、0 条 `AWDL-TCP-RX`、0 个 `TLS-TRACE` 块、0 次 TLS/HTTP。该轮不计入成功率，也不能用于判断时序假设。
- E2 尚未烧录。当前板卡保留 E1；取得 E1 有效轮后再按单变量顺序烧录 E2。若无法取得有效轮次，明确记录为等待目标 iPhone（`ea:93:60:95:eb:b3`）进入 AWDL/AirDrop 面板，不据此判断成功率。
