# AWDL 研究

独立 C 解析器接收从 802.11 MAC 头开始的单帧字节。调用方须去掉 Radiotap 等抓包封装和末尾 FCS。解析器识别 AWDL 1.0 的 PSF 和 MIF，读取动作帧时钟及同步参数 TLV 的下一时隙信道、主信道、AW 周期和序号。帧内同步参数按原始值输出，接收信道和信号强度来自 ESP-IDF 的接收元数据。解析器跳过未知顶层 TLV，并检查截断、不合法的长度及重复的同步参数。[AWDL 帧格式研究](https://doi.org/10.1145/3241539.3241566) · [OWL 字段定义](https://github.com/seemoo-lab/owl/blob/master/src/frame.h)

信道序列支持信道号、旧版双字节和 Operating Class 三种编码，最多 16 个时隙。优先采用有效的独立信道序列 TLV，必要时使用同步参数中的内嵌序列。串口的 `slot_mask` 以最低位对应时隙 0，标出对端通告使用当前接收信道的时隙。例如 `0x0100` 表示时隙 8。此值记录对端通告，实际收发时间仍需验证。 [Wireshark 字段定义](https://github.com/wireshark/wireshark/blob/master/epan/dissectors/packet-awdl.c)

## 主机测试和回放

默认测试使用按公开字段布局构造的帧，运行时无需网络。

```sh
cmake -S tests -B tests/build
cmake --build tests/build --config Debug
cmake -E chdir tests/build ctest -C Debug --output-on-failure
```

另可下载 espDrop 的公开十六进制 MIF 样本，从项目根目录运行以下命令。多配置构建器应使用其 `Debug` 子目录下的可执行文件。原始样本保存在实验者本地。[固定版本的 MIF 样本](https://github.com/Krydix/espDrop/blob/d80c71432e5e56ce0a6c8e1e9b2171d5028483ae/tests/fixtures/awdl-mif-core.hex)

```sh
xxd -r -p awdl-mif-core.hex awdl-mif-core.bin
tests/build/test_awdl_action awdl-mif-core.bin
```

## 实机验证

被动监听配置每五秒汇总计数并最多记录一条同步摘要。`awdl_frame` 生成动作帧，`awdl_data` 提供 AWDL 数据帧封装/解封装、Ethernet↔AWDL 转换与 IPv6/ICMPv6/UDP 辅助，`awdl_link` 负责 MIF 解析、对端时钟/信道窗口计算与 MIF 构造，`airdrop_advert` 负责有界 mDNS 报文解析、定向应答与最小 UDP 查询提取，`awdl_probe` 与 `awdl_echo` 分别提供动作帧发送和同步 IPv6 Echo/发现探测。`awdl_echo` 的源码还包含 AirDrop 发现实验的 MIF 内嵌记录、mDNS 响应任务、只读 TCP SYN 观测与分层诊断。`awdl_netif` 是 M4-B 实验的独立 Ethernet 形态 ESP-NETIF：仅在启用 `CONFIG_BRIDGE_AIRDROP_NETIF` 时接入 lwIP TCP，在 `awdl_echo` 的同步窗口批量发送出站帧；它不等同于完整 AirDrop 接收协议。实机操作、结果和限制见 [awdl_airdrop](../../../experiments/awdl_airdrop/README.md)、[awdl_airdrop_tls](../../../experiments/awdl_airdrop_tls/README.md)、[awdl_echo](../../../experiments/awdl_echo/README.md)、[实机验证矩阵](../../../docs/awdl-validation.md) 与 [协议研究](../../../docs/protocol-research.md)（驱动依赖见后者）。
