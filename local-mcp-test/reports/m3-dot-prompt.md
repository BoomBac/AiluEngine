# Dot 独立 M3 CLI 验证提示词

公网 MCP Endpoint：

```text
https://pdf-mats-sells-overhead.trycloudflare.com/mcp
```

所需文件（来自本地项目 `C:\Users\BoomBac\OneDrive\AiluEngine\local-mcp-test\`）：

- `mcpctl.py`
- `dot_m3_cli_test.py`

Token 只通过运行时环境变量 `MCP_BEARER_TOKEN` 注入，不写入源码、Library、日志或输出。

可直接发送给 Dot 的提示词：

```text
请在 Linux 云电脑中执行 M3 通用 MCP CLI 的独立验证。要求如下：

1. 使用我提供的 mcpctl.py 与 dot_m3_cli_test.py（放在同一临时目录；不要修改代码把 Token 写死或写入文件），对以下公网 MCP Endpoint 执行真实 Streamable HTTP + Bearer 调用：
   MCP_ENDPOINT=https://pdf-mats-sells-overhead.trycloudflare.com/mcp
2. 认证 Token 只能通过运行时环境变量 MCP_BEARER_TOKEN 注入；不要把 Token 写入任何文件、源码、Library、命令行参数、日志或输出。如果无法安全注入，请停止并报告“阻塞：无法安全注入运行时 Token”。
3. 设置 MCP_BEARER_TOKEN 后运行：
   python dot_m3_cli_test.py --url "$MCP_ENDPOINT"
   脚本会依次验证 servers、health、tools/schema（含缓存与刷新）、call 四工具、错误分类、batch 顺序/失败停止/只读并发，并执行 3 轮 × 8 次独立 CLI 调用与 batch 的总耗时及握手次数对比。
4. 脚本 stdout 只输出一行完整 JSON；请把该 JSON 原样返回，不要返回或打印 MCP_BEARER_TOKEN。若失败，请返回具体异常类型与 HTTP/协议现象，但不要输出 Token。
```
