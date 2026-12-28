# M4-B 实验凭据

`s3bridge_lab_cert.pem` 与 `s3bridge_lab_key.pem` 现在是**公开、自签、仅限实验**
的 ECDSA P-256（prime256v1 / named-curve）证书与私钥，取自 ESP32Drop
（s-iwaki-d/ESP32Drop @ `92bdc1221924ca522f3ccbebbd9353612ce5b2d7`，0BSD，
`src/airdrop/core/airdrop_cert.h` 的 `AIRDROP_CRT_EC` / `AIRDROP_KEY_EC`），
Subject `CN=M5 Badge`。它们不包含任何 Apple 身份、Apple 根证书签名或
Apple 校验记录；私钥随源码公开，**绝不可用于生产设备身份、信任锚或
Contacts Only**。

换用 ECDSA P-256 是因为 ESP32Drop 实测 ECDSA 签名约 10–30 ms，而旧
RSA-2048 签名约 300 ms，后者会让服务器 TLS flight 跨出约 52–65 ms 的
ch6 窗口。旧的 RSA-2048 公开实验凭据只保留在 Git 历史中，不再用于当前候选。

`discover_response.inc` 与 `ask_response.inc` 为随仓库提交的静态二进制 plist
数据（当前分别为 162 B / 115 B；历史生成脚本未保留在仓库中），证书不再由脚本生成。
它们用于独立验证“AWDL TCP 监听 → TLS 握手 → 明文 `/Discover`/`/Ask` 请求”这条
实验链路，不代表 Apple 身份验证或原生 AirDrop UI 通过。
