# Content Authoring Automation

## Purpose

本文档描述当前 Editor 如何把结构化的内容描述转换为真实 Asset、Entity、Component、Terrain 与脚本文件，以及该链路的
所有权、持久化、冲突和权限边界。

主要入口：

- `Editor/Inc/Automation/AutomationContentService.h`
- `Editor/Src/Automation/AutomationContentService.cpp`
- `Editor/Src/Automation/AutomationReadModel.cpp`
- `Editor/Inc/Automation/AutomationTerrainService.h`、`Editor/Src/Automation/AutomationTerrain{Service,Creation,Analysis}.cpp`
- `Engine/Src/Framework/Script/ScriptSystem.cpp`
- `Engine/Inc/Assets/AssetDocument.h`

## Automation surface

`AutomationContentService` 注册以下内容方法，并注册 Build Profile 补充根查询/编辑方法：

```text
asset.create        project:// 下的 ScriptAsset / Sprite / Material / Prefab / Texture2D / InputActionAsset / WidgetAsset / VfxAsset / TerrainAsset 创建
asset.write_script  替换已有 ScriptAsset 的 Lua 源文件（destructive）
game.recipe.preview 解析 GameRecipe 并返回 dry-run diff / conflicts
game.recipe.apply   创建 recipe assets，然后把实体/组件修改作为单个事务应用
build.profile_roots.get/.set 查询/编辑指定 profile 的补充资产根
terrain.describe/query/preview/apply/capture/validate 通过既有 registry 的有界地形编辑与观察
```

`asset.create` 和 `game.recipe.apply` 属于 safe-write；`asset.write_script` 属于 destructive-write，因为它会无 Undo 地
替换脚本内容。Recipe 自身不允许覆盖已存在且内容不同的脚本，只报告 `script_content_conflict`；脚本更新必须显式走
`asset.write_script`。重开项目时仅有数据库 metadata 的 ScriptAsset 先通过 AssetSystem 正常载入，再检查源/expected_hash 并提交；
不能将尚未载入的合法脚本误报为类型冲突。载入失败不写源或资产，最终保存仍遵循原有通用 handler/登记路径。

### Texture and input-action assets

`asset.create kind=texture` 接受 project-local 图片 `source_path`，通过 `AssetSystem::ImportResource` 导入并生成
Texture2D `.alasset`；Art 文件先作为初始 fixture 内容复制到 project，不在 Automation 中输入任意绝对路径。
`asset.create kind=input_action` 接受 `action_maps` 与 `contexts`，生成可由 `input:load_action_asset` /
`input:push_context` 使用的 InputActionAsset。M6 fixture 的 `project_assets.json` 使用这两类资产提供真实 CC0
纹理和普通 Play mode 输入。

### Widget assets

`asset.create kind=widget` 与 Asset Browser 的 Widget 创建入口共用 `WidgetAuthoring`，沿用 AssetSystem/WidgetAsset handler。
WidgetAuthoring 仅构造、验证 Widget body 并判断内容是否可复用，持久化与原地登记分别调用所有普通资产共用的
`AssetSystem::CreateAndSaveAsset` / `RegisterAssetDocument`；它不直接操作索引或发布资源。省略 `widget` 时创建含空 Canvas 的默认资产：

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


## Terrain assets and structured tools

Terrain 创建、场景实例和编辑共用现有 AssetEditor、Registry、TerrainEditSession 与 EditorCommandManager；
Engine 的 TerrainAuthoring/TerrainQuery 不依赖 Editor、MCP 或 JSON RPC。完整算法、CPU snapshot 与派生 owner 合同见
[terrain.md](terrain.md#structured-terrain-automation-v1)。本文记录源码合同，构建、MCP、图像和原生验收证据分别保存在 Terrain ExecPlan。

### Asset creation and component references

`asset.create kind=terrain` 只接受可写、contained 的 `project://*.alasset` URI。`terrain` 为 typed object：

| 字段 | 合同 |
| --- | --- |
| `size_x`, `size_z` | 米；默认1024；每轴1–32768。 |
| `height_resolution_x`, `height_resolution_z` | 每轴129/257/513/1025/2049，默认1025；端点包含。 |
| `weight_resolution_x`, `weight_resolution_z` | 对应 height resolution减一；cell-centered RGBA8。 |
| `base_height` | 米；默认0；范围±10000。 |
| `layers` | 1–4项；省略使用固定默认 Base GUID。每项包含稳定 `guid`、可选 `name`、`albedo_guid/normal_guid/mask_guid`、`tile_size/roughness/normal_strength`。 |

布局、payload budget、唯一层 GUID 和 typed Texture2D metadata 在分配权威数组前验证。非空纹理必须来自 runtime domain；
CPU 创建不要求 GPU hydration。默认首层权重255，其余0。先构造 sealed candidate，再沿通用 CreateAndSave 提交 manifest、native sidecar 与 Catalog。
同路径已有文件或 Catalog entry 一律拒绝，不覆盖、不借 display name 识别所有权。响应含 asset_guid/type/revision/content_hash、
dependency status、persistence=saved 与 creation_undoable=false。资产创建沿用既有非 Undo 语义。

```json
{
  "kind":"terrain",
  "asset_path":"project://Terrain/Hills.alasset",
  "terrain":{"size_x":256,"size_z":256,"height_resolution_x":129,"height_resolution_z":129,"base_height":0}
}
```

场景实例使用普通 `scene.create_entity` / `scene.add_component` / `scene.set_property` 或既有 transaction。
稳定 descriptor 为 `Ailu.ECS.TerrainComponent`，字段包括 `_terrain_guid`、`_lod_error`、`_cast_shadow`、`_enable_collision` 和 `_visible`。
写 `_terrain_guid` 验证并通过正常 loader 解析 TerrainAsset，再设置 typed AssetRef，失败保留旧绑定；空 GUID 显式清空。
没有额外 terrain.create_entity 入口，没有第二套 Terrain ECS/scene format。

### Discovery, concurrency and command boundaries

`AutomationTerrainService` 注册六个 v1 方法：describe/query/preview/apply/capture/validate。Method descriptors 提供权限、run_mode、
typed input/output schemas、enum、单位与限制；`automation.list_methods` 和 MCP ToolCatalog 共用它们，通用 schema 支持严格对象和有界数组。
schema 错误在 handler 前返回既有 AutomationResult envelope。可信 host 授予权限，客户端请求中的字段不能提升为 safe-write。
`terrain.apply` 为 safe-write/Edit；preview 为 read-only/Edit，其他 Terrain 观察工具为 read-only/any。创建的 Edit 限制由共用创建 owner 检查。

修改必须显式指定 asset_guid，因为共享资产的所有实例都会看到发布。describe/query 可用显式 scene_guid/entity_guid resolve asset；
world 请求必须提供这个实例，按 full live Entity 与 active Scene GUID 验证 translation-only 父链，不隐式选择 MainCamera scene。
local 坐标以地形最小 XZ 角为原点，米为单位，Y up；world 只做合法平移转换。坡度为度，region falloff 为米。

`expected_revision` 为十进制 u64 字符串，对应真实 Registry snapshot revision；响应 revision 同样为字符串，避免 JSON 精度损失。
AssetEditor 的 editing_revision 是独立 dirty/save lineage 整数，不能用作 Terrain 的此 concurrency token。跨 Editor 重启比较 asset/entity GUID 和
16位十六进制 content_hash；进程内 revision 不作为持久内容身份。base_hash 与 recipe_hash 分别表示 replay origin 与 metadata。

preview/apply 接受互斥的 typed `operations` 或 `recipe` 对象；无 arbitrary JSON-string 逃逸口。单请求最多128操作，稳定 operation GUID，
算法 version=1；当前可用 op 为 set_height/add_height/flatten/smooth/noise/stamp/paint_layer/paint_by_rule，以及下方 path/mask 三项。
操作 region 使用 type=all/rectangle/circle/polygon/path 以及对应的 center_x/center_z、size_x/size_z、radius、vertices、falloff 等字段。
PaintByRule 使用 ordered rules 的 layer_guid/min_height/max_height/min_slope_deg/max_slope_deg/height_feather_m/slope_feather_deg。
Stamp 嵌入 bounded immutable heights 与 content_hash，不打开外部路径。更详细的 typed fields 由当前 registry discover，不能以旧例子猜字段。

preview 不 publish、不保存、不留 Undo，不改 render/physics。apply 重跑同一 evaluator，比较 expected_revision、可选 expected_hash 与
expected_candidate_hash，并由既有 TerrainEditCommand 在主线程 commit 再检查 edit/registry lineage。整批为单个 Undo command。
旧 revision、重复 AddHeight 请求、candidate mismatch 或非法 operation 不覆盖当前资产。客户端不能自动更新 revision 后重放旧 delta。
默认64MiB history 超限明确 budget_exceeded，保留旧 Undo；当前 Recipe 总计4096操作、工作内存和 lattice footprint 上限仍生效。

Recipe apply 使用 `{version,algorithm_version,base_hash,operations}`，从资产内已有 immutable base 重放；不接受任意替换 base。
无 Recipe ownership 或 base_hash 不符时冲突；现有 operations 的全部 stable IDs 必须保持为相同顺序的前缀，不能删掉或重排已有/手工 history。
同 ID 的参数修改和尾部追加允许，普通 operations 保留手工编辑路径；相同 baked/metadata 内容 no_change，不重复发布。

成功 commit 返回 status=committed/no_change、candidate_hash、changed counts/dirty tiles、affected instances、revision/hash 和 persistence。
`save:true` 明确在 commit 后调用已有 AssetEditor save；save_failed 在 error.details 中保留 committed、persistence、revision/hash 与派生状态，
published dirty snapshot 和 Undo 仍可用于恢复/重试。也可单独调用既有 destructive-write asset.save；该工具的 expected_revision 为 editing_revision 整数，不能传 Terrain revision 字符串。
保存 Terrain 不保存场景，场景 GUID/instance 仍由普通 Scene owner 持久化。
CPU commit、磁盘保存、GPU ready/uploaded/recorded 与 collision applied 是独立状态。读工具只观察派生 owner 的版本/epoch，不 busy wait 或触发重建。

### Query, map and validation responses

query 的 sample 使用 points:[{x,z}]，最多4096点，各点 valid/out_of_bounds 与顶层 partial 保留部分成功；返回 height、normal、slope_deg、
dominant layer GUID 和 normalized layer weights。region_stats 使用 clipped rectangle、显式 sample_step_m，最多4096 lattice points；
空 region 返回 valid=false，非空报告 height/slope min/max/mean、layer coverage 和投影面积，标注 coarse approximation。
find_flat_regions 是最多4096 cells的四连通 coarse candidate 查询，返回 area/centroid/bounds/representative cell、max slope/height span；
不声称该连通区域保证某个矩形建筑 footprint 可放入。raycast 延续 TerrainQuery 的 full-resolution triangle/DDA contract。

capture 生成 height/slope/weights/dominant_layer/mask top-down 数据图；默认128²，每轴最多256，列+X/行+Z，weights 需 active layer GUID。
controlled artifact root 来自现有 AssetStorage project mount，Editor 与 CPU/headless 采用相同 canonical containment；
唯一 `<project>/Saved/Automation/TerrainCapture/capture_<GUID>/` 保存 PNG 和 metadata，不接受任意输出文件、不覆盖旧文件。
结果提供受控路径、source revision/content hash、PNG hash、pixel-to-local mapping、region/units/color mapping/no-data/层 legend，
以及已有 MCP 泛化图像传输识别的 image_base64/mime_type。数值验证读取 source sample，不从8-bit颜色逆推。

validate 返回 check/status/measured/limit/reason；CPU检查包括 data_valid/finite_heights/weight_sum/masks_valid/recipe_consistency 和保守 source-triangle footprint_max_slope。
省略 checks 只运行默认 CPU checks；显式 render/collision readiness 与 instance epoch 按实际 owner observation 报 pending/ready/failed/stale/not_required/unsupported；
任何 requested check 处于 pending/unsupported/fail 都不会使 passed=true；不同 owner 的 epoch 数值不互相比等。
CPU-only 不冒充 GPU 或 SDK collision comparison 通过。M5 path/mask/scatter 的当前接口与边界见下方新增章节和 terrain.md。

### GameRecipe stages and failure reporting

`game.recipe.preview/apply` 的 assets[] 支持 `kind=terrain` 与同一 typed terrain creation object；component 的 `_terrain_guid:"$asset_id"`
沿既有 `$id` 解析。planning 构造/验证 private creation candidate，比较同路径已有 TerrainAsset 的类型与 baked content hash；
相同内容复用 GUID，不同内容报 terrain_content_conflict，不能通过普通 GameRecipe 覆盖手工资产。编辑既有 Terrain 必须独立调用
terrain.preview/apply 并提供 expected_revision；GameRecipe 不暗中插入 Terrain 编辑阶段。

执行先创建 recipe assets，再以既有 managed transaction 提交实体/组件。若 asset creation、entity transaction planning 或 commit 失败，
沿已有 rollback policy 注销本次创建资产并清理其本次新增文件；Terrain content-addressed sidecar 若先前已存在则不删。
失败 details 给 failed_stage、逐资产 creation/rollback 状态、terrain_edit 与 rollback_failures，便于区分已创建、复用、失败与未完成回滚。
这不是跨多资产/多文件的完全原子事务；成功实体 transaction 的 Undo 也不声称撤销已经保存的资产创建。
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
AssetSystem::CreateAndSaveAsset(path, object)
  ↓
handler 保存候选文档，提交项目索引
  ↓
成功后登记并发布资源；失败返回结构化错误
```

Asset 创建不是 Undo 操作。Recipe 在批量创建前先完成完整 planning；执行阶段若任一资产失败，已创建的 asset 会通过
`UnRegisterAsset` 和文件删除回滚，已更新的脚本源文件会恢复原内容。跨文件提交不被声明为完全原子：回滚失败会以
`rollback_failures` 结构化返回。

`asset.write_script` 是 destructive-write、无 Undo 的源文件更新入口。带 `expected_hash` 时强制 compile-only 检查；可同时传
`expected_asset_guid` 防止 URI 被重建后覆盖另一资产。旧客户端不带 hash 且显式 `validate=false` 的兼容路径仍存在。
源文件按原始 UTF-8 字节 hash（保留 CRLF/无尾换行）；准备临时文件后重查源 hash、GUID 与资产 revision，再原子替换并正常 SaveAsset 派生依赖。
保存失败仅在磁盘仍为本次提交 hash 时恢复旧源，避免覆盖后续编辑。Windows ReplaceFileW 不提供对任意非协作 rename 的路径级 CAS，最后检查与替换间仍有窄竞态。
成功通过原 `ScriptSystem::OnScriptFileChanged` 队列推进，不将写收据当作 runtime ready。

`script.validate` / `script.status` 是 main-thread 只读 Automation 方法；前者只编译、不执行 chunk，后者区分 source/active hash、
prototype generation、实例/adopted/observed/failed 数量和定位诊断。`pending`、`not_loaded`、`failed`、`restart_required` 均不等于 ready；
NoLua 返回 unavailable。observed 表示 owner 调用过当前版本，任务仍应使用事件/位置/HUD checkpoint 验证效果。

普通 reload 重建实例并重新注入属性。只有定义 on_reload 时，显式 self.state 的一层 string-key→bool/finite number/string 有界表可迁移，
不接受 metatable、嵌套对象、closure、userdata 或协程；整数保持 Lua integer。schema/复杂状态不能安全迁移时要求重启。
直接坏源保留在磁盘、旧有效 prototype 可继续使用，status 明确失败；tool 语法失败不替换旧源。
项目模块依赖沿实际 stock Lua file searcher 的解析路径跟踪；已知模块修改保守标记消费者 restart_required，最后旧实例销毁后仅失效相关 package.loaded，
不 reset Lua VM 或主动重建无关脚本。直接全局写可拒绝，嵌套/native 副作用不具事务保证。初始化/回调 fault 在安全点清理，可信 caller 显式停止本 task run 后修复重启。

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
Ailu.ECS.TerrainComponent          terrain guid, LOD error, visibility/shadow/collision options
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
- 资产创建/脚本写入由 Editor Automation service 负责；Engine 只提供无 AI 语义的 `AssetSystem`、`ScriptSystem` 与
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

The command uses AssetSystem loading and existing embedded/checker material defaults, then creates a normal StaticMeshComponent with persistent GUID, local transform and optional native selection. It does not introduce a primitive catalog, asset writer or rendering path. Authored geometry/bounds readiness is checked; the response does not claim GPU residency or visual correctness. Scene save and dependency serialization use the existing handler/component path.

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

`terrain.apply save:true` additionally requires the trusted existing `destructive_write` save grant before candidate evaluation/commit;
`safe_write` alone permits unsaved edits. A refused save grant publishes nothing. Successful saves, including no-change saves, use
`TerrainEditSession::Save` to refresh the existing Undo lineage. Asset and Scene persistence remain separate explicit operations.

Terrain `describe` and `asset.create kind=terrain` expose typed `instance_binding.component_type` and `asset_property` metadata,
so clients discover the existing component/asset GUID binding without engine-source knowledge. Instance creation still uses ordinary
scene.create_entity/add_component/set_property or the existing transaction. scene.create_entity returns entity_guid/scene_guid;
the command manager extracts its existing temporary result while owning the command, preserving the same Undo command and lifetime.

Disabled optional render/collision checks retain per-check `not_required`; they are not labeled `pass` or `ready`.
The overall `passed` aggregation means applicable requested checks have no failure/pending/unsupported result, and must be read with checks[].

## Path, mask, Scatter and public Prefab placement

Terrain preview/apply now discovers carve_spline/flatten_spline/generate_mask alongside the original operations. Paths accept local meter `points`
(two-component XZ, or explicit three-component XYZ profile), full `width` and exterior `falloff`; ambiguous self-intersections reject. Semantic mask
GUID/name/protected bytes are asset data, not external PNG truth. Rule include/exclude masks, describe/query, `capture kind=mask`, data validation and
conservative full-source-triangle footprint checks share the same snapshot. The `override_protected` request requires the existing trusted destructive
permission before evaluation, including preview. Terrain `expected_revision` stays a decimal snapshot string; asset.save's editing_revision stays its
existing independent integer token. CPU publication never asserts render/physics readiness.

`scatter.preview/apply` use the same public Region schema and require asset+instance identity, expected asset revision and expected Scene revision. Apply
also requires the preview placement hash. Source static Prefab bounds are loaded and checked, and bounded sampled placements/statistics/diff are returned.
Planner algorithm/seed/config and ownership persist as ordinary Scene content. Create and exact replay are supported; modified/stale group replacement
or deletion is explicitly unsupported. No name-based bulk deletion or mutation bypass exists. Undo is one existing transaction; partial failure follows
its existing rollback and diagnostic contract. Details of conservative footprints and source limitations are in terrain.md.

`scene.instantiate_prefab` exposes the existing Prefab command through a discoverable strict typed schema, with safe-write/Edit permission, exact Scene
revision and actual root/Scene GUID output. This standard Scene tool supports supplied dynamic/controller Prefabs independently of static Scatter. It
uses the same PrefabSystem/EntitySerializer/managed transaction with planned member GUIDs, never a parallel Scene writer. Missing assets and invalid
requests fail before mutation; Undo/Redo keeps planned GUIDs and rejects user subtree/membership conflicts.

M5 task fixtures use original flat-color textures and simple capsule/sphere Tree/Rock/Dwelling proxies, plus a normal dynamic sphere with a Lua physics
probe controller. These demonstrate functional content and physics boundaries, not realistic art or a complete FPS. Actual tool traces, query/capture
corrections, benchmark metrics, saved-project/restart/package/Player evidence and identities are maintained in Terrain ExecPlan progress/m5-validation.

Protection validation is included in the public bounded operation cost: the64Mi visit limit charges whole-snapshot validation, protected-map scans and
per-protected-cell comparisons. The ordered preflight tracks conservative per-GUID growth from repeated mask writes, including growth before protection
is enabled; a small nominal brush cannot bypass that cost. Rejected budgets preserve the previous candidate/result and all published state. Explicit
`override_protected` still needs trusted destructive permission for preview and apply; it does not increase payload, history or working-memory limits.

New Prefab placement history is scoped to the original active Scene GUID plus weak runtime lifetime and Edit mode. Same-GUID clones are different owners.
A persisted internal source Prefab revision token makes changed-source Redo fail before any group operation. The command gives the existing PrefabSystem
a private source copy with validated Registry identity, retaining the published source unchanged. Undo preflights every owned root/member and recipe marker
before reversing any property or reparent operation, checking full Entity generations, parents, Prefab membership/metadata and foreign descendants. Failure
leaves Scene content/revisions and Undo/Redo stack membership unchanged; the user can restore/remove their conflicting edits and retry. This guarded path
uses the existing command stack and owner deletion safe point. It adds no second Undo system and does not claim universal cross-file rollback atomicity.

## Game Creation client (M1)

`Tools/GameCreation/` 提供外部 Python 标准库 SDK / JSON CLI。它复用 `Tools/AiluMcpServer` 的 MCP stdio 和 Editor Automation owner，
不进入 Engine/Player、不解释服务端 DSL，也不直接改写 Scene/Asset 权威 JSON。旧 Python UI 验收 client 通过 adapter 使用同一 transport。

连接显式指定项目和 runner argv，核对 session descriptor 项目、PID、pipe 和 session id；串行 request id、输入/输出预算、deadline 和异常关闭防止未知结果自动重放。
默认只读的客户端 opt-in 与 Editor host 的可信权限是独立门禁。会话替换或断连必须新建连接并先检查实际状态。

内存 `Plan` 将创建、属性和层级组合成现有 `editor.preview_transaction` / `editor.apply_transaction`，绑定 Scene GUID 和 edit revision。
local ID 只在本次 plan 内解析；持久化身份沿现有 command 的 requested GUID。跨块提交不自动执行；Recipe 保留 64 assets / 256 entities 上限。
缓存仅复用同会话的精确 URI/type 和按需 schema；客户端写操作后清空，外部变更后必须显式 Refresh，因为现有接口没有统一的 registry/schema revision。

`editor.preview_transaction`、`editor.apply_transaction`、`game.recipe.apply` 和 `scene.save` 接受 optional `expected_scene_guid`；保存也接受
optional `expected_scene_revision`。原调用保持兼容。主线程实际 owner 在任何写入前检查 GUID/revision，避免同 revision 切换到其他 Scene 的请求误作用。
Recipe guard 在资产创建之前执行，并传入其实体事务；失败保留现有 rollback 详情。preview 只证明 owner 返回的检查范围，不保证所有运行时 setter 成功。

静态网格的公开组件描述器暴露 `_mesh_guid` / `_material_guids`，通过精确注册类型和当前 published snapshot 加载正常 Mesh/Material；
初次空材料绑定沿现有放置 owner 选择 embedded/checker 默认值，替换网格保留已有槽。资产加载可能同步调用发布 listeners，
因此 SetPropertyCommand 在 owning 副本中运行 writer，随后重检原 Scene lifetime、GUID、edit/structure revision 和完整 entity/pointer 再提交。
Undo 保留原资源 Ref，恢复受影响字段；移除组件 Undo 保留完整值，拒绝替换的 Scene/entity。schema 可发现字段不代表资源已具备视觉 readiness。

事务失败 details 保留原 code/message 和恢复信息，另外返回实际 `failed_operation_index`（零起始）、`operation`、`failed_stage`，
以及可用的 `temporary_id` / `property_path`；索引由 owner 执行/校验循环产生，不由客户端从 rollback 结果猜测。

## Semantic composition conveniences

Toolkit `Game.Assets()` projects stable `asset.query` URI-cursor pages and `asset.catalog_metadata` into a rebuildable JSON index. Search/type/tags/style
and measured dimensions are external conveniences; AssetSystem remains authoritative. `Measure` explicitly prepares CPU metadata for selected meshes.
`Scene.Layout` emits ordinary M1 transactions for on-ground/path/seeded scatter. It preserves budgets, explicit preview/apply and GUID/revision checks.

`scene.raycast` is a read-only Edit-mode geometry query bound to one scene GUID/revision and one explicit static ground entity. It uses the existing
CPU triangle trace and resolved hierarchy transforms, not an AABB-only hit or a new physics implementation. Results state triangle precision;
unready/unsupported geometry is not a fabricated contact. Layout currently supports root entities and positive scale, transforms all eight bounds
corners around the authored pivot, and checks spacing only against that layout's planned horizontal footprints. Complex slopes/full-scene collision
remain outside that guarantee. Re-scatter appends by default; it does not silently replace arbitrary scene entities.

`asset.import_mesh` is safe-write thin orchestration over AssetEditor.Import. It accepts bounded project-contained glTF2 sources (`.gltf` with
project-relative dependencies, or self-contained `.glb` containers) and an explicitly new destination directory, returns the actual registered outputs
instead of guessing mesh names, and uses the shared glTF expansion preflight before decoding (including the JSON chunk of GLB containers). Embedded GLB
buffers and bufferView images stay within the single-file budget; FBX and non-empty glTF extensions remain explicit. Failed imports preserve partial
evidence and report incomplete restoration.
`asset.move` is destructive and retains the existing AssetEditor.Move behavior: project/type/old URI/edit and published revision are rechecked,
and the stable GUID is read back after moving. Failure conservatively reports state_restored=false because the existing bool owner cannot prove rollback.
Neither wrapper writes the authoritative Catalog directly or bypasses normal persistence/permission checks.
## Project-local Gameplay Kit

`Tools/GameCreation/ailu/kit.py` is an external installer for fixed-version ordinary Lua modules. It uses `asset.create kind=script` through the authorized SDK connection; AssetSystem remains authoritative. Source bundle hashes, dependencies, license and exposed API are recorded in a derived project-local `.ailu/game-creation/gameplay-kit.json`. Existing GUID/edit revision and source hashes are rechecked before reuse. A modified/untracked source or different version conflicts; the installer does not overwrite it. Installs commit per asset, retain partial receipts and do not claim cross-file rollback. The local manifest lock coordinates this installer only, while native owners retain their existing permission and revision checks.

Installed source resides in `project://Scripts/gameplay/*.lua`, with normal `.alasset` ScriptAsset documents. Root controllers can `require("gameplay.camera")` through the existing script-directory searcher. Cook currently does not infer require names: direct typed `Script("project://Scripts/gameplay/camera.alasset")` declarations or explicit profile roots must preserve actual module dependencies. A successful source install is distinct from Cook/relocated Player verification. Neither Engine nor Player depends on the toolkit/source bundle at runtime.

Modules own ordinary instance-local tables; controllers own wallets, occupancy and borrowed UI/input lifetimes. Interaction candidate queries run at the explicit operation boundary. Runtime prefab creation changes the Play clone, without authoring/saving Edit assets. Loaded module changes retain the existing M2 `restart_required` contract. Sample controllers explicitly require restart for state that cannot migrate through bounded scalar `self.state`.

`input:pop_context(name)` pairs with the existing `push_context`: it delegates to the InputSystem context owner, returns false for missing/inactive contexts, and does not create a second input layer. Authoritative game controllers release their pushed context on destroy and before refusing unsupported stateful reload. This is explicit caller cleanup, not a new automatic ownership guarantee for all scripts.

## Declarative Widget and visual composition

`Game.UI()` is an external typed AST compiler for existing Text/Image/Button/ProgressBar and Canvas/Border/HorizontalBox/VerticalBox controls.
It discovers the native slot schema, derives stable element GUIDs from the exact asset URI and explicit node ID, validates through `ui.validate`,
and submits normal `asset.create kind=widget`. Targeted `add_child` and `set_text` use `ui.patch` with an explicit current revision; dirty or stale
assets conflict. Native WidgetAsset remains authoritative and editable. Node IDs are source identities, never runtime handles. Inherited theme
styles and supported persistent font overrides do not change the global Editor theme; no runtime AST interpreter or StyleAsset is introduced.

`Game.Visuals()` creates or explicitly adopts one caller-owned zero-intensity directional light. Its three finite recipes compile into existing
Scene transactions, with a receipt bound to exact Scene GUID/revision and managed property snapshots. Manual changes conflict, repeated application
is `no_change`, and restore covers captured fields. A created zero-intensity light remains reusable after restore. Sky/IBL, fog/AO, bloom/tone mapping,
camera exposure and project quality remain unchanged and are explicitly diagnosed. The 2D recipe selects the existing orthographic camera and Sprite
path; it does not alter renderer algorithms or promise immunity from arbitrary preexisting environment settings.
