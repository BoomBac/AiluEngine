# S2 · Animation AI Native

## Purpose / Scope

使 Agent 能从已有动画素材创建真实 Clip、Controller、BlendSpace，绑定 Animator，观察状态/转换/事件并进行采样预览与回放验证。重点是将已有 2D/3D 动画架构的能力传递到内容制作层，而非重写动画核心。

## Non-goals / Architecture Constraints

不新增第二套状态机、动画节点格式或表达式解释器，不重写 skinning/骨骼绑定/RenderGraph。动画资产用既有 Object/Asset handler；名称/稳定 ID 在 authoring 边界解析成现有 u16 indices，不能让 Agent 操作裸索引。Runtime 与 Editor 无反向依赖。预览不污染运行实例或源资产。IK、retargeting、复杂多层/混合、AI 生成骨骼关键帧另列 follow-up。

## Baseline

`AnimationControllerAsset` 有 Parameters/States/Transitions/AnyStateTransitions/EntryState、`AnimationInstance` 持有状态时间、参数、transition、trigger；AnimationSystem 支持参数命令/PlayState/RootMotion/Events、Skeleton 和 Sprite binding；`ScriptAnimator` 有 Play/SetFloat/SetTrigger/事件/速度。审查时 `asset.create` 不含动画 kinds，AutomationReadModel 未见 Animator 显式描述符；源码已存在 Sprite animation，不照抄早期 Mario 文档中的过时缺口。以 S0 确认的实际能力为准。

## Target Outcome

从真实导入 Clip/序列帧制作 controller 与 blend space，用公开 API 绑定实体，保存后在既有编辑器继续编辑；可由 Lua 驱动，按固定步读取状态、权重、时间、参数、事件，诊断转换不触发/绑定失败，并生成真实采样截图。

## Relevant Files / Write Allowlist

`Engine/{Inc,Src}/Animation/**`、`Framework/Script/ScriptAnimator.*`、动画专属 asset handler/artifact、`Editor/{Inc,Src}/Editors/Animation*`、AnimatorComponentEditor、`AutomationAnimation*`、S2 专属测试与文档。共享 Component/EntitySerializer/PrefabSystem/ScriptSystem、AssetDocument/BuildAssetGraph、AutomationContentService/ReadModel/GameplayRunSession/CMake 等按 integration-request。首读动画 header 和调用路径、asset-system/scene-ecs/threading；历史动画设计文档不代替源码。

## Milestones

| Gate | 结果 | 文档 |
| --- | --- | --- |
| M1 | 动画资产创作、校验、patch/绑定 | [m1-asset-authoring.md](m1-asset-authoring.md) |
| M2 | Runtime Snapshot、事件/转换诊断与断言 | [m2-runtime-observation.md](m2-runtime-observation.md) |
| M3 | 采样预览、接触表、已有 Clip 导入/裁剪工作流及领域闭环 | [m3-preview.md](m3-preview.md) |

## Current Milestone / Progress / Decision Log / Surprises & Discoveries / Validation / Outcomes

见 [progress.md](progress.md)。每个 gate 独立 PASS 后进入下一阶段。

## Known Follow-ups

Retargeting、IK、复杂层、Motion Matching、自动 keyframe 生成、完整 graph editor 重构；本轮不增加实际游戏未消费的抽象。

## Resume Protocol

只读根契约/协议、本 README、progress、当前 milestone，核对 worktree/manifest 与 S0 PASS。共享接入按请求执行，禁止读取/修改其他 Agent 的工作树。
