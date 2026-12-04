# S1 · Physics AI Native

## Purpose / Scope

让 Agent 能可靠创建 2D/3D 碰撞体与刚体、批量配置场景、读取真实物理状态及原因、进行空间查询和可重放验收。补齐最具游戏实用价值的 3D Character Controller 与 Layer 配置。保留 Box2D/Jolt，优先复用既有原生接口。

## Non-goals / Architecture Constraints

不重写 solver，不统一 2D/3D 底层 World，不暴露 Jolt/Box2D 句柄；不引入 AI physics subsystem。Mesh/Compound/Convex Hull、joint/ragdoll/vehicle、PhysicsMaterialAsset 留待后续，除非现有能力可无额外设计直接复用。物理查询只能在合法 owner 安全点执行；不能绕过同步、暂停、生命周期和现有层过滤。遵循根 README、公共契约及并行协议，仅在 S1 allowlist 内修改。

## Baseline

`Physics3DSystem` 已有 AddForce/AddImpulse、Get/SetVelocity、SetKinematicTarget、Raycast/SphereCast/OverlapBox、Subscribe、HasBody、ReadBodyDescription、GetDiagnostic。支持正有限缩放及指定形状语义，非 identity parent 等当前限制有诊断。2D 已有组件描述符及 GameplayRunSession 接触记录；3D snapshot 和默认组件描述符待完善。以 S0 实测基线为准。

## Target Outcome

Agent 可通过真实 Automation 建立可玩物理场景，使用 GUID 读取实际 collider 与 authored 配置、确认接触和速度、控制角色走/跳/坡面并诊断碰撞层错误；保存/重载后行为一致。功能同时可供普通 C++/Lua 使用。

## Relevant Files / Write Allowlist

`Engine/{Inc,Src}/Physics/{2D,3D}/**`、物理专属 `ScriptPhysics*`、物理专属 ComponentEditor、`Engine/Src/Assets/ScenePhysics3D.cpp`、`Editor/{Inc,Src}/Automation/AutomationPhysics*`、S1 专属测试和目录。共享 `Component.h`、Scene/serializer/prefab、ScriptSystem/ScriptEntity、AssetDocument、AutomationReadModel/GameplayRunSession、CMake 和 generated 全局文件由集成者处理。先读 `Doc/architecture/physics3d.md`、scene-ecs/threading 及当前源码；2D doc 若为历史稿仅作背景。

## Milestones

| Gate | 结果 | 文档 |
| --- | --- | --- |
| M1 | 组件创作、碰撞体拟合、配置诊断 | [m1-authoring.md](m1-authoring.md) |
| M2 | 运行快照、3D 接触、查询及固定步断言 | [m2-observation.md](m2-observation.md) |
| M3 | 实用角色控制、Layer 配置、领域验收 | [m3-character-controller.md](m3-character-controller.md) |

## Current Milestone / Progress / Decision Log / Surprises & Discoveries / Validation / Outcomes

见 [progress.md](progress.md)。S0 必须 PASS 才开始 M1；每阶段 Gate PASS 才推进。

## Known Follow-ups

复杂形状、材质资产、约束、物理动画、车辆、角色网络预测/回滚；2D 高级角色控制按实际游戏需求后续补齐，不以共同接口强行抽象两套 solver。

## Resume Protocol

读根契约、协议、此 README、progress、当前 milestone；核对 worktree/manifest，禁止读写 S2/S3 工作树。公共缺口登记 integration-request，不自改共享文件。
