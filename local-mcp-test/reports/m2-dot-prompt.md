# Dot 独立 M2 基准提示词

公网 MCP Endpoint：

```text
https://happen-pixels-bullet-housewares.trycloudflare.com/mcp
```

Token 只能由你在 Dot 侧通过运行时环境变量 `MCP_BEARER_TOKEN` 注入；不要把 Token 写入源码、Library、日志文件、命令行参数或输出。若 Dot 无法安全注入运行时环境变量，请停止并将该项标记为阻塞。

需要先在 Dot 云电脑中准备基准脚本 `dot_benchmark.py`（来自本地项目 `C:\Users\BoomBac\OneDrive\AiluEngine\local-mcp-test\dot_benchmark.py`，通过安全方式传入或粘贴到临时脚本中执行；脚本本身不含 Token）。

可直接发送给 Dot 的提示词：

```text
请在我的 Linux 云电脑中执行 M2 远程 MCP 基准测试。要求如下：

1. 使用官方 Python MCP SDK（mcp，版本以当前环境为准，本地对端为 2.3.0）和 Streamable HTTP，对以下 MCP Endpoint 进行真实协议调用：
   MCP_ENDPOINT=https://happen-pixels-bullet-housewares.trycloudflare.com/mcp
2. 认证 Token 只能通过运行时环境变量 MCP_BEARER_TOKEN 注入。不要把 Token 写入任何源码、Library、日志文件、命令行参数或最终输出；如果无法安全注入请停止并报告“阻塞：无法安全注入运行时 Token”。
3. 使用我提供的 dot_benchmark.py 脚本（脚本从环境变量 MCP_BEARER_TOKEN 读取 Token，不要修改它把 Token 写死或写入文件）：
   - 设置 MCP_ENDPOINT 与运行时环境变量 MCP_BEARER_TOKEN 后执行：
     python dot_benchmark.py --url "$MCP_ENDPOINT"
   - 脚本会执行：cold（每次重建 HTTP client + MCP session）、reused-http（复用 HTTP client、重建 session）、reused-session（复用 session）、concurrency（并发 1/2/4/8，每级 30 次无副作用 ping）、http-probe（带认证 HTTP RTT 探测，不等同完整 MCP）；每种模式预热 3 次、正式至少 30 次。
4. 请把脚本输出的完整 JSON（脱敏原始采样与汇总）原样返回；不要返回或打印 MCP_BEARER_TOKEN。如果脚本失败，请返回具体错误类型和 HTTP/协议现象，但同样不要输出 Token。
```
