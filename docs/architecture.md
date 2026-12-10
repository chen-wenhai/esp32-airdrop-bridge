# 软件架构

## 当前固件

| 组件 | 输入和职责 | 输出 |
| --- | --- | --- |
| `main` | 根据实验配置初始化 NVS、启动所需组件 | 启动、堆内存和实验诊断日志 |
| `ble_manager` | 初始化 NimBLE、维护普通广播和一个 GATT 连接 | BLE 设备名和只读测试特征 |
| `wifi_manager` | 根据实验启动 SoftAP 或固定信道被动监听 | AP 地址与连接数，或分类型帧计数 |
| `http_server` | 接收浏览器 HTTP 请求并查询 Wi-Fi 状态 | `GET /` 状态页和 `GET /api/status` JSON |

HTTP 服务只在 SoftAP 实验中启动。Wi-Fi 被动接收回调仅更新计数，日志由主任务定时输出。两种 Wi-Fi 工作方式通过实验配置互斥。

## 目标数据路径

```text
iPhone 原生 AirDrop → AWDL → AirDrop 接收 → 有界数据流 → HTTP 下载 → Windows 浏览器
```

| 后续组件 | 接口边界 |
| --- | --- |
| [awdl_research](../firmware/components/awdl_research/README.md) | 验证驱动、信道同步和邻居链路，输出可用于后续实验的链路证据 |
| [airdrop_protocol](../firmware/components/airdrop_protocol/README.md) | 处理发现、会话和文件协议，并将解析后的数据块交给流模块 |
| [stream_manager](../firmware/components/stream_manager/README.md) | 协调一个发送会话和一个下载会话，管理有界 RAM、背压、结束与取消 |

浏览器先准备下载。发送侧产出数据块后写入有界缓冲，缓存满时上游暂停读取，超时或断开时取消同一会话并释放缓存。验收记录发送和接收长度及 SHA-256。设备侧采用固定容量的协议和数据缓冲，避免为完整文件建立中间副本。
