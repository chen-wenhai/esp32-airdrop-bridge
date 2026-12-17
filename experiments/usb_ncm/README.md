# USB CDC-NCM 网卡实验

ESP32-S3 通过原生 USB 口为 Windows 11 提供网卡。S3 的地址为 `192.168.73.1`，通过 DHCP 给 Windows 分配地址，USB 接口不提供默认网关或 DNS。实验复用 HTTP 状态页和 64 KiB 测试附件，Wi-Fi 与 BLE 均关闭。

在启用了 ESP-IDF v6.1.1 的 PowerShell 中从仓库根目录构建。该工程已在 v6.1.1 下交叉编译通过，上板结果见 [实验日志](../../docs/experiment-log.md)。

```powershell
idf.py -C experiments/usb_ncm build
```

将 USB 转串口连接到开发板的 **UART** 口，再用实测的 COM 号替换以下示例中的 `COM4`。另一根数据线连接开发板的 **USB** 口，用于 USB 网卡。

```powershell
idf.py -C experiments/usb_ncm -p COM4 flash monitor
```

1. 在 Windows 设备管理器确认新增 USB NCM 网卡，在 `ipconfig` 中确认它获得 `192.168.73.x` IPv4 地址。
2. 浏览器打开 `http://192.168.73.1/`，点击 **下载测试文件（64 KiB）**。验证文件为 65,536 字节并校验 SHA-256。
3. 拔插原生 USB 数据线，保持 UART 连接，再次确认网页和下载恢复。

```powershell
Get-FileHash -Algorithm SHA256 .\s3-bridge-demo.bin
```

预期 SHA-256 为 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033`。完整步骤见 [实机验证矩阵](../../docs/awdl-validation.md)。
