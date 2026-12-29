# R16 性能优化审计与测量计划

> 状态：已完成两项可安全验证的代码级优化、增加纯 Upload 边界日志与分析脚本；**未烧录、未做本轮真机吞吐测量**。本文区分已有实机证据、代码推理与待验证项，不把主机测试或编译通过描述成吞吐提升。

## 1. 已有实机基线与证据

- Receiver（旧固件）：真实 `IMG_2604.JPG` 1,016,681 B 两次保存约 26.748 s / 27.121 s，平均约 37.1 / 36.6 KiB/s；采样短时峰值约 138 KiB/s、间隔常为 0 B/s，呈 AWDL 突发（README / 历史实机日志）。
- Sender（旧固件）：164,684 B 文件约 65.4 s（约 2.5 KiB/s）；此前 64/64 缓冲实验约 78.8 s，已回退到接收窗口 65535 B / 发送缓冲 32768 B（README、`sdkconfig.usb_r6_duplex.defaults`）。
- 历史实验表明发现/TLS 首连接与 AWDL 同步窗口是主要瓶颈；已有 `tx_drain_task`、BATCH/SPLIT_FLIGHT/IMMEDIATE_AFTER_FLIGHT/SAME_WINDOW_POST_FLIGHT、PLL/hybrid cadence、mDNS 即时/合并回复、preempt 阈值等多轮实机 A/B 或阴性回退（`docs/esp32drop-port.md`、`docs/status-history.md`）。
- 规格非目标明确指出：**协议正确性未验证前，不盲目修改 TCP_WND、TCP_SND_BUF、TCP_NODELAY 或 AWDL 参数**。本轮遵循该约束，不调整已回退的实验值。

## 2. 本轮代码级优化

### 2.1 Sender HTTP chunk 写入合并（提交 `6197a81`）

**改动前**：`airdrop_sender_session.c` 的 `send_http_chunk()` 对每个上传 chunk 分别调用 3 次 `transport_send_all()`：

1. chunk 十六进制前缀 + CRLF；
2. payload；
3. 结尾 CRLF。

TLS transport 的 `tls_send_all()` 又把每次调用切成 ≤2 KiB 的 `mbedtls_ssl_write()`。因此每个 4 KiB 数据切片至少产生 4 次 TLS 写调用/多次 WANT 轮询；4 B stored-dvzip 块头、CPIO header/trailer 等小片段还有额外小写入。

**改动后**：

- `send_http_chunk_buffered()` 将 `prefix + payload + CRLF` 拼进调用者提供的 4096 B session scratch（复用原 `scratch->received`，上传写阶段不用于接收；上传响应读取时再复用），**一次 `transport_send_all()`** 交给 TLS。
- `SENDER_STREAM_SLICE_BYTES` 从 4096 调整为 4080 B，保证 4080 B payload + 最大 framing（十六进制长度前缀+两处 CRLF）严格放入 4096 B 缓冲；不增加堆或任务栈占用。
- HTTP chunked 线上字节语义不变（chunk 边界从 4096 变为 4080，解码后的 CPIO/dvzip body 完全相同）；stored-dvzip 128 KiB 块粒度、`TotalBytes` 计算不变。
- 主机测试 `test_airdrop_sender_session.c` 的 Ask→Upload 固定夹具（278 B CPIO）transport 写调用由 **10 次降为 6 次**：
  Ask head/body 2 + Upload head 1 + 合并后的 4 B block-header chunk 1 + 合并后的 payload chunk 1 + final zero chunk 1。
- 预期收益：减少 Sender Upload 的 TLS 写调用次数与小片段写入开销（每个 4080 B 数据切片从 3 次 transport send 变 1 次，TLS 写从 prefix/data/suffix 的多记录变为 2 条 2 KiB 记录）；**实际吞吐提升幅度未在真机测量**，取决于 AWDL 窗口、iPhone ACK 与 lwIP 队列等瓶颈。

### 2.2 BLE 唤醒提前停止（提交 `281a9ee`）

**改动前**：Web Sender 开始任务时调用 `ble_airdrop_start(20000)`，cleanup task 只在完整 20 s 窗口到期后停止广告并 `nimble_port_stop()/nimble_port_deinit()`；即使已选定 iPhone 或任务取消/失败，BLE 仍在剩余窗口内与 AWDL 共享射频并占用控制器资源。

**改动后**：

- `ble_airdrop.h/.c` 新增 `ble_airdrop_stop()`：复用既有 cleanup task/生命周期锁，将 deadline 置 0 并置 `wake_cancelled`；cleanup task 在下一次 100 ms 轮询中提前停止广告、停止并反初始化 NimBLE 控制器（不新增任务/堆）；`on_sync` 检查 `wake_cancelled`，避免停用请求与 host sync 竞态时又启动完整 20 s 广告。
- `airdrop_sender_service.c` 在以下路径调用：选定 peer 后（继续 TCP/TLS/Ask/Upload 前）、发现超时/失败、取消清理 `discard_staged_after_cancel()`。这样通常能在进入连接/传输前释放 BLE 控制器，减少后续与 AWDL/TCP/TLS 的射频/CPU 竞争。
- 不改变 BLE 广告内容/时长配置（默认 20 s 仍用于等待用户选定目标），也不改变 Wi-Fi/AWDL 参数。cleanup 是异步的（通常 ≤100 ms + NimBLE teardown），不是硬实时保证。
- 尚未用功耗仪或吞吐测量量化收益；需真机验证 `AirDrop BLE wake window elapsed, releasing controller` / `AirDrop BLE cleanup` 日志出现在选定目标后而非 20 s 后。

## 3. 审计但本轮未修改的部分

| 项 | 现状 | 本轮决策 |
| --- | --- | --- |
| TCP_NODELAY | Sender `connect_tcp()` 已设置并检查 `setsockopt` 返回值；Receiver `handle_connection()`/`dual_slot_setup()` 也设置了 TCP_NODELAY（返回值未检查） | 保持现有值/行为，不重复调参；未把 `setsockopt` 结果变化当作性能收益 |
| TCP_WND / SND_BUF | 当前 duplex 默认 65535 / 32768；64/64 实验更慢（约 78.8 s）已回退 | 不修改；规格禁止盲目调整 |
| TCP ACK 快路径 | 已有纯 ACK 最小帧长 74 B 快路径与 `awdl_netif` 分类逻辑，历史实机已稳定 | 无新证据不改 ACK/重传逻辑 |
| AWDL TX 调度 | 已有 `tx_drain_task`、BATCH/SPLIT_FLIGHT/SAME_WINDOW_POST_FLIGHT、mDNS 即时/合并、cadence 等大量实机实验；IMMEDIATE/GATED 等并非普遍更优 | 不改变默认参数/调度；避免破坏稳定基线 |
| Wi-Fi / BLE 共存参数 | 当前 BLE 用于唤醒，AWDL 使用 Wi-Fi 射频；README 记录双向固件发送期约 55 KiB 内部 RAM | 仅做 BLE 提前释放；不调整 Wi-Fi 功率/PS/缓冲区 |
| Receiver relay | 固定 32 KiB ring + 16 KiB tinfl 字典；R14 逐文件复用 | 不改容量；性能瓶颈主要在 AWDL 突发而非 USB HTTP |

## 4. 新增低开销测量

- `airdrop_sender_service.c` 的 `report_progress()` 增加两个一次性日志（不按 chunk 打印）：
  - `SENDER-UPLOAD-BEGIN bytes=<total>`：`/Upload` 开始（`AIRDROP_SENDER_PROGRESS_UPLOAD_BEGIN`），此时已排除 BLE 唤醒、mDNS 发现、TCP/TLS 建连、`/Ask` 以及 iPhone 接受等待；
  - `SENDER-UPLOAD-SENT bytes=<total>`：最后一个原始文件字节已交给 chunk/dvzip writer 后（在 CPIO `TRAILER`、HTTP 终止零块与 Upload 响应等待之前）。
- `tools/analyze_sender_perf.py` 解析串口日志中的 `SENDER-UPLOAD-BEGIN / SENDER-UPLOAD-SENT / SENDER-RESULT`，按文件/总体输出：
  - **payload send**：`BEGIN→SENT` 的原始文件字节吞吐（最接近纯文件数据发送性能）；
  - **upload wall**：`BEGIN→RESULT` 的完整 Upload 吞吐（包含 `TRAILER`、终止块与 HTTP 200 等待）；
  - 成功/失败次数、median/min/max KiB/s。旧固件日志无 BEGIN 标记时给出提示并跳过。
- 用法示例：

```powershell
py tools\analyze_sender_perf.py --verbose logs\r16_sender_perf_*.log
```

- 注意：`SENDER-UPLOAD-SENT` 在 session 写循环完成最后一片原始数据时触发，其后仍会写少量 CPIO trailer/终止块；吞吐分母为 `BEGIN→SENT` 的毫秒差，不包含这些收尾和响应等待。该日志本身在持有/释放 service lock 边界外只打印一次，不改变进度语义；日志开销很小但不为零，评估时应在同一串口波特率/日志配置下比较。
 
## 5. 本轮验证边界

- 主机 MinGW CTest **35/35** 通过（含 Sender session Send 次数 10→6、stream mock 解码字节不变、R15 取消/结果分类、R14/R12 回归）。
- `tools/analyze_sender_perf.py` 用合成日志验证：预期 payload 50 KiB/s、wall 40 KiB/s、失败统计正确。
- ESP-IDF v6.1.1 完整构建通过（duplex overlay 链）：`s3_bridge_usb_ncm.bin` **1,276,048 B / sha256 `5CD0F90865DF3B75E5ECB7F89D72BB912BDB38DD6AC6E7B193E4F44EED347AB0`**；修改文件无新增告警（仅既有 AWDL 3 条 unused 告警）。构建日志与目录已清理。
- **未烧录、未做真实 iPhone 互操作/吞吐/功耗测量**。主机 mock 只证明写入调用次数与线上字节/解析正确，不证明真机速度提升。

## 6. 真机性能验证计划（合入/烧录后）

遵循规格 §17.3：固定设备、iOS 版本、距离、文件/方向/配置；性能实验至少重复 5 次，报告中位数、范围与失败率；纯 Upload 吞吐排除 BLE 唤醒、发现、TLS 建连和用户等待。

1. **正确性回归**：单文件发送（如 164,684 B `send_test_164k.png` 或等效测试文件）Ask 200 / Upload 200，iPhone 原生接收保存，核对 SHA-256；再跑一次取消路径，确认 `SENDER-BLE stop after_peer=1` 与 `AirDrop BLE cleanup ...` 出现在选定 peer 后（正常应早于旧 20 s 截止）。
2. **纯 Upload 基线对照**：用新日志/分析脚本分别采集优化前后镜像（旧候选可从本地 `logs/` 固件备份找到同协议基线；若基线只有旧日志无 UPLOAD-BEGIN，则先在新镜像上做 `--no-early-ble`/旧写入路径对照不可行时，以本合同基线已知 2.5 KiB/s 只作参考，不冒充同轮 A/B）。至少 5 次成功，记录 `BEGIN→SENT` 与 `BEGIN→RESULT` 的中位数/范围/失败率。
3. **BLE 资源**：串口验证选定目标后广告结束与 controller cleanup 日志；确认取消/目标超时不会等到 20 s；观察是否影响 mDNS 目标选择/重试成功率和发送期内部 RAM/任务栈水位（`SENDER-RESULT`/heap probe 可用既有探针配置测量）。
4. **失败/取消/不确定**：R15 的取消、拒绝、Upload 响应丢失路径回归；确保 BLE stop 不阻碍下一次发送的 `ble_airdrop_start()` 重新初始化。
5. **连续 20 次 / 10 分钟**：成功/失败/取消混合后无任务残留、无堆下降趋势；若某次取消后立即重发，确认 NimBLE teardown/start 周期没有竞态失败。
6. **不声称**：在本轮未烧录测量前，不得把 10→6 写调用或 BLE 提前释放写成“吞吐已提升 X%”或“已验证功耗改善”。

## 7. 回退与风险

- 若 chunk 合并出现异常，可回退提交 `6197a81`：恢复每个 HTTP chunk 三次 transport send 与 4096 B 切片，线上语义/既有解析完全一致。
- 若 BLE 提前 stop 影响目标选择竞态或清理任务，回退提交 `281a9ee`：恢复 20 s 自然到期清理（`ble_airdrop_stop()` 变为空操作语义），Sender 其余功能不受影响。
- 主要风险：BLE `ble_airdrop_stop()` 与 `on_sync`/cleanup 的竞态需真机压测；cleanup task 100 ms 轮询意味着提前停止不是即时；`SENDER-UPLOAD-SENT` 时间点不含 trailer/final chunk，解读吞吐时需与 wall 指标区分。
- AWDL TX/ACK/TCP 窗口参数仍保持此前实机稳定基线；若后续要调，必须先有可复现 A/B 数据与失败率，不得以理论值盲改。
