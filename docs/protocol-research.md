# 协议研究

## S3 驱动能力对照

接口对照基于项目早期采用的 ESP-IDF v5.5.6 文档与头文件，以及 espDrop 的公开提交 `d80c71432e5e56ce0a6c8e1e9b2171d5028483ae`。当前构建环境为 ESP-IDF v6.1.1，全部实验配置已交叉编译通过。以下平台能力来自 SDK 声明和参考实现，仍以 [实机验证矩阵](awdl-validation.md) 的结果为准。

| 能力 | 当前代码或参考证据 | S3 验证项 |
| --- | --- | --- |
| 接收管理帧和数据帧 | 项目通过 `esp_wifi_set_promiscuous_rx_cb()` 计数并解析 AWDL PSF/MIF。被动配置使用 `WIFI_MODE_NULL`，解析器已有主机样本结果 | 先确认能捕获目标 iPhone 的 AWDL 同步帧，再记录定向数据帧与对端响应 |
| 发送原始帧 | `esp_wifi_80211_tx()` 要求 STA、AP 或 STA+AP 模式，支持部分管理帧和非 QoS 数据帧。帧长度为 24 至 1500 字节，建立 Wi-Fi 连接后要求使用驱动序号 | 分别核对发送接口、帧类型和连接前后的行为。记录 API 返回、空口观察和对端响应 |
| IPv6 数据交付 | espDrop 在 S3 上创建独立网络接口，经 `esp_netif_receive()` 注入接收数据，并依赖 lwIP 私有邻居表 | 验证 S3 对双向 IPv6 的真实交付。移植前确认邻居处理能否改用公共接口，或是否需要锁定 SDK 版本 |
| AWDL 与 USB 下载并行 | USB CDC-NCM 承载 Windows 侧 HTTP，SoftAP 关闭。AWDL 与 BLE 仍使用同一套射频资源 | 对比独立 AWDL、USB 空载和 USB 下载，记录响应、耗时与可用内存 |
| AirDrop 接收会话 | espDrop 记录了 S3 向 iPhone 的发件实测，接收研究另有 iPhone 向 Mac 的对照观察，其中确认和上传可跨连接 | 等双链路结果确定后，再用目标 iOS 版本验证发现、确认、上传及实际封装 |

[ESP-IDF v5.5.6 Wi-Fi 头文件](https://github.com/espressif/esp-idf/blob/v5.5.6/components/esp_wifi/include/esp_wifi.h) · [v5.5 S3 Wi-Fi 指南](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-guides/wifi.html) · [espDrop 网络适配源码](https://github.com/Krydix/espDrop/blob/d80c71432e5e56ce0a6c8e1e9b2171d5028483ae/core/src/awdl_netif.c) · [espDrop 接收研究](https://github.com/Krydix/espDrop/blob/main/docs/receive-flow.md)

## 2026-12-18 原生发现观察

- 已独立实现并实机发送匿名 Everyone 配置的 AirDrop mDNS 公告：服务 `_airdrop._tcp.local`，实例 `<12位十六进制>._airdrop._tcp.local`，SRV 目标 `s3bridge.local`、端口 8771，TXT `flags=136`，AAAA 为本机链路本地地址。公告作为 AWDL 承载的 IPv6 组播 UDP 发送，UDP 校验和经独立主机测试。
- 目标 iPhone 在原生 AirDrop 面板打开时会发出 `_airdrop._tcp.local` mDNS 查询；本机解析到该查询并在 0–20 ms 内回送公告（驱动返回 `ESP_OK`）。同样已发出带 PTR/SRV/TXT 服务响应 TLV 的 MIF，并成功启动 Apple Continuity manufacturer data（`4c 00 05 12` ... version1、零短哈希）的 BLE 广播。但 iPhone 原生面板仍未把 S3 列为设备。下一步需对照 espDrop receiver-oracle/其他接收者在同一 iPhone 上的抓包，确认缺失字段、角色或身份层要求；本轮不把这些发送成功等同于发现成功。

## 后续协议证据

| 待验证项 | 需要留下的证据 |
| --- | --- |
| Wi-Fi 被动接收 | 固定信道、已知测试流量与管理帧和数据帧计数 |
| 公共原始帧接口 | 驱动版本、支持的帧类别及受控试验结果 |
| AWDL 链路 | 信道和时序能力、邻居状态及 IPv6 链路连通性 |
| 原生设备发现 | iPhone 型号、iOS 版本和原生 AirDrop 列表中的发现记录 |
| AirDrop 接收 | 发起与确认会话、TLS 资源占用及真实小文件接收 |
| 浏览器中继 | 并行链路行为、有界内存峰值、断线清理、文件长度和 SHA-256 |

Espressif 公开接口文档列出了 `esp_wifi_80211_tx()` 支持的帧类别，并说明加密帧及 QoS 帧不受支持。被动计数只能作为接收能力的初步证据。ESP32-S3 的 Wi-Fi 与 BLE 共享 2.4 GHz 射频，官方共存表将 SoftAP 有客户端时配合 BLE 的表现标为可能不稳定，需按实验对比。 [Wi-Fi 驱动文档](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/wifi-driver/wifi-vendor-features.html) · [v5.5 射频共存文档](https://docs.espressif.com/projects/esp-idf/en/release-v5.5/esp32s3/api-guides/coexist.html)

参考项目分别用于调研嵌入式 AWDL、外部射频桥和浏览器侧实现。espDrop 提供 S3 独立链路对照，AirBridge 提供 USB 串口传输参考。本项目的 USB CDC-NCM 网卡和 HTTP 下载按实机矩阵单独验收。 [espDrop](https://github.com/Krydix/espDrop) · [omdrop-owl-windows](https://github.com/dantdmdarealguy/omdrop-owl-windows) · [AirBridge](https://github.com/tianrking/AirBridge)
