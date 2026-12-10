# 硬件与烧录

首期使用现有 ESP32-C3 开发板、Windows 电脑、iPhone 和 USB 数据线。具体板型与 Flash 容量待实物确认。ESP32-C3 支持 2.4 GHz Wi-Fi 和 Bluetooth LE，并提供 USB Serial/JTAG。[ESP32-C3 数据手册](https://documentation.espressif.com/esp32-c3_datasheet_en.pdf)

固件按 2 MiB Flash 布局构建，包含 NVS、PHY 初始化数据和一个应用分区。所用开发板应至少有 2 MiB Flash。

1. 记录板卡丝印、模组型号、标称 Flash 容量和 USB 接口类型。
2. 使用 USB 数据线连接开发板，在 Windows 设备管理器查看新增的 COM 端口。若没有端口，确认线材支持数据，并按板卡说明安装对应 USB 转串口驱动或检查 USB Serial/JTAG 接线。
3. 首次上板先用 ESP-IDF 官方 `examples/get-started/hello_world` 验证目标、烧录和串口输出，再烧录本工程。按实际板卡说明处理 BOOT 与 RESET。默认串口波特率为 115200。[ESP-IDF Windows 工程指南](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32c3/get-started/windows-start-project.html)
4. 记录板型、端口、SDK 版本、启动日志及可用堆到 [实验日志](experiment-log.md)。
