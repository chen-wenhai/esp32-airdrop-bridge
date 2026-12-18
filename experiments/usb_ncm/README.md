# USB CDC-NCM 网卡实验

ESP32-S3 通过原生 USB 口为 Windows 11 提供网卡。S3 的地址为 `192.168.73.1`，通过 DHCP 给 Windows 分配地址，USB 接口不提供默认网关或 DNS。实验复用 HTTP 状态页和 64 KiB 测试附件。默认单项构建关闭 Wi-Fi 与 BLE；可选组合构建在同一固件中启用 Wi-Fi station 和 AWDL IPv6 Echo 探测，用于 M3 并行验证。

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

## 与 AWDL IPv6 Echo 组合构建（M3 并行）

`experiments/usb_ncm/main/Kconfig.projbuild` 提供 `CONFIG_USB_NCM_AWDL_ECHO` 开关。打开后，USB 网卡和 HTTP 服务保持运行，同时启动 Wi-Fi station（不连接 SSID）、混杂接收与 `awdl_echo` 探测，复用与独立 `awdl_echo` 实验相同的数据面和窗口调度代码。SoftAP 与 BLE 不启动。

在已激活 ESP-IDF v6.1.1 的 PowerShell 中从仓库根目录运行。组合构建使用独立目录，不覆盖默认单项构建。

```powershell
$build = "$PWD\firmware\build\esp32s3\usb_awdl"
idf.py -C experiments/usb_ncm -B $build -DSDKCONFIG="$build\sdkconfig" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.awdl_echo.defaults" build
idf.py -C experiments/usb_ncm -B $build -DSDKCONFIG="$build\sdkconfig" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.awdl_echo.defaults" -p COM4 flash monitor
```

`sdkconfig.awdl_echo.defaults` 默认打开组合开关、信道 6、目标 `auto`、每次启动 20 组探测。可在菜单 **USB NCM experiment** 下调整 `AWDL echo target MAC`、组数与信道。串口同时输出 `usb_ncm:` 周期日志和 `awdl_echo:` / `AWDL-ECHO-REPLY` 日志；原生 USB 重新枚举为 `UsbNcm Host Device`，UART 口继续用于烧录和日志。

### 2026-12-18 实机结果

- ESP-IDF v6.1.1 交叉编译零警告，镜像 897,056 字节，应用分区剩余 56%。单项默认构建与组合构建均可用。
- USB 单项复测：无头 Chrome 159.0.8154.59 经 USB NCM 打开状态页并点击链接，`Browser.downloadProgress` 完成并保存 `s3-bridge-demo.bin`，65,536 字节、SHA-256 匹配。物理拔插原生 USB 后重新枚举，DHCP 恢复 `192.168.73.2/24`，状态页 200，下载 65,536 字节且哈希匹配。
- B · USB 空载三轮与 C · USB 下载三轮各 65 秒均通过：匹配 Echo Reply 分别 16/15/19 与 18/14/18。C 每轮 4 次节流至约 1.5 秒的完整下载全部返回 200、65,536 字节、SHA-256 匹配，且三轮都存在下载前、下载期间、下载后回复以及下载期间发出的 Echo Request。详细计数与内存见 [实验日志](../../docs/experiment-log.md)。
