# BLE 与 Wi-Fi 共存

从项目根目录运行，替换开发板串口。

```powershell
.\tools\experiment.ps1 -Experiment ble_wifi_coexist -Port COM5 -Task flash-monitor
```

1. 先分别完成 [BLE](../ble_scan/README.md) 和 [Wi-Fi AP](../wifi_ap/README.md) 基线。
2. 保持 Windows 连接热点，用 BLE 调试设备扫描、连接、读取并断开。
3. 在同一个约定时段内反复刷新浏览器状态页并重复 GATT 读取。两端统计请求尝试数、成功数、超时和重连，并记录串口的最低堆及最大内部连续块。
4. 保持测试时长、距离和信道一致，对比独立功能与共存的记录。HTTP 超时和 GATT 读取失败属于应用层观测，若需测量空口丢包，应使用独立的射频测量方案。
