# R6 有界握手并发与窗口调度设计（首版）

日期：2026-12-22  
状态：**已落地默认关闭的 opt-in 固件候选（调度核心 + `airdrop_tls.c` 双槽路径，已主机测试与交叉编译；未烧录、未改板卡、未实机验证）。**  
前置阅读：[AirDrop 发现与通信协议理论模型](airdrop-protocol-theory.md)、[R6 握手失败诊断与非阻塞/并发方案评估](r6-handshake-concurrency-evaluation.md)。

## 0. 结论先行

1. R6 的可靠性问题有两个相互放大的结构，不应混成一个实验：**单线程阻塞 `accept → TLS → HTTP` 的队头阻塞（HOL）**，以及**固定 channel 6 下服务器最终 TLS flight 跨过可用性窗口**。
2. 首先只解决第一个：在一个任务内做 **2 个槽的协作式 TLS 握手状态机**；HTTP 和 Upload 仍只有一个所有者，继续使用当前静态 `request_buffer`、`decoded_body` 和 Upload 工作区，不复制大缓冲。
3. 共享只读的 mbedTLS `ssl_config`、证书和私钥；每个槽只保留自己的 `mbedtls_ssl_context`、socket、超时/诊断状态。**mbedTLS 4.1.1 的源码确认 `mbedtls_ssl_setup()` 会为每个 `ssl_context` 分配 in/out 缓冲及 handshake/session/transform 对象**，所以第二槽不是免费，必须有内存准入和释放。
4. Upload 优先：进入 `/Upload` 分配工作区前，先释放其它被动槽并拒绝新连接准入；Upload 完成后恢复。若内存准入失败则维持单槽，不因并发改造让原本成功的 64 KiB 上传退化。
5. **协作式单任务不能抢占一次已经进入 `mbedtls_ssl_handshake()` 的长计算**（例如 RSA-2048 签名）。该设计解决“等一个不发 ClientHello 的连接时后面连接不能推进”的 HOL，不自动解决签名/加密耗时撞窗口；后者属于第二个独立问题，不能宣布由本设计修复。
6. 当前不实现、不烧录。先通过主机状态机测试和代码评审，再按预注册判据决定是否构建唯一变量候选。

---

## 1. 现状与证据边界

### 1.1 当前实现

`firmware/components/airdrop_protocol/airdrop_tls.c`：

- 只有静态 `tls_session_t session`（`airdrop_tls.c:146`），含 `mbedtls_x509_crt`、`mbedtls_pk_context`、`mbedtls_ssl_config`、`mbedtls_ssl_context`、`mbedtls_net_context`（`138-144`）。
- `listener_task()` 顺序 `accept()` 一个连接后立即同步 `handle_connection()`，结束并 `close()` 后才 accept 下一个（`1296-1344`）。`listen` backlog 为 4。
- `handle_connection()` 对每个连接重新解析证书/私钥、初始化 config、`mbedtls_ssl_setup()`，然后在一个 `do…while` 中等到 `mbedtls_ssl_handshake()` 成功或 8 s 到期（`1167-1244`）。
- 握手完成后同步 `serve_http()`，再 `mbedtls_ssl_close_notify()`、释放 session 对象（`1252-1294`）。
- `serve_http()` 读取到完整 HTTP 头/请求体后才能回 200；chunked 解码上限 `TLS_REQUEST_BYTES=16384`，解码体 `TLS_DECODED_BODY_BYTES=8192`（`45-56`, `980-1165`）。
- `/Upload` 进入 `serve_upload()`，按当前可用连续块选择 `65536 + 32768 = 98304 B` 或回退 `24576 + 32768 = 57344 B` 工作区（`642-697`）；只支持当前连接的单个 HTTP 请求，之后关闭（非 keep-alive）。
- 超时：握手 8 s、HTTP 请求读 8 s、响应写 20 s、Upload 30 s（`48-51`）。

### 1.2 R6 实机约束（来自日志，不重复推断）

| 观测 | 数值/现象 | 来源 |
|---|---|---|
| 启动后空闲堆 | `heap=158,216 B`, `min=156,520 B`, `largest=114,688 B`（静默回退基线 8 s 启动） | `logs/r6_quiet_restore_boot.log` |
| 诊断轮握手期堆 | 启动约 158,212 B；一次握手连接建立后降至约 131,564 B（差值约 26.6 KiB，含 TLS 上下文/handshake 分配，不是纯 TLS 精确值） | `logs/r6_diag_round1_cold.log` |
| R6 优化版上传期最低堆 | 约 59,220–66,244 B；运行时最大连续块最低约 81,920 B；紧凑工作区 57,344 B | `CHANGELOG.md:67`, `83-85` |
| 单连接 HOL 直接证据 | port53098 SYN 后无 ClientHello，handler 占用到约 8 s；期间 port53099 已由 lwIP 完成 SYN-ACK、ClientHello 已到，服务器约 4.22 s 后才有机会处理并很快 `-80` | `docs/r6-handshake-concurrency-evaluation.md:15-20` |
| 最终 flight 跨窗直接证据 | 7 条 `TLS_UP` 后 `http_wait` 失败，`tx=6/1433` 含 `14:6` CCS 与 `16:45` Finished；实际出帧约 911–1008 ms 后，与 RST 同轮 | 同上 `38-46` |

### 1.3 不做什么

- 不改证书算法（RSA→ECDSA）、TLS 版本/密码套件、`MBEDTLS_SSL_IN_CONTENT_LEN=8192` / `OUT_CONTENT_LEN=4096`。
- 不改 mDNS flags/TTL/公告频率、实例策略、BLE 广播。
- 不改 `/Discover`、`/Ask` 响应字段、chunked/dvzip/CPIO 解码逻辑。
- 不恢复逐帧 UART 日志，不恢复已被否定的窗口外即时最终 flight。
- 不把 `Connection: close` 改成 keep-alive；当前成功目标 iPhone 流程为 Discover/Ask/Upload 独立连接，keep-alive/原生 Mac 同连接复用是后续独立兼容任务。
- 本轮不修改 `airdrop_tls.c` 或任何固件源文件。

---

## 2. mbedTLS 4.1.1 事实核对（ESP-IDF v6.1.1）

本机源码路径：`D:\Espressif\v6.1.1\esp-idf\components\mbedtls\mbedtls`；版本 `4.1.1`（`include/mbedtls/build_info.h`）。

1. **`mbedtls_ssl_config` 文档明确“shared between mbedtls_ssl_context structures”**（`include/mbedtls/ssl.h:1336-1339`）。`mbedtls_ssl_context` 保存的是 `const mbedtls_ssl_config *`（`ssl.h:1598-1600`）。
2. **`mbedtls_ssl_setup(ssl, conf)` 不复制配置，但为每个 context 分配资源**（`library/ssl_tls.c:1177-1229`）：分配 `ssl->in_buf`、`ssl->out_buf`，随后 `ssl_handshake_init()` 再分配 `transform_negotiate`、`session_negotiate`、`handshake`（`ssl_tls.c:991-1016`）。这些不是共享的。
3. **R6 配置**（`firmware/build/esp32s3/usb_ncm_r6_quiet_restore/config/sdkconfig.h`）：`CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN=8192`、`OUT_CONTENT_LEN=4096`、TLS1.2 开启；TLS1.3 未开启；session tickets 未开启；`MBEDTLS_DYNAMIC_BUFFER` / `VARIABLE_BUFFER_LENGTH` 未开启。
4. 缓冲尺寸关系见 `library/ssl_misc.h:309-400`：`IN_BUFFER_LEN = 13 + IN_PAYLOAD_LEN`，`OUT_BUFFER_LEN = 13 + OUT_PAYLOAD_LEN`，payload 为内容上限加记录开销；因此每个 context 至少需要与 8192/4096 内容上限相称的 in/out 缓冲，叠加 handshake/session/transform 对象。第二槽必须为这些堆分配留出预算，不能只看静态结构体。
5. **`mbedtls_ssl_conf_own_cert()` 只把调用方传入的 cert/key 指针记录进 config 的 key_cert 链表，并分配一个小节点**（`ssl_tls.c:1642-1683`）；不会复制证书/私钥对象。因此共享配置时证书/私钥必须保持静态生命周期，且该配置函数只能在 listener 启动前调用一次。
6. **单任务协作意味着不存在并发进入 mbedTLS API 的线程竞争**：一个槽只能在 `mbedtls_ssl_handshake()`/`mbedtls_ssl_read()` 返回 `WANT_READ`/`WANT_WRITE` 后交还调度权；因此在那次调用返回前，其它槽不会执行。这是本设计选择单任务而非多 worker 的关键理由。它不提供对一次长调用的抢占。

### 2.1 内存量化（设计输入，不是实测自第二槽）

来自 R6 静默基线 ELF（`nm -S --size-sort firmware/build/esp32s3/usb_ncm_r6_quiet_restore/s3_bridge_usb_ncm.elf`，2026-12-22）：`session` 符号 `0x77c = 1,916 B`，`request_buffer = 0x4000 = 16,384 B`，`decoded_body = 0x2000 = 8,192 B`，`advert_frame` 等 AWDL 帧缓冲各约 1,500 B。

若把证书、私钥、config 提取为全局共享：
- 共享区只保留一份（当前整个 `session` 为 1,916 B，这是上限参考；具体拆分后由编译器核实）。
- 每槽静态增加 `mbedtls_ssl_context` + net + 状态/诊断，远小于整个 `session`；即使保守按每槽 1,916 B 计，2 槽也只多约 1.9 KiB 静态 RAM。真正大头是 `mbedtls_ssl_setup()` 后的堆缓冲与其后 handshake 分配。
- 以诊断轮单握手期堆下降约 26.6 KiB 为起点，**第二槽初始保守预留取 `SLOT_HEAP_RESERVE = 32,768 B`**，并同时检查最大连续块；这只是设计初始值，必须在实现后的目标端以 `heap_caps_get_free_size()`/`heap_caps_get_largest_free_block()` 在准入/释放点实测重新标定。

---

## 3. 设计目标与非目标

### 3.1 目标

- 当槽 A 正在等待 ClientHello / TLS record / 后续握手字节（`WANT_READ`）时，槽 B 的 ClientHello 仍能被受理并推进握手。
- 在任意时刻最多 2 个连接持有 TLS 上下文；HTTP 只允许一个所有者持有共享请求/解码/Upload 缓冲。
- 所有槽都必须有独立截止时间、独立诊断；一个槽失败不影响另一个槽或 listener。
- 在 Upload 分配前保证工作区可用；无法保证时拒绝/收拢被动槽并记录原因，回退行为可预测。
- 全部状态转移可由主机单元测试模拟，不依赖实机即可证明无饥饿、无越界复用、无悬空指针。

### 3.2 非目标

- 不同时处理两个 HTTP 请求体（仍单 HTTP 所有者；这是有意的内存权衡）。
- 不同时进行两个 Upload、不做多用户公平、不做通用 keep-alive/pipelining。
- 不改变握手结果 `status` 分类或成功判据。
- 不声称解决 RSA 签名耗时/最终 flight 跨窗；该问题单列在 §6。

---

## 4. 结构设计

### 4.1 所有权分层

```text
airdrop_tls task（单任务、协作式）
├── 共享只读 TLS 身份/配置（启动时一次初始化，永不随槽释放）
│   ├── mbedtls_x509_crt cert
│   ├── mbedtls_pk_context key
│   └── mbedtls_ssl_config config   // 已绑定 cert/key（conf_own_cert 一次）
├── listener socket（非阻塞 accept）
├── TLS 握手平面：slots[AIRDROP_TLS_SLOTS_MAX=2]
│   ├── slot.ssl / slot.fd / slot.state / 截止时间 / 最后进展时间 / 每槽失败摘要
│   └── 每个槽自己的 mbedtls_ssl_setup 缓冲（堆）
└── HTTP/Upload 单所有者平面（共享缓冲，二者互斥共用）
    ├── request_buffer[16384]
    ├── decoded_body[8192]
    ├── upload_body 工作区（57,344 或 98,304 B，当前策略保留）
    └── http_owner ∈ {none, slot0, slot1}
```

**关键约束：** `request_buffer`/`decoded_body`/Upload 工作区永远只属于 `http_owner`；任何槽在成为 `http_owner` 前不得写这些缓冲。槽的 TLS 内部缓冲归该槽，在释放槽时由 `mbedtls_ssl_free()` 释放。

### 4.2 槽状态

```text
FREE
  │ accept + admission ok + ssl_setup ok + set_bio
  ▼
HANDSHAKE ──(mbedtls_ssl_handshake 完成)──► TLS_READY ──(取得 http_owner)──► HTTP_ACTIVE
  │                                              ▲                                  │
  │ WANT_READ/WANT_WRITE → 留在本状态，让出           │                                  ├─ 响应完成/关闭
  │ 超时或错误 → close                                 │                                  ▼
  └──────────────────────────────────────────────────┘                               CLOSING → FREE
                                            TLS_READY 等待 HTTP 所有者释放
```

- `HANDSHAKE`：每轮调度调用一次 `mbedtls_ssl_handshake()`；返回 `WANT_*` 时只记录并让给下一槽，**不**在该槽内 `vTaskDelay` 后重试。
- `TLS_READY`：握手完成但 HTTP 引擎被占用；不得为它分配 HTTP 缓冲或 Upload 工作区。若当前 HTTP 所有者一直不放，它等到自己的 HTTP 等待截止或直到所有者被释放；不永久保留超时槽。
- `HTTP_ACTIVE`：拥有唯一 HTTP 引擎。`serve_http()` 的读取循环在 `WANT_READ/WANT_WRITE` 时通过 `yield` 回调先 `pump` 另一槽的握手，再让出 1 tick；这是把现有阻塞读取改造成可让出而不重写全部 HTTP 解析器的最小改动。HTTP 解析/响应/Upload 状态仍顺序执行，不允许重入。
- `CLOSING`：先保存/记录结果，再 `mbedtls_ssl_close_notify()`（失败不阻塞回收）、`mbedtls_ssl_free()`、`close(fd)`、若为 `http_owner` 则释放所有权（Upload 已 free 工作区）并清 `upload_reserved`。

### 4.3 单任务协作调度（伪代码）

```c
static void airdrop_tls_task_once(void)
{
    bool progress = false;
    bool listener_ready = false;

    // 1) 非阻塞 accept：有空槽且内存准入通过才接收；否则留在 backlog。
    if (tls_slots_free_count() > 0 && tls_memory_can_admit_handshake()) {
        int fd = accept_nonblocking(listener);
        if (fd >= 0) {
            tls_slot_try_open(fd);   // ssl_setup 失败：记录原因、close(fd)，不碰其他槽
            progress = true;
        }
    }

    // 2) 轮询所有槽：每槽每次至多一个非阻塞步骤，保证公平。
    for (round = 0; round < AIRDROP_TLS_SLOTS_MAX; ++round) {
        slot = slot_for_round(round);
        switch (slot->state) {
        case HANDSHAKE:
            rc = mbedtls_ssl_handshake(&slot->ssl);
            if (rc == 0) { slot->state = TLS_READY; progress = true; }
            else if (rc == WANT_READ || rc == WANT_WRITE) { /* keep state */ }
            else if (deadline_elapsed(slot)) { slot_fail_and_close(slot, rc); progress = true; }
            else { slot_fail_and_close(slot, rc); progress = true; }
            break;
        case TLS_READY:
            if (http_owner < 0 && !upload_reserved) {
                http_owner = slot->index; slot->state = HTTP_ACTIVE;
                progress = true;
            }
            break;
        case HTTP_ACTIVE:
            rc = serve_http_step(slot);   // 内部遇 WANT_* 调用 pump_other_slots() 后返回“让出”
            if (rc == STEP_YIELD) { progress = true; /* 让下一槽运行 */ }
            else if (rc == STEP_DONE || rc < 0) { slot_close(slot); progress = true; }
            break;
        default: break;
        }
    }

    if (!progress) {
        // 所有槽都在等网络：只睡到最早截止时间与 1 tick 的较小者，避免忙等。
        wait_for_socket_or_deadline(1ms);
    }
}
```

**实现时不得直接照抄伪代码：** 现有 `serve_http()` 是一整个顺序函数，含本地上传工作区；落地时需要把“读请求循环”的每次等待改为 `tls_slots_yield_wait(slot)`（内部只泵其它槽的一步，不重入当前槽的 HTTP 解析）或者把 `serve_http` 拆成显式 step 状态机。主机原型已提供后一种“同步等待泵”所需的最小调度接口 `r6_tls_sched_pump_others(sched, busy_slot, now_us)`：仅当 `busy_slot` 是当前 `HTTP_ACTIVE` 所有者时有效；它最多 accept 一个等待连接，并推进其它槽的握手/READY 超时，但**不调用 owner 的 `http_step`、不把其它 `TLS_READY` 槽提升为 HTTP 所有者**。同步 `serve_http` 的等待循环可在每次让出时调用它，正常 `poll()` 路径不需要。已有 `pump_others_for_synchronous_http_wait` 与 `per_slot_timeouts` 测试；**固件路径尚未按此改造，不得把本原型称为已集成。**

### 4.4 超时/失败语义

- 每个槽独立保存 `handshake_deadline_us`（当前 8 s）、`http_read_deadline_us`（当前 8 s）、`upload_deadline_us`（当前 30 s）；超时只终结该槽。
- 每槽独立 `tls_failure_diag_t`（当前全局 `88 B` 单份改为每槽一份）；`AIRDROP-TLS-FAIL-SUMMARY` 增加 `slot=`，避免槽之间 `last_tx/last_rx` 串扰。里程碑日志仍按连接号/槽位输出，**不**恢复逐帧 TX/RX UART。
- 共享 `config/cert/key` 在 listener 生命周期内不释放；槽释放只调用 `mbedtls_ssl_free()` 并清理 `slot.ssl`，绝不调用 `mbedtls_ssl_config_free()`/`mbedtls_x509_crt_free()` 共享对象。
- `mbedtls_ssl_setup()` 在准入后可能仍因堆碎片失败：该槽记为 `setup_alloc_failed` 并关闭，保留其它槽；不得重启 listener 或板卡。

---

## 5. Upload 优先与内存准入

### 5.1 准入策略（初始版本，常量待实测标定）

在 `accept` 前计算：

```text
free    = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)

可准入第二槽(或首槽) =
    free_slots > 0
 ∧ !upload_reserved
 ∧ free    >= SLOT_HEAP_RESERVE + UPLOAD_WORKSPACE_RESERVE + SAFETY_MARGIN
 ∧ largest >= SLOT_LARGEST_ALLOC_NEED + SAFETY_MARGIN
```

初始候选值（**必须在实现后的目标端 heap 实测校准，不能当作已确定常量**）：

| 项 | 初始值/依据 |
|---|---|
| `SLOT_HEAP_RESERVE` | 32,768 B（诊断轮单握手堆降约 26.6 KiB + 余量；包含 `ssl_setup` 与握手峰值；还需目标端在 setup 前后分别记录） |
| `UPLOAD_WORKSPACE_RESERVE` | 57,344 B（R6 已实测可用紧凑工作区）；若未来承诺完整 64 KiB body + 字典，必须改为 98,304 B 并重新算准入 |
| `SAFETY_MARGIN` | 至少 16,384 B，保留给 TLS/HTTP 栈、日志/lwIP 临时分配；以 R6 历史上传期最低堆 59,220/66,244 B 为风险对照，不得压到更低仍宣称安全 |
| 首槽/第二槽 | 首槽也可走同一准入，避免在极低堆时 alloc 失败；若只剩单槽额度则只允许一个连接 |

**重要限制：** 按上述初始值，R6 静默基线启动时 `158,216 B` 可满足 32,768 + 57,344 + 16,384 = 106,496 B，第二握手槽在空闲时可能被准入；但到 R6 上传活跃期（最低约 59–66 KiB 空闲、最大连续块约 80 KiB）时**必须停止准入第二槽并释放被动槽**。因此它是“尽力并发”，不是保证并发。若目标端实测显示双槽准入会挤压上传工作区或增加碎片，回退为单槽仍是合法结果，不能为了凑并发牺牲单文件成功路径。

### 5.2 被动槽收拢与 Upload 工作区

当 `serve_http_step()` 解析到 `POST /Upload HTTP/1...` 头（尚未 `malloc` Upload 工作区前）：

1. 置 `upload_reserved = true`，禁止任何新 `accept`/新 TLS setup。
2. 遍历所有非 `http_owner` 槽：发送关闭/记录 `SLOT-EVICT reason=upload_priority reason_code=...`，`mbedtls_ssl_free()` 并 `close(fd)`、状态置 `FREE`。包括正在 `HANDSHAKE` 或 `TLS_READY` 的槽；iPhone 会重试/另开连接，这是有意的优先级取舍。
3. 仅保留 owner 的 TLS 上下文和 HTTP 状态，再按现有 `serve_upload()` 的逻辑尝试 `65536+32768` 工作区；分配失败仍按当前紧凑回退 `24576+32768`；仍失败则当前行为不变（500/400 并关闭）。
4. Upload 200 发送且 owner 关闭/释放工作区后，`upload_reserved=false`，恢复准入。
5. **不在 Upload 活跃期并发握手**是首版明确边界；先把“Upload 100% 不被新并发挤压”固定为约束，再谈并发吞吐。

### 5.3 可选 HTTP 无进展让出（第二阶段，不在首版启用）

即便有 2 个握手槽，单个 `HTTP_ACTIVE` 在等完整请求体时仍可能占住 HTTP 引擎，直到 8 s 超时；后续已握手的槽只能停在 `TLS_READY`。是否增加“无进展让出”：

- 条件必须同时满足：owner 为 `HTTP_ACTIVE` 且尚未收到任何请求体/有效请求字节；另一槽处于 `TLS_READY`；owner 无进展时间超过至少两个 AWDL 完整周期（参考 2 × 约 1.048 s = 约 2.1 s 再加余量）；或到达当前 8 s 截止。
- 动作：记录 `SLOT-PREEMPT reason=http_no_progress idle_ms=...`，关闭 owner（不发 200），把 `http_owner` 交给等待槽。
- 风险：正常成功连接可能因 AWDL 跨窗/重传 1 s 以上没有字节；阈值过小会误杀。该机制必须单独主机测试并作为后续单变量，不与首版握手并发一起上板。

---

## 6. 为什么这不能单独解决跨窗最终 flight

- 协作状态机消除了“槽 A 在等 `WANT_READ` 时槽 B 不能 handshake”的浪费；但每次 `mbedtls_ssl_handshake()` 调用进入后的 RSA 签名/计算仍由一个任务执行。若该单次调用本身超过当前窗口剩余时间，或在调用返回时窗口已关，最终 CCS/Finished 仍会等到下一 channel-6 窗口。
- R6 诊断证据（多个连接 `TLS_UP` 后 0.9–1.0 s 才出帧）不能仅由队列顺序解释；必须把 **crypto 生成时刻 → 入队时刻 → `awdl_netif_flush_tx` 提交 → 驱动/空口确认** 分开测量。
- 本设计不改窗口调度、不改变 `fast_post_flight` 状态、不恢复 `FINAL_FLIGHT_IMMEDIATE`。窗口内的优先发送/减少握手轮次/ECDSA 等应作为并发修复后的独立变量，且服从“同一轮 profile 不混变量”。
- 如果目标端 `mbedtls_ssl_handshake` 单次非让出耗时被证明接近或超过可用窗口，则首要手段可能是异步签名/算法/窗口调度重排，而不是更多槽；本设计本身不假设它已解决。

---

## 7. 主机验证与当前原型（不烧录）

**纯主机调度核心（2026-12-22 首版，2026-12-23 增补 pump 接口并提升到固件组件）：** `firmware/components/airdrop_protocol/r6_tls_scheduler.c` + `include/r6_tls_scheduler.h`，主机测试 `tests/test_r6_tls_scheduler.c`；核心只通过注入 fake 的回调驱动，不依赖 ESP-IDF/mbedTLS。组件在 2026-12-23 已加入默认关闭的 opt-in 固件路径（见 §10）。当前 `ctest` 含 `r6_tls_scheduler` 共 **20/20 通过**（`r6_tls_scheduler` 内 10 组场景）。已通过的主机场景：

- `blocked_handshake_does_not_block_other_slot`：槽 0 在 WANT_READ/WANT_WRITE 间保持，槽 1 仍可完成握手并取得 HTTP 所有权；同时返回 0 表示无状态进展而非忙等。
- `http_owner_exclusive_and_handover`：只有 HTTP 所有者被调用 `http_step`；所有者完成后，等待的 `TLS_READY` 槽才获得所有权。
- `failure_isolation_and_repeated_slot_lifecycle`：握手错误只关闭对应槽；另一槽正常完成；64 次重复开/关槽后无残留所有权，fake 共享身份引用保持有效。
- `memory_admission_setup_failure_and_shutdown`：内存不准入时不调用 accept；`slot_setup` 失败关闭该连接并释放槽；双槽占满时不 accept 新连接；shutdown 关闭全部活动槽并清空所有权。
- `upload_priority_eviction_and_admission_block`：HTTP owner 触发 `begin_upload` 时，`TLS_READY` 被动槽被以 `EVICTED_UPLOAD` 驱逐；`upload_reserved` 期间即使存在空槽也不调用 accept；owner 完成后恢复准入。
- `upload_evicts_passive_handshake_slot`：非 owner 不能调用 `begin_upload` 改变状态；owner 调用可驱逐仍在 `HANDSHAKE` 的被动槽。
- `per_slot_timeouts`：握手超时只关闭超时槽，不影响已拥有的 HTTP_ACTIVE 槽；`TLS_READY` 等待超时只关闭等待槽，不影响 owner。
- `pump_others_for_synchronous_http_wait`：owner 同步等待时调用 `pump_others` 可接受并完成另一槽握手到 `TLS_READY`，不重入 owner 的 `http_step`、不提前把等待槽提升为 HTTP 所有者；非 owner 参数无效；owner 完成后正常 `poll` 再交接 HTTP。
- `round_robin_and_no_progress_signal`：两个握手槽均在每轮各得一次调用；全部 WANT 时 `r6_tls_sched_poll` 返回 0。
- `init_validation`：空参数、零超时、缺回调被拒绝；空指针访问器安全。

**原型尚未覆盖 / 未实现：** `mbedtls_ssl_setup/handshake` 真实适配、非阻塞 socket/lwIP `select`、`serve_http` 拆步或 `yield` 注入（调度器侧 `pump_others` 已有测试，固件侧尚未接线）、Upload 工作区真实 malloc 准入和堆标定、既有 `request_buffer`/`decoded_body` 访问互斥的运行期验证、每槽诊断字段重排、真实目标端内存/时间测试。以下为仍需在固件集成前/期间补齐的确定性测试目标：

至少需要的确定性主机场景：

1. **HOL 消除**：槽 A 在 `HANDSHAKE` 返回 `WANT_READ`；槽 B 有一次可推进的 `ClientHello`，调度一轮后 B 到 `TLS_READY`，A 仍保持原状态；A 恢复可读后自己继续，不被重置。
2. **HTTP 所有权互斥**：B 在 A 为 `HTTP_ACTIVE` 时仅能到 `TLS_READY`，不能触碰共享 `request_buffer`/`decoded_body`；A 结束后 B 获得所有权。
3. **失败隔离**：A 收到 `mbedtls` 错误/超时，只关闭 A；B 的 SSL、计时器、失败摘要不受影响；共享 config/cert/key 仍然有效供下一连接使用。
4. **准入拒绝**：内存低于安全线时 `accept` 不取出连接；已有槽状态不变；内存恢复后可准入。`setup_alloc_failed` 只关闭失败槽。
5. **Upload 优先**：解析到 `/Upload` 头时其它 `HANDSHAKE`/`TLS_READY` 槽被释放；`upload_reserved` 期间不 accept；Upload 结束并释放工作区后恢复。
6. **共享对象生命周期**：关闭所有槽后共享 config/cert/key 指针仍有效；重复 64 次开/关槽无泄漏、无重复 free。
7. **无忙等/无饥饿**：所有槽 `WANT_READ` 时调度器休眠至 1 tick/最早 deadline；其中一个槽持续可写时另一个槽在有限轮次内被轮询。
8. **下载/上传读取让出**：HTTP owner 等待 body 时 `yield` 会泵另一槽的 handshake，但不重入 HTTP；`yield` 返回后 owner 的 chunk 状态、解码缓冲和计时器完全一致。

另外保留并扩展现有协议夹具测试，不依赖硬件：
- 当前主机 `ctest` 20/20 全部通过（包含 `discover_response_plist` 与 `r6_tls_scheduler`）；
- `tests/test_airdrop_upload.c` 的 DVZip zlib/stored、CPIO 多文件/截断/错误；
- `tests/test_airdrop_cpio_stream.c` 的跨短喂边界、sink 失败；
- `tests/test_airdrop_http.c` 的 chunked 增量、trailers、大小限制；
- 新增/核对的 Discover 与 Ask binary plist 响应合同；
- 针对理论文档中记录的“完整归档但无终止块”“Ask 等待期间 sender 断开”“同连接 keep-alive/新连接 Upload”建立 **参考模型/夹具**；在这些边界尚未决定是否支持前，不把宽松接受逻辑直接塞进固件。

---

## 8. 若主机验证通过：唯一变量实机预注册（尚未获准执行）

只有用户明确同意烧录后才构建候选，且：

- **候选基线**：当前 R6 静默回退镜像行为（固定实例、失败摘要开、逐帧日志关、TLS_TRACE 关、紧凑回退策略保留），只叠加有界握手调度一项。不同时改 ECDSA、flags/TTL、mDNS 调度、HTTP 宽松 chunk 或窗口外发送。
- **主机门槛**：上述调度场景 + 全部现有 `ctest` 通过；额外确认 `airdrop_tls.c` 在目标配置下无新增静态大缓冲、`session`/`sessions` symbols 与预期一致。
- **预注册日志（低开销）**：`slot=`、连接号/端口、状态进入/退出时间、`mbedtls_ssl_setup` 前后 heap/largest、准入拒绝原因、Upload 驱逐数量、每槽失败摘要；不可新增逐帧 UART。
- **判据**：连续三次冷启动同一 iPhone/位置，报告每轮 Discover 200 / Ask 200 / Upload 成功与哈希、UI 出现、每槽 TLS 结果与阶段、HOL 等待峰值、最低堆与最大连续块、准入拒绝次数。把“并发准入从未发生（内存总是不足）”与“准入发生了但握手/上传仍失败”分开报告。
- **回退条件**：任何 panic/看门狗、Upload 分配失败率上升、最低堆/连续块比基线恶化到影响工作区、或 3 轮无任何可归因改善，即回退到当前 R6 静默基线，不把多个变量继续叠加。

---

## 9. 仍待回答的问题

1. 每槽 `mbedtls_ssl_setup()` 与 TLS1.2 RSA 握手的精确堆峰值/连续块需求，以及 `mbedtls_ssl_handshake()` 单次最长不让出耗时；需目标端插桩测量，本轮不烧录。
2. HTTP 引擎第二阶段（无进展让出或小缓冲双 HTTP 上下文）是否必需、内存是否允许；首版不承诺。
3. RSA-2048 签名是否为主要跨窗因素、ECDSA 是否被该 iOS Everyone profile 接受；保持独立变量。
4. 客户端重试/新连接行为在并发修复后的变化（例如 iPhone 是否更快完成 Ask 后新连接 Upload）；必须由预注册日志观察，不能假定不变。
5. 长期目标仍是原验收：三次连续、取消/重试、有界 RAM、整文件暂存取舍；本设计不改变这些里程碑状态。

---

## 10. 首版 opt-in 固件实现状态（2026-12-23，仅主机测试 + 交叉编译，未烧录）

### 10.1 已写代码

- **Kconfig**：主固件 `firmware/main/Kconfig.projbuild` 与 USB 实验 `experiments/usb_ncm/main/Kconfig.projbuild` 新增 `CONFIG_BRIDGE_AIRDROP_TLS_DUAL_SLOT`，`default n`；基础 R6 defaults 未启用，独立 overlay 为 `experiments/usb_ncm/sdkconfig.usb_r6_dual.defaults`。
- **固件调度核心**：`r6_tls_scheduler.c/.h` 移入 `airdrop_protocol` 并加入组件 CMake，主机测试改为直接编译组件源；原先 `tests/r6_tls_scheduler.c/.h` 已不存在（单一来源）。
- **`airdrop_tls.c` 单槽路径保持**：默认 `DUAL_SLOT=n` 仍使用单连接阻塞 `handle_connection()`；辅助函数改为显式接收 `tls_slot_t *`（证书/config/ssl/net/BIO/诊断/HTTP/Upload），默认单槽的写重试保持 10 ms、短轮询/握手超时/证书/HTTP/存储逻辑不变。默认失败摘要增加 `slot=0` 字段。
- **双槽路径（仅 `DUAL_SLOT=y` 编译）**：
  - `dual_shared_tls_init()` 一次解析证书/私钥/配置并 `mbedtls_ssl_conf_own_cert()`；两槽只调用 `mbedtls_ssl_setup(&slot->tls.ssl, &tls_shared_config)`。
  - `listener_task()` 改为非阻塞 accept + `r6_tls_sched_poll()` 循环；两槽独立 mbedTLS ctx/socket/诊断/截止时间；第一个槽始终按原行为准入，第二个槽需同时满足内部 heap `free >= 32,768 + 57,344 + 16,384 = 106,496 B` 与 `largest >= 32,768 B`（初始保守值，未实机标定）。
  - `tls_slot_yield()` 在握手/HTTP/Upload 的 `WANT_READ/WRITE` 等待时调用 `r6_tls_sched_pump_others()`，使 owner 同步等待期间其它槽仍能完成握手；不重入 owner HTTP。`tls_write_all()` 的等待重试保持原 10 ms 节奏并同样泵其它槽。
  - `serve_upload()` 在解析并校验 `/Upload` 头之后、发送 `100 Continue`/分配工作区之前调用 `r6_tls_sched_begin_upload()`：冻结新准入、驱逐其它 HANDSHAKE/TLS_READY 被动槽（记录 `reason=evicted_upload`）；owner 关闭/失败后由调度器自动释放预留。
  - 每槽失败摘要输出 `slot=`；TLS 结果行输出 `slot/connection/source/port/tls/status/reason`；不加入逐帧日志。本轮曾新增的 `TLS-SLOT-OPEN`/`TLS-SLOT-EVENT` 已移除，避免在协议关键路径增加 UART 输出。
  - 烧录前静态自审修正：`dual_slot_close()` 初版遗漏在释放 mbedTLS 上下文后关闭客户端 socket fd，已在首次候选构建后补上 `close(conn_id)` 并重新编译全量检查；该问题只影响未烧录的新双槽路径，默认单槽路径仍由原 `listener_task` 的 `close(client)` 负责。
  - 已知边界：双槽路径目前不执行单槽的 64 次总连接预算；`TLS_TRACE` 仅单槽路径记录；HTTP/Upload 仍为单引擎，`pump_others` 不将 TLS_READY 槽提升为 HTTP owner；第二阶段无进展让出/keep-alive 未实现。

### 10.2 验证结果（全为交叉编译/主机测试，没有上板）

| 构建 | 配置 | 结果 |
|---|---|---|
| 主机 `ctest`（`tests/build`） | 20 项；含 `r6_tls_scheduler` 10 组、`discover_response_plist` | **20/20 通过**（多次实跑 1.13–2.41 s） |
| `firmware/build/esp32s3/usb_ncm_r6_dual_default_check` | R6 基础 defaults，`DUAL_SLOT` 未设置 | 最终重建成功，`s3_bridge_usb_ncm.bin` **981,536 B**，sha256 `70383d767b2e81c08b99aa6849a924a7a3ddc9fbbab4f58ceaef1191a2c08a2c`；`single_slot=0x820`、无 `tls_slots` 符号 |
| `firmware/build/esp32s3/usb_ncm_r6_dual_candidate` | 基础 defaults + `sdkconfig.usb_r6_dual.defaults`，`DUAL_SLOT=y`，含 `close(conn_id)` 修正 | 最终重建成功，`s3_bridge_usb_ncm.bin` **984,800 B**，sha256 `81b1fe0c3342690a31635bb139337e51566a077c4cec7d10b272f36dfba7f20f` |
| `firmware/build/esp32s3/awdl_airdrop_tls_r6_slot_check` | 主 E15 storage 配置（失败摘要关、trace 开、DUAL 关） | 编译成功，`s3_airdrop_bridge.bin` 904,272 B，sha256 `fd850b3c96a1c9c09523258d9a3ce52fab8073246579c319a1bb19efed8ab531` |
| `firmware/build/esp32s3/awdl_airdrop_tls_r6_dual_e15_check` | 主 E15 storage + DUAL 开（失败摘要关），含 `close(conn_id)` 修正 | 最终重建成功，`s3_airdrop_bridge.bin` 905,952 B，sha256 `a8d1eb37bcac68de9e4c4f3cd71c0f2ec0fa7ece8def981d0013d233193a4ca5`；确认条件编译警告已清除 |

候选 `usb_ncm_r6_dual_candidate` 的 `sdkconfig` 已核实：`DUAL_SLOT=y`、固定实例（`RANDOM_SERVICE_ID` 未设）、`FAILURE_SUMMARY=y`、`QUIET_FRAME_LOGS=y`、`SHORT_REQUEST_POLL=y`、`FINAL_FLIGHT_IMMEDIATE` 未设、`TLS_TRACE` 未设、`UPLOAD_STREAM_STORAGE=y`。默认检查仍为 `DUAL_SLOT` 未设。ELF 静态符号：默认 `single_slot=0x820`；双槽 `tls_slots=0x1040`、共享 `tls_shared_config=0x90` / `tls_shared_private_key=0x228` / `tls_shared_certificate=0x3b8`、`tls_scheduler=0x70`；`request_buffer=0x4000`、`decoded_body=0x2000` 未复制。双槽候选较默认检查多约 3.2 KB 镜像、共享/槽结构约 +4 KB 静态 BSS，**每槽 mbedTLS heap 峰值和运行时最大连续块仍必须在实机测量**。

构建日志位于 `logs/r6_dual_*_build.log` 等（环境未设置 `ESP_ROM_ELF_DIR` 导致 addr2line 提示，不影响成功产出；修改的 `airdrop_tls.c`/`r6_tls_scheduler.c` 未报告警告；既有 `awdl_echo.c` quiet 配置 warning 不变）。§10.2 的结论本身全部来自编译/主机测试；在这些检查通过后，用户另行明确授权烧录该候选做短时启动采集，结果见 §10.3。

### 10.3 短时启动烧录/采集结果（2026-12-23，已获用户明确授权）

- **烧录**：仅按授权烧录最终 `usb_ncm_r6_dual_candidate`（984,800 B，sha256 `81b1fe0c…7f20f`）；esptool COM4 写入 bootloader/partition/app 成功，`Verifying written data... Hash of data verified.`，日志 `logs/r6_dual_candidate_flash.log`。未烧录 default check/E15 产物。
- **8 s 采集**：`tools/capture_m4b.py --port COM4 --baud 115200 --duration 8 --output logs/r6_dual_candidate_boot8.log`，共150行；`rst:0x1 (POWERON)` 启动到应用完成，**无 panic/重启/看门狗/分配失败**。
- **初始化证据**：约865 ms 出现 `TLS-SHARED-CONFIG ready=1 session_slots=2`、`AIRDROP-TLS-LISTEN mode=dual-slot ready port=8771 identity=lab-self-signed-invalid profile=anonymous-lab`、`TLS_CONFIG mode=dual-slot IN_CONTENT_LEN=8192 OUT_CONTENT_LEN=4096 IN_CONFIG=8192 OUT_CONFIG=4096 FREERTOS_HZ=1000 reserve=106496`；`USB CDC-NCM ready at http://192.168.73.1/`、DHCP 分配 `192.168.73.2`；AirDrop Receiver active（channel=6/port=8771）；AWDL Echo driver 成功、late 约1–53 µs，无失败（`failed=0 last_error=0`）。
- **启动堆（约5.8 s）**：`heap=151,032 B`、`min_heap=146,904 B`、`largest_internal_block=106,496 B`。与上一静默回退镜像启动采集（158,216/156,520/114,688 B，时间点相近但构建不同）相比约少 7,184 B/9,616 B/8,192 B；属预期新增共享/槽静态与初始化的量级，**尚不能代表活跃握手/上传期余量**。空闲最大连续块 106,496 B 仍大于 98,304 B 完整工作区，但该数值仅为启动空闲点。
- **证据边界**：8 s 内只看到邻近 AWDL peer `0a:ab:21:39:ee:a3`（RSSI -73，plan 3/16）与周期 Echo/Advertisement；**没有 AIRDROP-TLS-CONNECTED、TLS-SLOT-SETUP-FAIL、TLS-RESULT 或 AIRDROP-TLS-FAIL-SUMMARY，没有 iPhone/TCP/TLS/Discover/Ask/Upload，也没有真实两槽并发或 Upload 驱逐**。因此本次只证明候选在板卡上能正常上电、初始化共享 TLS/两槽 listener、USB NCM 与 AWDL 广播/Echo 并保持8 s稳定；**不是可靠性改善或端到端验收**。

### 10.4 120 s 冷启动对照结果（2026-12-23，用户确认就绪后）

- **第1次采集（无效/空闲）**：`logs/r6_dual_candidate_round1_cold.log`，254 行；用户反馈本轮尚未开始操作/准备重来。日志无 mDNS 查询/TCP/TLS（TLS结果为0），仅稳定启动/双槽监听、中段 peer `0a:ab:21:39:ee:a3` 的 AWDL Echo 与稳定堆（151,032/min146,744/largest106,496 B）；仅作120 s空闲烟测，不计对照。
- **第2次采集（有效单轮成功）**：`logs/r6_dual_candidate_round2_cold.log`，609 行/120 s；用户确认 iPhone **看到 `s3bridge` 且显示发送成功**。目标 peer `d2:64:ec:12:af:9e`（RSSI -45，plan3/16）约847 ms出现并建立邻居；双槽初始化正常，无 panic/看门狗/ALLOC-FAIL，AWDL Echo `failed/last_error` 全为0。
- **阶段结果**：
  - 前3次握手均 `tls=0 status=-80 reason=handshake_error`：`slot0 conn1`（dur1039ms，tx4/1382 rx3/1496）、`slot0 conn2`（dur2099ms，tx4/1382 rx2/1496）、`slot1 conn3`（dur2076ms，同形态）；`TLS-SLOT-SETUP-FAIL=0`。
  - `conn4 slot0`：约15.336s `AIRDROP-TLS-CONNECTED`（TLS1.2/ECDHE-RSA-AES256-GCM-SHA384/自签实验），约16.344s `/Discover 200` 158B（请求chunked解码4029→3918B）。
  - `conn5 slot1`：约26.883s握手完成，约34.184s `/Ask 200`（wire4419→decoded4406B，plist valid=1，response111B）。
  - `conn6 slot1`：约38.439s握手完成；约39.353s `AIRDROP-UPLOAD-WORKSPACE mode=compact body_limit=24576 dict=32768 free=135864 largest=90112`；upload `wire5906→body5893`；`STORAGE-FILE ok bytes=65536 sha256=f0a3a4299328c597af0b56eaec469cd984b24aea6b5af3cfaa321e63e76d7033 readback=ok`、`STORAGE-META ok`、`AIRDROP-UPLOAD-STORAGE-OK files=2 bytes=65765`、`tls=1 status=0 reason=http_done`，约44.166s结束。
  - 采集后只读查询 USB API：`/api/airdrop` available=true/size65536/同哈希；下载保存 65,536 B、SHA-256 同为 `f0a3…7033`（未在120s窗口内留下 STORAGE-DOWNLOAD 日志）。
- **内存**：启动约5.85s时 `heap=150,432/min=122,680/largest=106,496 B`；上传处理约41.19s时 `heap=79,012/min=75,368/largest=34,816 B`；结束后恢复 `heap=150,408 B`，全程最低 `min_heap=62,428 B`（比旧固定实例成功轮记录的66,244 B低约3,816 B），无分配失败；紧凑工作区仍被触发，不足以证明内存余量充足。
- **并发判断**：两槽在实际流程中都被调度并成功处理连接（slot0: conn1/2/4；slot1: conn3/5/6），这证明双槽路径在真实 iPhone 匿名流程上可用；但本轮是低开销里程碑日志，未记录每个槽的 accept/open 时刻，**不能确认出现过两个活跃槽同时等待的真正重叠**，也没有 `evicted_upload`（Upload开始时无被动槽）或准入拒绝计数。初始三次握手仍失败，故不能把本轮成功归因于并发消除HOL，也不能声称窗口问题解决。
- **总体判断**：这是双槽opt-in候选的首个有效单轮端到端成功：iPhone 用户确认发送成功，串口覆盖Discover/Ask/Upload/回读，USB API+下载SHA-256一致；但仍是匿名自签、单文件、单轮、重试后成功，无三次连续、无取消/重试验收、无与基线的同条件多轮统计，M4未按最终口径完整通过、M5–M7未完成最终验收。

### 10.5 下一步（需再次明确授权）

1. **先补可观测性再复验**：为确认并发是否真的发生并量化 HOL，可在下一次获授权候选里加入低开销每槽生命周期日志/计数器（仅 accept/close/准入拒绝/evict 计数，不逐帧、不改变协议）。这是新固件改动，必须重新编译并另行获准烧录。
2. **建议固定实例多轮冷启动**：同 iPhone/位置、同65,536B文件、至少三次冷启动，记录每轮 UI/发送、Discover/Ask/Upload结果、各槽重叠时长/等待时长、最低堆/最大连续块、重试次数与哈希；不得用本轮单次成功宣称可靠。当前 min_heap 62,428 B 已接近历史低点，后续优化内存需保留回退条件。
3. 如果并发未实际发生，先核对内存准入/调度公平性；若并发发生但握手仍失败，则进入窗口调度/crypto独立的下一单变量，不修改本候选多个因素。继续烧录仍需用户明确确认；出现 panic/看门狗/分配失败或上传退化即回退静态镜像并保存日志。

---

## 11. iPhone UI 约 5 秒硬门禁（2026-12-23 用户反馈后的优先级修订）

### 11.1 门禁定义（以用户澄清为准）

- **计时起点**：用户在 iPhone 共享面板点选「隔空投送」。
- **计时终点**：目标 `s3bridge` **出现且可被选中**。
- **用户观测**：若约 **5 秒**内不能完成到“可选目标”这一阶段，iPhone 会显示“附件没有可共享的人”一类的无接收方状态。
- **范围纠正**：不是要求整个 Upload/保存也在5秒内完成；Ask/Upload吞吐与文件存储不是这项 UI 门禁的直接指标。此前把5秒误解为整条传输预算的分析作废，改以本节定义为准。
- **验收含义**：一次耗时44秒、依赖多次重试后才成功的传输，即使最终哈希一致，也**不满足 UI 可用性**；失败的5秒等待期不能被后面的成功撤销。首要目标从“最终能连通”改为“点选后约5秒内出现可选目标”，且需多次重复成立（建议至少3次独立尝试，在此之前不进入三次连续上传验收）。

### 11.2 用 round2 现有证据重新评估

本轮串口没有记录用户手指点选 AirDrop 的时刻，因此**无法直接算出本次 iPhone 屏幕的精确 UI 延迟**；但有可比较的设备侧上界/代理指标：

| 设备侧事件（来自 `logs/r6_dual_candidate_round2_cold.log`） | 时间（冷启动起） | 说明 |
|---|---|---|
| 目标 iPhone AWDL peer 首次出现（RSSI -45） | 约 0.85 s | 手机已处于 AWDL 活跃/发送态 |
| AWDL neighbor 创建、第一次 mDNS 公告发出 | 约 1.59 s | 广播发送成功，driver=ESP_OK |
| 前三次 TLS 握手失败（conn1/2/3） | 失败于约 3.74 / 10.00 / 13.16 s | 起点约 2.6 / 7.9 / 11.0 s；三次均只得ClientHello后-80，分别在 slot0/slot0/slot1 |
| 首次 TLS 握手成功（conn4 slot0） | **约 15.31 s** | 之前已浪费两槽上的三次机会 |
| 首次 `/Discover` HTTP 200 发出 | **约 16.34 s** | 从 peer 首次出现起约15.5 s；从首次广告约14.8 s |
| 后续 Ask 完成（conn5 slot1） | 约 34.18 s | 不属于 UI 5s 直接指标；可作为可靠性/锁时序背景 |
| Upload 结束（conn6 slot1） | 约 44.13 s | 不属于 UI 5s 直接指标 |

由此可确定：

1. **mDNS 公告本身在设备侧约1–2秒内就已完成**；若 UI 仅依赖收到一次 mDNS 公告，5秒门禁本该有充足余量。但用户实际仍频繁看到“无人可共享”，因此不能把 UI出现简化为“发出 mDNS 就够了”。luftlift 的 mDNS 注释也表明 `/Discover`（`flags` 的 DISCOVER_MAYBE）与是否能被 iPhone 显示/保留在 picker 相关，本轮应把 **TLS `/Discover` 成功**视为 UI 可得性的关键门槛来设计。
2. **真实的首次可用延迟问题在 TLS `/Discover`：**在目标 peer 已出现的前提下，设备直到约15.3秒才首次完成握手，约16.3秒才发出首个成功的 `/Discover 200`；前三次均错误。即使把用户点选时刻乐观地放在第一次 TCP 连接前后，也无法稳定满足5秒窗口。若用户更早点选，差距更大。
3. **双槽并发本身不能修5秒门禁：**本轮有三个初始失败（分别在 slot0 与 slot1）之后才成功；slot 的轮转和2槽并不能让单次握手更快完成，也不能阻止初始 flight 失败。双槽只可能在一部手机同时发起多条连接时减少队头阻塞，但目前的瓶颈首先在首条 `/Discover` 路径完成太慢。
4. Ask/Upload 的长时间停顿（Ask header到body约6.3s等）对“目标可选”门禁不一定直接相关，记录为后续可靠性问题，不与5秒 UI 门禁混为一谈。

### 11.3 建议的最小诊断与单变量优先级（未实施、未烧录）

1. **冻结下一轮120秒大循环**：在未把首次 `/Discover` 成功压进5秒前，继续长跑只会得到“先失败再成功”的混合结果，无法指导 UI 修复；也不应把某次 round2 最终成功当作门禁达标。
2. **先生成一次低开销 UI-latency 诊断候选（需另获授权才能烧录）**：仅记录关键绝对时间到 RAM，在连接关闭/每轮结束时输出一行汇总，不在热路径逐帧UART。至少记录：
   - 用户/AWDL侧：首次目标 peer MIF、首次 Announcement 实际提交、首个 mDNS 查询/应答；
   - 每个槽 conn：accept、第一次可读/ClientHello首字节、初始 ServerHello..SHD 各帧首次入队和实际 flush/窗口、收到 CKE 的时刻、CCS/Finished 提交与窗口、TLS_UP；
   - 首个 `/Discover` 请求头完整、响应入队时间、iPhone ACK/下一条记录时间；
   - 若可由用户同时记录“点击隔空投送”的秒数/录屏，就能把设备侧的 peer→Discover 延迟对齐到真实 UI 5秒。
3. **首选第一个单变量（待诊断确认后二选一，不混合）：**
   - **A. 缩短/加速服务器初始握手 flight**：本轮前三次失败均为服务器已发完 `tx=4/1382`、客户端仅回报 ClientHello 后无CKE；优先调查为何初始4帧没有换来CKE（窗口内提交时序/重传/跨窗），以及服务器证书由 RSA-2048 换为 ECDSA P-256 是否能减少证书帧数、签名等待和窗口占用。luftlift 用 rcgen 默认 ECDSA 自签证书在 iPhone 上可工作，说明该方向有开源依据；但本项目必须在目标 iOS Everyone profile 上单变量验证，不能直接假定。
   - **B. 首条 `/Discover` 连接的低延迟队列/重传策略**：例如减少初始 flight 同步阻塞开销、确保前两次连接窗口内尽快完成；不通过混改 mDNS TTL/flags 或加槽数来掩盖。
   具体先选A还是B由延迟汇总/窗口时间线决定；任一改动前先理论分析、主机测试与交叉编译，烧录仍需用户明确确认。
4. **验收标准改写**：以“用户点隔空投送→屏幕出现可选 `s3bridge` ≤约5秒”为主指标；设备侧代理为从 relevant peer/mDNS可通信起至 `/Discover 200` 发出应显著小于5秒并留余量（目标先定 ≤2–3秒级设备侧，具体由下轮测量校准）。至少多次重复（建议≥3次同条件）均满足，再用三次连续上传/取消/哈希作为后续可靠性验收。任何“超过5秒才成功”的轮次按 UI 门禁失败记录，不记作可用成功。

### 11.4 面向“又快又稳”的代码级工程杠杆（分析，不代表已修改）

- **当前 `SPLIT_FLIGHT` 按设计增加握手跨窗数**：`awdl_netif.c:536-563` 对新服务器握手 flight 每窗最多发 2 帧，其余用 `flight_hold_until_us = now + 500000` 留到后续窗口。R6 的初始 flight 是4帧（96+939+338+9=1382 B），因此仅初始 flight 就被强制拆到至少2个 channel-6 窗口；若每窗机会间隔约1秒，这是 5 秒 UI 门禁的硬延迟来源之一。该策略早期用于缓解丢窗，现在需要作为延迟变量重新评估。
- **同窗快速通道是全局状态**：`awdl_netif.c:100-109,400-489` 的 `fast_post_flight_active`/`final_flight_*` 是全局字段；在两槽/多连接场景下应按端口或槽隔离，且快速提交仍需落在 `same_window_until_us` 之前。需测清最终 flight 晚于窗口边界时是否有确定性的下一窗路径。
- **关键窗口内存在非必要无线/串口工作**：每个 peer 窗口的 `echo_task` 仍发送 MIF、Advertisement、NS、Echo（每帧间 `DATA_GAP_MS=2`），并打印逐窗 `AWDL-ADVERT-TX`/`AWDL-ECHO-TX` INFO 行，这些日志不都受 `QUIET_FRAME_LOGS` 抑制。为了5秒门禁，在 `/Discover` 握手的有限窗口内应做明确的 priority budget：握手/TCP ACK优先，周期消息和日志让位或延后，而不是让日志和周期帧决定关键帧何时上窗。
- **连接复用可减少整条流程的握手次数**：round2 日志 `L278` 显示 iPhone 的 `/Ask` 请求头实际发送 `Connection: keep-alive`，而本实现响应固定 `Connection: close` 并关闭连接，随后 iPhone 另开连接做 Upload。若正确支持同一 TLS 连接的下一 HTTP 请求（有界等待/超时、仍按单 HTTP 引擎），可能省掉一次完整握手；这优化总流程速度/稳定性，但不改变首次 `/Discover` 的5秒 UI 门禁，需单独验证。
- **加密与证书成本**：当前使用 RSA-2048 自签证书（TLS1.2/ECDHE-RSA-AES256-GCM-SHA384），旧 trace 曾记录 RSA 签名约0.5秒；ECDSA P-256 自签证书的证书/SKE签名更小更快，参考开源 luftlift/rcgen 可在 iPhone 上工作。它可缩短 flight 与签名等待，但若 `SPLIT_FLIGHT` 仍限2帧/窗，单靠换证书无法消除至少两窗的初始 flight；因此两者要分开测量再决定组合。
- **推荐顺序**：先用低开销时序汇总确定每个失败/成功连接在哪个窗口发了哪些帧、等待多少周期；再（单独）验证 ECDSA P-256 证书、放开/改写每窗 flight 预算、清理关键路径日志与周期帧争用。每步只有在上一步的指标改善且不破坏其他阶段时才叠加；双槽并发保留为次级 HOL 手段，不当作5秒修复。

### 11.5 低开销 UI latency 探针诊断候选（已实现并编译，未烧录）

- **默认关闭选项**：`CONFIG_BRIDGE_AIRDROP_UI_LATENCY_PROBE`（主/实验 Kconfig，default n，依赖 `CONFIG_BRIDGE_AIRDROP_TLS_DUAL_SLOT`）；显式诊断 overlay `experiments/usb_ncm/sdkconfig.usb_r6_dual_probe.defaults` 同时启用 `TLS_DUAL_SLOT=y` 与 `UI_LATENCY_PROBE=y`，R6基础 defaults 不变。
- **数据采集（仅 RAM，热路径不打 UART）**：每槽 `tls_slot_t` 新增 `probe_accept_us/first_rx_us/first_tx_us/handshake_done_us/request_done_us/response_us/close_us/tx_calls/rx_calls/route`。`BIO` 回调仅记首次成功收/发时间和调用计数；`dual_slot_setup` 记 accept；`dual_handshake_step` 握手成功记 `handshake_done_us`；`serve_http` 在完整请求到达/响应成功提交时记 `request_done_us`、`response_us`（Discover/Ask）；`serve_upload`/`send_upload_status` 同样记录 Upload 请求完成/响应提交；`dual_slot_close` 在释放槽前输出一次汇总。
- **输出格式（每连接仅关闭时一行）**：`AIRDROP-UI-LATENCY slot=.. conn=.. port=.. route=discover|ask|upload|other|none accept_us=.. first_rx_us=.. first_tx_us=.. hs_done_us=.. req_done_us=.. resp_us=.. close_us=.. accept_to_rx_ms=.. rx_to_hs_ms=.. hs_to_req_ms=.. req_to_resp_ms=.. accept_to_resp_ms=.. tx_calls=.. rx_calls=.. tls=.. status=.. reason=..`。绝对时间戳（µs，基于 `esp_timer_get_time()`）可与同日志的 `AWDL-ADVERT-TX`/`AWDL-ECHO-TX sched/actual`、`peer=`、`AWDL-MDNS-QUERY` 里程碑对齐；失败连接也能看到 accept→首ClientHello→首服务器发送→关闭，用于判断是否跨窗/客户端未回CKE。
- **候选构建（2026-12-23）**：`firmware/build/esp32s3/usb_ncm_r6_dual_probe_candidate/s3_bridge_usb_ncm.bin`，**986,672 B**，sha256 `b9f2a68084cdbb40baf996a7dc4cb2c2fe9c057e441e2e9ab461ec7cb3ad275f`；sdkconfig 核实 `TLS_DUAL_SLOT=y`、`UI_LATENCY_PROBE=y`、固定实例、`FAILURE_SUMMARY=y`、`QUIET_FRAME_LOGS=y`。默认检查、E15 单槽与 E15+dual 检查均仍编译通过；已烧录的 `usb_ncm_r6_dual_candidate` 文件未被覆盖（仍984,800 B/sha 81b1fe0c…7f20f）。
- **状态与限制**：仅编译验证，**未烧录**；探针只在双槽开启时编译/启用。每个连接关闭时多一行 UART（~350字符，115200 baud约30 ms）；这发生在连接收尾而非握手中间，但仍是诊断候选的轻微开销，不能把该候选当作最终性能版本。探针不采集 AWDL 无线层每帧实际 flush 时间，只到 mbedTLS BIO/esp_timer时间；若需每窗帧级时间，后续再增加 awdl_netif 环形时间戳。**下一步需用户明确同意后才烧录该探针候选做短时 UI-latency 采集。**

### 11.6 探针候选首次短时实测（2026-12-23）

- **烧录/启动**：用户同意后，探针候选 `usb_ncm_r6_dual_probe_candidate`（986,672 B，sha256 `b9f2a68084cdbb40baf996a7dc4cb2c2fe9c057e441e2e9ab461ec7cb3ad275f`）经 COM4 写入并 `Hash of data verified`；8 s 启动自检正常（`TLS-SHARED-CONFIG ready=1 session_slots=2`、`AIRDROP-TLS-LISTEN mode=dual-slot`、heap150,888/min146,760/largest106,496 B、无panic）。随后在用户确认就绪后做 60 s RTS 冷启动采集 `logs/r6_dual_probe_ui_round1.log`（396行）。
- **用户屏幕结果**：**没看到 `s3bridge`，iPhone 显示“没有可共享的人”**；本轮共记录 `AIRDROP-HTTP-200=0`、`Ask/Upload=0`，与 `/Discover` 必须先于目标展示的规则一致。
- **mDNS/发现阶段时间线**：目标 iPhone peer `d2:64:ec:12:af:9e`（RSSI -38）约7.97 s首次出现（此前2.61 s有邻近 peer `0a:ab:21:39:ee:a3`）；d2 先后在约9.53/10.58/12.73/14.78/17.96/21.10 s发出6次 mDNS 查询（PTR/TXT 等），本机 `AWDL-MDNS-REPLY` 6次均 `driver=ESP_OK failures=0`，但 iPhone仍反复查询；首个目标邻居/首个TCP SYN 约13.72 s，首次 accept 14.34 s。即从目标peer首次出现到首次accept约 **6.37 s**，从首个mDNS查询到accept约 **4.82 s**。说明 **发现阶段本身已超过或吃掉大部分5秒预算**：立即发送的组播mDNS应答虽到驱动成功，并未及时让 iPhone 完成解析；不能继续只盯TLS而忽略发现应答的发送窗口/送达确认。
- **探针逐连接结果**（60 s内、双槽实际有重叠；`AIRDROP-UI-LATENCY` 7行已关闭连接，另有 conn8/9 TLS_UP在窗口结束前未关闭）：

| 连接/槽 | accept | accept→首RX / 首次TX | 握手完成 (dur) | HTTP阶段 | 关闭/结果 |
|---|---|---|---|---|---|
| conn1 slot0 | 14.343 s | +1 ms / +10 ms | 未完成（8.024 s timeout） | 无 | -26624 handshake_timeout；tx4/1382 rx3/1496（仅ClientHello，无CKE） |
| conn2 slot1 | 19.601 s | +1 ms / +8 ms | 21.829 s（**2.227 s**） | 收到99 B请求头后重置；http_wait1.982 s | -80 http_error，route=none |
| conn3 slot0 | 23.880 s | +1 ms / +4 ms | 26.015 s（**2.134 s**） | 无HTTP请求字节；8.014 s超时 | -26624 http_error，route=none |
| conn4 slot1 | 29.028 s | +6 ms / +12 ms | 32.288 s（**3.253 s**） | 无HTTP请求字节；9.808 s超时 | -26624 http_error，route=none |
| conn5 slot0 | 34.288 s | +1 ms / +10 ms | 36.505 s（**2.216 s**） | **TLS_UP→完整 /Discover 请求耗时5.65 s**；req_done 42.155 s；36 ms后RST，响应尚未写出 | -80 http_error，route=discover，resp=0 |
| conn6 slot1 | 42.151 s | +73 ms / +76 ms | 43.856 s（**1.631 s**） | 无HTTP请求字节；1.449 s后重置 | -80 http_error，route=none |
| conn7 slot0 | 44.780 s | +1 ms / +11 ms | 46.990 s（**2.208 s**） | 收到99 B请求头；3.089 s后重置 | -80 http_error，route=none |
| conn8 slot1 / conn9 slot0 | — | — | TLS_UP 52.598 s / 58.883 s；60 s窗口结束时尚未关闭/无探针汇总 | — | 继续重试/等待 |

- **关键发现**：
  1. **accept与首收发都很快（0–73 ms）**：`first_tx_us` 仅表示 mbedTLS 首次交给 lwIP，实际空中 flush 还需 `awdl_netif`；但它证明服务器不是“迟迟才开始响应”。
  2. **TLS握手多能成功，但耗时1.6–3.3 s/连接**（6次成功；conn1失败）；在5秒UI门禁里仍太重，且有三条连接根本没有HTTP请求、两条只收到99 B头。
  3. **conn5是“几乎成功”的关键样本**：握手36.505 s完成，完整 `/Discover` 请求到42.155 s才收齐（5.65 s），iPhone约36 ms后断开，代理来不及发送200；其后RST/write -80。结合用户看到“无人可共享”，说明iPhone在约5秒UI预算耗尽后放弃了这条连接。`req_done→resp` 为-1不是服务器慢，而是客户端先断开。
  4. **实际重叠已发生**：conn5(slot0) 与 conn6(slot1) 在42.151–42.191 s重叠约40 ms；conn6(slot1) 与 conn7(slot0) 在44.780–45.327 s重叠约547 ms。双槽协同运行且未panic，但仍0个Discover200，证明**并发本身不能替代5秒路径优化**。
  5. **内存/稳定**：探针轮全程 `min_heap≈99,284 B`（日志最低，未出现ALLOC-FAIL/panic/看门狗），两槽并发可运行；该数值仍明显高于危险线，但比启动空闲低，后续多轮仍须监测。
  6. **mDNS层重复查询与4.8–6.4 s发现延迟**是新确认的高优先级问题；`driver=ESP_OK`不等于iPhone收到响应；需要与TX窗口对齐并把应答/公告调度从“立即发送”改为在peer可用窗口内确定性提交，同时记录是否被iPhone缓存/接受。
- **下一步结论**：不再只改单一TLS变量。必须先解决**发现阶段（mDNS应答及时送达）**和**首条 `/Discover` 的首次完成延迟**两个串联环节；任何候选若不能把“target peer出现→accept→TLS_UP→/Discover200”整体压到约5秒内并多次复现，均不算通过。建议下一步先分析/修正mDNS应答的窗口调度并保留探针，然后用同一探针短测验证；TLS侧（证书/分窗/RSA）作为后续单变量。本轮未修改代码或再次烧录。

### 11.7 mDNS + HTTP Discover 深化诊断候选（2026-12-23，已编译，未烧录）

- **新增默认关闭选项**：`CONFIG_BRIDGE_AIRDROP_MDNS_LATENCY_PROBE`（主/实验Kconfig，default n，不改变响应策略）。显式 overlay `experiments/usb_ncm/sdkconfig.usb_r6_ui_deep_probe.defaults` 同时启用 `TLS_DUAL_SLOT=y`、`UI_LATENCY_PROBE=y`、`MDNS_LATENCY_PROBE=y`；基础 defaults 不变。
- **mDNS 每回复一行 `AWDL-MDNS-PROBE`**：`advert_request_t` 在 RAM 存软件 RX/enqueue 时间；`mdns_responder_task` 在 dequeue、`transmit_reply` 前/后记录时间并输出 `id/mask/rx_us/enq_us/deq_us/tx_begin_us/tx_end_us/rx_to_enq_ms/enq_to_deq_ms/deq_to_tx_ms/submit_ms/dns/frame/driver`。同日志仍含原有每个 `AWDL-MDNS-RX/Q/RR`（含 Known-Answer、TTL、类型）和 `AWDL-ECHO-TX sched/actual`，可直接对照是否在 peer 窗口及 T1→T5 外部反应。**`tx_begin/tx_end` 是 `transmit_reply`/`esp_wifi_80211_tx` 提交边界，不等同于 PHY 完成/空口 ACK**；尚未接 `esp_wifi_register_80211_tx_cb`。
- **HTTP/TLS 探针增强（复用 `UI_LATENCY_PROBE`）**：`tls_slot_t` 新增 `http_first_byte_us/http_headers_us/response_attempt_us/response_status`；收到完整HTTP头即提前标 `route=discover/ask/upload/other`（解决 conn2/7 只收99B头被记成 route=none）；`serve_http` 记录首字节、完整头、body完成、响应尝试时刻及 `tls_write_all` 返回状态；失败时也保留响应尝试/状态；`AIRDROP-HTTP-PROBE-ERR` 输出最多200字节可读请求文本。`AIRDROP-UI-LATENCY` 行扩展这些字段与 `accept_to_byte_ms`/`byte_to_headers_ms`。上传响应也记录 attempt/status。
- **构建**：新目录 `firmware/build/esp32s3/usb_ncm_r6_ui_deep_probe_candidate/s3_bridge_usb_ncm.bin`，**988,496 B**，sha256 `cbc801fe3adb1adbfad55087cefc94353f81e06e4f51dc6de00ee3392f6f0aff`；sdkconfig核实三开关均为 y、固定实例。默认 R6 检查重建通过（981,536 B，sha256 `60269f8945207e4d2d6af0232db81513aae3e1534e303d12d77af6d0be4afb0c`）；此前烧录的探针候选文件仍为986,672 B/sha `b9f2…275f` 未被覆盖。**未烧录新候选；当前板卡仍是上一版探针候选。**
- **限制/用途**：下一轮若获用户确认烧录该候选，应一次采集同时得到 T1–T4、peer窗口对照、每个 Query/Reply 的 RR/Known-Answer、以及 conn 级 HTTP/TLS 阶段与响应尝试状态；用这些证据区分“mDNS 记录不完整/应答未及时上窗/客户端正常刷新/HTTP层处理失败/客户端已超时”。仍不改变 mDNS 调度、证书或 TX 算法，避免混变量。

### 11.8 深化探针首轮实测：mDNS 应答被入队前的 UART 日志拖出窗口；Discover 只到 99B 头无 body

- **授权/结果**：用户同意后，深化候选（988,496 B，sha256 `cbc801fe…0aff`）经COM4烧录并 `Hash of data verified`；8 s启动正常（heap150,728/min146,600/largest106,496 B，无panic）。60 s采集 `logs/r6_ui_deep_probe_round1.log`（430行），用户反馈仍未看到`s3bridge`、显示“没有可共享的人”；无panic/ALLOC-FAIL/WDT。`HTTP 200=0`，`ASK/UPLOAD=0`；`TLS_UP`5次（含窗口末尾conn9）、关闭连接8个。
- **mDNS探针（6次查询/回复）**：

| # | 查询类型（已知答案） | 软件RX `rx_us` | RX→入队 | deq→driver提交 | driver提交相对最近AWDL-ECHO actual起点 | 结果 |
|---|---|---:|---:|---:|---:|---|
| 1 | PTR（已知PTR `f85b…` TTL4500；来自之前Announcement缓存） | 8.855 s | 30 ms | <1 ms | +57.3 ms | ESP_OK |
| 2 | PTR（已知PTR TTL120） | 9.902 s | 31 ms | <1 ms | +58.1 ms | ESP_OK |
| 3 | TXT `f85b…`（无已知答案） | 9.946 s | 53 ms | <1 ms | +123.1 ms | ESP_OK |
| 4 | PTR+TXT+A(s3bridge.local)（已知PTR TTL120） | 10.955 s | 68 ms | <1 ms | +95.9 ms | ESP_OK |
| 5 | PTR | 20.414 s | 40 ms | <1 ms | +73.1 ms | ESP_OK |
| 6 | PTR(+其他服务/主机名) | 47.669 s | 61 ms | <1 ms | +75.6 ms | ESP_OK |

  结论：① `mdns_responder_task` 一旦 dequeue 就立刻提交，deq→tx仅0–1ms，driver `ESP_OK`；**慢在 RX路径到入队：30–68ms**。② 现有`observe_mdns_packet()`在入队前同步打印 `AWDL-MDNS-RX`、每个 `MDNS-Q`、每个已知RR（115200 UART每行约8–10ms，查询4有5个问题+1个RR共7行）；实测入队延迟随日志行数/排队增长（30→68ms）。③ 回复提交发生在 Echo/MIF actual 起点后 **57–123ms**，而 `echo_task` 窗口预算为 `aw_period_tu(16) × presence_mode × 1024µs`，并留4ms guard；窗口长度未在本轮日志打印（presence_mode未知），但回复明显已落入窗口尾/下一窗间隙，极易错过peer可接收时段。④ iPhone 第1次查询前已经缓存PTR（TTL4500），后续一直携带PTR Known-Answer；它先问PTR、再问TXT、再同时问PTR+TXT+A，说明 **PTR和公告部分可达，但查询应答因发送时机太晚未被用于解析**；不能把重复查询简单当丢包。⑤ 下一步首要修复：**把mDNS RX路径的全部INFO日志移出入队前热路径（RAM缓冲/延后到应答提交后）**，并记录`window_len/usable_end`，让应答在收到查询后数毫秒内且在peer窗口内确定性发送；不要先改TLS参数。
- **TLS/HTTP探针（关闭的8个连接，含route与响应尝试）**：

| conn/槽 | accept | 首次RX/TX | TLS_UP（耗时） | 首HTTP字节 / 头完整 | 结果 |
|---|---|---:|---:|---|---|
| conn1 slot0 | 10.939 s | +1 ms / +12 ms | 13.192 s（2.251 s） | 14.134 s / 14.134 s（TLS后942 ms） | route=discover；`HTTP-PROBE-ERR`完整99B头：`POST /Discover HTTP/1.1\r\nUser-Agent: AirDrop/1.0\r\nConnection: close\r\nTransfer-Encoding: chunked\r\n\r\n`；**无body**，15.263 s关闭，-80（req/resp attempt=0） |
| conn2 slot1 | 15.158 s | +1 ms / +151 ms | 17.369 s（2.210 s） | 18.316 s / 18.316 s（+947 ms） | route=discover；同样仅99B头、无body；服务端等body约7.09 s后-26624超时（req/resp attempt=0） |
| conn3 slot0 | 23.524 s | +2 ms / +8 ms | 未完成 | 无 | -80 handshake_error，25.629 s关闭（tx4/1382 rx3/1496） |
| conn4 slot1 | 27.716 s | +34 ms / +38 ms | 未完成 | 无 | -80 handshake_error，30.994 s关闭 |
| conn5 slot1 | 31.034 s | +1 ms / +4 ms | 未完成 | 无 | 39.058 s握手超时-26624（8.02 s） |
| conn6 slot0 | 38.233 s | 无 | 未完成 | 无 | 46.253 s握手超时-26624（8.02 s） |
| conn7 slot1 | 42.416 s | +6 ms / +13 ms | 44.630 s（2.207 s） | 45.559 s / 45.559 s（TLS后930 ms） | route=discover；只到99B头无body；52.667 s服务端-26624超时（req/resp attempt=0） |
| conn8 slot0 | 46.593 s | +3 ms / +8 ms | 50.928 s（4.332 s） | 无 | 52.760 s -80（1.83 s后客户端重置） |
| conn9 slot1 | — | — | TLS_UP 55.464 s | 60 s结束时未关闭 | 无UI-LATENCY行 |

  结论：① **3个成功进入HTTP层的连接（conn1/2/7）均只收到完整99B `/Discover` 头，之后chunked body从未到达**；conn1完整头日志证明请求头本身是“POST /Discover HTTP/1.1 / AirDrop/1.0 / Connection: close / Transfer-Encoding: chunked”，没有畸形。② 服务端未产生响应尝试（`resp_attempt_us=0`），不是响应内容错误或响应发送慢；瓶颈在请求头之后至body完成的链路（Phone在UI超时/重试中未发body，或客户端数据在AWDL/ACK路径停滞，需下一步区分）。③ `TLS_UP→首HTTP字节`三次均约 **0.93–0.95 s**（conn1/2/7），`accept→TLS_UP`成功时约2.21–2.25 s（conn8 4.33 s），与首个mDNS查询8.855 s→首accept10.939 s（2.08 s）→首header14.134 s累计 **约5.28 s**，与5秒UI超时吻合；如果用户点选约8.8 s，UI约13.8 s到期，conn1之后的重试已晚。④ 本轮**优先修复mDNS入队前日志延迟**并验证body是否随之补齐；若mDNS/握手总时长降到5秒内后仍只发99B头，再单独排查HTTP body/TCP ACK；不要先把问题都归到TLS或直接改算法。⑤ 探针限制：T4仍是esp_wifi_80211_tx提交返回，不是PHY完成；首次实测显示驱动调用<1ms，故未测真实空口完成时间不影响“入队延迟已越窗”的主结论。

### 11.9 Experiment B：仅把 mDNS RX 热路径日志异步化（严格单变量，已编译，未烧录）

- **A/B定义**：实验A（基线）为当前板上深化诊断候选 `cbc801fe…0aff` 及其日志 `logs/r6_ui_deep_probe_round1.log`；实验B仅把 `observe_mdns_packet()` RX 热路径的同步 UART 日志移出，其他全部不动：不改 mDNS 报文构造、不改 `mdns_responder_task`/`echo_task` 调度、不改 TLS/TCP/双槽。**不把日志级别从 INFO 改 DEBUG 当作修复。**
- **实现**：新增默认关闭 `CONFIG_BRIDGE_AIRDROP_MDNS_ASYNC_LOGS`（主/实验Kconfig，依赖 `MDNS_LATENCY_PROBE`）。B 开启时：
  - 在 `awdl_echo_start()` 创建**独立**调试队列（深度16，每事件最多224字符）与低优先级 `mdns_debug_task`（priority1，stack4096）；初始化失败则返回错误；与应答队列 `advert.queue` 完全独立。
  - `MDNS_RX_LOG` 宏把 RX 路径中的 `AWDL-MDNS-RX`、所有 `AWDL-MDNS-Q`、Known-Answer/peer reply `AWDL-MDNS-RR`、`AWDL-MDNS-QUERY`、`AWDL-MDNS-MALFORMED` 行格式化为 RAM 字符串，用 `xQueueSend(...,0)` **非阻塞**提交给调试队列；队列满或未建立只 `++mdns_debug_drops`，绝不阻塞 RX/应答入队。调试任务只负责异步 UART 输出；`AWDL-MDNS-ASYNC drops=` 可在收尾/SYSTEM摘要看到。
  - 保留原有解析、计数、`advert.queue` 入队、responder dequeue/提交与 `AWDL-MDNS-PROBE` 字段不变（除移动日志时机外）。没有修改 `mdns_responder_task` 或任何窗口调度。
- **构建**：overlay `experiments/usb_ncm/sdkconfig.usb_r6_mdns_async_logs.defaults`（`TLS_DUAL_SLOT=y`、`UI_LATENCY_PROBE=y`、`MDNS_LATENCY_PROBE=y`、`MDNS_ASYNC_LOGS=y`）；候选 `firmware/build/esp32s3/usb_ncm_r6_mdns_async_logs_candidate/s3_bridge_usb_ncm.bin`：**988,624 B**，sha256 `0ed9212fa88a8ed2bceb589611f414c9e0c835ea2ba564676d2b08d38868a489`；默认检查（async off）重建通过；A基线镜像仍为988,496 B/`cbc801fe…0aff` 未覆盖。**B未烧录。**
- **验证计划**：A/B各做至少多次（建议3次）同条件RTS冷启动+用户就绪后点选，最好交错，避免把AWDL随机调度差当收益。重点比较：RX→enqueue（期望数ms以内）、dequeue→driver submit（应保持0–1ms）、回复提交相对Echo actual/是否进入实际可用窗口、PTR/TXT/SRV/A解析是否收敛、首个SYN/accept是否提前、首HTTP头/chunked body是否到齐、UI是否≤5秒出现目标。单次成功/失败不作因果结论。
- **本轮严格边界/未混入项**：为保持B唯一变量，没有在B中加入窗口 `peer_id/window_start/usable_end/remaining` 元数据与TCP层计数器。前置测量已表明：`echo_actual`可能不等于peer可用窗口起点，且本轮未打印`presence_mode/window_until`，所以“+57–123ms即错过窗口”只是强嫌疑而非精确定论；下一轮应单独增加精确窗口元数据（或在B结果出来后作为观测层）并区分驱动接受、MAC实际发射、对端收到。同样尚未增加`TCP_RX_SEGMENTS/BYTES/DUP_ACK/RETRANSMIT`及`FIRST_BODY_BYTE/LAST_RX_BYTE/PEER_FIN/RST`；现有日志只能证明“服务端未收到body”，不能证明iPhone未发送。错误码也应结合API返回位置解释：`-26624`为mbedTLS timeout常量；`-80`通常为peer fatal alert/关闭，不等同于同一个超时。

### 11.10 Experiment B 多轮 A/B 实测结果（2026-12-23，交错 A1/B1/A2/B2/A3/B3）

- **方法/状态**：A=深化探针候选（`cbc801fe…0aff`，同步日志）；B=仅异步化 mDNS RX 日志（`0ed9212f…a489`，增加独立队列depth16+低优先级任务priority1/stack4096）。A/B交错各3轮，每轮RTS冷启动+用户就绪后约60 s采集；B第1轮后曾切回A、再B、再A、再B，最终板上为B候选。日志：A1=`r6_ui_deep_probe_round1.log`、A2=`r6_ab_a_round2.log`、A3=`r6_ab_a_round3.log`；B1=`r6_mdns_async_logs_b_round1.log`、B2=`r6_ab_b_round2.log`、B3=`r6_ab_b_round3.log`（均在`logs/`）。所有轮无panic/WDT/ALLOC-FAIL；B启动heap142,584/min138,280/largest98,304 B，较A（150,728/146,600/106,496 B）低约8 KiB，来自额外诊断队列/任务栈；收尾drops摘要行未被采集到，但B各轮QUERY/PROBE行数量一致，未见缺行。
- **用户UI结果（门禁）**：A1=无s3bridge/提示无可共享；A2=“刚开始没有，等了很长时间才出现”（出现但远超5s）；A3=无/提示无可共享。B1、B2、B3均=无s3bridge/提示无可共享。**两臂UI合格均0/3；B未改善UI门禁，六轮均无Ask/Upload。**

| 轮次 | mDNS查询/回复数 | RX→入队ms（逐次） | 回复提交相对Echo actual偏移ms（逐次） | TLS_UP | HTTP200 | 首查询→首accept | 首查询→首Discover200 | accept→Discover200 |
|---|---:|---|---|---:|---:|---:|---:|---:|
| A1 | 6 | 30/31/53/68/40/61 | 57.3/58.1/123.1/95.9/73.1/75.6 | 5 | 0 | 2.084 s | 无 | — |
| A2 | 7 | 8/8/27/20/61/40/40 | 38/53.7/70.8/36.9/110.9/1130.9/85.3 | 1 | 1 | 8.378 s | 15.742 s | 3.054 s |
| A3 | 6 | 20/38/52/40/50/63 | 53.9/71.6/137.6/86.4/77.6/79.2 | 5 | 2 | 2.102 s | 36.732 s | 3.186 s |
| B1 | 4 | 0/0/0/0 | 31.1/32.8/30.3/27.7 | 4 | 2 | 9.464 s | 12.628 s | 3.164 s |
| B2 | 4 | 0/0/0/0 | 35/28.8/80.3/20.5 | 5 | 1 | 2.071 s | 46.157 s | 3.171 s |
| B3 | 6 | 0/0/0/0 | 23.9/26.9/25.7/78.2/34/24.3 | 5 | 1 | 6.298 s | 41.959 s | 3.173 s |

（ms取日志整数毫秒字段，故B的RX→入队显示0表示<1ms；首查询→首响应只在有`route=discover/resp_us>0`时列出；A2第七次偏移1130.9ms为跨很久无Echo的近邻参考，不能代表正常窗口对齐。）
- **可归因结论**：① **异步日志确实解决了它该解决的问题**：A的RX→入队8–68ms，B三轮全部<1ms；deq→driver提交各轮均<1ms。回复提交相对Echo actual从A典型的54–138ms降到B典型的20–35ms（B2有一次80.3ms、B3一次78.2ms，仍有离群）。② 但 **driver提交更早没有转化为UI可用**：B与A的HTTP200出现频率接近（A共3次、B共4次，各轮波动大），且均为晚到：首查询→首HTTP200最短B2约5.24s、A3约5.29s，均超过5s门禁（A2/B1/B3更晚7–42s），没有一次Ask/Upload；两臂UI成功均0/3。③ **accept→Discover200稳定约3.05–3.19s**（不受B影响，符合只改日志的预期），其中TLS握手约2.2s、TLS_UP到首HTTP头/请求完成约0.93–0.97s；即使mDNS查询→accept做到最佳约2.07s，合计仍约5.24s，超出门禁约0.24s且无余量。④ 因此下一步**不能继续只动mDNS应答日志**；必须在“查询→accept”的不稳定延迟与“accept→Discover200约3.1s”上分别取得收益。异步日志可作为保留的干净观测基础。
- **边界/下一步**：n=3/臂、无随机盲测统计功效；不得声称B提高可靠性或精确窗口已确认。仍缺 `peer_id/window_start/usable_end/guard/remaining` 元数据与TCP层`RX_SEGMENTS/BYTES/DUP_ACK/RETRANSMIT/FIN/RST`计数；现有“无body”只能说明服务端未收到body，不能断言iPhone未发送。建议下一候选先增强**纯观测层**：精确窗口元数据（含presence_mode、usable_end、提交是否在窗口内、实际TX完成回调若能安全获取）和TCP入站/ACK计数；随后以单变量优化 `accept→Discover200` 中的TLS/HTTP等待（约3.1s）或降低mDNS→accept的2–9s波动；不要同时改TLS/TCP/双槽。
