# ESP32-C3 AirDrop Bridge

研究 ESP32-C3 能否独立接收 iPhone 原生 AirDrop，并通过自建 Wi-Fi 将文件流式转给 Windows 上的 Edge 或 Chrome。目标是离线运行，接收端只用浏览器，中继设备仅使用有界 RAM 缓冲。

当前是无线基础实验。固件提供 BLE 广播和只读 GATT、Wi-Fi SoftAP 和 HTTP 状态页、BLE/Wi-Fi 共存，以及独立的被动 Wi-Fi 帧计数。原生 AirDrop 发现与文件接收处于研究阶段。

四套配置均已通过 ESP32-C3 交叉编译和分区大小检查，烧录及无线行为待上板验证。构建结果见 [实验日志](docs/experiment-log.md)。

## 快速开始

使用 ESP-IDF **v5.5.6** 作为开发基线。打开已激活工具链的 ESP-IDF PowerShell，在项目根目录运行以下命令。串口请替换为实际的 COM 号。板型和串口识别见 [硬件说明](docs/hardware.md)。[ESP-IDF Windows 工程指南](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32c3/get-started/windows-start-project.html)

```powershell
idf.py --version
.\tools\experiment.ps1 -Experiment ble_wifi_coexist
.\tools\experiment.ps1 -Experiment ble_wifi_coexist -Port COM5 -Task flash-monitor
```

1. Windows 连接热点 `C3-Bridge-Lab`，实验口令为 `C3BridgeLab`。
2. 在 Edge 或 Chrome 打开 `http://192.168.4.1/`，实际地址以串口日志为准。页面显示热点客户端数、当前可用堆和最低可用堆。
3. 使用 BLE 调试工具检查同名广播和只读 GATT 特征。实验工具只用于测量，最终 iPhone 端验收使用原生 AirDrop。

串口监视器按 `Ctrl+]` 退出。修改热点参数可运行 `.\tools\experiment.ps1 -Experiment ble_wifi_coexist -Task menuconfig`，在 **C3 AirDrop Bridge** 菜单中设置，再重新编译并烧录同一实验配置。

## 实验

| 配置 | 用途 |
| --- | --- |
| [ble_scan](experiments/ble_scan/README.md) | 由外部 BLE 中央设备扫描 C3 广播并读取 GATT |
| [wifi_ap](experiments/wifi_ap/README.md) | 验证 SoftAP、HTTP 页面和状态接口 |
| [ble_wifi_coexist](experiments/ble_wifi_coexist/README.md) | 对比单无线和共存时的连接、HTTP 请求与堆内存 |
| [wifi_raw_frame](experiments/wifi_raw_frame/README.md) | 固定信道被动统计管理帧和数据帧 |

四种配置共用 `firmware/` 下的 ESP-IDF 工程，构建产物和本地配置各自保存在 `firmware/build/<实验名>/`。

## 项目文档

- [项目计划书](PROJECT_PLAN.md)
- [架构与模块边界](docs/architecture.md)
- [硬件与串口确认](docs/hardware.md)
- [协议研究](docs/protocol-research.md)
- [实验日志](docs/experiment-log.md)
- [变更记录](CHANGELOG.md)
