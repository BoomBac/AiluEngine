# M4 — AI Terrain Authoring

## Purpose / Scope

让 Agent 通过现有 MCP/Automation 完成创建、观察、规划、预览、批量编辑、保存、验证。不得要求 Agent 编写引擎 C++ 或 Shader，禁止通过像素鼠标自动化替代结构化 API。此阶段不实现 Spline/Scatter（M5 扩展相同协议）。工具参数与输出 schema 是长期能力合同，不为某个 demo 写专用入口。

## Relevant Files

阅读 `Doc/architecture/{terrain,content-authoring,asset-system,scene-ecs,editor-runtime-boundary}.md`。查看 `Editor/Inc/Automation/{AutomationRegistry,AutomationTypes,AutomationCommand,AutomationTransaction,AutomationContentService,AutomationReadModel}.h`、`Editor/Src/Automation/{AutomationService,AutomationContentService,AutomationWriteService,AutomationReflectionService,AutomationTransaction,AutomationCaptureService}.cpp`、`Tools/AiluMcpServer/ToolCatalog.cs`、现有 `Test/RunContentAuthoringMcpSmoke.ps1` 与 `RunE2EGameMcpSmoke.ps1`。增加 `AutomationTerrainService` 并注册到既有 registry。`ToolCatalog.cs` 自动发现 schema，除非确有通用 schema gap，否则不修改 C# 每工具硬编码。

## Implementation

### 1. 公共约定与发现能力

- 稳定 `scene_guid/entity_guid/asset_guid` 或 `project://` asset URI；不使用 display name 查找不唯一实体，输入 path 只在现有 mount/project policy 下解析。`describe` 可从 entity resolve asset，修改明确指定 asset（共享影响），world query 必须提供 instance entity + scene，禁止默认 MainCamera scene。
- 默认参数单位：terrain-local XZ 米、高度米、坡度度、region falloff 米。输入 `coordinate_space=local|world`（world 需要实例；转换后仅 local 算法执行）。读取返回当前 asset revision、hash 与 instance epoch，更新必须使用 `expected_revision`（在 API 中沿用真实 registry revision 表示；u64 JSON 若有精度风险使用现有稳定表示）。持久内容 hash 用于跨 Editor 重启比较，不将进程内 revision 当作跨 session identity。
- 所有方法使用 `AutomationMethodDesc` 版本、permission、run_mode、typed input/output schema；数组/对象/enum/数值范围/必填字段明确，允许工具自己被列出、调用前校验。超限给结构化错误，不截断成功。Read-only query 与 preview 不持久修改；safe-write 的 edit 仅 Edit mode，涉及 destructive replace/delete 使用现有权限政策。
- 所有修改通过 `IEditorCommand` + TerrainAuthoring；MCP handler 不直接改 height vector、不直接调用 Jolt/RHI，不另建 command manager。Editor 与 batch/headless 使用同一 registry 和权限校验；非信任 host 不能自报权限。支持有界输入/输出、operation count（建议 128/batch）、sample count（建议 4096/request）、map max resolution（默认 128×128，最大 256² 或现有响应限制中较小者），超限提示如何分块。

### 2. Tool catalog（建议 v1 合同）

实际工具名/参数 style 按现有命名惯例，可调整但要保持语义及 discoverability；不要把每个低级算法变成几十个 MCP 工具。

| Tool | Permission / mode | 输入与结果 |
|---|---|---|
| `asset.create` kind=terrain | 既有 safe-write, Edit | path, size, height_resolution, weight_resolution, base_height 或导入参数、layer refs；新 asset GUID/type/revision/hash、dependency status；不覆盖同路径旧资产，不声明 creation 可 Undo |
| `terrain.describe` | read-only | asset_guid 或 scene/entity；尺寸、轴向/空间、world bounds、layer GUID/channel/name、mask (M5)、base/recipe hash、revision、shared instances count、supported operations/limits、derived state、warnings |
| `terrain.query` | read-only | kind=sample/region_stats/find_flat_regions/raycast；同 revision 的批量点/区域；返回 structured samples/results、coverage、sample step、approximation、revision |
| `terrain.preview` | read-only | asset_guid、expected_revision、ordered operations 或 recipe；无 side effect，返回 candidate hash、changed counts/dirty tile list(or bounded summary)、affected instance、warnings/conflicts、before/after stats；可选只读 map artifact |
| `terrain.apply` | safe-write Edit | asset_guid、expected_revision、ordered operations 或 recipe、可选 expected_candidate_hash；单 Undo command；revision/hash、dirty/affected、derived states、warnings；`save` 通过既有 explicit save 路径，或明确分阶段状态 |
| `terrain.capture` | read-only / existing capture policy | asset/instance、kind=height/slope/weights/dominant_layer/mask(M5)、region/resolution、overlay legend；保存受控 test/artifact path，返回 URI/hash/data bounds/color mapping、revision、数值 metadata；不返回全图数组 |
| `terrain.validate` | read-only | asset/instance、expected revision、checks、可选 region/thresholds；返回 checks[] pass/fail/pending/unsupported、measured、limit、reason、derived revisions；read 不触发重建或修改 |

场景实例创建/添加组件/修改反射字段继续调用 `scene.create_entity`、`scene.add_component`、`scene.set_property` 或当前 transaction。将 TerrainComponent 加入稳定 component descriptor，asset GUID 立即解析；不要创建 `terrain.create_entity` 的平行入口。对 `game.recipe.preview/apply` 扩展 terrain asset kind 与既有 component reference，确保 terrain 生成 recipe 的处理可明确分阶段（先 asset creation、后 edit、后 entity transaction）；本次不改所有 recipe schema 或承诺多资产跨文件原子。若组合 apply 失败，按现有 rollback policy 报告已创建/已提交/失败与 rollback_failures。

### 3. Query / maps 数值契约

`sample` 接受 `[x,z]` 点，返回每点 valid/out_of_bounds、height、normal、slope_deg、dominant layer、layer weights（稳定 GUID）；一个 bad point 不丢掉其他点，顶层 `partial` 明确。`region_stats` 返回 sampled/covered area m²（投影面积非表面积）、min/max/mean height、min/max/mean slope、layer coverage ratio、采样网格步长与 approximation。空区域 `valid=false`，不能把 min=max=0 当真实结果。

`find_flat_regions` 首版实现规则格点 mask + 4-connected components：

1. 使用固定 cell/coarse stride（米与实际 stride 返回），评估 geometric slope、height range、可选 region、layer/mask；注意低分辨率可能漏掉局部陡坡，必须返回 coarse candidate。
2. 对满足条件的格子做 4-connected flood fill，累计 area/centroid/bounds/height range/max slope；按面积降序、最小 cell index tie-break；限制 max_results。
3. 提供明确的 `min_area_m2`, `max_slope_deg`, 可选 `max_height_span_m`，符合连通区域而不等同于足够容纳某矩形；候选中心不必在区域内，返回代表可用 cell 和 bbox。若用于建筑放置，M5 使用 footprint 精检（实际 source samples/triangles 与坡度），不保证仅凭粗图就适合建房。
4. 不能将近似结果描述为精确；verify final footprint 返回实际采样范围和误差。所有统计在同一 snapshot 完成，版本变化不混合。

`terrain.capture` 输出 top-down 数据图而非仅透视截图：约定图像列+X、行+Z（标 legend），region min/max、pixel-to-local mapping、resolution、units、color range、no_data sentinel；高度图可用 PNG + 数值 metadata，坡度/材质色图、mask 明确 legend 与 layer GUID。数值验证不从 8-bit 彩色图逆推；同资产版本可复现图，使用既有 artifact/capture 路径和 transport policy。返回 artifact path/URI 与必要结构数据，支持 Agent 使用已有视觉读取；文件路径限制不允许随意覆盖用户项目文件。

### 4. Preview, Apply, concurrency and errors

- Preview 先取 validated source snapshot、检查 revision、运行与 Apply 完全相同的 M3 operation evaluator，返回 hash 和结果；不 publish、不留 Undo、不 dirty/保存、不改 Render/Physics；artifact 可在受控输出目录生成，不属于 asset state。不要默认长期缓存完整 preview candidate；可以重新计算。
- Apply 再次核对 expected_revision，重跑相同算法，optional expected_candidate_hash 对不上就失败；在 main-thread commit 点二次核对（防止 worker compute 时新版本发布）。用一个 EditorCommand 提交整个 candidate。Preview 和 Apply 输入一致、revision 未变时 hash/dirty 相同。Asset 修改后所有实例受影响，返回数量和有界 identity 列表。
- `AddHeight` 等相对操作重试：同 expected_revision 在第一次 commit 后返回 `revision_conflict`，不能二次生效。客户端从 describe 读取最新 state 后决定是否重试，不能自动把 revision 更新后再执行旧 delta。若现有 request-id dedup 机制可复用则返回已提交结果；不单独造全局持久 idempotency store。
- Recipe apply 从固定 base 重放，包含 recipe version/seed/operation IDs；同 content hash 且无变化时 no_change，不能无限 publish。对已存在非 recipe-owned/手工修改 asset 默认冲突；显式覆盖需要现有 destructive policy。`expected_revision` 与 `base_hash`/`expected_hash` 防误覆盖；不以名字判断所有权。
- Commit 成功 ≠ save 成功 ≠ GPU ready ≠ collision ready。返回状态拆分，save failed 仍可 Undo / retry；如用户未请求 save，`persistence=dirty` 明确。`validate`/observe 可以轮询现有 automation 机制的状态，调用有界 timeout；不在 main thread busy wait GPU/physics。

统一错误 code（使用现有 AutomationResult envelope）：`asset_not_found`, `invalid_argument`, `invalid_asset_type`, `invalid_transform`, `out_of_bounds`, `revision_conflict`, `candidate_mismatch`, `protected_region`（M5）, `budget_exceeded`, `dependency_missing`, `permission_denied`, `unsupported_mode`, `save_failed`, `derived_pending`, `derived_failed`。错误包含 path/operation_index、原因、当前 revision 或可纠正参数；不输出无边界堆栈/内部指针。

### 5. 示例（建议 schema；不是现有接口）

以下是一份 `terrain.preview/apply` 请求的核心内容；实际 schema 采用 registry 支持的 union/typed object，必要时用 `op + optional typed fields` 并验证每个 op 的必填参数与互斥字段。禁止用无 schema 的任意 JSON string 逃避类型校验。

```json
{
  "asset_guid": "<terrain-guid>",
  "expected_revision": 7,
  "coordinate_space": "local",
  "operations": [
    {"id":"hills", "op":"noise", "amplitude":85, "wavelength":320, "octaves":5, "seed":2026},
    {"id":"village", "op":"flatten", "region":{"type":"circle","center":[300,250],"radius":35,"falloff":20}, "height":15},
    {"id":"rock", "op":"paint_by_rule", "layer_guid":"<rock-guid>", "slope_range":[30,90], "slope_feather_deg":5},
    {"id":"snow", "op":"paint_by_rule", "layer_guid":"<snow-guid>", "height_range":[100,300], "height_feather_m":10}
  ]
}
```

响应核心示例（数值仅说明字段）：

```json
{
  "status":"committed",
  "revision":8,
  "content_hash":"<hash>",
  "changed_samples":18324,
  "dirty_tiles":{"count":4,"ids":[[1,1],[1,2],[2,1],[2,2]]},
  "affected_instances":{"count":1},
  "region_stats":{"min_height":15,"max_height":15,"area_m2":3848.45},
  "persistence":"dirty",
  "derived_data":{"render":{"state":"pending","ready_revision":7},"collision":{"state":"pending","applied_revision":7}},
  "warnings":[]
}
```

`terrain.validate` 报告具体 check，而不是单 bool：例如 `weight_sum`, `finite_heights`, `terrain_collision_ready`, `height_query_vs_collision`, `footprint_max_slope`, `render_ready`；GPU 不可用 CPU mode 应返回 `not_required/unsupported`，不能假装通过 GPU test。M5 使用这些 checks 验证可玩场景。

## Validation / Acceptance Criteria

创建新 `RunTerrainAuthoringMcpSmoke.ps1` 或复用现有 fixture runner，使用实际 registry + MCP transport，不能只直接调用内部函数冒充 MCP。包含 CPU-only 路线与一次真实 Editor scene capture（M2 已验证渲染）。

| ID | Case | Pass 条件 |
|---|---|---|
| M4-A1 | discovery/schema | 新 tools 出现在现有 `automation.list_methods` / MCP tools list；enum/units/permissions/limits 清楚；不改 MCP 为专用 handler；bad schema 在 handler 前拒绝 |
| M4-A2 | end-to-end | 创建 project asset→现有 transaction 建 entity + component→preview→apply→describe/query→save→关闭/重开 Editor；asset/entity GUID 与 hash 一致，M1/2 derived 同步可观测 |
| M4-A3 | preview/transaction | preview 不改 revision/dirty/undo/render；apply 同 hash/dirty；一次 Undo/Redo；旧 revision/重复 AddHeight 请求/candidate mismatch/invalid op 不覆盖 |
| M4-A4 | permissions | read-only client 写入失败；Edit-only 在 Play 拒绝；path traversal、过量 payload、invalid GUID/operation 有结构化错误；既有 destructive policy 保持 |
| M4-A5 | query/map | plane/saddle/known flat region 与 CPU oracle；map 方向/region/legend/units 正确、结果 bounded；world translated query 正确；capture artifact 可由现有 observation 读取 |
| M4-A6 | validate status | CPU valid、GPU pending/ready、collision pending/ready/failed、unsupported 路径区分；模拟 save failure 不虚报 persistence；不同 instance epoch 不混用 |
| M4-A7 | independent agent task | 提供 tools/schema 与简短任务：生成丘陵并平整 35m 半径地基、按坡度上色，Agent 不改引擎源代码、不靠鼠标，实际 query 证实地基坡度阈值且截图符合基本意图；保存 prompts/tool transcript/metrics |
| M4-A8 | build/regression | Debug build；既有 content-authoring/MCP 关键 smoke、M3 undo 通过；Editor/Engine 边界无逆依赖 |

完成后更新 `Doc/architecture/content-authoring.md` 与 terrain architecture 的实际 tools schema、示例及状态说明。通过后按本轮用户授权 STOP M4，不自动进入 M5。


## Outcomes / Resume Protocol — 2026-12-06

M4-A1–A8 PASS，逐项原始证据及边界见[m4-validation.md](m4-validation.md)，当前状态见progress/HANDOFF。
实际schema调整：registry revision/epoch为十进制字符串；sample点为typed{x,z}；公开instance_binding给出既有component/property；
显式save额外沿用destructive_write；Recipe保留原operation IDs有序前缀。六工具同Registry/权限，未新增Terrain entity平行入口。
Coarse flat与unsupported检查不假装精确/通过，数据图受控路径。完成本阶段本地checkpoint后STOP，不进入M5/M6，不push。
