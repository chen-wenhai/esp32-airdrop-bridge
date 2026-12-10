# BLE 广播和 GATT

从项目根目录运行，替换开发板串口。

```powershell
.\tools\experiment.ps1 -Experiment ble_scan -Port COM5 -Task flash-monitor
```

1. 确认串口出现 `advertising as C3-Bridge-Lab`。
2. 在 BLE 调试工具中搜索 `C3-Bridge-Lab` 并连接。iOS 系统蓝牙列表不一定显示通用 BLE 外设，可用具备扫描和读特征功能的调试工具。
3. 在服务 `c3a10001-48bd-4e7c-a994-2f7eca0b8c10` 中读取特征 `c3a10002-48bd-4e7c-a994-2f7eca0b8c10`，应返回 `C3 BLE lab`。
4. 断开后再次搜索并连接。记录发现、GATT 读取、重连结果及堆内存。
