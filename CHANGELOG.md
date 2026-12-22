# 变更记录

## 2026-12-22 · 最终flight即时空口提交实机阴性；回退静默基线并改为显式opt-in

- **烧录/实测**：用户回复继续确认后，经COM4烧录即时提交候选（构建目录`usb_ncm_r6_finalimm`；烧录时重编译的APP `36f8967`，镜像982,080 B，实际文件sha256 `5907da7f74fb2c34167f9e5300c3a1131b5e1249a485b6edb16f8372658fe829`；提交前编译记录hash `abcdd47f…a3baa3`）。固定实例`f85b1b920e78`、静默/失败摘要/统一序号均保留。首轮120 s冷启动 `logs/r6_finalimm_round1_cold.log`：用户未看到`s3bridge`、未发送；无panic/看门狗/分配失败。
- **关键结果**：日志625行；`AWDL-NETIF-FINAL-TX` **13条全部 `eth=119 raw=145 outside_window=1`**（ports52527/52528/52529/52535..52544），驱动`esp_wifi_80211_tx`均返回成功才打印该行。TLS结果16条：tls1 -80×12、tls0 -80×3、tls0 -26624×1；13次TLS_UP均进入http_wait，随后约0.9–3.05 s以`-80 received=0`结束，**0次Discover200/Ask/Upload**。例conn1：25378.5 s FINAL-TX outside_window=1，27410.4 s才-80；`rx_age≈http_ms`、握手后无HTTP字节。另conn4/5/6仅发4帧1382 B后失败，conn7零收发8 s超时。**结论：最终CCS/Finished立即提交到空口确已发生，但iPhone不接收/不ACK窗口外服务器flight，随后仍RST；窗口外即时发送不是修复。** 历史E6（非统一序号）阴性结论在本轮统一序号+严格post-flight限定下仍成立，排除“仅序号问题”解释；不宣称具体是接收窗口/定时还是其他原因，但该方案无效并回退。
- **配置整理/回退**：`FINAL_FLIGHT_IMMEDIATE`已从基础`sdkconfig.usb_airdrop_storage.defaults`移出，放入显式opt-in `experiments/usb_ncm/sdkconfig.usb_r6_finalimm.defaults`，避免普通R6构建自动启用已否定方案。重新以基础defaults构建真正静默基线 `firmware/build/esp32s3/usb_ncm_r6_quiet_restore/s3_bridge_usb_ncm.bin` **981,648 B**，sha256 `06bee675919a3ec303e8e2622f12eeafbd417b5404a3d00ebd122ef32b6381fd`，APP `36f8967-dirty`，sdkconfig确认`FINAL_FLIGHT_IMMEDIATE`未设置、QUIET_FRAME_LOGS/FAILURE_SUMMARY开启、固定实例。经COM4烧录校验，8 s启动采集`logs/r6_quiet_restore_boot.log`确认POWERON正常、实例`f85b1b920e78`、TLS_CONFIG正常、heap158,216/min156,520/largest114,688 B、无异常。**当前板卡为该回退静默镜像；原981,600 B/59d5…测试产物被旧构建目录自动重编译覆盖，其历史实测记录保留，新回退镜像行为基线相同但体积+48 B、hash不同。**
- **下一步**：不再尝试窗口外立即发送最终flight；保留静默基线作为当前可回退版本，后续转向并发/队头阻塞或改变握手轮次/证书算法的单变量实验，先设计再确认烧录。M6/M7仍未通过。

## 2026-12-22 · R6 最终服务器 CCS/Finished 即时空口提交单变量候选（代码/测试/构建完成，未烧录）

- **改动**：新增默认关闭 `CONFIG_BRIDGE_AIRDROP_NETIF_TX_FINAL_FLIGHT_IMMEDIATE`（主/实验Kconfig；依赖BATCH、IMMEDIATE_AFTER_FLIGHT、SAME_WINDOW_POST_FLIGHT与UNIFIED_SEQUENCE），R6 `sdkconfig.usb_airdrop_storage.defaults` 启用，叠加在已烧录的逐帧日志静默基线上。仅当服务器初始 SKE/SHD 已发出并处于post-flight阶段时，允许**六字节 CCS（TLS content type 0x14）**及随后**加密 Finished（outer type 0x16、TLS 1.2 AES-GCM，TCP payload 40..64 B；本轮实测记录45 B）**越过 `same_window_until_us` 立即用统一TX序号锁提交；普通纯ACK、HTTP响应、ServerHello/Certificate/SKE/SHD、应用数据仍走原同步窗口规则。CCS 后状态只允许紧接的 Finished 候选，Finished 成功提交后清除；新 ServerHello/初始化重置状态。每轮仅在 Finished 成功提交后输出一行 `AWDL-NETIF-FINAL-TX eth=.. raw=.. tcp_dst=.. outside_window=0|1 seq=..`，不插在CCS与Finished之间。
- **解析/测试**：`awdl_tcp_meta_t` 增加 record type/version/payload length；纯C `awdl_tcp_classify_post_flight()` 状态分类只认CCS(0x14,6 B)和CCS后的Finished(0x16,0x0303,40..64 B)，避免把密文首字节偶然等于ServerKeyExchange类型的Finished误当未加密flight，也避免把96 B明文ServerHello当Finished。`test_awdl_tcp_meta` 增加CCS、加密Finished（密文首字节故意0x0c）、明文ServerHello96、application_data与状态重置边界。
- **验证（未烧录）**：主机 `ctest` **18/18**；主E15与独立USB NCM在选项默认关闭时重建通过。R6候选 `firmware/build/esp32s3/usb_ncm_r6_finalimm/s3_bridge_usb_ncm.bin` **982,080 B**，sha256 `abcdd47f7ff1b86ca66be56259709efb8f96d05fa905d7d1c28d6a1b4ea3baa3`；sdkconfig确认 `FINAL_FLIGHT_IMMEDIATE=y`、`QUIET_FRAME_LOGS=y`、`FAILURE_SUMMARY=y`、随机实例未设、TLS_TRACE未设、UNIFIED_SEQUENCE/SAME_WINDOW/IMMEDIATE_AFTER_FLIGHT均开；新增两个状态标志各1 B `.bss`，诊断仍88 B、session1916 B。**当前板卡仍为已烧录静默候选981,600 B（sha256 59d5285f…f24cf2）；即时提交候选待用户再次确认后烧录COM4。**
- **实验边界**：历史E6在非统一序号下立即发送未获客户端有效ACK，本轮已统一序号并严格限定记录/阶段后重测；窗口外空口是否被iPhone接收仍未知，不能预先宣称有效。若无效或导致ACK/HTTP回退应回退到静默基线；不混入并发、ECDSA或端口隔离。

## 2026-12-22 · R6 逐帧日志静默候选三轮实机对照：Discover200 在2/3轮出现，但 UI/Ask 仍0/3

- **烧录/控制**：用户回复继续确认后经COM4烧录静默候选981,600 B（sha256 `59d5285f8fd75a354953547d4318a7697e5001a61453dfaabd35340061f24cf2`，APP `5fbf1e7`），esptool校验；固定实例`f85b1b920e78`，failure summary开，TLS_TRACE关，QUIET_FRAME_LOGS开。三轮RTS/POWERON冷启动各120 s（`logs/r6_quiet_round1/2/3_cold.log`），用户三轮均反馈未看到`s3bridge`、未发送；无panic/看门狗/ALLOC-FAIL。每轮`AWDL-NETIF-TX`、`AWDL-NETIF-TX-FAST`、`AWDL-TCP-RX`日志均0条（诊断基线同轮分别194/11/167条）；Echo/Advert各120/130/130与mDNS日志保留。
- **三轮结果**：

| 轮次 | TLS结果 | TLS_UP成功/失败 | Discover200 | 用户 | Ask/Upload |
| --- | --- | --- | --- | --- | --- |
| quiet-r1 | 16：tls0 -80×6、-26624×2；tls1 status0×3、-80×4、-26624×1 | 8/5 | 3：86.820、101.510、111.990 s | 未见 | 0 |
| quiet-r2 | 19：tls0 -80×8、-26624×1；tls1 status0×4、-80×4、-26624×2 | 10/6 | 4：77.385、103.608、114.105、119.322 s | 未见 | 0 |
| quiet-r3 | 24：tls0 -80×15、-26624×4；tls1 status0=0、-80×5 | 5/5 | 0 | 未见 | 0 |

- **摘要形态**：`AIRDROP-TLS-FAIL-SUMMARY`数量13/15/24；仍大量出现握手`tx=4/1382`后无CKE、`tx=2/1035`、`tx=0/0`（含8 s超时）。`TLS_UP`后HTTP等待失败仍为`tx=6/1433`且最后`last_tx`含`14:6,16:45`，`http_wait`失败时延约0.93–4.13 s或8.011 s超时；部分超时前服务器发送`15:31` alert。**新形态**：r1 conn4/r2 conn9等摘要`last_rx`出现`17:...` application_data，HTTP层记录`AIRDROP-HTTP-READ-ERR received=99 header=99 chunked=1 prefix="POST /Discover HTTP/1.1|User-Agent: AirDrop/1.0|"`后-80；另有部分收到application_data（例如123 B头片段）后`-26624`/`-80`。表示少数连接已走到部分HTTP数据，但Discover请求体未收齐，未进入Ask。
- **判断**：静默候选使前两轮出现共7次Discover200（诊断基线首轮0次），但第3轮0次且三轮均无Ask/Upload/UI；样本仍小、iPhone重试/缓存状态未完全控制，**不能把Discover增加当作稳定因果修复**。日志静默不是充分修复；主要矛盾仍在最终服务器CCS/Finished的发送时机及随后请求传输窗口。当前板卡为该静默候选981,600 B，继续保留为已测基线；M6/M7未通过。
- **下一步建议**：在统一TX序号（当前已启用）的R6基线上做单变量实验，仅允许**服务器握手post-flight的CCS/Finished**在生成时立即提交，即使已过`same_window_until_us`；历史E6立即发送失败使用独立序号，需以统一序号重测。必须限定记录/阶段，不能把HTTP应答或普通ACK也无条件移出同步窗口，并保留mDNS/失败摘要以观测iPhone是否ACK及是否进入HTTP。并发队列/ECDSA另列，不混入。候选尚未实现。

## 2026-12-22 · R6 关键路径逐帧UART日志静默候选（代码/测试/构建完成，未烧录）

- **单变量改动**：新增默认关闭的 `CONFIG_BRIDGE_AIRDROP_QUIET_FRAME_LOGS`（主与USB实验Kconfig），仅条件编译包裹 `AWDL-NETIF-TX`、`AWDL-NETIF-TX-FAST` 和 `AWDL-TCP-RX` 三条逐帧同步 UART Info 日志；对应解析变量仅在日志开启时计算。**保留** `AIRDROP-TLS-FAIL-SUMMARY`、TLS/HTTP结果与里程碑、错误日志、每次窗口的 Echo/Advertisement 以及 mDNS 日志。R6 `sdkconfig.usb_airdrop_storage.defaults` 启用。不改帧内容、收发路径、序号、窗口、超时、证书、队列或存储。
- **依据/边界**：诊断首轮7条TLS_UP失败均在服务器CCS6/Finished45已生成/BIO提交后，空口eth80/119 B迟至下一AWDL周期（约911–1008 ms）才发出；逐帧 TX/RX 日志每次握手有数十行同步115200 baud输出，是待测延迟放大源。但本轮候选只做单变量验证，**不预先宣称日志就是根因或可靠性已修复**。
- **验证（未烧录）**：主机 `ctest` **18/18**；主E15（静默关闭）与独立USB NCM（静默关闭）重建通过；R6候选 `firmware/build/esp32s3/usb_ncm_r6_quiet/s3_bridge_usb_ncm.bin` **981,600 B**，sha256 `59d5285f8fd75a354953547d4318a7697e5001a61453dfaabd35340061f24cf2`，`QUIET_FRAME_LOGS=y`、`FAILURE_SUMMARY=y`、`RANDOM_SERVICE_ID`未设、`TLS_TRACE`未设、短轮询开启；BSS `tls_failure_diag`仍88 B、session仍1916 B。相比诊断候选闪存占用减少约0.99 KB。**当前板卡仍为已烧录诊断候选982,592 B（sha256 3b320bed…5e1dc03e6）；静默候选待用户再次确认后烧录COM4。**

## 2026-12-22 · R6 诊断候选实机首轮：服务器最终 flight 跨窗与 iPhone 超时边界直接可见

- **烧录/条件**：用户确认后经COM4烧录诊断候选982,592 B（sha256 `3b320bed…5e1dc03e6`，固定实例`f85b1b920e78`、TLS_TRACE关闭、FAILURE_SUMMARY开启），esptool校验。日志 `logs/r6_diag_round1_cold.log`，RTS冷启动120 s，用户反馈未看到`s3bridge`；无panic/看门狗/分配失败，但记录 **18次TLS结果全部失败**（7次TLS_UP后`-80`，10次握手`-80`、1次握手`-26624`），无Discover200/Ask/Upload。
- **失败摘要（18条完整）**：
  - **7条TLS_UP后HTTP等待失败**：全部 `tx=6/1433 rx=9/1622`，`last_tx=16:338,16:9,14:6,16:45`——mbedTLS实际已发送ServerHello96+Certificate939+ServerKeyExchange338+ServerHelloDone9+CCS6+Finished45。最后一条`last_rx`均为客户端CKE/Finished尾段且`rx_age_ms≈http_ms`，握手完成后直到关闭再无HTTP字节；HTTP等待843/924/4095/926/846/1961/2012 ms后`-80`。AWDL实际出帧定位：7条连接的服务器CCS/Finished（eth80/119 B）首次实际发出均在`TLS_UP`后约 **911–1008 ms**，多个连接（conn1/2/15/16）与客户端RST（flags0x14）同一轮到达；例port51401客户端126 B flight日志16459.4 s后mbedTLS完成，BIO已送CCS/Finished，但eth80/119 B到17491.6 s才经AWDL发出，同刻RST并HTTP `-80 received=0`。**证明问题不是未生成Finished，而是生成后在lwIP等待下一个AWDL窗口，空口到达落在iPhone等待/重传边界。**
  - **7条握手停在服务器首4帧**（conn3/5/6/7/8/10/13）：`tx=4/1382`=96+939+338+9，`last_tx`无CCS/Finished；客户端仅发ClientHello总量1496 B（分段日志`16:5,01:1395,06:96`等），未发有效CKE/Finished。**2条仅发前2帧**（conn12/14：`tx=2/1035`=96+939，538/530 ms后`-80`）。**2条BIO完全无收发**（conn9 `tx=rx=0`约3.1 s后`-80`；conn11 `tx=rx=0`满8025 ms后`-26624`），说明单线程会话被无ClientHello连接占用/尚未把数据交给mbedTLS，队头阻塞仍存在。
  - BIO边界记录类型为调用首字节/返回长度：发送调用边界较清晰（6次对应完整TLS flight）；接收可能按TCP到达分段，`01/06/44`等不是TLS content-type，Rx记录数组只作分片字节证据，不能把每项当完整TLS记录。已保留该限制。
- **归因更新**：实证主链路为①服务器最终CCS/Finished提交后错过当前约65.5 ms可用AWDL窗口，只能下一周期（约0.91–1.01 s后）发送，与iPhone约1s超时/RST赛跑；②单连接死等仍会阻塞后续握手；③早期服务器4帧亦可能客户端未回CKE（2帧即失败等）。未能证明ECDSA签名耗时/全局fast-hold是当前首要根因，证书仍RSA-2048未改。关闭trace后日志仍逐帧输出`AWDL-NETIF-TX`与`AWDL-TCP-RX`（一次握手多行、115200 baud同步UART），这是可测的候选延迟放大源，但不能仅凭时间相关性作唯一因果结论。
- **下一步建议（未实施）**：先用单变量实验降低握手关键路径上的同步UART逐帧日志（保留失败摘要与必要里程碑），观察BIO到eth80/119实际空口延迟是否缩短、能否在`same_window_until_us`内走上快路径；若仍跨窗，再在**统一序号**前提下评估最终flight立即发送或提前后续窗口，并与并发握手队列分开实验。ECDSA/端口隔离仍排后。**当前板卡已为诊断候选982,592 B；M6/M7仍未通过。**

## 2026-12-22 · R6 握手失败低开销摘要与非阻塞/并发方案评估（代码/测试/构建完成，未烧录）

- **失败摘要诊断选项**：新增默认关闭的 `CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY`（主固件与`experiments/usb_ncm`独立Kconfig副本均定义），在`airdrop_tls.c`用每连接少量静态计数器记录阶段、时间、tx/rx调用与字节数、最后收发时刻及最近4次底层TLS记录首字节/长度；不设trace ring、不在尝试过程中输出。仅当握手失败或最终status非0时，在既有`AIRDROP-TLS-RESULT`后输出一行`AIRDROP-TLS-FAIL-SUMMARY ... stage=handshake|http_wait|upload|done ... last_tx=... last_rx=...`。`sdkconfig.usb_airdrop_storage.defaults` 已启用该项用于下一候选；`BRIDGE_AIRDROP_TLS_TRACE` 仍关闭，未改HTTP/storage/证书算法或并发模型。
- **内存/开销**：ELF符号 `tls_failure_diag` 大小 **0x58=88 B `.bss`**；诊断候选比固定实例候选增加约1.57 KB代码/只读数据，无新增堆分配。记录类型是mbedTLS net BIO边界的首字节（如16 handshake、14 CCS、15 alert、17 application_data）及该次调用返回字节数，不直接当作解密明文或单条完整记录。
- **并发方案评估**：新增 [R6 握手失败诊断与非阻塞/并发方案评估](docs/r6-handshake-concurrency-evaluation.md)，对照缩短超时、有界2槽单任务非阻塞状态机、双worker任务、监听队列抢占、ECDSA证书与端口隔离。当前日志证据优先指向单连接阻塞与跨窗/重传；推荐先仅烧录诊断候选确认客户端/服务器最后记录和停止点，再按证据实现2槽协作握手（共享只读cert/config可行性、运行时堆/I/O缓冲与最低66 KB余量须实测），之后才单变量ECDSA/端口隔离；不将并发或ECDSA写成已实现。
- **验证（编译后状态，随后已烧录）**：主机 `ctest` **18/18**；诊断候选 `firmware/build/esp32s3/usb_ncm_r6_diag/s3_bridge_usb_ncm.bin` **982,592 B**，sha256 `3b320bed7cd93676b8763e2636a4a035ece95f3f79dc72ec6e3007c5e1dc03e6`，固定实例`f85b1b920e78`、随机实例关闭、TLS_TRACE关闭、TLS_FAILURE_SUMMARY开启；主E15重建904,096 B（sha256 `6cbe653237b535a1f1606460d5871ae34c17dd5d44e0d7b050582c981b5874ab`）、独立USB NCM 403,888 B（sha256 `4fab0e15a9b27f0f11b0781bdea4d3fed63ec9be8e688b21ac3f23ab17d1c2f7`）通过。该条记录编译后状态时板卡仍为固定实例981,024 B；随后用户已确认烧录诊断候选，当前板卡与首轮结果见顶部。

## 2026-12-22 · R6 稳定性第一轮实机冷启动对照：固定实例 1/3 完整成功，可靠性未解决

- **随机实例候选烧录**：用户确认后经COM4烧录 `usb_ncm_r6_round1` 镜像981,040 B（sha256 `1feb86c6…504c809e`，APP `7350110`，trace关闭、随机实例开启），esptool校验。第1轮冷启动：advertiser `e74d6e68aca2`，首mDNS应答16.82 s，conn6 TLS后 `HTTP-READ-ERR -80 received=99`，conn8于71.463 s完成 `/Discover`200，无Ask/Upload；用户120 s内未看到UI。第2轮重启后advertiser变更为`12e0a7622c17`，iPhone仍持续查询上一轮旧实例`e74d6e68aca2`（日志10次实例查询全为旧名，未查询新名），未完成Discover；20条TLS结果18失败。**由此确认随机实例每次重启轮换会与iPhone mDNS缓存冲突，不能用于连续冷启动稳定性对照。**
- **改为固定实例（仅配置改动）**：经用户确认选择“固定实例后重烧并重做三轮”，`sdkconfig.usb_airdrop_storage.defaults` 关闭 `CONFIG_BRIDGE_AIRDROP_RANDOM_SERVICE_ID`；新建 `firmware/build/esp32s3/usb_ncm_r6_round1_fixed`，固定实例 `f85b1b920e78`。固定实例候选 `s3_bridge_usb_ncm.bin` **981,024 B**，sha256 `2eee96df751f6a2ba56efda4a4633a6fc00b8e5cea4c66efb3495fe62628ac96`，APP `7350110-dirty`，经COM4烧录校验；仍启用第一轮代码的 trace关闭、短轮询、紧凑工作区等配置。
- **固定实例三轮120 s冷启动结果（同一iPhone/位置，用户观察界面）**：

| 轮次 | 用户界面/发送 | 首mDNS应答 | Discover 200 | TLS_UP / 结果 | Ask/Upload | 日志 |
| --- | --- | ---: | ---: | --- | --- | --- |
| fixed-r1 | 120 s内没看到 | 29.972 s | 无 | 2次TLS_UP均随后HTTP `-80 received=0`；共3条结果 | 无 | `logs/r6_s1_fixed_round1.log` |
| fixed-r2 | 约60–120 s看到；尝试发送但失败/等待 | 12.769 s | 62.152 s、71.655 s 两次 | TLS_UP 5次；2次完成Discover，另3次HTTP `-80`；失败`-80`3条、`-26624`3条 | 无Ask；无Upload | `logs/r6_s1_fixed_round2.log` |
| fixed-r3 | 约30–60 s看到；发送成功 | 15.300 s | 30.073 s | TLS_UP 4次；Discover/Ask/Upload三连接均成功 | Ask四级48.913 s；Upload完成58.895 s | `logs/r6_s1_fixed_round3.log` |

- **fixed-r3成功细节**：connection3于30.0728 s `/Discover`200；connection4于48.913 s完成 `/Ask`四级（header99、wire4419→decoded4406、plist valid=1、response111 B200）；connection5于57.2722 s日志 `AIRDROP-UPLOAD-WORKSPACE mode=compact body_limit=24576 dict=32768 free=132576 largest=77824`，58.3378 s `AIRDROP-UPLOAD-BODY wire=5880 body=5867`，随后 `STORAGE-FILE result=ok name="s3-bridge-demo.bin" bytes=65536 sha256=f0a3…d7033 readback=ok`、`STORAGE-META result=ok ... offset=0x1ff000`、`AIRDROP-UPLOAD-STORAGE-OK files=2 bytes=65765`、`tls=1 status=0`。该轮启动heap158,284/min156,344/largest114,688 B；运行期heap最低66,244 B、最大连续块最低81,920 B，无panic/看门狗/ALLOC-FAIL/TLS-TRACE输出。随后 `/api/airdrop` 返回available同摘要，curl下载65,536 B用时约0.209 s、SHA-256一致；`logs/r6_s1_fixed_round3_download.log`记录 `STORAGE-DOWNLOAD result=ok`。
- **判定**：固定实例三轮中 **界面看到2/3、至少一次Discover200 2/3、完整发送成功1/3**；随机实例两轮因缓存混杂不计入固定实例成功率。第一轮代码把成功轮的发现/上传路径耗时显著缩短（对比旧优化镜像run54：Discover200 182.13 s→30.07 s，Upload完成215.24 s→58.89 s），且关闭trace后启动空闲堆150,504→158,296 B、上传期最低59,220→66,244 B；但样本仅一轮成功且存在缓存/连接顺序差异，**不能作严格因果归因，也明确没有解决可靠性/UI时延**。失败轮中已TLS建立却无HTTP或握手失败仍出现，说明只做ACK长度/超时/trace不足；下一步应基于fixed-r1/r2日志定位失败握手与连接接受顺序，再做端口状态隔离、ECDSA证书等单变量，并研究iPhone mDNS缓存/固定vs随机ID策略。该轮结束时板卡为该固定实例候选981,024 B（随后已换烧录诊断候选，见顶部），不再自称“净改善已证实”；M6/M7最终验收仍未通过。

## 2026-12-22 · R6 稳定性第一轮（代码/主机测试/三配置交叉编译完成，未烧录）

- **确认的证据**：对照 `m4b_run54_r6_memfix_upload.log`，connection1 在 `AIRDROP-TLS-CONNECTED` 后约20.29 s以 `status=-26624` 结束，connection4/5分别在前一连接释放约47.2 s、45.3 s后才超时（与45 s握手超时一致）；每条连接关闭后的160行 `TLS-TRACE` 串口输出实测占用约0.2–2.2 s（conn10 2.225 s、conn5 2.117 s、conn1 1.642 s）。原 `parse_tls_frame_info()` 要求 `frame->length >= 80`，而 Ethernet14+IPv6 40+TCP20的纯 ACK 正好74 B，确实被排除；报告中的 `conn7/8` 在窗口尚有余量时仍未能即时发送纯 ACK 与该门限吻合。
- **纯 ACK/快路径修复**：将 TCP/IPv6/TLS 元数据解析抽出为纯 C `awdl_tcp_meta.c/.h`；最小帧长改为 **74 B**，仅当 TCP payload≥6 B且以 `0x16 0x03` 开头时才读取 TLS handshake type，否则返回成功分类且 `handshake_type=0`。`awdl_netif.c` 的 `fast_post_flight_transmit()` 与 BATCH `flush_tx` 的 server-flight/retransmit 判断改用同一实际解析实现。新增 `tests/test_awdl_tcp_meta.c` 覆盖74 B纯ACK/ SYN、6 B TLS handshake、5 B非握手payload、非TLS应用数据、截断/非IPv6/非TCP/坏TCP头等边界。
- **死连接快速回收**：`airdrop_tls.c` 的 `TLS_HANDSHAKE_TIMEOUT_MS` 45,000→**8,000 ms**，`TLS_REQUEST_TIMEOUT_MS` 20,000→**8,000 ms**；`TLS_RESPONSE_TIMEOUT_MS`仍20 s，`TLS_UPLOAD_TIMEOUT_MS`仍30 s。握手 `WANT_READ/WANT_WRITE` 在 `CONFIG_BRIDGE_AIRDROP_TLS_SHORT_REQUEST_POLL=y`（1000 Hz）时由10 ms延时改为 `vTaskDelay(1)`（1 tick），默认100 Hz配置仍用10 ms tick，避免零 tick 忙等。listener仍为单连接顺序模型，未改成多worker。
- **降低串口阻塞**：`experiments/usb_ncm/sdkconfig.usb_airdrop_storage.defaults` 关闭 `CONFIG_BRIDGE_AIRDROP_TLS_TRACE`（仍保留 `HANDSHAKE_QUIET_LOGS` 等）。因此默认R6候选不再在每连接结束吐出最多160行 trace，减少UART占用AWDL周期的问题；需要时序取证时仍可单独实验开启。诊断/历史配置 `sdkconfig.e15_stream_storage_p256_240m` 等未改。
- **暂未纳入本轮**：实验证书仍为RSA-2048（改ECDSA-P256留待单独实机验证iOS接受性）；`fast_post_flight_active`/`flight_hold_until_us`仍为全局状态（按端口隔离留待下一轮单变量）；随机service_id/BLE对照未动。未新增 Apple 身份、未改变内存紧凑工作区24 KiB上限或 storage 格式。
- **验证（未烧录）**：ESP-IDF v6.1.1 全量主机 `ctest` **18/18**（原17项+`awdl_tcp_meta`）。三套目标重新交叉编译通过：R6 第一轮候选（新构建目录 `firmware/build/esp32s3/usb_ncm_r6_round1`，trace关闭）`s3_bridge_usb_ncm.bin` **981,040 B**，sha256 `1feb86c6a93081f223c5775985338b3a21818b79cdf240a46b021daf504c809e`；主 E15 storage 配置 **904,096 B**，sha256 `481999c9b061629ab9f68470781c0fbfd2a0c561af09fffd0199a4786db3e6b5`；独立 USB NCM **403,888 B**，sha256 `dd7b6cd1fc80336ee64575dae89fef99a4250b1f0ab5a3a1156a76a033b6f5b0`。**未烧录COM4/未改变板卡当前镜像（仍为上一已验证984,864 B优化镜像）；改善幅度待烧录后以同一iPhone/位置、冷启动3轮对照验证，当前不能宣称失败已消除。**

## 2026-12-22 · R6 单文件实机闭环首轮通过：iPhone 上传、raw 目录持久化与 Windows Chrome USB 下载

- **首版组合镜像实机启动与 USB 网卡验证**：995,792 B（sha256 `9eece70b…a98a9874`）烧录后启动正常，原生 USB 枚举为 `Espressif Systems USB net`（Windows 以太网 4，`192.168.73.2/24`，网关 `192.168.73.1`），COM5（USB Serial/JTAG）消失，CH343 调试串口为 COM4。`/api/airdrop` 初始 200 `{"available":false}`，`/airdrop-download` 404，状态页与演示下载 65,536 B 哈希一致。启动空闲堆 139,480 B、最低 137,380 B、最大连续块 94,208 B；活跃连接期堆降到约 115–129 KB、最大连续块 69,632–73,728 B，低于 E15 固定 96 KiB 上传工作区，存在分配失败风险。run52 日志中目标 iPhone 在约 36–37 s 做 mDNS 查询、40.7 s 完成 TLS 1.2 与 `/Discover` 200，但未进入 `/Ask` 或 `/Upload`；用户当时反馈未在面板看到 `s3bridge`。
- **内存优化**：`airdrop_tls.c` 的 STREAM_STORAGE 路径在完整工作区（65,536 B body + 32,768 B 字典 = 98,304 B）放不进当前最大连续块时，回退为紧凑 encoded body 上限 **24,576 B** + 32,768 B 字典，一次申请 **57,344 B**，仍保持单块流式解码；stream_dict 偏移改为实际 body_capacity，字典环仍 4 字节对齐。组合配置 `sdkconfig.usb_airdrop_storage.defaults` 将 TinyUSB NCM NTB 缓冲从每方向 3×3,200 B 调到 2×2,048 B（可用范围），减少静态内部 DRAM 约 11,024 B。优化组合镜像 **984,864 B**，sha256 `82b9edda9743bd05dcb8978890d40432e66a9e71a71a6cd82bc2d88c0fc5c8e8`，经 COM4 烧录哈希校验通过。boot 动态区域合计 293,612 B；初始化后空闲堆 150,504 B、最低 148,808 B、最大连续块 106,496 B。最终复核：主机 `ctest` 17/17；共享 `airdrop_tls.c` 改动后主 E15 storage 配置重建为 904,064 B（sha256 `47d9a8ab12b88f92d855363adda2224f48fc857a3b0b6fe824208902a9f3fc43`），独立 USB NCM 4 MiB 配置重建为 403,888 B（sha256 `221fdc37ea4f1386839475344b7b7a902590e589d04262bc98f5aa3d951da112`），二者均未烧录。
- **R6 上传实机成功（run54，`logs/m4b_run54_r6_memfix_upload.log`）**：用户再次配合发送；日志中目标 iPhone `ea:93:60:95:eb:b3` 约 48.8 s mDNS PTR 查询/应答，182.13 s TLS + `/Discover` 200，204.15 s `/Ask` 四级全部通过（header99，wire4419→decoded4406，plist `valid=1`，`status=200 body=111`）。新连接 connection=11 TLS 后，211.20 s 选择 `AIRDROP-UPLOAD-WORKSPACE mode=compact body_limit=24576 dict=32768 free=131636 largest=81920`；214.41 s 收齐 Upload `wire=5906→body=5893`；`STORAGE-INIT label=storage offset=0x200000 size=2097152 sector=4096`、`STORAGE-META result=invalidated offset=0x1ff000 size=4096`；215.24 s 输出 `STORAGE-FILE result=ok name="s3-bridge-demo.bin" bytes=65536 sha256=f0a3a429…e76d7033 readback=ok`、`STORAGE-META result=ok ... offset=0x1ff000`、`AIRDROP-UPLOAD-STORAGE-OK files=2 bytes=65765`、`AIRDROP-TLS-RESULT connection=11 tls=1 status=0`。**用户确认 s3bridge 出现且 iPhone 发送成功**；该轮运行期最低空闲堆 59,220 B，无 panic/看门狗/分配失败。此前 E15 缺失的 Upload 成功串口证据由本轮补齐（但针对的是新组合镜像与紧凑上限）。
- **HTTP/Chrome/重启复读**：`GET /api/airdrop` 返回 `{"available":true,"name":"s3-bridge-demo.bin","size":65536,"sha256":"f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033"}`；`GET /airdrop-download` 返回 200、chunked、`Content-Disposition: attachment; filename="s3-bridge-demo.bin"`、`X-Airdrop-SHA256`，curl 下载 65,536 B 用时约 0.21 s、SHA-256 一致，设备日志 `STORAGE-DOWNLOAD result=ok ... bytes=65536`（`m4b_run55_r6_download.log`）。RTS/POWERON 复位后（`m4b_run56_r6_reboot_persist.log`，启动 heap150,504/largest106,496）API 仍 available，下载仍 65,536 B 且哈希一致。Windows **Chrome 159.0.8154.113 无头模式**经 DevTools 打开 `http://192.168.73.1/`，检测到状态页 AirDrop 面板可见、文件名/大小/摘要正确，实际点击 `#airdrop-download` 后保存 `s3-bridge-demo.bin` 65,536 B、SHA-256 完全一致，设备记录 `STORAGE-DOWNLOAD result=ok`（`m4b_run57_r6_chrome_download.log`）。下载后空闲堆约149–150 KB、最大连续块106,496 B。
- **取消/重试与边界**：curl 限速8 KiB/s并在1 s后超时的试验只收到8,192 B并以不完整结束，但设备端已将64 KiB全部交给传输缓冲并记录两次 `STORAGE-DOWNLOAD result=ok`（第一次被限速、第二次完整重试；重试哈希一致，`m4b_run58_r6_download_abort_retry.log`）。因此该试验只证明客户端重试可恢复与哈希一致，**不能证明服务端成功识别应用层取消**；M6/M7 仍未完整通过，仍需三次连续端到端与可靠的截断/取消/重试（可能需要更大传输或背压）。当前组合固件为匿名自签实验 profile，Apple 身份/Contacts Only 未实现；仅最近一次完整校验的单主文件，无文件系统/多文件/Range 续传/下载锁；紧凑 body 上限24 KiB小于 E15 的64 KiB，大文件需要进一步内存/流式化改进；发现/TLS 多次重试且界面出现时间不稳定。E15/R6 将完整主文件暂存 raw Flash 偏离原定“不保存完整文件/仅 RAM”约束的取舍仍待确认。

## 2026-12-22 · R6 下载原型：raw storage 目录记录与 USB NCM HTTP 有界下载（代码/构建验证，未烧录）

- **持久目录记录**：新增纯 C `airdrop_download.c/.h`，定义 128 B、小端、CRC-32 保护的目录记录（magic `S3AIRDF1`、version 1、安全 basename、文件长度、SHA-256）。`storage` 分区最后一个 4 KiB 扇区专用于该记录，数据槽仍从相对偏移 0 开始，不改变既有 65,536 B 主文件落盘位置。`airdrop_storage_sink_write()` 开始接收新主文件前先擦除元数据（旧目录立即不可下载，正在上传/失败上传不会暴露半文件）；`airdrop_storage_sink_finish()` 在长度和回读 SHA-256 通过后写入目录并回读比较，失败则使目录保持无效。新增 `airdrop_storage_get_file()` 与 1024 B 分块 `airdrop_storage_stream_file()`，后者边读边重算 SHA-256，末尾与目录摘要不符则失败。E15 旧镜像已写入的原始字节没有目录记录，**必须由新固件重新接收（或另做迁移）后才可下载**。
- **USB HTTP 路由**：共享 `http_server` 新增可选 `bridge_http_airdrop_provider_t` 与 `bridge_http_server_start_with_airdrop()`；注册 `GET /api/airdrop`（无文件时 `{"available":false}`，有文件时返回清洗后的 name/size/sha256）与 `GET /airdrop-download`（chunked octet-stream、附件名、`X-Airdrop-SHA256`、`Cache-Control: no-store`）。状态页检测到已校验文件后显示“最近接收的文件/保存到 Windows”。下载中途读取、发送或最终 SHA-256 校验失败时不发送终止零块，浏览器应将其视为不完整传输。非 ASCII/引号/控制字符在 HTTP 文件名中替换为 `_`，避免响应头注入。
- **USB NCM 集成**：`experiments/usb_ncm` 增加 `CONFIG_USB_NCM_AIRDROP_RECEIVER`，保持 TinyUSB CDC-NCM 与 USB HTTP 服务运行，同时启动 AWDL netif、mDNS 广告、Receiver TLS/Ask/Upload 与 raw storage sink。`usb_ncm_main.c` 无条件注册 storage 下载 provider（单独 USB NCM 固件也能读取已有合法目录记录），新增 `sdkconfig.usb_airdrop_storage.defaults` 复用 E15 验证时序/传输参数。共享 `wifi_manager.c` 认识该组合模式；`awdl_echo.c` 的序号选择 helper 移出 `CONFIG_BRIDGE_AIRDROP_ADVERTISE` 条件区，使不启用广告的独立 USB NCM 构建重新可编译。共享分区表已含 `storage` 到 `0x400000`，故 `experiments/usb_ncm/sdkconfig.defaults` 的 header 从 2 MiB 提到 4 MiB；组合配置为 16 MiB。
- **验证（仅主机与交叉编译）**：ESP-IDF v6.1.1 全量主机测试 `ctest` **17/17 通过**（新增 `airdrop_download` 覆盖记录编解码、CRC/magic/version/名称/尺寸校验、7 B 奇偶分块、读取失败与 sink 中断）；三个目标构建均通过：主 E15 storage 配置新映像 `s3_airdrop_bridge.bin` **903,824 B**，sha256 `ae46e13d5f85dc85dfd49439c983ba0421f861e2b813bed45ca815a8f783fd43`；USB NCM + AirDrop 组合 `s3_bridge_usb_ncm.bin` **995,792 B**（应用分区余 51%），sha256 `9eece70b55b0fb02862703ca8defe278eb296fff11763aaeac1c2542a98a9874`；独立 USB NCM 默认 4 MiB 配置 `s3_bridge_usb_ncm.bin` **403,888 B**，sha256 `1b1f34504571f910981c0268fbcc23e5f50b2e892c9eb479d651db590ba0d508`。组合 ELF 内部 DRAM 静态 `.data+.bss` 比 E15 新映像增加约 20 KiB（TinyUSB 等），**启动可用堆/最大连续块与 Wi-Fi+USB 并发稳定性尚未上板测量**。
- **边界与未验证**：**未烧录 COM5、未改当前板卡镜像、未新增实机证据**；M4 仍未按原最终标准完整通过，M5–M7 仍需实机完成。当前下载原型只暴露最近一次完整校验的单个主文件，无文件系统/多文件/列表/删除/范围续传；上传与下载之间未加互斥锁，新上传会立即使旧目录失效并可能让并行下载以不完整传输失败，需后续加并发控制/测试。E15 整文件暂存 raw Flash 与原定“不保存完整文件/仅 RAM”约束的偏离仍待确认。

## 2026-12-22 · 状态文档统一到 E15 实际口径（仅文档）

- **统一范围**：README、PROJECT_PLAN（升至 V1.5，更新日期 2026-12-22）、docs/architecture、docs/awdl-validation、docs/protocol-research、docs/open-source-airdrop-research、docs/m4b-tls-timing-experiment、experiments/awdl_airdrop_tls、experiments/awdl_airdrop、experiments/awdl_airdrop_sender 与 firmware/components/airdrop_protocol README 的“当前状态/下一步”统一到 E15：当前 COM5 保留 E15 storage 镜像 `awdl_airdrop_tls_e15_storage`（902,480 B，sha256 `653A04C36E5B03EE58E2A8001D2538ADFE02D2C6FF8B96F90F52203E1A480A1E`）；Receiver 已在匿名自签实验 profile 实机走通 Discover→Ask 200→独立新连接 Upload→增量 tinfl/ODC CPIO→raw storage 单文件持久化与回读校验；用户确认 iPhone 显示“发送成功”，但串口窗口未保留 Upload 成功行。Sender 两次送达 69 B `hello.png` 的日志与镜像保留，不在板卡。
- **明确边界**：M0–M3 通过；Receiver 仅单文件 64 KiB encoded body 上限/主文件 raw 分区起始槽位，无文件系统/目录/多文件/列表/读取下载接口，未接 USB CDC-NCM/Windows 浏览器；M4 未按原最终标准完整通过、M5–M7 未打通；Apple 身份验证未实现，发现/握手仍偶发失败。E15 把完整主文件暂存独立 raw `storage` 分区，是对原定“不保存完整文件/仅 RAM 缓冲”约束的实验性偏离，最终取舍待确认。
- **仅文档**：未改固件、测试、构建产物、实验日志历史条目或实机结果；旧日期下的“当时板卡/当时未验证”记录保留为历史，已在相应文档标明历史属性。

## 2026-12-22 · E15 单文件raw Flash持久化实机成功（iPhone发送成功+独立读回SHA一致）

- **E15 storage**：新增 `airdrop_storage.c/.h`、`BRIDGE_AIRDROP_UPLOAD_STREAM_STORAGE` 和 `sdkconfig.e15_stream_storage_p256_240m`；`serve_upload` 一次预留64 KiB body上限+32 KiB tinfl字典环，低层增量解压→增量ODC CPIO→storage sink。忽略`._*` AppleDouble sidecar；主文件按声明大小擦除新增分区起始扇区并分块直接写，PSA SHA-256写时计算，finish核对长度并重新读Flash计算SHA-256；全部成功后发Upload 200。新增追加分区 `storage,data,spiffs,0x200000,0x200000`，镜像头改16MB与实机物理16MB一致，不改factory/NVS。
- **镜像与结果**：`awdl_airdrop_tls_e15_storage` 902,480 B，sha256 `653A04C36E5B03EE58E2A8001D2538ADFE02D2C6FF8B96F90F52203E1A480A1E`，经用户同意烧录。run48仅Discover；run49完整Ask但串口窗口内未捕到Upload；用户随后反馈iPhone“发送成功”。用esptool独立读回Flash `0x200000`起65536 B，sha256 `f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033`，与run46/47主文件`./s3-bridge-demo.bin`完全一致。**单文件raw Flash持久化实测通过；未保留设备成功日志行，尚无文件系统/文件列表/下载到USB浏览器接口，最终产品验收未完成。**

## 2026-12-22 · E14d 诊断代码准备：完整 Upload Body 本地受控捕获 + tinfl 低层逐块状态（未烧录）

- **默认关闭的独立诊断开关**：`BRIDGE_AIRDROP_UPLOAD_CAPTURE`（SHA-256 + 带标记128 B hex分块，专用PC采集器剥离并本地保存，不把hex长期写普通日志、不写板载存储）；`BRIDGE_AIRDROP_UPLOAD_TINFL_LOWLEVEL`（独立低层 `tinfl_decompress` 逐块状态诊断，生产解码路径不变）。
- **工具**：新增 `tools/capture_upload_body.py`（实时COM5标记流→`logs/upload_capture/*.dvzip`长度/SHA-256校验，`--from-log`离线回放）与 `tools/analyze_dvzip_capture.py`（PC Python zlib逐块校验并计算CPIO拼接哈希）。
- **验证**：E14d 独立镜像 `awdl_airdrop_tls_e14d_capture_tinfl` 903,952 B，sha256 `B8FA16B171259F3B5BB3F5EA5885E6BB76A1652EE6823D44DD45B355355C3B79`，编译成功；原E14/E14b/E14c保留，板卡未烧录仍E14c。离线工具用实际run37 block0（47 B）验证可恢复并解析；`test_airdrop_upload`、`test_airdrop_sender` 通过。尚未取得完整5894/5909 B样本，未将ROM tinfl或CPIO归因；puff仅用于原有合成夹具，不是真实DVZIP正确性基准。详见 [实验日志](docs/experiment-log.md)。

**同日后续实机**：经用户确认后 E14d 已烧录 COM5。两轮150 s专用采集均未得到样本：run42 未检测到目标 iPhone；run43 目标进入 AWDL，7次连接均 `tls=0`（6次-80、1次-26624），无Discover/Ask/Upload、无捕获文件。板卡保留E14d镜像，原构建/日志不变；不以此否定代码准备，但完整样本捕获仍待有效会话。

**E14e 堆余量修正（未烧录）**：把诊断用 `tinfl_decompressor` 改为仅诊断调用期间 malloc、统一 free，无永久静态 BSS；新镜像 `awdl_airdrop_tls_e14e_capture_tinfl_nostat` **904,080 B**，sha256 `15D9A863AD7EDE21F5515A11B49741ECBB0FCF167AA6A0BD50802E536EED4423`；ELF BSS 实测由1,722,654降至1,711,662 B（-10,992 B），text/data仅+64 B。宿主 upload/sender 测试与工具语法检查通过；原E14d构建与板卡镜像保留，待用户许可实机验证。

**E14e 实机取证结论（2026-12-22 run46）**：E14e烧录后启动堆173,100 B恢复；重试采集完整走通Discover→Ask四级→新连接Upload，并成功保存完整真实DVZIP样本（本地gitignored `logs/upload_capture/upload_e14e_20261222_111437.dvzip`，5894 B，sha256 `f70c1ef6840d5836e561b299cf911878caf2cbe70c67303b62603321f52316fa`）。目标端 `TINFL_DIAG`：block0 DONE 78B、block1 DONE97B、block2 `HAS_MORE_OUTPUT`（consumed2949/remaining2562、output175+8017=8192B满）；Python zlib全6块Adler32正确，输出78+97+65536+99+229+521=**66,560 B**合法ODC CPIO（magic070707，sha256 `d163a2ad…8fed9`）。根因确定为实现容量不足：运行时64K/32K连续堆分配失败后仅剩8K静态缓冲；且配置上限仅65,536B小于真实66,560B。ROM tinfl前两块正常，第三块只是缺输出空间；不是FAILED/Adler不符，未进入CPIO Parser。下一步需有界流式解压/解析或分块落盘设计，不能只微调固定缓冲。

**E15 第一阶段（未烧录）**：新增纯 C 增量ODC CPIO解析器 `airdrop_cpio_stream_init/feed/finish` + `airdrop_upload_sink_fn`，支持任意边界增量header/name/文件数据、bounded output与sink失败报告、最多4个常规文件；新宿主测试 `test_airdrop_cpio_stream`通过。真实run46完整CPIO以13 B分片离线验证成功输出两个文件：主文件`s3-bridge-demo.bin`65,536B sha256 `f0a3a429…d7033`及AppleDouble sidecar229B sha256 `d3629345…93ccc`，逐字节一致。目标端构建 `awdl_airdrop_tls_e15_stream_parser`904,112B sha256 `8B3610EF71AF1D8D311514DA17D494AA026B4BC4F755C2E865870DA150366217`零告警，未接入服务端/未烧录。另修复诊断版E14e堆余量后实机样本采集成功；后续完成增量tinfl输出→CPIO sink→落盘并决定忽略sidecar。

**E15 第二阶段（未烧录）**：新增目标端 `airdrop_dvzip_stream_to_cpio()`，用低层 tinfl 32 KiB字典环增量解压并将每段输出直接送入增量ODC CPIO解析器，无完整CPIO副本；sink升级为携带文件名/声明长度，便于真实存储按文件切换/过滤AppleDouble；新增 `AIRDROP_UPLOAD_ERR_ALLOC`。目标构建 `awdl_airdrop_tls_e15_stream_parser`更新为904,144 B sha256 `96BB20C2F9CBA18E40CE8D09039FFF78B8BF819BC2BB3601E6982AD53E1E6DE4` 零告警；宿主 cpio_stream/upload/sender 测试通过。尚未集成 `serve_upload`、字典预分配、真实sink/存储和响应策略，板卡仍E14e。

**E15 第三阶段实机通过流式解码/文件哈希（2026-12-22 run47）**：新镜像 `awdl_airdrop_tls_e15_stream_verify`903,008 B sha256 `0368FF181E75218E2B25C3AA6658471D7E10AA6C9ECC57F64519F18EB43F0231`，启动堆172,792 B。同轮完整Discover→Ask四级→新连接Upload5894wire→5881body，日志 `AIRDROP-UPLOAD-STREAM-START input=5881 dict=32768 output_limit=131072`；两个文件流过sink：`./s3-bridge-demo.bin` declared/received65536 sha256 `f0a3a429…d7033`，`./._s3-bridge-demo.bin` declared/received229 sha256 `d3629345…93ccc`，最终 `AIRDROP-UPLOAD-STREAM-RESULT result=ok files=2 bytes=65765`。与run46离线Python完全一致，证明目标端低层增量tinfl→增量CPIO→带文件名sink已可用且无完整CPIO副本。此版故意仅哈希不保存、不返回200；旧固定缓冲路径随后仍报corrupt/失败，因此iPhone仍显示投送失败。下一步实现持久化sink（过滤/分离AppleDouble）、成功后返回200并校验落盘，再谈E15完成。

## 2026-12-21 · E13 实机验证通过：Ask 完整接收/plist/200；E14 实际 Upload 到达，设备端 dvzip 解码 corrupt 待修

- **E13 症状修复确认**：烧录 `awdl_airdrop_tls_e13_obs` 899,936 B；启动实证 `TLS_CONFIG IN_CONTENT_LEN=8192 OUT_CONTENT_LEN=4096 ... FREERTOS_HZ=1000`。run34/36/37 共三次独立实机完成：`POST /Ask` 头99 B → chunked wire4419→decoded4406 → binary plist顶层校验valid=1 → Ask 200（111 B）提交；用户界面由“等待中”进入“正在发送”。**4096→8192 B 入站内容上限为根因的候选已由有效实机验证。**
- **业务接受**：Ask 200 后 iPhone 在独立新 TCP/TLS 连接上自动发起 `POST /Upload`。run34 conn4、run36 conn6、run37 conn5 均到达；E14 日志证明 Upload 收完 body，非仅TCP ACK。
- **Upload 内存**：run36 `AIRDROP-UPLOAD-ALLOC-FALLBACK requested=65536 free=89472 largest=43008`；证明 run34 `status=-1` 为第二块64 KiB CPIO scratch分配失败。E14 新增64K→32K→复用8K静态缓冲降级和分配/解码日志；32K分配成功。
- **Upload 解码阻塞**：降级后 `AIRDROP-UPLOAD-DVZIP-PROBE result=corrupt cpio_bytes=0` / `DECODED result=corrupt files=0`。E14b实际 body 前64 B显示真实格式为连续 `[u32 BE len][zlib stream]`（首块长43，`78 9c...`；次块长69，`78 9c...`）；Python zlib首块解出78 B，以`070707` ODC CPIO头开头。外层格式与假设一致，目标ESP-ROM tinfl解压失败原因未定。E14c仅加逐块block/inflate失败诊断；其4轮采集未出现Ask/Upload（用户未看到`s3bridge`），逐块日志尚未取得。当前板卡 E14c；E13/E14/E14b/E14c镜像和日志均保留。
- **代码补记**：`airdrop_tls.c` 保留 `BRIDGE_AIRDROP_ASK_STAGE_LOGS` 与新增默认n的 `BRIDGE_AIRDROP_UPLOAD_BODY_DIAGNOSTICS`；`serve_upload` 增加malloc失败/回退/解码阶段日志与CPIO scratch降级。`airdrop_upload.c` 仅在诊断开关下输出 `DVZIP-BLOCK`/`DVZIP-INFLATE-FAIL`。新增 `sdkconfig.e13_obs_*`、`e14_upload_alloc_*`、`e14b_upload_probe_*`、`e14c_upload_block_probe_*`。未提交Git。详见 [实验日志](docs/experiment-log.md)。

## 2026-12-21 · Receiver E7–E13：Discover 闭环、实证收到 `/Ask`，候选根因定位到 mbedTLS 入站记录上限

- **基线更新**：E11 = Discover 完整 200 已多次实机闭环，286 B 单记录响应获 iPhone 完整 TCP ACK；E12 = 首次解出真实请求 `POST /Ask HTTP/1.1` 头并定位请求体读取 `-135`；E13 = 仅将 `MBEDTLS_SSL_IN_CONTENT_LEN` 从 4096 提至 8192，已完成构建与一次无 Ask 样本的实机采集，**修复仍待有效验证**；E14 = 待验证独立连接 `/Upload`；E15 = 待实现文件保存。原 E11/E12/E13 构建与日志保留，当前 COM5 为原 E13 实验镜像，不再声称保留 Sender 镜像。
- **关键发现**：E12 诊断行 `AIRDROP-HTTP-READ-ERR status=-135 received=99 header=99 chunked=1 prefix_hex=...` 的前缀解码为 `POST /Ask HTTP/1.1`、`User-Agent: AirDrop/1.0`；首次读取成功解出 99 B 明文头，下一次读取失败。`-135` 在 mbedTLS 4.1.1 为 `PSA_ERROR_INVALID_ARGUMENT`/`MBEDTLS_ERR_SSL_BAD_INPUT_DATA`。Ask 后续大记录约 4.4 KB 超过当时入站上限 4096 B；Discover 第二条约 3.96 KB 未超限，与现象吻合，但密文≠明文，列为高度确定候选根因。
- **Discover/Ask 字段核对**：`plistlib.loads(discover_response)` = 158 B `bplist00`，含 `ReceiverComputerName='s3bridge'`、`ReceiverModelName='ESP32-S3'`、`ReceiverMediaCapabilities=Data(14 B b'{"Version": 1}')`，与 OpenDrop `handle_discover()` / espDrop oracle 同三字段；Ask 响应 111 B 两字段同样一致。Discover 非当前阻塞，不修改。
- **代码（Kconfig 默认关闭，可回退）**：新增统一 Wi-Fi/AWDL 序号分配器 `awdl_txseq.c/.h` 与 `BRIDGE_AIRDROP_TX_UNIFIED_SEQUENCE`；`BRIDGE_AIRDROP_NETIF_TX_SAME_WINDOW_POST_FLIGHT` 同窗门控即时提交；`BRIDGE_AIRDROP_TLS_FORCE_P256`；`BRIDGE_AIRDROP_QUIET_HTTP_RESPONSE`；`BRIDGE_AIRDROP_TLS_SHORT_REQUEST_POLL`；`BRIDGE_AIRDROP_HTTP_SINGLE_RECORD_WRITE`；`BRIDGE_AIRDROP_TLS_READ_DIAGNOSTICS`；`BRIDGE_AIRDROP_ASK_STAGE_LOGS`（新观测构建）。新增 `sdkconfig.unified_*`、`sdkconfig.e8_*`…`sdkconfig.e13_*` 实验配置；默认 Receiver/Sender 路径保留旧行为。
- **实机摘要**：E7 统一序号后窗口外立即提交仍 0 HTTP；E8 P-256+240 MHz+同窗门控首次使多次 Discover 完成并见 UI；E9/E10 延长 quiet、1 ms 轮询将瓶颈推到响应记录；E11 单记录响应被完整 ACK，但 conn6 `-135`；E12 证实 conn6 即 `/Ask`；E13 首轮 3 次 Discover、0 Ask、用户未见设备，修复未决。详见 [实验日志](docs/experiment-log.md) 与 [时序实验](docs/m4b-tls-timing-experiment.md)。
- **观测构建（未烧录）**：`awdl_airdrop_tls_e13_obs`，899,936 B，sha256 `08AE62755F971CC9341A1D5B10AFCEFB069D337174A0276914E95CCDAE8EE54A`；启动打印实际 `TLS_CONFIG IN_CONTENT_LEN=8192 OUT_CONTENT_LEN=4096`，在响应提交后延后输出 `ASK_HEADER_RECEIVED`/`ASK_BODY_COMPLETE`/`ASK_PLIST_DECODED`/`ASK_RESPONSE_SENT`。`ASK_RESPONSE_ACKED` 只能由 trace 中 TX seq 与 RX ACK 覆盖离线判定，不用固件伪日志。ESP-IDF v6.1.1 零警告编译；宿主重新编译 `test_awdl_tls_trace`、`test_airdrop_sender` 通过，其余直接复核通过；未提交 Git。

## 2026-12-21 · 同步双向 AirDrop 总览文档；复核 Receiver 时序与序号混杂，完整宿主测试 15/15

- **总览文档**：README、PROJECT_PLAN（升至 V1.4，更新日期 2026-12-21）、`docs/awdl-validation.md`、`docs/architecture.md`、`docs/protocol-research.md`、`docs/open-source-airdrop-research.md`、`docs/m4b-tls-timing-experiment.md` 与 `experiments/awdl_airdrop_tls/README.md` 统一到最新实测口径。范围是双向 AirDrop：Sender（ESP32→iPhone）Everyone 匿名实验两次送达内置 69 B `hello.png`，仅单文件/单次/无流式与 Apple 身份；Receiver（iPhone→ESP32→Windows）M4 未按当前固件通过、`/Ask`/`/Upload` 仅代码与主机测试、M5–M7 未通过。修正“Receiver 不含 `/Ask`、`/Upload`”“板卡已恢复默认 BATCH”“当前板卡即默认 Receiver”等过期表述，并明确当前 COM5 保留最终 Sender 实验镜像 1,138,288 B；默认 Receiver 镜像 888,560 B 需另行烧录。
- **Kconfig 说明**：`firmware/main/Kconfig.projbuild` 的 `BRIDGE_AIRDROP_NETIF` 帮助文字改为已包含自动 `/Ask` 与有界 `/Upload` 解码（仅记录元数据，不落盘/不转发），不改变默认配置或协议行为。
- **验证**：GCC 8.1 宿主测试 15/15 通过（12 个 C 测试、`sender_ask_plist`、`ask_response_plist`、`demo_download_http`；最后一项在普通沙箱因临时目录权限改用较宽权限重跑，未改测试代码）。ESP-IDF v6.1.1 下默认 `awdl_airdrop_tls` 增量构建成功，镜像 `0xd8ef0`/888,560 B，应用分区余 56%；未烧录、未新增实机轮次。
- **Receiver 复核与新限制**：E5 run22 四次 `TLS_UP` 的 CKE→Finished 入队耗时约 144–155 ms；仅 conn1 达到 `TLS_END status=0`，conn7 在应用响应阶段失败，conn2/3 未完成 HTTP，端到端仍仅 1/14。代码复核发现成功的 BATCH/E5 共用 `echo_task` 的 Wi-Fi/AWDL 序号，而 IMMEDIATE/GATED（`0x2000/0x4000`）、E6 fast path（`0x6000/0x7000`）和 mDNS responder（`0x900/0x900`）使用独立序号空间，故 E6 未被 ACK 不能单纯归因于窗口外时机；需先控制序号/并发混杂再评估同窗即时发送、CPU 240 MHz、ECDHE P-256 等候选。本轮不记作任何 Receiver 性能优化或实机通过；详见 [docs/experiment-log.md](docs/experiment-log.md)。

## 2026-12-21 · Sender 端到端实机通过：BLE 唤醒 iPhone → mDNS 发现 → TLS/Ask/Upload → hello.png 送达

- **结论**：ESP32-S3 → iPhone 原生 AirDrop（Sender）方向已在 COM5 实验镜像上多次实机通过。条件：目标 iPhone（iOS 26.x）解锁亮屏、停留在控制中心“隔空投送”接收面板并选择“所有人（10 分钟）”、分享表单关闭。板卡先发出 Apple Continuity BLE AirDrop 唤醒广播（`ble_airdrop.c` 既有实现）；约 2.5–4 s 后 iPhone 在 AWDL 上以 mDNS 响应发布接收端 `<随机12位>._airdrop._tcp.local`（SRV 端口 8770、`flags=111611`、AAAA 为 iPhone 的 AWDL 链路本地地址）；ESP32 选中唯一完整 peer，在 AWDL netif 上建立 IPv6 TCP、完成 mbedTLS TLS 1.2 客户端握手，并在同一连接上依次 `POST /Ask`、`POST /Upload` 均获得 HTTP 200。用户两次确认 iPhone 弹出 s3bridge 的原生隔空投送接收提示，点“接受”后在相册/文件中收到 `hello.png`（69 B 1×1 红色 PNG）。
- **成功证据**：`logs/sender_live_7_bind.log`（100 s）：`SENDER-MDNS-RX peers=1 complete=1 instance=1ebc76f86a84._airdrop._tcp.local` → `SENDER-TCP connected` 3.66 s → `SENDER-TLS connected` 8.50 s → `SENDER-RESULT ok=1 ask=200 upload=200 transfer=55552496-B7C2-49B4-9E05-72C9950B0B88 sender=b280723c8c70`（14.81 s）。最终清理版 `logs/sender_live_8_final.log`（60 s）：仅 4 次查询后 `SENDER-MDNS-RX peers=1 complete=1 instance=0023b1678c26._airdrop._tcp.local` → TCP 4.76 s → TLS 6.86 s → `SENDER-RESULT ok=1 ask=200 upload=200 transfer=D93BD7DB-0FB3-492D-B480-CBC5F3411B16 sender=374152775a98`（12.10 s）；用户再次确认看到提示、接受并收到 hello.png。全程无 panic/abort；BLE+Wi-Fi 共存下启动堆约 70.8 KB、最低 46.8 KB、BLE 广播结束后回升到约 77.6 KB。
- **负结果与定位过程**（保留在 `logs/sender_live_1.log` … `sender_live_6_diag.log`）：
  - `sender_live_1/2`：只发 37 B `_airdrop._tcp.local` PTR 查询（先全组播、后交替 QU/组播），iPhone 无任何 mDNS 应答，最终 `peer_timeout peers=0`。
  - `sender_live_3`：iPhone 打开分享表单后开始发送 mDNS 查询/解析旧实例并主动连入我们的 Receiver——说明此时 iPhone 是发送方，不会发布自身接收端记录。该轮还记录到 `AIRDROP-TLS-CONNECTED connection=1 version=TLSv1.2 cipher=TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384 peer_cert_bytes=0`，约 8.2 s 后 `AIRDROP-TLS-END connection=1 http_status=-80 notify=-80`，后续 6 次连接失败、未产生 HTTP 请求；这是 Receiver 方向的新证据，但不改变“M4 未通过、Receiver 未完成 HTTP”的结论。
  - `sender_live_4_ble`：启用 BLE AirDrop 唤醒广播后，iPhone 约 7.9 s 发布完整接收端，Sender 解析出实例、host、端口 8770、AAAA；TCP `connect()` 返回 errno=118（EHOSTUNREACH）。
  - `sender_live_5_scope`：仅给 `sockaddr_in6` 设 `sin6_scope_id=3` 仍返回 errno=118；`sender_live_6_diag` 时 iPhone 未处于接收状态，未命中 peer。
- **关键修复**：`awdl_netif` 新增 `awdl_netif_get_index()`、`awdl_netif_local_ipv6()`、`awdl_netif_learn_neighbor()`、`awdl_netif_link_ready()`、`awdl_netif_ip6_state()`；`awdl_echo.c` 收到 mDNS 响应时把源 IPv6+AWDL MAC 写入 lwIP ND6 邻居缓存；Sender 在 `connect()` 前 `bind()` 到自己的 AWDL 链路本地地址并设置 scope id。实测日志 `link=1 ip6_state=48 bind result=0 errno=0` 后 TCP/TLS 成功。
- **协议完善**：`airdrop_advert.c/h` 新增通用单问题查询构造器 `airdrop_advert_build_query()`（点分名称、QTYPE、QU 位 QCLASS 0x8001）；`airdrop_sender_next_query()` 改为发现阶梯：首轮 QU=1 的 PTR，随后按缺失记录轮流追问 SRV/TXT/AAAA 并交替 QU/组播；选中完整 peer 后立即停止查询，不再占用 TLS 阶段的 AWDL 发送窗口。`airdrop_sender_peer.c` 的 PTR 归并仅接受 owner 等于 `_airdrop._tcp.local` 的记录，忽略 `_services._dns-sd._udp.local` 的服务类型 PTR，避免生成伪实例（成功轮 `peers=2` 即由此引起；修复后 `peers=1`）。
- **实验配置**：`experiments/awdl_airdrop_sender/sdkconfig.defaults` 启用 `CONFIG_BRIDGE_BLE_AIRDROP=y`（持续 20 s）、`CONFIG_BT_ENABLED=y`、`CONFIG_BT_NIMBLE_ENABLED=y`、`CONFIG_BT_NIMBLE_MAX_CONNECTIONS=1`、`CONFIG_ESP_COEX_SW_COEXIST_ENABLE=y`；关闭 `RANDOM_SERVICE_ID` 使用固定 MAC 派生实例，避免 iPhone 的 mDNS 缓存堆积多个旧随机实例；Sender 等待 peer 上限延长到 180 s。
- **验证**：主机测试 **15/15 通过**（新增 `airdrop_advert_build_query` 构造/QU/边界用例与 `_services` PTR 回归）。Sender 最终镜像（`0x115e70`）ESP-IDF v6.1.1 零警告构建 **1,138,288 B**，已烧录 COM5 并完成上述两轮端到端实测（其中 `sender_live_8_final.log` 即最终镜像）；默认 `awdl_airdrop_tls` 仍零警告构建 **888,560 B**（Sender/BLE 唤醒默认关闭）。
- **边界与后续**：仅验证了 Everyone（10 分钟）匿名实验 profile；iPhone 必须解锁亮屏且 BLE 唤醒是其在 AWDL 发布接收端的必要条件；Contacts Only、Apple 身份/证书验证未实现，TLS 客户端不校验证书也不发客户端证书。Sender 目前固定发送单个 69 B 文件、单次尝试，无拒绝/取消分支、无重试、无流式大文件与多实例选择。Receiver 方向 `/Ask`、`/Upload` 完整 HTTP 交互、写入文件系统与转发 USB/浏览器仍未完成；`AIRDROP-TLS-CONNECTED` 的偶发成功仍不可重复。未复制 GPL 源码，仅按 espDrop/OpenDrop 记录实现协议行为。

## 2026-12-21 · 接入最小 ESP32 Sender 任务：mDNS 浏览查询、TLS 客户端与 hello.png 单文件发送（上板启动验证，未完成端到端）

- **Sender 运行时**：新增 `airdrop_sender_task.c` / `include/airdrop_sender_task.h`，由 `CONFIG_BRIDGE_AIRDROP_SENDER`（默认 `n`，依赖 `BRIDGE_AIRDROP_NETIF`）启用，`app_main.c` 在 TLS 监听启动后调用 `airdrop_sender_task_start()`。任务启动后轮询等待最多 60 s，从 mDNS 记录重建的 peer 表中选择四类记录齐全的 Receiver；用非阻塞 IPv6 TCP `connect` + `select`（15 s 超时）连接其 SRV 端口，经 `airdrop_sender_tls_open()` 完成 TLS 1.2 握手（12 s 超时），再用 `airdrop_sender_tls_run_session()` 在同一连接上执行 `POST /Ask` → `POST /Upload`，最后输出 `SENDER-RESULT ok=… ask=… upload=… transfer=… sender=…`。仅尝试一次，成功后释放 TLS 与 socket 并删除任务。
- **单文件载荷**：`airdrop_sender.c` 新增 `airdrop_sender_build_single_file_cpio()`，按 ODC CPIO 构造前导 `.` 目录项、一个普通文件（`0100644`）与 `TRAILER!!!`，经 `airdrop_cpio_extract()` 反向验证。任务内置 `sender_hello_png.inc`（69 B 1×1 红色 PNG，由 `tests/gen_png_fixture.py` 生成），以 `hello.png` / `public.png` 作为唯一文件，载荷为 CPIO 再包 stored dvzip。
- **mDNS 观察与查询**：`awdl_echo.c` 的 `observe_mdns_packet()` 在收到 mDNS 响应时调用 `airdrop_sender_observe_mdns()`（临界区保护 peer 表）；`echo_task` 在每个已同步 AWDL peer 的窗口内、发送本站 AirDrop 广告之后发出 37 B 的 `_airdrop._tcp.local` PTR 查询（`SENDER-MDNS-QUERY frame=… driver=…`，每 4 组记录一次日志）。注意查询依赖已观察到 AWDL 同步 peer，否则 `groups=0`，不会发出查询。
- **实验配置**：新增 `experiments/awdl_airdrop_sender/sdkconfig.defaults`（`BRIDGE_MODE_AWDL_ECHO=y`、`BRIDGE_AIRDROP_ADVERTISE=y`、`BRIDGE_AIRDROP_SENDER=y`、hostname `s3bridge`、port 8771、`BRIDGE_AIRDROP_NETIF=y`、`RANDOM_SERVICE_ID=y`、BT/COEX 关闭、MSS 1440、mbedTLS 收发缓冲 4096）。
- **mDNS 响应诊断**：`airdrop_sender_observe_mdns()` 在锁内合并响应并比较前后选择结果，仅当 peer 槽数量变化或首次出现/切换完整 peer 时记录 `SENDER-MDNS-RX peers=… complete=… instance=… records=…`，便于判断是 iPhone 未回复、mDNS 响应未被解析，还是记录尚不齐全。
- **验证**：主机测试 **15/15 通过**（新增 CPIO 构造与提取往返用例）。Sender 实验固件 ESP-IDF v6.1.1 零警告构建，加入诊断后镜像 **905,152 B**；默认 `awdl_airdrop_tls` 固件仍为零警告构建（888,560 B，Sender 代码未启用）。已把 Sender 实验固件烧录到 COM5 并采集启动日志 `logs/sender_boot_probe.log`：`SENDER started` 正常、堆稳定（约 161 KB，最低 159 KB）、无崩溃；在较早一次 20 s 采集中观察到 AWDL 同步 peer 时，日志出现 6 次 `SENDER-MDNS-QUERY frame=125 driver=ESP_OK`；其后两次采集（10 s 与带诊断版本的 25 s `logs/sender_boot_probe2.log`）均未观察到 AWDL peer（`groups=0`），因此没有查询或响应日志。**未观察到 `SENDER-MDNS-RX`、`SENDER-PEER`、`SENDER-TCP`、`SENDER-TLS` 或 `SENDER-RESULT`，iPhone 原生接收提示与文件送达均未验证。**下一次需在 iPhone 亮屏并打开 AirDrop 接收面板时采集。
- **边界**：Sender 目前是单次、单文件、小载荷（CPIO 512 B 缓冲）实验路径；未实现 iPhone 响应的多轮 mDNS 重查/单播追问、按实例定向查询、重试与流式大文件，也未处理 `SENDER-PEER` 后 `Ask` 被拒或超时的恢复；TLS 客户端为 Everyone 匿名实验 profile（不校验证书、不发送客户端证书），不是 Apple 身份。板卡当前保留 Sender 实验固件，iPhone 需亮屏并打开 AirDrop 接收面板后才可能回复 mDNS。

## 2026-12-21 · Sender 增加 mDNS Receiver 选择表与 mbedTLS 客户端传输（主机测试 15/15，固件构建通过）

- **mDNS Receiver 发现**：新增 `airdrop_sender_peer.c` / `include/airdrop_sender_peer.h`，消费 `airdrop_advert_parse_message()` 解析出的 mDNS 响应，把 PTR（`_airdrop._tcp` 实例）、SRV（host+port）、TXT（`flags=`）、AAAA（IPv6）记录跨消息归并到最多 4 个 peer 槽；`airdrop_sender_peer_select()` 仅在四类记录齐全且端口非 0 时返回完整 Receiver 端点；`airdrop_sender_format_ipv6_host()` 生成 HTTP Host 用的 `[xxxx:...:xxxx]` 形式。
- **mbedTLS 客户端传输**：新增 `airdrop_sender_tls.c` / `include/airdrop_sender_tls.h`，在已连接的 lwIP socket fd 上执行 mbedTLS TLS 1.2 客户端握手（Everyone 实验 profile：不发送客户端证书、`MBEDTLS_SSL_VERIFY_NONE` 不验证对端自签证书，与 espDrop/OpenDrop 匿名实验行为一致，不是 Apple 身份验证）；提供 `airdrop_sender_tls_transport()` 回调与 `airdrop_sender_tls_run_session()` 直接把已打开 TLS 客户端接入 `airdrop_sender_session_ask_upload()`。
- **验证**：新增 `tests/test_airdrop_sender_peer.c`，用 `airdrop_advert_build_announcement()` 生成真实 mDNS 响应（含 PTR/SRV/TXT/AAAA），验证完整端点重建（实例/host/port/flags/IPv6）、跨消息补齐 AAAA 前后选择行为与 IPv6 Host 格式化；主机测试 **15/15 通过**。ESP-IDF v6.1.1 默认固件零警告构建通过（`airdrop_sender_peer.c`、`airdrop_sender_tls.c` 均已编译；当前仍未被启动任务引用，镜像仍 888,560 B）。
- **边界**：尚未在 AWDL 上发送 Sender 的 mDNS 查询、建立到 iPhone 的 TCP 连接或启动发送任务；未实机验证。下一步为接入 AWDL 收发与启动配置。

## 2026-12-21 · 新增 Sender 会话驱动：抽象传输上的 Ask→Upload 闭环（主机 mock 测试 14/14）

- **模块**：新增 `airdrop_sender_session.c` / `include/airdrop_sender_session.h`，在调用方提供的字节流传输回调（`send`/`recv`）上执行 espDrop 实机验证的同连接流程：
  1. 生成 TransferID/SenderID，构造并发送 `POST /Ask`（头部 + binary plist body）；
  2. 读取 HTTP 响应（支持 `Content-Length` 与 `Transfer-Encoding: chunked` 响应体），要求 200 并用 `airdrop_sender_parse_ask_response()` 提取 `ReceiverPseudonym`/`ReceiverPushToken`；
  3. 用同一 TransferID 与 Ask 接受的 pseudonym/push-token 构造 `POST /Upload` 头，`TotalBytes = payload_bytes + 4`、`Content-Type: application/x-dvzip`、`Transfer-Encoding: chunked`；发送 chunk 头 + stored dvzip 4 B 头 + ODC CPIO payload + 终止块；
  4. 读取最终 HTTP 响应并返回是否 200。另提供 `airdrop_sender_session_discover()` 在独立连接上发送 `/Discover` 空 plist 并检查 200。
- **主机测试**：新增 `tests/test_airdrop_sender_session.c`，用脚本化 mock transport（每次 recv 仅 7 B，验证分片读取与 chunked 响应解码）覆盖：Ask 200 → 解析字段 → 同 TransferID 的 Upload 200；检查 Ask 捕获字节、Upload 头（Pseudonym/PushToken/TransferID/TotalBytes/chunked）与 stored dvzip 帧；以及 403 拒绝时不再发送 Upload。主机测试 **14/14 通过**。ESP-IDF v6.1.1 默认固件零警告编译（`airdrop_sender_session.c` 已编译，当前尚未被网络任务调用，镜像仍 888,560 B）。
- **边界**：会话驱动不打开 socket、不执行 TLS、不驱动 AWDL；下一步需提供 mbedTLS 客户端 transport、mDNS 浏览/选择与发送任务。未实机。

## 2026-12-21 · Sender 增加 `/Ask` 200 响应 binary plist 解析（提取 ReceiverPseudonym / ReceiverPushToken，主机测试 13/13）

- **背景**：espDrop 实机 `/Upload` 头需要 Ask 被接受后返回的 `ReceiverPseudonym` 与 `ReceiverPushToken`（以及同一 `TransferID`）；原 Sender 模块只做了关键字子串存在性检查，无法取得实际值。
- **实现**：在 `airdrop_sender.c` 新增有界 binary plist 解析器 `airdrop_sender_parse_ask_response()`（`bplist00` trailer/offset table/对象偏移校验，支持 ASCII `0x5x` 与 UTF-16BE `0x6x` 字符串、扩展长度），从顶层 dict 提取 `ReceiverComputerName`、`IDSSessionID`、`ReceiverPseudonym`、`ReceiverPushToken`，忽略未知键与非字符串值；结果结构 `airdrop_sender_ask_response_t` 提供 `has_receiver_pseudonym` / `has_receiver_push_token` 标志。新增 `tests/gen_sender_fixtures.py` 生成的真实 binary plist 夹具 `tests/sender_ask_response_fixture.inc`（含未知键与整数干扰项）。
- **验证**：`tests/test_airdrop_sender.c` 增加响应解析断言（四个字段值、未知键忽略、截断/错误 magic 返回 false）。主机测试 **13/13 通过**；ESP-IDF v6.1.1 默认固件零警告构建（`airdrop_sender.c` 已编译，当前仍未被发送任务引用，镜像 888,560 B）。
- **边界**：解析器只处理顶层字符串字段（与 espDrop 已实机验证的 Everyone 响应形状一致）；Sender 仍未接入 mDNS 浏览/选择、TLS 客户端、AWDL 发送任务与真实文件流，未实机。

## 2026-12-21 · Sender 方向纯 C 协议模块：binary plist `/Ask` 构造、请求头、chunked/dvzip 帧与状态机（主机测试 13/13）

- **模块**：新增 `airdrop_sender.c` / `include/airdrop_sender.h`（纯 C、无 I/O），按 espDrop 已实机验证的 Sender wire 形状实现：
  - `airdrop_sender_format_transfer_id()`：16 随机字节 → 大写 RFC 4122 v4 UUID；`airdrop_sender_format_sender_id()`：6 字节 → 12 位小写十六进制；
  - `airdrop_sender_build_discover_body()`：42 B 空 binary plist；`airdrop_sender_build_ask_body()`：自写 bounded binary plist 编码器生成 8 根键 `BundleID, ConvertMediaFormats, Files, SenderComputerName, SenderID, SenderModelName, TransferID{id}, TransferType{files:{}}`，`Files` 单项含 `ConvertMediaFormats, FileBomPath, FileIsDirectory, FileName, FileSize, FileType`；
  - `airdrop_sender_build_discover_head()` / `_ask_head()` / `_upload_head()`：HTTP/1.1 请求头，`/Upload` 使用 Ask 接受的 `SenderPseudonym`、`SenderPushToken` 与同一 `TransferID`，`Content-Type: application/x-dvzip`、`Transfer-Encoding: chunked`；
  - `airdrop_sender_frame_chunk()` / `_append_final_chunk()` / `_wrap_dvzip_stored()`：HTTP chunk 帧、终止块与 stored dvzip 包装；
  - `airdrop_sender_parse_http_status()` 与 `airdrop_sender_advance()`：状态 `IDLE→PEER_SELECTED→TLS_CONNECTED→DISCOVER_SENT→ASK_SENT→ACCEPTED→UPLOADING→COMPLETE`，支持错误/拒绝到 `FAILED`。
- **验证**：新增 `tests/test_airdrop_sender.c` 与 `tests/test_sender_plist.py`（用 Python `plistlib` 解析 C 编码器生成的 Ask plist 并逐字段比对），覆盖 UUID/SenderID 格式、Discover/Ask body、三种请求头、chunk 帧、stored dvzip 头、HTTP 状态解析与状态机转移；主机测试 **13/13 通过**。ESP-IDF v6.1.1 默认固件零警告构建（`airdrop_sender.c` 已编译，当前未被发送任务引用，镜像仍 888,560 B）。
- **边界**：Sender 目前只有报文构造与纯状态机；尚未实现 mDNS 浏览/选择 iPhone Receiver、TLS 客户端、AWDL 发送任务、Ask 响应 plist 解析（`ReceiverPseudonym`/`ReceiverPushToken` 提取）与真实文件流；未实机验证。Receiver `/Ask`、`/Upload` 也仍待实机。

## 2026-12-21 · Receiver `/Upload` 现代兼容路径实现（主机测试 11/11，固件构建通过，未实机）

- **纯 C 解码模块**：新增 `airdrop_upload.c` / `include/airdrop_upload.h`。`airdrop_dvzip_decode()` 支持 espDrop/luftlift 记录的 `[u32 BE header][payload]` 序列：高位 `0x80000000` 为 stored 块原样拷贝，否则为 zlib 流；目标端用 ESP32-S3 ROM `tinfl_decompress_mem_to_mem`（`esp_rom/include/miniz.h`，`TINFL_FLAG_PARSE_ZLIB_HEADER`）解压，主机测试注入公有领域 `tests/third_party/puff.c`（来自 zlib contrib）。`airdrop_cpio_extract()` 解析 76 B ODC 头（magic `070707`、mode/namesize/filesize ASCII 八进制），跳过 `.`/`..`/目录项及非普通文件，要求 `TRAILER!!!`，支持最多 4 个文件、名称 63 字符上限。`airdrop_upload_decode()` 按 `Content-Type` 分派 `application/x-dvzip`（忽略大小写与 `;` 参数）或 `application/x-cpio`。
- **TLS `/Upload` 集成**：`airdrop_tls.c` 在头部解析后识别 `POST /Upload HTTP/1.` 并转入 `serve_upload()`：仅允许 `x-dvzip`/`x-cpio`（否则 406）；检测 `Expect: 100-continue` 时先发送并 flush `HTTP/1.1 100 Continue`；新增流式 HTTP chunked 解码状态机（不把坏 chunk-size 当终止零块，支持 chunk extension 与 trailer），也支持 `Content-Length`；body 与解码后 CPIO 各用 64 KiB 堆缓冲（`TLS_UPLOAD_MAX_BODY_BYTES` / `TLS_UPLOAD_MAX_CPIO_BYTES`）；成功时记录 `AIRDROP-UPLOAD-BODY`、`AIRDROP-UPLOAD-FILE index/name/bytes` 并返回 `200 OK` 空 body，超限 413、坏载荷 400。当前只解码并记录元数据，**尚未写文件系统或转发 USB/浏览器**；无 RST 提前关闭路径，完整读取后才应答。
- **验证**：新增 `tests/test_airdrop_upload.c`、`tests/gen_upload_fixtures.py`、`tests/upload_fixtures.inc`（Python zlib 生成的真实压缩夹具）与 `tests/third_party/puff.c/.h`；覆盖单块 zlib dvzip、双块 zlib dvzip 拼接、stored 块、截断/损坏/超限、ODC CPIO 提取（含跳过 `.` 目录项）与 `Content-Type` 分派。主机测试 **11/11 通过**（`ctest` 新增 `airdrop_upload`）。ESP-IDF v6.1.1 默认 `awdl_airdrop_tls` 构建成功、零警告，镜像 **888,560 B**。均未烧录/实机验证；当前板卡仍为上次恢复的默认镜像。
- **边界**：Receiver 的 `/Ask` 与 `/Upload` 协议路径已有主机测试与构建验证，但未实机；`/Upload` 目前 64 KiB 有界缓冲，超过会被 413，后续需改为流式解压与流式转发；Sender 方向尚未实现。既有 TLS/Finished 时序瓶颈仍待解决。

## 2026-12-21 · 范围更新为双向 AirDrop；Receiver 新增 `/Ask` 200 响应（主机测试 10/10，待实机）

- **范围确认**：项目两个方向都需要：ESP32 作为 **Receiver** 接收 iPhone 发来的文件并经 USB 转发 Windows；ESP32 作为 **Sender** 向 iPhone 原生 AirDrop 发送文件。已把 [open-source-airdrop-research.md](docs/open-source-airdrop-research.md) 的“仅 Receiver 方向”结论改为双方向：Receiver 主参考 `luftlift`/`opendrop-patch`，Sender 主参考 espDrop；并新增 Receiver R1–R6 与 Sender S1–S6 里程碑及共享层规划。旧研究中的方向纠偏保留：espDrop 的实机提示是 iPhone 作为 Receiver 的提示，不能当成本项目 Receiver 方向的验收现象。
- **Receiver `/Ask`**：`airdrop_tls.c` 在 `serve_http()` 中新增 `POST /Ask HTTP/1.` 路由；沿用已有有界 `Content-Length`/chunked 请求体读取，完整读取后返回 HTTP 200、`Content-Type: application/x-apple-plist` 与新增 `ask_response.inc`（111 B binary plist：`ReceiverComputerName="s3bridge"`、`ReceiverModelName="ESP32-S3"`）。当前为无条件自动接受，只完成协议层响应；`/Upload` 仍返回 404，不写文件。`/Discover` 响应字段与 `application/octet-stream` 保持不变。
- **验证**：新增 `tests/test_ask_response.py` 用 Python `plistlib` 校验 111 B binary plist 字段；主机测试 **10/10 通过**。ESP-IDF v6.1.1 默认 `awdl_airdrop_tls` 构建成功、零警告，镜像 884,192 B。尚未烧录/实机验证 `/Ask` 响应；当前板卡仍为上一次恢复的默认 BATCH 镜像（实例 `fada89a748f6`）。后续按路线实现 `/Upload` 的 `Expect: 100-continue`、x-dvzip/x-cpio、dvzip/CPIO 解码与有界转发，并开始 Sender 方向报文/状态机。

## 2026-12-21 · 开源 AirDrop Receiver 对照研究：espDrop 实为 ESP32 Sender，luftlift 才是同方向 Receiver 参考

- **核实方式**：浅克隆并逐文件审计 `Krydix/espDrop`（HEAD `d80c714`，2026-08-25，唯一分支 `main`）、`ayourtch-llm/opendrop-rs`（`dccc798`，2026-06-27）、`seemoo-lab/opendrop`（`11fe7ba`，2026-08-17）、`SEEMOO-Lab/owl`（`0ee3263`，2026-10-12）；GitHub API 确认 OWL `archived: true`。四者均为 GPL 系列；本地克隆缓存于 `research/repos/` 并加入 `.gitignore`，未复制任何 GPL 源码进固件。
- **关键纠偏**：espDrop 的硬件证据是 **ESP32-S3 Sender → iPhone Receiver**：`docs/lab/2026-08-24-airdrop-ask.json` 记录 ESP32 发 `/Ask`（`hello.jpg`，712 B binary plist）后 iPhone 显示原生**接收**提示并由用户接受；`2026-08-24-airdrop-upload.json` 记录同一 TLS 连接/同一 TransferID 的 `/Upload`（x-dvzip、chunked、ODC cpio+zlib）HTTP 200，445 B JPEG 到达；`2026-08-25-airdrop-host-relay.json` 记录 53,359 B 真实 JPEG 经 ESP32 到 iPhone。espDrop 的 `docs/receive-flow.md`（iPhone→ESP32）只是目标设计，`docs/unknowns.md` 明确 opposite direction remains open，`airdrop_receiver_oracle.c` 只实现 TLS `/Discover` 响应，不含 `/Ask`/`/Upload`；TapDrop NFC 未硬件验证。因此不能用 espDrop 证明 ESP32 可作为 Receiver 接收 iPhone 文件，也不能把 iPhone 的“接收提示”当成本项目 Receiver 方向的验收现象。
- **同方向参考**：opendrop-rs 的 `luftlift` 是 Receiver；README 与 `opendrop-patch/README.md` 记录真实 iPhone（含 15 Pro Max iOS 18.6.2）→ Linux 的完整 Discover/Ask/Upload 接收，现代兼容点包括：`/Discover` 与 `/Ask` 的 chunked body（无 Content-Length）、`/Upload` 的 `application/x-dvzip`（旧版 x-cpio 兼容）、dvzip→ODC CPIO 解码与目录项过滤、`Expect: 100-continue` 先 flush 100 Continue、HTTP/1.1 keep-alive/多连接。luftlift Receiver 默认 mDNS flags `0x88`=136、端口 8771、临时自签证书且不验证客户端证书；`/Ask` 自动返回 200 binary plist `{ReceiverModelName, ReceiverComputerName}`（所有字段可缺省、不强制 TransferID）；`/Upload` 返回 200 空 body。当前 ESP32 的 flags=136、端口 8771、`/Discover` 三字段（ReceiverComputerName/ReceiverModelName/ReceiverMediaCapabilities）已与参考一致，无需继续调整 mDNS TXT；缺口是 `/Ask`、`/Upload`、dvzip/CPIO 解码、100-continue 与连接生命周期。
- **交叉验证**：OpenDrop（`server.py`）经典 Receiver 自动接受，但用 `Content-Length` 读 Discover/Ask、Upload 只支持 `application/x-cpio`，因此原版不兼容 iOS 18；OWL 仅 AWDL 链路层（选举/同步/信道），已归档不再维护，不能回答 Receiver 协议问题。完整对照、espDrop/luftlift 字段细节、角色纠正、里程碑 R1–R6 与 ESP32 最小改造路线见 [open-source-airdrop-research.md](docs/open-source-airdrop-research.md)。
- **边界**：本次为源码与实验记录审计，未在 Linux 上运行 opendrop-rs 的 Rust 测试，也未重新执行 iPhone 实机接收；不改变现有 M4 未通过、`/Ask`/`/Upload` 未实现的结论。下一步建议按 luftlift Receiver 行为先实现 `/Ask` 200，再实现 `Expect: 100-continue` + x-dvzip/x-cpio 的有界 `/Upload` 解码，同时继续在同步窗口内解决当前 TLS/Finished 时序瓶颈。

## 2026-12-21 · E6 窗口外立即发送 post-flight 帧的负结果：未被 iPhone 确认，Finished 必须留在同步窗口内

- **单变量 E6**：在 E5 最终版（`TLS_TRACE=y`、`QUIET_LOGS=y`、`NETIF_TX_SPLIT_FLIGHT=y`）基础上仅增加 `CONFIG_BRIDGE_AIRDROP_NETIF_TX_IMMEDIATE_AFTER_FLIGHT=y`，新增配置片段 `experiments/awdl_airdrop_tls/sdkconfig.fast_after_split_quiet_batch`，镜像 `awdl_airdrop_tls_fast_after_split` 888,672 B，零警告构建。初始 ServerHello/Certificate 与 SKE/ServerHelloDone 仍按 E5 分窗；初始 SKE/SHD 发出后，后续 TCP ACK、CCS、Finished、应用数据由 `awdl_netif.c` 的 `fast_post_flight_transmit()` 在 lwIP 发送路径直接提交，不再等待下一同步窗口。SYN/SYN-ACK 与未加密 server flight 仍走 BATCH 队列；`flight_seen` 重传识别、500ms 跨周期保持、mDNS/MIF/TLS 内容均不变。
- **run23（`m4b_run23_e6_fast_after_split_live.log`）**：启动确认 `mode=batch`、随机实例 `4c69893a7416`、目标 iPhone 在 +1.292 s 出现（RSSI −34 dBm）。240 s 内 8 次连接：**1 次 `TLS_UP`（connection 6）、0 次 HTTP 请求、0 次完整 `status=0`**；其余 7 次失败（含 3 次 `-26624`）。握手期 `awdl_netif` 处于 WARN，故 0 条可见 `AWDL-NETIF-TX-FAST` INFO 日志，但 trace 记录了快速提交。
- **connection 6 关键时序**：ClientKeyExchange RX 89.508904 s；服务端 89.660797 s 入队 CCS（TLS 0x14 len 6）、89.665711 s 入队 Finished（TLS 0x16 len 45），`ENQ arg=0` 后分别于 89.660938 s / 89.665855 s 立即 `TX_PRE` 提交，确实绕过了下一同步窗口（`win` 仍为上一窗口 90.540386 s）；`TLS_UP t=89.666997 s`。但客户端随后没有对 CCS/Finished 的 ACK，91.580750 s 发来 RST+ACK（flags 0x14，ack=4171499184，仅覆盖到 SKE/SHD 末尾，不含 seq 4171499184 起的 CCS/Finished），`TLS_END t=91.589242 s arg=-80`。
- **connection 2/7**：SKE/SHD 分窗发送后客户端 ACK 到 SHD（conn2 14.721446/14.736661 s；conn7 95.824181/95.833196 s），但未发送 ClientKeyExchange，约 1.03–1.04 s 后 RST/超时；两例没有触发 fast-path TX。说明即使初始 flight 分窗被确认，客户端仍可能不发 CKE 或丢失 CKE，握手稳定性还有客户端/上行丢包因素。
- **判定**：**在下一个同步 channel-6 窗口之外立即提交的 post-flight 帧未被 iPhone 接收/确认**；E6 不能降低 Finished 等待，反而可能造成无效发送。后续方案必须保持在同步窗口内，或设法缩短 ClientKeyExchange 后到下一窗口的等待（例如调整 CKE 落入窗口的时点/提前有效 ACK，但需评估窗口尾丢帧风险）；不再采用窗口外立即发送。
- **验证与恢复**：主机测试仍 9/9 通过；默认/E1/E2/E5/E6 全部零警告构建（默认 883,824 B、E1 886,928 B、E2 887,024 B、E5 当前源码 888,064 B；run22 使用的 E5 镜像为 888,032 B；E6 888,672 B）。实验结束后已恢复默认 `awdl_airdrop_tls` 到 COM5，启动确认 `mode=batch`、随机实例 `fada89a748f6`、TLS 监听就绪（`logs/default_restore_probe_e6.log`）。详细时序与限制更新于 [m4b-tls-timing-experiment.md](docs/m4b-tls-timing-experiment.md)。E3（2 ms 零 tick 延迟）与 E4（GATED 忙等）仍未实现/未测试；M4-C/H3、完整 `/Discover` 200 响应接受、Apple 身份验证、`/Ask`、`/Upload`、文件接收与 M5–M7 仍未通过。

## 2026-12-21 · 单变量时序实验取得有效轮：ServerHello 未丢窗，日志阻塞与同窗打包两因素，分窗后暴露握手后 Finished 第二瓶颈

- **E1 基线 `awdl_airdrop_tls_trace_batch`（run17，`m4b_run17_e1_trace_batch_live.log`）**：启动 `mode=batch`、随机实例 `2a74811c0d9a`；目标 iPhone `ea:93:60:95:eb:b3` 在 +1.406 s 被选中（RSSI −15 dBm）。180 s 内 20 条 `AWDL-MDNS-Q`、5 个 mDNS 应答、171 条 `AWDL-TCP-RX`、18 个 `AIRDROP-TLS-RESULT`（16 个 `-80`、2 个 `-26624`）、**0 次 TLS 完成、0 次 HTTP**。共享 trace 环在并发连接下于 connection 7/16 溢出（dropped=132/118）；按结果端口过滤后，connection 4/5/6 具备完整 ClientHello→INJECT→ServerHello ENQ→WIN_READY→四帧 TX→ACK 证据。
- **E1 关键结论**：三例 ServerHello `TX_PRE` 偏移分别为 **12.119 / 1.437 / 12.626 ms**，均在 65.536 ms EAW 槽（guard 后可用终点约 61.536 ms）内，驱动均 `ESP_OK`；入队后等待约 0.85–1.02 s 到下一同步窗口是 BATCH 正常等待，**不是 ServerHello 错过窗口**。但同窗四帧 SH→Cert、Cert→SKE、SKE→SHD 间隔约 **10.3–10.8 ms**，四帧总跨度 35.1–46.9 ms，与 115200 UART 逐帧同步 `AWDL-NETIF-TX` 日志的耗时量级一致；客户端最多只 ACK 到 ServerHello（connection 5 纯 ACK 7.997 ms），从未确认 Certificate 之后的数据，TLS 全部失败。
- **E2 静默日志单变量 `awdl_airdrop_tls_quiet_batch`（run18/run19）**：相对 E1 只开 `CONFIG_BRIDGE_AIRDROP_HANDSHAKE_QUIET_LOGS=y`。run18（实例 `4f3989b12a73`）7 次连接中 **connection 3 TLS 1.2 握手成功**并解出 `POST /Discover HTTP/1.1`、`User-Agent: AirDrop/1.0`、chunked body 3918 B，`TLS_END http_status=0 notify=0`、`RESULT tls=1 status=0`，其余 6 次失败；run19 续采 4 次新连接全部 `-80`。E2 合计 **1/11 成功**。静默后相邻帧间隔降至约 **28–34 µs**（驱动调用约 123–130 µs），但干净失败连接（run18 conn1/4、run19 conn12/14/15）仍把 SH+Cert+SKE+SHD 四帧放在同一 AWDL 窗口：客户端只 ACK 到 ServerHello 或 ServerHello+Certificate，随后无有效 ACK/RST；唯一成功的 run18 conn3 原始日志显示 SH/Cert 在约 87.247 s 窗口、SKE/SHD 在下一窗口 88.081655 s 发出，客户端约 20.6/21.0 ms 后分别纯 ACK，随后握手完成。结论：日志是显著放大帧间隔的因素，但不是唯一决定因素；**整段未加密 flight 是否同窗打包**是更强相关因素。
- **E5 分窗单变量（`awdl_airdrop_tls_split_quiet_batch`，相对 E2 只增 `CONFIG_BRIDGE_AIRDROP_NETIF_TX_SPLIT_FLIGHT=y`）**：`awdl_netif_flush_tx()` 对未加密服务端握手帧（ServerHello/Certificate/ServerKeyExchange/ServerHelloDone）每个 BATCH 窗口最多首次发送 2 帧；用 `flight_seen[32]` 识别已发送过的 `(dst_port, seq, handshake_type)`，重传不占额度；并用 500 ms `flight_hold_until_us` 防止同一物理时隙内约 6 ms 后重算出的第二个“窗口”提前放行余下帧。最终镜像 888,032 B，零警告构建。
- **E5 迭代与结果**：run20 初版（887,616 B）13 次连接中 2 次 `TLS_UP` 但 HTTP 均 `-80`，原因是重传 SH/Cert 再次占额度、饿死后续 CCS/Finished；run21 加入重传识别（887,968 B）后 6 次连接 1 次 `TLS_UP`、仍无 HTTP，trace 显示 6 ms 重算窗口使 SKE/SHD 仍紧跟 SH/Cert，初次发送未被 ACK，约 3.14 s 后重传才被确认。run22 最终版（含 500 ms 跨周期保持，`m4b_run22_e5_split_hold_live.log`）14 次连接：**4 次 `TLS_UP`（conn1/2/3/7）、2 次解出 `/Discover` 请求（conn1/7）、1 次完整 `status=0`（conn1）**；conn7 `http_status=-80 notify=-78`，conn2/3 握手完成但未收到 HTTP 请求；其余 10 次 TLS 未完成（含末尾 3 次 `-26624`）。run22 conn1：SH/Cert 在 `win=3.514583 s`（SH 偏移 1.013 ms），SKE/SHD 在下一周期 `win=4.566792 s`（相隔约 1.052 s）；客户端 4.616732/4.620489 s ACK、4.621512 s 发 ClientKeyExchange；服务端 4.770–4.776 s 入队 CCS/Finished，`TLS_UP t=4.776544 s`；下一周期 5.615368 s 发出，客户端 5.646772/5.648723 s ACK、5.652159 s 起发 TLS 应用数据，服务端解出 4029 B wire / 3918 B body，`TLS_END t=5.687238 s arg=0`。
- **第二瓶颈定位**：run22 conn2 在 ClientKeyExchange 10.874230 s 后，服务端 11.015504/11.018601 s 才入队 CCS/Finished、`TLS_UP t=11.019053 s`，下一周期 11.911864 s 才发出；客户端 `TLS_END t=11.939686 s arg=-80`，距 ClientKeyExchange 约 1.065 s、距 Finished 提交约 28 ms，无有效 ACK。即：服务端生成 CCS/Finished 需约 140–146 ms，再等下一个 channel-6 周期约 0.86–1.04 s，而 iPhone 对 ClientKeyExchange 的等待/重传约 1 s，Finished 处于临界或超时，导致 `TLS_UP` 后仍常被 RST、`/Discover` 不稳定。conn1 成功时 ClientKeyExchange→Finished 提交约 0.994 s，属临界内成功；conn2/3/7 越过边界失败。E3（2 ms 零 tick 延迟）与 E4（GATED 忙等）仍未实现/未测试。
- **工具/文档**：增强 `tools/analyze_m4b_trace.py`，按 `AIRDROP-TLS-RESULT ... port=` 过滤共享 trace 环中的并发事件，并汇总每个握手段的 ACK 覆盖与 flight 窗口分布；[m4b-tls-timing-experiment.md](docs/m4b-tls-timing-experiment.md) 增补第 8 节完整结果与采集限制（共享环并发溢出、quiet 活动标志全局导致并发时短暂恢复日志、无空口抓包）。
- **验证与恢复**：主机测试仍 **9/9 通过**；默认 `awdl_airdrop_tls` 883,824 B、E1 886,928 B、E2 887,024 B、E5 最终版 888,032 B 均零警告构建。实验结束后已重新烧录默认 `awdl_airdrop_tls` 到 COM5，启动确认 `mode=batch`、随机实例 `5062afa140fb`、TLS 监听就绪（`logs/default_restore_probe.log`）。原始日志保留在工作区 `logs/`（被 `*.log` 忽略）。M4-C/H3、完整 `/Discover` 200 响应被 iPhone 接受、Apple 身份验证、`/Ask`、`/Upload`、文件接收与 M5–M7 仍未通过；E5 仅将完整 `status=0` 做到 1/14，不能宣布稳定闭环。

## 2026-12-21 · 新增 M4-B 握手时序取证与握手期静默日志单变量构建（E1 仅无效轮，未实机验证）

- **背景**：当前 BATCH `0xd7c70` 与 IMMEDIATE `0xd7c80` 有效轮均未完成 TLS；审计确认 FreeRTOS 为 100 Hz、控制台 UART 115200、默认 INFO，BATCH 在窗口内逐帧 `esp_wifi_80211_tx()` 后同步打印 `AWDL-NETIF-TX`，Wi-Fi RX 回调同步打印 `AWDL-TCP-RX`，而 `pdMS_TO_TICKS(2)` 在 100 Hz 下为 0。为把“ServerHello 是否在 AWDL 窗口内发出”的猜测变成时序证据，先只做低开销取证与日志静默两个单变量配置，不改 mDNS、MIF、TLS 协议内容或发送调度算法。
- **时序取证**：新增 [awdl_tls_trace.c](firmware/components/awdl_research/awdl_tls_trace.c) / [awdl_tls_trace.h](firmware/components/awdl_research/include/awdl_tls_trace.h)，以 160 条有界 RAM 环形缓冲记录入站 TCP（含 ClientHello 与 ACK）、lwIP 注入、`driver_transmit()` 入队、`esp_wifi_80211_tx()` 调用前后、AWDL 窗口计划/实际开始/批量结束、TLS 握手完成/结果；连接结束后才在 `AIRDROP-TLS-RESULT` 之后统一输出 `TLS-TRACE-*`，避免取证日志在握手过程中占用 UART。`TX_PRE/POST` 只证明提交给驱动的时刻与返回值，不是空口抓包。
- **单变量开关**：`Kconfig.projbuild` 新增 `BRIDGE_AIRDROP_TLS_TRACE`（默认 n）与 `BRIDGE_AIRDROP_HANDSHAKE_QUIET_LOGS`（默认 n，依赖前者）。quiet 开启时，从入站 TCP 到广告端口起至 TLS 握手完成/失败止，临时把 `awdl_echo`、`awdl_netif`、`wifi_manager`、`bridge` 日志级别提到 WARN，随后恢复 INFO；`airdrop_tls` 与 `awdl_tls_trace` 保持可见。新增 `experiments/awdl_airdrop_tls/sdkconfig.trace_batch`（E1）与 `sdkconfig.quiet_batch`（E2），E2 相对 E1 只多开 quiet 开关，两者均为 BATCH。
- **验证**：新增 [test_awdl_tls_trace.c](tests/test_awdl_tls_trace.c)，覆盖 TCP/TLS 解析、异常帧、事件字段、握手活动期、环形缓冲上限与负数状态格式；主机测试 **9/9 通过**。ESP-IDF v6.1.1 下三套固件零警告构建：默认 `awdl_airdrop_tls`（trace 关闭）883,824 B，与 `0xd7c70` 同大小；E1 `awdl_airdrop_tls_trace_batch` 886,928 B；E2 `awdl_airdrop_tls_quiet_batch` 887,024 B。新增 [m4b-tls-timing-experiment.md](docs/m4b-tls-timing-experiment.md) 固化事件定义、四时间点判定标准与单变量矩阵；新增 `tools/capture_m4b.py`、`tools/analyze_m4b_trace.py` 采集/汇总工具。
- **实机边界**：E1 已烧录 COM5，启动确认 `mode=batch`、随机实例 `754b599255b7`、TLS 监听就绪；`m4b_run15_e1_trace_batch_live.log` 75 秒内只出现非目标 AWDL 对端 `0a:ab:21:39:ee:a3`（RSSI −68 dBm），0 条 mDNS 查询/应答、0 条 `AWDL-TCP-RX`、0 个 `TLS-TRACE` 块、0 次 TLS/HTTP，判为**无效轮**，不计入成功率。E2 尚未烧录；当前板卡运行 E1。M4-C/H3、完整 Discover 200 响应闭环、Apple 身份验证、`/Ask`、`/Upload`、文件接收与 M5–M7 均未通过；需要目标 iPhone `ea:93:60:95:eb:b3` 进入 AWDL/AirDrop 面板后先取得 E1 有效轮，再按单变量顺序测试 E2。

## 2026-12-21 · 当前默认 BATCH 0xd7c70 与 IMMEDIATE 0xd7c80 有效实机复验均未完成 TLS、未出现 UI

- **默认 BATCH 当前构建 0xd7c70**：烧录 COM5 后启动日志确认 `AWDL-NETIF-TX-MODE mode=batch`（`m4b_run9_batch_boot.log`，随机实例 `3776e3425430`）。首轮 `m4b_run10_batch_live.log` 只出现其他 AWDL 对端、0 个 Echo Reply/0 mDNS 应答/0 SYN，未检测到目标 iPhone，判为**无效轮次**（服务随机实例 `f7677ca877d9`）。
- **BATCH 有效轮 `m4b_run11_batch_live.log`**（随机实例 `46ca7ec784ba`）：目标 iPhone `ea:93:60:95:eb:b3` 在 +8.944 s 被选为 peer（RSSI −31 dBm）；15 条 `AWDL-MDNS-Q`、5 个 `AWDL-MDNS-REPLY` 均 `ESP_OK`、59 条 `AWDL-TCP-RX`（12 个 SYN 相关记录）、80 条 `AWDL-NETIF-TX` 为 `ESP_OK`；但 **0 次 `AIRDROP-TLS-CONNECTED`、0 次 HTTP**，9 个连接均 `AIRDROP-TLS-RESULT tls=0`（8 个 status `-80`、1 个 `-26624`）。用户确认本轮**没有看到 `s3bridge`**。
- **IMMEDIATE 对照 `0xd7c80`**：启动日志 `AWDL-NETIF-TX-MODE mode=immediate`（`m4b_run12_immediate_boot.log`，随机实例 `b5b318e8f6b3`）。有效 live 轮 `m4b_run13_immediate_live.log`（随机实例 `87c5221a54f7`）：目标 iPhone 在 +8.944 s 出现（RSSI −34 dBm）、13 条 mDNS-Q、5 个 mDNS 应答 `ESP_OK`、26 条 `AWDL-TCP-RX`（4 个 SYN 相关记录）、31 个可见 TX `ESP_OK`（另 1 条为串口截断/交织的日志行）；仍为 **0 次 `AIRDROP-TLS-CONNECTED`、0 次 HTTP**，2 个连接 `tls=0`（status `-80`、`-26624`），用户确认**没有看到 `s3bridge`**。GATED 暂无本轮匹配重测；历史 run7（`56e86c1a048b`，含 chunked 解码的门控变体）同为 0 TLS/HTTP、未显示。
- **结论与恢复**：在当前真实目标 iPhone 的有效轮次中，默认 BATCH 与 IMMEDIATE 均未完成 TLS，也没有 UI 展示；此前较早实验变体的两次 UI 观察仍不可重复。不能将早期一次阳性视为当前源码通过；M4-C/H3 与 M4 仍未通过。对照后已重新烧录默认 BATCH `0xd7c70` 到 COM5，启动确认 `mode=batch`（`m4b_run14_restore_batch_boot.log`，随机实例 `ca3a322f32f5`）。下一步优先分析 TLS 握手在 AWDL 窗口/重传/日志下的时序失败并做 GATED 匹配对照，之后才进入 M5 前置研究。

## 2026-12-18 · 将 M4-B 发送调度保留为三种可切换实验模式（三种构建通过；默认镜像 0xd7c70 尚未烧录）

- **背景**：第二轮→第三轮只增加随机实例，第三轮→最终轮改回同步窗口批量发送；最终轮之后又尝试过门控发送再回退批量发送。为支持后续单变量复验，把这些调度保留为编译期可切换模式，而不是每次重新手改源码。
- **Kconfig**：在 [Kconfig.projbuild](firmware/main/Kconfig.projbuild) 新增 `choice BRIDGE_AIRDROP_NETIF_TX_MODE`，默认 `BRIDGE_AIRDROP_NETIF_TX_BATCH`；`BRIDGE_AIRDROP_NETIF_TX_IMMEDIATE` 对应第二轮/第三轮的独立高优先级 `tx_task` 立即发送；`BRIDGE_AIRDROP_NETIF_TX_GATED` 对应第六/第七轮的同步窗口内 250 ms 门控即时发送。`TCP_NODELAY`、随机实例、chunked 解码与响应内容均不随模式变化；`awdl_echo.c` 仅在 BATCH/GATED 模式下调用相应窗口入口，IMMEDIATE 模式无需窗口调用。
- **实现**：[awdl_netif.c](firmware/components/awdl_research/awdl_netif.c) 将组帧/提交/日志提取为共享 `submit_frame()`；BATCH 仍由 `awdl_netif_flush_tx()` 在 echo 同步窗口批量发送，IMMEDIATE/GATED 使用独立 TX 任务及 netif 私有序号；GATED 增加 `awdl_netif_open_window()` 并由 echo 任务打开 250 ms 窗口。启动日志新增 `AWDL-NETIF-TX-MODE mode=batch|immediate|gated`，便于后续日志归属。
- **验证**：ESP-IDF v6.1.1 下三种模式均构建成功且本项目源代码无编译警告：默认 BATCH `0xd7c70`（883,824 B，应用分区余 56%）、IMMEDIATE `0xd7c80`（883,840 B）、GATED `0xd7ce0`（883,936 B）；三个独立构建目录的 `sdkconfig` 分别只启用对应模式。主机测试仍为 **8/8 通过**（本次未改协议模块）。
- **边界**：三种模式的新镜像**均未烧录、未做实机验证**；板子上次运行的仍是 `0xd7ae0`。M4-C/H3、完整 Discover 200 响应闭环、Apple 身份验证、`/Ask`、`/Upload`、文件接收与 M5 均未完成，M4 尚未按当前源码通过验收。

## 2026-12-18 · 提取 chunked 解码为纯 C 模块并新增主机测试（8/8 通过；当时构建镜像 0xd7c20 尚未烧录）

- 将 HTTP `Transfer-Encoding` 解析与有界 chunked 请求体解码从 `airdrop_tls.c` 提取到独立的 [airdrop_http.c](firmware/components/airdrop_protocol/airdrop_http.c) / [airdrop_http.h](firmware/components/airdrop_protocol/include/airdrop_http.h)；TLS 任务调用相同语义的纯 C 接口，仍为 8 KiB 上限、读至终止零块（及可选 trailer）后才返回 COMPLETE，并在 `POST /Discover` 完成请求体后才发送匿名 200。头检测改为按逗号分隔 token 精确匹配 `chunked`（不区分大小写），避免把 `notchunked` 等误判为 chunked；协议路径与响应内容未变。
- 新增 [test_airdrop_http.c](tests/test_airdrop_http.c) 并接入 [tests/CMakeLists.txt](tests/CMakeLists.txt)，覆盖大小写/多值头、多块、十六进制大小写、chunk extension、trailer、嵌入 NUL、逐前缀增量解析、输出容量上限、8192 B 最大解码体、溢出/截断/错误分隔符等。主机测试 **8/8 通过**（原有 7 项 + `airdrop_http`）；ESP-IDF v6.1.1 `awdl_airdrop_tls` 增量构建成功，镜像 `0xd7c20`（883,744 B，应用分区余 57%），本组件无编译警告。
- **边界**：新镜像仅完成主机测试与交叉编译，**尚未烧录、未做实机验证**；上次实机轮次/启动检查使用的镜像仍为 `0xd7ae0`。此前 UI、TLS/Discover 与完整响应闭环的观察及限制全部不变；M4-C/H3 与 M4 仍未按当前源码通过验收，M5 文件接收尚未开始。

## 2026-12-18 · UI 仅在第二轮与最终轮采集时被用户观察到；第三轮（新实例）及最终轮之后均未再出现，当前最终固件待复验

- **用户观察（含最新更正）**：用户此前确认“M4-B 第二轮验证”和“M4-B 最终轮采集”时 iPhone 原生 AirDrop UI 出现过 `s3bridge`；最新补充“M4-B 第三轮（新实例）”没有出现，最终轮采集之后的各轮也没有再出现。因此现有 UI 观察是间歇性、非可重复的，不能宣布当前代码仍能显示或 M4 已按当前固件通过；M4-C/H3 与 M4 验收仍待当前最终固件复验。
- **第二轮验证 → `m4b_run2_fast.log`**：在首轮基础上改为“低延迟直发 + `TCP_NODELAY`”：`awdl_netif` 用独立高优先级 `tx_task` 立即发送（不再等同步窗口），`awdl_echo` 更早把 TCP 段交给 lwIP，`airdrop_tls` 在接受套接字设置 `TCP_NODELAY`。固定实例 `f85b1b920e78`，2/2 mDNS 应答、93 个 Echo Reply，但本轮 **0 次 `AIRDROP-TLS-CONNECTED`、0 次 HTTP**，仅 1 个旧源端口 57477 的 flags `0x19` 段；用户观察到 `s3bridge`。首轮（同一固定实例）曾完成 2 次 TLS 握手，因此第二轮 UI 可能与先前会话/缓存或 mDNS 有关，不能归因于本轮新完成的 TLS/Discover 响应。
- **第二轮 → 第三轮（新实例，`m4b_run3_fast.log`）只增加随机实例**：新增 Kconfig `BRIDGE_AIRDROP_RANDOM_SERVICE_ID`（默认 n）；`awdl_echo` 启用后用 `esp_random()` 生成 6 个非全零字节并映射为 12 位十六进制实例 ID，未启用仍由 STA MAC 派生；IPv6 链路本地地址、主机 `s3bridge.local`、端口 8771、flags 136 不变；`experiments/awdl_airdrop_tls/sdkconfig.defaults` 打开该项，因此 build3 全量重编（1083 步）。**此区间未改 TX 调度、TCP/TLS/HTTP 逻辑**，第三轮仍用低延迟直发 + `TCP_NODELAY`。第三轮随机实例 `6f84bd175743`：仅 1 次匹配 mDNS PTR 应答（+43.244 s），但首个 SYN 在 +2.264 s 已到达，说明 iPhone 很可能复用了此前缓存的 host/IP/端口；共 34 个 SYN、143 个 `AWDL-NETIF-TX` 均 `ESP_OK`，但 0 次 `AIRDROP-TLS-CONNECTED`、0 次 HTTP，27 个发往 iPhone 的 flags `0x14` RST，多个 `AIRDROP-TLS-RESULT tls=0`（如 status `-26624`、`-80`）。**用户确认本轮原生 UI 没有出现 `s3bridge`**；仅随机实例并未保证重新解析或展示。
- **第三轮 → 最终轮采集（`m4b_run4_scheduled.log`）改回同步窗口批量发送**：移除 `awdl_netif_tx` 立即发送任务，恢复 `awdl_netif_flush_tx(self_mac, &wifi_sequence, &awdl_sequence, 10)` 并在 `awdl_echo` 的 `wait_until_us(scheduled)` 之后、对端 channel-6 窗口开始时一次批量发出（最多 10 帧），与 Echo 共用 Wi-Fi/AWDL 序号；删除 netif 私有序号。`TCP_NODELAY` 与随机实例保留；chunked 解码器此时尚未加入。最终轮随机实例 `f04bf69356c7`：6/6 mDNS 应答、71 个 Echo Reply、24/24 TX `ESP_OK`；+47.654 s `AIRDROP-TLS-CONNECTED`（TLS 1.2），+48.624 s 解出 `POST /Discover HTTP/1.1`（`Transfer-Encoding: chunked`）。旧版收到 99 B 头即提前发 200 并关闭，随后入站数据未读导致本机 RST；用户在该轮采集时观察到 `s3bridge`。这是唯一同时有完整 TLS/Discover 与 UI 观察的轮次，但只是单次样本，窗口对齐可能是握手完成的原因，不能证明展示因果。
- **最终轮之后（run5–run8）未再出现**：run4 后先给 `airdrop_tls` 加入有界 chunked 解码器（8 KiB，读至终止零块后才发 200；run5 `39df387a632e`），随后 run6/7 实验“同步窗口内 250 ms 门控即时发送”任务（run6 `b88be10e060a`，run7 `56e86c1a048b`），最后回退为同步窗口批量发送作为当前 HEAD 最终固件（run8 `57792bbfdd9e` 仅启动检查、无手机活动）。run5 为 5 次 mDNS 应答、41 个 TX，0 次 TLS/HTTP；run6 为 7 个 TX，0 次 TLS/HTTP；run7 为 1 次 mDNS 应答、45 个 SYN、93 个 TX、18 个 RST，0 次 TLS/HTTP；run8 无活动。**用户确认最终轮采集之后各轮也未再出现 `s3bridge`**。run5 从未到达 `AIRDROP-TLS-CONNECTED`/`/Discover`，新 chunked 响应路径未执行，故后续未显示不能归因于 chunked 解码器或 200 响应；更直接的观察是完整 TLS 握手不再稳定完成，AWDL 窗口时序/缓存仍是主要嫌疑。
- **当前边界（该条目记录时）**：当时 HEAD（`047a5ca` 文档提交之上，固件代码来自 `f41334c`）为“同步窗口批量发送 + `TCP_NODELAY` + 随机实例 + chunked 解码器”，镜像 `0xd7ae0` / 883,424 B；`m4b_run8_final.log` 只验证启动，没有 TLS/Discover/UI 确认。后续提取模块后的构建状态见顶部条目。原生 UI 列出 S3 不证明完整 `/Discover` 200 响应被接受、Apple 身份验证或文件接收；两次正面观察也不足以断言证书/响应的必要性或充分性，且已被第三轮与后续阴性结果证明不可重复。M5 文件接收尚未开始。更新 README、项目计划书、验证矩阵、协议研究与实验日志。

## 2026-12-18 · M4-B 实验接收端：AWDL TCP/TLS 1.2 与入站 `/Discover` 请求打通

- 新增 `awdl_netif`：在 `awdl_research` 内建立独立 Ethernet 形态 ESP-NETIF，把 lwIP IPv6/TCP 出站帧封入 AWDL，把目的为本机链路本地地址的入站 TCP 帧转交 lwIP；RX 任务按源 IPv6/源 MAC 写入 lwIP NDP 邻居缓存；`awdl_echo` 在同步 channel-6 窗口批量发送 lwIP 队列。新增 `awdl_build_data_from_ethernet` 与主机回环测试，全部 7 项主机测试通过。
- 新增 `airdrop_protocol` 实验组件与 `awdl_airdrop_tls` 配置：8771 端口 IPv6/TCP 监听、mbedTLS 4.1.1 单连接 TLS 1.2 服务端、公开自签 RSA-2048 实验证书/私钥（CN=`s3bridge-lab-invalid`，非 Apple 身份）、匿名 158 B binary plist `/Discover` 响应；仅允许匿名 `/Discover`，`/Ask` 与 `/Upload` 返回 404/不实现。关闭 BLE 释放 RAM；每次启动随机 12 位 DNS-SD 实例 ID；`CONFIG_BRIDGE_AWDL_ECHO_GROUPS=0` 保持窗口任务常驻。
- **实机打通 TCP 与 TLS 1.2**：`m4b_run1_tls.log` 记录两次完整 `AIRDROP-TLS-CONNECTED`（`TLSv1.2 / TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384`，`peer_cert_bytes=0`），但服务器最后一段 TLS 记录发送过慢，iPhone 随后 RST，未发出 HTTP。改为同步窗口批量发送、`TCP_NODELAY` 与随机实例后，`m4b_run4_scheduled.log` 在连接源端口 62780 上于服务器时钟 +47.654 s 完成 TLS 1.2，并在 +48.624 s 解出 `POST /Discover HTTP/1.1`、`User-Agent: AirDrop/1.0`、`Connection: close`、`Transfer-Encoding: chunked`。
- **尚未闭环**：产生上述证据的固件尚未读取 chunked 请求体即提前发送 200 并关闭，最终本地 RST，iPhone 是否接受响应未知。随后已实现有界 chunked 解码器（8 KiB 解码体，读至零块后再应答）并编译入最终固件（0xd7ae0 / 883,424 B，分区余 57%），但后续轮次因 AWDL 对端窗口与 RSA 运算时序错位未再次完成 TLS 握手，最终响应处理未取得实机闭环证据。自签证书可让 iPhone 完成 TLS 并发出 `/Discover`，不等于 Apple 身份验证或文件协议成功；截至该条目记录时 UI 尚未确认，后续两次用户 UI 观察见顶部条目（均对应较早实验固件变体，当前最终固件仍待 UI 复验）。M4 尚未按当前最终固件通过，`/Ask`、`/Upload` 或文件接收未通过。

## 2026-12-18 · M4-A 实机确认服务发现被接受，断点定位到 TCP 监听

- 完善独立实现的 mDNS 发现层：完整解析问题与 PTR/SRV/TXT/AAAA 记录、压缩名与已知答案；按查询类型定向应答（PTR/SRV/TXT/AAAA/ANY 掩码），支持标准组播/QU 应答和 RFC 6762 旧式单播事务 ID、问题回显与 TTL 上限；修复旧实现会丢弃最小 37 字节 `_airdrop._tcp.local` PTR 查询（IPv6/UDP 负载 45 字节）的阈值错误。
- `awdl_airdrop_ble` 增加 `AWDL-MDNS-RX/Q/RR/QUERY/REPLY` 与 `AWDL-TCP-RX` 分层日志及汇总；发现实验改为 500 组窗口，查询队列 4 深度，并保留 BLE Continuity 广播。全部 7 项主机测试通过，固件在 ESP-IDF v6.1.1 下零告警构建，镜像 1,037,232 字节，应用分区剩余 49%，COM5 烧录哈希校验通过。
- **实机确认 H1/M4-A 服务发现接受性**：iPhone `ea:93:60:95:eb:b3` 在 mDNS 查询的 Known-Answer 中回传本机 `f85b1b920e78._airdrop._tcp.local` PTR（TTL 120），主动查询本机实例的 TXT，并在前一轮查询本机实例的 SRV 与 `s3bridge.local` AAAA。说明 iPhone 不仅收到，而且解析、缓存并继续解析了 S3 的 DNS-SD 记录；不再是“仅驱动返回成功”或“对端是否接受未知”。
- **实机定位 M4-B 断点**：iPhone 向 S3 链路本地地址的 TCP 端口 8771 发起 46 个 SYN（来自 13 个源端口，含重试），当前固件没有 AWDL 上的 TCP 监听，因此无 SYN-ACK、无 TLS、无 `/Discover`。原生 AirDrop 面板仍未列出 S3，M4 未通过；下一步在 AWDL 上实现真实 TCP 监听和带自签实验证书的 TLS/Discover 接收端，不将 TLS 连通或 HTTP 200 等同于 Apple 身份验证或原生 UI 通过。

## 2026-12-18 · 修正 M4 诊断口径并拆分分层验证假设

- 正式修正表述：不是 AirDrop 协议通信已成功而 UI 不显示；当前是底层 AWDL/IPv6、mDNS 报文收发取得实测进展，AirDrop 接收端应用层（TCP/TLS/Discover/Ask/Upload）尚未建立，原生 UI 未显示。缺少 TLS 服务不能单独用来断言 UI 不显示的直接原因。
- 将下一阶段拆为 H1/H2/H3，并映射为本项目 M4-A（服务发现接受性）、M4-B（接收端协议与身份/Discover 能力）、M4-C（原生 UI）三个子阶段，保持主计划 M5–M7 定义不变。
- 更新 README、项目计划书、验证矩阵、实验日志与 awdl_airdrop 说明，明确驱动成功、对端接收、解析、TLS、Discover、身份验证与 UI 展示的证据边界。

## 2026-12-18 · M4 原生 AirDrop 发现尝试（未通过）

- 新增独立实现的 `airdrop_advert`（匿名 Everyone mDNS 公告与查询解析）、AWDL IPv6/UDP 组帧/UDP 校验和、MIF 内嵌 AirDrop PTR/SRV/TXT 服务响应、`awdl_airdrop` 发现配置及可选 NimBLE BLE Continuity `0x05` 广播；新增/扩展主机测试全部通过。
- 发现并修复 `awdl_echo` 任务栈溢出（5,120→10,240 B）与 `mdns_responder` 的 `pdMS_TO_TICKS(1)==0` 看门狗忙等；最终固件在 90 秒内 80/80 广告与 Echo 组驱动 OK、目标 iPhone 11 次 mDNS 查询得到 9 次即时应答、57 个 Echo Reply、稳定无错误。
- 用户在 iPhone 解锁亮屏、AirDrop 面板前台并靠近开发板的多次尝试中始终未看到 `s3bridge`/AirDrop Code，因此 M4 未通过；记录完整诊断和后续方向，更新 README、验证矩阵、实验日志、实验说明与计划书。

## 2026-12-18 · M3 USB 单项完成与并行工况通过

- USB NCM 工程新增可选 `CONFIG_USB_NCM_AWDL_ECHO` 组合构建与默认配置；Wi-Fi 初始化容忍 USB 工程已创建 netif/default event loop。组合镜像在 ESP-IDF v6.1.1 下零警告编译、烧录校验通过。
- USB 单项补齐：真实无头 Chrome 159 打开状态页并保存 64 KiB 附件，落盘哈希匹配；物理拔插原生 USB 后重新枚举、恢复 DHCP、状态页和哈希匹配的下载。
- M3 并行三轮通过：A 单用途基线（2026-12-17）回复 20/19/18；B USB 空载回复 16/15/19，轮末 USB HTTP 均 200；C USB 下载回复 18/14/18，每轮 4 次节流下载全部 200、65,536 字节、SHA-256 匹配，下载前/期间/后均有回复且期间有 Echo TX，轮末 USB 仍为 200、无异常复位。
- 组合固件最低可用堆 243,208–244,756 B、最大内部连续块 204,800 B。M3 里程碑通过，后续进入 M4 原生 AirDrop 发现。

## 2026-12-17 · M2.3 AWDL 双向 IPv6 三轮通过

- 打开目标 iPhone AirDrop 后，`awdl_echo` 自动选中 `ea:93:60:95:eb:b3`（−24 至 −27 dBm），修正回复日志格式并重新烧录。
- 三轮各 65 秒独立采集，每轮 20 组 MIF/NS/Echo 均驱动接受；收到匹配 Echo Reply 20、19、18 个及 Neighbor Advertisement 20、18、16 个，源 IPv6 均由对端 MAC 派生，identifier 与序号核对一致。
- M2.3 通过；尚缺 iPhone 型号与 iOS 构建号记录。本结果仅覆盖链路层双向 IPv6，不代表 mDNS/TCP/TLS/AirDrop 文件接收可用。

## 2026-12-17 · AWDL 数据面与同步 IPv6 Echo 探测

- 新增独立实现的 `awdl_data`（AWDL 数据帧编解码、IPv6/ICMPv6 Echo 与 NS 构造、Echo Reply 匹配）、`awdl_link`（完整 MIF TLV 解析、对端时钟与窗口调度、MIF 构造）和 `awdl_echo` 固件任务。
- 新增 `awdl_echo` 实验配置、Kconfig 目标/组数选项及 `test_awdl_data`、`test_awdl_link` 主机测试；全部主机测试通过，固件在 ESP-IDF v6.1.1 下编译零警告并烧录校验通过。
- 首轮实机对自动选中的有效 AWDL 对端发送 20 组 MIF/NS/Echo，60 次驱动调用全部接受、时点迟到 2–4 µs；未收到任何 AWDL 数据回包或 Echo Reply，M2.3 仍未通过。

## 2026-12-17 · AWDL 发送探测上板初测

- 经 COM4 烧录 `awdl_tx`，哈希校验通过；启动日志确认目标 esp32s3、ESP-IDF v6.1.1、信道 6、探测周期 100 ms。
- 三轮约 62 秒采集，每轮约 605 次发送调用全部返回成功、无失败，可用堆最低 284,676 B，最大内部连续块 241,664 B。
- 接收侧解析到外部 AWDL PSF/MIF 与 16 时隙信道序列；本机发送的空口证据和对端接收/响应仍待补，M2.2 不标记为通过。

## 2026-12-17 · USB CDC-NCM 单项实机验证

- 开发板经原生 USB 口在 Windows 上枚举为 `UsbNcm Host Device`，加载 `usbncm.inf` 并获得 `192.168.73.2/24`。
- 状态页、`/api/status` 返回 200；`/demo-download` 连续 5 次下载均为 65,536 字节且 SHA-256 匹配。
- 浏览器界面保存、拔插恢复与 UART 日志待补；`awdl_tx` 因仅连接原生 USB 口、无串口可用而未烧录。

## 2026-12-16 · ESP-IDF v6.1.1 环境核查

- 当前构建环境切换为 ESP-IDF v6.1.1；六个实验配置全部交叉编译通过，项目源码无编译警告。
- 修正 `wifi_manager` 的无效组件依赖：移除不存在的 `esp_mac`，`esp_mac.h` 由公共组件 `esp_hw_support` 提供。
- `awdl_tx` 首次完成交叉编译，确认发送路径符号已链接入镜像；尚未烧录上板，M2.2 继续待实机验证。
- `usb_ncm` 依赖锁文件随组件管理器更新至 IDF 6.1.1，TinyUSB 组件版本不变。

## 2026-12-14 · AWDL 发送探测实验

- 新增 `awdl_tx` 实验配置和 `awdl_frame` 组帧器，在固定信道按周期发送受控 AWDL 动作帧。
- 发送路径改用 station 模式，以满足 `esp_wifi_80211_tx()` 的模式前提；接收仍使用原有混杂回调。
- 串口输出发送计数与最近错误码，并保留接收侧 AWDL 计数和同步摘要。
- 新增组帧器主机回环测试。固件本轮未编译和烧录，M2.2 仍待上板验证。

## 2026-12-14 · 有界流缓冲、USB 网卡和 AWDL 接收证据

- 新增 `awdl_research` 解析器和主机测试，`wifi_raw_frame` 输出 AWDL PSF/MIF 计数与同步摘要。
- 新增 `stream_manager` 有界 RAM 单路缓冲，状态页提供 64 KiB 模拟文件的分块下载。
- 新增 `usb_ncm` 独立实验，经原生 USB OTG 提供 CDC-NCM 网卡和 DHCP 地址分配。
- 补充 [S3 实机验证矩阵](docs/awdl-validation.md) 和 M2.1 三轮被动接收记录。

## 2026-12-10 · 目标硬件调整

- 将默认构建目标和上板验收切换至 ESP32-S3，实验构建按芯片目标隔离。
- 以 espDrop 的 S3 探测配置作为独立 AWDL 对照，继续验证自建热点并行。

## 2026-12-10 · 工程初始化

- 创建 ESP-IDF 固件工程与独立实验配置。
- 加入普通 BLE 广播、只读 GATT、SoftAP、HTTP 状态页与堆内存日志。
- 加入共存实验和固定信道被动帧计数。
- 收录项目计划书、模块边界、硬件说明、协议研究与实验记录。
