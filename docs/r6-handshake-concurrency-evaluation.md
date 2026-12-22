# R6 握手失败诊断与非阻塞/并发方案评估（2026-12-22）

> **实机更新（2026-12-22，首轮诊断候选）**：诊断候选982,592 B已经用户确认烧录，固定实例120 s冷启动全失败（`r6_diag_round1_cold.log`）：18次TLS结果，7次 `TLS_UP` 后HTTP失败、10次握手-80、1次握手-26624。7次TLS_UP的摘要均为 `tx=6/1433`，最后两帧 `14:6` CCS与`16:45` Finished，但AWDL实际eth80/119 B出帧在 `TLS_UP` 后约 **911–1008 ms** 才发生（下一周期），并与客户端RST同轮；握手后才收不到HTTP。另7次只有前4帧1382 B无后续客户端CKE/Finished，2次只前2帧1035 B，2次BIO完全无收发（含8 s `-26624`）。**因此下一步首要单变量改为减少关键路径上的同步UART逐帧日志并验证最终flight能否同一窗口快发；并发队头阻塞与ECDSA仍分开。** 证据细节见 [CHANGELOG](../CHANGELOG.md) 与 [实验日志](experiment-log.md)。
>
> **候选准备（同日，烧录前记录）**：`CONFIG_BRIDGE_AIRDROP_QUIET_FRAME_LOGS` 已实现，R6静默候选981,600 B（sha256 `59d5285f…f24cf2`，`firmware/build/esp32s3/usb_ncm_r6_quiet`），仅移除逐帧TX/TX-FAST/TCP-RX同步日志；编译时板卡为诊断候选982,592 B，随后经确认烧录静默候选，结果见下条。
>
> **静默候选三轮实机（同日）**：用户确认后已烧录981,600 B/APP `5fbf1e7`，固定实例三轮120 s冷启动用户均未见UI、Ask/Upload均0、无异常；逐帧TX/TX-FAST/TCP-RX均0条。r1出3次Discover200、r2出4次、r3为0；三轮TLS结果16/19/24，失败摘要13/15/24，均保留`tx=6/1433`含`14:6,16:45`及应用层部分HTTP数据后-80/超时的形态。**不能把前两轮Discover200当作稳定修复；静默未解决UI/Ask。下一步建议在统一序号基础上单独试验最终服务器CCS/Finished立即提交（限定握手post-flight记录），历史E6独立序号失败需重测；ECDSA/并发仍分开。** 当前板卡已是静默候选981,600 B。
>
> **最终flight即时提交候选（同日，编译后未烧录）**：`CONFIG_BRIDGE_AIRDROP_NETIF_TX_FINAL_FLIGHT_IMMEDIATE` 已实现并构建982,080 B（sha256 `abcdd47f…a3baa3`，`firmware/build/esp32s3/usb_ncm_r6_finalimm`，叠加静默基线）。仅允许post-flight CCS(0x14,6 B)与紧随的加密Finished(0x16,0x0303,40..64 B)越过窗口限制立即提交，普通ACK/HTTP等不变；Finished后打印`AWDL-NETIF-FINAL-TX outside_window=0|1`。ctest18/18+三配置构建通过；当前板卡仍为静默981,600 B，待确认烧录。若无效回退静默基线，不混并发/ECDSA。
>
> **最终flight即时提交实机阴性（同日，已回退）**：用户确认烧录`usb_ncm_r6_finalimm`（烧录时重编译APP36f8967，982,080 B，实际产物sha256 `5907da7f…2658fe829`）。首轮120 s `r6_finalimm_round1_cold.log`：625行，逐帧TX/RX静默保持0；`AWDL-NETIF-FINAL-TX` **13条全部`eth=119 raw=145 outside_window=1`**，驱动提交成功。TLS结果16条（tls1 -80×12、tls0 -80×3、tls0 -26624×1）；13次TLS_UP后HTTP等待905–3053 ms仍`-80 received=0`，无HTTP字节，0 Discover200/Ask/Upload，用户未见UI。**窗口外立即提交的最终Finished未被iPhone接受/ACK，统一序号下仍复现历史E6阴性；不再尝试窗口外即时发送。** 已移出基础defaults至显式`sdkconfig.usb_r6_finalimm.defaults`；回退构建并烧录静默基线`usb_ncm_r6_quiet_restore` 981,648 B（sha256 `06bee675…b6381fd`，FINAL_FLIGHT_IMMEDIATE未设，APP36f8967-dirty），当前板卡为该回退镜像。后续建议转向并发握手/队头阻塞、握手轮次/证书或窗口调度本身，不再用窗口外发送绕过。

## 1. 目标与已知事实

固定实例稳定性候选三轮 120 s 冷启动只有 1/3 完整发送成功。逐连接复核见 [实验日志](experiment-log.md) 的“固定实例失败轮逐连接复核”：

- `fixed-r1` port49440：服务器在本地 `TLS_UP` 后，80/119 B 服务器出帧直到下一 AWDL 窗口 105.525 s 才出现，同时 HTTP 读以 `-80 received=0` 结束。
- `fixed-r2` port53098：36.921 s SYN 后无 ClientHello，单线程 TLS handler 一直占用到 46.950 s `-26624`。期间 port53099 于 42.114 s SYN，lwIP 自动 SYN-ACK/ClientHello 已在 43.194 s，但服务器 TLS flight 到 47.415 s（旧连接释放后）才发出，延迟约 4.22 s，随后 0.079 s 内 `-80`。
- `fixed-r3` 成功轮同样有重复 ClientHello/flight 和跨窗：Ask 连接从 SYN 到 `TLS_UP` 约 4.26 s，Upload 连接约 3.33 s；关键客户端 Finished/请求最终落在可用窗口。

因此“纯 ACK 被 80 B 门限过滤”的修复虽真实，但不足以让握手可靠。当前首要嫌疑是**单连接阻塞**以及**服务器握手 flight 跨窗/重传后客户端放弃**；全局 `fast_post_flight_active`/`flight_hold_until_us` 串扰尚无直接单变量证据。RSA-2048 签名耗时（旧 trace 记录约 493 ms）可能放大跨窗问题，但当前 trace 关闭，不能确认其唯一贡献。

## 2. 低开销失败里程碑计数（已实现，默认关闭）

`CONFIG_BRIDGE_AIRDROP_TLS_FAILURE_SUMMARY` 在 [Kconfig.projbuild](../firmware/main/Kconfig.projbuild) 与 USB NCM 实验 Kconfig 中定义；`sdkconfig.usb_airdrop_storage.defaults` 打开它用于下一次诊断烧录。

- 仅在 `airdrop_tls.c` 内维护 `tls_failure_diag_t`：阶段、开始/握手完成时刻、tx/rx 调用数与字节数、最后收发时刻、各最近4次底层 TLS 记录首字节类型与长度。
- 不在握手/请求过程中打印任何额外 UART；内存仅88 B `.bss`（ELF符号测得），不分配堆。
- 仅当 `tls=0` 或最终 `status != 0` 时，在既有 `AIRDROP-TLS-RESULT` 后输出一行：

```text
AIRDROP-TLS-FAIL-SUMMARY conn=.. port=.. tls=.. status=.. stage=handshake|http_wait|upload|done
  dur_ms=.. hs_ms=.. http_ms=.. tx=<calls>/<bytes> rx=<calls>/<bytes>
  tx_age_ms=.. rx_age_ms=.. last_tx=<type:len,...> last_rx=<type:len,...>
```

- `last_tx/last_rx` 的 type 是 mbedTLS net BIO 边界的底层记录首字节（如 `16` handshake、`14` ChangeCipherSpec、`15` alert、`17` application_data），length 是本次 net send/recv 返回字节数；不保证一次调用恰好等于单条记录，不能据此直接读出明文。
- 诊断候选 `firmware/build/esp32s3/usb_ncm_r6_diag/s3_bridge_usb_ncm.bin` **982,592 B**，sha256 `3b320bed7cd93676b8763e2636a4a035ece95f3f79dc72ec6e3007c5e1dc03e6`，固定实例`f85b1b920e78`、随机实例关闭、trace关闭、failure summary开启；主机 `ctest`18/18，三配置交叉编译通过。**随后经确认烧录；首轮失败摘要见顶部实机更新。**
- 下一次实机应先只烧录该诊断候选（不叠加ECDSA/并发代码），记录失败连接的最后记录序列，重点确认：
  1. `r1`类型中 `TLS_UP` 后最后 `last_tx` 是否包含 `14/16` 服务器 CCS/Finished，及之后是否出现 `15` alert；
  2. 握手失败时客户端最后 `last_rx` 是 ClientHello、ClientKeyExchange/Finished 还是 alert；
  3. 长延迟连接是否真的停在等待 ClientHello，而非服务器等待写出。

## 3. 方案评估

| 方案 | 改动/内存 | 优点 | 风险/限制 | 结论 |
| --- | --- | --- | --- | --- |
| A 继续缩短单连接超时（如8→5 s） | 改常量即可，无新增内存 | 最小改动、缩短队头阻塞 | r3成功轮从SYN到TLS_UP约4.26 s，5 s余量小；只减少等待不能并发处理新ClientHello；可能误杀慢成功 | 不单独作为修复，可待ECDSA后再评估 |
| B 单任务非阻塞多会话状态机（推荐研究，工作量中高） | 每个并发槽需独立 `mbedtls_ssl_context`、非阻塞socket、握手状态；静态`tls_session_t`现为0x77c=1916 B/个，但 mbedTLS 运行时I/O/握手堆内存尚未实测；共享只读cert/key/config的可行性需先查证 | 同一任务轮询多连接，新ClientHello可立即推进，不等旧握手；无多线程锁问题 | 必须把当前阻塞的 `handle_connection→mbedtls_ssl_handshake→serve_http/serve_upload` 改为可让出执行权的状态机；HTTP读取/上传也阻塞，需一起状态化或限制只重叠握手阶段；内部RAM已紧，需先测可用堆并保留≥最低66 KB余量；最大2槽应可配置并带内存准入门限 | 诊断确认HOL为主后优先，先2槽原型而非盲目扩容 |
| C 两个独立 worker task/各自mbedTLS会话 | 每任务额外FreeRTOS栈（当前listener栈16 KiB；两任务至少32 KiB栈开销）+ 每会话堆缓冲 | 改动边界较清晰，可真正并行握手/请求 | RAM最紧，任务栈+SSL上下文可能挤压Upload 57,344 B工作区；共享cert/config线程安全需确认；并发HTTP/SSD冲突 | 不作为首选；若B不可行再评估 |
| D 单会话但监听队列抢占：等待握手时若新SYN排队且当前长时间无进展则主动关闭旧连接 | 低内存，主要在等待循环查listener可读/进度时间戳 | 无需多SSL上下文；可以快速把处理机会让给新连接 | 需要lwIP下检测accept队列可读的方法；阈值设置困难，AWDL本来会跨1 s窗口停顿，过短会误杀可恢复连接；可能只降低阻塞而不能消除TLS跨窗失败 | 可作为B落地前的短期缓解，但必须单独实验并详细记录被抢占连接 |
| E ECDSA-P256实验证书（RSA-2048→ECDSA） | 新实验自签证书/密钥与Kconfig开关；需确认iOS接受ECDSA证书签名；不改RSA默认以便回退 | 可能把签名从约493 ms降至十毫秒级、缩小Certificate记录，减少跨窗/分片/重传 | 不能解决单线程HOL；需公开新实验凭据并更新边界；iOS接受性未知；与分窗策略可能需配套 | 作为后续单变量，与诊断/并发分开验证 |
| F 端口状态隔离（`fast_post_flight_active`/`flight_hold_until_us`按dst_port） | 少量静态数组/字段，内存很小 | 消除多连接交错潜在污染，代码可单元/主机验证部分逻辑 | 当前没有直接证据它是主因；不解决mbedTLS单线程排队或服务器flight跨窗 | 低风险后续单变量，排在诊断/并发之后或并行准备但不与证书混合 |

## 4. 推荐执行顺序

1. **只烧录失败摘要诊断候选**，保持固定实例，做冷启动直到收集到至少一次握手失败和一次成功；不改ECDSA或并发代码。
2. 根据 `last_tx/last_rx` 与阶段，确认服务器最后发送的记录类型及客户端停止点；如果证实主要是等待无ClientHello导致的HOL，先做短期可回退缓解（如基于进度的抢占策略原型，严格限制仅对无进展连接）或直接实施**2槽非阻塞多会话**。
3. 2槽设计必须：
   - 共享只读证书/配置前先确认mbedTLS 4.1.1允许`mbedtls_ssl_setup`多上下文共享`mbedtls_ssl_config`且不会修改；
   - 每个槽独立`ssl`/`net`/收发状态，所有socket非阻塞；记录槽位端口与超时；
   - 只在可用堆/最大连续块满足握手与后续Upload所需余量时接受第二槽；否则退化为单槽；
   - HTTP请求处理/Upload一次只允许一个活跃连接，避免共享`request_buffer`/`decoded_body`/storage相互干扰；其他完成握手的槽等待或短暂让出；
   - 记录每个槽的接受/ClientHello/服务器flight/客户端Finished/HTTP开始/关闭时间，失败摘要按槽输出。
4. ECDSA-P256证书单独一版测量iOS接受度与握手时长；若采用可移除 `NETIF_TX_SPLIT_FLIGHT` 再作为下一次单变量。
5. 每次只改一个主要变量，冷却/缓存策略固定；至少3次冷启动再评估改善，不以单次成功宣布恢复。

## 5. 当前状态

- 当前板卡为最终flight即时提交阴性后回退的静默基线重建镜像981,648 B（sha256 `06bee675…b6381fd`，APP36f8967-dirty，FINAL_FLIGHT_IMMEDIATE未设，固定实例/静默/失败摘要开启）；行为同三轮实测静默基线，旧981,600 B产物已被自动重编译覆盖。
- 窗口外立即提交最终CCS/Finished已被实机否定（13/13 outside_window=1均未被接受/ACK，0 Discover/Ask/UI）。不再沿此方向；后续优先并发握手/队头阻塞、减少握手轮次或证书算法（ECDSA）等单变量，需先设计再确认烧录，不混变量。
- 本文为方案评估/诊断后更新，不代表并发或ECDSA已实现或通过；M6/M7最终验收仍未通过。
