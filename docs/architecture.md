# 软件架构

## 当前固件

| 组件 | 输入和职责 | 输出 |
| --- | --- | --- |
| `main` | 根据实验配置初始化 NVS、启动所需组件 | 启动、堆内存和实验诊断日志 |
| `ble_manager` | 初始化 NimBLE、维护普通广播和一个 GATT 连接 | BLE 设备名和只读测试特征 |
| `wifi_manager` | 根据实验启动 SoftAP 或固定信道被动监听 | AP 地址与连接数，或分类型帧计数 |
| `http_server` | 读取可选的热点客户端计数，通过流缓冲发送分块测试数据 | `GET /` 状态页、`GET /api/status` JSON、`GET /demo-download` 附件 |

SoftAP 和独立的 [USB 网卡实验](../experiments/usb_ncm/README.md)复用 HTTP 服务。Wi-Fi 被动接收回调仅更新计数，日志由主任务定时输出。两种 Wi-Fi 工作方式通过实验配置互斥。

## 目标数据路径

```text
iPhone 原生 AirDrop → AWDL → AirDrop 接收 → 有界数据流 → HTTP → USB CDC-NCM → Windows 浏览器
```

| 后续组件 | 接口边界 |
| --- | --- |
| [awdl_research](../firmware/components/awdl_research/README.md) | 验证驱动、信道同步和邻居链路，输出可用于后续实验的链路证据 |
| [airdrop_protocol](../firmware/components/airdrop_protocol/README.md) | 处理发现、会话和文件协议，并将解析后的数据块交给流模块 |
| USB 网卡 | 在 S3 的原生 USB OTG 口通过 TinyUSB 提供 CDC-NCM，接入 ESP-NETIF，并报告链路与 IP 状态 |

USB 链路使用点对点 IPv4 网络。原型优先通过 DHCP 为 Windows 分配地址，USB 接口无需默认网关和互联网转发。HTTP 服务复用现有状态页和流式下载接口，链路状态由当前接收端网络接口提供。USB 模式关闭 SoftAP，设备侧 Wi-Fi 用于 AWDL，BLE 仍与 Wi-Fi 共享射频。原型先验证 Windows 11 的系统驱动，再测下载负载下的 AWDL 响应和 RAM。浏览器上传可复用 USB 上的 HTTP 链路，后续反向传输仍需实现 AirDrop 发送端。 [ESP32-S3 USB Device 文档](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/peripherals/usb_device.html) · [Windows 内置 USB 类驱动](https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/supported-usb-classes)

[stream_manager](../firmware/components/stream_manager/README.md) 已提供独立的单路缓冲核心，支持固定 RAM、FIFO、背压、长度校验和取消。接入 AirDrop 接收与 HTTP 下载时，由会话控制方管理上下游连接、串行化缓冲操作并通知等待方。

模拟下载以 256 字节为一块生成数据，与 HTTP 发送共用一次同步调用链。每个请求使用 256 字节环形缓冲和 256 字节工作块。写入连接失败时取消传输；所有数据成功发送后才发送 HTTP 结束块。

浏览器先准备下载。发送侧产出数据块后写入有界缓冲，缓存满时上游暂停读取，超时或断开时取消同一会话并释放缓存。验收记录发送和接收长度及 SHA-256。设备侧采用固定容量的协议和数据缓冲，避免为完整文件建立中间副本。
