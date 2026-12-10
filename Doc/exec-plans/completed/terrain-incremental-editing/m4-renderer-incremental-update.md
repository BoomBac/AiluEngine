# M4 — TerrainRenderer 增量 GPU 资源与 LOD

> 前置：M3 PASSED。先让已发布的 Commit/Undo/Redo 通过局部 GPU 更新；不提前接入实时 brush。此阶段是 M5 的渲染前置基础。

## Purpose / Scope / Non-goals

将同布局同图层普通高度/权重编辑的 resource update 从“新 ObjectId = 全重建”改成可证明安全的 revision 增量路径。保留首建、资源失效、未知外部变更时全量构建。保持现有 Native Terrain 各 pass 与 RDG/单 queue 的组织，不改 GPU terrain 旧 feature、不改帧调度架构。

## Baseline / Relevant Files

`TerrainRenderer.cpp:58–80,104–154,187–275,278–403,430–461,623–`；`TerrainRenderer.h`；`TerrainLod.cpp:19–65,197–220`；`SceneRenderPreparation.cpp:90–`、`RenderingData.h::TerrainRenderInstance`；`Renderer.cpp::PrepareSceneRenderData`；`Texture.h`、`GraphicsContext.h`、`GfxCommand.h`、`CommandBuffer.h`、`D3DTexture.cpp` 及现有 RDG resource state、frame retention。先审计现有 upload 路径是否支持真正子矩形；不能把 `SetPixelData` 的 offset 当成 rect upload 证明。

## Implementation Design

### 1. Frame 输入：资产身份与资源版本分离

定义 Engine-side 不依赖 Editor 的更新包，M3 产出、renderer 在固定 owner/prepare 点消费。示意：

```cpp
struct TerrainTexturePatch
{
    TerrainEditRect _rect;
    Vector<u8> _bytes; // tightly packed rows, independent ownership
};
struct TerrainRenderUpdate
{
    Guid _asset_guid;
    u64 _from_revision = 0u;
    u64 _to_revision = 0u;
    Vector<TerrainTexturePatch> _height_updates;
    Vector<TerrainTexturePatch> _weight_updates;
    bool _layout_changed = false;
    bool _layers_changed = false;
};
```

正式更新可由 retained immutable target snapshot + dirty rect 在安全帧准备点提取 bytes，避免 M3 提交多拷贝；若跨线程，封装 owning 数据，不持有 Editor Working 指针。每个 GUID 保持 bounded update chain，严格按 from/to 匹配；合并连续更新时采用最终 target snapshot 的实际数据覆盖所有 dirty 区域，重叠按最后版本，不丢中间必要 dirty。重复/乱序/缺失、资产 reload、设备丢失、布局/图层变更、跨版本不可证明兼容时全量 fallback；计数并报告原因。高度和权重分别版本化或以同一逻辑 revision 的 channel completion tracking，mask-only/recipe-only 不做无效上传。

`_assets` 的 ObjectId key 当前保护精确 snapshot；不要直接换 GUID 后原地覆盖所有访问。将缓存分为逻辑 GUID + layout/format/resource generation 和实际版本状态；同 GUID、同布局、可证明连续且本帧不存在需要同时使用不同版本的实例时复用资源；否则保留独立资源/旧版本 fallback。当前 `_completed` 旧版本回退不能指向已被部分覆盖的混合纹理。一个 ready generation 必须匹配 height/weight、LOD、图层、bounds 与 revision。多 scene/view 的同一 GUID 同版本只上传一次，不能按 view 重复提交。

### 2. 子矩形纹理更新：先复用、缺失才补最小接口

保持 Height R32_FLOAT、Weight RGBA8 UNORM（核对实际 format/linear sampling）和现有纹理持有。若项目已有 region update，复用；若没有，增加小型 backend-neutral upload desc（texture、mip、slice、dst x/y、w/h、src bytes/row pitch），走现有 GraphicsContext / GfxCommand / RHI 的 recorded upload 路径，不把 DX12 native 暴露给 TerrainRenderer。仅需普通2D mip0 uncompressed 更新，其他格式显式 unsupported，避免泛化全套 texture copy API。

DX12 实现：在 upload staging 分配 aligned footprint（row pitch 256-byte，placement offset 512-byte；使用已有 footprint/allocator 能力）；逐行 memcpy tight row 到 aligned row，复制 `CopyTextureRegion` 至 dst offset，记录正确 COPY_DEST/subresource 状态及后续 ShaderRead 转换。用 RDG transfer/write 依赖或已证明的统一 command prefix 将 copy 排在所有 terrain readers（Depth/Color/Shadow/Pick/Selection）之前。Resource state tracking 必须由现有 abstraction 接管，不额外私下改 state；staging 内存/纹理引用保留至真实 completion fence，不能用 CPU frame end 代替 GPU 完成。禁止每 dab `ExecuteCommandBufferSync`、Flush/WaitForGPU。

同一 texture 的旧帧读取必须先于新 copy 在 GPU 队列顺序执行；若旧帧命令还在并行录制、未来可能晚于更新提交，先通过已有 ordered frame protocol 确认合法前缀，不满足则创建独立 generation 或延迟消费。不要修改旧 draw batch 已捕获的 `Material`/binding/LOD 数据；CPU 读取与并发录制需要独立 immutable per-frame 数据或安全点。只在验证当前引擎的 FrameBegin/Seal、Worker、提交顺序后启用 in-place texture write；将验证结论与具体调用链写 progress。相同物理纹理在同一帧不能先服务新版本再服务旧版本。跨 frame/device lifecycle 取消未提交 upload 的 token/refs 也要正确释放。

每帧合并临近 dirty rect（可按 block 合并，设定最大浪费比，例如合并面积≤两者总和的1.5倍；参数用数据验证）；分离 height/weight；当覆盖面积或 rect 数导致 region overhead 大于全量上传时，允许在同 texture 上做一次全图 upload（不用重新创建资源），统计 fallback。长稀疏 stroke 不强制 merge 为巨型 AABB。

### 3. LOD 增量：不可只更新 min/max 或 max(child.error)

当前 `BuildNode` 在每级对节点的所有原始样本计算 min/max 和相对本节点 coarse triangle 的误差，再 max(children error)；根节点重新扫描整图会抵消局部编辑收益。保持原选择算法与 conservative error 语义，构造拓扑只在 layout 改变时执行。

推荐实现：在 `TerrainLodData` 对每个非叶节点维护其16×16 coarse cell residual max cache（256个 f32/节点；叶节点 lod0 error=0，不分配），加 parent/index 或由固定拓扑推导 affected nodes。初建复用原三角插值公式和双精度计算、`nextafter` 保守舍入。缓存 residual 取各 cell 内闭区间顶点（stride×stride 的 cell 含边界）相对该 cell coarse triangle 误差最大值；相邻 cell 边界重复计算安全。每次 height dirty：

1. 找到所有相交叶节点（闭区间样本覆盖；共享边界两侧都处理），重算受影响叶 min/max；叶误差保持0。
2. 对每级与 dirty 样本相交的节点，确定受影响 coarse cell。若 dirty 是 coarse-grid 顶点，它是相邻 cell 三角形控制点，会影响这些 cell 内所有样本误差，必须重算整个相关 cell（不能只算 changed sample）。对非 coarse 顶点仅重算包含它的 cell；边界包含相邻 cell。实际 dirty block 可以保守扩大集合。
3. 重算各受影响 cell residual，节点 own error = max(256 cache)，节点最终 error = max(own, children error)；min/max 从 children 聚合。按 leaf→root 更新。负高度/峰值下降也必须正确收缩旧 extrema，不能只 max 新值。多 root、矩形地形、边界均覆盖。
4. 保持 frame-private 或 immutable LOD state。CPU 版 target snapshot 可直接读全部高度，M5 preview 需要 renderer 侧 working-height mirror（或同一安全点的不可变 height view）以重算 cell 的未修改样本；不直接读 Editor working。缓存初始化内存量记录（默认1025非叶约1365个，每个256 f32约1.33 MiB，加 metadata），避免按帧复制整份缓存；只在当前安全点改 renderer-owned 派生数据，异步录制只捕获已冻结的 patch selection/必要常量。

如果缓存实现暂时无法达到严格等价，先用 exact dirty-node full rescan 作为可验证 fallback，并记录根扫描耗时；不能标记性能 Gate 通过直到消除普通小笔的全图根扫描或实测满足目标且用户认可。独立测试 `BuildTerrainLod` vs incremental update，比较各 node min/max/geometric error（允许保守浮点误差但不可低估），并对 camera selection/edge stitching/frustum 做对照。`SceneRenderPreparation` 的 `_terrain_bounds` 使用更新后的全局 min/max（root 聚合），不要每个新 ObjectId 全图 minmax；正式版从可信 change-set 或已构建 bounds 进入 frame input，若 unavailable 保守 fallback。预览 bounds 在 M5 单独处理。

### 4. 资源状态、hash 与诊断

使用 `TerrainContentHash` 与 `TerrainPayloadHash` 的既有不同含义，不用 recipe digest 冒充 `_cpu_hash`。Renderer 当前 `_cpu_hash` 是 serialized payload hash；优化方式是发布时计算/缓存已有 payload hash（或明确延迟为 diagnostics on-demand），不能每帧重 serialize。若状态 API 约定 hash 必须可用，在正式提交边界缓存而非每个 preview。区分 target/recorded/submitted/GPU-complete revision；`_uploaded_revision`、`_ready_revision`、`_recorded_revision` 的语义与原消费者兼容，不能仅在 enqueue 时宣布 GPU ready。RDG 同帧 copy→draw 合法时可记录消费 target，但真正 GPU completion 仍按 fence/status 规则。

## Validation / Acceptance Criteria (Gate M4)

- 同 layout 1025²、2049² 局部 Raise/Paint、Undo/Redo：首建之后普通 brush 无新纹理；高度只 height upload，权重只 weight upload，mask/recipe-only 无纹理 copy。实测 copy bytes/rect counts，读回抽样或 debug readback 验证 GPU height/weights 等于 target（只在测试中同步）。
- LOD 增量与完整 Build 对照：随机及边界 edits、coarse-grid 控制顶点、峰值下降、跨 root、相机远近/阴影；error 不低估，bounds 正确，patch 无裂缝。小 ROI 不全图根扫描。
- 多 view、多个共享 GUID instance、旧 revision→新 revision、缺失 update、reload、快速 commit/undo/redo、多线程渲染 on/off、FrameSlot wrap；DX12 debug layer 无 hazard，资源与 staging 在 fence 后释放，旧版本 fallback 不混合。记录真实队列/命令顺序证据。
- 仅首次/结构变化/明确 fallback 全量构建，局部提交减少上传/LOD/Hash 时间；无 per-edit sync flush。保持当前正式资产结果与渲染状态 API。
- 受影响目标编译及测试，记录 Trace，M4 PASSED 后进入 M5。
