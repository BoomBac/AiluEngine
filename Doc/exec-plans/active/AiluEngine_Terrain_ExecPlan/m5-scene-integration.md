# M5 — Scene Integration: Spline, Masks & Scatter

## Purpose / Scope

完成 AI Native 地形内容创作闭环。使用语义 mask 与地形 query，建立河谷/道路走廊、建筑地基和植被/岩石分布，产生一个真正可游玩的自然环境。Scatter 是独立的内容布置能力，Terrain 仅提供 surface。首版通过有界数量的普通 Prefab/静态网格实体生成，不实现新的 GPU foliage renderer、导航、Water、道路 mesh 系统或无上限 ECS 生成。M5 是功能交付节点。

## Relevant Files

阅读 terrain/content-authoring/scene-ecs/physics3d/asset-system architecture 与 M1–M4 新代码实际入口。`PrefabSystem.*`、`EntitySerializer.*`、`SceneCommand.*`、`AutomationSceneCommands.*`、`AutomationTransaction.*`、`AutomationContentService.*`、`AutomationGameplayService.*`、`GameplayProbeSystem.*`、`Test/RunE2EGameMcpSmoke.ps1`、`Test/Physics3DGameplaySmoke.cpp`、现有 capture/observe 接口。检查已有随机数、spline/geometry、Prefab 和 placement/instance utilities，优先复用。不要为本阶段专门引入大型通用 curve/PCG 框架。

## Implementation

### 1. Spline region 与地形整形

第一版路径输入 `points:[[x,z],...]`（局部米）或明确的 `[x,y,z]` profile；至少 2 个点，有限坐标，非零长度，限制控制点数量。底层先实现 polyline 及可选已有 Catmull-Rom 采样，统一离散为有序段，固定采样步长和误差，首版不必设计 Spline asset。每点对段求 closest point、distance、arc length t，tie 用最早 segment index；端点圆帽。限制每 batch path segment*sample 工作量，使用 segment bbox/现有 spatial bin 减少无谓遍历；不每帧重算。

`width` = 全宽（core half width=width/2），`falloff` = core 外侧过渡宽度，coverage=1-smoothstep(half_width,half_width+falloff,distance)，falloff=0 时硬边。使用 M3 Region evaluator 与 dirty tracking。对每个 source sample 只修改一次（选择最近 segment，不对交叉段重复累加）。自交路径首版允许确定性 nearest/tie 或直接拒绝并返回原因；profile 高度歧义时优先拒绝。

- `CarveSpline`：`h'=h-depth*coverage*strength`，depth≥0；沿路径形成谷地。若指定 bed_height/profile，则使用 `min(h,lerp(h,target,coverage*strength))`（仅切削），不能意外抬高地面。操作是地形雕刻，不是实际水流模拟。
- `FlattenSpline`：给定恒定高度或控制点的 elevation profile，按弧长插值 target，`h'=lerp(h,target,coverage*strength)`。需要时 Agent 先读取现有 surface 来构造 profile；不引入自动道路纵断面优化。支持查询沿路径 centerline / maximum grade（`|dy|/horizontal_dist`，可同时返回角度）；声明 sampling step，不能拿平均坡度当最大坡度。
- `GenerateMask`：使用区域 coverage 写入命名语义 mask；提供 set/add/subtract 等明确组合（如 replace inside region、max union、min subtract），首版可以只做 `set`/`max`/`subtract`；顺序与 overlap 语义固定。M3 Undo/Recipe 保存和恢复 mask bytes/metadata。

### 2. 语义 Mask 与保护

Mask 为地形局部 cell-centered UNorm8 标量图，独立于 PBR 权重。首版建议每 terrain 最多 8 张，使用 README 128MiB payload budget，若全量超预算拒绝。可选共享 weight resolution，避免另外一套坐标；命名 stable id/GUID，允许用户自定义；默认建议 road/river/village/forest/no_spawn/protected。只有明确设定的 protected mask（或声明 protected 的其它 mask）参与编辑守卫，不能根据 name 猜测权限。

- 在写入前使用真实受影响 cell/sample footprint 和保护 mask 相交检测；含 falloff/邻域实际写入；对于高度样本，检测其相邻 cell/保护域，避免 cell center sampling 漏过窄走廊。首版 protected 阈值固定并记录（建议任何非零即保护）。保护默认拒绝整个 batch（包括同 batch 前序产生的保护），返回冲突区域/count/id；不悄悄裁剪地形形成裂缝。
- 用户显式解除保护或授权覆盖采用既有 destructive policy，不通过普通 safe-write 参数绕过。允许在单个已授权事务内创建 mask、随后进行符合规则的编辑。只读 preview 报告保护冲突；同样检查 Apply 的最新 revision。
- Mask 参与 M1 payload version/旧资产缺省（无 mask 时仍可加载）、M3 recipe/hash/undo 与 M4 describe/query/capture/validate；不得在外部单独生成 mask PNG 作为唯一真相。Runtime 可以加载必要 mask（若 gameplay 不用，打包可只保留必要数据，需明确依赖/版本）。`PaintByRule` 增加 mask include/exclude，明确权重与阈值语义。

### 3. 独立 Scatter authoring

Scatter 消费通用 surface query 的结果，而不负责 TerrainAsset 存储；先用普通函数/简单 params，输入 terrain instance + source snapshot（未来其他 surface adapter 可加入，但本阶段不先建复杂 interface hierarchy）。输出 `ScatterPlacement` 记录，随后由现有 scene/Prefab transaction 生成真实实例。

```cpp
struct ScatterPlacement
{
    Vector3f _position;
    Quaternion _rotation;
    Vector3f _scale;
    Guid _prefab_guid;
    u64 _stable_id; // recipe-local identity, not ECS runtime id
};
```

参数：stable recipe/group id、seed、region、prefab/mesh references and weights、density（candidates per m²）、min_distance 米、max_instances、height/slope/layer/mask filter、uniform scale range、yaw range、align_to_normal bool/strength。Input 需检查 Prefab 存在、bounds/pivot、合理 scale、有限数、区域面积与 candidate budget，返回预估候选数；不能因 density 很大而无限循环。首版默认 max_instances 256/批或现有 transaction 更小的上限，整个 fixture 使用有界数量；更大规模可分批但按 group owner/expected scene revision 管理，并报告实际实例数。大量草叶 GPU Instancing 为 follow-up。

建议算法（确定性优先）：

```text
candidate_count = ceil(region_aabb_area_m2 * density)
for candidate_index in [0, candidate_count):
    rng = Hash(seed, candidate_index)          // independent of execution order
    local_xz = SampleRegionAABB(rng)
    reject outside actual region or weight coverage (deterministic)
    sample = SampleSurface(snapshot, local_xz)
    reject invalid / outside height & slope / layer & mask criteria
    reject if distance to accepted instance < min_distance (2D spatial hash)
    choose prefab, scale, yaw with seeded substreams
    compute world position from local translation + sampled canonical height
    compute rotation from normal (if requested) then yaw about normal
    apply prefab-defined placement offset / bottom anchor
    accept with stable id based on recipe id and candidate index
    stop at max_instances; report cap reached
```

首版采用上述 AABB 拒绝采样，候选数按 AABB 投影面积乘 density，再由实际区域拒绝；计算预算时使用同一个 AABB 面积。不能用实际 polygon 面积计算候选数后再执行 AABB 拒绝采样，否则会低估狭长 polygon 的密度。实际 count 受间距与 filter 影响，不承诺 density=最终个数。Min distance grid cell size 可取 min_distance，检查相邻桶；min_distance=0 明确允许。使用稳定处理顺序，不因 worker scheduling 改变接受集；filter 数值、随机种子和 algorithm version 随 recipe 保存。

- 物体放置使用世界空间位置，terrain canonical 高度（不使用当前可视 LOD）。首版可用 prefab pivot 或显式底部偏移；不能假定所有素材 pivot 在地面。选择 normal align 适用于草/岩石；树通常 world-up + 随机 yaw。用已有 Transform helpers，不泄漏坐标约定。
- 过滤 protected/road/river/village/no_spawn；对大物体/建筑不能仅采样中心：使用已加载 prefab/mesh bounds 或显式 footprint，精检覆盖的 source cells/triangles，验证 max slope/height span、mask overlap、对象间间距。首版 conservative AABB footprint 足够，不能声称是精确任意模型 collision checking。
- Scatter 预览返回 count/reject reasons/occupied area、sample placements（有界）；Apply 生成普通实体/Prefab，支持单次 Undo 或按既有事务上限明确分批。Stable ownership 复用现有 recipe tag/identity 规则（如 `recipe:<recipe_id>:<stable_id>`，检查与 Prefab membership 不冲突）；重放同 recipe 不重复生成，不删除非 owned 内容。若修改已有 owned 实体/需删除 stale outputs，先 preview diff、检查 expected scene revision、遵循 destructive permission；仅删除明确 owned 且未发生用户手动修改的实体，冲突显式报告。不要依赖名称或全局遍历删除所有树。
- 既有 `scene` API/command 负责创建、设 Transform 与实例化 Prefab，严禁 Scatter 直接 bypass command 或手工写 scene file。若 scene mutation 中途失败，按现有 rollback contract 返回失败及不可回滚项；无 silent partial success。

### 4. Agent 场景规划工具扩展

通过现有 `terrain.preview/apply` 注册 carve_spline/flatten_spline/generate_mask 操作，扩展 `terrain.query` region/mask/footprint 与 path profile。新增少量独立 `scatter.preview` / `scatter.apply`（或现有 generic content recipe 的同等 schema），输入 expected asset revision 与 expected scene revision，shared asset/instance 明确。M4 tools 权限、限制、hash 与冲突处理保持不变。禁止为每种树或道路写专用 AI tool。

### 5. 可游玩场景验收 fixture

准备一个任务专属 project 及少量有合法来源/许可证的本地素材：grass/rock/dirt/snow 纹理（也可用已批准的引擎内置纹理）、2–3 树/岩石 Prefab、少量房屋/道具；缺少素材时使用简单现有 geometry 生成测试 fixture，记录视觉限制。不得要求 Agent 在线下载私有/不明版权素材，禁止将大量第三方资产提交引擎仓库。将生成结果/截图/transcript 放在 TestArtifacts。

给独立 Agent 下面的任务（不提供硬编码最终 placement，只提供现有 schema/约束）：

> 仅通过 AiluEngine 已有的内容与场景工具，创建一块 1024m×1024m 地形。构造有起伏的山区、连续河谷与连接村庄的道路走廊；村庄有一块至少 3000m² 的连续可建造平台，建筑实际 footprint 最大坡度不超过 8°。草/泥/岩/雪按地貌合理分布；树木/岩石分布在坡度和地表允许的区域，不能在道路、水域或村庄中生成；保存并进入 Play，验证一个具有碰撞的角色/测试物体能够站立、在地基移动并跨 Tile，不从地形掉落。使用地形查询、分析图和场景截图检查并修正至少一个问题。不要编写引擎 C++ 或 Shader，不使用鼠标作为主流程。

测试者可提供已有角色/控制器 Prefab，或用 Physics3D gameplay harness 移动物体（不能把物理测试冒称完整 FPS 游戏）。水域仅语义 mask 与凹槽，必要时使用普通 plane 表示水；道路仅整平走廊与可选材质/已有 mesh；不要求完整 Water/Road system。

建议执行链：asset.create → scene transaction → terrain noise/base → query flat region → flatten + carve_spline + flatten_spline → generate masks → paint rules → query/capture → scatter.preview/apply → footprint 精检+建筑 prefab placement → terrain.validate/scene save → Play/physics observation → 修正 → re-open → final validation。保存实际 tool trace 与错误修正过程。统计总 tool 调用、失败/重试、操作耗时（实际测量）、用户人工干预、最终资产/实例数量、ground truth metrics；作为未来 AiluEngine AI Native Benchmark，不以“看起来像”替代量化验证。

## Validation / Acceptance Criteria

| ID | Case | Pass 条件 |
|---|---|---|
| M5-A1 | spline | 直线/弯折/端点/交叉或拒绝规则；宽度/深度/profile/falloff 与 oracle 一致；不因 segment overlap 重复抬/切；接缝 dirty coverage 正确 |
| M5-A2 | mask | 所有 mask 有稳定 id/坐标；保存重开与 Undo/Redo byte-exact；protect 冲突 preview/apply 都拒绝且无 mutation；权限不能绕过；超预算失败 |
| M5-A3 | scatter determinism | 同 seed/source/recipe 两次 placements hash 一致；min distance、slope/elevation/layer/mask constraint 全部满足；重放不产生重复实体；different seed 可变化；cap/reject stats 真实 |
| M5-A4 | transaction / placement | 实例经现有 prefab/scene/undo 保存重载；冲突不覆盖用户对象；删除 owned 时权限/preview 正确；遮挡、地表 pivot/footprint 精检合理 |
| M5-A5 | benchmark world | ≥3000m² 连通平台；最终建筑 footprint 最大坡度≤8°；道路/河谷可查询；散布实例与禁止区域无交叠（按定义的 footprint）；碰撞/渲染 ready revision 一致；至少一次 Agent 根据 query/capture 纠错 |
| M5-A6 | play / restart / package | 可从真实保存项目重开；Play 中角色/测试体在地面且跨 tile 不掉落；截图显示地形、材质、实例、阴影；包内依赖完整，Player 运行不需要 Editor/Agent/recipe authoring 文件（若运行时 mask required 则含必要数据） |
| M5-A7 | automation | 实际 MCP transcript 证明 Agent 不修改引擎代码/Shader、不需鼠标；所有 tools schema 可发现；失败/权限/版本测试通过；现有 E2E authoring 不回归 |
| M5-A8 | build/diff | Debug build、相关 CPU/physics/automation/UI tests；无额外 foliage/PCG 管理器；仅必要代码和文档 |

更新 terrain/content-authoring architecture，明确当前 scatter 限制与 benchmark fixture 路径。M5 全部通过意味着功能交付；将 M6 性能问题记录在 progress，不能以 GPU 优化拖延已稳定的 AI 创作能力。
