# USB CDC-NCM 网卡实验

ESP32-S3 通过原生 USB 口为 Windows 11 提供网卡。S3 的地址为 `192.168.73.1`，通过 DHCP 给 Windows 分配地址，USB 接口不提供默认网关或 DNS。**当前该工程已扩展为产品双向固件入口**（USB CDC-NCM + 实时接收 + 网页发送），早期 64 KiB 测试附件与落盘下载仅保留为历史实验记录。默认单项构建关闭 Wi-Fi 与 BLE；可选组合构建在同一固件中启用 Wi-Fi station 和 AWDL IPv6 Echo 探测，用于 M3 并行验证。**2026-12-22 起**共享分区表追加了 `storage` 分区（到 `0x400000`），因此 `sdkconfig.defaults` 的镜像头从 2 MiB 调整为 4 MiB；新增的 USB NCM + AirDrop Receiver 组合固件已完成单文件首轮实机验证，见下文。

> **前序板卡（2026-12-25 双向固件：实时接收 + 网页发送到 iPhone，已被自动接收固件覆盖）**：已烧录 `idf-build-duplex/s3_bridge_usb_ncm.bin` **1,221,632 B / sha256 `3BDF2B5766A899F97E34E38749BDE983CFC6D220A4B94ACE08E98D5DF4BC6ACC`**（COM4 烧录日志 `logs/r7_duplex_final_flash.log` 哈希校验通过）。同一最终镜像已实机验证：①接收 `IMG_2604.JPG` → Chrome 保存 `IMG_2604 (6).JPG` 1,016,681 B、SHA-256 `49A1D3AD…829155`（`logs/r7_duplex_receive_round3.log`）；②状态页选择 3,000 B `r7_web_test.bin` 发送到 iPhone，`SENDER-RESULT ok=1 ask=200 upload=200`，页面显示“发送完成/100%”（`logs/r7_duplex_send_round5_final.log`）。网页发送/接口、BLE 唤醒与内存修复见下文“同固件双向 AirDrop 与网页发送”；以下更早的 UI/实时流式记录均为历史。

> **当前板卡（2026-12-28，64/32 双向固件）**：已烧录 `idf-build-duplex/s3_bridge_usb_ncm.bin` **1,249,424 B / sha256 `9B61F88CEA41C667CFE440035DB3253CD615E4EC7602E0CAD2C6CF5EA307677B`**（`logs/r11_revert_64_32_flash.log` 校验通过；备份 `logs/r11_wnd64_snd32_9B61.bin`）。配置为接收窗口 `LWIP_TCP_WND_DEFAULT=65535` / 发送缓冲 `LWIP_TCP_SND_BUF_DEFAULT=32768`（64/64 发送缓冲实验更慢已回退）。真实 iPhone 两次发送 `IMG_2604.JPG`（1,016,681 B）到 Edge：26.748 s / 37.1 KiB/s 与 27.121 s / 36.6 KiB/s，设备均 `complete`；ESP32 → iPhone 发送 164,684 B 约 65.4 s / 2.5 KiB/s。详见 [变更记录](../../CHANGELOG.md) 与仓库根 [README](../../README.md)。

> **前序板卡（2026-12-25 v2 确认接收 + 发送目标选择固件；已被 2026-12-28 固件覆盖）**：已烧录 `idf-build-duplex/s3_bridge_usb_ncm.bin` **1,237,888 B / sha256 `97F6D5D5917978B03791FE7D20F66A2C74F8ACCEEBDF2019297D0A99E54C2CBF`（修复 128 KiB dvzip 分块上传后构建）**（`logs/r9_confirm_target_flash.log` 校验通过）。页面删除自动接收开关，待机只轮询状态、不预挂下载；iPhone 上传时固件在首块元数据后门控等待确认，页面弹出确认框（文件名/大小/120s 倒计时/拒绝/确认接收），必须点击“确认接收”才开始流式下载，完成后回待机；拒绝或超时中止上传。发送到 iPhone 改为发现后列出目标，用户点选目标才连接发送。实机 `logs/r9_confirm_target_live.log`：待机 `consumer=false`；真实 `IMG_2604.JPG` 上传后 `awaiting:true, received:0, delivered:0, buffered:0, consumer:false`，页面弹窗且无新文件；点击确认后才 `FORWARD-CONFIRMED → HTTP-START streaming`，保存 `IMG_2604 (9).JPG` 1,016,681 B / SHA-256 `49A1D3AD…829155`；真实发送 3,000 B `r9_web_target_test.bin` 发现 1 个目标后等待约 5s，记录 `SENDER-TARGET selected id=0` 才连接并 `SENDER-RESULT ok=1 ask=200 upload=200`。边界：拒绝/超时与多目标选择仅模拟设备覆盖；目标名为 AirDrop 匿名实例 ID；通知仅页面内弹窗与标题。详见 [变更记录](../../CHANGELOG.md)。

> **前序板卡（2026-12-25 自动接收固件，已被 v2 确认接收固件覆盖）**：已烧录 `idf-build-duplex/s3_bridge_usb_ncm.bin` **1,236,256 B / sha256 `553C10300F45DC554B11B534790D8296BABB0D453368EF328834B51839ADA53B`**（`logs/r8_auto_receive_flash.log` 校验通过）。状态页打开即自动通过隐藏 iframe 挂起 `GET /airdrop-live`，无需点击“开始实时接收”；完成后自动重挂等待下一份，新增默认开启的“自动接收”开关。发送到 iPhone 前自动释放 consumer 并待 `/api/airdrop-live` 确认 `consumer=false` 后启动，发送结束自动恢复接收。固件新增 `recv(MSG_PEEK|MSG_DONTWAIT)` 对端关闭检测，约 200 ms 内解绑 consumer 并移除 120 s 武装超时。实机 `logs/r8_auto_receive_live.log`：真实 Chrome 打开页面即 `consumer=true`；关闭开关后记录 `OPEN-CANCELLED reason=peer_closed`、`DETACHED` 并释放；真实 iPhone 发送 `IMG_2604.JPG` 两次保存为 `IMG_2604 (7).JPG`、`IMG_2604 (8).JPG`（均 1,016,681 B、SHA-256 `49A1D3AD…829155`），第二次在自动接收开启时完成，完成后约 2 秒设备记录新的 `ATTACH`（自动重挂，`consumer=true`）。边界：iPhone→s3bridge 的 AWDL 握手仍偶发波动（自动挂起状态下两次只到 `/Discover 200` 后 iPhone 显示“已拒绝”、无 `/Ask`；无 consumer 时可到 `/Ask`、`/Upload` 但因无消费者按预期 STALL/中止），重新开启自动后发送成功；未取得新开页面后一次无人值守发送即成功的干净首轮记录，Chrome 真实“允许下载多个文件”提示交互未单独确认；发送到 iPhone 的自动让路/恢复仅由模拟 Chrome 验证，用户随后停止测试。详见 [变更记录](../../CHANGELOG.md)。

> **前序板卡（2026-12-25 状态页现代化固件，已被双向固件覆盖）**：`idf-build-stream/s3_bridge_usb_ncm.bin` **1,044,416 B / sha256 `A2C443BB2CBA5B889C27CDBB9DCB43D4B711A942C3DDC779D982A613DDADE89D`**（COM4 校验通过，构建日志 `idf-build-stream-build.log`，烧录日志 `logs/r6_stream_ui_final_flash.log`）。最终镜像上已验证页面加载、点击后立即进入等待态与复位后 idle；真实 iPhone 两轮传输在仅差窄屏步骤文案的验证版 `86D4C7CE…7B27DF` 上完成并保存哈希一致。状态页/异步 worker 细节见下文“状态页现代化与实时进度”；更早的实时流式转发里程碑见“不落盘实时流式候选”。

> **历史板卡（2026-12-23 深化诊断轮，已被后续不落盘流式/UI 固件覆盖）**：已烧录 `usb_ncm_r6_ui_deep_probe_candidate`（988,496 B，sha256 `cbc801fe3adb1adbfad55087cefc94353f81e06e4f51dc6de00ee3392f6f0aff`）。60 s采集 `logs/r6_ui_deep_probe_round1.log`：用户未看到`s3bridge`、提示没有可共享的人；HTTP200=0。mDNS探针显示6次查询RX→入队30–68ms（入队前同步UART日志阻塞）、回复提交相对Echo窗口起点+57–123ms，错过peer窗口；HTTPS探针显示conn1/2/7成功TLS后仅收到合法99 B `/Discover`头、无chunked body，服务端从未尝试响应（req_done/resp_attempt均0）；首查询→首accept→首header累计约5.28s。下一步先移出mDNS入队前日志并记录usable_end，详见 [设计文档§11.8](../../docs/r6-bounded-concurrency-design.md)。

> **上一阶段（2026-12-23 UI-latency 探针轮，已非当前）**：用户同意后已烧录 `usb_ncm_r6_dual_probe_candidate`（986,672 B，sha256 `b9f2a68084cdbb40baf996a7dc4cb2c2fe9c057e441e2e9ab461ec7cb3ad275f`，`DUAL_SLOT=y` + `UI_LATENCY_PROBE=y`）。60 s 冷启动采集 `logs/r6_dual_probe_ui_round1.log`：用户反馈未看到 `s3bridge`、提示没有可共享的人；串口8次TLS_UP但0个Discover200、Ask/Upload0。探针显示目标peer约7.97 s首现→首次accept14.34 s；成功握手各约1.63–3.25 s；conn5握手后5.65 s才收齐Discover请求、36 ms后被RST而未发200；conn2/7只收到99 B头后重置，conn3/4/6无HTTP请求字节；两槽出现约40 ms/547 ms重叠仍失败。全程无panic/ALLOC-FAIL，最低堆约99,284 B。下一步优先修mDNS应答窗口送达与首次Discover全链路延迟，详见 [设计文档§11.6](../../docs/r6-bounded-concurrency-design.md)。

> **上一阶段（2026-12-23 双槽候选首轮120 s单轮成功，已非当前）**：经用户明确授权，已烧录 R6 opt-in 双槽候选 `firmware/build/esp32s3/usb_ncm_r6_dual_candidate/s3_bridge_usb_ncm.bin`（984,800 B，sha256 `81b1fe0c3342690a31635bb139337e51566a077c4cec7d10b272f36dfba7f20f`，`DUAL_SLOT=y`、固定实例、失败摘要/逐帧静默/短轮询/存储流式开，FINAL_FLIGHT_IMMEDIATE/TLS_TRACE未设）。esptool 校验哈希后做8 s启动采集 `logs/r6_dual_candidate_boot8.log` 正常（`TLS-SHARED-CONFIG ready=1 session_slots=2`、`AIRDROP-TLS-LISTEN mode=dual-slot ready port=8771`、heap151,032/min146,904/largest106,496 B、无panic/复位/分配失败）。120 s冷启动第一轮 `logs/r6_dual_candidate_round1_cold.log` 用户未开始操作，仅作空闲烟测；第二轮 `logs/r6_dual_candidate_round2_cold.log`（609行）用户确认 **iPhone 看到 `s3bridge` 并显示发送成功**：前三次握手 `status=-80` 后，`slot0 conn4` `/Discover 200`、`slot1 conn5` `/Ask 200`、`slot1 conn6` `/Upload` 收齐 x-dvzip 65,536 B `s3-bridge-demo.bin` 并 `STORAGE-FILE readback=ok`/`STORAGE-META ok`/`AIRDROP-UPLOAD-STORAGE-OK`；采集后 `/api/airdrop` available=true、下载 65,536 B、SHA-256 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033`。上传期紧凑工作区 `body_limit=24576 dict=32768`，全程最低 `min_heap=62,428 B`（较旧固定实例成功轮66,244 B低约3,816 B），无 ALLOC-FAIL/panic。两槽均被实际调度（slot0 conn1/2/4、slot1 conn3/5/6），但低开销日志无法确认真实双槽并发重叠；初始3次握手仍失败，单轮成功，**无三次连续/取消重试/同条件统计对照，不等同于最终验收或可靠性修复**。静态回退镜像仍在 `firmware/build/esp32s3/usb_ncm_r6_quiet_restore/`。下文“当前板卡/当前已烧录”的历史描述均指本次烧录前状态。**用户随后明确：iPhone 从点选隔空投送起到目标出现/可选中约须≤5秒，否则提示没有可共享的人（Ask/Upload全程不计入该5秒门禁）。round2 目标 peer 0.85s出现、首次mDNS公告1.59s，但前三次握手失败，首次TLS成功15.31s、首个Discover200约16.34s，因此只证明协议最终跑通，不满足5秒UI门禁，不能称可用成功。** 下一步先做低开销latency诊断与首次握手/Discover优化，详见 [设计文档§11](../../docs/r6-bounded-concurrency-design.md)。

当前产品双向固件的构建、烧录与页面使用以仓库根 [README](../../README.md#构建与烧录) 为准：工程仍为 `experiments/usb_ncm`，但必须按完整 overlay 链构建到 `idf-build-duplex/`；直接执行 `idf.py -C experiments/usb_ncm build` 得到的是早期单项 USB NCM 配置，不包含 AirDrop 双向功能。

> 历史说明：本工程最早是 USB CDC-NCM + 64 KiB 测试附件实验，后期叠加 AirDrop Receiver、实时流式转发、网页发送与双向固件。旧状态页的“下载测试文件（64 KiB）”入口及其 demo 下载后端已于 2026-12-25 移除，旧的使用步骤和预期哈希仅适用于当时的旧构建，不再作为当前操作说明。下方各节保留当时的实验记录与实测结果。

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

## USB NCM + AirDrop Receiver 组合实机结果（2026-12-22，单文件首轮通过）

`CONFIG_USB_NCM_AIRDROP_RECEIVER` 让同一 ESP32-S3 同时运行 TinyUSB CDC-NCM/HTTP 与匿名实验 Receiver：AWDL netif、mDNS 广告、`/Discover`、`/Ask`、`/Upload`、增量 tinfl→ODC CPIO→raw `storage` 持久化。该配置沿用 E13–E15 的时序/传输选项和 16 MB Flash header；Receiver 相关 Kconfig 符号在 `experiments/usb_ncm/main/Kconfig.projbuild` 中有独立实验副本，避免与主固件 Kconfig 源路径耦合。共享分区表 4 MiB 下限同样适用于默认 USB NCM 构建。

构建（ESP-IDF v6.1.1；最近改动 `TinyUSB NTB` 等默认项后请使用新构建目录或先删除旧生成 `sdkconfig`，避免沿用旧值）：

```powershell
$build = "$PWD\firmware\build\esp32s3\usb_ncm_airdrop_storage"
idf.py -C experiments/usb_ncm -B $build -DSDKCONFIG="$build\sdkconfig" `
  "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.usb_airdrop_storage.defaults" build
```

**上线历史（截至 2026-12-22；已非当前板卡）**：R6首次端到端成功时使用内存优化组合固件 **984,864 B**；其后固定实例981,024 B、诊断982,592 B、逐帧静默981,600 B（实测三轮）与即时提交982,080 B（实测一轮阴性）先后对照。**最终flight即时空口提交无效后已回退**：当时COM4板卡为独立重建的静默基线 `firmware/build/esp32s3/usb_ncm_r6_quiet_restore/s3_bridge_usb_ncm.bin` **981,648 B**，sha256 `06bee675919a3ec303e8e2622f12eeafbd417b5404a3d00ebd122ef32b6381fd`，启动APP`36f8967-dirty`，固定实例`f85b1b920e78`，TLS_TRACE关闭、FAILURE_SUMMARY/QUIET_FRAME_LOGS开启、FINAL_FLIGHT_IMMEDIATE未设置。镜像均经CH343 UART **COM4** 烧录哈希校验；回退镜像另经8 s启动日志确认正常。TinyUSB接管原生USB后`COM5`消失；Windows 11枚举`Espressif Systems USB net`（以太网4，MAC `FA-5B-1B-92-0E-7B`）并取得`192.168.73.2/24`、网关`192.168.73.1`。普通USB NCM单项镜像仍以4 MiB Flash header构建（403,888 B），也注册下载provider但不含AirDrop Receiver。

### 文件从接收到下载的路径（已实机验证）

1. Receiver 用 `/Upload` 收齐 CPIO 数据流，先擦除 `storage` 分区最后 4 KiB 的旧目录记录，再把主文件分块写到相对偏移 0。该数据槽仍沿用 E15 的 65,536 B 证据；目录在数据槽之外。
2. `finish` 验证写入长度、回读主文件 SHA-256，全部一致后把 128 B 目录记录（magic `S3AIRDF1`、version 1、安全文件名、长度、SHA-256、CRC-32）写入最后一个 4 KiB 扇区并回读比较。任一环节失败或新上传中途中断，目录保持无效，不会暴露未完成文件。
3. `GET /api/airdrop` 读取并校验目录：无有效文件时返回 `{"available":false}`，有文件时返回安全文件名、字节数和 SHA-256。`GET /airdrop-download` 校验下载条件，设置 `Content-Type: application/octet-stream`、`Content-Disposition: attachment; filename="..."`、`X-Airdrop-SHA256`、`Cache-Control: no-store`，再用 HTTP chunked 每次约 1024 B 回读 Flash，读的同时重算 SHA-256；末尾不符或发送失败时不发终止零块，客户端应丢弃不完整文件。
4. 浏览器打开 `http://192.168.73.1/`：状态页在 `/api/airdrop` 报告可用时显示“最近接收的文件”和“保存到 Windows”链接；也可直接访问 `http://192.168.73.1/airdrop-download`。

### 内存实测与紧凑工作区

- 启动 `heap_init` 可用动态区域：230,368 + 22,308 + 32,768 + 8,168 = **293,612 B**（芯片内部 RAM；本构建未启用 PSRAM）。初始化 USB/Wi-Fi/AWDL/TLS 后空闲 heap=150,504 B、min_heap=148,808 B、largest=106,496 B；重启后一致。
- 首版组合镜像 995,792 B（sha256 `9eece70b…a98a9874`）使用 TinyUSB 默认每方向3×3,200 B NTB，初始化后 heap=139,480 B、largest=94,208 B，实际活跃连接期 heap 约115–129 KB、min_heap 低至99,444 B、largest 低至65,536–73,728 B，无法容纳原65,536+32,768=98,304 B 工作区。
- 内存优化：TinyUSB NCM NTB 设为每方向2个×2,048 B（允许范围，节省静态内部 DRAM约11,024 B）；`STREAM_STORAGE` 在 `heap_caps_get_largest_free_block(INTERNAL)` <98,304 B 时记录 `AIRDROP-UPLOAD-WORKSPACE mode=compact body_limit=24576 dict=32768` 并申请 **57,344 B**，字典环仍32 KiB对齐。main E15 配置在内存足够时仍申请完整98,304 B，保持64 KiB encoded body上限。
- 成功上传轮 run54：compact 时 free=131,636 B、largest=81,920 B；整轮运行期最低空闲堆 **59,220 B**，无 panic/看门狗/ALLOC-FAIL；上传完成后约148,980 B。紧凑模式 encoded body 上限24 KiB（非最终大文件方案）。

### 实机结果摘要（详见 [实验日志](../../docs/experiment-log.md) 与 [变更记录](../../CHANGELOG.md)）

- **启动/网络**：`logs/m4b_run51_r6_usb_airdrop_boot.log`（首版）、`m4b_run53_r6_memfix_boot.log`（优化版）；USB NCM、网页、`/api/airdrop`（初始 `available:false`）、`/airdrop-download` 404 与演示 65,536 B 下载哈希均正确。
- **iPhone 上传成功**：`m4b_run54_r6_memfix_upload.log`（240 s）。多次 mDNS/TLS 重试后，connection9 完成 `/Discover` 200；随后 `/Ask` 四级全部通过；新连接 connection=11 收 `/Upload` `wire=5906→body=5893`，日志依次 `STORAGE-META result=invalidated offset=0x1ff000`、`STORAGE-FILE result=ok name="s3-bridge-demo.bin" bytes=65536 sha256=f0a3…d7033 readback=ok`、`STORAGE-META result=ok ... offset=0x1ff000`、`AIRDROP-UPLOAD-STORAGE-OK files=2 bytes=65765`、`AIRDROP-TLS-RESULT connection=11 tls=1 status=0`。用户确认 `s3bridge` 出现且 iPhone 发送成功。
- **HTTP/设备日志**：run55 `STORAGE-DOWNLOAD result=ok ... bytes=65536`；`/api/airdrop` 返回 `{"available":true,"name":"s3-bridge-demo.bin","size":65536,"sha256":"f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033"}`。curl 下载65,536 B、约0.21 s、哈希一致。
- **重启持久性**：run56 RTS/POWERON 复位后未重新上传，API仍available，下载仍65,536 B且哈希一致（约0.209 s）。
- **真实 Chrome**：run57 Chrome 159.0.8154.113 无头引擎打开状态页，AirDrop文件面板可见、文件名/大小/摘要正确；实际点击下载链接保存 `s3-bridge-demo.bin` 65,536 B、SHA-256一致，设备端 `STORAGE-DOWNLOAD result=ok`。
- **取消/重试**：run58 curl限速后超时只收8,192 B，重试完整下载哈希一致；但设备端两次都记录下载ok（第一次已把完整64 KiB交给传输缓冲），因此不证明服务端能感知应用层取消。M6/M7仍需可靠取消/断线测试、三次连续端到端及最终验收。

**重要边界**：R6首次成功镜像与当前固定实例稳定性候选均为同一种USB NCM+AirDrop Receiver组合固件，原生USB枚举为USB NCM、调试/烧录UART为COM4；旧E15原始数据无目录记录，已被R6实机上传覆盖为合法数据+目录。该实验路径只暴露最近一次完整校验的单个主文件，无文件系统、多文件、列表、删除、Range续传或下载锁；下载与新上传并行时，新上传先使目录失效并可能让旧下载不完整结束。非ASCII文件名字节在HTTP附件名中会替换为`_`，内容不受影响。**2026-12-25 已确定产品主线不落盘**：E15/R6 raw storage/目录/回读下载仅保留为实验与诊断证据，不是产品交付路径，不再扩展多文件目录、列表、删除。

### 稳定性第一轮实机对照（2026-12-22）

针对 run54 的失败与长耗时，第一轮改动已完成并烧录做冷启动对照：

1. **纯 ACK 同窗快发修复**：旧 `parse_tls_frame_info()` 最小帧长80 B排除了74 B纯TCP ACK。现抽出纯 C `awdl_tcp_meta.c/.h`，最小帧长74 B，仅TCP payload≥6 B且以 `0x16 0x03` 开头时解析TLS handshake type；`fast_post_flight_transmit()` 与BATCH server-flight判断共用该实现。`tests/test_awdl_tcp_meta.c` 覆盖74 B ACK/SYN、TLS handshake、非TLS短payload、截断和畸形头。
2. **死连接快速回收**：`TLS_HANDSHAKE_TIMEOUT_MS` 45 s→8 s，`TLS_REQUEST_TIMEOUT_MS` 20 s→8 s；响应20 s与Upload body30 s不变。1000 Hz配置下握手 `WANT_READ/WANT_WRITE` 轮询由10 ms改为1 tick；100 Hz默认仍用10 ms tick。listener仍单连接顺序处理。
3. **默认关闭R6 TLS trace**：`sdkconfig.usb_airdrop_storage.defaults` 不再启用 `CONFIG_BRIDGE_AIRDROP_TLS_TRACE`，避免每连接关闭后最多160行UART输出阻塞约0.2–2.2 s；其他quiet/诊断选项保留，需要取证时单独开启。历史实验配置不改。

构建命令同上但使用独立干净目录（避免旧生成 `sdkconfig` 仍开启trace）：

```powershell
$build = "$PWD\firmware\build\esp32s3\usb_ncm_r6_round1_fixed"
idf.py -C experiments/usb_ncm -B $build -DSDKCONFIG="$build\sdkconfig" `
  "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.usb_airdrop_storage.defaults" build
```

**随机实例候选（`usb_ncm_r6_round1`，981,040 B，sha256 `1feb86c6…504c809e`）**：实机第1轮首mDNS应答16.82 s、于71.46 s完成一次Discover200但无Ask/Upload，用户120 s内未见UI；第2轮设备随机实例变为`12e0a7622c17`，iPhone全程10次查询上一轮旧实例`e74d6e68aca2`、从未查询新实例，20条TLS结果18失败、无Discover200。**确认随机实例轮换会与iPhone缓存冲突，不能用于连续冷启动对照。**

**固定实例候选（完成三轮对照的前一板卡镜像）**：经用户确认将`sdkconfig.usb_airdrop_storage.defaults`的`CONFIG_BRIDGE_AIRDROP_RANDOM_SERVICE_ID`关闭，固定实例`f85b1b920e78`；新构建`usb_ncm_r6_round1_fixed`为 **981,024 B**，sha256 `2eee96df751f6a2ba56efda4a4633a6fc00b8e5cea4c66efb3495fe62628ac96`，APP `7350110-dirty`，sdkconfig确认随机实例未设置、TLS_TRACE未设置、短轮询开启、FREERTOS_HZ=1000、TinyUSB NTB 2×2048 B。主机`ctest`18/18；主E15与独立USB NCM重建通过；其后已被诊断候选覆盖，见下节。

| 固定实例冷启动120 s | 首mDNS应答 | Discover 200 | TLS_UP/失败 | Ask / Upload | 用户界面 |
| --- | ---: | ---: | --- | --- | --- |
| round1 `r6_s1_fixed_round1.log` | 29.972 s | 无 | TLS_UP 2次，随后HTTP `-80 received=0`；全轮3条结果 | 无 | 120 s内未看到 |
| round2 `r6_s1_fixed_round2.log` | 12.769 s | 62.152 s、71.655 s | TLS_UP 5次；2次Discover成功、3次HTTP `-80`；另有`-80`×3、`-26624`×3 | 无Ask | 约60–120 s看到，尝试发送失败/等待 |
| round3 `r6_s1_fixed_round3.log` | 15.300 s | 30.073 s | TLS_UP 4次；Discover/Ask/Upload三连接均成功 | Ask四级48.913 s；Upload完成58.895 s | 约30–60 s看到，发送成功 |

**fixed-r3成功细节**：启动heap158,284/min156,344/largest114,688 B；connection3于30.0728 s Discover200；connection4于48.913 s `/Ask`四级（header99、wire4419→4406、plist valid=1、200 body111）；connection5于57.272 s `AIRDROP-UPLOAD-WORKSPACE mode=compact body_limit=24576 dict=32768 free=132576 largest=77824`，58.338 s Upload `wire=5880→body5867`，58.895 s `STORAGE-FILE result=ok ... bytes=65536 sha256=f0a3…d7033 readback=ok`、`STORAGE-META result=ok offset=0x1ff000`、`AIRDROP-UPLOAD-STORAGE-OK files=2 bytes=65765`、`tls=1 status=0`。运行期最低heap66,244 B、最小largest81,920 B，无panic/看门狗/ALLOC-FAIL，日志中无TLS-TRACE输出。随后`/api/airdrop` available同摘要，curl下载65,536 B约0.209 s、哈希一致，`r6_s1_fixed_round3_download.log`记录`STORAGE-DOWNLOAD result=ok`。**固定实例三轮：UI可见2/3、Discover2002/3、完整发送1/3；可靠性未解决。** 成功轮比旧run54更快且运行期最低heap提高，但样本、缓存与重试历史不同，不能严格因果归因；失败轮仍有TLS建立后不发HTTP/握手失败。证书仍RSA-2048，端口隔离/ECDSA/BLE后续再做，M6/M7未通过。

### 握手失败摘要诊断实机首轮（2026-12-22，已烧录）

逐连接复核显示：r1有服务器最后80/119 B出帧直到下一窗口才发送、同刻HTTP `-80 received=0`；r2旧连接无ClientHello占用到超时，新port53099的ClientHello已在43.194 s到达却到47.415 s旧连接释放后才获服务器响应（延迟约4.22 s）；r3成功轮同样有重传/跨窗。为不重开会阻塞UART的全量trace，新增默认关闭的 `CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY`，本组合defaults启用它：静态 `tls_failure_diag` 88 B `.bss`，只记阶段、耗时、收发调用/字节数、最近收发时刻、最近4个BIO记录类型和长度；仅在失败时输出一行 `AIRDROP-TLS-FAIL-SUMMARY ... stage=... last_tx=... last_rx=...`。`last_tx`可区分底层记录类型（例如handshake/CCS/alert），但一次调用不保证等于一条完整记录。

诊断候选 `firmware/build/esp32s3/usb_ncm_r6_diag/s3_bridge_usb_ncm.bin` **982,592 B**，sha256 `3b320bed7cd93676b8763e2636a4a035ece95f3f79dc72ec6e3007c5e1dc03e6`，固定实例`f85b1b920e78`、随机实例关闭、TLS_TRACE关闭、FAILURE_SUMMARY开启；主机`ctest`18/18、主E15/独立USB NCM重建通过。**已经用户确认烧录COM4，完成诊断首轮后已被逐帧静默候选覆盖。** 首轮120 s冷启动 `r6_diag_round1_cold.log` 无panic/分配失败，用户未看到UI；18次TLS结果全失败，无Discover200：
  - **7条TLS_UP后HTTP等待失败**：全部`tx=6/1433 rx=9/1622`，`last_tx=16:338,16:9,14:6,16:45`，服务器已生成ServerHello96+Certificate939+SKE338+SHD9+CCS6+Finished45；`http_ms`843/924/4095/926/846/1961/2012，`rx_age≈http_ms`显示握手后无HTTP数据。实际AWDL eth80/119 B最终flight在`TLS_UP`后约 **911–1008 ms** 才发出（下一周期），多个连接与客户端RST同轮。port51401：mbedTLS最后BIO提交后eth80/119 B直到17491.6 s才发出，同刻RST/HTTP -80。
  - **握手阶段11条失败**：7条`tx=4/1382`（96+939+338+9）后无客户端有效CKE/Finished，2条`tx=2/1035`（96+939），2条`tx=rx=0`（其中一条满8.025 s后`-26624`，另一条约3.1 s -80）。
  - 接收侧BIO记录按TCP/分片边界记录，`last_rx`内`01/06/44`等不是TLS类型；发送侧六次调用与完整flight对应清晰。**证据把首要瓶颈指向最终服务器flight跨下一AWDL周期与iPhone约1 s超时竞争；早期首flight失败与单会话无数据占位仍并存。** 下一轮优先单变量减少关键路径同步逐帧UART日志，保留失败摘要；并发/ECDSA/端口隔离分开验证。评估更新见 [R6握手失败诊断与并发评估](../../docs/r6-handshake-concurrency-evaluation.md)，M6/M7未通过。

### 逐帧日志静默候选三轮实机（2026-12-22，历史）

新增默认关闭的 `CONFIG_BRIDGE_AIRDROP_QUIET_FRAME_LOGS`，本组合defaults启用：只条件编译掉逐帧 `AWDL-NETIF-TX`、`AWDL-NETIF-TX-FAST`、`AWDL-TCP-RX` 同步115200 baud日志；保留 `AIRDROP-TLS-FAIL-SUMMARY`、TLS/HTTP结果与里程碑、Echo/Advertisement、mDNS、错误输出。帧、序号、窗口、超时、证书、队列、存储均不改。候选 `firmware/build/esp32s3/usb_ncm_r6_quiet/s3_bridge_usb_ncm.bin` **981,600 B**，sha256 `59d5285f8fd75a354953547d4318a7697e5001a61453dfaabd35340061f24cf2`，APP`5fbf1e7`；sdkconfig确认`QUIET_FRAME_LOGS=y`、`FAILURE_SUMMARY=y`、随机实例关闭、TLS_TRACE关闭；静态诊断仍88 B、session1916 B。主机`ctest`18/18、主E15与独立USB重建通过。**经用户确认烧录COM4，为当时板卡镜像（现已换烧双槽 opt-in 候选，见文首）。** 三轮RTS冷启动各120 s（`r6_quiet_round1/2/3_cold.log`）：用户均未看到UI、Ask/Upload0、无异常；逐帧TX/TX-FAST/TCP-RX均0条。r1 16条TLS结果（tls1 status0×3，tls1失败5，tls0失败8）→3次Discover200（86.820/101.510/111.990 s），13条摘要；r2 19条结果（status0×4，tls1失败6，tls0失败9）→4次Discover200（77.385/103.608/114.105/119.322 s），15条摘要；r3 24条结果全失败→0次Discover200、24条摘要。失败仍以`tx=4/1382`无CKE、`tx=2/1035`、`tx=0/0`及`TLS_UP`后`tx=6/1433`含`14:6,16:45`为主；新增收到99 B `POST /Discover`头后`-80`或部分`17` application_data后`-26624`/`-80`。**结论：前两轮共7次Discover200但第3轮全失败、三轮UI/Ask/Upload均0，静默不是稳定修复或因果已证；下一步在统一TX序号下限定验证最终服务器CCS/Finished即时空口提交，并发/ECDSA分开。**

### 最终服务器 CCS/Finished 即时空口提交实机阴性（2026-12-22，已回退）

新增默认关闭 `CONFIG_BRIDGE_AIRDROP_NETIF_TX_FINAL_FLIGHT_IMMEDIATE`，通过显式`experiments/usb_ncm/sdkconfig.usb_r6_finalimm.defaults` opt-in（叠加静默基线，不撤静默；阴性结果后已从基础defaults移出）。仅服务器SKE/SHD已发后的 **六字节CCS（outer type0x14）** 与紧随的 **加密Finished（outer type0x16、TLS1.2 AES-GCM、TCP payload 40..64 B，本轮实测45 B）** 允许越过`same_window_until_us`，仍使用现有统一TX序号锁立即调用`esp_wifi_80211_tx`；普通ACK/HTTP响应/明文握手/application_data保持同步窗口规则。`awdl_tcp_meta_t`新增record type/version/payload length，纯C `awdl_tcp_classify_post_flight()`与单测覆盖CCS、密文首字节伪装成0x0c的Finished、96 B明文ServerHello、app data和状态清除；避免把加密Finished误判为未加密ServerKeyExchange。Finished成功后输出一行`AWDL-NETIF-FINAL-TX eth=.. raw=.. tcp_dst=.. outside_window=0|1 seq=..`（只在Finished后，不插在CCS与Finished之间）。候选 `firmware/build/esp32s3/usb_ncm_r6_finalimm/s3_bridge_usb_ncm.bin` **982,080 B**，sha256 `abcdd47f7ff1b86ca66be56259709efb8f96d05fa905d7d1c28d6a1b4ea3baa3`；sdkconfig确认FINAL_FLIGHT_IMMEDIATE/QUIET_FRAME_LOGS/FAILURE_SUMMARY/UNIFIED_SEQUENCE/SAME_WINDOW均开、随机实例与TLS_TRACE关；新增2个1 B状态标志，诊断88 B/session1916 B。主机`ctest`18/18、主E15/独立USB重建通过。**实机结果（已烧录并回退）**：用户确认后烧录`usb_ncm_r6_finalimm`（烧录时重编译APP36f8967，982,080 B，实际产物sha256 `5907da7f74fb2c34167f9e5300c3a1131b5e1249a485b6edb16f8372658fe829`；提交前编译hash`abcdd47f…a3baa3`）。首轮120 s `r6_finalimm_round1_cold.log`625行，逐帧TX/RX仍静默0条；`AWDL-NETIF-FINAL-TX` **13条全部`eth=119 raw=145 outside_window=1`**（驱动返回OK才打印）。TLS结果16条=tls1 -80×12、tls0 -80×3、tls0 -26624×1；13次TLS_UP后HTTP等待约905–3053 ms仍`-80 received=0`，握手后无HTTP字节；0 Discover200/Ask/Upload，用户未见UI。另conn4/5/6仅4帧1382 B后-80，conn7零收发8 s超时。**结论：窗口外即时提交确实到达驱动，但iPhone不接受/ACK，统一序号下仍复现历史E6阴性；该方案无效，不再尝试。** 已移出基础defaults；回退镜像`usb_ncm_r6_quiet_restore`981,648 B/06bee675…b6381fd/APP36f8967-dirty（FINAL_FLIGHT_IMMEDIATE未设）经COM4烧录，8 s启动日志正常，为当时回退镜像（2026-12-23 已换烧双槽 opt-in 候选，见文首）。

### 不落盘实时流式候选（2026-12-25 最终候选已烧录，实机连续两轮闭环成功）

产品方向已确定为不落盘端到端流式转发。新增 overlay `sdkconfig.usb_r6_stream.defaults`（叠在 preempt3s/PSRAM 链最后）：`CONFIG_BRIDGE_AIRDROP_UPLOAD_STREAM_FORWARD=y`、`STORAGE=n`、`VERIFY=n`。`/Upload` 走 `serve_upload_forward`：TLS 明文分片直接进入 `airdrop_chunk_stream`→`airdrop_dvzip_stream`（目标 zlib 块用 ROM tinfl 增量，stored 块直接透传）→增量 CPIO→`airdrop_forward` 固定 32 KiB RAM relay（另有 32 KiB tinfl 字典，可用时在 PSRAM）；环满时 TLS 上传任务通过 FreeRTOS 通知等待消费者释放空间，不再分配最大 4 MiB 的 encoded body 工作区。`GET /airdrop-live` 是实时 chunked 附件，`GET /api/airdrop-live` 返回状态，状态页有“实时接收（不落盘）”按钮。旧 `/airdrop-download` 落盘 provider 在该配置下不注册。

- 构建命令（已在 ESP-IDF v6.1.1 成功）：`idf.py -C experiments/usb_ncm -B idf-build-stream -DSDKCONFIG=...\sdkconfig "-DSDKCONFIG_DEFAULTS=...sdkconfig.defaults;...usb_airdrop_storage.defaults;...usb_r6_esp32drop.defaults;...usb_r6_psram.defaults;...usb_r6_psram_large.defaults;...usb_r6_psram_opt_preempt3s.defaults;...usb_r6_stream.defaults" build`。
- **最终产物** `idf-build-stream/s3_bridge_usb_ncm.bin` **1,003,360 B / sha256 `EC33B6A269C76CD5F51594CFB110E33847D1F3B0B8E4732BB25EB42FEBFED8BE`**，已烧录 COM4 并哈希校验。生成 sdkconfig 为 FORWARD=y、STORAGE/VERIFY 未启用；ELF 包含 forward/relay/chunk/dvzip 符号，`airdrop_storage_sink_write`/`airdrop_storage_stream_file` 符号数为 0（链接剔除落盘路径）。最终干净的启动/运行日志 `logs/r6_stream_live_round6_final.log`：`AIRDROP-FORWARD-INIT ready=1 ring=32768 dict=32768 mode=bounded-ram no-storage`、`USB path=/airdrop-live`。
- **真实 iPhone/Chrome 闭环**：用户用 iPhone 原生隔空投送向 `s3bridge` 发送 `IMG_2604.JPG`（1,016,681 B），Chrome 从状态页点击“开始接收并保存到 Windows”。最终轮日志记录 `AIRDROP-FORWARD-FILE-START name="IMG_2604.JPG" declared=1016681 ring=32768`、`AIRDROP-UPLOAD-ARCHIVE-COMPLETE wire=853738 decoded=853615 missing_chunk_terminator=1`、`AIRDROP-FORWARD-UPLOAD-COMPLETE result=ok`、`AIRDROP-UPLOAD-FORWARD-OK mode=forward decoded_bytes=853615`、`AIRDROP-LIVE-SEND-END bytes=1016681 chunks=1012`；iPhone 显示发送成功。Chrome 保存 `C:\Users\Lenovo\Downloads\IMG_2604 (1).JPG`，**1,016,681 B / SHA-256 `49A1D3AD3B326F1C9F1854D8DA3EB28F7ACE45AC38A18EDD9CCA38C548829155`**，与源已知哈希一致。修复前一轮 `logs/r6_stream_live_round5.log` 保存 `C:\Users\Lenovo\Downloads\IMG_2604.JPG` 同大小同哈希，两轮连续成功。
- **内存/不落盘**：最终轮无 `STORAGE-`、panic、Guru、WDT、ALLOC-FAIL、overflow、STALL 或 LIVE-SEND 错误；传输期最低含 PSRAM 堆 8,360,548 B（启动约8.39 MB），内部最大连续块 34,816–53,248 B（结束回49,152 B），不随 1 MB 文件增长。`GET /airdrop-download` 返回404，`GET /api/airdrop-live` 返回 `state:"complete",received=delivered:1016681,buffered:0`。
- **实机修复**：①首轮出现 `A stack overflow in task httpd`，将 1 KiB 接收缓冲移为静态 BSS并把 httpd 栈设为8 KiB；②后续轮发现完整 dvzip/CPIO 已结束但 iPhone 未送 HTTP 末尾零块导致双方等待，新增 `airdrop_dvzip_stream_complete()` + `airdrop_forward_upload_semantic_complete()`，在归档语义完成且声明长度全部交付后立即封存、让浏览器收到终结块并回 iPhone 200；③消费者断开在TLS空等循环及时取消回410；④tinfl末输入耗尽后零输入排空与极短切片零进度等待。临时高频状态诊断已从最终候选移除，保留里程碑日志。
- 主机 CTest **23/23**：relay 单测 + 180,000 B 主文件/AppleDouble sidecar 经 HTTP chunked→stored dvzip→CPIO→64 B relay 强制背压逐字节一致测试 + 假 tinfl 的 `ESP_PLATFORM` 状态机测试（多块/任意短分片/末输入耗尽零输入排空/语义完成断言）。真实 zlib/tinfl 已由上述两次实机验证；假 tinfl 不验证真实 DEFLATE/Adler-32。
- **取消/断线专项实机通过（2026-12-25，同一最终固件不再改动）**：①iPhone 侧手动取消 `logs/r6_stream_cancel1.log`：`AIRDROP-UPLOAD-READ-ERR -80` → `AIRDROP-FORWARD-UPLOAD-ABORTED` → `AIRDROP-LIVE-SEND-ERROR bytes=419524 chunks=416`，状态 `aborted,received:435794,delivered:419524,buffered:0,consumer:false`，Chrome 未留下成功文件或 `.crdownload`；不重启板卡重新发送成功，保存 `IMG_2604 (2).JPG` 1,016,681 B / 同源哈希。②Chrome 中途退出 `logs/r6_stream_browser_cancel.log`：已交付474,633 B时断开，`httpd_sock_err error in send:104` → `AIRDROP-LIVE-SEND-ERROR bytes=474633 chunks=471 got=1024` → `AIRDROP-FORWARD-HTTP-CLOSED reason=consumer_abort` → `AIRDROP-UPLOAD-CANCELLED reason=consumer_disconnect wire=376870 body=376825` → `AIRDROP-UPLOAD-FORWARD-FAIL reason=consumer_cancelled`，状态 `aborted,received:491156,delivered:474633,buffered:0`，无成功残片；重新打开 Chrome 点击接收并重发成功，保存 `IMG_2604 (3).JPG` 1,016,681 B / 同源哈希。两次取消均在同一次上电内恢复，未做更大文件/更多轮 soak。
- **该里程碑状态（已被最终 UI 固件覆盖）**：候选 `EC33B6A2…FED8BE` 当时在 COM4；四份正常/重试保存的照片 `IMG_2604.JPG`、`IMG_2604 (1).JPG`、`IMG_2604 (2).JPG`、`IMG_2604 (3).JPG` 全部 1,016,681 B、SHA-256 `49A1D3AD…829155`。旧 `/airdrop-download` 404，无 storage/panic/WDT/ALLOC/overflow。

### 状态页现代化与实时进度（2026-12-25 最终 UI 固件已烧录）

针对“点击实时接收后没有即时反馈、界面粗糙”的问题，本轮重做状态页并把实时下载从主 httpd 任务移出：

- **前端 `firmware/components/http_server/status.html`**：离线自包含、无外部 CDN/字体，现代浅色渐变卡片；桌面（实测 1920×1032）双栏、窄窗口（约 502×813）单栏，主按钮全宽。点击主按钮的同步事件立即切到“等待 iPhone 发送…”：按钮禁用并显示 spinner、步骤1完成/步骤2高亮、雷达动画和“已等待”计时器，不再等后端状态回来才有变化。轮询 `/api/airdrop-live` 显示真实文件名、百分比、进度条、已送达字节、文件大小、实时速率和步骤状态；完成态显示绿色勾、“接收完成/已完成/100%”、大小与“再次接收”，中断态显示“传输已中断”、已送达/总量与“重新接收”，另有错误提示。页面保留设备概览（USB 网卡、可用/最低堆、刷新）、使用提示，以及仅用于旧落盘模式的 `/api/airdrop` 面板。
- **状态代际 `generation`**：`airdrop_forward.c` 的 `airdrop_forward_status_json()` 新增 `"generation":%u`（来自 snapshot.generation）。前端点击时记住旧代际，只有代际变化后看到 `streaming/draining/complete/aborted` 才视为本轮新传输，避免上一轮 `complete` 被误当作本次点击立即成功；也支持刷新后观察已在进行的上传。
- **异步下载 worker `http_server.c`**：`GET /airdrop-live` 用 `httpd_req_async_handler_begin()` 保存异步请求，创建专用 8 KiB `airdrop_live` worker（priority 5）持有请求与 provider 值拷贝，执行 open/响应头/chunked send/close、终结块和 `httpd_req_async_handler_complete()` 后自删；创建任务失败则释放 job 并完成异步请求。主 httpd 配置栈 8 KiB、`max_open_sockets=10`、`lru_purge_enable=true`，不再被长下载占住，因此可并发服务进度轮询。转发/背压/取消/归档语义逻辑未改。
- **构建与实机**：首次新 UI 固件 `firmware/build` 流式构建目录 `idf-build-stream/s3_bridge_usb_ncm.bin` 为 **1,044,416 B / sha256 `86D4C7CE8B4DEFFCB3D87592D8940A272DE7EF13FE80BD4CD8DBF95ABF7B27DF`**。真实 iPhone 在 Chrome 页面点击“开始接收并保存到 Windows”后，日志 `logs/r6_stream_ui_round1.log` 记录 generation1：`AIRDROP-LIVE-SEND-END bytes=1016681 chunks=1012`；随后再次发送 generation2：`bytes=1016681 chunks=1011`。后台轮询在传输活跃期实际读到 `state:"streaming"`，完成读到 `complete/generation:2`；Chrome 页面目视确认点击后立即等待、传输后自动更新为“接收完成/100%/三个步骤全绿/再次接收”。保存的 `IMG_2604 (4).JPG`、`IMG_2604 (5).JPG` 均 **1,016,681 B / SHA-256 `49A1D3AD3B326F1C9F1854D8DA3EB28F7ACE45AC38A18EDD9CCA38C548829155`**，与源一致；日志无 `STORAGE-`、panic、WDT、ALLOC-FAIL 或 overflow。测试期间的后台采样文件因 `logs` ACL 未落盘，但工具结果记录了 `SAMPLER_DONE lines=0 streaming=True`，不作为持久证据文件引用。
- **最终镜像**：只在验证版基础上把窄屏步骤2文案从“iPhone 隔空投送”缩短为“从 iPhone 发送”以避免单字换行，重建为 **1,044,416 B / sha256 `A2C443BB2CBA5B889C27CDBB9DCB43D4B711A942C3DDC779D982A613DDADE89D`**（`logs/r6_stream_ui_final_flash.log` 哈希校验通过）。最终镜像重新加载页面并确认点击后立即进入等待反馈；窄屏单栏/全宽按钮与窄屏等待反馈在验证版上实测。随后用 `tools/capture_m4b.py --duration 6` 复位板卡，`logs/r6_stream_ui_final_boot.log` 启动正常，`/api/airdrop-live` 为 `idle/generation:0/consumer:false`。最终镜像与验证版后端/交互相同、仅该文案不同，未在最终镜像上重做真实 iPhone 两轮传输。

### 同固件双向 AirDrop 与网页发送（2026-12-25 最终双向固件已烧录并实机通过）

同一 USB CDC-NCM 镜像现在同时具备实时接收和网页发送到 iPhone 的能力。构建在 `sdkconfig.usb_r6_stream.defaults` 之后再叠加新增的 `experiments/usb_ncm/sdkconfig.usb_r6_duplex.defaults`，输出目录 `idf-build-duplex`。旧的独立自动发送实验任务在 USB 双向构建中不再编译；发送由网页选择文件后触发，不再自动发送内置 `hello.png`。

- **使用方式**：浏览器打开 `http://192.168.73.1/`，页面接收卡片下方新增“发送到 iPhone”。选择或拖入本地文件（最大 4 MiB）→ 点击“发送到 iPhone”→ iPhone 解锁亮屏、隔空投送设为“所有人（10 分钟）”并停留在接收面板 → 在 iPhone 弹出的 `s3bridge` 提示中点击“接受”。网页依次显示准备文件、正在寻找 iPhone、已发现/连接中/建立安全会话、等待 iPhone 接受、发送中（已送达字节/百分比/进度条/实时速率）、发送完成或失败原因（未发现 iPhone、连接失败、安全握手失败、等待接受超时、iPhone 拒绝、上传失败等）并可重试。接收与发送同一时刻只能进行一个；接收页面等待时发送按钮禁用，发送进行中点击接收会被阻止。接收按钮加 `download` 属性，等待超时后不会把页面导航到原始错误页。
- **接口**：`POST /api/airdrop-send/file`（请求体为原始文件字节，`Content-Length` 必填，`X-File-Name` 为 URL 编码文件名）把文件分块写入 PSRAM 暂存区；`POST /api/airdrop-send/start` 启动；`GET /api/airdrop-send/status` 返回 `enabled/state/generation/name/size/sent/total/max_bytes/error`。状态包括 `idle/staging/staged/discovering/peer_found/connecting/tls_handshake/waiting_accept/uploading/complete/failed`。上传在独立 8 KiB 异步 worker 中执行，httpd 可继续轮询进度。
- **实现**：`airdrop_sender_service.c` 管理 PSRAM 暂存与发送任务；`airdrop_sender_session_ask_upload_file()` 在既有 `/Ask → /Upload` 流程中直接从暂存区以 4 KiB 分片发送 CPIO 文件内容，前面写目录/文件头、后面写 TRAILER 和 stored dvzip 包装，不构造整包 CPIO 副本。发送文件只暂存在 PSRAM，不写 Flash；接收仍走既有不落盘 32 KiB 环形中继。
- **BLE 唤醒与内存修复**：发送启动时触发 Apple Continuity BLE 广播（20 s）唤醒 iPhone 接收端。首次集成时蓝牙初始化后内部 RAM 仅约 12 KiB、最大连续块 7.5 KiB，AWDL 原始发送大量 `ESP_ERR_NO_MEM`，现象为 TCP/TLS 后请求发不出去、iPhone 无弹窗。最终 `sdkconfig.usb_r6_duplex.defaults` 将 NimBLE 限制为 Broadcaster-only（关闭 GATT/SMP/central/peripheral/observer），主机对象分配在 PSRAM，关闭 controller 的 scan/master/security/DTM/扫描重复过滤/LE ping 等未用功能并缩小事件池；`ble_airdrop.c` 在 20 s 窗口到期后显式停止 NimBLE 并 `nimble_port_deinit()` 释放控制器，下一次发送按需重新初始化。实测发送期间内部 RAM 约 55 KiB、最大连续块 31 KiB；窗口结束日志 `AirDrop BLE cleanup stop=0 deinit=ESP_OK`，清理后内部 RAM 回到约 86 KiB。BLE 清理后接收回归在真实 iPhone 上成功，未再出现 `NO_MEM`。
- **主机测试**：新增 `tests/test_airdrop_sender_stream.c`，验证 10,000 B 文件经 `/Ask → /Upload` 分片发送的 HTTP 头、TransferID、chunked 编码、stored dvzip 头、CPIO 字节与原单文件构造一致，以及进度回调和总字节；CTest **24/24** 通过。
- **最终镜像**：`idf-build-duplex/s3_bridge_usb_ncm.bin` **1,221,632 B / sha256 `3BDF2B5766A899F97E34E38749BDE983CFC6D220A4B94ACE08E98D5DF4BC6ACC`**，COM4 烧录哈希校验通过（`logs/r7_duplex_final_flash.log`）。
- **最终镜像实机接收回归**：Chrome 以真实鼠标点击“开始实时接收”，iPhone 从照片 App 发送 `IMG_2604.JPG`。`logs/r7_duplex_receive_round3.log`：`AIRDROP-FORWARD-FILE-START name="IMG_2604.JPG" declared=1016681 ring=32768`、`AIRDROP-UPLOAD-ARCHIVE-COMPLETE wire=853739 decoded=853616 missing_chunk_terminator=1`、`AIRDROP-FORWARD-UPLOAD-COMPLETE result=ok`、`AIRDROP-LIVE-SEND-END bytes=1016681 chunks=1011`、`AIRDROP-UPLOAD-FORWARD-OK mode=forward decoded_bytes=853616`。Chrome 保存 `IMG_2604 (6).JPG` **1,016,681 B / SHA-256 `49A1D3AD3B326F1C9F1854D8DA3EB28F7ACE45AC38A18EDD9CCA38C548829155`**，与源一致；页面显示“接收完成/已完成/100%”。日志无 `STORAGE-`、`NO_MEM`、panic、Guru、WDT、ALLOC-FAIL、overflow 或 STALL。
- **最终镜像实机发送**：网页选择 3,000 B `r7_web_test.bin` 并点击发送；`logs/r7_duplex_send_round5_final.log` 记录 `SENDER-PEER`、`SENDER-TCP connected`、`SENDER-TLS connected`、`ble_airdrop: AirDrop BLE cleanup stop=0 deinit=ESP_OK generation=1`、`SENDER-RESULT ok=1 ask=200 upload=200 transfer=0CA50E46-7CE8-4116-9A9D-A16280AE5AAF sender=656c15d03c29`；页面显示“发送完成/100%/iPhone 已确认接收”。清理后内部 RAM 约 85.8 KiB。此前一轮精简 BLE 但尚未加入清理的候选上，用户也已确认 iPhone 实际收到网页发送的 `r7_trim.bin`（3,000 B，设备状态 `complete/sent=3000`）。两份最终日志均无 `NO_MEM`/panic/WDT/ALLOC-FAIL/overflow/STALL。
- **边界与已知波动**：发送需要人工在 iPhone 上接受；调试中出现过两次 `SENDER-RESULT ok=0 error=tls_failed`，重新打开 iPhone 接收面板并重试后成功；接收发现也仍有 AWDL 重试波动（设备持续收到查询并回复，但 iPhone 需多次重试才连接）。双向当前仅单文件、单任务、无发送中取消/断点续传/多接收端选择；仅验证 3,000 B 网页文件发送和 1,016,681 B 照片接收，尚未做更大文件、连续多轮和长时压力测试；Apple 身份/Contacts Only 未实现。

### 后续硬件验证重点（早期记录）

1. 在同一镜像上完成至少三次连续 iPhone 上传→Chrome下载→哈希一致，记录每次发现/TLS/Ask/Upload 时延；本轮多次 `-80/-26624` 重试后才成功、UI出现时间不稳定。
2. **不落盘流式候选实机验证完成（2026-12-25）**：连续两轮正常闭环 + iPhone 手动取消后的同周期重试 + Chrome 中途退出后的同周期重试，共四份保存文件哈希全部与源一致；取消路径均 `aborted/buffered=0`、无成功残片，无 storage 写入/panic/alloc/overflow/stall。后续可选专项：更大文件/更多轮 soak、时延统计与资源峰值。Apple 身份、Contacts Only 仍明确非目标。
3. 应用层取消/断线测试已由上面两条日志覆盖；旧 64 KiB 落盘实验的浏览器取消仅保留为历史边界，不再外推到当前流式路径。
4. 设计并验证上传/下载任一端断开或取消时的流式清理、背压恢复和重试；Apple 身份、Contacts Only 明确不属于本项目目标。E15/R6 的持久目录/重启相关测试仅作为实验记录保留。
