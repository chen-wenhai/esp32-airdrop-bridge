# M4-B 实验凭据

`s3bridge_lab_cert.pem` 与 `s3bridge_lab_key.pem` 是 2026-12-18 为本项目 M4-B
传输层实验生成的**公开、自签、仅限实验** RSA-2048 证书与私钥，Subject
`CN=s3bridge-lab-invalid`。它们不包含任何 Apple 身份、Apple 根证书签名或
Apple 校验记录；私钥随源码公开，**绝不可用于生产设备身份、信任锚或
Contacts Only**。

证书和 `discover_response.inc` 可由工作区脚本 `gen_m4b_assets.py` 重新生成。
它们用于独立验证“AWDL TCP 监听 → TLS 握手 → 明文 `/Discover` 请求”这条
实验链路，不代表 Apple 身份验证或原生 AirDrop UI 通过。
