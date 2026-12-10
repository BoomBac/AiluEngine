# M3 — Delta Undo 与提交变更集

> 前置：M2 PASSED。目标：彻底解决普通局部编辑的历史预算问题，同时为 M4/M5 提供可重用的精确变更集。保持统一 EditorCommandManager 和不可变资产发布机制。

## Purpose / Scope / Non-goals

普通同布局画刷只记录被触达块的 Before/After；Undo/Redo 在当前正确版本上应用块、重新发布，不持有每笔完整快照。非局部导入、Recipe replay、metadata 变化保留明确的粗粒度回退路径。不做通用 binary diff 库、压缩算法、持久 Undo 文件或多层历史系统。

## Baseline / Relevant Files

`Editor/Inc/Terrain/TerrainEditSession.h`、`Editor/Src/Terrain/TerrainEditSession.cpp` 的 `TerrainEditCommand`、`TerrainEditLineage`、`Difference`、`Commit`；M1 的 history admission、M2 的 recipe refs；`TerrainAsset.cpp::TerrainDirtyTiles`；`AssetSystem::Authoring().PublishEditedAsset`；`AutomationCommand.{h,cpp}`。

## Implementation Design

### 1. 统一局部数据单位与差异协议

Undo block 选 64×64（可用 `kTerrainEditBlockSize`），与 LOD 16 cells、physics 128 cells 分开。分区按样本数组自身坐标，不用物理 tile 的129×129共享边界顶点，否则同一高度可能被多个 patch 重复记录。高度网格 1025×1025 的末尾 block 可只有一行/列；权重网格1024×1024正好整除。使用稳定 row-major key，height/weight/mask channel 分开。半开 rect、clamp；所有 stride/大小 checked。

```cpp
struct TerrainEditPatch
{
    TerrainEditRect _rect;
    Vector<u8> _before;
    Vector<u8> _after;
};
struct TerrainEditDelta
{
    Guid _asset_guid;
    Vector<TerrainEditPatch> _height_patches;
    Vector<TerrainEditPatch> _weight_patches;
    // masks use GUID + patches only when layout/metadata remain unchanged
    // recipe_before/after: immutable refs; use shared-retention accounting
    TerrainEditResult _result;
};
```

具体类型可按 M2 实际接口命名；不要求一套多态 patch 架构。高度原始 f32 bytes、权重完整四通道，mask u8；patch payload tightly packed row-major。保存精确字节，Undo 不通过负 brush strength 近似逆运算。需要防止重复 capture 及错误复用 byte buffer。

### 2. Capture、累计与净变化

- 在 session Begin 记录 base snapshot/ref/revisions。第一阶段每笔 Working baked copy 一次可以接受；不要每 dab copy。对 batch path 使用 M1 dirty touched blocks；对于 M5 in-place path，在第一次写某块前记录 Before（从 base snapshot 读取即可，base 在整笔内不可变），然后 mark touched。一个 block 只存一份 pre-image。
- 每 dab 输出实际 changed rect/blocks；帧 dirty 与 stroke cumulative touched 分开。反复覆盖不会导致 before 重写，dirty count 不能简单加和。笔划完成时只遍历 touched blocks 比较 base/working，移除未改变块，提取 after bytes；计算真正的 changed samples/texels、dirty height/weight/mask 和 affected tiles。
- `TerrainDirtyTiles` 接受 inclusive max，转换 half-open 时用 max-1；高度样本在内部 tile 边界影响两侧 cell，在交点影响四 tile。避免用整个笔划的巨型 bounding rect 代替离散 blocks。对 renderer 发布实际的离散净 dirty rect 列表（粗到 block 可接受）；对 CPU/AI 返回原 API 所需的汇总 rect 和净计数。
- 普通局部变化只保存实际变更通道；64×64 f32 或RGBA8 before+after = 32768 B，若局部跨四个块约128 KiB，而非48 MiB。若改回 base（包括取消与净 no-op），不保留 stroke 记录、不发布、不消耗历史。

### 3. Delta Command 与 revision lineage

把当前 `TerrainEditCommand` 的 snapshot payload 换为 normal delta + recipe references；保留统一的 GUID/pin/lineage 和 `IEditorCommand` 接口。大范围/结构性变化可以使用同一命令的 full snapshot variant（不得让普通笔划经常进入 fallback）。创建命令前验证 target writable、编辑模式、当前 edit/snapshot revisions、layout 和 expected recipe state。每次 Undo/Redo 检查同一 shared lineage（UI/Automation 共用），并核对 expected patch bytes、expected content hash/recipe digest 或可靠的 immutable content identity；不能仅因 GUID 相同就覆盖外部 edit。利用 M2 已缓存的 snapshot hash，避免 Check 多次全量 hash；如缓存未建立先正确计算，禁止不验证。

首次 Execute：从已验证的 working 构造一个 sealed asset 并发布，命令不长期保留 candidate；成功后只保留 delta/recipe refs 和 metadata。Undo：从当前正确 snapshot 构造私有 candidate，应用 before patches + previous recipe；Redo 应用 after patches + next recipe。保持原始 asset name、layer/import/mask metadata（普通 delta 不改变）。完成校验后一次 Publish 新资产；当前 revision 单调推进，lineage 由实际 `AssetEditPublication` 更新。失败无状态修改、历史位置保持；命令不得把失败后移动过的 working 当成功。Restore exact baked data/recipe，不通过重新 Replay 全日志实现 Undo。

正式提交、Undo、Redo 同时产出 CPU-only change set（M4 消费）：`asset_guid, from_snapshot_revision, to_snapshot_revision, dirty_height_rects, dirty_weight_rects, dirty_mask_rects, layout/layers flags, source snapshot identity`。change set 由可信 owner-side 发布路径提供，不能从任意外部数据伪造。仅发布成功后附加到可消费的发布记录；若不容易与 AssetEditPublication 原子关联，可在 Terrain 专属轻量队列中用确切 revision 对齐，缺失则消费者全量 fallback。不要为此修改所有 AssetSystem 类型或让 Engine 依赖 Editor。

### 4. 真实历史预算和共享保留量

M1 的 prefix eviction 接口保持。地形预算默认64 MiB，计 retained delta buffer allocation（capacity 或实际可追踪分配量，明确指标）、command/rect/metadata 成本、shared recipe retained object。共享 base/record 只按 identity 计一次，避免每 command 重复收费；定义计量口径为“所有历史强持有的唯一 recipe 对象 + delta”，即便当前 asset 同时持有也保守计一次，不能忽略只由旧历史持有的 base。由于大地形 base 本身可能超过64 MiB，允许将**当前已发布且与新命令共享的 immutable base**作为当前资产的 live allocation 排除在 Undo 增量预算外；当 rebase/切换资产使该 base 仅由历史保留，必须重新模拟计费并淘汰可释放前缀。此为明确的增量 retention 口径，而非省略所有 recipe refs。若实现难以准确追踪，采用保守 unique ownership 计费并单列 base retention cap；普通2049²无 mask 至少可容纳短笔划，不能再依赖调整预算。

准入模拟必须考虑共享 ref 的最后一次释放、Redo 清除和 Undo 最短前缀，保持全局顺序。不要把普通 shared_ptr::use_count 当可靠预算来源（还有 renderer、session、临时引用）；由 history accounting 管理命令拥有的对象 ID/count 和 current-live 排除关系，临时工作峰值由独立 working budget 统计。若实现保守简化，写清多计/漏计边界并测试。

普通笔划在写入前或扩展 touched blocks 时预估成本；若一笔本身超过最大可保留 delta，停止并清晰报告，可取消或只提交已经合法接受的前缀（需用户明确选择，不能隐式部分提交）。正常长笔不因累计4096或旧 Undo 锁死。非局部 Replay/ResetBase/导入：若能够在预算内保留 before/after，使用 fallback；否则默认不发布，明确提示“该操作无法撤销”，只在用户显式确认后允许 non-undo publication，同时清理可能冲突的历史（最安全为清空相关全局历史，说明影响；不得留下可覆盖错误状态的命令）。Automation 需独立明确授权字段，默认原子拒绝。不得无条件放大64 MiB。

## Validation / Acceptance Criteria (Gate M3)

- 1025² 连续200笔短/中等 brush（累计 >4096 dabs 的测试另设足够 record 数）、2049² 同类局部编辑；历史预算有界，超过后自动淘汰旧前缀，正常新 stroke 仍可提交。记录 delta bytes 分布与旧48 MiB级差异。
- 对单块、跨块、tile/地形末端边界、长而稀疏笔划、多次覆盖和净零笔划，Undo/Redo 后 baked/recipe hash 精确一致，revision 单调；M2 保存/加载/Replay 一致。
- UI 与 AI 交替编辑同一 GUID，Undo→新 stroke、redo 清除、非地形混合命令、外部 reload/edit conflict、项目切换；历史失败不破坏有效栈。Pin/旧 base/record 在淘汰和 Clear 后可释放；共享计量不重复、无下溢。
- 大 bulk 超预算默认拒绝且无副作用，显式 non-undo 路径确认/取消及历史清理均正确。Protected guard 保持原规则。普通 paint 没有 height dirty，普通 height 没有 weight dirty。
- change set 正确携带 from/to，重复/丢失/错 revision 可识别。受影响目标编译、测试通过。写 progress，进入 M4。
