# 变更记录

## 2026-12-14 · 有界流缓冲、USB 网卡和 AWDL 接收证据

- 新增 `awdl_research` 解析器和主机测试，`wifi_raw_frame` 输出 AWDL PSF/MIF 计数与同步摘要。
- 新增 `stream_manager` 有界 RAM 单路缓冲，状态页提供 64 KiB 模拟文件的分块下载。
- 新增 `usb_ncm` 独立实验，经原生 USB OTG 提供 CDC-NCM 网卡和 DHCP 地址分配。
- 补充 [S3 实机验证矩阵](docs/awdl-validation.md) 和 M2.1 三轮被动接收记录。

## 2026-12-10 · 目标硬件调整

- 将默认构建目标和上板验收切换至 ESP32-S3，实验构建按芯片目标隔离。
- 以 espDrop 的 S3 探测配置作为独立 AWDL 对照，继续验证自建热点并行。

## 2026-12-10 · 工程初始化

- 创建 ESP-IDF 固件工程与独立实验配置。
- 加入普通 BLE 广播、只读 GATT、SoftAP、HTTP 状态页与堆内存日志。
- 加入共存实验和固定信道被动帧计数。
- 收录项目计划书、模块边界、硬件说明、协议研究与实验记录。
