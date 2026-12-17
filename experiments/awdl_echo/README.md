# AWDL 同步 IPv6 Echo 探测实验（M2.3 第一步）

验证 ESP32-S3 能否按对端 MIF 通告的信道计划，在双方共同可用的信道窗口内发送 IPv6 Neighbor Solicitation 和 ICMPv6 Echo Request，并收到目标对端可关联的 Echo Reply。这是 M2.3 的探测固件，不是最终 AirDrop 接收实现。

## 工作方式

- Wi-Fi 为未连接 station 模式，固定信道 6，SoftAP 关闭。仍使用混杂回调接收管理帧和数据帧。
- 被动解析 AWDL MIF 的完整 TLV：同步参数、选举 v2、版本/设备类别，以及 16 时隙 Operating Class 信道序列。没有非零版本和设备类别、没有选举 v2 或不是 16 时隙 `encoding=3` 的 MIF 不作为候选对端。
- `BRIDGE_AWDL_ECHO_TARGET` 为 `auto` 时选 RSSI 最强的有效 MIF 对端；也可配置冒号分隔的 6 字节目标 MAC。对端超过 5 秒没有新 MIF 则停止按它发送。
- 从对端 MIF 的 `phy_tx` 与本机接收时刻建立时钟映射，按对端 `next_aw_sequence`、AW 周期、presence 和逐字信道计划计算下一个信道 6 窗口（留 4 TU guard）。没有实现主从选举，不跟随 5 GHz 时隙。
- 到窗口后依次发送：广告本机为子节点的 MIF（逐字回显对端信道计划）、一条 Neighbor Solicitation、一条 ICMPv6 Echo Request。三帧都是 `esp_wifi_80211_tx(WIFI_IF_STA, ..., false)`；发送间隔 2 ms。每一帧的发送都记录计划时刻、实际时刻、迟到微秒数、长度和驱动返回。
- 接收侧检查 BSSID、subtype、LLC/SNAP 与 AWDL 数据头，支持非 QoS、QoS 和首个 A-MSDU 子帧。Echo Reply 必须来自当前对端 MAC 派生的链路本地地址，ICMPv6 identifier 与本次会话一致，才计入 `AWDL-ECHO-REPLY`。收到的 Echo Request 目前只计数，不自动应答。

## 构建、烧录与运行

在已激活 ESP-IDF v6.1.1 的 PowerShell 中从仓库根目录运行，COM 号替换为实际 UART 串口。

```powershell
.\tools\experiment.ps1 -Experiment awdl_echo
.\tools\experiment.ps1 -Experiment awdl_echo -Port COM4 -Task flash-monitor
```

在 **S3 AirDrop Bridge** 菜单中可调：

- `AWDL echo target MAC (auto or xx:xx:xx:xx:xx:xx)`：默认 `auto`。
- `AWDL echo probe groups per boot`：默认 20，每次启动完成即停发并打印 `AWDL-ECHO-DONE`；接收统计继续运行。
- `Wi-Fi channel`：默认 6。

```powershell
.\tools\experiment.ps1 -Experiment awdl_echo -Task menuconfig
```

## 日志与判定

- `awdl_echo: peer=... rssi=... version=... plan=...`：选中或更换对端。
- `AWDL-ECHO-TX group=... sched=... actual=... late=... mif=... ns=... echo=...`：每组发送结果。`ESP_OK` 只代表驱动接受。
- `awdl_echo: AWDL-ECHO-DONE groups=...`：达到配置组数。
- `AWDL-ECHO-REPLY match=1 id=... seq=... src=...`：收到并匹配到来自当前对端的 Echo Reply，才是 M2.3 所需的真实反向证据。
- 每五秒的 `AWDL echo:` 汇总 `groups/mif_ok/ns_ok/echo_ok/failed/valid_mifs/rx_data/rx_ipv6/replies/na`。

主机测试（`tests/test_awdl_data.c`、`tests/test_awdl_link.c`）覆盖数据帧编解码、ICMPv6 校验和、Echo Reply 匹配、MIF 构造/解析回环、时钟映射与信道窗口选择。

## 已知限制

- 尚未实现完整 OWL 选举表、多对端管理和长期同步漂移补偿；当前跟随最活跃/最强的单个合法 MIF 对端。
- 只发非 QoS 数据帧，不实现分片、加密、A-MSDU 发送或信道切换；收包只解析首个 A-MSDU 子帧。尚未附加到 lwIP netif，也没有 mDNS、TCP/TLS 或 AirDrop 服务。
- `auto` 不能识别哪个对端是目标 iPhone；复测时请让目标 iPhone 单独打开 AirDrop 界面靠近开发板，或通过菜单指定其 AWDL MAC。
- ICMPv6 Echo Request 不保证 iPhone 一定应答；即使有回包，也只完成 M2.3 双向 IPv6 的探测证据，不代表 AirDrop 协议可用。

## 2026-12-17 首轮实机结果

- 烧录校验通过。`auto` 选中 `82:9f:18:25:88:aa`，RSSI −69 dBm，version/device class 0xa2/2，plan encoding 3、16 时隙。
- 20 组发送全部完成：每组 MIF 292 字节、NS 112 字节、Echo 96 字节，60 次调用均返回 `ESP_OK`，`failed=0`。实际发送相对计划晚 2–4 µs。首组计划/实际约 825,744 / 825,746 µs。
- 42 秒采集内 `rx_data=0`、`replies=0`、`na=0`，没有 `AWDL-ECHO-REPLY`。同时 wifi_manager 原始计数观察到的数据帧没有一个通过 AWDL 数据解析，不能据此判断对端是否收到了本机帧。
- 首轮结论：发送调度与驱动接受路径实机可用；未取得反向 IPv6 响应，当时 M2.3 未通过。随后打开目标 iPhone AirDrop 复测成功。

## 2026-12-17 复测与通过

- 打开 iPhone 原生 AirDrop 并靠近开发板后，`auto` 选中新的强 RSSI 对端 `ea:93:60:95:eb:b3`（−24 至 −27 dBm），首次确认即收到匹配 Echo Reply。修正源地址日志格式后重新烧录，最终三轮各 65 秒：

| 轮次 | 会话 id | 20 组发送全部接受 | 匹配 Echo Reply | Neighbor Advertisement | 最低可用堆（B） | 最大内部连续块（B） |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| 1 | 0xc023 | 是 | 20 | 20 | 279,016 | 245,760 |
| 2 | 0xf989 | 是 | 19 | 18 | 280,224 | 245,760 |
| 3 | 0xb13e | 是 | 18 | 16 | 278,220 | 245,760 |

- 三轮回复源地址均为 `fe80:0000:0000:0000:e893:60ff:fe95:ebb3`（对端 MAC 的修改 EUI-64），ICMPv6 identifier 分别匹配本轮日志 id，Echo 序号与已发送请求一致。每轮 65 秒、发送迟到 2–48 µs、驱动零失败、无异常复位。
- **M2.3 通过**：三轮各有可关联的真实 iPhone IPv6 Echo Reply。尚未记录 iPhone 型号与 iOS 构建号；链路层双向 IPv6 通过不等于原生 AirDrop 发现或文件接收可用。
