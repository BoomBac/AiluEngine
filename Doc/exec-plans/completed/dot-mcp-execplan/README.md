# Dot 本地 MCP 基础设施 ExecPlan

## Purpose
让 Dot 原生云电脑通过标准 MCP 调用 Windows 本地工具，形成安全、低开销、可恢复的基础设施。

## Scope
M0–M8 已全部完成验收（M0–M1 用户报告验证；M2–M5 与 M6–M8 的本地/Dot 独立验收证据见 `local-mcp-test/reports/`）。固定域名、资源锁持久化、审计归档、资产传输等仍不在本轮范围。

## Non-goals
不接入实际 Blender/AiluEngine 写操作，不开发 GUI、复杂 Gateway、任意 shell 或文件系统工具；不启动 Work/Codex 代替 Dot 云端测试，不假定子智能体能力存在。

## Architecture Constraints
- Dot 云端运行官方 Python MCP SDK；Windows 仅执行工具；Streamable HTTP + HTTPS + Bearer。
- 本地监听 127.0.0.1，普通用户权限，不开放入站端口；Quick Tunnel 仅用于短期测试，使用 JSON 响应，不依赖 SSE。
- 认证覆盖 MCP HTTP 请求，凭据不进入源码、日志、Library、命令行参数或版本库；通过运行时安全注入，无法安全注入则阻塞。
- 代码变量小写下划线，函数/类驼峰，成员以下划线开头，常量 kCamelCase，静态变量 s 前缀，160 列。
- 优先复用现有脚本，不重写 SDK；实际 SDK API 以安装版本为准。
- 每个 Milestone 独立验收，未通过不得进入下一阶段；不伪造跨环境测试。

## Baseline
用户报告：Dot Linux Python 3.12.16，Windows Python 3.14.7，两端 MCP SDK 2.3.0；协议 2025-11-25，Local MCP Test 0.1.0。ping/add/echo/get_server_info 全部通过；10/10，平均 3825.96 ms，中位数 3191.22 ms（按报告数据计算），最短 2390.44 ms，最长 10199.74 ms。认证正向通过，负向未测。客户端已保存 Library 并取回复跑，未验证新任务自动挂载。当前源码未提供，以上不是本轮独立复测结果。

## Target Outcome
具备认证负向验证、可归因性能报告、通用 MCP CLI、非敏感配置及依赖可恢复流程；在独立 Dot 任务中真实调用测试服务，明确子智能体支持边界。无凭据泄露，所有失败可诊断。

## Relevant Files
先定位现有 server.py、test_client.py、setup.ps1、start.ps1、stop.ps1、test.ps1、requirements.txt、Dot Library 中 mcp_docs_client.py；名称以实际项目为准。新增建议：mcpctl.py、servers.example.json、benchmark.py、tests/、reports/。不凭空假设目录或接口。

## Milestones
| 阶段 | 目标 | 状态 |
|---|---|---|
| M0 | 云端 SDK 调用官方 MCP | 用户报告完成 |
| M1 | 本地服务远程调用 | 用户报告完成 |
| M2 | 安全及性能诊断 | 已完成（本地/公网/Dot 独立复测） |
| M3 | 通用 CLI | 已完成（本地/Dot 云端验证） |
| M4 | 跨任务复用 | 已完成（用户接受已知限制放行：同会话/云电脑恢复通过；独立任务/自动挂载/子智能体鉴权列 Known Follow-up） |
| M5 | 接入 Blender 只读 MCP | 已完成（本地/Dot 云端只读验证） |
| M6 | 接入 AiluEngine L0/L1/L2 工具与 Undo | 已完成（本地 + Dot 独立复测 PASS，2026-12-19） |
| M7 | 场景空间感知与视觉反馈 | 已完成（本地视觉复核 + Dot 独立复测 PASS，2026-12-19） |
| M8 | 多智能体协作与并发隔离 | 已完成（本地多进程 + Dot 单客户端角色切换 PASS；Dot 原生子智能体列 Known Follow-up，2026-12-19） |

详细步骤见 m2-security-performance.md、m3-cli.md、m4-reuse.md、m5-blender-readonly.md、m6-ailuengine-tools-undo.md、m7-scene-visual-feedback.md、m8-multi-agent-collaboration.md。

## 全局执行规则
每次修改记录问题、方案、效果对比（无数据则说明）；测试报告包含命令（脱敏）、环境、样本、结果、失败原因。公网启动需用户授权，结束撤销临时 Token 并关闭隧道。禁止自动重试有副作用或执行状态未知的工具。不要把本地测试等同 Dot 测试。

## Known Follow-ups
M6–M8 交付已完成。保留的后续方向：Dot 独立新任务自动挂载与原生子智能体独立安全 Token 注入（沿用 M4 结论）、固定域名、长期认证、跨进程持久化资源锁、审计归档与资产传输，不在本轮实现。

## Resume Protocol
先读 README.md 和 progress.md，再仅加载当前 Milestone 文件。核对源码和上次验收证据；从 Next Step 恢复，不重复已通过的工作。每次阶段结束更新 progress.md，只有验收通过才切换 Current Milestone。
