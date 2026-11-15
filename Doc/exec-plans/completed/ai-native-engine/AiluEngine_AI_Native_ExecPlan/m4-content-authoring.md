# M4 — Code-Driven 2D Content Authoring

## Purpose

让 Agent 通过稳定高层操作从空场景创建可运行的 2D 游戏内容，减少直接编辑场景文件或手动操作 Editor 的依赖。

## Scope

- 补全 Sprite、2D Physics、Camera、Script 等组件的 Automation 描述与资源引用。
- 实现可审计的脚本 Asset、简单纹理/材质/Prefab 创建或导入、绑定及失败回滚。
- 引入**轻量可选**的声明式 `GameRecipe`，按语义构建常见 2D 对象组合。
- 对现有 Engine 资源体系保持兼容。

## Non-goals

不自动生成大型 3D 模型，不开发完整可视化关卡编辑语言，不重写 AssetRegistry，不自动下载未知第三方资产，不让 Recipe 成为平行 ECS。

## Architecture Constraints

- 使用 `AssetRegistry`、现有 ResourceMgr/Import 入口、Scene Command 和 Reflection/Adapter；新资产功能先明确所有权和 GUID/依赖链。
- 生成物应有明确源文件、Asset GUID、脚本路径与资源引用，并且可保存、重载、重新打开。
- 结构编辑通过可撤销 Command/Transaction；文件/Asset 创建另需安全的 staged commit/rollback，不将跨文件写入误称为完全原子。
- Recipe 是对常用操作的声明式封装，不让 Engine 硬编码“生成太空射击游戏”。
- LUA Script Asset 创建与热重载必须遵守当前脚本系统 lifecycle 和错误报告机制。

## Baseline

`scene.create_entity` / `scene.add_component` / `scene.set_property` / `asset.query` / `asset.inspect` 已存在；`Engine/Scene/Component.h` 有 `SpriteRendererComponent`、`ScriptComponent`；Lua ScriptSystem、Physics2D、Prefab 系统已存在。尚未证明 Agent 能通过 Automation 自动创建完整 2D 脚本/资源并持久化。

## Target Outcome

Agent 从空白场景创建一个可控 2D 玩家、摄像机、障碍、基础 UI 和 Lua 行为，保存并重新载入后仍能通过 M3 Harness 自动运行、响应输入、触发碰撞与输出状态。

## Relevant Files

`Editor/Src/Automation/{AutomationAssetService,AutomationReflectionService,AutomationReadModel,AutomationWriteService,AutomationAdapter}.cpp`、`Engine/Inc/Scene/{Component,PrefabSystem,Scene}.h`、`Engine/Inc/Framework/Script/*`、`Engine/Inc/Assets/*`、`Doc/architecture/{asset-system,scene-ecs,reflection-codegen}.md`、`Test/Asset*Smoke*`、`Test/Script*Smoke*`（以实际 repo 为准）。

## Implementation Steps

1. 以 `reflection.get_type_schema`、`scene.add_component` 及现有 Component Descriptor 对 Sprite/Script/Collider2D/RigidBody2D/Camera 的可操作范围做真实审计；只补缺口，不手写第二套组件系统。
2. 提供受控 `asset.create`、`asset.write_script`、`asset.import` 或等价组合，限制工作目录、支持 hash/revision 校验、失败回滚；脚本文件生成需遵从 M0 Policy。
3. 补全 Asset GUID、Entity GUID、Component stable type、Prefab reference、Script reference 的结构化绑定机制。
4. 定义最小 `GameRecipe` schema：`id`、`version`、`entities`、`components`、`asset_refs`、`scripts`、`camera`；允许局部对象引用解析、dry-run diff、执行结果 mapping。
5. Recipe 编译为已存在的 Automation Command/Transaction 和受控 Asset 操作。优先补 `2d_player`、`2d_projectile`、`2d_enemy`、`2d_camera`，避免模板激增。
6. 保证重复执行同一 Recipe 有幂等更新/冲突报告，不无条件复制实体或覆盖用户资产。
7. 创建小型 2D fixture：玩家移动/跳跃或 Pong 交互，验证空场景生成、保存重载、Input replay、脚本错误诊断。

## Acceptance Criteria

- [x] 从空场景用 Automation 创建可玩的 2D fixture，无人工拖拽 Inspector。
- [x] 所有资源具有稳定标识和可重开引用，重新启动 Editor/Player 后仍可用。
- [x] 多次 Recipe 运行不会无提示地复制或覆盖对象；冲突和回滚有审计结果。
- [x] Lua 编译/加载错误与资源引用错误可结构化反馈给 Agent。
- [x] M3 输入、行为断言和 M2 Capture 可以在新生成场景上运行成功。
- [x] Debug 构建、Asset/Script/Scene 测试通过。

## Validation

2D fixture 生成 → 保存 → 重开 → 输入重放 → 截图/断言；另测资源创建中途失败/撤销/路径拒绝；`F:\AiluEngine\TestArtifacts\ai-native-engine\m4\`。

结果（2026-11-14）：Debug 全量构建 exit=0；`M4.ContentAuthoring` / `M4.Diagnostics` / `M4.Rollback` / `M4.Reload`
全部 passed；live MCP `game.recipe.preview → asset.create → gameplay.start/input/step/snapshot/assert/capture/stop`
PASS，step0/step60 PNG 均可读取，step60 画面中 sprite 已移动到 x≈6；M0/M1/M2/M3 回归无失败。

## Decision Log

- **D-021 Recipe 形态**：Recipe 是 Automation 输入对象，也可由 `recipe_path` 读取 project JSON；不新增 Engine
  runtime 类型或资产文档格式。
- **D-022 Recipe 所有权**：普通实体在 `TagComponent._tag` 写入 `recipe:<recipe_id>:<entity_id>`；重跑按该值更新，
  MainCamera 按 `_tag == "MainCamera"` 匹配。名称冲突在场景修改前失败。
- **D-023 脚本权限**：`asset.write_script` 是 destructive（无 Undo）；recipe 不覆盖内容不同的已有脚本，只返回
  `script_content_conflict`。脚本替换必须由 Agent 显式调用 write_script。
- **D-024 Asset 持久化**：创建成功后调用 `SaveAllUnsavedAssets` 更新 project asset database；失败时回滚已创建
  asset/文件并恢复已更新脚本源文件。跨文件提交不声明为完全原子。
- **D-025 Harness 输入声明**：`gameplay.start` 增加可选 `input_actions`，生成内容可用自己的 action 名；省略时保持
  M3 的 HarnessMove/Jump/Attack 默认值。

## Surprises & Discoveries

- 现有 Scene Component 类型较多，但“有组件类型”不等于“有 Agent 完整创建-配置-运行-保存能力”；Sprite、Script、
  RigidBody2D、Collider2D 原先没有 automation descriptor。
- Batch mode 的 `ResourceMgr::Finalize` 不保存 asset DB；仅 `SaveAsset` 不足以让重启后的 GUID 引用可解析。
- `Guid::IsValid()` 只检查非空，不能用于区分 GUID 与 asset URI；asset_refs 解析必须显式检查 GUID 形态。
- JsonArchive 不会自动创建父目录；authoring 创建文档前必须确保目标目录存在。
- M3 probe/Gameplay fixture 不依赖 Lua；M4 首次把 Lua ScriptComponent、InputSystem action 和固定步进串起来验证。

## Known Follow-ups

- 程序化粒子和更复杂 UI、3D/动画、外部素材生成属于后续增强；在 M6 只实现满足最小 2D 游戏所需的内容。
- Texture import / 外部素材上传、Prefab 实例化绑定、脚本公开标量快照仍未纳入首版 Recipe。
- Recipe 目前一次应用一个文件；多 Recipe 依赖排序和局部 `$entity` 引用留待 M6 需要时扩展。

## Outcomes

M4 完成并通过验收。新增 Editor `AutomationContentService`（`asset.create` / `asset.write_script` /
`game.recipe.preview` / `game.recipe.apply`）、Sprite/Script/RigidBody2D/Collider2D component descriptors、
`ScriptSystem::ValidateScriptSource`、`gameplay.start input_actions`，以及 4 个 M4 batch 测试和 live MCP 证据。
证据与状态见 `progress.md` 和 `F:\AiluEngine\TestArtifacts\ai-native-engine\m4\`。

## Resume Protocol

M3 `passed` 后开启；先做可操作范围审计，再打通 Script Asset + 资源绑定，最后实现最小 Recipe。
