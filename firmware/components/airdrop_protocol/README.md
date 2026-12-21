# AirDrop 接收协议

当前仅包含 M4-B 的**实验传输层与匿名发现入口**，不是完整 AirDrop 接收端。

- `airdrop_tls.c` / `include/airdrop_tls.h`：在独立 AWDL ESP-NETIF 的 IPv6 链路本地地址上监听 TCP 端口（默认 8771），每个时刻只处理一个 mbedTLS TLS 1.2 会话，最多 64 次连接；接受套接字启用 `TCP_NODELAY`。握手超时 45 s，请求读取 20 s，响应发送 20 s。
- `airdrop_http.c` / `include/airdrop_http.h`：纯 C 的 `Transfer-Encoding` 头解析与有界 chunked 解码模块，由 `airdrop_tls.c` 调用；解码体上限 8 KiB，读到终止零块及可选 trailer 后才返回 COMPLETE。`tests/test_airdrop_http.c` 覆盖大小写/多值头、分片、扩展、trailer、嵌入 NUL、容量与溢出/截断错误；主机测试 8/8 通过。
- `certs/s3bridge_lab_cert.pem` 与 `certs/s3bridge_lab_key.pem`：公开自签 RSA-2048 实验凭据，CN=`s3bridge-lab-invalid`；私钥随仓库公开，绝不可用作生产身份、信任锚、Contacts Only 或 Apple 身份。详见 [certs/README.md](certs/README.md)。
- `discover_response.inc`：158 B 匿名 binary plist，仅包含 `ReceiverMediaCapabilities`（JSON 字符串 `{"Version": 1}`）、`ReceiverComputerName=s3bridge`、`ReceiverModelName=ESP32-S3`；不含 `ReceiverRecordData`、Apple 身份或 Apple 验证记录。
- HTTP 请求：请求缓冲 16 KiB、头上限 4 KiB；支持 `Content-Length` 和 `Transfer-Encoding: chunked`（请求体解码上限 8 KiB，读取到终止零块后处理）。`POST /Discover HTTP/1.` 返回 200 + 158 B 匿名发现 binary plist（`application/octet-stream`）；`POST /Ask HTTP/1.` 返回 200 + 111 B `ask_response.inc` binary plist `{ReceiverComputerName="s3bridge", ReceiverModelName="ESP32-S3"}`（`application/x-apple-plist`）；其他路径（含 `/Upload`）仍返回 404，不写文件、不接受上传。`/Ask` 当前为无条件自动接受，仅完成协议层响应，尚未实机验证。
- 实机状态（2026-12-21 更新）：TCP 三次握手、TLS 1.2 自签实验握手与入站 `POST /Discover` 明文请求已在较早 `m4b_run4_scheduled.log` 中实测；该轮旧版固件提前发送 200 并 RST，完整 chunked 请求体解码与 200 响应被 iPhone 采纳尚未在实机闭环中验证。原生 UI 仅在较早实验固件的第二轮与最终轮采集时被用户观察到 `s3bridge`；第三轮（仅增加随机实例）没有出现，最终轮之后的 run5–run8 也没有再出现，且均未再完成 TLS。**当前 HEAD 默认 BATCH 镜像 `0xd7c70` 已烧录并有效复验（`m4b_run11_batch_live.log`）：目标 iPhone 可达 mDNS/TCP，但 9 个连接 `tls=0`、0 HTTP，用户未看到 `s3bridge`；IMMEDIATE `0xd7c80` 对照（`m4b_run13_immediate_live.log`）同样未完成 TLS、未显示；GATED 尚无本轮匹配重测；板卡已恢复默认 BATCH**。完整响应接受、Apple 身份验证、`/Ask`、`/Upload` 与文件接收均未通过。详见 [M4-B 实验说明](../../../experiments/awdl_airdrop_tls/README.md) 与 [实验日志](../../../docs/experiment-log.md)。

后续工作：先排查当前默认 BATCH 与 IMMEDIATE 实机复验为何在目标 iPhone 可达 mDNS/TCP 的情况下仍未完成 TLS，必要时补 GATED 匹配对照；在可重复完成 TLS/Discover 并复验 UI 前，不将早期阳性外推。`/Ask` 200 响应已实现并通过 binary plist fixture 测试（主机测试 10/10），但 `/Upload`（Expect: 100-continue、x-dvzip/x-cpio、dvzip/CPIO 解码）与流式转发仍需后续推进；不得伪造 Apple 身份。
