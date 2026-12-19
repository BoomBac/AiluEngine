# Dot M8 多角色协作与并发隔离能力验证提示词

公网 MCP Endpoint：

```text
https://euros-animal-regression-concern.trycloudflare.com/mcp
```

Dot 侧需要文件（来自本地项目 `C:\Users\BoomBac\OneDrive\AiluEngine\local-mcp-test\`）：

- `dot_m8_collab_test.py`

三个角色 Token 只通过运行时环境变量注入，不写入源码、Library、日志、命令行参数或输出。当前临时 Token 由用户在本会话中直接提供给 Dot 的运行时注入，不写入本文件。

发送给 Dot 的提示词：

```text
请对以下已启用 AiluEngine 多角色鉴权与场景写租约的 MCP Endpoint 执行 M8 云端能力核对：

MCP_ENDPOINT=https://euros-animal-regression-concern.trycloudflare.com/mcp
认证 Token 分为三个角色，只能通过运行时环境变量注入：
- MCP_OBSERVER_TOKEN = observer-1
- MCP_BUILDER1_TOKEN = builder-1
- MCP_BUILDER2_TOKEN = builder-2

不要将任何 Token 写入文件、源码、Library、日志、命令行参数或输出。若无法安全注入，请停止并报告“阻塞：无法安全注入运行时 Token”。

使用我提供的 dot_m8_collab_test.py（放置到临时目录；不要修改它写入 Token）运行：
python dot_m8_collab_test.py --url "$MCP_ENDPOINT"

脚本会通过官方 MCP SDK 验证：observer 调用获取锁与创建实体返回 permission_denied；builder-1 获取场景锁、builder-2 抢锁返回 lock_held；builder-2 无租约写入返回 lock_required；builder-1 持 lease 创建实体、查询锁状态不泄露 lease_id、undo 并释放锁。脚本会如实标注 native_subagents_verified=false 和 Dot 原生子智能体能力边界（不伪造原生多子智能体验证）。

请把脚本 stdout 的单行完整 JSON 原样返回给我，不要输出或打印任何 Token。若失败请返回具体错误和 HTTP/协议现象。
```
