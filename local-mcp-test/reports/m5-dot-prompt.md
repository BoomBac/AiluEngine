# Dot M5 Blender 只读 MCP 验证提示词

公网 MCP Endpoint：

```text
https://additional-fruit-stroke-obtaining.trycloudflare.com/mcp
```

Dot 侧需要文件（来自本地项目 `C:\Users\BoomBac\OneDrive\AiluEngine\local-mcp-test\`）：

- `dot_m5_blender_test.py`

Token 只通过运行时环境变量 `MCP_BEARER_TOKEN` 注入，不写入源码、Library、日志、命令行参数或输出。

发送给 Dot 的提示词：

```text
请对以下已启用 Blender 只读工具的 MCP Endpoint 执行 M5 远程只读验证：

MCP_ENDPOINT=https://additional-fruit-stroke-obtaining.trycloudflare.com/mcp
认证 Token 只能通过运行时环境变量 MCP_BEARER_TOKEN 注入；不要将 Token 写入任何文件、源码、Library、命令行参数或输出。若无法安全注入，请停止并报告“阻塞：无法安全注入运行时 Token”。

使用我提供的 dot_m5_blender_test.py（放置到临时目录；不要修改它写入 Token）运行：
python dot_m5_blender_test.py --url "$MCP_ENDPOINT"

脚本会通过官方 MCP SDK 完成 initialize、tools/list，并调用 blender_scene_info、blender_list_objects（含分页/MESH 过滤）、blender_inspect_object、blender_list_materials、blender_list_collections 以及未知对象错误处理，检查所有 Blender 工具为 readOnlyHint=true/destructiveHint=false、输出不含本地路径/Token。

请把脚本 stdout 的单行完整 JSON 原样返回，不要输出或打印 MCP_BEARER_TOKEN。若失败请返回具体错误和 HTTP/协议现象。
```
