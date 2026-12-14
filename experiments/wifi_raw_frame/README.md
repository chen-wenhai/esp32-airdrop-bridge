# Wi-Fi 被动帧计数

从项目根目录运行，替换开发板串口。

```powershell
.\tools\experiment.ps1 -Experiment wifi_raw_frame -Port COM5 -Task flash-monitor
```

固件在固定信道进入被动监听，默认为信道 6。串口每五秒输出管理帧、数据帧和 AWDL PSF/MIF 增量。无法解析的 AWDL 长度或版本单独计数。检测到同步参数时，输出一条摘要，优先选取最近的带信道序列样本。摘要包含实际接收信道、RSSI、接收时间戳和帧中的同步参数。有可用信道序列时，额外报告时隙数及接收信道的时隙掩码。摘要使用原始时间戳，不包含设备地址或帧载荷。

先用自己的 AP 及客户端产生同信道的可控流量，对比普通帧计数。再打开目标 iPhone 的原生 AirDrop 界面，记录多个窗口的 PSF/MIF 计数和同步摘要。若只看到普通帧，核对接收信道、iPhone 状态和对照端是否能观察到同一个场景。

本实验验证公共驱动的接收路径。主机回放见 [AWDL 研究](../../firmware/components/awdl_research/README.md)。后续原始帧发送、AWDL 同步和双向链路验证见 [实机验证矩阵](../../docs/awdl-validation.md)。
