# Dot M6 AiluEngine 工具与 Undo 验证提示词

公网 MCP Endpoint：

```text
https://attacked-worldcat-lip-procedures.trycloudflare.com/mcp
```

Dot 侧需要文件（来自本地项目 `C:\Users\BoomBac\OneDrive\AiluEngine\local-mcp-test\`）：

- `dot_m6_ailu_test.py`

Token 只通过运行时环境变量 `MCP_BEARER_TOKEN` 注入，不写入源码、Library、日志、命令行参数或输出。当前临时 Token 由用户在本会话中直接提供给 Dot 的运行时注入，不写入本文件。

发送给 Dot 的提示词：

```text
请对以下已启用 AiluEngine 测试副本工程只读/安全写自动化工具的 MCP Endpoint 执行 M6 远程验证：

MCP_ENDPOINT=https://attacked-worldcat-lip-procedures.trycloudflare.com/mcp
认证 Token 只能通过运行时环境变量 MCP_BEARER_TOKEN 注入；不要将 Token 写入任何文件、源码、Library、命令行参数或输出。若无法安全注入，请停止并报告“阻塞：无法安全注入运行时 Token”。

使用我提供的 dot_m6_ailu_test.py（放置到临时目录；不要修改它写入 Token）运行：
python dot_m6_ailu_test.py --url "$MCP_ENDPOINT"

脚本会通过官方 MCP SDK 完成 initialize、tools/list，并调用 ailu_get_state、ailu_preview_transaction、ailu_apply_transaction（$temp_id 事务）、ailu_query_entities、ailu_inspect_entity、过期 revision 拒绝、ailu_undo，检查输出不含本地路径/Pipe 路径/Token。

请把脚本 stdout 的单行完整 JSON 原样返回，不要输出或打印 MCP_BEARER_TOKEN。若失败请返回具体错误和 HTTP/协议现象。
```
