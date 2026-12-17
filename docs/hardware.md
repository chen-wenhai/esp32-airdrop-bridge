# 硬件与烧录

首期使用 ESP32-S3 开发板、Windows 电脑、iPhone 和 USB 数据线。ESP32-S3 支持 2.4 GHz Wi-Fi 和 Bluetooth LE，并提供 USB Serial/JTAG 和 USB OTG。板卡可能提供原生 USB 接口、USB 转串口接口或两者，按板卡说明选择烧录和监控端口。 [ESP32-S3 数据手册](https://documentation.espressif.com/esp32_s3_datasheet_en.pdf)

DevKitC-1 的原生 USB 口用于计划中的 CDC-NCM 网卡，使用支持数据的 USB 线连接 Windows。开发时可同时保留独立的 USB 转串口口，用当前的 `COM4` 烧录和查看日志。网卡原型首测 Windows 11，记录系统版本、实际驱动和 USB 插拔重连结果。 [DevKitC-1 板卡指南](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s3/esp32-s3-devkitc-1/user_guide_v1.1.html)

当前实验固件按 2 MiB Flash 布局构建，包含 NVS、PHY 初始化数据和一个应用分区。所用开发板至少需要 2 MiB Flash，默认配置使用片上 RAM。确认模组的 PSRAM 容量和类型后再配置相应的内存实验。

1. 记录板卡丝印、模组型号、Flash 容量与类型、PSRAM 容量与类型以及 USB 接口类型。
2. 使用 USB 数据线连接开发板，在 Windows 设备管理器查看新增的 COM 端口。若没有端口，确认线材支持数据，并按板卡说明安装对应 USB 转串口驱动或检查 USB Serial/JTAG 接线。
3. 首次上板先复制 ESP-IDF 官方 `examples/get-started/hello_world`，执行 `idf.py set-target esp32s3`，确认烧录和串口输出，再烧录本工程。按实际板卡说明处理 BOOT 与 RESET。若板子通过原生 USB 烧录且未看到日志，核对菜单中的控制台输出通道。UART 默认波特率为 115200。 [ESP-IDF Windows 工程指南](https://docs.espressif.com/projects/esp-idf/en/v6.1.1/esp32s3/get-started/windows-start-project.html)
4. 记录板型、端口、SDK 版本、启动日志及可用堆到 [实验日志](experiment-log.md)。
