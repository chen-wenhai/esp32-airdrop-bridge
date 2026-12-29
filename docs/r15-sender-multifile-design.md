# R15 Sender 多文件发送设计（设计稿，尚未实现）

> 状态：**仅设计**。当前固件与 Web Sender 仍是单文件暂存/发送；本文件不表示多文件 Sender 已实现或已在 iPhone 上验证。实现时必须先完成主机测试、ESP-IDF 构建与真实 iPhone 互操作验证，不得把本设计的字段/流程当作 Apple 官方规范。

## 1. 当前基线

- 浏览器一次选择一个文件，`POST /api/airdrop-send/file` 将整个文件写入单块 PSRAM 缓冲。
- 上限 `AIRDROP_SENDER_SERVICE_MAX_FILE_BYTES = 4 MiB`，不写 Flash；同一时刻只允许一个 Sender 作业，并与 Receiver relay 互斥。
- `/Ask` 的 `Files` 数组只有 1 项，`FileBomPath`/`FileName`/`FileType`/`FileSize` 来自该文件；TransferID 同一作业内一致。
- `/Upload` 为一个 CPIO 归档：`.` 目录项、一个主文件、`TRAILER!!!`，以 128 KiB stored dvzip 块封装；`TotalBytes` 为 dvzip 总字节数。
- 完成判定是 `/Upload` 返回 HTTP 200；Upload 终止块已发出但响应丢失时，R15 已把结果标为 `uncertain`，不自动重发。
- R15 已实现：通用 Binary Plist、UTI 映射、协作取消（发现/连接/TLS/Ask 等待/上传）、`rejected/cancelled/uncertain` 终态与 Web 取消按钮。

## 2. 目标与非目标

### 目标

1. 一次选择最多 **8 个文件**，总暂存字节仍不超过 4 MiB，不写 Flash、不构造整归档副本。
2. Ask plist 的 `Files` 数组与 Upload CPIO 主文件顺序/名称/大小一致；使用同一个 TransferID、同一 SenderID。
3. 有界流式上传：按文件顺序从 PSRAM 暂存区直接读取，沿用现有 128 KiB stored dvzip 块与 4 KiB 写切片。
4. Web UI 支持多选、总大小限制、文件列表（名称/大小/UTI）、整体进度、取消；兼容旧单文件 API/UI 字段。
5. 保持单文件路径字节级兼容（单文件 Ask/CPIO 输出、现有 `/api/airdrop-send/file` 行为）。

### 非目标（本阶段）

- 文件夹/目录树发送、AppleDouble 生成、资源叉/UUID/元数据扩展、断点续传。
- 每个文件独立的 Ask/Upload 交易或独立拒绝（AirDrop 侧呈现为同一批；无已证实的逐文件响应协议）。
- Flash 持久化、跨重启队列、多个并发 Sender、后台自动重试。
- 根据文件内容嗅探类型；UTI 仍按扩展名映射，未知回退 `public.data`。

## 3. 数据模型与内存预算

新增纯 C 模块 `airdrop_sender_manifest.c/.h`（计划名）：

```c
#define AIRDROP_SENDER_MAX_FILES 8
typedef struct {
    char name[AIRDROP_SENDER_FILE_NAME_BYTES]; // 已 sanitize 的 UTF-8
    uint32_t size;                             // 非空/0 字节策略见 §3.3
    uint32_t offset;                           // 单块 PSRAM arena 内偏移
    const char *uti;                           // 映射表常量指针或索引
} airdrop_sender_manifest_file_t;

typedef struct {
    airdrop_sender_manifest_file_t files[AIRDROP_SENDER_MAX_FILES];
    uint8_t count;
    uint32_t total_bytes;
    uint8_t staged_mask;                       // 每文件暂存完成位
    uint8_t next_stage_index;                  // 顺序上传游标
} airdrop_sender_manifest_t;
```

- 暂存使用**单块 PSRAM arena**：`heap_caps_malloc(total_bytes, MALLOC_CAP_SPIRAM)`；所有文件按 `offset` 依次排列，避免多块分配碎片并保持最大连续块可测。总大小 ≤ 4 MiB（与现单文件上限一致；如需更高上限，必须单独做 PSRAM/largest-block 实测）。
- manifest 约 `8 * (256 + 12)` ≈ 2.2 KiB，放内部 RAM 或 service 结构；不用 `malloc` 按远端长度无限分配。
- Ask plist 临时缓冲：文件名最多 255 字节 UTF-8，8 个文件约需 6–8 KiB，现有 session scratch 的 2048 B 不够。实现时从 PSRAM 分配**有界** Ask 缓冲（建议上限 12 KiB，失败返回 `no_memory`），发送 `/Ask` 后即释放，不并入暂存 arena 长期占用；若 PSRAM 不足则拒绝并保持单文件路径可用。
- CPIO/HTTP 头/每文件文件名临时缓冲均可复用现有固定小缓冲；不缓存整个 CPIO 或 dvzip。

### 3.1 名称、顺序与重复策略

- 浏览器选择顺序即 `Files`、CPIO 主文件顺序；UI 可提供移除/重排，但发送后顺序固定。
- 每个名称经 `airdrop_sender_sanitize_file_name()` 规范化后写入 manifest 与 Ask/CPIO。
- **重复规范化名称拒绝**：阶段开始/选择时返回 `duplicate_file_name`，不静默覆盖、不依赖接收端去重（符合规格对重复名称必须明确策略的要求）。未来若要做唯一化，必须同时改 Ask `FileName`/`FileBomPath` 与 CPIO 名称并保持三者一致。
- 文件数 0 拒绝；超过 8 返回 `file_count_too_large`；总字节为 0 或超过 4 MiB 拒绝。

### 3.2 大小与 UTI

- 单文件大小 32 位字段（与 CPIO/Ask 现有 `FileSize` 对齐）；当前服务上限 4 MiB，因此 0 ≤ size ≤ 4 MiB。
- UTI 由独立 `airdrop_uti_for_file_name()` 给出；设计上每个文件独立映射，不在 Ask 之外再发明字段。

### 3.3 零字节文件

- CPIO/Binary Plist 协议层已支持 0 字节条目（R14/R15 主机测试覆盖）；Sender 现有单文件 UI 拒绝空文件、Stage API 拒绝 `size == 0`。多文件实现需明确选择：
  - 方案 A（推荐）：允许多文件中的 0 字节文件进入 Ask/CPIO（FileSize=0，无数据块），但 UI 视为“空文件”并列出；需真实 iPhone 验证是否接受。
  - 在验证前可先拒绝空文件（`empty_file`），保持与单文件 Web 行为一致；不要未经验证宣称支持空文件发送。
- 本设计推荐 Phase A 先拒绝 0 字节（最小风险），待真机验证后再打开。

## 4. Ask plist 多文件形态

在现有 `Files` 数组中追加 N 个 dict，每项仍使用已验证键：

- `ConvertMediaFormats`: false
- `FileBomPath`: `./<sanitized-name>`
- `FileIsDirectory`: false
- `FileName`: `<sanitized-name>`
- `FileSize`: 对应文件字节数
- `FileType`: `airdrop_uti_for_file_name(name)`

根字段保持：`BundleID=com.apple.finder`、`ConvertMediaFormats=false`、`Files`、`SenderComputerName`、`SenderID`、`SenderModelName=ESP32-S3`、`TransferID{id}`、`TransferType{files:{}}`（**未知字段不得凭空添加**）。

- 新增 `airdrop_sender_build_ask_body_multi(output, capacity, manifest, sender_name, sender_id, transfer_id)`；现有 `airdrop_sender_build_ask_body()` 改为构造单文件 manifest 后调用同一多文件 builder，确保单文件输出偏移/字节不变（R15 Python plistlib 矩阵与边界测试必须继续通过）。
- 顺序：先写全部键引用与 `Files` 子 dict/array 引用，再写根 dict；不得超过 `AIRDROP_BPLIST_MAX_WRITE_OBJECTS=128`（8 文件约 70–90 个对象；需测试最大名称对象数并确认余量）。
- 主机测试用 Python `plistlib` 解析并断言 `Files` 数量、名称、大小、UTI、TransferID；另用现有 `airdrop_sender_parse_ask_response()` 验证响应不受多文件 builder 影响。

## 5. Upload CPIO 与 dvzip 流式布局

Upload 仍只有**一个** `/Upload` 请求：

1. ODC CPIO 归档：
   - `"."` 目录项（mode `0040755`，inode 1）；
   - 按 manifest 顺序，每文件一个常规项（mode `0100644`，inode 2+i，大小=manifest size），名称与 Ask `FileName` 完全一致；文件数据紧随各自 header；
   - `"TRAILER!!!"`。
2. `cpio_total = sum(header_len_i + size_i) + trailer_len`，所有加法做 64 位溢出检查；`dvzip_total = cpio_total + 4 * ceil(cpio_total / 131072)`，必须 ≤ UINT32_MAX（`TotalBytes` 当前格式为 32 位）。
3. `/Upload` 头沿用现有字段：`User-Agent: AirDrop/1.0`、`TotalBytes: dvzip_total`、`Content-Type: application/x-dvzip`、`SenderPseudonym`、`SenderPushToken`、`TransferID`（与 Ask 同值）、`Connection: keep-alive`、`Transfer-Encoding: chunked`。
4. 上传循环按 manifest 顺序依次写入 CPIO header → 从 PSRAM 每次读取 ≤4 KiB 文件数据，经现有 `sender_dvzip_writer_write()` 封装为 ≤128 KiB stored block → 文件间不插入 CPIO 对齐/额外对象 → 最后写 TRAILER 与 HTTP 终止块 `0\r\n\r\n`。
   - 不构造整 CPIO/dvzip 副本；每块用现有 session scratch 中的小缓冲。
   - `upload_complete_sent` 语义保持：仅终止块成功交给 transport 后为 true；之后响应丢失 → `uncertain`，整批不自动重发。
5. 进度：
   - 现有 `done/total` 含义扩展为**批次总原始文件字节**；事件增加当前文件 index（新增 progress 事件或上下文），UI 可显示“文件 i/N：已送达 x / size_i、批次总量 y / total”。
   - `upload_begin` 时总字节=sum(size_i)；服务状态顶层的 `name/size/sent/total` 保留（单文件兼容），新增 `batch` 对象描述每文件及批次总进度。不得把 `sent` 改成 CPIO/dvzip 封装字节，避免旧 UI 误读。

## 6. Web API 与状态（计划）

保持单文件接口不变，新增批处理接口（HTTP 路径为设计建议，实现前需评审）：

1. `POST /api/airdrop-send/batch/begin`
   - JSON body：`{"files":[{"name":"...","size":123}, ...]}`（名称也可由浏览器 URL 编码/JSON 转义；服务端重新 sanitize 并校验）。
   - 校验：1..8 文件、每文件 1..4 MiB、总和 ≤4 MiB、重复规范化名称拒绝、发送/暂存状态允许。
   - 成功后分配单块 PSRAM arena，计算每文件 offset，返回 `{"ok":true,"generation":N,"file_count":k}`；状态进入新的 `staging`（批次）。
2. 逐文件内容上传：扩展现有 `POST /api/airdrop-send/file` 支持 `X-Batch-Index`（或新增 `POST /api/airdrop-send/batch/file?index=i`），按 index 顺序写入 arena；每次仍 2 KiB chunk 读，校验每文件已写字节不得超过声明大小，全部写完后 `batch/finish` 校验 staged mask/size。
3. `POST /api/airdrop-send/start` 沿用：只有批次全部 staged 才能启动；启动前计算 CPIO/dvzip 布局并构建多文件 Ask。
4. `POST /api/airdrop-send/cancel`：
   - 发现/连接/TLS/等待接受/上传沿用 R15 协作取消；
   - 暂存阶段允许取消：中止浏览器 XHR、由 HTTP upload worker 调用 stage_abort 释放整块 arena；
   - 取消后进入 `cancelled`，状态 JSON 增加 `batch` 明细/`cancelling`。
5. 状态 JSON：
   - 顶层兼容字段：`state`、`generation`、`name`（单文件或首个文件/当前文件）、`size`、`sent`、`total`、`error`、`targets`、`target_timeout_ms`、`cancelling`。
   - 新增：`batch":{"active":true,"total_bytes":N,"files":[{"index":0,"name":"...","size":N,"type":"public.jpeg","staged":true}],"sent_current":...,"sent_total":...}`。
   - `rejected/cancelled/uncertain` 继续按 R15 语义映射；`uncertain` 禁止自动重发并在 UI 明确提示整批可能部分/全部已被 iPhone 接收。
6. UI：
   - 文件 `<input multiple>` 与拖放多文件；显示列表（顺序、名称、大小、UTI 估计）、总大小/剩余额度、删除/清空；超过 8 个或总量 >4 MiB 时阻止并提示。
   - 暂存阶段逐个上传并显示批次总进度；发送阶段显示当前文件/总文件数与总体进度；成功只在 Upload 200 后显示。取消按钮覆盖暂存与已启动发送，行为与 R15 一致。

## 7. 失败、拒绝、取消与重试策略

| 场景 | 结果 | 资源/重试 |
| --- | --- | --- |
| Ask 返回非 200 | `rejected` / `ask_rejected`（整批） | 保留已暂存批次，用户可显式重试或更换目标/取消；不自动重发 |
| Ask 0 + 超时/断连 | `failed`（`accept_timeout`/`connection_lost`） | 保留暂存；手动重试为新 TransferID |
| Upload 发送失败（终止块未发出） | `failed`（`connection_lost`/`upload_failed`） | 保留暂存；手动重试 |
| Upload 终止块已发出但响应超时/断连/无效 | `uncertain` / `upload_uncertain` | **不自动重发**；保留暂存供用户显式重试；提示可能已部分/全部接收 |
| 用户取消（任意活动阶段或暂存） | `cancelled` | 关闭 TLS/socket、释放 PSRAM arena；UI 可重新选择/重新上传文件 |
| 成功 Upload 200 | `complete` | 暂存可保留供“再次发送”，直到替换/取消/重启 |

- “重试”始终是新的用户发起作业（新 TransferID、重新走发现/Ask/Upload），不是会话内部重发；不会在响应丢失后重复发送同一批。
- 取消后的 staged arena 释放；`complete/failed/rejected/uncertain` 暂存策略与 R15 一致（取消释放，其余保留以便手动重试/再次发送，替换时释放旧 arena）。

## 8. 资源与并发约束

- 单 Sender 作业仍与 Receiver relay 互斥（`airdrop_sender_service_receive_begin` 与 `airdrop_sender_service_start` 同一 `service_lock` 守卫）。
- 任一时刻只有一个 PSRAM arena（≤4 MiB）和一个 TLS/socket；取消/失败/完成后按上表释放或保留，禁止并行暂存第二个批次。
- 内部 RAM 不新增整归档缓冲；Ask 临时缓冲、manifest、session scratch 都有明确上限并在失败路径释放。
- 仍需记录/检查：PSRAM 最大连续块、内部 RAM free/min/largest block、TLS 握手与上传期堆水位、任务栈水位；多文件 Ask 不应把内部 RAM 推到无法建立 TLS 的程度。

## 9. 分阶段实现与验证计划

1. **阶段 A（纯 C，无硬件）**：`airdrop_sender_manifest` 数据结构/校验/arena offset 计算；多文件 Ask builder 与 CPIO 布局/header 计算；单文件 wrapper 字节兼容；`test_sender_plist_matrix.py` 增加 2/8 文件 plistlib 交叉验证；CPIO 输出用 host CPIO parser 重建逐文件断言。
2. **阶段 B（服务/HTTP，不接 UI）**：PSRAM arena 暂存与 batch API、状态 JSON、取消暂存、内存失败/超限/重复名/顺序错误测试（尽量把纯逻辑抽成主机可测函数；ESP-IDF 构建 + 真机菜单测试）。
3. **阶段 C（会话/传输）**：多文件 session 流式 CPIO/dvzip、总字节/块边界、进度事件、Ask 非 200、Upload 200/非 200/响应丢失、取消与 host mock 测试；`upload_complete_sent` 仍驱动 `uncertain`。
4. **阶段 D（Web UI）**：多选、列表、总大小限制、批进度、取消、`rejected/cancelled/uncertain` 状态；`node --check` 与静态字段核对。
5. **阶段 E（真实设备，先关闭风险默认）**：建议先以构建选项（默认关闭）提供多文件；在固定 iPhone/iOS、距离、文件组合下验证 Ask `Files` 数量/顺序/UTI 被原生 UI 正确呈现、Upload CPIO 多文件被正确保存（数量/名称/大小/SHA-256）、0 字节/Unicode/大文件边界、Ask 拒绝、取消、Upload 响应丢失的 `uncertain` 行为、连续 20 次无残留。通过前不得默认启用或宣布多文件发送完成；若 iPhone 对多文件 Ask/Upload 行为与假设不符，保留单文件路径并回到真实样本修正设计。

## 10. 验收测试矩阵（实现后）

- 单文件回归：现有全部单文件测试与真机路径不变。
- 2/8 文件、总大小边界 4 MiB、单文件大小边界、总 Ask 对象数边界、长 UTF-8/Emoji 名称、重复名拒绝、UTI 映射未知回退。
- CPIO 逐文件 header/data/trailer 和可选 0 字节策略；dvzip 多 128 KiB 块边界与 `TotalBytes` 计算；CPIO parser 重建比较。
- Ask plist `plistlib` 交叉验证；Upload 200/403/500/超时/断连；取消各阶段（暂存/发现/选择/连接/TLS/等待接受/上传）；响应丢失后 `uncertain` 且无自动重发。
- 连续 20 次批次、10 分钟空闲/传输后无任务/persistent buffer 泄漏；Receiver 方向仍互斥正常。

## 11. 待确认问题

- 真实 iPhone 对 `Files` 多元素 Ask 与单 `/Upload` 多 CPIO 文件的接受行为/原生 UI 呈现尚未抓包或实机验证；不能仅凭公开实现推断为 Apple 官方规范。
- 多文件 Ask body 的 PSRAM 临时分配上限与内部 RAM 约束需在目标板实测后定值。
- 是否允许 0 字节文件发送、是否生成 AppleDouble sidecar、重复名称是拒绝还是唯一化，需要真实接收端测试与产品取舍后再定；本文推荐先拒绝重复名与 0 字节发送，保持显式策略。
- 当前 Web UI 仅单文件；本设计不改变现有发送成功结论与验证边界。
