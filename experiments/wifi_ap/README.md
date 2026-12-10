# Wi-Fi SoftAP 和 HTTP

从项目根目录运行，替换开发板串口。

```powershell
.\tools\experiment.ps1 -Experiment wifi_ap -Port COM5 -Task flash-monitor
```

连接 `C3-Bridge-Lab`，默认口令 `C3BridgeLab`，然后打开串口日志中的 URL。确认主页显示一个已连接客户端，`/api/status` 返回 JSON。断开并重连热点，核对串口连接日志和页面恢复情况。此配置用于采集共存实验的 Wi-Fi 基线。
