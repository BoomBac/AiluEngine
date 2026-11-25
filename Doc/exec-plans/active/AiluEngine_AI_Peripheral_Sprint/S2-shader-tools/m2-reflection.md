# S2 · M2 — 反射、依赖图与 Variant 浏览

## Purpose / Scope

读取实际 DXC dump 或可验证 reflection 输出，显示资源类型、register/space、cbuffer/成员偏移（仅工具真实提供的字段）；建立 include DAG、限定 variant 枚举预算、区分理论组合与已编译变体；输出 JSON/HTML。

## Non-goals / Architecture Constraints

不修改 Shader metadata 语义、引擎 Shader 编译器、ShaderInterop、PSO key/cache 格式、运行时 HLSL 或 RenderGraph；不开发 Material Graph。

严格遵循 [全局并行协议](../PARALLEL_PROTOCOL.md) 和 [任务 README](README.md) 的写域及数据边界。任何共享文件修改均走 integration request。

## Baseline / Entry Gate

M1 已 PASS，证据已写入 progress.md。

开工前确认当前 worktree SHA、现有源码实现及未提交改动。把实际输入、输出 schema、fixtures 和失败基线记入 progress；不得把旧文档当成源码事实。

## Implementation / Target Outcome

1. 按 Scope 核实可复用 API、实际格式与已有功能，写出最小实现清单；新增内容放在任务专有目录。
2. 首先建立本阶段测试/fixture 和可复查 oracle，再实现功能；失败路径、取消、空输入、路径和生命周期按适用范围验证。
3. 按下方 Validation 运行，保存命令、退出码、证据路径与已知局限；不改变测试判定以取得通过。
4. 记录改动文件、公开接口、ownership 和任何集成请求；检查 write allowlist，单独提交本阶段代码和进度。

## Relevant Files

- `Tools/AiluShaderTools/README.md`（现有文件默认只读，具体写权限见 README）
- `Tools/AiluShaderTools/src/parser.ts`（现有文件默认只读，具体写权限见 README）
- `Tools/AiluShaderTools/schema/shader_meta_schema.json`（现有文件默认只读，具体写权限见 README）
- `Engine/Inc/Render/ShaderArtifactCache.h`（现有文件默认只读，具体写权限见 README）
- `Engine/Inc/Render/ShaderDependencyRegistry.h`（现有文件默认只读，具体写权限见 README）
- `Engine/Inc/Render/ShaderInterop.h`（现有文件默认只读，具体写权限见 README）
- `Engine/Inc/Render/PsoRecipeCache.h`（现有文件默认只读，具体写权限见 README）
- `Tools/dxc`（现有文件默认只读，具体写权限见 README）

## Validation

已知 cbuffer 布局与 register fixture 对比；条件依赖与循环；组合爆炸上限；缓存/反射不可读数据展示 unavailable。

使用全局协议中的构建、隔离、锁与证据规则。若实际测试命令与预期不一致，以源码和现有 runner 为准；必须记下精确可重复命令。对本阶段不适用的检查说明理由。

## Acceptance Criteria

- 反射字段有证据来源；不将猜测布局作为实际结果；枚举可取消且有上限；不修改运行时 cache。
- 修改范围符合任务 allowlist；无核心/共享文件未授权变更。
- 必需验证均有真实证据，未运行/人工跳过不得标为 PASS。

## Progress / Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes

统一维护在 [progress.md](progress.md)，记录本阶段 Gate、commit、证据、阻塞与变更决策。未 PASS 不进入后续阶段。

## Resume Protocol

读取本文件、任务 README、progress 和全局协议；从最近一个未通过检查恢复，不重复已验收工作。
