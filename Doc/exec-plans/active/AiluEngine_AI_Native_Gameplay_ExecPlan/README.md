# AiluEngine · AI Native Gameplay ExecPlan

> 目标：让外部 Agent 在不修改引擎源码、不依赖鼠标拖拽制作资产的情况下，独立创作、运行、观察、诊断和修复物理、动画、游戏 UI 内容。三个独立 Worktree 并行开发，主工作树（或维护者指定的干净集成分支）负责公共契约和集成。

## Purpose

已有 AI Native 设施的重点从通用 Automation/MCP 基础设施转向领域能力接入。完善实际游戏开发所需的 Physics、Animation、Game UI，并将能力通过现有资产、ECS、Lua、反射、Automation、GameplayRunSession 暴露。验收以可编辑的真实资产和可回放的游戏行为为准，而非接口数量。

## Scope

| 任务 | 第一轮必做 | 后续执行（本轮选定的实用扩展） |
| --- | --- | --- |
| S0 公共契约 | 锁定基线、最小注册接入、运行快照/诊断/权限契约、工作环境隔离 | 无通用新框架 |
| S1 Physics | 3D 组件读写、碰撞体拟合、配置与实际状态诊断、3D 事件和固定步断言 | 实用 Character Controller、Layer 配置；2D/3D 共同查询语义 |
| S2 Animation | Clip/Controller/BlendSpace 资产创作，Animator 绑定、快照与事件断言 | 采样预览、接触表、导入/裁剪已有动画的可用入口 |
| S3 UI | WidgetAsset 创建/Patch、语义树、布局验证、真实输入交互 | 复用 Widget/样式、动态列表及实用 Lua 接口、简单表现动画预设 |
| S4 Integration | 逐分支集成、独立新进程与 Cook/Player 验证、动作游戏缺陷修复验收 | 长期文档及能力矩阵 |

此计划默认按以上范围实施；任何进一步缩减必做范围需维护者显式批准。各任务具体边界由其 README 和当前 milestone 决定。

## Non-goals

- 不引入 Engine 内的 AIPhysicsSystem、AIAnimationSystem、AIUIManager、模型 SDK 或 Prompt 执行层；不把 MCP 作为 Player 的运行依赖。
- 不重写 ECS/Scene、Render/RHI、Box2D/Jolt、动画求值、UI 渲染或现有 Automation 协议。
- 不创建平行资产格式、运行时 JSON DSL 或表达式语言；声明式描述仅为现有编辑操作的输入/输出，最终保存现有资产类型。
- 不追求一次性填满所有成熟引擎功能。Mesh/Compound Collider、Joint、Ragdoll、Vehicle、Convex Decomposition、骨骼重定向、IK/Motion Matching、完整 MVVM、World Space UI 等另列 follow-up。
- 不做 AI 生成骨骼关键帧、程序化生成新美术、专用战斗玩法框架或通用行为树。样例仅用于验收已有引擎能力。
- 不跨任务大规模清理 Helper 或顺手格式化；发现可合并的重复设施先登记，确有必要由集成者处理。

## Architecture Constraints

1. `Editor/Player → Engine`；Engine 不认识 Automation/MCP、Agent 或测试项目；领域原生 API 优先供 Editor、Lua、测试复用。
2. 资产 authoring、runtime 实例、预览 clone 分离。资产 GUID、Entity 完整 identity、Widget handle generation、元素 GUID 采用现有语义，不把裸指针/运行索引作为外部永久标识。
3. 读写复用现有 Reflection/ComponentDescriptor/ResourceMgr/AssetRegistry、EditorCommandManager、AutomationRegistry；领域语义校验不由通用反射替代。无任意反射内存写入。
4. 任何新接口先确认 owner/lifetime/threading/asset revision/save/load/cook；快照是安全边界上的按需 value copy，不把内部容器借给异步调用方。
5. 复用 `gameplay.start/step/input/snapshot/assert/capture/stop`，新增领域 selector/断言/事件；不能假定 Scene 固定步等于 UI layout 完成，不能伪造可交互状态。
6. 遵循 `AGENTS.md`、[PARALLEL_PROTOCOL.md](PARALLEL_PROTOCOL.md)；普通变量 snake_case，成员 `_snake_case`，静态 s 前缀，常量 kCamelCase，类型及函数 PascalCase，默认 160 列。反射生成文件由 AiluHeadTool 正常生成，禁止手工改。
7. 只新增最小、能被至少一个真实工作流消费的设施。任何额外新 Manager/Singleton/通用 Registry/新依赖均先申请批准。

## Baseline

远端 master 静态审查基线：[`34fc58931e60c8319943f78ff38a4d0e016ff35b`](https://github.com/BoomBac/AiluEngine/commit/34fc58931e60c8319943f78ff38a4d0e016ff35b)。这是分析依据，**不是强制将本地回退到此 SHA**。S0 必须锁定维护者选定的实际 HEAD，重验关键入口；若本地更先进，按现有实现收敛，禁止重复开发。

- Physics：Box2D 2D、Jolt 3D；Physics3DSystem 已有力/冲量、查询、碰撞订阅、暂停、诊断和 ReadBodyDescription。当前 3D Scene bridge 有父变换/缩放/形状限制；不应绕过。
- Animation：AnimationClip、AnimationControllerAsset、AnimationInstance、BlendSpace、Skeleton/Sprite binding、ScriptAnimator、编辑器存在。控制器内部使用 u16 索引。运行快照与资产 authoring 的 Automation 接入不足。
- UI：WidgetAsset/WidgetEditor、GameUIService、稳定 generation/GUID handle、Lua UI、输入屏蔽、焦点导航和四种 scaler 已有。GameUI 的历史 M4.A 含 USER_SKIPPED，不继承为通过。
- Automation：`asset.create` 在审查基线仅支持 script/sprite/material/prefab/texture/input_action；GameRecipe 自有更窄的 asset kind 集合。AutomationReadModel 默认描述符有 2D 刚体/碰撞体，未见 3D/Animator 的显式描述符。GameplayRunSession 已推进 Input/Scene FixedUpdate/Update/LateUpdate；实体快照和碰撞事件明显偏 2D（事件 normal 为 Vector2f）。
- 现有并行脚本 `Scripts/Parallel/PeripheralWorkspace.ps1` 能隔离 worktree、CMake、生成代码、项目、MCP 与独占桌面/GPU，但生成的任务指引绑定旧外围开发计划。新任务遵循本包协议，不沿用旧外围任务禁止修改 Engine 的条款。
- 本文档为静态设计与执行计划，未编译/运行本地源码。所有新接口、字段和示例均为目标建议，S0 确认最终命名及现有同义能力。未发生实际代码变更或 PASS。

## Target Outcome

Agent 能从空项目和合法的现有美术/动画素材出发：创建实体/物理属性、制作角色动画和 WidgetAsset，保存、重开、绑定脚本，调用真实输入与固定步回放，读取三个领域的真实状态，发现并修复受控缺陷，最后打包运行。产物在人类现有编辑器内可查看和继续编辑；无需写入 Engine 源文件。各领域单独测试通过，集成后同一动作游戏回放通过。

## Relevant Files

| 类别 | 首选阅读入口（以本地实际路径为准） |
| --- | --- |
| 全局 | `AGENTS.md`, `Doc/architecture/index.md`, `content-authoring.md`, `e2e-game-acceptance.md`, `asset-system.md`, `scene-ecs.md`, `reflection-codegen.md`, `threading.md` |
| Automation | `Editor/{Inc,Src}/Automation/AutomationRegistry.*`, `AutomationContentService.*`, `AutomationReadModel.*`, `AutomationWriteService.*`, `AutomationReflectionService.*`, `AutomationGameplayService.*`, `AutomationAssetService.*` |
| Harness | `Engine/{Inc,Src}/Gameplay/GameplayRunSession.*`, `Engine/Src/Scene/Scene.cpp`, `Doc/architecture/e2e-game-acceptance.md` |
| Physics | `Engine/{Inc,Src}/Physics/{2D,3D}/`, `Doc/architecture/physics3d.md`, 对应 Lua/Inspector/序列化 |
| Animation | `Engine/{Inc,Src}/Animation/`, `Editor/{Inc,Src}/Editors/Animation*`, `ScriptAnimator.*`, `Engine/Inc/Scene/Component.h` |
| UI | `Engine/{Inc,Src}/UI/`, `WidgetAsset.*`, `Editor/{Inc,Src}/Editors/Widget/`, `ScriptUI.*`, `Doc/architecture/{game-ui,ui-layout}.md`, `Doc/game-ui-workflow.md` |
| 并行 | `Scripts/Parallel/PeripheralWorkspace.ps1`, `Peripheral.Common.ps1`，旧 `AiluEngine_AI_Peripheral_Sprint/PARALLEL_PROTOCOL.md` 仅供环境实现参考 |

## Milestones / Milestone Overview

| 阶段 | Owner / Gate | 文档 |
| --- | --- | --- |
| S0-M0 | 集成者；共同基线、契约与环境均 PASS 后才开始领域开发 | [m0-common-contract.md](m0-common-contract.md) |
| S1-M1 → M3 | Physics Agent；每阶段独立通过 | [S1-physics/README.md](S1-physics/README.md) |
| S2-M1 → M3 | Animation Agent；每阶段独立通过 | [S2-animation/README.md](S2-animation/README.md) |
| S3-M1 → M3 | UI Agent；每阶段独立通过 | [S3-ui/README.md](S3-ui/README.md) |
| S4-M1 | 集成者；逐分支合入、完整回归 | [m4-integration.md](m4-integration.md) |
| S4-M2 | 集成者；三模块组合、受控缺陷修复、Cook/Player | [m5-game-e2e.md](m5-game-e2e.md) |

依赖：S0-M0 → {S1, S2, S3 各自串行、彼此并行} → S4-M1 → S4-M2。某领域全通过即可进入 S4-M1 队列；全部合入并通过回归后才进入 S4-M2。S4-M1/M2 有独立 gate。

## Current Milestone / Progress / Decision Log / Surprises & Discoveries / Validation / Outcomes

见 [progress.md](progress.md)；每个领域独立 progress，只有集成者编辑根 progress。计划初始状态 `NOT_STARTED`。

## Global rules

- 三个独立 Codex 会话 + 三个独立 worktree；主会话负责 S0/S4。不得跨 worktree 修改或隐式依赖其他分支未提交产物。每个里程碑单独 commit，发布前检查范围。
- 先确认实际文件、现有能力和最小复现，再实施；先小测试再 `build-debug`。编译/链接、运行、数据、视觉和权限/事务验收分开记。GPU/Editor/Desktop 独占；限制并行全量编译。
- `PASS` 是进入下一 milestone 的必要条件。`FAIL/BLOCKED/WAITING_FOR_RESOURCE/NOT_RUN/USER_SKIPPED` 不是 PASS。N/A 只用于该检查确实不适用且有依据；不准放宽 oracle 或把截图当行为断言。
- 不直接编辑 `.alasset` 内部索引、GUID、缓存或生成代码绕过业务 API。资产更新必须保留 revision/Undo/冲突语义；失败无隐藏的部分提交，确实无法回滚则结构化报告并停止。
- 诊断、快照、查询默认只读，分页/过滤、有界，正常运行时不持续采集整场景或额外分配；事件 trace 按需开，记录截断/丢失。
- 新增 Lua API 同步生成声明/示例，检测 NoLua 配置（若受影响）；Runtime 不能依赖 Editor。测试与产物写到 task 私有 `F:\AiluEngine\TestArtifacts\...`。
- 维护者负责公共 API 和范围决策；若需要共享文件改动，使用 integration-request，按协议处理，不自行另建兼容框架。

## Known Follow-ups

Mesh/Compound/Convex Collider、PhysicsMaterialAsset 持久化扩展、复杂 Joint/Ragdoll、车辆、IK/Retargeting/Motion Matching、复杂动画层、UI 完整主题/数据绑定/MVVM、世界空间 UI、完整 Editor Accessibility Tree；本轮仅在领域文档明确列入的最小范围实施。历史 E2E 文档中过时的 Game UI/动画缺口由 S4 基于证据修正，不顺手重做旧 fixture。

## Resume Protocol

- 集成者：读 AGENTS → [最新协调者交接](HANDOFF-20261205-COORDINATOR-STOP.md) → 本 README → PARALLEL_PROTOCOL/contract/根 progress → 当前 review、实际 git 状态和 owner 交接。未到 S4 不预加载其阶段。
- 领域 Agent：读 AGENTS → 本 README（只需全局契约）→ PARALLEL_PROTOCOL → 自己的 README + progress + 当前 milestone → 相关 architecture 与源码。不要加载其它领域的完整里程碑。
- Context compaction 前记录实际 SHA、当前检查点、已完成变更、下一条可执行命令、证据和 blocker。恢复后核对工作树、suite manifest、前置 PASS；不得凭聊天记忆跳过 gate。

## Coordinator handoff

2026-12-05 最新入口：[HANDOFF-20261205-COORDINATOR-STOP.md](HANDOFF-20261205-COORDINATOR-STOP.md)。用户已明确指派接任 Integration；三个领域继续获授权，旧全员停止消息已撤销。当前状态、shared 发布与验证以 progress.md 最后接续记录为准。[HANDOFF.md](HANDOFF.md) 保留早期历史，不重放其快照。

## Start Here

1. 将本目录放到 `Doc/exec-plans/active/AiluEngine_AI_Native_Gameplay_ExecPlan/`，在干净集成分支上提交文档。用户已有 dirty changes 不得自动纳入。
2. 主会话按 m0-common-contract 执行，确认公共契约、工作环境、各任务工作树基线。
3. 按 [PARALLEL_PROTOCOL.md](PARALLEL_PROTOCOL.md) 的命令和启动提示分别启动三个 Agent。
4. 完成后保持分支与证据，主会话逐个集成；最后单独执行 E2E。
