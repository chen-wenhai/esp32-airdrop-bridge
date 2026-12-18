# M4 AirDrop 发现实验（尚未通过）

目标：让目标 iPhone 的原生 AirDrop 面板列出 ESP32-S3。本目录是 2026-12-18 的发现尝试，当前**未通过 iPhone 原生 UI 发现**，不要把日志中的公告发送成功等同于发现成功。

> 2026-12-18 诊断口径修正：本实验只覆盖底层 AWDL/IPv6 与 mDNS/DNS-SD 报文收发以及 BLE 广播；**AirDrop 接收端 TCP/TLS/Discover 应用层尚未建立**。缺少 TLS 服务足以阻止后续 AirDrop 交互，但现有证据尚不能单独证明它就是 UI 不显示的直接原因。下一步按 [实机验证矩阵](../../docs/awdl-validation.md) 的 M4-A（H1 发现接受性）、M4-B（H2 接收端协议与身份能力）、M4-C（H3 原生 UI）分别验证。

## 固件行为

基于已通过的 `awdl_echo` 窗口调度和 `awdl_link` MIF 构造，额外启用：

1. `CONFIG_BRIDGE_AIRDROP_ADVERTISE`：每组窗口在 MIF 后发送一次 AWDL 承载的 IPv6/UDP mDNS 公告（DNS 239 字节，802.11 帧 327 字节），并在收到针对本机的 mDNS 查询时由独立 `mdns_responder` 任务 1 tick 内直接应答。
2. MIF 内嵌 AirDrop 服务响应 TLV：PTR/SRV/TXT（`_airdrop._tcp.local`、服务实例 `f85b1b920e78`、目标主机 `s3bridge`、Advertised port `8771`）。
3. `CONFIG_BRIDGE_BLE_AIRDROP`：NimBLE 非连接旧式 BLE 广播，22 字节 Apple manufacturer data（company `0x004c`、Continuity type `0x05`、version 1、四个零短哈希），限时 120 秒。

mDNS 公告内容：`f85b1b920e78._airdrop._tcp.local` PTR（answer），SRV 指向 `s3bridge.local:8771`、TXT `flags=136`、AAAA 为本机链路本地地址 `fe80::fa5b:1bff:fe92:0e78`（三条 additional，SRV/TXT/AAAA cache-flush）。服务 ID 由 STA MAC `f8:5b:1b:92:0e:78` 生成。

## 构建与烧录

使用 ESP-IDF v6.1.1，在已激活环境的 PowerShell 中从仓库根目录运行。当前同时启用 BLE 的版本用 `awdl_airdrop_ble` 构建目录：

```powershell
$py = "D:\Espressif\v6.1.1\tools\python\v6.1.1\venv\Scripts\python.exe"
$idf = "D:\Espressif\v6.1.1\esp-idf\tools\idf.py"
$args = '-B', 'build/esp32s3/awdl_airdrop_ble', '-DIDF_TARGET=esp32s3',
        '-DSDKCONFIG=build/esp32s3/awdl_airdrop_ble/sdkconfig',
        '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;../experiments/awdl_airdrop/sdkconfig.defaults'
Push-Location firmware
& $py $idf @args build
& $py $idf @args -p COM4 flash
Pop-Location
```

`experiments/awdl_airdrop/sdkconfig.defaults` 固定：AWDL_ECHO 模式、信道 6、80 组探测、广告主机 `s3bridge`、端口 8771、BLE 广播 120,000 ms、NimBLE 1 连接、软件共存。`sdkconfig.defaults` 指 `firmware/sdkconfig.defaults`。

## 关键日志

- `ble_airdrop: advertising Apple AirDrop Everyone profile for 120000 ms: mfg_len=22 company=004c type=05 version=1 hashes=zero`
- `awdl_echo: AirDrop advertiser active host=s3bridge.local port=8771 flags=136 service_id=f85b1b920e78`
- `AWDL-ADVERT-TX group=... dns=239 frame=327 driver=ESP_OK host=s3bridge port=8771 flags=136`
- `AWDL-MDNS-QUERY wanted=1 unicast=0 from=ea:93:60:95:eb:b3`
- `AWDL-MDNS-REPLY unicast=0 frame=327 driver=ESP_OK queries=... responses=...`
- `AWDL-ECHO-TX ... mif=387(ESP_OK)` 表示 MIF 已带内嵌 AirDrop 服务 TLV（无广告时 292 字节）。

## 2026-12-18 实测结果

- 目标 iPhone `ea:93:60:95:eb:b3` 保持 AirDrop 面板亮屏前台并靠近开发板，多轮复位采集；Echo Reply 正常（例如 75、57 个），说明 AWDL 收发仍可用。
- Wi-Fi-only 带 MIF 内嵌服务与 mDNS：iPhone 发来多次针对 `_airdrop._tcp.local` 的查询；发现并修复 `awdl_echo` 任务栈溢出（5,120 → 10,240 字节）后稳定完成 80 组。加入高频 `mdns_responder` 后又发现并修复 `pdMS_TO_TICKS(1)==0` 导致的忙等/任务看门狗，改为 `vTaskDelay(1)`。
- 最终 BLE + mDNS + MIF 稳定运行 90 秒：BLE 广播启动成功；80/80 广告帧 `ESP_OK`；目标 iPhone 的 11 次 mDNS 查询被识别，产生 9 次应答（同 tick 到达的查询合并应答），每次应答在 0–20 ms 内、驱动 `ESP_OK`；57 个 Echo Reply；无复位、无栈溢出、无看门狗。可用堆最低 176,688 B、最大内部连续块 139,264 B（BLE 启用后内存明显降低）。
- **用户确认 iPhone 原生 AirDrop 面板始终未出现 `s3bridge`、AirDrop Code 或其他设备提示。M4 未通过。**

## 待定位方向

- 本机已证明：AirDrop mDNS 组播公告/查询应答在 AWDL 上双向收发（收查询、驱动的发送回调成功）、MIF 内嵌服务记录已发送、BLE AirDrop 型广播已启动、Echo Reply/Neighbor Advertisement 正常。但无法证明 iPhone 应用层接受了这些发现记录或把它加入 UI。
- 未解决：iOS 对第三方接收者的服务发现准入、TXT `flags`/身份字段、SRV 主机名/端口、是否要求在 BLE 中扮演接收者而非发送者角色、AWDL BLE 广播载荷与地址要求、MIF service-response TLV 的压缩指针/编码是否被当前 iOS 接受、是否缺少 TLS `/Discover` 响应或证书身份。下一步建议在同一块 S3 与同一 iPhone 上跑 espDrop 的 receiver-oracle 对照并抓取 iPhone 附近的 Wi-Fi/BLE 通告，逐字段比较；或先实现接收者侧的 mDNS 精确查询应答（记录并核对 iPhone 查询的 QNAME/QTYPE/希望的单播位）。
