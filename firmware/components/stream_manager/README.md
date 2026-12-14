# 流管理

流管理器使用调用方提供的固定容量 RAM 缓冲，按写入顺序交付单路数据。初始化后可复用同一个缓冲处理后续文件。

1. 会话控制方取得文件声明长度后调用 `stream_manager_begin`。零长度文件走相同的会话流程。
2. 上游调用 `stream_manager_write` 并按返回字节数推进。缓冲写满时暂停从上游读取，等待浏览器端消费后继续。
3. 下游调用 `stream_manager_read` 获取数据。缓冲暂空时等待下一批数据或会话结束信号。
4. 上游确认协议结束后调用 `stream_manager_finish`。长度一致时下游读完剩余数据并获得 `STREAM_END`；长度不符时会话取消。
5. 超时或断开时由会话控制方调用 `stream_manager_abort`，丢弃待转发数据并通知两端。开始下一次传输前先结束前一次传输的读写任务。

`progress` 可读取预计长度、写入字节数、交付字节数和当前缓冲占用。组件接口采用非阻塞调用。后续接入协议和 HTTP 下载时，由会话控制方串行化操作与进度读取，并负责跨任务等待、通知、超时和 SHA-256 校验。

使用带有 C11 编译器的环境可运行 [主机测试](../../../tests/test_stream_manager.c)。

```sh
cmake -S tests -B tests/build
cmake --build tests/build --config Debug
cmake -E chdir tests/build ctest -C Debug --output-on-failure
```
