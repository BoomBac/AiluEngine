# Content Authoring Automation

## Purpose

本文档描述当前 Editor 如何把结构化的 2D 内容描述转换为真实 Asset、Entity、Component 与脚本文件，以及该链路的
所有权、持久化、冲突和权限边界。

主要入口：

- `Editor/Inc/Automation/AutomationContentService.h`
- `Editor/Src/Automation/AutomationContentService.cpp`
- `Editor/Src/Automation/AutomationReadModel.cpp`
- `Engine/Src/Framework/Script/ScriptSystem.cpp`
- `Engine/Inc/Assets/AssetDocument.h`

## Automation surface

`AutomationContentService` 注册以下内容方法，并注册 Build Profile 补充根查询/编辑方法：

```text
asset.create        project:// 下的 ScriptAsset / Sprite / Material / Prefab / Texture2D / InputActionAsset / WidgetAsset 创建
asset.write_script  替换已有 ScriptAsset 的 Lua 源文件（destructive）
game.recipe.preview 解析 GameRecipe 并返回 dry-run diff / conflicts
game.recipe.apply   创建 recipe assets，然后把实体/组件修改作为单个事务应用
build.profile_roots.get/.set 查询/编辑指定 profile 的补充资产根
```

`asset.create` 和 `game.recipe.apply` 属于 safe-write；`asset.write_script` 属于 destructive-write，因为它会无 Undo 地
替换脚本内容。Recipe 自身不允许覆盖已存在且内容不同的脚本，只报告 `script_content_conflict`；脚本更新必须显式走
`asset.write_script`。重开项目时仅有数据库 metadata 的 ScriptAsset 先通过 ResourceMgr 正常载入，再检查源/expected_hash 并提交；
不能将尚未载入的合法脚本误报为类型冲突。载入失败不写源或资产，最终保存仍遵循原有通用 handler/登记路径。

### Texture and input-action assets

`asset.create kind=texture` 接受 project-local 图片 `source_path`，通过 `ResourceMgr::ImportResource` 导入并生成
Texture2D `.alasset`；Art 文件先作为初始 fixture 内容复制到 project，不在 Automation 中输入任意绝对路径。
`asset.create kind=input_action` 接受 `action_maps` 与 `contexts`，生成可由 `input:load_action_asset` /
`input:push_context` 使用的 InputActionAsset。M6 fixture 的 `project_assets.json` 使用这两类资产提供真实 CC0
纹理和普通 Play mode 输入。

### Widget assets

`asset.create kind=widget` 与 Asset Browser 的 Widget 创建入口共用 `WidgetAuthoring`，沿用 ResourceMgr/WidgetAsset handler。
WidgetAuthoring 仅构造、验证 Widget body 并判断内容是否可复用，持久化与原地登记分别调用所有普通资产共用的
`ResourceMgr::CreateAndSaveAsset` / `RegisterAssetDocument`；它不直接操作索引或发布资源。省略 `widget` 时创建含空 Canvas 的默认资产：

```json
{"kind":"widget","asset_path":"project://UI/HUD.alasset"}
```

可选 `widget` 对象使用现有 WidgetAsset 文档 body 的 `_design_size` / `_root` 序列化结构；它不能携带 `_header` 身份字段。
控件与 child slot 按现有类型/布局契约在反序列化和保存前验证。失败的 `error.details.diagnostics` 包含 `asset_path`、
`control_path`、`actual_type`、`expected_type`、`code` 和 `message`，不会把错误树留到 Play 才断言。

若项目目录已经有合法但未登记的 Widget 文档，显式在其原 URI 登记，保留文档 GUID：

```json
{"kind":"widget","asset_path":"project://UI/Existing.alasset","register_existing":true}
```

`register_existing` 与 `widget` / `source_path` 互斥；此入口不复制源文件到另一路径。相同路径/类型的默认重复创建或相同
控件树请求复用已有 GUID，不覆盖不同内容或其他资产类型。跨路径重复 GUID 被拒绝。响应沿用 `asset_path`、`asset_guid`、
`type`、`kind`、`created`，新增 `reused` 和 `action`（`created` / `registered` / `reused`）。创建/登记不修改 Build Profile
的 `additionalAssets`；资源是否进入包取决于消费者的持久引用和独立的依赖收集。


## Script resource declarations

脚本资源引用来自 Lua 变量声明，复用 `-- @property` 和现有 ScriptComponent Inspector。没有独立资源引用窗口或手工依赖编辑 API。

```lua
local Controller = {}
-- @property
Controller.pause_menu = Widget("project://Widgets/Pause.alasset")
-- @property
Controller.actions = InputAction("project://Input/Actions.alasset")
function Controller:on_create()
    ui.create_widget(self.pause_menu)
    input:load_action_asset(self.actions)
end
return Controller
```

Widget/InputAction/VfxAsset 与既有 Sprite、Texture2D、Material、Mesh、SkeletonMesh、AnimationClip、AudioClip、Script、Prefab 工厂接受可选的固定 URI/GUID。
无参工厂保留空 typed reference，供 Inspector 配置；运行时保持 opaque Asset Handle，不暴露 GUID/path；UI/Input 直接接受 typed 引用，原字符串入口兼容。工厂只解析登记元数据与类型，不强制加载 GPU 目标。
将引用交给 `entity:get_sprite():set_sprite(...)` 时，SpriteRenderer 会加载首次使用的 Sprite 及其纹理，并通过 AssetRegistry 发布渲染对象。Lua 可以据此在运行时生成有图像的实体，场景无需预先放置相同精灵。`AudioClip` 的加载与声道模式使用反射枚举，从项目文档和 Cooked Player 读取相同的值。
LuaLS 的工厂参数和 typed loader 重载随正常 AiluHeadTool 生成。
类型兼容在工厂、保存、Collect 和 Verify 中统一沿反射继承链判断，例如 Mesh 引用可接受 SkeletonMesh，反向不成立。

`AnalyzeScriptDeclarations` 是 Engine 层无副作用解析入口。它识别支持的明确资源构造声明、属性默认值和已知 UI/Input 加载入口，跳过注释及字符串中的伪声明；
导入/加载/保存、Inspector 与 Build/静态 Verify 共用它，不在构建或 Inspector 中执行 Lua chunk。运行时实例仍按原生命周期执行 Lua prototype。
支持范围不等于通用 Lua 求值：拼接、无法识别的表达式、资源变量/工厂遮蔽等保守报告 dynamic，含 owner、字段和源行号。

固定默认引用属于 ScriptAsset；handler 自动派生 `Header.Dependencies`，其运行时缓存只读，保存时保留旧 Build 职责并重算 Runtime 边。
源码直接修改后，Collect/Verify 从当前 Lua 重新提取，不依赖陈旧 Header。公开 `asset.write_script` 同步通用 SaveAsset，派生保存失败恢复旧源码和 revision。

实例覆盖属于 Scene/Prefab。ScriptPropertyData 的可选 `_is_override` 缺字段默认 true，保留旧资产值；新建默认缓存显式 false。
Inspector 实际修改后标 true；源默认修改刷新未覆盖值，覆盖值保留；orphan 和非 override 默认缓存不再额外形成 Scene/Prefab 依赖边。
Inspector 仍使用原生 ObjectAssetDropdown，支持已登记但未加载的 Widget/Input 等类型。
可展示属性限定直接 `module.field` 声明；嵌套字段保留资源边并给出属性不支持诊断，不伪装成顶层属性。
`asset.write_script` 在已有源文件不可读取时拒绝覆盖；派生文档保存失败时恢复旧源码和资产 revision。`asset.inspect` 返回只读 revision。
公开文本读取使用可失败的二进制流，脚本写入和回滚共用 `SaveAssetTextAtomically`，保留原始换行和空文件；不调用遇到读取失败会断言的旧 FileManager 文本入口。

无资源脚本和完整固定声明在支持范围内为 closed，不再因 Script 类型一律报警。不可静态闭合内容遵循 warn/strict（Release 强制 strict）；
非空 additionalAssets 不能把 dynamic 变成 closed。它仍可在 warn 策略下补充动态内容根，不能据此宣称运行时引用已全部证明。
`build.profile_roots.get/.set` 和 BuildWindow 的 Extra Assets 使用相同 BuildProfileStore，保留其它 profile/未知字段并在写入失败时保留原文件。

## Asset creation and persistence

`asset.create` 只接受显式 `project://` URI，并拒绝绝对路径、mount-root traversal 和非 project domain。普通资产共用以下流程：

```text
validate path / kind
  ↓
write Lua source (script) 或解析 texture/shader/entity reference
  ↓
ResourceMgr::CreateAndSaveAsset(path, object)
  ↓
handler 保存候选文档，提交项目索引
  ↓
成功后登记并发布资源；失败返回结构化错误
```

Asset 创建不是 Undo 操作。Recipe 在批量创建前先完成完整 planning；执行阶段若任一资产失败，已创建的 asset 会通过
`UnRegisterAsset` 和文件删除回滚，已更新的脚本源文件会恢复原内容。跨文件提交不被声明为完全原子：回滚失败会以
`rollback_failures` 结构化返回。

`asset.write_script` 支持 `expected_hash` 防止盲覆盖，并在写入前调用 `ScriptSystem::ValidateScriptSource` 做
compile-only 检查；写入使用临时文件 + rename，成功保存派生资产依赖后通知 `ScriptSystem::OnScriptFileChanged` 触发热重载。

## GameRecipe

最小 schema：

```json
{
  "id": "m4_fixture",
  "version": 1,
  "asset_refs": [{"id": "player_texture", "path": "engine://Textures/..."}],
  "scripts":    [{"id": "player_controller", "path": "project://Scripts/Player.alasset", "source": "..."}],
  "assets":     [{"id": "player_sprite", "kind": "sprite", "path": "project://Sprites/Player.alasset", "texture_ref": "$player_texture"}],
  "input_actions": [{"name": "Move", "type": "axis1d"}],
  "camera": {"name": "Main Camera", "position": [0,0,-10], "projection": "orthographic", "size": 20},
  "entities": [{
    "id": "player",
    "name": "M4 Player",
    "position": [0,0,0],
    "components": {
      "Ailu.ECS.SpriteRendererComponent": {"_sprite_guid": "$player_sprite"},
      "Ailu.ECS.ScriptComponent": {"_script_asset": "$player_controller"}
    }
  }]
}
```

- `$id` 解析为 `asset_refs` 或 `assets/scripts` 产生的 asset GUID。
- `components` 使用现有 stable component type 和 automation property path；不引入平行 ECS。
- Recipe 编译为现有 `scene.create_entity` / `scene.add_component` / `scene.set_property` transaction。
- `camera` 是带 `CCamera` 和 `_tag=MainCamera` 的普通实体。

### Idempotency and ownership

普通 recipe 实体的 `TagComponent._tag` 保存 `recipe:<recipe_id>:<entity_id>`。再次应用同一 recipe 时按该值匹配并更新，
不会复制实体。MainCamera 实体按 `_tag == "MainCamera"` 匹配；存在多个 MainCamera 时报告 `entity_tag_ambiguous`。
若 recipe 实体名已被非 recipe 实体使用，`game.recipe.apply` 在修改场景前失败并返回 `entity_name_conflict`。

组件只增不删：recipe 未声明的已有组件保持不变。Asset 匹配按路径与类型：同内容脚本复用，不同内容默认冲突；
sprite/material 类型匹配时复用，不静默替换用户资产。

## Script authoring

`ScriptAssetHandler` 的 `.alasset` 文档只保存源文件名；源文件与文档同目录。`asset.create` 与 recipe 生成：

```text
project://Scripts/Player.alasset   ScriptAsset 文档
project://Scripts/Player.lua       Lua 源文件
```

`ScriptSystem::ValidateScriptSource` 是 compile-only API，不执行 chunk；返回 Lua 编译错误文本。运行时加载错误仍通过
Editor log、`editor.observe` 和 `gameplay.assert scene_error_count` 观察。

游戏脚本可以用 `input:has_action(name)` 判断当前是否已有 action：固定步 harness 注入同名 action 时跳过
`load_action_asset`，普通 Editor Play mode 则加载项目 InputActionAsset 并 `push_context`。这样同一 Lua 既能被
M3/M6 固定步驱动，也能被用户直接游玩。

## Gameplay telemetry from Lua

M6 起，Lua 脚本可以通过全局表上报**无 AI 语义**的 gameplay 事件：

```lua
gameplay.emit_event("score", "1")
gameplay.emit_event("game_over", tostring(score))
```

- FirstPerson 先用 `gameplay.has_event_sink()` 检查是否有观测者，再读取每帧输入并格式化调试事件。普通 Player 无观测者时直接跳过采样。
- `ScriptSystem` 持有当前 sink；`GameplayRunSession::Start` 在进入 Play-mode 前设置 sink，`Stop/Fail/析构`
  时清空，避免脚本写入已结束的 run。
- 事件与物理 contact 事件一起进入 `GameplayRunSession` 的有界事件队列（最多 128 条），由
  `gameplay.snapshot.events` 和 `gameplay.assert event_occurred` 读取。
- 事件类型和 payload 由游戏脚本定义，Engine 不解释具体玩法语义；这是测试/回放/遥测能力，不是 AI 或评测接口。
- 事件只在 active run 期间记录；编辑器正常编辑状态下的 `emit_event` 是 no-op。


## Input actions for generated content

`gameplay.start` 接受可选 `input_actions: [{name, type}]`，在 `GameplayHarness` runtime action map 中声明这些 action；
省略时保持 `HarnessMove` / `HarnessJump` / `HarnessAttack`。生成的 Lua 脚本通过 `input:get_float("<name>")` 读取同一
InputSystem action，因此 M3 的固定步进与 action override 可直接驱动 recipe 内容。

## Component descriptors

`RegisterDefaultComponentDescriptors` 现在覆盖：

```text
Ailu.ECS.SpriteRendererComponent   sprite/material guid, color, sorting, blend, flip, visible
Ailu.ECS.ScriptComponent           script asset guid
Ailu.ECS.RigidBody2DComponent      body type, gravity/damping, fixed rotation, continuous, sleep
Ailu.ECS.Collider2DComponent       collision preset and _shapes array
Ailu.ECS.CCamera                   projection, orthographic size, near/far, physical settings
```

GUID 属性写入会立即解析并设置 runtime pointer（sprite/material），使生成内容无需保存重载即可渲染。`Collider2D._shapes`
使用与组件字段一致的 shape 对象，不是第二套 collider 描述。

Recipe 的资产解析以 **已加载的运行时对象** 为准：asset database 记录本身不带运行时类型，`game.recipe.preview`/
`apply` 会在类型/内容比较前按记录中的 asset type 加载该资产，避免在已有项目上把“未加载的脚本资产”误报为
`asset_conflict`。脚本内容与 recipe source 不同时仍返回 `script_content_conflict`，必须显式用
`asset.write_script` 替换（destructive，无 undo）。

## 2D platformer fixture (Mario 1-1)

`<fixtures-root>/mario-1-1/`（默认 `F:\AiluEngine\TestArtifacts\ai-native-engine\fixtures\mario-1-1\`，不放在引擎
checkout 内）是第二个端到端内容样例，仍只使用 `asset.create` + `game.recipe.preview/apply` + Lua 脚本，不引入
Engine 专用生成器。关卡为 223.675 个世界单位，1 tile = 1 unit；布局来自公开 Pygame 复刻的关卡数据，美术替换为
CC0 Kenney New Platformer Pack。

当前实现方式：

- 长地面由 `build_recipe.py` 预合成的 2 行纹理带组成（每 30 tiles 一段），每段一个 static box collider；
  砖块/问号块/水管/台阶仍是独立 sprite + static body。
- Lua 不能按路径创建 `ScriptAssetValue`，因此动画帧、金币/方块替换 sprite 通过隐藏的 `Tpl*` 实体提供；
  控制器用 `entity:get_sprite():get_sprite()` 读取后 `set_sprite`。
- 相机是带 `MainCamera` tag 的普通实体，由 Lua 每帧写 transform；HUD 是世界空间 sprite（预渲染标签 +
  数字 sprite），随相机移动。
- 该 fixture 使用 183 个实体 / 51 个 sprite asset，接近 recipe 的 256 / 64 上限。继续扩展关卡时需要拆分
  多个 recipe，或先在 Engine 中增加 tilemap/flipbook 能力。

当前仍缺少的 2D 平台游戏能力（fixture README 和 gap report 有完整列表）：tilemap/tileset、2D flipbook
authoring、Lua 按路径加载 Asset、运行时 UI/text Lua binding、audio asset 的 automation 导入。缺口不会由
recipe 隐式补齐；新增能力前应继续使用上述 workaround。

## Boundaries

- Recipe 只是常用 Automation 操作的声明式封装，不进入 Engine runtime。
- 资产创建/脚本写入由 Editor Automation service 负责；Engine 只提供无 AI 语义的 `ResourceMgr`、`ScriptSystem` 与
  `PrefabSystem` 能力。
- 场景结构修改仍使用 `EditorCommandManager` 的 undoable transaction。
- Asset 文档、GUID、dependency、scene format 未新增版本；新资产沿用现有 handler 文档格式。

## Empty-project build profile

The public Empty template includes `Config/BuildProfiles.json` with `windows_development`: Windows x64, development configuration,
`project://Scenes/Main.almap`, strict dynamic-reference policy, compatibility shader policy and an empty `additionalAssets` list.
`CreateProjectFromTemplate` copies this configuration with the template. A newly authored project can therefore use the existing Build window or
AiluBuild profile directly; normal typed script references form the closure without hand-editing a new project's profile or asset database.

## Transaction recovery

Editor command errors retain structured Automation details. Transactions undo all completed children in reverse order; only a completely restored rollback resets the old edit revision. A partial rollback returns the original cause plus `state_restored:false`, per-operation `rollback_failures` and `undone_operation_indices` for that attempt. The actual mutation revision remains visible. History retains incomplete execution only for recovery; completing that recovery does not make the failed transaction redoable. Partial Undo retries skip already undone children. Transactions bind the original Scene weak lifetime, instance and GUID, rejecting a different active instance.

Removal of CRigidBody/CCollider retains their prior value and enabled state. These ECS structs contain no SDK handle; Physics3DSystem owns native bodies. Restoration bypasses new-authoring validation for the captured component, while public scalar writers stay strict. A malformed old scalar that its writer cannot restore is reported as partial recovery, never falsely described as atomic.


## Registered static Mesh placement

`scene.place_mesh` places an existing registered exact `Ailu.Render.Mesh` in the active authored project Scene. It requires the Scene GUID and expected edit revision, exactly one Mesh GUID or canonical engine/project URI, and safe-write permission. Optional local position/unit xyzw rotation/positive scale are strictly finite; unknown fields and wrong types are rejected. SkeletonMesh is outside this static-component operation.

The command uses ResourceMgr loading and existing embedded/checker material defaults, then creates a normal StaticMeshComponent with persistent GUID, local transform and optional native selection. It does not introduce a primitive catalog, asset writer or rendering path. Authored geometry/bounds readiness is checked; the response does not claim GPU residency or visual correctness. Scene save and dependency serialization use the existing handler/component path.

Placement history binds the original Scene weak lifetime, instance and registered asset identity. Undo queues only its own entity through normal Scene removal and marks the actual edit revision; it never flushes unrelated pending deletions. Redo before that safe deletion point reports `editor_not_ready` and remains retryable; after deletion it recreates the same persistent GUID. Switched, temporary, Play/Simulate or same-GUID replacement Scenes cannot receive a stale command.

MCP failed-tool responses retain the existing first text/isError envelope and additionally expose `structuredContent.error` and numeric `request_id`. The full native error, including nested diagnostics and rollback details, is cloned into that object; permissions and Automation schema version are unchanged.

Failed synchronous transaction execution uses the command Rollback path before returning to update/render. Creation rollback discards only its own unpublished leaf after all later children restore; ordinary Undo and later recovery keep normal deferred deletion. Complete rollback restores both Scene edit revision and the same linked Asset revision (without rewinding saved/next revision). Structural invalidation and GPU-scene dirty remain active. Unrelated pending deletions are never drained. Recipe preserves transaction diagnostics in error.details, including transaction rollback_failures, and reports its separate asset rollback in asset_rollback_failures; any asset rollback failure clears state_restored.


### Public property discovery

`reflection.get_type_schema {type_name}` returns the existing Automation adapter Describe result for a registered component or
reflected type. Component metadata remains owned by ComponentDescriptorRegistry; other reflected types use GenericReflectionAdapter.
The endpoint returns public property paths/value types/enums/editability without reading an instance or changing Scene/asset state.
Stable dot names and C++ names normalize through the existing helper; unknown types reject. C# MCP tools/list exposes the same registry
method automatically. A schema describes available property support; it does not prove a specific runtime binding is valid.


### Skeletal mesh material slots

The Animation-owned CSkeletonMesh descriptor separates `_mesh_guid` from `_material_guids`: assigning a mesh preserves existing material,
bounds and motion fields. Material slots are an explicit0..64array of canonical Material GUID strings; an empty string is a null slot and
[]clears both Ref/GUID vectors. Writers stage all typed/current-published candidates before changing the component. Reads return the authored
GUID array without filling missing identities from retained refs. Normal Scene rendering requires actual nonnull material slots; mesh binding
or preview success alone does not establish visible gameplay output.

SetPropertyCommand retains the original owning material refs and GUIDs, including unequal array lengths and refs with empty identities.
Undo restores those arrays directly instead of loading newer objects by GUID. The existing actual Scene weak lifetime/fullEntity/pending-delete
checks apply to both mesh and material writes. Remove-component Undo retains the whole original component. Project shutdown clears command
history before resource teardown so these refs cannot outlive their intended editor context.


MCP preserves native schema-only Any as an unconstrained JSON schema instead of declaring string. Concrete property/query readers still
validate values. physics.query advertises origin/direction/half_extents as arrays of dimension components; overlap-box rotation remains
2D finite radians or a 3D unit xyzw quaternion. This metadata does not synchronize, advance or weaken runtime identity/contact validation.
