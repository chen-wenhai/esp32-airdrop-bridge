# 主机侧工具

本目录是主机端调试、采集与离线分析脚本，不参与固件/Kconfig/测试构建。脚本多面向早期 M4-B / E14 实验；采集与输出默认写入 `logs/`（已被 `.gitignore` 忽略，不属于版本库）。

| 文件 | 用途 | 依赖 |
| --- | --- | --- |
| `capture_m4b.py` | 通过 UART/USB-Serial-JTAG 采集带主机时间戳的串口日志（可复位板卡），用于 M4-B/R6 实机轮次 | Python 3、`pyserial` |
| `capture_upload_body.py` | 从串口日志的 `UPLOAD_CAPTURE_*` 标记解析并保存原始 `/Upload` body 到 `logs/upload_capture/`（本地、可能含隐私） | Python 3、`pyserial`（缺失时仅能处理已有日志） |
| `analyze_m4b_trace.py` | 离线汇总 `TLS-TRACE-BEGIN/END` 证据，按连接统计 BIO/TCP 读写与窗口关系 | Python 3 标准库 |
| `analyze_dvzip_capture.py` | 离线分析捕获的 x-dvzip body：块偏移/长度/Adler/哈希，可选导出拼接后的 CPIO 流 | Python 3 标准库 |
| `analyze_sender_perf.py` | 解析 R16+ 串口日志的 `SENDER-UPLOAD-BEGIN/SENT/RESULT`，汇总纯 payload 发送与完整 Upload 吞吐的中位数/范围、成功/失败计数 | Python 3 标准库 |
| `experiment.ps1` | 早期单点实验的 build / menuconfig / flash-monitor 助手，仅覆盖 `ble_scan`、`wifi_ap`、`wifi_raw_frame`、`awdl_tx`、`awdl_echo`、`ble_wifi_coexist` | 已激活的 ESP-IDF v6.1.1 PowerShell |

当前产品双向固件的构建与烧录不使用 `experiment.ps1`，请按仓库根 [README](../README.md#构建与烧录) 的 overlay 链执行。脚本用法可加 `-h` / `--help` 查看；早期实验背景见 [docs/experiment-log.md](../docs/experiment-log.md) 与 [docs/m4b-tls-timing-experiment.md](../docs/m4b-tls-timing-experiment.md)。
