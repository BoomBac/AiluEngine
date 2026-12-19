# Dot M7 场景空间感知与视觉反馈验证提示词

公网 MCP Endpoint：

```text
https://phoenix-hundreds-tried-hero.trycloudflare.com/mcp
```

Dot 侧需要文件（来自本地项目 `C:\Users\BoomBac\OneDrive\AiluEngine\local-mcp-test\`）：

- `dot_m7_visual_test.py`

Token 只通过运行时环境变量 `MCP_BEARER_TOKEN` 注入，不写入源码、Library、日志、命令行参数或输出。当前临时 Token 由用户在本会话中直接提供给 Dot 的运行时注入，不写入本文件。

发送给 Dot 的提示词：

```text
请对以下已启用 AiluEngine 空间感知、临时相机姿态与视口抓图工具的 MCP Endpoint 执行 M7 远程验证：

MCP_ENDPOINT=https://phoenix-hundreds-tried-hero.trycloudflare.com/mcp
认证 Token 只能通过运行时环境变量 MCP_BEARER_TOKEN 注入；不要将 Token 写入任何文件、源码、Library、命令行参数或输出。若无法安全注入，请停止并报告“阻塞：无法安全注入运行时 Token”。

使用我提供的 dot_m7_visual_test.py（放置到临时目录；不要修改它写入 Token）运行：
python dot_m7_visual_test.py --url "$MCP_ENDPOINT"

脚本会通过官方 MCP SDK 完成 initialize、tools/list，保存并设置临时 SceneView 相机、读取相机、observe、render_stats，抓取基线 PNG，通过 ailu_place_mesh 放置可见球体，抓取变更后 PNG 并验证 PNG 哈希变化，执行 Undo，验证过期 revision 拒绝，分步 capture_view -> status -> read 获取 ImageContent（image/png 且 Base64 可解码），最后恢复原始 SceneView 相机并校验位姿，检查输出不含本地路径/Pipe 路径/Token。

请把脚本 stdout 的单行完整 JSON 原样返回给我，不要输出或打印 MCP_BEARER_TOKEN。若失败请返回具体错误和 HTTP/协议现象。
```
