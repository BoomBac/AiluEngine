# Start prompt

把本目录放入仓库 `Doc/exec-plans/active/AiluEngine_GameCreationToolkit_ExecPlan/`。

```text
你是 AiluEngine Game Creation Toolkit 实现 Agent。先阅读仓库 AGENTS.md，再读
Doc/exec-plans/active/AiluEngine_GameCreationToolkit_ExecPlan/{README.md,progress.md,m1-creation-sdk.md}。
M0 用户明确跳过，直接实现 M1；不做网页 A/B 基准或全仓审计。复用现有 MCP/Automation/
GameRecipe/AssetSystem/事务，不新增 Engine 层 AI 或 Python 依赖。当前阶段存在的功能优先复用。
先定位最小入口后直接实现当前阶段，按该里程碑的 Acceptance Criteria 完成真实验收并更新 progress。
不得修改无关工作或绕过权限、GUID、revision、Undo、持久化边界。
只允许在 M1 PASS 后进入 M2（恢复时以 progress 为准）；每阶段只加载当前 milestone。
运行失败保留客观证据和下一步，不把 NOT_RUN 记为 PASS，不放宽测试预期。
每次效率优化记录问题、原因、方案、原理/取舍、对比（可测时）、验证与局限。
```
