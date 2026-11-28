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

`AutomationContentService` 注册四个方法：

```text
asset.create        project:// 下的 ScriptAsset / Sprite / Material / Prefab / Texture2D / InputActionAsset / WidgetAsset 创建
asset.write_script  替换已有 ScriptAsset 的 Lua 源文件（destructive）
game.recipe.preview 解析 GameRecipe 并返回 dry-run diff / conflicts
game.recipe.apply   创建 recipe assets，然后把实体/组件修改作为单个事务应用
```

`asset.create` 和 `game.recipe.apply` 属于 safe-write；`asset.write_script` 属于 destructive-write，因为它会无 Undo 地
替换脚本内容。Recipe 自身不允许覆盖已存在且内容不同的脚本，只报告 `script_content_conflict`；脚本更新必须显式走
`asset.write_script`。

### Texture and input-action assets

`asset.create kind=texture` 接受 project-local 图片 `source_path`，通过 `ResourceMgr::ImportResource` 导入并生成
Texture2D `.alasset`；Art 文件先作为初始 fixture 内容复制到 project，不在 Automation 中输入任意绝对路径。
`asset.create kind=input_action` 接受 `action_maps` 与 `contexts`，生成可由 `input:load_action_asset` /
`input:push_context` 使用的 InputActionAsset。M6 fixture 的 `project_assets.json` 使用这两类资产提供真实 CC0
纹理和普通 Play mode 输入。

### Widget assets

`asset.create kind=widget` 与 Asset Browser 的 Widget 创建入口共用 `WidgetAuthoring`，沿用 ResourceMgr/WidgetAsset handler。
服务先保持候选 Asset 的独立 ownership，经 `SaveAsset` / `SaveAssetDB(project, pending)` 持久化成功后才 `RegisterAsset`
并发布资源，避免未提交候选的裸指针进入 pending 列表。省略 `widget` 时创建含空 Canvas 的默认资产：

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


## Asset creation and persistence

`asset.create` 只接受显式 `project://` URI，并拒绝绝对路径、mount-root traversal 和非 project domain。Widget 使用上面的候选流程；其他类型创建流程：

```text
validate path / kind
  ↓
write Lua source (script) 或解析 texture/shader/entity reference
  ↓
ResourceMgr::CreateAsset(path, object, overwrite=false)
  ↓
ResourceMgr::SaveAsset(asset)      写 .alasset 文档
  ↓
ResourceMgr::SaveAllUnsavedAssets() 更新 project asset database
```

Asset 创建不是 Undo 操作。Recipe 在批量创建前先完成完整 planning；执行阶段若任一资产失败，已创建的 asset 会通过
`UnRegisterAsset` 和文件删除回滚，已更新的脚本源文件会恢复原内容。跨文件提交不被声明为完全原子：回滚失败会以
`rollback_failures` 结构化返回。

`asset.write_script` 支持 `expected_hash` 防止盲覆盖，并在写入前调用 `ScriptSystem::ValidateScriptSource` 做
compile-only 检查；写入使用临时文件 + rename，并通知 `ScriptSystem::OnScriptFileChanged` 触发热重载。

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
