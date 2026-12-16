# AiluEngine · Game Creation Toolkit ExecPlan

> 状态：M1 PASS，M2 PASS，M3 PASS，M4 PASS，M5 PASS（本轮只到 M5） · 2026-12-16 · 仓库 BoomBac/AiluEngine · M0 明确跳过，直接从 M1 开始。
> 这是跨创作、脚本、资产、玩法、UI、验收、编辑器交互的长期任务。按 milestone 文件执行，不要一次加载全部文档。
> 建议放入 `Doc/exec-plans/active/AiluEngine_GameCreationToolkit_ExecPlan/`，不要替换既有 AI Native 计划。

## Purpose

让外部 Agent 以接近网页游戏的低摩擦方式创作 AiluEngine 游戏，在 3D 内容、可复用玩法、编辑器协同和持续迭代方面发挥已有引擎优势。重点不是新增大量 Engine Feature，而是降低 **需求 → 可试玩 → 修改 → 验证 → 交付** 的成本。

## Scope

- Python 创作 SDK / CLI、批量 authoring、简洁的项目级上下文。
- Lua 文件优先的快速迭代、可观察的 reload 契约。
- 语义素材索引、可查询的缩略图和模板化场景放置。
- 从内置项目模板中提取可组合 Gameplay 模块。
- WidgetAsset 快速创作层、可复用视觉预设。
- 可重复试玩/回归与原生 GameView 反馈。
- 以原创 3D 热气球经营原型验证冷启动 Agent 的真实创作体验。

## Non-goals

- M0：不执行前置 HTML/JS 与 AiluEngine 全量对比基准；不阻塞 M1。没有 A/B 证据不得宣称已经超越网页。
- 不新增 AI 推理平台、多 Agent 编排、专用语言、第二套 ECS/AssetRegistry/Renderer/物理、模型云服务或新图形 API。
- 不强制插件化；不将 Python、LLM、MCP 依赖引入 Engine/Player。
- 不做通用 AI 美术生成、全量重写游戏模板、复杂经营系统/NavMesh/网络/大地图等未证明必要的引擎功能。
- 不把生成的游戏变成只能由 AI 修改的黑盒，不绕过 GUID、revision、Undo、dirty/save、Cook 依赖约束。
- 不要求运行时跨设备像素级确定性，不把截图当行为通过证据。

## Architecture Constraints

```text
External Agent / Python files / CLI       Human Editor
                 |                             |
      Game Creation Toolkit                   |
      SDK · recipe compiler · catalog         |
      gameplay Lua · widget builder · presets |
                 |                             |
                 +--- Editor Automation -------+
                       Registry / transaction / asset authoring
                                 |
                       existing Engine / Editor runtime
                       ECS / Lua / UI / Physics / Render
                                 |
                       GameplayRunSession / Player
```

1. 现有 Editor Automation 是统一持久化操作入口；SDK 是外部薄层，复用现有 MCP sidecar/可信权限。不得从 Python 写 AssetDatabase、生成代码、内部场景序列化字段绕过业务接口。允许生成 project-local Lua/素材源文件，并通过 owner 的登记/更新入口提交。
2. Editor 与 Agent 操作同一权威内容。稳定 URI/GUID、expected_revision/expected_hash、幂等与明确冲突；不可自动覆盖用户首次修改后的内容。Edit/Play 隔离保持现状。
3. Engine 只暴露一般 Runtime 原语。玩法优先 Lua + Prefab + WidgetAsset，通用底层缺口仅在必要且有验收证据时局部补齐。
4. 不做全局框架、复杂服务依赖注入或 DSL 解释器。高层创作方法应编译为现有 API/数据；新增 RPC 必须说明旧 API 不能满足的原子性、诊断或批量需求。
5. 主线程/owner 修改；异步工作不阻塞其推进线程。资源等待、预览、读回、发布遵守既有 RHI/RenderGraph 生命周期；不直接读取可变 ECS 或 GPU 裸指针。
6. 所有工具操作有 bounded input/output、timeout/cancel、error code、精确失败域；权限由可信 host 授予，不允许请求自我提升权限。不可自动取代现有 Play/Editor 实例。
7. 开发规范：变量 snake_case，成员 _snake_case，静态量 s 前缀，常量 kCamelCase，类/函数 PascalCase，160 列目标；不得全仓格式化。
8. 构建、原生窗口/GPU 测试、工作树与资源占用遵守 checkout 的 AGENTS.md 及相关 skills。默认按现有正式 Debug preset；没有真实运行环境记 NOT_RUN/BLOCKED，不能伪造 PASS。

## Baseline（2026-12-16，GitHub master 静态检查）

| 现有能力 / 证据 | 本次延伸 |
|---|---|
| `Editor/Inc/Automation/AutomationContentService.h`、对应 cpp 已注册 asset.create/write_script 和 game.recipe.preview/apply，现有 recipe 上限 64 assets / 256 entities | M1 简化组合，受控扩容/批次，不删除安全上限 |
| `Tools/AiluMcpServer/ToolCatalog.cs` 从 automation.list_methods 构建动态 Schema | SDK 复用正式 MCP client，按需发现，避免第二套协议 |
| `Tools/SceneRecipes/warm_living_room/{common,rpc,setup,import,iterate}.mjs` 存在场景专有 asset.query / GUID / capture 胶水 | 提炼通用 authoring 体验；保留旧样例 |
| `ScriptSystem::ValidateScriptSource/OnScriptFileChanged`、LuaLS、typed 资源引用；`Test/NativeUIUsabilityAcceptance.py` 已有同 run 热重载修复用例 | M2 文件迭代及故障恢复，不重写 Lua 系统 |
| `Engine/Res/ProjTemplate/` 已有 Empty、Space Shooter、Top Down Shooter、Platformer、First Person、RPG、Rendering/UI Showcase | M4 抽取实用模块，不重新制作所有模板 |
| `Doc/architecture/game-ui.md`、WidgetAuthoring、GameUIService、ui.inspect/interact/validate_layout、UI preview | M5 声明式简洁创作、缩放验证和正常 WidgetAsset |
| `GameplayRunSession` / AutomationGameplayService / ViewCaptureService / E2EGameAcceptance | M6 组合输入、事件、快照、截图，生成可读回归报告 |
| `Doc/architecture/runtime-lifecycle.md`、ProjectTemplate、Cook/Player、Agent Dock | M7 完善创作会话和独立试玩交付 |

实际 checkout 可能包含更新；执行前仅需核对当前 milestone 的文件及 AGENTS.md，不启动额外 M0 审计。源码为准，计划中的新 API 名称均为建议 contract，需要与已存在接口对齐。若已有同类完整功能，复用并通过本阶段验收，而非重复建设。

已阅读的参考资料：
- `Doc/architecture/{content-authoring,runtime-lifecycle,game-ui,e2e-game-acceptance}.md`
- `Doc/exec-plans/completed/ai-native-engine/AiluEngine_AI_Native_ExecPlan/README.md`
- `Doc/exec-plans/active/AiluEngine_AI_Native_Gameplay_ExecPlan/progress.md`
- `Engine/Res/ProjTemplate/README.md`、`Doc/exec-plans/completed/S5_Game_Template_Quality/README.md`

原 AI Native 基础和 Physics/Animation/Game UI 集成已有验收记录；部分 Physics3D 测试仅限 task-private provider，不等同于默认 SDK 的无条件保证。此次计划不得借机变更 provider 或重新跑全部历史验收。

## Target Outcome

冷启动 Agent 仅依赖 Toolkit 的短文档、示例、可发现 schema 和素材目录，使用现有 Editor/Player 二进制完成原创可玩 3D 游戏；一般内容修改无需引擎编译；可重复保存、重开、修改、试玩和 Cook。

最终交付重点：创建脚本更短、减少往返及人工介入、修改立刻可见、失败可定位和恢复、已有编辑器设施仍可用。性能指标是记录和改善目标，不是未经测量的承诺。

## Relevant Files

各 milestone 给出具体入口。优先 `Tools/AiluMcpServer/`、`Editor/{Inc,Src}/Automation/`、`Tools/SceneRecipes/`、`Engine/{Inc,Src}/Framework/Script/`、`Engine/Res/ProjTemplate/`、`Engine/{Inc,Src}/UI/`、`Test/`。建议新增项目外部工具目录 `Tools/GameCreation/`，内部 README 与最小示例做唯一入口。

## Milestone Overview

| Stage | 文件 | 交付 | 退出条件 |
|---|---|---|---|
| M0 | 不实施 | 网页 A/B 基准延期 | USER_SKIPPED，不作为 M1 前置 |
| M1 | [m1-creation-sdk.md](m1-creation-sdk.md) | Python SDK/CLI 与批量创作 | 冷 Agent 生成并修改真实场景，保存重开，冲突/错误回滚 |
| M2 | [m2-lua-iteration.md](m2-lua-iteration.md) | Lua 文件迭代与可靠 reload | 好→坏→好修改，运行状态策略明确，用户可立即验证 |
| M3 | [m3-semantic-assets.md](m3-semantic-assets.md) | 语义素材库与批量放置 | 真实资源检索、放置、复用、截图和持久化 |
| M4 | [m4-gameplay-kit.md](m4-gameplay-kit.md) | 可组合玩法模块 | 两个不同玩法场景复用、生命周期/Player 验证 |
| M5 | [m5-ui-visual-authoring.md](m5-ui-visual-authoring.md) | UI builder、视觉 preset | 正式 WidgetAsset、布局/输入、多预设截图 |
| M6 | [m6-playtest.md](m6-playtest.md) | 自动试玩 DSL 与诊断报告 | 固定重放、故障红绿验证、日志/实图/断言闭合 |
| M7 | [m7-creator-workflow.md](m7-creator-workflow.md) | 创作会话、检查点与最终试玩交付 | 冷 Agent 生成原创游戏并完成后续迭代、标准 Player |

严格依次 M1 → M2 → M3 → M4 → M5 → M6 → M7。除 M0 已明确跳过外，任何阶段不是 PASS 均不得进入下一阶段。禁止自行并行跨阶段实现。阶段内允许先跑通最小用例再完善必要边界。

## Global Rules / Validation

- 每阶段先读现有 owner 和最相近测试，给出简短实现清单，直接推进；不为历史方案做无关重审。
- 只针对本 milestone 做必要的构建、相关回归与真实内容测试；任务私有工程、输出目录、进程和 GPU 资源。按 `AGENTS.md` 使用现有脚本，正式 Debug 构建；禁止修改或清理用户原有 dirty changes、缓存/SDK/provider。
- 验收分为：静态/单元、Automation/MCP、真实运行行为、图像传输、数值/视觉、Cook/Player。分别记录 PASS/FAIL/NOT_RUN/NA。必要 gate NOT_RUN 不得签收。
- 每次效率优化在 progress 或仓库已有优化记录位置写：问题、原因、方案、原理与取舍、对比数据（有才写）、验证与局限。不要求为每个优化额外制作耗时报告。
- 轻量记录同场景 RPC 数、生成/应用时间、脚本更新到首帧、测试用时（可获得则记录）；同机器同规模，明确 cold/warm、统计口径，不因 M0 跳过而补做网页 A/B。
- 视觉证据是真实 capture；人工/模型视觉审查记录可见问题，不把 PNG 存在或渲染非黑等同视觉品质合格。引用 run/step/revision。
- 建议产物根 `F:\AiluEngine\TestArtifacts\game-creation-toolkit\mX\`，使用 checkout 支持的私有资源协调工具。测试资产不得混入正式源码，合法可复用小示例除外。
- 源码/架构变更更新正式 architecture 文档；低层新接口同步生成声明及示例；不反射暴露所有私有状态。

## Known Follow-ups

- M0 未来择机执行：同模型/需求/资产与预算的 HTML vs AiluEngine A/B，比较首次可玩、迭代、token/tool calls、人工干预与回归。不是本任务的前置或退出门禁。
- 更大场景流式创作、专业导航/复杂经济与任务、素材 embedding、复杂 UI CSS-like 布局、跨设备运行、插件生态，仅按真实游戏需求另立计划。
- M7 结束后根据真实过程记录决定下一轮，不预设大规模基础架构重构。

## Outcomes / Resume Protocol

M1、M2、M3、M4 已完成实现与真实验收；M5 已完成真实验收，本轮停在 M5，后续 milestone 未实施。状态唯一入口 [progress.md](progress.md)。
每次恢复只读 README、progress 和当前 mX 文件；再读其 Relevant Files 和最近的失败证据。先核对当前 branch/dirty 状态，继续未完成步骤。只有当前 gate PASS 后提交阶段记录并更新 Current Milestone；若源码或证据与旧决策冲突，先记 Surprises & Discoveries，并以最新事实为准。不得跳过必要验收或擅自进入后续阶段。
