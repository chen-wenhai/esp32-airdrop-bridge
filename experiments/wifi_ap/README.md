# Wi-Fi SoftAP 和 HTTP

从项目根目录运行，替换开发板串口。

```powershell
.\tools\experiment.ps1 -Experiment wifi_ap -Port COM5 -Task flash-monitor
```

连接 `S3-Bridge-Lab`，默认口令 `S3BridgeLab`，然后打开串口日志中的 URL。确认主页显示一个已连接客户端，`/api/status` 返回 JSON。断开并重连热点，核对串口连接日志和页面恢复情况。此配置用于采集共存实验的 Wi-Fi 基线。

点击状态页的 **下载测试文件（64 KiB）**，预期保存 `s3-bridge-demo.bin`，长度为 65,536 字节。下载完成后可用 PowerShell 校验 SHA-256。

```powershell
Get-FileHash -Algorithm SHA256 .\s3-bridge-demo.bin
```

预期 SHA-256 为 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033`。

主机验证可用 C11 编译器、CMake 和 Python 3 运行，覆盖分块下载、传输截断及重新下载。固件使用相同的 C 数据生成器和流缓冲；主机由 Python 提供回环 HTTP 服务。

```sh
cmake -S tests -B tests/build
cmake --build tests/build --config Debug
cmake -E chdir tests/build ctest -C Debug --output-on-failure
```
