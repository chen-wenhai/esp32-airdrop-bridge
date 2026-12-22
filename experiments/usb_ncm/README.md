# USB CDC-NCM 网卡实验

ESP32-S3 通过原生 USB 口为 Windows 11 提供网卡。S3 的地址为 `192.168.73.1`，通过 DHCP 给 Windows 分配地址，USB 接口不提供默认网关或 DNS。实验复用 HTTP 状态页和 64 KiB 测试附件。默认单项构建关闭 Wi-Fi 与 BLE；可选组合构建在同一固件中启用 Wi-Fi station 和 AWDL IPv6 Echo 探测，用于 M3 并行验证。**2026-12-22 起**共享分区表追加了 `storage` 分区（到 `0x400000`），因此 `sdkconfig.defaults` 的镜像头从 2 MiB 调整为 4 MiB；新增的 USB NCM + AirDrop Receiver 下载原型见下文，尚未烧录或实机验证。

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

## USB NCM + AirDrop Receiver 组合下载原型（2026-12-22，仅编译/主机测试，未烧录）

`CONFIG_USB_NCM_AIRDROP_RECEIVER` 让同一 ESP32-S3 同时运行 TinyUSB CDC-NCM/HTTP 与匿名实验 Receiver：AWDL netif、mDNS 广告、`/Discover`、`/Ask`、`/Upload`、增量 tinfl→ODC CPIO→raw `storage` 持久化。该配置沿用 E13–E15 的时序/传输选项和 16 MB Flash header；组件 Kconfig 符号在 `experiments/usb_ncm/main/Kconfig.projbuild` 中有一份独立实验副本，避免与主固件的 Kconfig 源路径耦合。

构建（ESP-IDF v6.1.1，先激活环境；不要使用旧的 2 MiB `experiments/usb_ncm/build` 缓存）：

```powershell
$build = "$PWD\firmware\build\esp32s3\usb_ncm_airdrop_storage"
idf.py -C experiments/usb_ncm -B $build -DSDKCONFIG="$build\sdkconfig" `
  "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.usb_airdrop_storage.defaults" build
```

已生成的未烧录组合映像为 995,792 B（sha256 `9eece70b55b0fb02862703ca8defe278eb296fff11763aaeac1c2542a98a9874`），应用分区剩余 51%。新增静态内部 DRAM `.data+.bss` 约比 E15 新映像多 20 KiB（TinyUSB 等），**运行期可用堆和最大连续块未知**。普通 USB NCM 单项仍可用 `idf.py -C experiments/usb_ncm build`（新目录）构建，映像 403,888 B，并会编译同一 HTTP/下载 provider（没有 AirDrop Receiver）。

### 文件从接收到下载的路径

1. Receiver 用 `/Upload` 收齐 CPIO 数据流，先擦除 `storage` 分区最后 4 KiB 的旧目录记录，再把主文件分块写到相对偏移 0。该数据槽仍沿用 E15 的 65,536 B 证据；目录在数据槽之外。
2. `finish` 验证写入长度、回读主文件 SHA-256，全部一致后把 128 B 目录记录（magic `S3AIRDF1`、version 1、安全文件名、长度、SHA-256、CRC-32）写入最后一个 4 KiB 扇区并回读比较。任一环节失败或新上传中途中断，目录保持无效，不会暴露未完成文件。
3. `GET /api/airdrop` 读取并校验目录：无有效文件时返回 `{"available":false}`，有文件时返回文件名（响应头安全字符清洗后）、字节数和 SHA-256。`GET /airdrop-download` 校验下载条件，设置 `Content-Type: application/octet-stream`、`Content-Disposition: attachment; filename="..."`、`X-Airdrop-SHA256`、`Cache-Control: no-store`，再用 HTTP chunked 每次约 1024 B 回读 Flash，读的同时重算 SHA-256；末尾不符或发送失败时不发终止零块，客户端应丢弃不完整文件。
4. 浏览器打开 `http://192.168.73.1/`：状态页在 `/api/airdrop` 报告可用时显示“最近接收的文件”和“保存到 Windows”链接。也可直接访问 `http://192.168.73.1/airdrop-download`。

**重要边界**：当前板卡 COM5 仍为旧 E15 storage 镜像，**没有**上述 HTTP 目录/下载代码；E15 之前写入的 65,536 B 数据没有目录记录，必须用新固件重新接收一次。当前原型只暴露最近一次完整校验的单个主文件，无文件系统、多文件、列表、删除、Range 续传或下载锁；下载与新上传并行时，新上传先使目录失效并可能让旧下载不完整结束。非 ASCII 文件名字节在 HTTP 附件名中会替换为 `_`，内容不受影响。

### 待用户确认后的实机验证步骤（尚未执行）

1. 经确认后烧录组合配置，保留 `storage` 分区；先看 UART 启动/周期日志中的堆、最低堆、最大连续块以及是否有内存分配失败或重启。组合固件内存余量是首要未知项。
2. 保持 USB 数据线连接开发板原生 USB 口，Windows 确认 `UsbNcm Host Device` 获得 `192.168.73.2/24`，打开 `http://192.168.73.1/`；初始应看到状态页但无“最近接收的文件”，`/api/airdrop` 返回 `available:false`，`/airdrop-download` 返回 404。
3. 目标 iPhone 解锁并进入发送方 AirDrop，选择 `s3bridge` 发送与 E15 相同的 64 KiB 测试文件。串口应出现 `STORAGE-META result=invalidated`、`STORAGE-FILE result=ok ... readback=ok`、`STORAGE-META result=ok ...`、`AIRDROP-UPLOAD-STORAGE-OK`，随后 `/api/airdrop` 报告文件、页面出现下载链接。**当前 E15 就缺少 Upload 成功串口行，此轮应同时采集完整串口日志。**
4. 在 Edge 或 Chrome 点击下载并保存；检查保存大小 65,536 B、SHA-256 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033`；串口应有 `STORAGE-DOWNLOAD result=ok name="s3-bridge-demo.bin" bytes=65536 sha256=...`。再测重启后备目录仍可下载（预期但未实测）。
5. 记录失败/取消路径：下载中断线或取消后客户端应报不完整；新上传开始后旧目录应立即不可用；只有 `finish` 与目录发布完整成功后才显示新文件。连续三次完整接收→下载以及取消后重试通过前，不将 M6–M7 记为通过。
