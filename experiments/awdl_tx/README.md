# AWDL 发送探测实验

在保持 SoftAP 关闭的前提下，让 ESP32-S3 按固定周期在指定信道发送受控的 AWDL 同步帧（PSF），同时保留被动接收计数。本实验用于 M2.2：分别记录驱动返回、发送结果和空口证据。

## 与被动监听的区别

被动监听使用 `WIFI_MODE_NULL`，只能接收，不能发送。`esp_wifi_80211_tx()` 要求 Wi-Fi 模式为 station、AP 或 station/AP，因此本实验改用 **station 模式但不出站**：没有 SSID，不连接任何网络，射频保持在固定信道。接收侧仍是同一个混杂模式回调，计数和同步摘要的格式与被动监听一致。

副作用：station 模式会周期性发送 probe request。对比时要把这些普通管理帧与本实验发出的 AWDL 动作帧分开统计，日志中的 `psf`/`mif` 只统计可解析的 AWDL 动作帧。

## 构建与烧录

使用 ESP-IDF **v6.1.1**，打开已激活工具链的 ESP-IDF PowerShell，在项目根目录运行。该配置已在 v6.1.1 下交叉编译通过，尚未上板验证。串口替换为实际 COM 号。

```powershell
.\tools\experiment.ps1 -Experiment awdl_tx
.\tools\experiment.ps1 -Experiment awdl_tx -Port COM5 -Task flash-monitor
```

探测周期和信道在 **S3 AirDrop Bridge** 菜单中设置：`AWDL probe interval (ms)` 默认 100，`Wi-Fi channel` 默认 6。

```powershell
.\tools\experiment.ps1 -Experiment awdl_tx -Task menuconfig
```

## 判定证据

每五秒的串口输出包含两组信息。

1. `RX since last report` 与 `AWDL` 摘要：接收侧计数，格式与 [被动帧计数](../wifi_raw_frame/README.md) 相同。
2. `TX probe: built=... sent=... failed=... last_error=...`：发送侧计数。

`built` 是组帧次数，`sent` 是驱动返回 `ESP_OK` 的次数，`failed` 含驱动拒绝，`last_error` 保留最近一次非零返回码。这三项只证明驱动接受了帧，**不等于空口已经发出，也不等于对端收到**。

通过条件按 [S3 实机验证矩阵](../../docs/awdl-validation.md) 的 M2.2 执行：分别记录驱动返回、发送完成和空口证据。建议同时用独立抓包设备在相同信道观察，确认动作帧确实出现在空口；只有 `sent` 增长而抓包无对应帧时，仍记为待验证。

## 已知限制

- 帧内的 `phy_tx`、`target_tx` 使用本机单调计时器，不是与对端对齐的 AWDL 时钟。它只让数值递增，不构成同步。
- 帧内同步参数为固定值（AW 周期 16 TU、动作周期 110 TU、信道取配置值），未实现信道序列 TLV。
- 源地址和 BSSID 使用本机 station 接口地址，目的地址为广播。未实现目标 iPhone 的定向寻址。
- 本实验只验证发送路径，不验证 AirDrop 会话或文件接收。

后续 M2.3 双向 IPv6 需要在此基础上增加数据帧发送与邻居处理，见 [协议研究](../../docs/protocol-research.md)。
