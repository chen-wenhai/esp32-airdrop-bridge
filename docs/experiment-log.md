# 实验日志

## 2026-12-10 · 工程初始化

已建立固件骨架、无线实验配置及复现实验步骤。状态页的数据显示和请求失败处理通过模拟检查。

## 2026-12-10 · 有界数据流主机验证

用 17 字节环形缓冲交替写入、读取 4 KiB 测试数据，接收端逐字节核对通过。另验证了缓冲满时的部分写入与等待、缓冲暂空、结束后排空、长度不符、断开取消、会话复用及零长度文件。

独立缓冲核心的主机 CTest 在 GCC 13.3 的 AddressSanitizer 与 UndefinedBehaviorSanitizer 下通过。

## 2026-12-10 · 模拟文件 HTTP 下载

- 主机回环测试使用固件共享的 C 数据源和流缓冲。完整下载后保存并核对了 65,536 字节及 SHA-256。连接在发送两个块后关闭时，HTTP 客户端报告消息不完整，重试通过。
- Windows Edge 从真实状态页的下载链接保存了测试附件，文件内容逐字节匹配。回环服务主动截断分块响应时，Edge 将下载标为失败，未生成完成文件。

## 2026-12-10 · AWDL 管理帧离线回放

- 主机测试通过 PSF、MIF、普通管理帧、逐字节截断、异常 TLV 长度、重复同步参数和未知版本用例。解析器同时通过 AddressSanitizer 与 UndefinedBehaviorSanitizer 检查。
- 用公开的 espDrop MIF 样本回放，解析得到帧内下一时隙信道 6、主信道 6、AW 周期 16 TU、动作帧周期 110 TU。样本来源和复现方式见 [AWDL 研究](../firmware/components/awdl_research/README.md)。
- `wifi_raw_frame` 已接入每五秒的 AWDL 计数和最近同步摘要。

## 2026-12-10 · ESP32-S3 构建验证

使用 ESP-IDF v5.5.6 与 Espressif Xtensa GCC 14.2，四种实验配置及官方 Hello World 均完成 S3 交叉编译和镜像检查。直接配置工程时选中 `esp32s3`，实验脚本使用独立的 `build/esp32s3/<实验名>/` 目录。

| 实验配置 | 固件大小 | 应用分区剩余 |
| --- | ---: | ---: |
| BLE 与 Wi-Fi 共存 | 1,016 KiB | 49% |
| BLE 广播和 GATT | 492 KiB | 75% |
| Wi-Fi SoftAP 和 HTTP | 786 KiB | 60% |
| 被动 Wi-Fi 帧计数 | 714 KiB | 64% |

主机三项 CTest 均通过，覆盖流缓冲、AWDL 帧解析与 HTTP 下载。S3 默认使用片上 RAM。板型、Flash/PSRAM 配置、烧录和无线行为待实机验证。

## 2026-12-11 · M0 烧录和串口验证

- ESP32-S3-DevKitC-1 经 USB 转串口连接 Windows `COM4`。探测确认芯片版本 v0.2、16 MB Quad Flash、8 MB 内置 PSRAM。
- 用 ESP-IDF v5.5.6 编译官方 Hello World，镜像配置为 16 MB Flash。Windows 上经 `COM4` 烧录，启动程序、分区表和应用的写入校验均通过。115200 波特率下两次读到 `Hello world!`，程序报告 16 MB Flash。
- WSL 直接读取 Windows 仓库源码，BLE 与 Wi-Fi 共存配置重新构建通过。开发板当前运行官方 Hello World，项目固件的 BLE、热点和 AWDL 待后续上板验证。

## 2026-12-11 · M1 无线基线

- BLE 单项镜像烧录校验通过。串口显示 `advertising as S3-Bridge-Lab`，观察到最低可用堆 277,400 B、最大内部连续块 237,568 B。
- Wi-Fi AP 单项镜像烧录校验通过。串口显示 `S3-Bridge-Lab` 工作于信道 6，并记录 iPhone 接入。用户确认 Safari 能打开状态页并下载测试附件。接入后串口记录最低可用堆 258,928 B、最大内部连续块 221,184 B。
- BLE 与 Wi-Fi 共存镜像烧录校验通过。串口确认热点和 BLE 广播同时启动，用户确认 iPhone Safari 能重新打开状态页并下载附件。短时观察的最低可用堆为 157,680 B，下载期间所见最大内部连续块为 129,024 B。开发板保留共存固件。
- 用户在 iPhone 上完成 BLE 发现与 GATT 读取。截图显示服务 `c3a10001-48bd-4e7c-a994-2f7eca0b8c10` 和特征 `c3a10002-48bd-4e7c-a994-2f7eca0b8c10`，读取值 `533320424c45206c6162` 解码为 `S3 BLE lab`。用户随后确认断开后可重连。
- M1 的基础无线验证通过。

## 2026-12-11 · M2.1 被动监听初测

- ESP32-S3-DevKitC-1 已烧录 `wifi_raw_frame`，写入校验通过。串口确认信道 6，SoftAP 关闭。
- 启动后约 16 秒的短基线捕获 46 个 PSF 和 9 个 MIF，全部带可解析同步参数。日志中的示例显示接收信道 6 和 16 TU 的 AW 周期。当前摘要来自接收环境，尚缺可归因到目标 iPhone 的对照。
- 将 iPhone 放在开发板旁并打开原生 AirDrop 列表后，第一轮约 60 秒捕获 521 个 PSF、114 个 MIF，635 个同步参数样本，已识别帧的异常与不支持计数为 0。可见同步帧最强记录为 −19 dBm，启动短基线的示例为 −72 至 −78 dBm。当前日志按接收窗口汇总，未按发端区分计数。
- 退出 AirDrop 列表约 10 秒再打开后，第二轮约 60 秒捕获 494 个 PSF、115 个 MIF，609 个同步参数样本，异常与不支持计数为 0。
- 再次关闭并重新打开 AirDrop 列表后，第三轮约 60 秒捕获 587 个 PSF、131 个 MIF，718 个同步参数样本，异常与不支持计数为 0。三轮共记录 1,962 个同步样本，覆盖信道 6 的重复被动接收。暂未记录 iPhone 型号及 iOS 构建号，现有汇总也无法逐帧归因。开发板保持被动监听，M2.2 发送和 M2.3 双向 IPv6 待验证。

## 2026-12-11 · AWDL 信道时隙实测

- 主机三项测试及解析器的地址和未定义行为检查通过。espDrop 的固定版本 MIF 样本回放得到 16 个时隙，信道 6 掩码为 `0x0100`。
- S3 被动监听固件编译并烧录通过。iPhone 打开 AirDrop 列表后采集约 20 秒，记录 268 个 PSF、52 个 MIF，异常与不支持计数均为 0。信号约 −11 dBm 的样本通告 16 个时隙，信道 6 掩码为 `0x0101`，即时隙 0 和 8。
- 同一掩码也出现在背景样本中。当前证据表明固件可解析实际帧中的信道计划，后续仍需关联对端并验证发送和 IPv6 回包。

## 2026-12-11 · Windows 主链路设计调整

- Windows 主链路改为原生 USB CDC-NCM，沿用浏览器 HTTP。SoftAP 保留为无线基线，USB 网卡及其与 AWDL 并行工作均待实测。验收顺序见 [实机验证矩阵](awdl-validation.md)。

## 2026-12-11 · M3 USB 网卡单项初测

- 使用 ESP-IDF v5.5.6 构建独立 USB 实验，应用镜像为 416,992 字节。现有 SoftAP 固件重新构建通过，三项主机测试通过。
- 经 COM4 写入应用分区并校验成功。UART 启动日志确认 TinyUSB 和 DHCP 服务已启动，S3 地址为 `192.168.73.1`。
- 初次连接时，Windows 11 Pro 未枚举出当前 NCM 设备，HTTP 请求超时。待复测插拔、网卡枚举和附件下载。

## 2026-12-14 · M2.2 发送固件与主机验证

- 确认 `esp_wifi_80211_tx()` 要求 station、AP 或 station/AP 模式，而 M2.1 的被动监听使用 `WIFI_MODE_NULL`。新增 `awdl_tx` 实验配置：station 模式不连接任何网络，保持固定信道，仍启用同一个混杂接收回调。
- 新增 AWDL 动作帧组帧器和发送任务。帧内 `phy_tx`/`target_tx` 取自本机单调计时器，同步参数为固定值，未实现信道序列 TLV。目的地址为广播，源地址和 BSSID 使用本机 station 接口地址。
- 串口每五秒输出 `TX probe: built/sent/failed/last_error`。`sent` 只代表驱动接受，不代表空口发出或对端收到。
- 主机侧新增组帧器回环测试，验证构造出的帧能由现有解析器解出相同字段，并覆盖缓冲区不足、空指针和不支持的子类型。三项原有主机测试与新增测试在 GCC 8.1 下通过。
- **本轮未做固件编译和烧录**：开发环境未安装 ESP-IDF，`idf.py` 不可用。`awdl_tx` 配置的交叉编译、上板发送和对端观察均待执行，因此 M2.2 记为待验证。

## 2026-12-16 · ESP-IDF v6.1.1 环境核查与全配置编译

- 新环境由 EIM 安装：IDF 位于 `D:\Espressif\v6.1.1\esp-idf`，工具位于 `D:\Espressif\v6.1.1\tools`，激活脚本为 `C:\Espressif\tools\Microsoft.v6.1.1.PowerShell_profile.ps1`。激活后 `idf.py --version` 返回 `ESP-IDF v6.1.1`，附带 Python 3.14.7、CMake 4.0.3、Ninja 1.12.1、Xtensa GCC 15.2.0、esptool 5.7.0。
- 首次编译 `awdl_tx` 在 CMake 配置阶段失败：`wifi_manager` 的 `PRIV_REQUIRES` 声明了不存在的组件 `esp_mac`。`esp_mac.h` 实际位于公共组件 `esp_hw_support`，删除该无效依赖后通过；其余声明的组件名在 v6.1.1 中均有效。
- 六个配置在 v6.1.1 下全部完成交叉编译、链接和镜像生成，项目源码无编译警告。

| 配置 | 应用镜像大小（字节） | 应用分区剩余 |
| --- | ---: | ---: |
| `awdl_tx` | 786,832 | 61% |
| `wifi_raw_frame` | 757,504 | 63% |
| `wifi_ap` | 834,688 | 59% |
| `ble_scan` | 470,336 | 77% |
| `ble_wifi_coexist` | 1,071,104 | 47% |
| `usb_ncm` | 384,656 | 81% |

- `awdl_tx` 的 sdkconfig 确认 `CONFIG_IDF_TARGET="esp32s3"`、`CONFIG_BRIDGE_MODE_AWDL_TX=y`、信道 6、探测周期 100 ms、2 MB Flash；ELF/map 中已链接 `awdl_probe_start`、`awdl_action_build` 和 `esp_wifi_80211_tx`。`tools/experiment.ps1 -Experiment awdl_tx` 在激活后的环境中可重复构建通过。
- `usb_ncm/dependencies.lock` 由组件管理器更新为 IDF 6.1.1、锁文件版本 3.0.0；`esp_tinyusb` 2.4.0 与 `tinyusb` 0.21.0~6 版本未变。
- 本次验证只到编译和链接：机器串口仍只有 `COM1`，没有开发板对应的 USB 转串口设备，因此未烧录、未上板。M2.2 的发送行为、空口证据和对端响应仍待实机验证。

## 2026-12-17 · M3 USB CDC-NCM 单项实机验证（部分）

- 开发板经原生 USB 口接入。Windows 将其枚举为 `USB\VID_303A&PID_4000` 复合设备，子接口为 `Espressif Systems USB net`（`UsbNcm Host Device`），加载 Microsoft 驱动 `usbncm.inf`，驱动版本日期 2010-02-20、版本号 10.0.26100.10248。此前 M3 初测的“未枚举出 NCM 设备”不再复现。板端当前运行的是此前的 `usb_ncm` 固件；本轮未取得串口日志，无法核对板端固件提交。
- 网卡 `以太网 4` 由 DHCP 获得 `192.168.73.2/24`，DHCP 服务器为 `192.168.73.1`，无默认网关。设备侧地址 `192.168.73.1`。
- `GET http://192.168.73.1/` 返回 200，页面为状态页并含 `/demo-download` 链接；`GET /api/status` 返回 200，`ap_clients` 为 `null`，可用堆约 345,000 B，最低可用堆最终为 338,344 B。
- `GET /demo-download` 连续下载 5 次，每次都是 HTTP 200、65,536 字节，SHA-256 均为 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033`，与预期一致。单次耗时 0.17–0.25 秒。
- 尚未验证：实际浏览器界面的打开与保存、USB 拔插后的恢复下载、挂接 UART 日志。M3 单项记为“枚举、IP 与 HTTP 下载已通过，恢复与浏览器项待补”。
- 本轮尝试烧录 `awdl_tx` 时，机器串口仍只有 `COM1`；开发板只连接了原生 USB 口，CH343 UART（COM4）与 USB Serial/JTAG（COM3）均为 Disconnected，因此未执行烧录，M2.2 仍待上板。

## 2026-12-17 · M2.2 AWDL 发送探测上板初测

- 用户接上 UART 线后，CH343 枚举为 `COM4`（Started）。使用 ESP-IDF v6.1.1 将 `awdl_tx` 镜像烧录到开发板：写入 786,832 字节，压缩后 512,089 字节，用时约 11.9 秒，`Hash of data verified`，随后硬复位。
- 启动日志确认 `Wireless lab target=esp32s3, ESP-IDF v6.1.1`，芯片版本 v0.2、2 MB Flash，应用版本 `577cc23`。`wifi_manager: TX probe channel=6 local_mac=f8:5b:1b:92:0e:78`，`awdl_probe: probe period=100 ms channel=6`。发送调用为 `esp_wifi_80211_tx(WIFI_IF_STA, ...)`，station 模式未连接任何网络。本轮未确认出现 AirDrop Code 提示。
- 三轮独立采集，每轮约 62 秒，串口 115200。每轮 `TX probe` 的 `failed` 均为 0，`last_error` 均为 0：

| 轮次 | 采集时段（本地） | built / sent | failed | 接收管理帧 / 数据帧 | 接收 PSF / MIF | sync_samples | 最低可用堆（B） | 最大内部连续块（B） |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 14:13:10–14:14:13 | 605 / 605 | 0 | 2,230 / 134 | 113 / 56 | 169 | 284,868 | 241,664 |
| 2 | 14:14:13–14:15:15 | 606 / 606 | 0 | 2,663 / 220 | 276 / 107 | 383 | 284,676 | 241,664 |
| 3 | 14:15:15–14:16:17 | 605 / 605 | 0 | 1,755 / 164 | 40 / 7 | 47 | 284,868 | 241,664 |

- 接收摘要中的 AWDL 帧来自外部对端，不是本机自发自收：例如首轮摘要为 `MIF rx_channel=6 rssi=-77 dBm rx_timestamp=5248557 us phy_tx=1003840733 target_tx=1003840567 next_channel=6 master_channel=6 aw_period=16 TU action_period=110 TU`，紧跟 `channel sequence: encoding=3 slots=16 slot_mask=0x0101`；其他样本 RSSI 为 −72 至 −77 dBm，`phy_tx` 在 1.0×10⁹ 至 3.6×10⁹ µs 量级，并带 16 时隙信道序列。本机发出的帧没有信道序列，`phy_tx` 取自本机单调计时器、数值小于 61×10⁶ µs，且本机只发 PSF 不发 MIF。这些摘要只证明信道 6 上存在可解析的外部 AWDL 收发活动。
- 判定：发送路径的驱动返回已实测正常（每轮约 605 次 `ESP_OK`、零失败、堆稳定，无 panic 或异常复位）；接收路径能持续解析外部 AWDL PSF/MIF 与信道计划。但尚无独立抓包设备或对端证据确认本机发出的帧真正出现在空口并被目标 iPhone 接收，也未观察到与探测帧对应的对端响应。M2.2 记为“发送调用通过，空口与对端证据待补”，不标记为通过。
- 串口原始日志 `awdl_tx_round1.log`、`awdl_tx_round2.log`、`awdl_tx_round3.log` 保存在本次会话工作区（`awdl_tx_serial.log` 为首次 35 秒抓取），未纳入版本库。

## 2026-12-17 · M2.3 AWDL 同步 IPv6 Echo 探测初测

- 新增独立实现的数据面与链路探测：`awdl_data.c`（非 QoS/QoS/A-MSDU 解析、LLC/SNAP、IPv6/ICMPv6 Echo Request 与校验和、NS 构造、Echo Reply 匹配）、`awdl_link.c`（完整 MIF TLV 解析、有效对端判定、对端时钟映射与信道窗口调度、回显对端信道计划的 MIF 构造）、`awdl_echo.c`（探测任务与接收观察）。参考 espDrop 固定提交的协议行为，未复制其 GPL 源码。
- 主机测试新增 `test_awdl_data.c`、`test_awdl_link.c`，与已有三套 C 测试和 Python HTTP 下载测试全部通过（GCC 8.1，`-Wall -Wextra -Wpedantic -Werror`）。测试覆盖 Echo/NS 组帧与校验和、Echo Reply 匹配、QoS/A-MSDU 解码、MIF 构造→解析回环、逐字信道计划、跨 EAW 窗口调度。
- `awdl_echo` 在 ESP-IDF v6.1.1 下交叉编译通过，镜像 794,064 字节（61% 分区剩余），项目零警告；经 COM4 烧录成功，794,064 字节哈希校验通过。应用版本标识 `f7f77e3-dirty`（提交前构建）。
- 串口 42 秒采集，`awdl_echo: IPv6 echo probe started channel=6 target=auto groups=20 id=0xc880`。`auto` 选中 `82:9f:18:25:88:aa`，RSSI −69 dBm，`version=0xa2/2`，`plan=3/16 channels=16`。
- 20 组探测全部在计划窗口内发送：每组 MIF 292 B、NS 112 B、Echo Request 96 B，共 60 次 `esp_wifi_80211_tx(WIFI_IF_STA, ..., false)` 调用均返回 `ESP_OK`，`failed=0 last_error=0`。首组计划 825,744 µs、实际 825,746 µs，整轮迟到 2–4 µs；`AWDL-ECHO-DONE groups=20 max_groups=20`。
- 反向结果为空：42 秒内 `rx_data=0`、`rx_ipv6=0`、`replies=0`、`na=0`，无 `AWDL-ECHO-REPLY`。同期 wifi_manager 原始计数每 5 秒有数据帧（合计 488 个），但没有一个通过 AWDL 数据帧解析；因此既没有对端 Echo Reply 证据，也不能确定这些原始数据帧是否与本机探测相关。
- 结论：调度、驱动接受与接收监测路径实机运行正常；没有取得目标对端可关联的 IPv6 响应，M2.3 未通过。下一步需在目标 iPhone 打开原生 AirDrop 后复测，并以目标 MAC 或强 RSSI 对端核对，区分是对端选择错误、目标不接受当前 MIF/选举状态，还是回包未被接收。
- 原始串口日志 `awdl_echo_run1.log` 保存在会话工作区，未纳入版本库。

## 2026-12-17 · M2.3 AWDL 同步 IPv6 Echo 三轮通过

- 按用户确认打开目标 iPhone 原生 AirDrop 并放在开发板旁后，`auto` 自动改选新的强 RSSI 对端 `ea:93:60:95:eb:b3`（−24 至 −27 dBm，`version=0xa2/2`、plan encoding 3、16 时隙），不再选此前 −67 至 −69 dBm 的 `82:9f:18:25:88:aa`。首次确认即收到 17 个匹配 Echo Reply。
- 修正 Echo Reply 日志的源地址格式后重新编译、烧录（最终旧版本号串 `7ef817e-dirty` 表示提交前构建）。最终三轮使用修正版镜像，ESP-IDF v6.1.1、目标 esp32s3、芯片版本 v0.2、信道 6、本地 MAC `f8:5b:1b:92:0e:78`。每轮独立 RTS 复位启动，串口 115200，采集时长 65 秒；每轮 20 组 MIF/NS/Echo 全部由驱动接受，`failed=0`、`last_error=0`，无 panic、异常复位或错误日志。

| 轮次 | 采集时段（本地） | 会话 id | 对端 RSSI | 发送组 / 三帧均成功 | 发送迟到 µs | 匹配 Echo Reply | 匹配序号 | Neighbor Advertisement | 最低可用堆（B） | 最大内部连续块（B） |
| --- | --- | --- | ---: | ---: | ---: | ---: | --- | ---: | ---: | ---: |
| 1 | 18:03:39–18:04:44 | 0xc023 | −27 dBm | 20 / 20 | 2–48 | 20 | 1–20 | 20 | 279,016 | 245,760 |
| 2 | 18:04:44–18:05:50 | 0xf989 | −26 dBm | 20 / 20 | 2–5 | 19 | 1–4, 6, 8–20 | 18 | 280,224 | 245,760 |
| 3 | 18:05:50–18:06:55 | 0xb13e | −24 dBm | 20 / 20 | 2–4 | 18 | 2–15, 17–20 | 16 | 278,220 | 245,760 |

- 三轮 Echo Reply 均由 `awdl_echo` 的数据面解析并记录为 `AWDL-ECHO-REPLY match=1 id=0x... seq=... src=fe80:0000:0000:0000:e893:60ff:fe95:ebb3`。源地址由对端 AWDL MAC `ea:93:60:95:eb:b3` 按 RFC 4291 修改 EUI-64 派生；每轮 ICMPv6 identifier 等于该轮启动日志的 id，回复序号与对应 Echo Request 序号一致。第一轮 20/20 全部有回包，后两轮分别有 19、18 个回包；并非每个请求都回包，但每轮均远多于验收要求的一次。
- 同轮接收侧还解析到来自同一目标的 ICMPv6 Neighbor Advertisement（20、18、16 个），证明对端不仅收到 Echo Request，也处理了本机发出的 NS/MIF 状态。每轮 `RX since last report` 的原始数据帧总数分别为 64、39、53，其中 IEEE 802.11 数据帧经 `awdl_parse_data`、IPv6 与 ICMPv6 解析后得到上述匹配统计。
- **判定：M2.3 通过。** 三轮各自独立、每轮 65 秒（>60 秒），每轮均有 ≥18 个可关联的真实 iPhone AWDL 对端 IPv6 Echo Reply，源 IPv6、identifier 与序号均核对一致。该证据同时证明本机 AWDL 出站到 iPhone 的空口路径、对端解析与反向 IPv6 数据路径可达。
- 尚未记录的字段：iPhone 具体型号和 iOS 构建号未采集；本轮只验证链路层 IPv6 Echo，不代表 DNS-SD、TCP/TLS 或 AirDrop 文件接收已经可用。
- 最终三轮日志 `awdl_echo_round1.log`、`awdl_echo_round2.log`、`awdl_echo_round3.log` 保存在会话工作区，未纳入版本库。

## 2026-12-18 · M3 USB 单项完成与 USB + AWDL 并行通过

- 集成固件：在 `experiments/usb_ncm` 工程中新增 `CONFIG_USB_NCM_AWDL_ECHO` 开关与独立默认配置，复用 `wifi_manager`、`awdl_research`、`http_server`、`stream_manager`；Wi-Fi 驱动初始化容忍 USB 工程已创建的 netif/default event loop。组合镜像在 ESP-IDF v6.1.1 下零警告编译，大小 897,056 字节，应用分区剩余 56%，经 COM4 烧录哈希校验通过。启动日志确认 `usb_ncm: USB CDC-NCM ready at http://192.168.73.1/` 与 `awdl_echo: IPv6 echo probe started channel=6 target=auto groups=20`，应用版本标识 `bc3d0de-dirty`（提交前构建），IDF v6.1.1，芯片版本 v0.2。
- M3 USB 单项完成：原生 USB 枚举 `USB\VID_303A&PID_4000` / `UsbNcm Host Device`（Microsoft `usbncm.inf`），Windows 获得 `192.168.73.2/24`，DHCP 服务器 `192.168.73.1`、无默认网关。2026-12-17 的 HTTP 5 次下载加 2026-12-18 复测均核对长度与哈希。Chrome 159.0.8154.59 无头模式真实加载 `http://192.168.73.1/`，页面标题/一级标题为“ESP32-S3 桥接实验”，显示可用堆 254,192 B、最低可用堆 243,860 B 与 `/demo-download` 链接；点击后 `Browser.downloadWillBegin` 建议文件名 `s3-bridge-demo.bin`（导航后 217 ms），`Browser.downloadProgress` 在 570 ms 报 `completed`、65,536 字节；落盘文件 65,536 字节，SHA-256 为 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033`，完全匹配。注：浏览器验证使用真实 Chrome 引擎的无头模式，不是可见桌面窗口。
- USB 拔插恢复：用户物理拔掉并重新插回原生 USB 数据线，UART 保持连接。Windows 重新枚举 `USB\VID_303A&PID_4000` 及接口 `MI_00`，NCM 恢复 `192.168.73.2/24`；`GET /` 返回 200、2,438 字节，`/api/status` 返回 200（`free_heap_bytes=254488`,`min_free_heap_bytes=243860`），`/demo-download` 返回 HTTP 200、65,536 字节、耗时 0.289 秒、SHA-256 匹配。
- 并行试验配置：目标 iPhone 保持原生 AirDrop 界面打开并靠近开发板；组合固件固定信道 6、探测周期沿用 20 组/次启动。每轮由 RTS 复位开始，独立采集 65 秒，串口 115200；主机同时以毫秒壁钟给串口每行打时间戳，并用 HTTP 经 USB NCM 访问设备。每轮启动引导日志出现两次 POWERON（打开串口后主动 RTS 复位造成），轮内无额外重启、panic 或断言；下列 `usb_ncm` 的 4 条 W 仅为镜像头 2 MB 与实际 16 MB Flash 差异及 TinyUSB 使用默认描述符的启动提示，不是运行错误。三轮对端均为目标 iPhone 的 `ea:93:60:95:eb:b3`，每轮 20 组 MIF/NS/Echo 三帧均返回 `ESP_OK`。

### 工况 A · 独立基线（复用 2026-12-17 M2.3 三轮）

- 使用仅含 `awdl_echo` 的单用途固件，不含 USB NCM 代码、未启动 USB 网卡；与 B/C 使用相同 AWDL 探测逻辑、目标 iPhone、信道 6、每组 20 次探测。三轮各 65 秒的匹配 Echo Reply 为 20、19、18，原始日志无 `usb_ncm` 行。详见上一节“M2.3 AWDL 同步 IPv6 Echo 三轮通过”。

### 工况 B · USB 空载三轮

| 轮次 | 本地时段 | 对端 RSSI | 目标 | USB 首次就绪 | 发送组三帧成功 | Echo Reply | 发送迟到 µs | 最终 USB HTTP | 最低可用堆（B） | 最大内部连续块（B） |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- | ---: | ---: |
| B1 | 10:24:45–10:25:50 | −29 dBm | 20/20 | 复位后 1.55 s | 20/20 | 16 | 2–6 | 200 | 244,756 | 204,800 |
| B2 | 10:26:04–10:27:09 | −33 dBm | 20/20 | 1.54 s | 20/20 | 15 | 2–87 | 200 | 244,548 | 204,800 |
| B3 | 10:27:09–10:28:14 | −30 dBm | 20/20 | 1.53 s | 20/20 | 19 | 2–217 | 200 | 244,188 | 204,800 |

- 每轮启动后通过 USB 访问 `/api/status`（200）和 `/`（200，2,620 字节首屏），随后保持空闲到轮末再查 `/api/status`，仍为 200；匹配回复源地址均为 `fe80:0000:0000:0000:e893:60ff:fe95:ebb3`。B 三轮均满足“有匹配响应且 USB 保持连通”。

### 工况 C · USB 下载并行三轮

每轮在收到首个 Echo Reply 后，用 Windows 端 HTTP 客户端对 `/demo-download` 做 4 次顺序下载，把每次 65,536 字节的读取节流到约 1.5 秒，以覆盖多个 0.5 秒级的探测周期；记录每次下载的起止壁钟并与串口日志逐行比较。4 次下载均为 HTTP 200、`Transfer-Encoding: chunked`、`Content-Disposition: attachment; filename="s3-bridge-demo.bin"`，字节数 65,536，SHA-256 全部匹配（每轮 4/4）。

| 轮次 | 本地时段 | 对端 RSSI | 发送组成功 / 迟到 µs | 匹配 Echo Reply | 下载耗时（4 次，秒） | 回复：下载前 / 期间 / 后 | 下载期间 Echo TX | 最终 USB HTTP | 最低可用堆（B） | 最大内部连续块（B） |
| --- | --- | ---: | --- | ---: | --- | --- | ---: | --- | ---: | ---: |
| C1 | 10:28:44–10:29:49 | −29 dBm | 20/20，2–1165 | 18 | 1.505 / 1.500 / 1.501 / 1.501 | 1 / 7 / 10 | 7（组 4–10） | 200 | 244,320 | 204,800 |
| C2 | 10:29:58–10:31:03 | −36 dBm | 20/20，2–14 | 14 | 1.504 / 1.500 / 1.501 / 1.500 | 2 / 6 / 6 | 10（组 4–13） | 200 | 243,208 | 204,800 |
| C3 | 10:31:03–10:32:08 | −25 dBm | 20/20，2–5 | 18 | 1.500 / 1.500 / 1.500 / 1.500 | 2 / 8 / 8 | 10（组 3–12） | 200 | 243,860 | 204,800 |

- C1 举例如下：复位后 +1.56 s USB 就绪；+2.515 s 收到首个匹配回复；四次下载区间分别为 +2.517–4.021、+4.052–5.552、+5.583–7.084、+7.114–8.615 s；期间共 7 个 Echo Reply 到达，下载结束后仍有 10 个匹配回复。C1 第 12 组因并行负载偏离计划 +1,165 µs，三帧仍全部被驱动接受，且 seq 12 的 Echo Reply 已匹配；其余组迟到 ≤6 µs。三轮对端源 IPv6 均为同一派生地址，identifier 与本轮会话一致，序号与已发请求匹配。
- **M3 判定：通过。** USB 单项已由 Chrome 真实保存与物理拔插恢复补齐；A 独立基线三轮均有匹配回复；B 空载三轮均有匹配回复且 USB 最终保持 200；C 下载三轮均同时满足“下载前、下载期间、下载后有关联回复”“下载期间有 Echo Request 发出”“每轮至少一个完整附件长度与 SHA-256 匹配”，且最终 USB HTTP 仍为 200、无异常复位。组合固件相对单用途 M2.3 固件的最大内部连续块由 245,760 B 降至 204,800 B，最低可用堆由约 278–280 KB 降至约 243–245 KB，但仍留有充足余量并保持稳定。按矩阵判定，现已满足进入 M4 原生 AirDrop 发现与后续接收协议实现的前置条件；尚未开始 M4。
- 证据文件位于会话工作区：`M3_B1.json`–`M3_B3.json`、`M3_C1.json`–`M3_C3.json` 及其 `_serial.log`；浏览器结果为 `browser_download_result.txt`，落盘附件在 `browser_download_out/s3-bridge-demo.bin`。未纳入版本库。

## 2026-12-18 · M4 原生 AirDrop 发现尝试（未通过）

- 在已通过的 `awdl_echo` 调度上独立实现并通过主机测试：`airdrop_advert`（匿名 Everyone mDNS 公告与查询解析）、AWDL IPv6/UDP 组帧与 UDP 校验和、MIF 内嵌 PTR/SRV/TXT AirDrop 服务响应、可选的 NimBLE Apple Continuity BLE 广播。新增 `test_airdrop_advert` 并扩展 `test_awdl_data`、`test_awdl_link`，全部主机测试通过。
- 第一版 Wi-Fi-only 发现固件 `awdl_airdrop`：主机名 `s3bridge`、端口 8771、flags 136、服务 ID `f85b1b920e78`、80 组；mDNS 公告 239 字节/DNS，802.11 帧 327 字节。首次采集 App 自动选中弱邻居且 36 秒内只发 22 组；复测选中目标 iPhone `ea:93:60:95:eb:b3`（−24 dBm）连发公告但无查询，用户确认 UI 不出现。
- 加入 MIF 内嵌 PTR/SRV/TXT（MIF 292 → 387 字节）后，日志出现 iPhone 的 `AWDL-MDNS-QUERY wanted=1 unicast=0`。首个公开版本在约第 35 组检测到 `***ERROR*** A stack overflow in task awdl_echo`，随后多次 `rst:0xc (RTC_SW_CPU_RST)`；将任务栈从 5,120 提高到 10,240 字节后修复。修复版单次运行稳定完成 80 组：107/107 广告驱动 OK、95 个 Echo Reply、7 次查询、5 次应答（应答仍延迟到下一组约 1 秒），用户仍看不到设备。
- 改为独立 `mdns_responder` 任务收到查询后立即回应：驱动返回 OK，查询到应答延迟降到 0–20 ms，室内目标 iPhone 的 9 次查询全部收到应答；随后发现 `pdMS_TO_TICKS(1)` 在默认 100 Hz tick 下为 0，导致高优先级任务忙等，日志出现 `task_wdt: Task watchdog got triggered ... IDLE0`。改为 `vTaskDelay(1)` 后修复。
- 最后加入 BLE：`ble_airdrop_start(120000)` 启动 NimBLE 非连接旧式广播，22 字节 manufacturer data（`4c 00 05 12` + 8 零 + version 1 + 零短哈希与尾字节）。编译为 `awdl_airdrop_ble` 镜像 1,030,816 字节、分区余 49%、零警告。最终 90 秒采集（`awdl_airdrop_ble_run2.log`）：BLE 日志 `advertising Apple AirDrop Everyone profile for 120000 ms`，目标 iPhone 对端出现过 −28 dBm 并保持 AWDL 响应；80/80 广告帧、80/80 MIF+NS+Echo 均驱动 OK，11 次匹配 mDNS 查询得到 9 次应答（同 tick 到达的重复查询合并），57 个 Echo Reply，`AWDL-ECHO-DONE groups=80`；整轮无复位、无栈溢出、无看门狗、无运行错误。最低可用堆 176,688 B、最大内部连续块 139,264 B（启用 NimBLE/共存后的低点）。
- 用户在 iPhone 解锁亮屏、AirDrop 面板保持前台并靠近开发板的多轮尝试中确认：**始终没有出现 `s3bridge`、`s3bridge.local`、AirDrop Code 或其它 S3 设备提示**，仍能看到附近其他设备。因此 M4 未通过，不标记完成。
- 当前能够确认的边界：mDNS 公告/查询应答在 AWDL 上可收发、Wi-Fi/UDP 校验和与组帧已主机验证、MIF 内嵌 AirDrop 服务响应已发送、BLE Apple Continuity 广播已启动、与 Echo Reply/NA 共存正常；不能确认 iPhone 应用层接受该服务为可显示接收者。待比较的方向包括 mDNS TXT/flags 与身份字段、BLE 角色/载荷、MIF 服务响应压缩格式、是否需实现 TLS `/Discover` 的服务身份或进一步原生发现准入行为。
- 保留的串口证据在工作区：`awdl_airdrop_run1.log`–`run6.log`、`awdl_airdrop_ble_run1.log`（含栈溢出/看门狗诊断）与 `awdl_airdrop_ble_run2.log`（最终稳定否定结果），未纳入版本库。

## 2026-12-18 · M4 诊断口径修正与分层验证计划

- 正式修正此前容易产生的误读：**目前不是「AirDrop 协议通信成功但原生 UI 不显示」，而是「底层网络发现已取得实测进展，AirDrop 接收端应用层尚未建立」**。只实现了 AWDL/IPv6 Echo 链路、mDNS 公告与应答发送、DNS-SD/MIF 记录与 BLE 广播；未实现 AirDrop TCP 服务、TLS 会话、`/Discover`、`/Ask` 或 `/Upload`。没有观察到 iPhone 发起任何 AirDrop TCP/TLS 请求；过去记录的 HTTP 200 是 USB NCM 上本机状态页与演示附件下载，与 AirDrop 无关。
- 缺少 TCP/TLS 服务端只能说明无法完成后续 AirDrop 协议交互，**不能仅据此断言它就是 UI 不显示的直接原因**。当前不能区分三种情况：iOS 在 mDNS/DNS-SD 阶段未接受设备；接受了服务公告但未加入展示候选；或需要进一步的设备身份/服务状态验证。
- 保留的真实实测成果：AWDL 双向 IPv6 Echo Reply 三轮通过；IPv6 Neighbor Advertisement 正常；最终 M4 运行 80/80 公告帧驱动返回 `ESP_OK`、识别到 iPhone 11 次匹配 mDNS 查询、9 次应答提交驱动（同 tick 重复查询合并）、查询到应答 0–20 ms。严格结论仅到「ESP-IDF 驱动接受发送」，尚未证明对端收到、解析或采纳；M4 原生 UI 未通过。
- 下一阶段不再盲目增加 mDNS 字段，而是建立能独立验证每层状态的接收端实验平台。为不与主计划里程碑 M5（文件接收）、M6（浏览器流式保存）、M7（最终联调）编号冲突，采用以下 M4 子阶段与假设：

| 子阶段 | 假设 | 验证边界与当前状态 |
| --- | --- | --- |
| M4-A（H1）服务发现接受性 | iOS 能发现并解析 S3 的 AirDrop DNS-SD 服务记录 | 区分 ESP32 发送成功 / iPhone 收到 / iPhone 解析 / iPhone 后续相关记录请求。目前仅发送与查询到达有证据，iPhone 是否收到解析未知。下一步记录完整 QNAME/QTYPE/来源、单播位与后续 SRV/TXT/AAAA 交互，并在手机侧确认 BLE 广播可见性和接收者角色。 |
| M4-B（H2）接收端协议能力 | S3 具备完成 AirDrop 接收端身份验证与 Discover 交互的能力 | 当前未实现。研究并实现 AWDL 上 TCP 监听、TLS 会话、Discover 数据结构、身份验证/证书要求；分别记录实验证书 TLS 连通与 Apple 身份验证结果，不把 TLS 握手成功视为 Discover 身份验证成功。 |
| M4-C（H3）原生 UI 验证 | 满足系统发现条件后 iOS 将 S3 纳入原生 AirDrop 设备列表 | 当前未显示。按时间线分别记录 BLE 观察、mDNS 查询/后续交互、TCP 尝试、TLS 会话、Discover 请求、原生 UI 记录；仅用户面板明确显示 S3 时 H3 通过。 |

- 证据纪律：不以 H1 某子项成功推断 H2 或 H3，不以 H2 建立推断 UI 必然展示；驱动返回、对端接收、协议解析、TLS、Discover、身份验证、UI 分别记录。涉及 Apple 私有身份机制仅使用合法取得的测试设备身份与公开协议资料，不伪造 Apple 身份。详细分层表见 [S3 实机验证矩阵](awdl-validation.md) 的 M4 章节。

## 2026-12-18 · M4-A 服务发现被 iPhone 接受；断点定位到 TCP 8771 无监听

- 审计与对照：复核项目 `awdl_airdrop_ble` 实现并对照公开 espDrop `d80c714`、OpenDrop 及本机 M4 日志。espDrop 的 BLE `0x4c 00 05` 零短哈希记录是发送端唤醒接收端的 profile，不是“接收端被 iPhone 列出”的证明；其 receiver-oracle 自签 TLS `/Discover` 同样未被原生 macOS/iPhone UI 硬件确认。当前项目 MIF 内嵌 TXT 空记录与 espDrop `awdl_tx.c` 一致；本机 mDNS 公告布局与参考一致。旧 `awdl_echo.c` 要求 UDP 数据报 IPv6 payload ≥48 B，会丢弃最小 37 B DNS PTR 查询（8 B UDP + 37 B DNS = 45 B），本轮已修复。
- 代码改动：`airdrop_advert` 新增有界 `parse_message`（完整问题与 PTR/SRV/TXT/AAAA/未知记录、压缩指针、Known-Answer、TXT 多字符串拼接、截断/越界/循环指针拒绝）、按记录掩码构造应答（PTR/SRV/TXT/AAAA/ANY；标准 mDNS 与 RFC 6762 §6.7 旧式单播事务 ID、问题复制、TTL≤10、去 cache-flush）、`extract_mdns_udp` 最小长度校验；`awdl_echo` 使用 4 深度请求队列、定向应答、完整 `AWDL-MDNS-RX/Q/RR/QUERY/REPLY` 日志、`AWDL-MDNS-SUMMARY` 和只读 `AWDL-TCP-RX`。发现实验从 80 改为 500 组窗口。诊断轮 mDNS 响应仍使用匿名基线 `flags=136`、端口 8771、TTL 120。
- 主机与构建：直接以 GCC 8.1 C11 `-Wall -Wextra -Wpedantic -Werror` 运行全部 6 个 C 主机测试（含扩展后的 `test_airdrop_advert`）与 1 个 Python HTTP 测试，7/7 通过；HTTP 测试需完整权限以绕过 DSH 沙箱临时目录 ACL。ESP-IDF v6.1.1 交叉编译 `awdl_airdrop_ble` 零告警，镜像 1,037,232 B（0xfd3b0），应用分区余 49%，COM5 烧录并哈希校验通过。运行时可用堆初值 165,284 B、最低 163,856 B、最大内部连续块 122,880 B（BLE + 500 组诊断队列）。
- 第一轮诊断 `m4a_run2_phone.log`（80 组旧窗口，用户确认 iPhone 解锁亮屏、AirDrop 前景）：+1.521 s iPhone `ea:93:60:95:eb:b3` 发来 qd=4/an=4 查询，包含 `_airdrop._tcp.local` PTR 及 `s3bridge.local` A；+28.78 s 再次 PTR；80 组于 +80.151 s 完成（`AWDL-ECHO-DONE groups=80`，前 80 s 摘要 queries=2/replies_ok=2/dropped=0）；+87.521 s iPhone 主动查询 `f85b1b920e78._airdrop._tcp.local` SRV 与 `s3bridge.local` AAAA（qd=2/an=0），本机按 `mask=0xa` 应答 `ESP_OK`；+91.71 s 再查 PTR。这证明后续解析查询确实来自 iPhone，但该轮尚未观测 TCP。
- 第二轮诊断 `m4a_run3_tcp.log`（500 组，115 s 采集；用户重新解锁并保持 AirDrop 面板前台）：
  - +30.591 s 起选中 iPhone `ea:93:60:95:eb:b3`（RSSI −30 dBm）。整轮收到 101 个匹配 Echo Reply；mDNS 解析 malformed=0、队列 dropped=0、6 个匹配查询均 `driver=ESP_OK`；无复位、看门狗、栈溢出。采集结束于 115 s，早于 500 组完成，故没有终结 SUMMARY，统计由事件日志汇总。
  - **iPhone 已缓存本机服务记录**：+39.521 s、+40.571 s、+43.721 s、+48.941 s 等查询的 Known-Answer/answer 段回传 `_airdrop._tcp.local PTR -> f85b1b920e78._airdrop._tcp.local`，自 +40.571 s 起 TTL 为 120（本机公告 TTL），与另一台接收者 `957afbe2b208` TTL 4500 同列。+39.551 s、+40.621 s、+43.771 s、+49.001 s 本机对 PTR 查询以 mask 0x1 应答，`driver=ESP_OK`、dns=239 B、frame=327 B。
  - **iPhone 继续解析本机实例**：+40.571 s 查询中同时含 `s3bridge.local` A(type 1，本机无 IPv4 A 记录，未匹配)；+41.611 s 与 +42.651 s 直接查询 `f85b1b920e78._airdrop._tcp.local` TXT，本机各以 mask 0x4 定向应答 `ESP_OK`。结合第一轮 +87.521 s 的 SRV+AAAA 查询，iOS 已读取 PTR/SRV/TXT/AAAA 链路并继续解析。
  - **iPhone 发起 TCP 连接尝试**：+39.461 s 首包 `AWDL-TCP-RX src_port=62754 dst_port=8771 flags=0xc2 seq=1188432249 ack=0 bytes=0`；+39.561 s 源端口 62755 第二个 flags 0xc2；随后同端口 flags 0x02 重试。至 +110.771 s 共 46 个 SYN 段，全部目的端口 8771，来自 13 个源端口 `62754,62755,62756,62757,62759,62761,62762,62763,62764,62766,62767,62768,62769`；没有非 SYN 的后续段。S3 当前未实现 AWDL TCP 监听，因此没有 SYN-ACK、TLS ClientHello、`/Discover` 或 HTTP 请求；这 46 个 SYN 仅证明 iPhone 侧发起连接且帧到达 S3 接收路径，不代表三次握手或 AirDrop 应用层通信成功。
  - **真实 iPhone 对照公告**：+31.211 s/+34.281 s/+37.401 s 等收到同一 iPhone 的 mDNS response，实例 `957afbe2b208._airdrop._tcp.local`，TXT `flags=111611`、SRV/TXT class cache-flush、TTL 4500、SRV 端口 8770、目标 `bf4bd853-4470-45b4-aa2b-beada5b7ab3e.local`，并含 `_services._dns-sd._udp.local PTR -> _airdrop._tcp.local` 与额外 type 47(NSEC) 记录。它揭示当前 iOS 的真实 TTL/TXT/端口与历史匿名基线（136/8771/TTL120）不同；本轮不修改广告 profile，也不由 flags 差异推断 UI 通过。
- **判定：M4-A/H1 服务发现接受性达成（mDNS/DNS-SD 层面）**：严格证据为 iPhone 将本机 PTR 放入 Known-Answer、主动查询本机实例 TXT 与主机 AAAA/SRV，并向 S3 地址的 8771 发 TCP SYN。此前“尚无 iPhone 发起 TCP 记录”的诊断口径已被本轮取代。M4-B/H2 尚未实现，直接断点是 AWDL 上没有 TCP 监听/SYN-ACK；M4-C/H3 原生 UI 仍未通过。未进入 TLS、Discover、身份验证、Ask 或 Upload；不将后续阶段任何结论前推。
- 证据保留在工作区：`m4a_run1.log`（未见 AWDL 对端）、`m4a_run2_phone.log`、`m4a_run3_tcp.log` 及构建/烧录日志；未纳入版本库。iPhone 的具体型号与 iOS 构建号仍未采集。

## 2026-12-18 · M4-B 实验接收端打通 TCP/TLS 1.2 并解出 `/Discover` 明文请求（响应闭环待复验）

- 代码与构建：新增 `awdl_netif`（独立 Ethernet 形态 ESP-NETIF、入站 IPv6/TCP 过滤、按源 IP/MAC 写入 lwIP NDP 邻居、出站队列、同步窗口批量发送）与 `awdl_build_data_from_ethernet` 主机回环测试；新增 `airdrop_protocol` 实验组件（mbedTLS 4.1.1 TLS 1.2 服务端、8771 TCP 监听、公开自签 RSA-2048 实验证书 CN=`s3bridge-lab-invalid`、匿名 158 B binary plist `/Discover` 响应、chunked 请求体有界解码）。新增 `awdl_airdrop_tls` 配置：关闭 BLE、`CONFIG_BRIDGE_AIRDROP_NETIF=y`、`CONFIG_BRIDGE_AIRDROP_RANDOM_SERVICE_ID=y`、`CONFIG_BRIDGE_AWDL_ECHO_GROUPS=0`，mbedTLS 输入/输出记录上限 4096 B。全部 6 个 C 主机测试与 1 个 Python HTTP 测试 7/7 通过；最终固件在 ESP-IDF v6.1.1 下编译成功，镜像 0xd7ae0（883,424 B），应用分区余 57%，无本组件编译告警；COM5 烧录哈希校验通过。仅 `/Discover` 返回 200；其他路径（含 `/Ask`、`/Upload`）不实现，不写文件。
- 初版传输验证 `m4b_run1_tls.log`（固定实例 `f85b1b920e78`，同步窗口发送、未设 `TCP_NODELAY`）：iPhone 发来多轮 SYN，服务器 SYN-ACK 后收到 ClientHello；服务器报告 2 次完整 `AIRDROP-TLS-CONNECTED`（connection 3，源端口 62683，+17.344 s；connection 9，源端口 62697，+89.684 s），均为 `TLSv1.2`、`TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384`、`peer_cert_bytes=0`、`lab_self_signed=1`。两次均因服务器最后一段 TLS 记录需等待下一窗口/ACK 而延迟，iPhone 在约 1.9 s 后 RST，未发 HTTP。整轮 76 个网络出站帧 76/76 `ESP_OK`；11 次连接尝试多为握手期 RST/超时。该轮证明 TCP/TLS 1.2 传输可达，也暴露固定窗口调度的时延问题。
- 关键成功轮 `m4b_run4_scheduled.log`（同步窗口批量发送 + 接受套接字 `TCP_NODELAY` + 随机实例 `f04bf69356c7`，110 s 采集）：
  - 本机启动日志 `service_id=f04bf69356c7`、`AIRDROP-TLS-LISTEN ready port=8771`；iPhone 在 BLE 关闭情况下仍查询 `_airdrop._tcp.local` 并发现随机实例；6/6 匹配 mDNS 查询均 `ESP_OK`、0 丢弃；整轮 71 个匹配 Echo Reply；24/24 `AWDL-NETIF-TX` 帧 `ESP_OK`；无复位、看门狗、panic 或 mDNS malformed；最低可用堆 153,984 B、最大内部连续块 131,072 B。
  - iPhone `ea:93:60:95:eb:b3` 从源端口 62780 连接 S3 的 8771。TCP SYN/SYN-ACK、ACK、TLS ClientHello 与服务器 TLS flight 均在日志中可关联；服务器时钟 +47.654 s 记录 `AIRDROP-TLS-CONNECTED connection=1 version=TLSv1.2 cipher=TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384 peer_cert_bytes=0 lab_self_signed=1`。这证明公开自签实验证书可被该 iPhone 用于 TLS 1.2 握手，但**不证明 Apple 身份验证通过**。
  - +48.624 s 解出明文请求：`POST /Discover HTTP/1.1 | User-Agent: AirDrop/1.0 | Connection: close | Transfer-Encoding: chunked |`（旧日志格式：`received=99 header=99 content_length=0`）。随后入站 TLS 记录级数据为 128、1400、1400、1159 B，包含 chunked 请求体；本轮 `peer_cert_bytes=0`，未见客户端证书请求或 ALPN 信息。
  - **响应闭环限制**：产生该证据的固件尚未实现 chunked 请求体读取，解出 99 B 头部后即发送 `Content-Length: 158` 的 200 binary plist 并关闭；日志显示 128 B 等入站记录仍在到达，服务器随后发出 flags `0x14` 的 RST。`AIRDROP-TLS-END ... notify=0` 只说明本机 API 返回，不说明 iPhone 接受响应；没有 `/Ask`、`/Upload` 或 UI 出现证据。
- 最终代码后续验证：已实现有界 chunked 解码（8 KiB 解码缓冲，读至终止零块后应答，日志新增 `chunked=1 body=... body_prefix=...`）并在 `m4b_build5.log`/`m4b_build7.log` 编译成功。`m4b_run5_discover.log` 使用含 chunk 解码的最终逻辑但未再次达到 `AIRDROP-TLS-CONNECTED`：多轮 iPhone SYN-ACK 后因 AWDL 对端可发送窗口与服务器 RSA 运算/多段 TLS flight 就绪时刻错位而重置。尝试过纯即时发送与门控窗口发送的中间固件，前者 SYN-ACK 未被 iPhone ACK，后者仍受窗口时序影响；最终恢复产生 `m4b_run4_scheduled.log` 的同步窗口批量发送路径。`m4b_run8_final.log` 为最终固件的启动检查，无手机活动。因此**最终 chunked 解码与完整 200 响应只有构建/代码审查证据，尚无实机闭环证据**，M4-B 仅阶段进展、未完成。
- 判定：TCP 三次握手、TLS 1.2 自签实验会话与入站 `/Discover` 明文请求已实测打通；完整 `/Discover` 200 响应是否被 iPhone 接受、Apple 身份验证、`/Ask`、`/Upload`、文件接收、可重复性与原生 UI 均未通过。原生面板未获得列出 S3 的确认（该条目记录时尚未获用户确认；后续两次 UI 观察及其当前固件边界见下一节）；不把自签 TLS 连通或收到请求等同于 AirDrop 身份验证/UI 成功。
- 证据保留在工作区：`m4b_run1_tls.log`、`m4b_run4_scheduled.log`、`m4b_run5_discover.log`、`m4b_run8_final.log` 及构建/烧录日志；均未纳入版本库。公开自签测试凭据位于 [certs](../firmware/components/airdrop_protocol/certs/README.md)，绝不可用于生产或作为 Apple 身份。

## 2026-12-18 · UI 仅在第二轮与最终轮采集时被用户观察到；第三轮（新实例）与最终轮之后均未再出现，当前最终固件待复验

- **用户观察（含最新更正）**：用户此前确认“M4-B 第二轮验证”和“M4-B 最终轮采集”时 iPhone 原生 AirDrop UI 出现过 `s3bridge`；最新补充“M4-B 第三轮（新实例）”没有出现，最终轮采集之后各轮也没有再出现。现有观察是间歇性、非可重复的，不能据此宣布当前代码仍能显示或 M4 已按当前固件通过。
- **第二轮验证 → `m4b_run2_fast.log`**：相对首轮（固定实例、同步窗口批量发送、未设 `TCP_NODELAY`；曾完成 2 次 TLS 握手但最后 flight 过慢，无 HTTP）改为“低延迟直发 + `TCP_NODELAY`”：`awdl_netif` 移除窗口批量 flush，改用独立高优先级 `tx_task` 立即发送；`awdl_echo` 更早把 TCP 段交给 lwIP 并移除窗口内 flush；`airdrop_tls` 在接受套接字设置 `TCP_NODELAY`。本轮固定实例 `f85b1b920e78`、BLE 关闭；日志：2 次匹配 mDNS PTR 查询、2/2 应答 `ESP_OK`、93 个 Echo Reply；**`AIRDROP-TLS-CONNECTED` 0 次、`AIRDROP-HTTP` 0 次**；仅 1 个入站 TCP 段 `src_port=57477 dst_port=8771 flags=0x19 bytes=96`（旧连接残留）及随后 1 个 RST。用户确认同轮 UI 显示 `s3bridge`。该轮 UI 出现不能归因于本轮新完成的 TLS 或 `/Discover` 响应接受；因与首轮同一固定实例且首轮曾完成两次 TLS 握手，可能与 mDNS 记录、先前会话/缓存或二者组合有关，展示准确时点未记录。
- **第二轮 → 第三轮（新实例，`m4b_run3_fast.log`）只增加随机实例**：新增 Kconfig `BRIDGE_AIRDROP_RANDOM_SERVICE_ID`（默认 n）；`awdl_echo` 启用后用 `esp_random()` 生成 6 个非全零字节并映射为 12 位十六进制实例 ID，未启用仍由 STA MAC 派生；IPv6 链路本地地址、主机 `s3bridge.local`、端口 8771、flags 136 不变；`experiments/awdl_airdrop_tls/sdkconfig.defaults` 打开该项，因此 build3 全量重编（1083 步）。**此区间未改 TX 调度、TCP/TLS/HTTP 逻辑**，第三轮仍用低延迟直发 + `TCP_NODELAY`。第三轮随机实例 `6f84bd175743`：仅 1 次匹配 mDNS PTR 应答（+43.244 s），但首个 SYN 在 +2.264 s 已到达，说明 iPhone 很可能复用了此前缓存的 host/IP/端口；共 34 个 SYN、143 个 `AWDL-NETIF-TX` 均 `ESP_OK`，但 0 次 `AIRDROP-TLS-CONNECTED`、0 次 HTTP，27 个发往 iPhone 的 flags `0x14` RST，多个 `AIRDROP-TLS-RESULT tls=0`（status 如 `-26624`、`-80`）。**用户确认本轮 UI 没有出现 `s3bridge`**；仅随机实例并未保证重新解析、握手完成或展示。
- **第三轮 → 最终轮采集（`m4b_run4_scheduled.log`）改回同步窗口批量发送**：移除 `awdl_netif_tx` 立即发送任务，恢复 `awdl_netif_flush_tx(self_mac, &wifi_sequence, &awdl_sequence, 10)`，并在 `awdl_echo` 的 `wait_until_us(scheduled)` 之后、对端 channel-6 窗口开始时一次批量发出（最多 10 帧），与 Echo 共用 Wi-Fi/AWDL 序号；删除 netif 私有序号。`TCP_NODELAY` 与随机实例保留；chunked 解码器此时尚未加入。最终轮随机实例 `f04bf69356c7`、BLE 关闭；日志：启动 `service_id=f04bf69356c7`、`host=s3bridge.local`、TLS listener ready；6/6 mDNS 应答 `ESP_OK`、0 丢弃；71 个 Echo Reply；24/24 `AWDL-NETIF-TX` 帧 `ESP_OK`；最低可用堆 153,984 B、最大内部连续块 131,072 B，无复位/看门狗/panic；源端口 62780 → 目的 8771；+47.654 s `AIRDROP-TLS-CONNECTED connection=1 version=TLSv1.2 cipher=TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384 peer_cert_bytes=0 lab_self_signed=1`；+48.624 s 解出明文 `POST /Discover HTTP/1.1 | User-Agent: AirDrop/1.0 | Connection: close | Transfer-Encoding: chunked |`。用户确认同轮采集时 UI 显示 `s3bridge`。但该轮固件未读 chunked 请求体即提前发送 200 并关闭，随后入站数据未读导致本机 RST；客户端是否接受 200、是否继续 `/Ask` 未知。该轮是唯一同时有完整 TLS/Discover 与 UI 观察的轮次；同步窗口批量发送使排队的多帧 TLS flight 在同一对端窗口发出，可能是握手完成的原因，但只是单次样本、未做单变量对照。
- **最终轮之后（run5–run8）未再出现**：run4 后先给 `airdrop_tls` 加入有界 chunked 解码器（8 KiB，读至终止零块后才发 200；run5 `39df387a632e`，5 次 mDNS 应答、41 个 TX，0 次 TLS/HTTP）；随后 run6/7 实验“同步窗口内 250 ms 门控即时发送”任务（run6 `b88be10e060a`，7 个 TX；run7 `56e86c1a048b`，1 次 mDNS 应答、45 个 SYN、93 个 TX、18 个 RST；均 0 次 TLS/HTTP）；最后回退为同步窗口批量发送作为当前 HEAD 最终固件（run8 `57792bbfdd9e` 仅启动检查、无手机活动，0 次 TLS/HTTP）。**用户确认最终轮之后各轮也未再出现 `s3bridge`**。run5 从未到达 `AIRDROP-TLS-CONNECTED`/`/Discover`，新 chunked 响应路径未执行，故后续未显示不能归因于 chunked 解码器或 200 响应；更直接的观察是完整 TLS 握手不再稳定完成，AWDL 窗口时序与缓存仍是主要嫌疑，但未做单变量对照。
- **当前最终固件边界（该条目记录时）**：当时 HEAD 固件为“同步窗口批量发送 + `TCP_NODELAY` + 随机实例 + chunked 解码器”（镜像 `0xd7ae0` / 883,424 B，应用分区余 57%）。`m4b_run8_final.log` 仅为无手机活动的启动检查，**该镜像没有 TLS/Discover 闭环或 UI 展示确认**。两次 UI 观察只证明较早实验变体曾间歇性被列出，不能推断当前代码仍能显示；M4-C/H3 对当时最终固件尚未通过，主里程碑 M4 尚未按当时固件验收通过。
- **结论与下一步**：M4-A/H1 已达成；M4-B/H2 为阶段进展（TCP/TLS 1.2 与入站 `/Discover` 请求已实测，完整 chunked 响应接受/Apple 身份验证/`/Ask`/`/Upload` 未通过）；M4-C/H3 仅有第二轮与最终轮采集时的间歇性 UI 观察，第三轮（新实例）与最终轮之后均未再出现，最终固件待复验。下一步先烧录当前源码构建的固件，在实机复验 TLS/Discover 与原生 UI 是否仍出现 `s3bridge`，并记录 UI 展示时点相对 mDNS、缓存、TLS 与 Discover 的位置；之后继续完整 200 响应闭环、Apple 身份约束研究及 M5 文件接收。不能由自签证书或一次 UI 出现推断 Apple 身份验证通过或展示可重复，不伪造 Apple 身份。
- **证据保留在工作区**：`m4b_run1_tls.log`、`m4b_run2_fast.log`、`m4b_run3_fast.log`、`m4b_run4_scheduled.log`、`m4b_run5_discover.log`、`m4b_run6_gated.log`、`m4b_run7_gated.log`、`m4b_run8_final.log` 及构建/烧录日志未纳入版本库；用户 UI 观察为对话证据，未记录精确时间点。

## 2026-12-18 · 提取 chunked 解码为纯 C 模块并补齐主机测试（8/8 通过；当时构建镜像 0xd7c20 尚未烧录）

- **代码改动**：将 `Transfer-Encoding` 解析与有界 chunked 请求体解码从 `airdrop_tls.c` 移到新模块 [airdrop_http.c](../../firmware/components/airdrop_protocol/airdrop_http.c) / [airdrop_http.h](../../firmware/components/airdrop_protocol/include/airdrop_http.h)，并加入 `airdrop_protocol` 的 `CMakeLists.txt`。`airdrop_tls.c` 改为调用 `airdrop_has_chunked_transfer_encoding()` 与 `airdrop_chunked_decode()`；仍使用 8 KiB `decoded_body` 上限，读到终止零块及可选 trailer 才完成并发送 200。头解析改为按逗号分隔 token 精确匹配 `chunked`（不区分大小写），避免 `notchunked` 等误判；`POST /Discover` 的响应内容与仅允许 `/Discover` 的边界未变。
- **主机测试**：新增 [test_airdrop_http.c](../../tests/test_airdrop_http.c) 并接入 [tests/CMakeLists.txt](../../tests/CMakeLists.txt)。覆盖 `Transfer-Encoding` 大小写/多值列表/非 token、多个 chunk、十六进制大小写、chunk extension、trailer、嵌入 NUL、逐前缀增量解析、输出容量不足、8192 B 精确上限、溢出/截断/错误分隔符与 NULL/空输入。直接 GCC 8.1 C11 `-Wall -Wextra -Wpedantic -Werror` 编译运行通过；完整 CMake/CTest 套件 **8/8 通过**（原 7 项 + `airdrop_http`）。
- **固件构建**：ESP-IDF v6.1.1 下 `awdl_airdrop_tls` 增量构建成功，重新编译 `airdrop_http.c` 与 `airdrop_tls.c`，镜像 `0xd7c20`（883,744 B，应用分区余 57%），本项目源代码无编译警告。构建日志保存在工作区 `m4b_build8_http_module.log`。
- **边界**：上述新镜像仅完成主机测试与交叉编译，**尚未烧录、未做实机验证**；上次实机轮次/启动检查使用的镜像仍为 `0xd7ae0`。此次改动不改变此前 UI/TLS/Discover 实机观察及限制：M4-C/H3 与 M4 仍未按当前源码通过验收，完整 `/Discover` 200 响应接受、Apple 身份验证、`/Ask`、`/Upload`、文件接收与 M5 均未完成。

## 2026-12-18 · 将 M4-B 发送调度保留为三种可切换实验模式（三种构建通过；默认 0xd7c70 尚未烧录）

- **目的**：第二轮/第三轮、最终轮、最终轮之后的实验差异中同时混有随机实例、发送时序和响应处理改动；为后续单变量复验，把已经验证过行为的发送调度保留为编译期 choice，而不是每次重新手改源码。随机实例仍由 `CONFIG_BRIDGE_AIRDROP_RANDOM_SERVICE_ID` 控制，`TCP_NODELAY`、chunked 解码与响应内容不受模式影响。
- **Kconfig 与代码**：`Kconfig.projbuild` 新增 `choice BRIDGE_AIRDROP_NETIF_TX_MODE`，默认 `BRIDGE_AIRDROP_NETIF_TX_BATCH`；`BRIDGE_AIRDROP_NETIF_TX_IMMEDIATE` 对应 run2/run3 的独立高优先级 `tx_task` 立即发送；`BRIDGE_AIRDROP_NETIF_TX_GATED` 对应 run6/run7 的同步窗口内 250 ms 门控即时发送。`awdl_netif.c` 提取共享 `submit_frame()`；BATCH 仍由 `awdl_netif_flush_tx()` 在 echo 同步窗口批量发送，IMMEDIATE/GATED 使用独立 TX 任务及 netif 私有序号，GATED 增加 `awdl_netif_open_window()` 并由 `awdl_echo.c` 在同步窗口调用。启动日志新增 `AWDL-NETIF-TX-MODE mode=batch|immediate|gated`。
- **构建验证**：ESP-IDF v6.1.1 下三种模式均构建成功且本项目源代码无编译警告。默认 BATCH：`0xd7c70`（883,824 B，应用分区余 56%）；IMMEDIATE：`0xd7c80`（883,840 B）；GATED：`0xd7ce0`（883,936 B）。三个独立构建目录的 `sdkconfig` 分别只启用对应模式；构建日志为工作区 `m4b_build9_tx_modes.log`、`m4b_build10_tx_immediate.log`、`m4b_build11_tx_gated.log`。主机测试未改协议模块，仍为 8/8 通过。
- **边界**：三种新镜像**均未烧录、未做实机验证**；板子上次运行的仍是 `0xd7ae0`。模式切换只让后续 A/B 对照成为可能，本身不证明任何调度能稳定显示 UI 或完成 Discover；M4-C/H3、完整 Discover 200 响应闭环、Apple 身份验证、`/Ask`、`/Upload`、文件接收与 M5 均未完成。

## 2026-12-21 · 当前默认 BATCH 0xd7c70 与 IMMEDIATE 0xd7c80 有效实机复验均未完成 TLS、未显示 UI

- **启动与无效轮**：COM5 烧录默认 BATCH `0xd7c70` 后 `m4b_run9_batch_boot.log` 输出 `AWDL-NETIF-TX-MODE mode=batch`、随机服务实例 `3776e3425430`、`s3bridge.local:8771`、TLS listener ready。`m4b_run10_batch_live.log`（随机实例 `f7677ca877d9`）未检测到目标 iPhone：只有其他 AWDL peer，0 个 Echo Reply、0 条 mDNS 查询/应答、0 个 SYN/TCP，故判为**无效轮次**，不计入当前固件 UI 阴性。
- **BATCH 有效轮 `m4b_run11_batch_live.log`**：随机实例 `46ca7ec784ba`；目标 iPhone `ea:93:60:95:eb:b3` 在 +8.944 s 被选为 peer（RSSI −31 dBm）。日志有 15 条 `AWDL-MDNS-Q`、5 个 `AWDL-MDNS-REPLY` 全部 `driver=ESP_OK`、59 条 `AWDL-TCP-RX`（12 个 SYN 相关记录）、80 条 `AWDL-NETIF-TX` 为 `ESP_OK`；但 **0 次 `AIRDROP-TLS-CONNECTED`、0 次 HTTP**，9 个连接 `AIRDROP-TLS-RESULT tls=0`（8 个 status `-80`、1 个 `-26624`）。固件未重启/panic；用户确认本轮**未看到 `s3bridge`**。
- **IMMEDIATE 对照**：烧录 IMMEDIATE `0xd7c80`，`m4b_run12_immediate_boot.log` 输出 `AWDL-NETIF-TX-MODE mode=immediate`、随机实例 `b5b318e8f6b3`。`m4b_run13_immediate_live.log`（随机实例 `87c5221a54f7`）中目标 iPhone 在 +8.944 s 出现（RSSI −34 dBm）；日志有 13 条 `AWDL-MDNS-Q`、5 个 mDNS 应答 `ESP_OK`、26 条 `AWDL-TCP-RX`（4 个 SYN 相关记录）、31 条可见 `AWDL-NETIF-TX` 为 `ESP_OK`（另 1 条为串口截断/交织的日志行，不构成明确驱动失败）；仍为 **0 次 TLS 连接、0 次 HTTP**，2 个 `AIRDROP-TLS-RESULT tls=0`（status `-80`、`-26624`）。用户确认本轮**未看到 `s3bridge`**。GATED 当前构建尚无本轮匹配重测；历史 run7（`56e86c1a048b`，含 chunked 解码的门控变体）为 1 个 mDNS 应答、45 个 SYN、93 TX、18 RST、0 TLS/HTTP，UI 未出现。
- **恢复与判定**：对照后重新烧录默认 BATCH `0xd7c70`；`m4b_run14_restore_batch_boot.log` 确认 `mode=batch`、随机实例 `ca3a322f32f5`、TLS listener ready。当前证据：目标 iPhone 能到达 mDNS/TCP，但默认 BATCH 与 IMMEDIATE 均未完成 TLS，用户 UI 均未显示；TX 模式单一切换不足以恢复握手，早期两次阳性仍不可重复。M4-C/H3 与主里程碑 M4 未通过；下一步先排查 TLS flight 与 AWDL 窗口/重传/日志的时序并补 GATED 匹配对照，完整响应/身份及 M5 属验收外后续。证据日志均保留在工作区，未纳入版本库。

## 2026-12-21 · M4-B 后协议扩展：Receiver /Ask 200 与 /Upload 解码、Sender 最小任务上板启动

- **范围**：双向 AirDrop 均在范围内。此前 Receiver 的 `/Ask` 200（111 B binary plist）与 `/Upload`（`Expect: 100-continue`、`x-dvzip`/`x-cpio`、chunked 状态机、stored/zlib dvzip 与 ODC CPIO 解码，64 KiB 有界缓冲，仅记录元数据）已实现并通过主机测试，未实机。
- **Sender 协议栈**：提交 `8eb7d6b`、`f5cb9a5`、`aee723b`、`783cd23` 依次加入 binary plist `/Ask` 构造、chunked/stored dvzip 帧、HTTP 状态行与状态机；`/Ask` 响应 binary plist 解析（`ReceiverPseudonym`/`ReceiverPushToken`）；抽象传输上的 Ask→Upload 会话驱动；mDNS PTR/SRV/TXT/AAAA 跨消息合并的 peer 表与 mbedTLS TLS 1.2 客户端 transport（Everyone 实验 profile，不校验证书）。主机测试增至 15/15。
- **运行时接入（提交 `c340449`）**：新增 `CONFIG_BRIDGE_AIRDROP_SENDER`（默认 `n`，依赖 `BRIDGE_AIRDROP_NETIF`）与 `airdrop_sender_task.c`：启动后最多等待 60 s 选完整 peer，非阻塞 IPv6 TCP `connect` + `select`（15 s），TLS 握手 12 s，随后同一连接 `POST /Ask` → `POST /Upload` 发送内置 69 B `hello.png`（ODC CPIO + stored dvzip），单次尝试后退出。`awdl_echo.c` 在 mDNS 响应回调中把记录送入 peer 表，并在每个已同步 AWDL peer 窗口内广播 37 B `_airdrop._tcp.local` PTR 查询。新增 `experiments/awdl_airdrop_sender/sdkconfig.defaults`。
- **上板（COM5，ESP-IDF v6.1.1，Sender 实验镜像）**：首次构建 904,848 B，烧录哈希校验通过；`logs/sender_boot_probe.log` 的 20 s 采集中日志出现 `SENDER started`、`AirDrop advertiser active host=s3bridge.local port=8771 flags=136`，并观察到 AWDL 同步 peer，窗口内 6 次 `SENDER-MDNS-QUERY frame=125 driver=ESP_OK`；堆最低 159,568 B，无 panic。但未出现 `SENDER-PEER`/`SENDER-TCP`/`SENDER-TLS`/`SENDER-RESULT`。
- **补诊断与复烧**：`airdrop_sender_observe_mdns()` 增加 `SENDER-MDNS-RX peers=… complete=… instance=… records=…`（仅在 peer 数变化或完整 peer 出现/切换时打印），镜像 905,152 B 零警告构建并烧录 COM5；25 s 采集 `logs/sender_boot_probe2.log` 期间未观察到 AWDL peer（`RX since last report` 的 `sync_samples=0`），因此没有查询与响应日志，堆稳定（最低 160,356 B），无错误。
- **判定**：Sender 上板仅证明任务启动、AWDL 查询驱动接受与无崩溃；iPhone 未在采集期间回复 mDNS（或未打开 AirDrop 接收面板），端到端发送、原生接收提示与文件送达**未验证**。板卡保留 Sender 实验镜像；Receiver `/Ask`、`/Upload` 与既有 TLS Finished 时序问题仍未实机解决。原始日志保留在工作区，不纳入版本库。

## 2026-12-21 · Sender 端到端实机通过（ESP32-S3 → iPhone 原生 AirDrop，hello.png 送达）

- **环境与条件**：ESP-IDF v6.1.1，ESP32-S3-DevKitC-1（v0.2，16 MB Flash），COM5，Sender 实验固件（AWDL 信道 6，`s3bridge.local:8771`，同时保留 Receiver TLS 监听）。目标 iPhone 为 iOS 26.x，解锁亮屏，停留在控制中心“隔空投送”接收面板并明确选择“所有人（10 分钟）”，分享表单/相册关闭，RSSI −39 至 −43 dBm。实验配置启用 `BRIDGE_AIRDROP_SENDER=y`、`BRIDGE_BLE_AIRDROP=y`（20 s）、`BT_ENABLED=y`、`BT_NIMBLE_ENABLED=y`、`ESP_COEX_SW_COEXIST_ENABLE=y`，关闭随机服务实例。
- **最终镜像与成功证据**：最终 Sender 镜像 1,138,288 B（`0x115e70`）烧录校验通过，`logs/sender_live_8_final.log`（60 s）：BLE 广播启动 → 仅 4 次 mDNS 查询 → 3.71 s `SENDER-MDNS-RX peers=1 complete=1 instance=0023b1678c26._airdrop._tcp.local records=7` → `SENDER-PEER host=adf5a327-06c9-461b-b98e-fa54464366ed.local ipv6=[fe80:0:0:0:e893:60ff:fe95:ebb3] port=8770 flags=111611` → `SENDER-TCP bind result=0 errno=0`、`SENDER-TCP connected` 4.76 s → `SENDER-TLS connected` 6.86 s → 12.10 s `SENDER-RESULT ok=1 ask=200 upload=200 transfer=D93BD7DB-0FB3-492D-B480-CBC5F3411B16 sender=374152775a98`。全程无 panic/abort；启动堆 70,868 B，过程中最低 49,068 B（较早 BLE 阶段最低 46,768 B），BLE 广告结束后约 77,604 B，最大内部连续块 31,744 B。**用户确认**：iPhone 弹出 s3bridge 的原生隔空投送接收提示，点“接受”并在相册/文件中收到 `hello.png`。
- **前一版复现**：`logs/sender_live_7_bind.log`（100 s，镜像 1,138,224 B）：2.54 s 收到 `1ebc76f86a84._airdrop._tcp.local` 应答（端口 8770、flags=111611、AAAA 为 iPhone 的 AWDL 链路本地地址）；3.66 s TCP 连上，8.50 s TLS 握手完成，14.81 s `SENDER-RESULT ok=1 ask=200 upload=200 transfer=55552496-B7C2-49B4-9E05-72C9950B0B88 sender=b280723c8c70`。用户确认同样看到提示、接受并收到 `hello.png`。
- **负结果与根因**：
  - `sender_live_1.log`（60 s，无 BLE、纯组播 PTR）：15 次查询驱动 `ESP_OK`，iPhone 无任何入站 mDNS；入站只有此前缓存的 TCP 连接尝试（3 次连入 Receiver，均 TLS 失败）。
  - `sender_live_2.log`（62 s，QU=1 与组播交替）：59 次查询，仍 0 个 mDNS 应答/包，60 s `SENDER-RESULT peer_timeout peers=0`。
  - `sender_live_3.log`（170 s，用户选择“所有人（10 分钟）”并打开分享表单）：iPhone 发出 15 个 mDNS 查询（解析旧实例/当前实例并带有我们的 PTR 已知应答），我们响应 4 次 `AWDL-MDNS-REPLY`；iPhone 同时作为发送方 7 次连入我们的 8771 端口，其中 `connection=1` **首次出现** `AIRDROP-TLS-CONNECTED version=TLSv1.2 cipher=TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384 peer_cert_bytes=0`，约 8.2 s 后 `AIRDROP-TLS-END http_status=-80 notify=-80`，其余 6 次 TLS 失败；未收到任何 HTTP 请求，Receiver 未闭环。Sender 无应答，因为 iPhone 此时是发送方。
  - `sender_live_4_ble.log`（130 s，启用 BLE 唤醒 45 s、固定实例）：约 7.9 s iPhone 在 AWDL 上广播接收端并以 mDNS 响应发布 `957afbe2b208`（端口 8770、flags=111611、host 为 UUID `.local`）；Sender 解析成功（`SENDER-MDNS-RX peers=1 complete=1`），但 TCP `connect()` 立即返回 errno=118。配置中 `records=6`/`an=1 ar=5` 证实包含 PTR/TXT/SRV/NSEC/AAAA。
  - `sender_live_5_scope.log`（130 s，仅加 `sin6_scope_id=3` 和邻居学习）：`SENDER-PEER ipv6=[fe80:…e893:60ff:fe95:ebb3]` 与响应源相同，仍 errno=118；判定 lwIP 的源地址选择/路由需要绑定本机 AWDL 地址。
  - `sender_live_6_diag.log`（16 s）：iPhone 未处于接收状态，板卡选中其他 AWDL peer（`76:99:65:7b:19:d8`），用于确认诊断固件启动正常。
- **修复**：启用仓库已有的 BLE Continuity 唤醒广播（`ble_airdrop_start`）；`awdl_netif` 暴露 netif index、本机 IPv6、link/地址状态，并允许把 mDNS 响应源 IPv6+MAC 预写入 lwIP ND6 邻居缓存；Sender `connect()` 前 `bind()` 到自身 AWDL 链路本地地址（scope=3）；mDNS 查询从固定组播升级为通用构造器 + 发现阶梯（首轮 QU=1 PTR，随后按缺失项追问 SRV/TXT/AAAA，选中完整 peer 后停止）；peer 表忽略 `_services._dns-sd._udp.local` 类型 PTR（成功轮见 `peers=2` 即此污染，清理后 `peers=1`）。主机测试 15/15 通过。
- **判定**：**Sender 方向最小端到端路径通过**（ESP32→iPhone，Everyone 10 分钟匿名实验 profile，单文件 69 B `hello.png`，两次独立复验）。仍属实验：需 iPhone 解锁亮屏并在 Everyone 接收态、BLE 唤醒必需、单次尝试、无 Contacts Only/Apple 身份验证、无大文件流式。Receiver 方向新获得一次 TLS 握手成功证据但未完成 HTTP，`/Ask`、`/Upload`、落盘与 USB 转发仍未实机通过；M4-B 默认 BATCH/IMMEDIATE 的 UI 阴性结论不变。板卡保留最终 Sender 实验镜像。原始日志 `logs/sender_live_*.log` 保留在工作区，不纳入版本库。

## 2026-12-21 · 总览文档同步、宿主验证与 Receiver 时序复核（无新实机轮次）

- **目的**：把 12 月 21 日 Sender 两次实机送达与 Receiver 的真实进展同步到总览文档；复核 E5/E6 时序证据，明确下一项可执行的 Receiver 工作。本轮未烧录、未改变板卡镜像，也未新增 iPhone 实机轮次；COM5 仍保留最终 Sender 实验镜像 1,138,288 B，不把其运行当作默认 Receiver 复验。
- **文档同步**：更新 [README](../README.md)、[PROJECT_PLAN](../PROJECT_PLAN.md)（V1.4）、[awdl-validation](awdl-validation.md)、[architecture](architecture.md)、[protocol-research](protocol-research.md)、[open-source-airdrop-research](open-source-airdrop-research.md)、[m4b-tls-timing-experiment](m4b-tls-timing-experiment.md) 与 [awdl_airdrop_tls 实验说明](../experiments/awdl_airdrop_tls/README.md)。统一口径：范围为双向 AirDrop；Sender 方向 Everyone 匿名实验两次送达内置 69 B `hello.png`，但仅单文件/单次/无流式与 Apple 身份；Receiver 仍以 M4 未按当前固件通过、M5–M7 未打通记录。修正旧文档声称 Receiver 不含 `/Ask`、`/Upload`、板卡恢复默认 BATCH 等过期表述；同步 [Kconfig.projbuild](../firmware/main/Kconfig.projbuild) 的 `BRIDGE_AIRDROP_NETIF` 帮助文字为已包含自动 `/Ask` 与有界 `/Upload` 解码（仅元数据），不改变任何配置默认值或固件行为。
- **宿主验证**：用既有 GCC 8.1 MinGW 对象直接运行 12 个 C 测试与 2 个 Python 夹具测试，全部通过；`demo_download_http` 在普通沙箱因 Windows 临时目录权限报 `PermissionError`（不是断言失败），改用较宽权限重跑同一未改动测试后通过，合计 **15/15**。构建日志记录的工具链为 ESP-IDF v6.1.1；本轮仅改 Kconfig 帮助文本，默认 `awdl_airdrop_tls` 增量构建成功，镜像 **888,560 B**（0xd8ef0，应用分区余 56%），未烧录；未重新编译 Sender 实验镜像，板卡镜像仍为 15:37 成功日志对应版本。
- **Receiver 时序复核（E5 run22）**：从 `m4b_run22_e5_trace_verbose.txt` 提取 CKE→Finished 入队耗时：conn1 154.565 ms（4.621512→4.776077 s）、conn2 144.371 ms（10.874230→11.018601 s）、conn3 149.120 ms（15.090707→15.239827 s）、conn7 151.929 ms（26.599033→26.750962 s）。四次 `TLS_UP` 中仅 conn1 达到 `TLS_END status=0`；conn7 已回 ACK 并发出 `/Discover` 应用数据但响应阶段 `-80/-78`，conn2/3 未完成 HTTP。E5 的初始 flight 分窗确实让握手层完成率从 E1/E2 的 0/18、1/11 提升至 4/14，但 Finished 到下一同步窗口的等待仍使端到端闭环只有 1/14，支持继续针对 CKE 后时序优化，而不是重做 mDNS/Discover 字段。
- **新发现的混杂变量（待下一实验控制）**：代码复核显示，成功的 BATCH/E5 由 `echo_task` 将同一组 `wifi_sequence`/`awdl_sequence` 传入 `awdl_netif_flush_tx()`，网卡帧与 Echo/MIF 共用递增序列；IMMEDIATE/GATED 的内部 TX 任务使用独立 `net_wifi_sequence=0x2000`、`net_awdl_sequence=0x4000`；E6 fast path 使用独立 `fast_wifi_sequence=0x6000`、`fast_awdl_sequence=0x7000`，mDNS responder 另有 `0x900/0x900`。因此 IMMEDIATE/GATED/E6 与 BATCH 的对照同时改变发送时机与序号/并发环境；E6 未被 ACK 只能严格归因于“E6 这个实现”，不能单独证明纯窗口外时机必然失败。该限制已写入时序文档、协议研究与验证矩阵；后续先统一或单独控制序号分配，再评估同窗即时发送、CPU 240 MHz、ECDHE P-256（默认组序 X25519）等候选，全部需新构建与真实 iPhone 实机验证，本轮不将其记作成功或已实现优化。
- **下一步实机所需**：需要用户让目标 iPhone 处于发送方原生 AirDrop 分享/选择 `s3bridge` 的状态，并明确允许将 COM5 上当前可用的 Sender 镜像替换为 Receiver 实验镜像。在此之前不擅自烧录、不虚记 `/Ask`、`/Upload` 或 M5–M7 通过。

## 2026-12-21 · Receiver E7–E13 实机进展：Discover 闭环、确认收到 `/Ask`，定位入站记录上限

- **范围与纪律**：在用户确认后依次烧录 COM5，单一变量推进 Receiver。Sender 已通过的单文件镜像未被删除，但板卡当前保留 **E13 实验镜像**。所有成功均以日志/用户界面为证据；E13 的 8192 B 配置修改仍待一次有效 `/Ask` 实机轮次确认，不记作通过。E8–E11 期间用户确认 iPhone 原生面板出现过 `s3bridge` 并点选发送显示“等待中”；E13 首轮用户反馈没有看到 `s3bridge`。

### 代码改动（可回退，Kconfig 默认关闭者保持旧行为）

- 新增 `awdl_research/awdl_txseq.c/.h`：统一 Wi-Fi/AWDL 序号分配器，用互斥锁把序号预留＋构帧＋radio 提交串行化；`CONFIG_BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE`（默认 n）启用后，`echo_task`、mDNS responder、BATCH/IMMEDIATE/GATED 与 fast path 共用同一序号源。默认关闭时保留旧分配，Sender 默认逻辑不变。
- `awdl_netif`/`awdl_echo`：新增 `BRIDGE_AIRDROP_NETIF_TX_SAME_WINDOW_POST_FLIGHT`，只有当前 AWDL 可用窗口截止时间未到才即时提交 post-flight 帧，否则回到 BATCH 下一窗口；`awdl_tls_trace`、`awdl_netif` 增加对应 trace。
- `airdrop_tls.c`：新增 `BRIDGE_AIRDROP_TLS_FORCE_P256`（`mbedtls_ssl_conf_groups` 仅 secp256r1）；`BRIDGE_AIRDROP_QUIET_HTTP_RESPONSE` 将 quiet 延到 HTTP 响应提交后，并把请求摘要日志移到响应提交后；`BRIDGE_AIRDROP_TLS_SHORT_REQUEST_POLL` 在 1000 Hz tick 下用 1 tick 等待 WANT_READ；`BRIDGE_AIRDROP_HTTP_SINGLE_RECORD_WRITE` 将 200 头与 body 合并为一次 `tls_write_all`（384 B 栈缓冲）；`BRIDGE_AIRDROP_TLS_READ_DIAGNOSTICS` 只在读取失败时输出已解密字节与最多 48 B 明文前缀；`BRIDGE_AIRDROP_ASK_STAGE_LOGS` 仅用于 E13 观测构建，延后输出 Ask 头/体/plist/响应提交阶段时间戳，并启动打印实际生效 `TLS_CONFIG`。均默认 n。
- 新增实验配置：`sdkconfig.unified_split_quiet_batch`（E5+统一序号对照）、`sdkconfig.unified_fast_after_split`（E7）、`sdkconfig.e8_same_window_fast_p256_240m`、`sdkconfig.e9_quiet_http_p256_240m`、`sdkconfig.e10_short_poll_p256_240m`、`sdkconfig.e11_single_record_http_p256_240m`、`sdkconfig.e12_read_diag_p256_240m`、`sdkconfig.e13_in8192_read_diag_p256_240m`、`sdkconfig.e13_obs_in8192_ask_logs_p256_240m`（新观测构建，仅构建未烧录）。E8 起启用 CPU 240 MHz、应用与 mbedTLS 性能优化（-O2）；E10 起 `FREERTOS_HZ=1000`；E13 仅把 `MBEDTLS_SSL_IN_CONTENT_LEN` 从 4096 提到 8192。

### 实机与环境实验

| 编号/日志 | 固件与变量 | 实测结果 | 结论/边界 |
| --- | --- | --- | --- |
| E7 `m4b_run24_e7_unified_fast_live.log` | E6 + 统一序号/串行提交；180 s；镜像 893,792 B | 13 次连接，4 次到达 `TLS_UP`，0 次 HTTP/`/Discover`；15 个 `AWDL-NETIF-TX-FAST` 驱动 OK | Finished 在窗口后立即提交仍无有效 ACK/无 HTTP；E6 失败不是单纯序号问题，但窗口外立即提交路径未恢复，后续改用同窗门控 |
| E8 `m4b_run25_e8_same_window_p256_240m_live.log` | 同窗即时提交 + P-256 + 240 MHz + PERF；180 s；镜像 897,232 B | 11 次连接，4 次 `TLS_UP`（conn1/7/10/11），2 次完整 `/Discover`→200 `status=0`（conn1/10）；SKE 记录从 305 B 变 338 B；用户确认原生面板可见 `s3bridge` | P-256/同窗快路径使握手与 Discover 请求/响应多次闭环；新的瓶颈是 200 响应记录发出太晚，iPhone 未 ACK 响应体，仍无 `/Ask`。E8 conn7 的 `-135` 后续由 E12 解释为 `/Ask` 路径 |
| E9 `m4b_run28_e9_live_foreground.log` | E8 + quiet 延长到 HTTP 提交后、请求摘要延后；110 s；镜像 897,632 B | 10 次连接，5 次 `TLS_UP`，4 次完整 `/Discover` 200 `status=0`（conn3/8/9/10）；0 HTTP Ask/Upload | 减少 UART 阻塞后重复性提高；trace 显示 conn3 加密响应仍比可用窗口晚约 6 ms，被排到下周期。后台采集的两段日志中断不计作完整轮次 |
| E10 `m4b_run29_e10_short_poll_live.log` | E9 + 1000 Hz + `serve_http` 1 ms poll；120 s；镜像 897,600 B | 13 次连接，8 次 `TLS_UP`，5 次完整 `/Discover` 200 `status=0`（conn1/5/9/10/13）；0 Ask 日志 | conn13 响应头加密记录 108,671,816 us 发出、体记录 108,674,044 us 发出；客户端 ACK 仅到 378,659,715（覆盖第一条128B头记录），未覆盖第二条187B体记录，故无 `/Ask` |
| E11 `m4b_run30_e11_single_record_live.log` | E10 + 200 响应头体合并单次 `tls_write_all`；120 s；镜像 897,632 B | 6 次连接，4 次 `TLS_UP`，3 次 `/Discover` 200 `status=0`（conn1/3/5）；conn6 TLS_OK 后 `-135`；用户点选显示“等待中” | conn5 单条 286 B 应用记录 seq=2928985706 于 t=30,041,626 us 发出，RX ACK ack=2928985992（=seq+286）于 t=30,048,232 us 完整覆盖，随后 RST；证明 Discover 完整响应可在单窗口被接收。仍未解析出 `/Ask`，根因待 E12 |
| E12 `m4b_run31_e12_read_diag_live.log` | E11 行为 + 读取失败诊断；100 s；镜像 897,552 B | 6 次连接，5 次 `TLS_UP`；conn5 `/Discover` 200 `status=0`；conn6 `TLS_UP` 后读错误 `status=-135 received=99 header=99 chunked=1`；另有两次不可用连接 `-80 received=0` | **决定证据**：conn6 已解出 99 B 明文，hex 前缀解码为 `POST /Ask HTTP/1.1\r\nUser-Agent: AirDrop/1.0\r\nCon...`；随后读取请求体下一 TLS 记录时 mbedTLS 返回 `-135`。iPhone 确实发起 `/Ask`，问题缩小到 TLS 入站记录读取能力 |
| E13 `m4b_run32_e13_in8192_live.log` | E12 + 仅 `MBEDTLS_SSL_IN_CONTENT_LEN=8192`；110 s；镜像 897,568 B | 11 次连接，6 次 `TLS_UP`，3 次 `/Discover` 200 `status=0`（conn1/3/7），3 次读取错误均 `-80 received=0`（未进入 HTTP）；**无 `-135`、无 `/Ask`、无 `/Upload`**；用户反馈本轮未见 `s3bridge` | 无有效 Ask 样本，修复**未验证**，不记通过。保留原 E13 构建（sha256 165b3239…43db249）。后续尝试第二轮采集的权限升级被拒绝，按用户要求停止实机并讨论 |

### 根因分析与当前基线

- **Discover 响应核对**：从 `discover_response.inc` 提取 158 B，`plistlib.loads` 得 `ReceiverComputerName='s3bridge'`、`ReceiverModelName='ESP32-S3'`、`ReceiverMediaCapabilities=b'{"Version": 1}'`（Data 14 B）；与 OpenDrop `handle_discover()` 三字段及 espDrop receiver oracle 一致。`ask_response.inc` 111 B plist 两字段解析正确。Discover 响应字段不是阻塞点，E12 已见 iPhone 收到后继续 `/Ask`。
- **`-135` 含义与证据链**：mbedTLS 4.1.1 中 `PSA_ERROR_INVALID_ARGUMENT=-135` 映射 `MBEDTLS_ERR_SSL_BAD_INPUT_DATA`。E12 conn6 trace 中客户端在首条记录后继续发送 TCP 载荷 1400+1400+1400+248 B（较大第二条 TLS 记录约 4.45 KB）；当时 `CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN=4096`，而 Discover 的第二条约 3.96 KB 小于上限。入站内容上限过小是与位置/长度高度吻合的候选根因；密文含记录头与 AEAD 开销，不等于明文长度。E13 将上限提为 8192 B 是单变量验证，尚待有效 Ask 样本确认。
- **连接管理审查**：`airdrop_tls.c` 当前为单任务顺序 `accept→handle_connection→close`，`static tls_session_t session`、`request_buffer`、`decoded_body` 仅由该任务使用，无并发共享竞争；`listen(...,4)`、最多 64 次连接后退出。espDrop `docs/receive-flow.md` 的 CONFIRMED 注记说明匿名 iOS 26→macOS 26.6.2 对照中 `/Ask` 接受后另开 TCP/TLS 连接 `/Upload`；E12 的 `/Ask` 也来自 Discover 后的新连接，顺序接受可兼容“新连接”拓扑但会排队并行尝试。暂不重构多 worker，待真实 `/Upload` 出现再决定；正式保存阶段需绑定 TransferID/接受状态，当前 `/Upload` 仍是实验自动处理、不解码落盘。
- **E13 观测构建（未烧录）**：`awdl_airdrop_tls_e13_obs` 与 E13 协议行为相同，仅增加启动 `TLS_CONFIG IN_CONTENT_LEN=... OUT_CONTENT_LEN=...` 及延后输出的 `ASK_HEADER_RECEIVED`、`ASK_BODY_COMPLETE`、`ASK_PLIST_DECODED`、`ASK_RESPONSE_SENT`；镜像 899,936 B，sha256 `08AE62755F971CC9341A1D5B10AFCEFB069D337174A0276914E95CCDAE8EE54A`，ESP-IDF v6.1.1 零警告构建。阶段日志在响应交给 TLS/lwIP 后输出，避免重新引入 UART 阻塞。`ASK_RESPONSE_ACKED` 无固件日志：mbedTLS 不提供 TCP ACK 回调，仅能从 trace 的 TX seq 与随后 RX ACK 覆盖离线判定，且 TCP ACK 不代表 iPhone 接受业务响应。原 E11/E12/E13 构建目录、hash 与日志全部保留。
- **项目基线建议**：E11 = Discover 请求/200 已被实机验证；E12 = 确认收到 `/Ask` 头并定位读取失败；E13 = 入站上限 8192 B，等待有效实机验证；E14 = 待验证独立新连接的 `/Upload`、100-continue、chunked 与 CPIO/dvzip；E15 = 待实现/验证文件保存。硬件保存介质以可用且有界流式方案为准，SD/SPIFFS 为候选，当前不提前决定。Master 计划 M4/M5–M7 仍保持未通过。
- **离线验证**：观测构建目标编译成功；重新从源码编译并运行 `test_awdl_tls_trace`、`test_airdrop_sender` 通过；其余 10 个已有 C 宿主二进制与 sender/ask plist 校验复核通过，`demo_download_http` 因沙箱临时目录 ACL 未在本轮重跑（此前较宽权限下通过）。最终代码/文档改动尚未提交 Git。

## 2026-12-21 · E13 观测版实机验证成功：完整 `/Ask` 四级通过；E14 收到真实 `/Upload`，设备端 dvzip 解码待修

- **E13 观测构建烧录**：用户确认后将 `awdl_airdrop_tls_e13_obs`（899,936 B，sha256 `08AE6275…E54A`）烧录 COM5，哈希校验通过。启动日志实证 `TLS_CONFIG IN_CONTENT_LEN=8192 OUT_CONTENT_LEN=4096 IN_CONFIG=8192 OUT_CONFIG=4096 FREERTOS_HZ=1000`，确认 8192 B 配置生效。
- **run34 `m4b_run34_e13_obs_ask_stages_live.log`（120 s）——Ask 验证成功**：
  - 服务 `service_id=c2c6c90d3d43`；conn1 完整 Discover 200 `status=0`（wire4029→decoded3918），conn2 TLS失败，conn3 完成真实 `/Ask`。
  - `ASK_HEADER_RECEIVED route=/Ask header=99 chunked=1 t_us=22795662`；
  - `ASK_BODY_COMPLETE wire=4419 decoded=4406 chunked=1 t_us=23873463`；相对头约1.078 s（新连接/window等待）。
  - `ASK_PLIST_DECODED valid=1 parser=airdrop_sender_parse_ask_response bytes=4406 t_us=23873579`；为有界顶层 binary plist 结构校验。
  - `ASK_RESPONSE_SENT route=/Ask status=200 body=111 t_us=23876684`；`AIRDROP-HTTP-200 route=/Ask content_type=application/x-apple-plist body=111`；`AIRDROP-TLS-END connection=3 http_status=0 notify=0`、`RESULT tls=1 status=0`。
  - HTTP 摘要：`POST /Ask`、`User-Agent: AirDrop/1.0`、`Connection: keep-alive`、`Transfer-Encoding: chunked`，请求体前缀 `bplist00`。**输入上限 4096→8192 的候选根因得到实机确认：头99 B、体wire4419→decoded4406 全收、plist有效、Ask 200提交。** 用户界面此次先显示“正在发送”。
  - **业务后续证明 Ask 被 iPhone 接受**：conn4 为独立新 TCP/TLS 连接（源端口49861），自动发送 `POST /Upload`；`Content-Type=application/x-dvzip`、chunked=1、`AIRDROP-UPLOAD-BODY wire=5907 body=5894`。随后服务器 `http_status=-1/status=-1`，用户界面由“正在发送”转为失败。TCP ACK 阶段未单独表格化；iPhone 主动续到 `/Upload` 已越过单纯 TCP ACK，实证业务接受。
- **E14 内存回退构建**：在独立 `awdl_airdrop_tls_e14_upload_alloc`（900,656 B）中只为 Upload 增加分配/解码日志与 CPIO scratch 降级（64 KiB→32 KiB→复用8 KiB静态缓冲），协议/Discover/Ask不变。
  - run35 `m4b_run35_e14_upload_alloc_live.log`：120 s 只有1次完整 Discover，无 Ask/Upload（用户反馈未见 `s3bridge`），不计入 Upload 结论。
  - run36 `m4b_run36_e14_upload_alloc_retry_live.log`：再次实证 Ask 四级全部成功（wire4419→decoded4406、plist valid、200，conn5）；conn6新连接 Upload `application/x-dvzip` chunked，wire5922→body5909。`AIRDROP-UPLOAD-ALLOC-FALLBACK what=cpio requested=65536 free=89472 largest=43008`，说明此前 status=-1 的直接原因确为第二块64 KiB CPIO scratch 连续堆不足。降级 `scratch=32768 allocated=1` 成功；`AIRDROP-UPLOAD-DECODED result=corrupt files=0`，随后 `AIRDROP-UPLOAD-REJECT reason=corrupt result=-2`，iPhone显示失败。堆最低约55 KB（快照点），无panic/看门狗。
- **E14b run37 `m4b_run37_e14b_upload_probe_live.log`（901,040 B）——真实载荷格式取证**：再次 Ask 四级成功；conn5 新连接 Upload，`application/x-dvzip` chunked wire5907→body5894。`AIRDROP-UPLOAD-BODY-PREFIX bytes=64 prefix_hex=0000002b789c3330370041646002e59b9b99c24903032388a4a1a9b1a191a1b9a9899111b23018e831000054c00ed800000045789c3330370041043034343030`。
  - 格式解读：首4 B大端 `0x0000002b`=43，后43 B为 `78 9c ...` 标准 zlib 流；紧接 `0x00000045`=69 与下一段 `78 9c ...`。离线 Python `zlib.decompress` 第一块得78 B，开头 `070707...` ODC CPIO头。**外层 `[u32 BE len][zlib]` 与解码器假设一致，不是 espDrop stored 格式。**
  - 但设备 `AIRDROP-UPLOAD-DVZIP-PROBE result=corrupt cpio_bytes=0`，`AIRDROP-UPLOAD-DECODED result=corrupt files=0`。说明失败在目标端解压层（或解压失败后再到CPIO）；host测试用 puff 注入而目标用 ESP-ROM `tinfl_decompress_mem_to_mem(..., TINFL_FLAG_PARSE_ZLIB_HEADER)`，尚无逐块证据确定第一块还是后续块/对齐/校验问题。offline未改固件逻辑。
- **E14c 逐块诊断构建**：仅新增每个 block 的 index/stored/length/position/produced/capacity 与 `DVZIP-INFLATE-FAIL` 位置/剩余容量日志，901,344 B。run38/run39/run40/run41（各120 s）均未出现 `/Ask`→`/Upload`：run38仅1次Discover；run39多次TLS重试仅1次完整Discover；run40 0次TLS完成；run41 1次Discover、2次TLS完成无Ask；用户确认 run40 没看到 `s3bridge`。这些轮次属发现/展示不稳定，不触发逐块诊断，不据此判解码器结果。板卡保留 **E14c** 镜像；E13 obs/E14/E14b/E14c 原产物与日志保留。
- **当前结论**：E13 = `/Ask` 真实请求完整接收、plist有效、200已提交且iPhone继续到新连接 `/Upload`，实机通过（自动接受实验profile）。E14 = Upload 实际到达且传输/分块可收完，内存降级后可执行解码，但目标端 dvzip 解压返回 corrupt，未通过；E15保存与USB转发未开始。下一步优先离线审查目标 tinfl 与块边界/输出对齐，或在下次有效 Upload 时取 E14c 逐块日志，不盲改文件保存或扩大缓冲。
- **E14d 离线复核与取证缺口（2026-12-22）**：检查全部日志与工作区，E14b/run37 **只保存了前64 B十六进制前缀，没有保存5894 B完整 Upload Body**，也没有原始串口文件或 `.dvzip/.cpio` 落盘；E14c 四轮未触发 Upload，无法补取。因此不能伪造“全部块双实现交叉验证”的结果，完整载荷比对必须等下一次有效 Upload 采样（建议诊断构建把完整 body 以分块 hex 写入被 gitignore 的本地日志）。对现有64 B可验证的完整部分只有 block0：头47 B（`0000002b` + 43 B zlib payload），后17 B仅为block1头`00000045`及前13 B压缩字节。
  - Python 3.14 `zlib.decompress(block0_payload)`：OK，输出 **78 B**，`sha256=c2bf8fa5bd128b93f9ed3f8b3083a49b3d169de815d934fdace3c637b0abae76`，`adler32=0x54c00ed8` 与输入末尾四字节 `54 c0 0e d8` 一致；输出前76 B+`.\\0`，magic `070707`。
  - ESP-IDF 安装目录仅有 `esp_rom/include/miniz.h` 声明/状态枚举，无PC可链接的 ROM tinfl 实现；外部下载 miniz 源码本轮网络失败。仓库宿主测试使用的 `tests/third_party/puff.c` 并非 ESP-ROM tinfl：用现有相同适配器对实际block0运行，得到93 B且自第58输出字节起与 Python zlib 不一致（虽返回成功），说明 **宿主 puff 测试只覆盖了简单合成夹具，不能代表真实动态 zlib 流或ROM行为**。该结果不能单独证明目标端在哪一块/为何失败，需要低层 `tinfl_decompress` 状态或完整 body 交叉验证。
- **下一步（未烧录）**：保留 E14c 当前板卡镜像；离线先把 E14d 诊断设计为低层 tinfl 状态输出（DONE/FAILED/ADLER32_MISMATCH/NEEDS_MORE_INPUT/HAS_MORE_OUTPUT/BAD_PARAM）、输入/输出偏移与64位 hash，并能在一次有效 Upload 时把完整 decoded body 分块输出到本地日志供 PC 全块 zlib 验证；不将未证实的换库方案当作修复。
- **E15 实机流式闭环验证成功（2026-12-22 run47）**：用户确认烧录新镜像 `awdl_airdrop_tls_e15_stream_verify` 903,008 B，sha256 `0368FF181E75218E2B25C3AA6658471D7E10AA6C9ECC57F64519F18EB43F0231`（启动堆172,792 B，最大连续块131,072 B，无panic/看门狗）。同次会话完整走通 Discover200→Ask四级（header99/body4419→4406/plist valid/Ask200提交）→新连接Upload `application/x-dvzip` chunked wire5894→body5881。`AIRDROP-UPLOAD-STREAM-START input=5881 dict=32768 output_limit=131072` 后：
  - `UPLOAD-STREAM-FILE name="./s3-bridge-demo.bin" declared=65536 received=65536 sha256=f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033 hash_status=0`；
  - `UPLOAD-STREAM-FILE name="./._s3-bridge-demo.bin" declared=229 received=229 sha256=d362934581da3df11fcaa9be3c2278a62ef9bdcb7fbb764e4c601f6a87493ccc hash_status=0`；
  - `AIRDROP-UPLOAD-STREAM-RESULT result=ok files=2 bytes=65765`。
  - 这证明 ESP32 目标端真实低层增量 `tinfl`→32KiB环字典→增量ODC CPIO parser→带文件名的sink已完整走通；主文件与AppleDouble sidecar的字节数/SHA-256与run46 Python zlib离线结果逐字节一致。**本镜像仍故意只有哈希验证sink，不保存文件、不返回Upload200**；旧固定缓冲路径随后按预期打 `AIRDROP-UPLOAD-ALLOC-FALLBACK`/旧解码corrupt并返回失败，iPhone仍应显示投送失败。E15文件保存/真正200仍未完成，但流式解码与文件流边界已验证通过。
- **E14d 代码准备与离线宿主验证（2026-12-22，未烧录）**：
  - 新增默认关闭 `BRIDGE_AIRDROP_UPLOAD_CAPTURE`：仅在诊断镜像中，HTTP chunked 解码完成、得到原始 decoded body 后，用 PSA `psa_hash_compute(PSA_ALG_SHA_256)` 计算长度+摘要，输出带 `UPLOAD_CAPTURE_BEGIN/DATA/END` 标记的128 B分块hex；专属 `tools/capture_upload_body.py` 从 COM5 读取时把标记hex从普通串口日志剥离，解码并校验长度/SHA-256，写到 `logs/upload_capture/*.dvzip`（gitignored本地受控目录），不改变TLS/解码缓冲或写板载存储。另新增 `tools/analyze_dvzip_capture.py` 对完整样本逐块运行 Python zlib、报告 offset/length/Adler32/output SHA-256并拼接CPIO。
  - 新增默认关闭 `BRIDGE_AIRDROP_UPLOAD_TINFL_LOWLEVEL` 与独立 `airdrop_upload_diagnose_tinfl()`：生产 `airdrop_dvzip_decode`/`mem_to_mem` 路径不变；诊断只走原始 frame，对每块调用底层 `tinfl_decompress`（`PARSE_ZLIB_HEADER|USING_NON_WRAPPING_OUTPUT_BUF`）并输出 `TINFL_DIAG block_index/block_offset/compressed_len/input_consumed/input_remaining/output_offset/output_capacity/output_produced/tinfl_status/adler32/final_status`，区分 DONE/FAILED/ADLER32_MISMATCH/NEEDS_MORE_INPUT/HAS_MORE_OUTPUT/BAD_PARAM/PARAM；stored块单独报告，不替换解码库。
  - 新配置 `sdkconfig.e14d_capture_tinfl_diag_p256_240m`，独立构建目录 `awdl_airdrop_tls_e14d_capture_tinfl` 编译成功无本项目告警，镜像 **903,952 B**，sha256 `B8FA16B171259F3B5BB3F5EA5885E6BB76A1652EE6823D44DD45B355355C3B79`。原E14/E14b/E14c产物hash保留，板卡仍E14c，未烧录E14d。
  - 主机侧：`test_airdrop_upload`、`test_airdrop_sender` 重新编译运行通过（注：前者注入 puff 仅覆盖合成夹具，不作为真实DVZIP基准）；`capture_upload_body.py --from-log` 用真实block0包成标记流测试，成功还原47 B二进制并校验sha256 `2ad8b1bd9df97c54a4cf94f9d1f37bef3b5f33e2ae92e2e50f444e42ee767911`；`analyze_dvzip_capture.py` 报告 block0 length43、output78、Adler32匹配、output sha256 `c2bf8f…ae76`、magic070707。完整5894/5909 B样本仍需下次经确认的有效实机采集E14d。
  - **E14d 实机尝试（均未取得样本）**：用户再次确认烧录并配合后，将 E14d 写入 COM5 哈希校验通过。run42 专用采集150 s：AWDL 仅出现其他对端 `0a:ab:21:39:ee:a3`，目标 iPhone `ea:93:60:95:eb:b3` 无 mDNS/TCP，0 目标连接、0捕获。run43 重试150 s：目标 iPhone 进入 AWDL，日志记录7次 TCP SYN/连接尝试全部 TLS 握手未完成（`AIRDROP-TLS-RESULT tls=0`：1次-26624、6次-80），`AIRDROP-TLS-CONNECTED=0`、无Discover/Ask/Upload，DTR/RTS复位后仍无有效会话；无 panic/看门狗。原因只能确定为本次 E14d 轮次握手未成功，不能据此区分固件布局/时序与 iPhone 状态。`logs/upload_capture/` 仍无 `.dvzip`，raw普通日志未保存捕获hex。板卡当前 E14d，原E13/E14/E14b/E14c保留；按不盲重试原则停止本轮烧录，下次样本捕获需先取得至少一次有效 Ask→Upload。
  - **run44 重试180 s（仍无样本）**：用户继续配合但反馈未见 `s3bridge`；专用采集返回无非完整捕获。日志目标iPhone在约+122s才出现，5次TCP尝试全部 `tls=0 status=-80`，0 `TLS-CONNECTED`/Discover/Ask/Upload，0 `UPLOAD_CAPTURE`/`TINFL_DIAG`，无panic/看门狗。启动堆 **162,108 B**、最大内部连续块118,784 B，相比 E13 obs 启用 E14d 前约171 KB 低约9 KB；代码审查：`airdrop_upload_diagnose_tinfl()` 的 `static tinfl_decompressor diagnostic_decompressor` 在 BSS 常驻约10 KB（含三套 Huffman 表），即使未到 Upload 也占用启动堆。此为诊断实现应改项（下次改为仅在诊断调用期间动态分配并立即释放，或进一步拆分独立诊断构建），尚不能断言它就是握手失败根因。本轮停止继续烧录/采集，不盲改解码库或CPIO。
  - **E14e 最小修正（2026-12-22，先构建未烧录）**：`airdrop_upload_diagnose_tinfl()` 按建议将 decompressor 改为仅在诊断执行期间 `malloc(sizeof(tinfl_decompressor))`，全部成功/失败/截断/缺终止返回路径均经统一 `done: free()` 释放；分配失败记录 `TINFL_DIAG_ALLOC_FAIL` 并返回corrupt，不影响正式解码路径/协议逻辑。新配置 `sdkconfig.e14e_capture_tinfl_nostat_p256_240m` 与独立目录 `awdl_airdrop_tls_e14e_capture_tinfl_nostat` 编译成功，镜像 **904,080 B**，sha256 `15D9A863AD7EDE21F5515A11B49741ECBB0FCF167AA6A0BD50802E536EED4423`；原 E14d 903,952 B 镜像保留。`xtensa-esp32s3-elf-size` 对比：E14d BSS **1,722,654 B** → E14e **1,711,662 B**，静态 BSS 实际减少 **10,992 B**；text/data 仅诊断代码各+64 B/镜像+128 B。宿主重新编译 `test_airdrop_upload`、`test_airdrop_sender` 通过；两 Python 工具语法校验通过（py_compile缓存写入被沙箱拒绝后用内存 compile 检查）。未证明此修正必然使握手成功，需要下一次经用户确认的 E14e 实机采集确认实际启动堆是否回到约173 KB、是否取得完整样本。
  - **E14e 实机成功取得完整真实样本（run46，2026-12-22）**：run45 启动堆173,100 B、5次TLS完成/3次Discover200 status0，但用户未见`s3bridge`，无Ask/Upload。用户重开AirDrop面板后 run46（`logs/m4b_run46_e14e_capture_retry_serial.log`）启动堆173,100 B，前5次TLS失败，conn6 Discover200 status0，conn7完成真实 Ask四级（header99、wire4419→decoded4406、plist valid、200提交），conn8新连接 Upload `application/x-dvzip` chunked `wire5907→body5894`。专用采集器保存并校验本地受控原始样本 `logs/upload_capture/upload_e14e_20261222_111437.dvzip`（gitignored）：5894 B，SHA-256 `f70c1ef6840d5836e561b299cf911878caf2cbe70c67303b62603321f52316fa`。用户界面显示“投送失败”。
  - **目标端 tinfl 逐块真实状态（决定性）**：`TINFL_DIAG block_index=0 compressed_len=43 input_consumed=43 remaining=0 output_offset=0 capacity=8192 produced=78 status=0(DONE) adler32=0x552c0edd`；block1 len69 consumed69 produced97 output_offset78 capacity8114 statusDONE adler32=0xb714158b；**block2 len5511 consumed2949 remaining2562 output_offset175 capacity8017 produced8017 status=2(HAS_MORE_OUTPUT) adler32=0x95aa7f09 final=TOO_LARGE**。后续块未到达。即 ROM tinfl 前两块成功，第三块是输出缓冲区不足，不是FAILED/ADLER32_MISMATCH；生产 `mem_to_mem` probe 返回corrupt只是封装隐藏了状态。
  - **离线 Python zlib 完整验证**：对原样保存的5894 B逐块解析6个zlib block，全部Adler32匹配；输出长度依次 78、97、65536、99、229、521，合计 **66,560 B**；拼接CPIO magic `070707`，SHA-256 `d163a2ad04589a2678f7c011e163c8528af8faee3f999e65f01d716ad318fed9`。block2本身有效并展开65536 B。目标端失败与Python一致定位到输出容量，而非tinfl算法错误或CPIO Parser失败（CPIO尚未进入）。
  - **容量根因**：run46 `AIRDROP-UPLOAD-ALLOC-FALLBACK what=cpio requested=65536 free=77868 largest=31744`；32768重试同样失败（largest31744），降级复用静态 `decoded_body` 8192 B。两重不足：实机运行时最大连续块不足64 KiB/32 KiB；且当前 `TLS_UPLOAD_MAX_CPIO_BYTES=65536` 本身小于真实解压CPIO 66,560 B。即使64 KiB分配成功，最终也会在尾部 block3–5+trailer超过上限。E14b此前 `corrupt` 与E14c/14e逐块状态一致，应纠正为输出容量/流式处理缺失，不能归因于ROM tinfl。E14未通过，下一步需改为有界流式解压/CPIO解析（或至少可行分块解码/落盘）并重新设计分配，不能只把固定缓冲微调。
  - **E15 第一阶段：增量 ODC CPIO 解析器（2026-12-22，代码/主机测试，未烧录）**：在 `airdrop_upload.h/.c` 新增 `airdrop_cpio_stream_init/feed/finish` 与 `airdrop_upload_sink_fn`，小状态机增量接收 header76/name/payload，任意feed边界可跨TLS/解压输出块；常规文件数据只按块交给 sink、不整包留存，受 `max_output_bytes` 与最多4个常规文件界限；新增 `AIRDROP_UPLOAD_ERR_SINK`。新增 `tests/test_airdrop_cpio_stream.c` 并注册CMake，17B分片合成归档、sink失败、越界、缺trailer、坏magic检查通过；既有 `test_airdrop_upload` 通过。
  - 用真实run46样本离线zlib重建完整66560 B CPIO（存放在临时目录，不进仓库），以每片 **13 B** 输入驱动增量解析器：`finish=ok files=2 emitted=65765`，两个常规文件完整流式输出——`./s3-bridge-demo.bin` 65,536 B，SHA-256 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033`；AppleDouble sidecar `./._s3-bridge-demo.bin` 229 B，SHA-256 `d362934581da3df11fcaa9be3c2278a62ef9bdcb7fbb764e4c601f6a87493ccc`；与CPIO原始字节位置逐字节匹配。说明增量CPIO层可正确处理真实分块边界与Apple双文件；E15实现sink时需决定忽略sidecar或单独保存，不把它当主文件。目标端新构建 `awdl_airdrop_tls_e15_stream_parser` 904,112 B，sha256 `8B3610EF71AF1D8D311514DA17D494AA026B4BC4F755C2E865870DA150366217` 编译零告警（仅含新解析器、尚未接入服务端）；当前板卡仍E14e。
  - **尚未完成**：目标端低层 tinfl 增量输出（32 KiB字典环/输出回调）接入此CPIO增量解析器，以及真实文件落盘/USB sink、HTTP成功响应策略；下一步须完成这些后再实机E15，不把仅解析验证记为文件保存通过。
  - **E15 第二阶段：目标端增量 tinfl→CPIO 流函数（2026-12-22，代码/目标编译，未烧录）**：新增仅在 ESP 平台提供的 `airdrop_dvzip_stream_to_cpio(body,body_len,dict,dict_size,cpio)`：调用者提供4字节对齐的至少32 KiB 2的幂字典环；函数逐DVZIP块使用低层 `tinfl_decompress(..., TINFL_FLAG_PARSE_ZLIB_HEADER)`，不再用 `mem_to_mem`，每次最多写到字典剩余空间，收到 `HAS_MORE_OUTPUT` 后按环偏移继续、把新产生输出块立即喂给 `airdrop_cpio_stream_feed()`；`DONE`后校验整块输入已消费；`NEEDS_MORE_INPUT`/其它状态映射截断/损坏，stored块原样流给解析器。新增 `AIRDROP_UPLOAD_ERR_ALLOC` 表示诊断/字典相关分配失败。sink回调签名扩展为 `(ctx,name,declared_size,data,len)`，使真正存储sink能按文件切换并忽略`._*` AppleDouble sidecar。decompressor仅调用期间malloc/free；本函数不保存整份CPIO/文件数据。目标新构建 `awdl_airdrop_tls_e15_stream_parser` 904,144 B，sha256 `96BB20C2F9CBA18E40CE8D09039FFF78B8BF819BC2BB3601E6982AD53E1E6DE4`，零告警；宿主 `test_airdrop_cpio_stream`、`test_airdrop_upload`、`test_airdrop_sender` 通过。**尚未接入 `serve_upload`/字典预分配/存储或USB sink，未上板，不能记E15通过。**
  - **E15 第三阶段：接入serve_upload哈希验证并实机通过（run47，见上）**：新增默认关闭 `BRIDGE_AIRDROP_UPLOAD_STREAM_VERIFY` / `sdkconfig.e15_stream_verify_p256_240m`。`serve_upload` 在接收前一次分配 `65536 B body上限 + 32768 B tinfl字典环` 工作区；body完成后调用 `airdrop_dvzip_stream_to_cpio()`，PSA SHA-256 sink按 `(name,declared_size)` 边界增量计算每文件哈希并记录 received；仅当全部流结束/CPIO trailer完成后 `result=ok`。本轮仍执行旧路径以对照且故意送失败响应，后续真实存储版本需移除旧路径、由持久化成功决定200。

## 2026-12-22 · E15 单文件真实持久化：流式写物理Flash、用户发送成功与独立读回SHA一致

- **物理容量与分区**：之前镜像头声明2MB，但实机启动日志 `Detected size(16384k) larger than ... image header(2048k)`；新构建头声明16MB，实机启动 `SPI Flash Size : 16MB`，分区表显示 `storage Unknown data 01 82 00200000 00200000`（data/spiffs分区标记，实际试验直接raw访问，未挂载文件系统）。factory仍为原 `0x10000–0x200000`，NVS/PHY不动；storage位于旧2MB范围之后的物理保留区0x200000–0x400000。
- **E15 storage实现**：新增 `airdrop_storage.c/.h` 与默认关闭 `BRIDGE_AIRDROP_UPLOAD_STREAM_STORAGE`。`serve_upload` 接收前一次分配 `64 KiB body上限+32 KiB tinfl字典环`，body完成后低层增量解压→增量ODC CPIO parser→storage sink。sink忽略 `._*` AppleDouble sidecar，只接受一个安全basename主文件；按声明大小擦除storage起始对齐扇区，边收边分块 `esp_partition_write()`（无整文件堆副本），同时PSA SHA-256；`finish`核对received==declared，随后分块 `esp_partition_read()` 回读重新SHA-256并比较，全部成功才发Upload 200和`AIRDROP-UPLOAD-STORAGE-OK`。实验镜像 `awdl_airdrop_tls_e15_storage` **902,480 B**，sha256 `653A04C36E5B03EE58E2A8001D2538ADFE02D2C6FF8B96F90F52203E1A480A1E`，编译零告警，经用户明确同意烧录COM5并哈希校验。
- **run48** `m4b_run48_e15_storage_live.log`（180 s）：已见16MB启动、storage分区、启动堆172,912 B、最大连续块131,072 B；仅3次Discover200 status0、后续多次TLS失败，无Ask/Upload/存储事件。
- **run49** `m4b_run49_e15_storage_retry_live.log`（180 s，未换固件）：启动相同；conn2 Discover200；conn3完整Ask四级（header t_us22575652、body wire4419→decoded4406 t_us22582152、plist valid t_us22582268、response200提交t_us22584688，`status=0`）。采集窗口内未记录到Upload/`AIRDROP-UPLOAD-STORAGE-*`，约+60s conn4 tls=1 status=-26624等待失败，其余重试。用户随后反馈 **iPhone显示“发送成功”**。之后run50 `--no-reset`读取20s仅见周期心跳/其他对端，无延迟成功日志（推测上传成功发生在采集窗口结束后，设备未持久保存运行日志）。
- **独立Flash读回实证（决定性）**：用 `esptool --chip esp32s3 -p COM5 -b 460800 read_flash 0x200000 0x10000` 读取真实物理storage分区到临时文件：65536 B，**SHA-256 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033`**，与run46/47真实主文件 `./s3-bridge-demo.bin` 完全一致；内容含256种不同字节值非空白。esptool读回会硬复位板卡。直接Flash数据+用户iPhone成功界面证明文件确实经设备端流式解码并持久化，非仅PC捕获。
- **证据边界**：未采集到 `STORAGE-FILE result=ok ... readback=ok`、`AIRDROP-UPLOAD-STORAGE-OK` 或HTTP200原始串口行，因此不声称已保留这些日志；但esptool独立读回的内容哈希是最终落盘结果的直接证据。当前只支持单个常规主文件、raw storage起始槽位，无文件系统、名称目录、多文件列表、下载接口；sidecar被忽略而非保存；未接通USB CDC-NCM/Windows浏览器。原E13/E14/E14b/E14c/E14e/E15verify所有镜像、日志、真实本地样本保持。

## 2026-12-22 · R6 组合固件实机：内存回退、iPhone 上传、目录持久化与 Chrome USB 下载

- **环境与刷写**：ESP32-S3-DevKitC-1（v0.2，16 MB Flash），ESP-IDF v6.1.1，目标 iPhone（EA:93:60:95:EB:B3，iOS 26.x），Windows 11，Chrome 159.0.8154.113。TinyUSB 接管原生 USB 后 `COM5` 消失，调试/刷写 UART 使用 CH343 `COM4` 115200；Windows 网卡 `Espressif Systems USB net`（以太网 4）MAC `FA-5B-1B-92-0E-7B`、DHCP `192.168.73.2/24`，设备 `192.168.73.1`。
- **run51 首版组合镜像启动**：镜像 995,792 B，sha256 `9eece70b55b0fb02862703ca8defe278eb296fff11763aaeac1c2542a98a9874`；`logs/m4b_run51_r6_usb_airdrop_boot.log` 记录 16 MB、factory/storage 分区、TinyUSB ready、`airdrop_tls` TLS_CONFIG IN=8192/OUT=4096、随机实例 `2dcf06536ed2`，无 panic。空闲 heap=139,480 B、min_heap=137,380 B、largest=94,208 B。`/api/airdrop` 返回 `{"available":false}`、`/airdrop-download` 404；状态页与 `/demo-download` 65,536 B 哈希一致。
- **run52 首轮 iPhone 交互与内存问题（`logs/m4b_run52_r6_usb_airdrop_upload.log`，240 s）**：用户当时反馈面板没看到 `s3bridge`，但串口显示 +36.458 s iPhone PTR 查询并收到应答、+37.553 s 查询随机实例 TXT、+40.723 s `AIRDROP-TLS-CONNECTED connection=1`、+41.948 s `POST /Discover` 完整读取（wire4029/header99/chunked/body3918）并回 158 B 200，`tls=1 status=0`；之后多次握手 `-80/-26624`，无 Ask/Upload。活跃连接期 heap 约115–129 KB、min_heap 低至99,444 B、largest 低至65,536–73,728 B，远低于 65,536+32,768=98,304 B 的 E15 固定工作区，推断直接上传会分配失败。
- **内存优化构建与 run53 启动**：`serve_upload` 在 STREAM_STORAGE 且最大内部连续块不足98,304 B时回退 compact：encoded body 上限24,576 B + 字典32,768 B，单次申请57,344 B；`stream_dict=body+body_capacity` 保持对齐。组合配置 TinyUSB NTB 改为每方向2个×2,048 B；静态内部DRAM数据从40,183降到29,175 B。新镜像 **984,864 B**，sha256 `82b9edda9743bd05dcb8978890d40432e66a9e71a71a6cd82bc2d88c0fc5c8e8`，经COM4烧录哈希校验。`logs/m4b_run53_r6_memfix_boot.log`：heap_init 四段 230,368+22,308+32,768+8,168=293,612 B 可动态分配；空闲 heap=150,504 B、min_heap=148,808 B、largest=106,496 B；随机实例 `d6c81c826489`。USB NCM 重新枚举/取地址正常，演示下载仍65,536 B/约0.37 MB/s哈希一致。
- **run54 实机上传成功（`logs/m4b_run54_r6_memfix_upload.log`，240 s）**：用户再次配合，最终确认 `s3bridge` 出现且 iPhone 发送成功。日志：约+48.765 s PTR 查询/应答（此前约+24.7 s有 TLS 尝试1后 `-26624`，之后多次失败）；+164.13/+170.46/+175.70 s connection6–8 TLS完成但 HTTP `-80`；+180.919 s connection9 TLS，+182.134 s `/Discover` 200；+204.147 s `/Ask` 四级全部通过（header99、wire4419→decoded4406、plist valid=1、response111 B 200）。新连接 connection=11 +210.287 s TLS 1.2；+211.198 s `AIRDROP-UPLOAD-WORKSPACE mode=compact body_limit=24576 dict=32768 free=131636 largest=81920`；+214.409 s `AIRDROP-UPLOAD-BODY application/x-dvzip chunked=1 wire=5906 body=5893`；`STORAGE-INIT storage offset=0x200000 size=2097152 sector=4096`；+214.409 s `STORAGE-META result=invalidated offset=0x1ff000 size=4096`；+214.81 s `STORAGE-FILE-START name="s3-bridge-demo.bin" declared=65536 erase=65536`；+215.244 s `STORAGE-FILE result=ok name="s3-bridge-demo.bin" bytes=65536 sha256=f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033 readback=ok`、`STORAGE-META result=ok ... bytes=65536 sha256=f0a3…d7033 offset=0x1ff000`、`AIRDROP-UPLOAD-STORAGE-RESULT stream=ok storage=ESP_OK files=2 bytes=65765`、`AIRDROP-UPLOAD-STORAGE-OK files=2 bytes=65765`、`AIRDROP-TLS-RESULT connection=11 tls=1 status=0`。该轮运行期最低空闲堆 **59,220 B**，上传完成后约148,980 B，无 panic/看门狗/ALLOC-FAIL。此为用户确认的R6完整匿名接收成功；时间跨度从抓取开始约215 s，界面显示不稳定仍需关注。
- **run55 HTTP 下载与设备日志（`logs/m4b_run55_r6_download.log`）**：`/api/airdrop` 返回 available=true、name=s3-bridge-demo.bin、size65536、源SHA-256；`/airdrop-download` HTTP200 chunked，`Content-Disposition attachment; filename="s3-bridge-demo.bin"`、`X-Airdrop-Sha256=f0a3…d7033`、no-store。curl保存65,536 B、耗时约0.21 s、哈希一致；设备日志 `STORAGE-DOWNLOAD result=ok name="s3-bridge-demo.bin" bytes=65536 sha256=f0a3…d7033`。下载后 heap约148,980 B、largest81,920–106,496 B。
- **run56 重启持久性（`logs/m4b_run56_r6_reboot_persist.log`）**：RTS复位后 `rst:0x1 POWERON`，App version `11c68c4-dirty`（内存优化构建于提交前），启动 heap150,504 B/min148,588 B/largest106,496 B；未重新上传即 `/api/airdrop` available=true 且字段相同，下载仍65,536 B、SHA-256一致（约0.209 s）。证明数据槽与最后4 KiB目录记录跨复位保留，旧E15镜像数据被本轮新写入替换。
- **run57 真实 Chrome 保存（`logs/m4b_run57_r6_chrome_download.log`）**：使用本机 Chrome 159.0.8154.113 `--headless=new`、临时profile、DevTools `Browser.setDownloadBehavior` 与真实页面 `Runtime.evaluate` 点击。状态页 `#airdrop-panel` 由 `/api/airdrop` 更新为 `hidden=false`，name=`s3-bridge-demo.bin`、meta显示 `65536 B · SHA-256 f0a3…d7033`；点击 `#airdrop-download` 后Chrome保存 `s3-bridge-demo.bin` 65,536 B、SHA-256完全一致，设备日志 `STORAGE-DOWNLOAD result=ok ... bytes=65536`。本次为无头Chrome自动化真实引擎下载，不是可见桌面窗口手动点击。
- **run58 中断/重试（`logs/m4b_run58_r6_download_abort_retry.log`）**：curl `--limit-rate 8k --max-time 1` 客户端只收到8,192 B并以超时/不完整结束；随后完整重试HTTP200、65,536 B、哈希一致。设备日志却对两次请求均记录 `STORAGE-DOWNLOAD result=ok bytes=65536`，因为服务端已将64 KiB全部写入传输缓冲后才感知不到应用层取消。**不能将此计为服务端成功识别取消**，仍需更大数据/背压或传输层取消机制验收；用户侧可见的临时文件应视为不完整。
- **结论与边界**：R6首次单文件实机全链路通过（iPhone原生发送→ESP32 Discover/Ask/Upload→紧凑工作区/tinfl/CPIO→raw storage写入/回读/目录→USB NCM HTTP→Chrome保存→重启后再下载）；但仍只是匿名自签实验profile、单文件、最近一次目录，无文件系统/多文件/Range续传/下载锁；紧凑body上限24,576 B小于E15的64 KiB，更大文件需要进一步内存/流式设计。三次连续端到端、可靠取消/断线清理、大文件、Contacts Only/Apple身份均未完成，M4/M5–M7最终验收不记通过。原定“不保存完整文件/仅RAM”约束与当前整文件暂存的分歧仍待用户决定。

## 2026-12-22 · R6 稳定性第一轮实机对照：随机实例缓存混杂、固定实例三轮 1/3 完整成功

- **第一轮代码**：纯 ACK同窗快路径最小帧长80→74 B并抽出纯C `awdl_tcp_meta.c/.h`；握手超时45→8 s、请求读取20→8 s；1000 Hz下握手轮询10 ms→1 tick；R6组合默认关闭 `CONFIG_BRIDGE_AIRDROP_TLS_TRACE`。主机 `ctest` 18/18；随机实例候选 `usb_ncm_r6_round1` 981,040 B，sha256 `1feb86c6a93081f223c5775985338b3a21818b79cdf240a46b021daf504c809e`，经COM4烧录校验。串口工具均为 `tools/capture_m4b.py --port COM4 --baud 115200 --duration 120 --output ...`，每轮RTS/POWERON冷启动，iPhone 26.x 解锁亮屏由用户观察并尝试发送。
- **随机实例候选第1轮（`logs/r6_s1_round1_cold.log`）**：advertiser `e74d6e68aca2`，启动heap158,292/min156,352/largest114,688 B，日志无TLS-TRACE。首mDNS应答16.82 s；iPhone查询PTR并查询新实例TXT；connection6于55.707 s TLS_UP但HTTP读取 `-80 received=99`（仅收到Discover头）；connection8于70.399 s TLS_UP、71.463 s完成Discover200（wire4029→body3918）。此后connection9 TLS后HTTP `-80 received=0`，无Ask/Upload；TLS结果：TLS_UP3（1成功Discover、2 HTTP -80）、握手失败11（-80×8、-26624×3）；总34 SYN。用户120 s内未看到 `s3bridge`。运行期heap最低130,084 B、largest最低81,920 B，无panic/分配失败。
- **随机实例候选第2轮（`logs/r6_s1_round2_cold.log`）**：重启advertiser变为`12e0a7622c17`；iPhone查询名统计中旧实例`e74d6e68aca2._airdrop._tcp.local`共10次，新实例查询0次；iPhone查询Known-Answer还携带旧PTR TTL106，设备回复同时通告新实例但未使iPhone切换。20条TLS结果：TLS_UP2（均HTTP `-80`）、失败18（`-80`×8、`-26624`×10）；无Discover200/Ask/Upload，用户未看到UI。**结论：随机实例轮换与iPhone mDNS缓存不一致是此轮失败的直接混杂因素，不能把随机候选两轮简单当作第一轮代码成功率。**
- **固定实例候选**：用户确认后仅关闭 `CONFIG_BRIDGE_AIRDROP_RANDOM_SERVICE_ID`，新构建 `usb_ncm_r6_round1_fixed` 981,024 B，sha256 `2eee96df751f6a2ba56efda4a4633a6fc00b8e5cea4c66efb3495fe62628ac96`，APP `7350110-dirty`，固定advertiser `f85b1b920e78`。sdkconfig确认随机实例未设置、TLS_TRACE未设置、短轮询开启、FREERTOS_HZ1000、TinyUSB NTB 2×2048 B。COM4烧录校验后三轮冷启动：

| 轮次/日志 | 首mDNS应答 | Discover200 | TLS_UP / 握手失败(-80,-26624) | HTTP结果 | Ask/Upload | 用户观察 |
| --- | ---: | ---: | --- | --- | --- | --- |
| fixed-r1 `logs/r6_s1_fixed_round1.log` | 29.972 s | 无 | TLS_UP2 / 失败(-80×1,-26624×0) | 2次TLS后HTTP `-80 received=0`；无HTTP200 | 无 | 120 s内未看到 |
| fixed-r2 `logs/r6_s1_fixed_round2.log` | 12.769 s | 62.152 s、71.655 s | TLS_UP5 / 失败(-80×3,-26624×3) | 2次Discover200；3次TLS_UP后HTTP `-80` | 无Ask | 约60–120 s看到，尝试发送失败/等待 |
| fixed-r3 `logs/r6_s1_fixed_round3.log` | 15.300 s | 30.073 s | TLS_UP4 / 失败(-80×1,-26624×0) | Discover200、Ask200；Upload完成 | Ask四级48.913 s；Upload/STORAGE完成58.895 s | 约30–60 s看到，发送成功 |

- **fixed-r1/r2失败形态**：r1 iPhone主要做5次PTR查询并收到应答，未查询实例TXT/SRV；直到104.46/115.03 s才有两次TLS_UP，均在约1.0–1.1 s后以HTTP `-80 received=0`结束；TLS失败仅1条-80且无-26624。r2 iPhone在12.77 s起PTR并查询实例TXT/SRV/s3bridge.local；connection1/2/3 TLS_UP后HTTP `-80 received=0`（共3次）；connection4 TLS失败-80；connection5/6握手等待后-26624（只见结果，实际等待由缩短后的8 s超时控制）；connection8于61.193 s TLS_UP、62.152 s Discover200；connection10于70.555 s TLS_UP、71.655 s再次Discover200；随后connection11未记录TLS_UP，于83.650 s以`-26624`结束；未出现Ask。日志显示每次TLS失败/关闭后无TLS-TRACE输出，较旧版少了明显串口尾随耗时；但失败仍存在。用户约60–120 s看到UI，尝试发送未成功。
- **fixed-r3完整成功（`logs/r6_s1_fixed_round3.log`，120 s）**：启动heap158,284/min156,344/largest114,688 B。mDNS首应答15.300 s、queries7/responses7；connection1 TLS_UP 20.636 s、21.612 s结束`-80`；connection3 TLS_UP29.035 s、30.073 s `/Discover`200 wire4029/body3918；connection4 TLS_UP44.729 s、48.913 s `/Ask`四级：header99、wire4419→decoded4406、plist valid=1、response111 B200；connection5 TLS_UP56.359 s、57.272 s `AIRDROP-UPLOAD-WORKSPACE mode=compact body_limit=24576 dict=32768 free=132576 largest=77824`，58.338 s `AIRDROP-UPLOAD-BODY wire=5880 body=5867`，58.895 s `STORAGE-FILE result=ok name="s3-bridge-demo.bin" bytes=65536 sha256=f0a3a429…d7033 readback=ok`、`STORAGE-META result=ok offset=0x1ff000`、`AIRDROP-UPLOAD-STORAGE-OK files=2 bytes=65765`、`tls=1 status=0`。运行期heap最低66,244 B、largest最低81,920 B，无panic/看门狗/ALLOC-FAIL/TLS-TRACE行。用户约30–60 s看到 `s3bridge` 且发送成功。之后 `r6_s1_fixed_round3_download.log`：`/api/airdrop` available=true、curl下载65,536 B约0.209 s、SHA-256与源一致，设备 `STORAGE-DOWNLOAD result=ok`。
- **结论**：固定实例三轮中 **用户界面可见2/3、至少一次Discover200 2/3、完整发送成功1/3**。随机实例轮换在连续冷启中导致缓存旧实例，不能作为可靠对照。成功轮相比旧优化镜像run54（Discover 182.13 s、Upload完成215.24 s、min_heap59,220 B）明显更快且min_heap升至66,244 B；但样本小、各轮缓存/连接尝试历史不同，不可严格归因于ACK或超时/ trace哪一项。失败轮仍显示TLS已建立但iPhone不发HTTP，或始终难以完成握手，说明第一轮改动不足。M6/M7最终验收仍未通过；后续需细查r1/r2失败握手序列，再评估按端口状态隔离、ECDSA证书、BLE/缓存策略，并做更大样本冷启动。

### 固定实例失败轮逐连接复核（同批日志离线分析）

- **fixed-r1（全失败）**：iPhone直到约100.2 s才开始建连；port49440 SYN100.201 s→服务器SYN-ACK101.262 s（约1.06 s），ClientHello随后在同窗到达；服务器ServerHello/Certificate类1013+170 B帧在102.327 s、SKE/SHD类412+83 B帧在103.364 s发出（各跨窗口）；客户端104.381 s发来126 B后服务器在104.458 s报告TLS_UP，但服务器80/119 B出帧直到105.525 s下一窗口才出现，同刻HTTP读取以`-80 received=0`结束。port49441握手失败-80；port49442重复类似延迟（TLS_UP后80/119 B下一窗口，HTTP -80）；port49443只有SYN未接受即采集结束。该轮没有HTTP200；表明即使mbedTLS本地握手完成，客户端也会在下一次可发送前关闭/不请求。具体最后两帧是否CCS/Finished需轻量取证确认（本轮trace关闭）。
- **fixed-r2（看到UI但发送失败）**：port53095/53096/53097三次TLS_UP后均HTTP `-80 received=0`，服务器flight常见跨2–3个AWDL周期并被TCP重传。显著队头阻塞例：port53098于36.921 s SYN、服务器SYN-ACK/重传后仍无ClientHello，conn4直到46.950 s才以`-26624`结束；其间port53099于42.114 s SYN，lwIP自动SYN-ACK43.194 s并已收到其ClientHello(1400+96 B43.194 s)，但单线程TLS服务器直到conn4释放后的47.415 s才为该连接发送服务器flight，约延迟4.22 s，随即47.493 s `-80`仅0.079 s结束。类似地port53100在服务器无ClientHello时占用等待，port53101等新尝试也被延迟。conn8/10分别在62.152/71.655 s完成Discover200（两次UI响应），其间connection9失败；Discover后iPhone新开port53841于74.607 s SYN，服务器握手flight后久无Finished，83.650 s `-26624`，未产生Ask。最终该轮TLS_UP5、失败`-80`3、`-26624`3，Ask=0。
- **fixed-r3（完整成功对照）**：port54261首个连接TLS_UP后HTTP -80；port54262握手失败-80；port54263从SYN26945到TLS_UP29035约2.09 s，服务器170/1013 B帧27873 s、412/83 B帧28926 s（两个相邻窗口），客户端30.0728 s发来128+1400+1400+1159 B，Discover200同窗完成。Ask连接65477从SYN40.467 s到TLS_UP44.729 s约4.26 s，经历重复ClientHello(44.651 s再次126 B)和服务器重复flight，最终48.913 s完成Ask。Upload连接65478从SYN52.025 s到TLS_UP56.359 s约3.33 s，随后57.272 s进入compact工作区并成功。成功轮也经历多窗口/重传，但关键客户端Finished/请求与服务器响应落在可用窗口。
- **归因判断**：①已证实随机实例轮换与iPhone旧缓存不一致会破坏连续试验，固定实例为必要控制；②r2的4.22 s延迟直接来自单连接顺序`accept→handle_connection`等待无响应旧连接，缩短超时只缓解；③多轮连接失败与服务器flight跨窗/重传后客户端不继续请求相符，RSA-2048签名与分窗策略仍可能是关键因素，但本轮trace关闭不能把某个具体帧/签名耗时确定为唯一根因；④全局`fast_post_flight_active`/`flight_hold_until_us`串扰尚无直接单变量证据，不能优先归因。第一轮改动可能降低单次等待与串口阻塞，但没有解决连接排队与跨窗握手可靠性。
- **下一步建议（未实施）**：优先解决单连接队头阻塞（至少允许新ClientHello及时进入握手，如双会话/非阻塞多路状态机；或给出不牺牲成功率的短时快速淘汰策略并实测）；同时增加默认低开销、仅失败时输出的握手里程碑计数（不打印160行trace），以便确认r1最后80/119 B帧性质与Finished/ACK丢失点。ECDSA-P256实验证书可作为之后单变量，与端口隔离/排队策略分开验证；A5/BLE/随机实例继续隔离。上述优先级依据此批日志，仍待下一轮实验确认。

## 2026-12-22 · R6 失败摘要诊断候选首轮（`r6_diag_round1_cold.log`，120 s，全失败）

- **镜像/环境**：用户确认后COM4烧录 `firmware/build/esp32s3/usb_ncm_r6_diag/s3_bridge_usb_ncm.bin` 982,592 B，sha256 `3b320bed7cd93676b8763e2636a4a035ece95f3f79dc72ec6e3007c5e1dc03e6`，启动日志APP `3689a28`，固定实例`f85b1b920e78`、TLS_TRACE关闭、FAILURE_SUMMARY开启。RTS/POWERON冷启动120 s，用户未见`s3bridge`；无panic/看门狗/ALLOC-FAIL；mDNS应答有、18条TLS结果全部失败，无Discover200/Ask/Upload。
- **7条 `TLS_UP` 后失败**（conn1/2/4/15/16/17/18，port51401/51402/51404/51417..51420）：摘要均 `stage=http_wait tls=1 status=-80 tx=6/1433 rx=9/1622`，`last_tx=16:338,16:9,14:6,16:45`，`last_rx`末段合计约51 B（分段/分片读取）。`http_ms`分别843/924/4095/926/846/1961/2012，`rx_age_ms`≈`http_ms+6`表示握手后无HTTP请求数据。服务器确实生成并BIO发出完整握手（96+939+338+9+6+45=1433 B）；实际AWDL `eth=80/119` 服务器CCS/Finished在`TLS_UP`后约923.9/1008.3/911.0/1003.6/926.9/938.9/942.9 ms才首次发出（下一周期），conn1/2/15/16等与客户端RST同轮；conn4首轮最终flight后客户端RST较晚但复传与错误同轮。port51401具体：客户端CKE/Finished126 B日志16459.4 s；mbedTLS完成/最后TX提交时`tx_age≈http_ms`；AWDL最后出帧17491.6 s（eth80+119），同刻接收RST flags0x14、HTTP `-80 received=0`、close_notify=-80。**证实最终flight在lwIP等下一窗口，与iPhone超时/RST临界竞争；不是服务器未产生Finished。**
- **11条握手失败**：
  - conn3/5/6/7/8/10/13：`tx=4/1382`=96+939+338+9，`rx=2~3 calls/1496 B`，最后tx无CCS/Finished；客户端只送到ClientHello总量（例如接收分段`16:5,01:1395,06:96`），未送有效CKE/flight。阶段handshake，状态全-80，持续约3.1–5.2 s。
  - conn12/14：`tx=2/1035`=96+939，`rx=2~3/1496`，约538/530 ms后-80；服务器只发ServerHello+Certificate即失败。
  - conn9：`tx=0/0 rx=0/0`，dur3.168 s后-80；conn11：`tx=0/0 rx=0/0`，dur8.025 s后-26624（握手超时）。两条均未让mbedTLS收发任何字节，说明新连接等待旧会话/无ClientHello占位。
- **摘要边界**：`last_tx`六次明确对应完整握手及CCS/Finished类型/长度；`last_rx`按mbedTLS net BIO每次recv返回首字节与长度记录，TCP/record可拆成`16:5,01:1395,06:96`等，其中`01/06/44/ba…`是分片体内字节，不是TLS content-type。不能逐项当完整记录；TX边界更可靠。
- **判断**：此轮无成功样本；主要直接证据是最终服务器flight跨AWDL周期的空口延迟与客户端超时竞争，其次单线程队头阻塞。RSA签名耗时/全局fast-hold串扰/证书算法未被本轮证明；115200同步逐帧日志（AWDL-NETIF-TX/ AWDL-TCP-RX等）可能放大关键路径延迟，应作为下一单变量候选；ECDSA与并发不能混在同一次先测。M6/M7仍未通过。

## 2026-12-22 · R6 逐帧日志静默候选三轮冷启动（Discover200 2/3轮出现，UI/Ask 0/3）

- **镜像/条件**：用户确认后COM4烧录 `firmware/build/esp32s3/usb_ncm_r6_quiet/s3_bridge_usb_ncm.bin` 981,600 B，sha256 `59d5285f8fd75a354953547d4318a7697e5001a61453dfaabd35340061f24cf2`，APP `5fbf1e7`；固定实例`f85b1b920e78`、QUIET_FRAME_LOGS开、FAILURE_SUMMARY开、TLS_TRACE关。三轮RTS冷启动120 s：用户均未看到`s3bridge`，未发送；无panic/看门狗/ALLOC-FAIL。启动heap约158,212 B，运行样本min_heap低至125,728 B。
- **日志开销对照**：静默三轮 `AWDL-NETIF-TX eth=`、`AWDL-NETIF-TX-FAST`、`AWDL-TCP-RX`均为0条（诊断基线194/11/167条）；`AWDL-ECHO-TX`/`AWDL-ADVERT-TX`仍约各120–130条，mDNS应答保留，失败摘要保留。
- **quiet-round1（`r6_quiet_round1_cold.log`，16条TLS结果）**：tls0 -80×6、-26624×2；tls1 status0×3、-80×4、-26624×1。3次Discover200：86.8201、101.5097、111.9900 s；无Ask/Upload。失败摘要13：握手4帧1382×4、2帧1035×1、0/0×2，TLS_UP后http_wait失败5。conn8 `TLS_UP`后http_wait971 ms、-80、rx8/1622无HTTP；conn4/11/16收到部分HTTP头（`HTTP-READ-ERR received=99 header=99 chunked=1`，前缀`POST /Discover HTTP/1.1|User-Agent: AirDrop/1.0|`）后-80/-26624；conn9 rx12/3150含`17` application_data片段，8 s超时前服务器发送`15:31` alert，`tx=7/1464`。
- **quiet-round2（`r6_quiet_round2_cold.log`，19条TLS结果）**：tls0 -80×8、-26624×1；tls1 status0×4、-80×4、-26624×2。4次Discover200：77.3849、103.6079、114.1050、119.3224 s；无Ask/Upload。摘要15：握手4帧×5、2帧×1、0/0×1，TLS_UP后http_wait×6；conn3纯握手后0.933 s -80；conn7/10收到99 B Discover头后-80；conn6/12收到application_data片段（例如123 B）后8 s -26624并发出`15:31` alert；conn9收到更多app data后约2 s -80。
- **quiet-round3（`r6_quiet_round3_cold.log`，24条TLS结果）**：tls0 -80×15、-26624×4；tls1 -80×5、无status0；Discover200=0，无Ask/Upload。摘要24：大量握手4帧/2帧/零收发；5条TLS_UP均在http_wait约0.9–4.1 s失败，其中conn24收到部分app data（`last_rx`含`17`片段）后-80；未见`15` alert在conn24摘要最后4。该轮更像iPhone密集重试/连接排队，UI未出现。
- **综合**：静默候选前两轮出现7次Discover200，比诊断基线单轮0次多，且出现收到99 B Discover头/部分application_data的更靠后形态；但第三轮完全0次、三轮UI/Ask/Upload均0。`TLS_UP`后失败仍全部显示服务器`tx=6/1433`含`14:6,16:45`而客户端未给完整后续请求。**结论：没有足够证据把日志静默定为稳定改善；不能宣布根因/可靠性解决。** 下一步应在当前统一序号基础上单独验证最终服务器CCS/Finished的即时空口提交（限定握手post-flight记录，历史E6非统一序号失败需重测），不能把HTTP应答/普通ACK一并移出窗口。并发队列/ECDSA继续分开。

## 2026-12-22 · R6 最终flight即时空口提交首轮（阴性）与静默基线回退

- **镜像/烧录**：用户确认后经COM4烧录`usb_ncm_r6_finalimm`候选。烧录时idf.py重编译为APP `36f8967`，镜像982,080 B，实际产物sha256 `5907da7f74fb2c34167f9e5300c3a1131b5e1249a485b6edb16f8372658fe829`（提交前编译记录`abcdd47f…a3baa3`）；sdkconfig：FINAL_FLIGHT_IMMEDIATE=y、QUIET_FRAME_LOGS=y、FAILURE_SUMMARY=y、UNIFIED_SEQUENCE/SAME_WINDOW/IMMEDIATE_AFTER_FLIGHT=y、TLS_TRACE/RANDOM_SERVICE_ID关闭，固定实例`f85b1b920e78`。esptool Hash verified。
- **r6_finalimm_round1_cold.log（120 s）**：用户未看到`s3bridge`、未发送；625行，逐帧TX/TX-FAST/TCP-RX仍0条，`AWDL-NETIF-FINAL-TX`13条、`AIRDROP-TLS-FAIL-SUMMARY`16条；无panic/看门狗/ALLOC-FAIL。
- **13条FINAL-TX全部outside_window=1**：均`eth=119 raw=145`（Finished Ethernet/TLS帧），tcp_dst=52527/52528/52529/52535/52536/52537/52538/52539/52540/52541/52542/52543/52544；日志只在该帧`esp_wifi_80211_tx`返回ESP_OK后打印。时间分别25378.5/30618.8/36881.5/67330.5/71538.5/76770.5/80948.9/87235.4/91461.9/98763.4/102970.4/109282.2/112419.2 ms。
- **结果**：TLS结果16条= tls1 -80×12、tls0 -80×3、tls0 -26624×1；TLS_CONNECTED13次。全部已完成TLS_UP的摘要为`tx=6/1433 rx=8/1622`，最后`last_tx=16:338,16:9,14:6,16:45`，`last_rx`客户端CKE/Finished尾段，`stage=http_wait status=-80`，`http_ms`905–3053 ms且`rx_age≈http_ms`——FINAL-TX后未收到任何HTTP请求字节。例conn1 port52527：FINAL-TX25378.5 s outside_window=1，HTTP等待2022 ms，27410.4 s `-80 received=0`。另conn4/5/6为握手`tx=4/1382`后无CKE（-80），conn7 `tx=rx=0`满8025 ms -26624。无Discover200/Ask/Upload。
- **判定**：即时提交在驱动层成功，但窗口外发出的CCS/Finished未被iPhone接受/ACK，客户端未进入HTTP；与历史E6非统一序号阴性一致，本轮排除序号命名空间混杂。方案无效，不再重复；不能把“驱动返回OK”当作空口成功。
- **回退/配置整理**：将FINAL_FLIGHT_IMMEDIATE从基础defaults移出至显式`experiments/usb_ncm/sdkconfig.usb_r6_finalimm.defaults`。重新以基础defaults构建`firmware/build/esp32s3/usb_ncm_r6_quiet_restore/s3_bridge_usb_ncm.bin` 981,648 B，sha256 `06bee675919a3ec303e8e2622f12eeafbd417b5404a3d00ebd122ef32b6381fd`，APP`36f8967-dirty`；sdkconfig确认FINAL_FLIGHT_IMMEDIATE未设置，QUIET_FRAME_LOGS/FAILURE_SUMMARY=y、固定实例。经COM4烧录Hash verified；`logs/r6_quiet_restore_boot.log` 8 s启动：POWERON正常、APP36f8967-dirty、实例f85b1b920e78、TLS_CONFIG正常、heap158,216/min156,520/largest114,688 B、无异常。当前板卡为行为等同静默基线的回退镜像；旧981,600 B/59d5…产物已被旧目录自动重编译覆盖，历史记录保留。

## 记录模板

| 项目 | 记录 |
| --- | --- |
| 日期、固件版本或 Git 提交 | |
| ESP-IDF 版本、开发板型号、串口 | |
| Windows 版本及浏览器，iPhone 型号及 iOS 版本 | |
| 实验配置、Wi-Fi 模式和信道、BLE 状态 | |
| 初始可用堆、最低可用堆、最大内部连续块 | |
| 操作步骤、持续时间及日志位置 | |
| 连接、请求或帧计数统计 | |
| 是否通过、失败原因和下一次实验 | |
