# Wi-Fi 被动帧计数

从项目根目录运行，替换开发板串口。

```powershell
.\tools\experiment.ps1 -Experiment wifi_raw_frame -Port COM5 -Task flash-monitor
```

固件在固定信道进入被动监听，默认为信道 6。串口每五秒输出管理帧与数据帧增量。用自己的 AP 及客户端产生同信道的可控流量，对比空闲和活跃时窗口内的计数。实验仅累计帧类别，不读取载荷。

本实验验证公共驱动的接收路径。后续原始帧发送、AWDL 同步和链路验证需要分别记录结果。
