# 协议研究

| 待验证项 | 需要留下的证据 |
| --- | --- |
| Wi-Fi 被动接收 | 固定信道、已知测试流量与管理帧和数据帧计数 |
| 公共原始帧接口 | 驱动版本、支持的帧类别及受控试验结果 |
| AWDL 链路 | 信道和时序能力、邻居状态及 IPv6 链路连通性 |
| 原生设备发现 | iPhone 型号、iOS 版本和原生 AirDrop 列表中的发现记录 |
| AirDrop 接收 | 发起与确认会话、TLS 资源占用及真实小文件接收 |
| 浏览器中继 | 并行链路行为、有界内存峰值、断线清理、文件长度和 SHA-256 |

Espressif 公开接口文档列出了 `esp_wifi_80211_tx()` 支持的帧类别，并说明加密帧及 QoS 帧不受支持。被动计数只能作为接收能力的初步证据。ESP32-C3 的 Wi-Fi 与 BLE 共享 2.4 GHz 射频，官方共存表将 SoftAP 有客户端时配合 BLE 的表现标为可能不稳定，需按实验对比。 [Wi-Fi 驱动文档](https://docs.espressif.com/projects/esp-idf/en/latest/esp32c3/api-guides/wifi-driver/wifi-vendor-features.html) · [v5.5.6 射频共存文档](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32c3/api-guides/coexist.html)

参考项目分别用于调研嵌入式 AWDL、外部射频桥和浏览器侧实现。记录引用的版本、目标芯片和实测环境，再判断能否用于 C3。 [espDrop](https://github.com/Krydix/espDrop) · [omdrop-owl-windows](https://github.com/dantdmdarealguy/omdrop-owl-windows) · [AirBridge](https://github.com/tianrking/AirBridge)
