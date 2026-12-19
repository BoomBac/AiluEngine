# Dot 独立任务 M4 跨任务复用验证提示词

可复用包：

- 本地文件：`C:\Users\BoomBac\OneDrive\AiluEngine\local-mcp-test\dist\local-mcp-reuse-0.1.1.zip`（同时复制到 `I:\Downloads\local-mcp-reuse-0.1.1.zip` 便于传入 Dot Library）
- SHA-256：`c4f597d698a3a7986ed2ea3478825c6f324f0c6bda89c95478b37f8078576385`
- 版本：`local-mcp-reuse 0.1.0`（MCP SDK 2.3.0，协议 2025-11-25）
- 包里只含非敏感源码、锁定依赖、配置模板、README、校验/测试脚本与 manifest；不含 Token、真实临时配置或日志

公网 MCP Endpoint：

```text
https://budget-mothers-cnet-gaming.trycloudflare.com/mcp
```

该提示词需要在**全新独立 Dot 任务**中执行（不要复用之前任务的进程/上下文）。Token 仅通过运行时环境变量 `MCP_BEARER_TOKEN` 注入。

可直接发送给 Dot 的提示词：

```text
这是一个新的独立 M4 跨任务复用验证任务。请按以下步骤执行，最终只返回一段脱敏 JSON（不要输出 MCP_BEARER_TOKEN）。

A. 自动挂载检查与 Library 恢复
1. 先检查当前独立任务/新环境中是否已自动挂载可复用包 local-mcp-reuse-0.1.1（检查工作目录及常见路径是否存在 local-mcp-reuse-0.1.1/manifest.json 等）；记录 auto_mounted（true/false）、实际检查命令和发现路径。不要假设自动挂载。
2. 如果未自动挂载：使用 Library 显式恢复 local-mcp-reuse-0.1.1.zip 到工作目录（先校验 SHA-256 必须等于 c4f597d698a3a7986ed2ea3478825c6f324f0c6bda89c95478b37f8078576385），解压得到 local-mcp-reuse-0.1.1/，记录 restore_mode="manual_library"、恢复命令和 restore_time_ms。若 Library 中找不到该包或无法恢复，停止并报告阻塞。
3. 记录当前新任务/新进程证据：任务开始时间、Python os.getpid()、是否为新的独立任务/云环境（不是上一个任务进程）；不得虚构。

B. 依赖恢复与真实调用
4. 认证 Token 只能通过运行时环境变量 MCP_BEARER_TOKEN 注入；禁止写入任何文件、Library、源码、命令行参数、日志或输出。如果无法安全注入，停止并报告“阻塞：无法安全注入运行时 Token”。
5. 在包目录内设置 MCP_ENDPOINT=https://budget-mothers-cnet-gaming.trycloudflare.com/mcp 与运行时环境变量 MCP_BEARER_TOKEN 后运行：
   python verify_reuse.py --url "$MCP_ENDPOINT" --rebuild-venv
   该脚本会校验 manifest 内文件 SHA-256、创建临时隔离 venv 并按 requirements.txt 安装锁定依赖（记录 venv 构建与依赖安装耗时）、检查 Python/MCP SDK、通过 mcpctl.py 执行 health、tools 和 ping/add/echo/get_server_info 四个工具调用；请把脚本 stdout 的脱敏 JSON 原样放入 verify_result 字段。
6. 检查 verify_result.status == "PASS" 且四工具调用结果正确；若失败请如实报告具体异常，不要猜测成功。

C. 过期配置与撤销 Token 的边界说明
7. 当前任务只做活动隧道期间的真实恢复/调用验证；不要持久化旧 Token。对于过期配置/撤销 Token 后的失败行为，本地会另行测试并记录在报告中；如果我在后续消息中要求，你可以再使用旧 Endpoint 做明确失败验证。

D. 原生子智能体能力边界（如实报告）
8. 请确认当前 Dot 产品是否真的提供原生子智能体及每个子智能体独立 Python 执行能力。不要假设支持，不要启动 Work/Codex，也不要用主智能体并发调用冒充子智能体。如果产品确实原生支持且已获授权，再测试两个子智能体各自独立恢复同一非敏感包（或自动挂载）并各自通过独立的运行时安全注入获得只读测试 Token，分别调用 health/ping 等只读工具，凭据不得通过日志或共享文件传递。若产品不支持、无法为每个子智能体独立安全注入凭据或无法确认，请将 subagent_capability 填为 "unsupported" 或 "unverified"，并在 subagent_evidence 中给出实际依据；不要阻塞 A/B 核心复用验证。

请返回如下形状的 JSON（不含任何 Token）：
{
  "auto_mounted": false,
  "auto_mount_evidence": {"commands": [], "paths_checked": [], "result": "..."},
  "restore_mode": "auto 或 manual_library",
  "restore_evidence": {"commands": [], "restore_time_ms": 0},
  "process_evidence": {"task_started_at": "...", "python_pid": 0, "new_independent_task": true, "evidence": "..."},
  "verify_result": { ... verify_reuse.py stdout JSON ... },
  "subagent_capability": "tested_pass 或 unsupported 或 unverified",
  "subagent_evidence": "...",
  "notes": "..."
}
```
