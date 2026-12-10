# M1 — CPU 局部操作核与历史预算止血

> 前置：读取 README、progress；当前 M1。目标不是实现 GPU 实时预览，而是建立可测基线、消除 CPU 每 dab 全量处理，并让普通默认地形不因两笔历史直接锁死。保留 Recipe v1 和正式发布机制，M2/M3 再迁移数据表示。

## Purpose / Scope / Non-goals

复现、观测、抽取共享局部 operation kernel，改造 batch wrapper，修复命令预算的准入时机。暂不改变画刷输入、存储格式、Renderer、碰撞。M1 仍保留完整快照命令，允许历史只能容纳很少几笔；不得把此临时容量当最终效果。

## Baseline / Relevant Files

`TerrainAuthoring.cpp:304–355,356–425,605–902`，`TerrainAsset.cpp:110–`，`TerrainEditSession.cpp:45–208,213–394`，`AutomationCommand.{h,cpp}`，`TerrainAssetEditor.cpp:689–767`。

## Implementation Design

### 1. 先建立可重复的运行时证据

用默认 1025² flat、无保护 mask；一次短 Raise、第二次短 Raise；再用 Smooth 长笔、保护 mask 边界和2049²地形复现。记录 UI 原始报错、命令 `_code`、used/limit/request bytes、operation count、estimated footprint、Recipe bytes、分辨率。不得把所有预算错误显示为同一字符串。若用户实际错误并非 history，仍完成本阶段，但将真实错误写入 progress。

Trace 使用项目现有 `PROFILE_BLOCK_CPU`/Tracy 设施，聚合而不是每个 texel 一次 zone：`Terrain.StrokeBegin`, `RecipeDecode`, `ApplyBatch`, `ApplyKernel`, `ValidateFull`, `ValidateLocal`, `Smooth`, `Protection`, `Difference`, `ContentHash`, `RecipeEncode`, `StrokeCommit`, `Publish`, `BuildLod`, `TextureUpload`, `Collision`, `PickLatency`。计数器：dab count、访问/写入采样点、full scans、touched blocks、recipe bytes、history used/limit、CPU/GPU 上传字节、texture creations、dirty tile 数。基线用短/128 dab/长笔，保存 p50/p95/max，不预设哪一项最大。

### 2. 分离 operation planning / kernel / transaction

保持公开 `ApplyTerrainOperations(source, operations, output, result, error, budget)` 失败不改 output/result、允许 source/output alias 的契约。不要创建第二套 Brush 算法。建议内部 `PrepareTerrainOperation`（合法参数/目标层/ROI/读写集合/工作量），`ApplyTerrainOperationInPlace`（仅作用于 owner-thread 已验证 candidate），`ValidateTerrainOperationChanges`（局部不变量和保护约束）。接口可内聚在现有 TerrainAuthoring 实现；M5 需要调用的最小接口才导出。

```cpp
struct TerrainOperationFootprint
{
    TerrainEditRect _height_read, _height_write;
    TerrainEditRect _weight_read, _weight_write;
    TerrainEditRect _mask_read, _mask_write;
    u64 _estimated_visits = 0u;
    u64 _scratch_bytes = 0u;
};
```

- Apply wrapper 先验证 source、布局、op IDs（批内唯一以及跨 recipe 的规则由 M2 维护）；preflight 根据 operation 类型、region、falloff、smooth radius、迭代数、规则数等计算有界 footprint；乘加防溢出。不要信任外部指定 dirty rect；从真实写集合导出。
- 普通 Raise/Lower（`kAddHeight`）、Set/Flatten、Smooth、PaintLayer 只需对候选局部执行，保持原 `TerrainRegionCoverage`、`QuantizeTerrainWeights`、坐标约定和执行顺序。每 dab 检查影响区域的 finite height、每个 weight texel 的 RGBA8 总和 255 和未使用通道，不能改动全局 metadata。
- Noise/Stamp/Spline/PaintByRule/GenerateMask 继续共享原算法。允许第一版将 metadata-changing 操作或无法证明等价的操作走既有完整验证 fallback，必须标明 fallback 和实际 footprint，不能在交互热路径触发它。每批开始/最终完整验证保留；不要对每个普通 dab 全扫。外部操作之间的有效性、生成 mask 的顺序保护必须与旧语义一致。
- 每批最多创建一个可变候选；候选出错直接丢弃。对已存在 session Working Data 的原地快速路径，调用者必须有局部 pre-image/rollback（M3/M5）；不得将部分失败的 dab 作为成功。先用只在 batch candidate 内调用的方式落地，M3/M5 再复用。

### 3. Dirty 与局部保护校验

沿用 `TerrainEditRect` half-open `[min,max)`；x/z 对应行列，height 为 vertex、weight/mask 为 cell。修改值比较采用与 content hash 一致的字节语义（float bit pattern；核保持旧数值，-0/+0 的实际差异显式测试）。记录实际改变的样本，不用 ROI 等同净修改。多 dab 重叠需计算 session 起点到最终候选的净差异；用 touched block/rect 并集，最终仅在其内与基线比较，不累加 changed count（会重复计数）。保护/渲染需要的 dirty 集与净变化区分；没有净变化不追加 recipe/命令。

`ValidateTerrainProtectedChanges` 原规则：旧 protected mask 的 metadata 不得删除/降级/改名；非零 cell 的 4 个相邻高度顶点、4 个权重通道、旧 mask 值及新增 mask 非零值均不得改变。普通 dab 将 height dirty 扩张到相邻 cell（样本 x 对应 cell x-1 与 x，z 同理，clamp），并合并 weight/mask dirty。只检查可能受影响的 cell 及其保护 Mask，比较本 dab 前后值；不能仅检查画刷中心是否在 mask 内。对 guard 语义必须拒绝整个违反约束的 dab/batch，不能悄悄裁掉受保护部分。Metadata 变化沿用完整 guard；`_allow_protected` 只能由既有 trusted 授权入口传递，不能在 UI 绕过。M1 最终 commit 仍执行完整保护校验作为边界防线。

### 4. Smooth 的局部 frozen source 与访问预算

当前每次 iteration `const auto frozen = data._heights`；改为只读 ROI + halo。`rx=ceil(radius*(width-1)/size.x)`，`rz` 同理，按原逻辑 clamp；read rect = write rect 各扩 `rx/rz`（半开、注意原 rolling sum 最后一次无效读；去掉无效更新或多预留一列）。每 iteration 冻结当前 read rect，horizontal intermediate 为 `roi_width × halo_height` 的 f64；垂直 rolling sum 保持原顺序与 clamp-to-edge，写回只在 ROI。边界重复采样次数不变；每个 iteration 从上一轮结果重新采样，不能只 freeze 一次。避免 in-place 更新导致同一轮后续点读取已修改数据。先以原算法作为 oracle 比较边界/负高度/非方形/多迭代；必要时维持版本1数值严格一致。

footprint 计 actual loop 上界：halo 拷贝 + 水平初始化/rolling + 垂直初始化/rolling + 写入/验证 × iterations；scratch 计冻结 patch 和 f64 中间结果。不要再强行以整张高度图×2 估算小 brush，也不放弃大半径/全图操作预算。对 protected ordinary op 计 ROI 邻接 cell 与 mask 数，不再把每 dab 全图扫描当成本。整个 batch 的工作量、临时内存和 operation 数限制仍在；区分报错 `terrain_working_budget`, `terrain_operation_footprint`, `terrain_request_operations`, `terrain_recipe_limit`, `terrain_history_budget`（沿用已有对外错误映射；不要破坏自动化 schema）。

### 5. 去除多余全量工作

`ApplyTerrainOperations` 返回本批真正 dirty；session 累计 touched，终态 Difference 只检查 touched。ResetBase/Replay 仍允许整图比较（不属于高频 dab）。No-op 用实际 dirty 判定，不用每 dab 全量 TerrainContentHash。M1 v1 recipe 仍需每批 serialize 和边界 hash，禁止把序列化推到每 dab；将全量校验/计算集中于必要边界。若 Recipe format 使某些拷贝暂时无法消除，留给 M2。`Commit` 可将私有数据移动到待发布 sealed asset（失败仍需保留候选或明确 cancel），审查 command 初次 Execute 是否可直接使用已封存 candidate，而不是无条件再构建同样对象；Undo/Redo 仍需新对象与新 revision。不能提前改变发布失败语义。

### 6. 统一历史准入，先止住第二笔锁死

`std::stack` 无法淘汰底部；改为 `std::deque<Scope<IEditorCommand>>` 或等价双端容器（back 是栈顶），保留现有通用接口、事件、TempResult、失败恢复和 Undo/Redo 顺序。历史预算由 project/EditorCommandManager 拥有一个共享上下文；UI 与 Automation 复用同一个预算/lineage registry，不再各自孤立计费。命令暴露最小预算 cost/group 查询，普通非 Terrain 命令默认 zero，暂不强行估算其他系统。

准入先模拟成功 Execute 后释放整个 Redo，再计算还需淘汰的最短 Undo **全局前缀**；不能删除中间某条 terrain 命令并保留其依赖。若某个新命令本身超过 limit，返回真实超限，不先破坏任何历史；默认拒绝，M3 提供明确 bulk 策略。若已可容纳，不淘汰。执行 Validate 和 Publish 前只计算计划、不清栈、不改预算；成功后同步清 Redo、淘汰前缀、保留新命令并更新 usage（允许短暂 candidate allocation，受独立 working budget 限制）。失败保持历史/资产/预算，复用原 `state_restored=false` 特殊恢复语义并明确记录。避免命令 constructor 先计费造成双计；预算归属明确为 manager retained commands，在命令销毁/移除统一释放。全局前缀可能淘汰其他类型命令，UI 显示实际淘汰数与最旧可撤销时间/命令，不悄悄破坏跨类型顺序。此策略是计划明确选定的取舍。

M1 仍使用 `TerrainSnapshotHistoryBytes` 的保守计量；普通已有 recipe 的约48 MiB command 若能独立容纳，则成功提交后淘汰旧前缀，用户可继续画。大地形/长 recipe 仍可能单命令超限，不通过调大默认64 MiB规避；M2/M3解决。项目切换/clear 要释放 pin、预算、lineage。Undo 移 Redo 不减 retained bytes；Undo 后新提交即使原预算满也能按模拟准入。

## Validation / Acceptance Criteria (Gate M1)

- 基线 Trace 与实际错误码记录；静态猜测与实测区别清楚。
- 无 mask 的默认地形，在 v1 recipe 真实限制内完成至少20笔短 Raise（不超过累计 v1 op cap）；预算≤64 MiB，后续仍可编辑，历史淘汰提示可见；Undo→新提交清 Redo；失败不清旧历史。混合命令前缀淘汰顺序正确。
- 对 Raise/Lower/Flatten/Smooth/Paint 及非局部 fallback，固定输入对比旧实现：样本/权重/保护行为、dirty/count、replay hash 一致；源/输出 alias、invalid op、protected conflict、预算失败保持 output/result。
- 普通 batch 的 full-data validation 次数为 O(1)（不随 dab 数增加）；Smooth 小 ROI scratch 随 ROI+halo；128 dab Trace 无逐 dab 全图 scan。报告 CPU 前后耗时，不要求尚未实现的 GPU 预览。
- 测试 UI、Automation 的同 GUID 共享历史；Clear、项目切换无泄漏；本阶段受影响目标编译通过。通过后写 progress 并进入 M2。
