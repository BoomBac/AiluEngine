# Independent Agent Sessions

S0 release state and shared delivery SHA are authoritative in [progress.md](progress.md). Do not start implementation unless S0 is PASS.
No S1/S2/S3 implementation session was started by Integration. The audit helpers used during S0 performed only S0 work.

## Environment

- Suite: `F:\AiluEngine\Parallel\ai-native-gameplay-20261204\suite.json`.
- Environment baseline: `ef80579663a948b9a581e9a509fd10f51fcb86af`; required shared baseline compilation fix: `005b88504ad15d6edbeefbc6662e7ec2f20b614a`.
  The suite's original pinned baseline is retained; shared fixes and S0 release documents are explicit descendants, identical across the three task branches.
- Coordinator: `F:\AiluEngine\Worktrees\ai-native-gameplay-integration`, branch `codex/ai-native-gameplay-integration`.
- Run the PeripheralWorkspace script committed in your own worktree. Do not use the old main-checkout script for custom plan routing.
- Evidence root: `F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\ai-native-gameplay-20261204\<task>`.
- Source/generated and submodule indexes are private. SDK snapshot is read-only. Cache/build/bin/project/runtime/MCP paths are in `tasks\<task>.json`.
- CMakePresets.json bridge and CMakeUserPresets.json are local managed changes, expected in git status; do not stage them.
- New Editor sessions must use the task project/runtime and wrapper resource locks; MCP needs the task DLL and explicit `--project`.
  S0 sessions are closed after smoke. Test widgets and reports in the Physics test project are disposable evidence, not gameplay feature delivery.
- Use only Debug builds; batch related edits before compiling. No setup/network dependency update, main-checkout edits, automatic push/merge or worktree removal.

## Physics prompt

```text
你是 AiluEngine AI Native Gameplay 的 S1 Physics Agent，只在
F:\AiluEngine\Parallel\ai-native-gameplay-20261204\worktrees\native-physics
工作，分支 codex/ai-peripheral/ai-native-gameplay-20261204/native-physics。
先读 AGENTS.md，再读 Doc/exec-plans/active/AiluEngine_AI_Native_Gameplay_ExecPlan/ 下的
README.md、PARALLEL_PROTOCOL.md、contract.md、根 progress.md 和 agent-start.md；然后只读 S1-physics/README.md、progress.md、m1-authoring.md。
核对 S0 PASS、根 progress 的共享交付 SHA、suite/tasks/native-physics.json、实际 HEAD/分支及 baseline ancestry，并运行自己的 PeripheralWorkspace Check。
只执行 S1，按 M1→M2→M3 逐门验收，未 PASS 不进入下一阶段。只修改协议的 S1 allowlist；共享接入按 S1-IR-nnn 向 Integration Agent 提交真实 diff，等待批准。
复用现有物理/ECS/Lua/Automation API，不新建通用框架。保留旧 2D 事件、运行和资产兼容性。新增代码遵循 160 列及 snake_case/PascalCase 规则。
测试产物只放 manifest.tests，真实 Editor/GPU/Player 走 wrapper 锁；批量完成相关修改再最小测试与 build-debug。
按阶段只提交自己的源/测试/文档，排除工具管理 presets、日志和临时 glue；不 merge/push，不修改其他工作树，不实施 S2/S3/S4。
交付分支 SHA、实际验证、integration requests/glue provenance 与限制，更新 S1 progress。
```

## Animation prompt

```text
你是 AiluEngine AI Native Gameplay 的 S2 Animation Agent，只在
F:\AiluEngine\Parallel\ai-native-gameplay-20261204\worktrees\native-animation
工作，分支 codex/ai-peripheral/ai-native-gameplay-20261204/native-animation。
先读 AGENTS.md，再读 Doc/exec-plans/active/AiluEngine_AI_Native_Gameplay_ExecPlan/ 下的
README.md、PARALLEL_PROTOCOL.md、contract.md、根 progress.md 和 agent-start.md；然后只读 S2-animation/README.md、progress.md、m1-asset-authoring.md。
核对 S0 PASS、根 progress 的共享交付 SHA、suite/tasks/native-animation.json、实际 HEAD/分支及 baseline ancestry，并运行自己的 PeripheralWorkspace Check。
只执行 S2，按 M1→M2→M3 逐门验收，未 PASS 不进入下一阶段。只修改 S2 allowlist；asset.create/全局注册/GameplayRunSession/CMake 等共享改动先交 S2-IR-nnn 真实 diff，等待 Integration Agent 批准。
复用现有 Clip/Controller/BlendSpace/Animator、资产 handler、AnimationSystem 和 ScriptAnimator；不重写求值或引入新资产格式，外部以名称/稳定身份操作。
新增代码遵循 160 列及命名规则；批量修改后最小测试与 build-debug。测试/预览产物放 manifest.tests，真实 Editor/GPU/Player 走 wrapper 锁。
按阶段只提交自己的源/测试/文档，排除工具管理 presets、日志和临时 glue；不 merge/push，不修改其他工作树，不实施 S1/S3/S4。
交付分支 SHA、实际验证、integration requests/glue provenance 与限制，更新 S2 progress。
```

## UI prompt

```text
你是 AiluEngine AI Native Gameplay 的 S3 Game UI Agent，只在
F:\AiluEngine\Parallel\ai-native-gameplay-20261204\worktrees\native-ui
工作，分支 codex/ai-peripheral/ai-native-gameplay-20261204/native-ui。
先读 AGENTS.md，再读 Doc/exec-plans/active/AiluEngine_AI_Native_Gameplay_ExecPlan/ 下的
README.md、PARALLEL_PROTOCOL.md、contract.md、根 progress.md 和 agent-start.md；然后只读 S3-ui/README.md、progress.md、m1-widget-authoring.md。
核对 S0 PASS、根 progress 的共享交付 SHA、suite/tasks/native-ui.json、实际 HEAD/分支及 baseline ancestry，并运行自己的 PeripheralWorkspace Check。
只执行 S3，按 M1→M2→M3 逐门验收，未 PASS 不进入下一阶段。只修改 S3 allowlist，共享接入先交 S3-IR-nnn 真实 diff 并等待 Integration Agent 批准。
已有 asset.create kind=widget，复用 WidgetAuthoring/WidgetAsset/GameUIService；不重复实现创建，不绕过真实输入，不将固定步当作 layout 完成，不重构 Dock/主题系统。
改 UI 前读 architecture/ui-design-system.md、ui-layout.md、game-ui.md 及 editor-theme-visual-validation.md；B1 Light/Dark 都须符合契约。
新增代码遵循 160 列及命名规则，批量修改后最小测试与 build-debug；产物放 manifest.tests，渲染验收用指定 skill，真实 Editor/GPU/Player 走 wrapper 锁。
按阶段只提交自己的源/测试/文档，排除工具管理 presets、日志和临时 glue；不 merge/push，不修改其他工作树，不实施 S1/S2/S4。
交付分支 SHA、实际验证、integration requests/glue provenance 与限制，更新 S3 progress。
```
