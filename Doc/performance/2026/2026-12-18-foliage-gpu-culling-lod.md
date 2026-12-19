# 植被 GPU-Driven 剔除、历史 HZB 与多级 LOD

> Performance Engineering Note — M3 Foliage GPU-Driven / Multi-LOD
>
> 本文对应 `Doc/exec-plans/completed/foliage-rendering-m2-m3-execplan.md` 的 M3.1–M3.4。代码已完成编译、无头 smoke 测试和 GPU 回读验证；**未执行帧时间 benchmark**。文中 GPU 实例计数为无头测试实际回读值，CPU/GPU 耗时收益为静态分析/理论推导，尚未实测。

| 项目 | 内容 |
| --- | --- |
| 日期 | 2026-12-18 |
| 分类 | Rendering / GPU-Driven / Compute Culling / Visibility |
| 核心思想 | 用 Compute 做逐实例可见性与 LOD 决策，只写 4B 索引；用历史 HZB 复用上一帧深度；CPU 保留粗粒度 Chunk 剪枝 |
| 证据等级 | GPU 回读计数、渲染像素与 D3D12 Debug Layer 为实测；帧时间/带宽收益为理论上限，未实测 |
| 状态 | 已实现，Debug 构建与无头测试通过 |

## 1. 问题与背景（Problem）

M1/M2 的植被路径是 CPU Chunk 粗筛 + 每 Chunk `DrawIndexedInstanced`：

- `FoliageComponent` 把 `FoliageInstanceData`（32B：位置、旋转/种子、缩放、Tint）按固定大小 Chunk 存储；
- `FoliageRenderer::PrepareView` 在 CPU 上遍历 Chunk 包围盒，做相机距离、视锥和阴影距离剪枝，然后为每个可见 Chunk 提交一次 instanced draw；
- 对单个 Chunk 内的每个实例，CPU 不判断它是否在视锥内、是否被遮挡、是否应该切换到更低 LOD。

这种路径在几千株植被时简单有效，但在 100,000 株及以上规模时有三个上限：

1. 可见性粒度只到 Chunk。Chunk 内部分实例已经离开视锥或位于遮挡物后，仍会进入顶点着色器。
2. 距离/屏幕占比级别不会逐实例切换 LOD；要实现多级 LOD 若放在 CPU，需要每帧遍历全部实例，产生明显 CPU 提交和缓存压力。
3. 随着 Chunk 数和图层数增长，CPU 端逐 Chunk 绑定、提交 draw 的成本线性增长；阴影视图还要再走一遍。

M3 的目标不是把 Chunk 剔除推倒重来，而是在其之上增加一条 GPU 路径：CPU 仍然过滤大范围不可能可见的 Chunk，GPU 对剩余候选实例做逐实例视锥、距离、历史 HZB 遮挡与 LOD 选择，并输出紧凑索引供间接绘制消费。

## 2. 根因与分析过程（Root Cause）

### 2.1 可见性过滤粒度与数据搬运成本

M1 的 CPU 粗筛只回答“这个 Chunk 是否与相机视野相交”。当 Chunk 尺寸为 32 m、包含上千株实例时，Chunk 与视锥相交不代表每个实例都可见；被远方高墙遮挡的实例也会全部进入顶点阶段。若直接在 Compute 中把每实例完整 `FoliageInstanceData` 写出，每实例需要写回 32B；对 100k 实例就是 3.2 MB 的额外 GPU 写入与后续读取。

因此需要把“判决”和“渲染数据读取”解耦：

```text
FoliageInstanceData (32B, 静态)
        │
        ▼ Compute FoliageCull
  per-instance visibility / LOD / HZB
        │
        ├──► 只写 4B 可见索引 _FoliageVisibleIndices
        └──► 原子累加每桶参数计数 _FoliageBatchArgs
                    │
                    ▼ ExecuteIndirect
        FOLIAGE_INDIRECT 顶点着色器：
        visible_index = _FoliageVisibleIndices[bucket_base + instance_id]
        instance      = _FoliageInstances[visible_index]
```

### 2.2 HZB 极性与时序

`Renderer` 把 `HZBPass` 放在 `kAfterGbuffer`（事件 200），而主视图 foliage 的 GBuffer 阶段在事件 182。也就是说，本帧 GBuffer 录制时本帧 HZB 还没有生成；主视图不可能直接消费本帧 HZB，除非额外插入一遍全场景深度 Pre-pass。

同时现存 `hzb.hlsl` 有两个需要一起处理的事实：

1. 2x2 降采样偏移表中的 `kOffset[2]` 误写为 `(0,0)`，与 `kOffset[0]` 重复，漏读右下/左下像素；正确应为 `(0,1)`。
2. Reversed-Z 下深度 1 为近平面、0 为远平面。遮挡剔除需要保守使用区域内**最远深度**（最小值）判断“被遮挡物体是否完全在遮挡物之后”；但 SSR 等消费者仍需要最近/最远 min-max 信息。

最终采用 `RGFloat`（实际存储 `float2`）的 min-max HZB：在 `_REVERSED_Z` 下 `.x` 保存最近深度（`max`），`.y` 保存最远深度（`min`），并修正偏移表。SSR 继续使用 min-max HZB；foliage 采样 `.y` 作为保守远深度，仅当包围盒最近点深度仍小于该值减 bias 时才剔除。这样既修复现有消费者，也无需为 foliage 新建另一张单通道 HZB。

跨帧生命周期是第二个问题：上一帧 HZB 必须在本帧 FoliageGBuffer 读取前仍然存在，而本帧 HZBPass 又会覆盖同一张纹理。于是 `Renderer` 为每个 `view_id` 维护一张持久 `RendererHZBHistory_<view_id>` 纹理，作为外部资源导入当帧 RenderGraph：

- 只允许连续帧、尺寸相同、相机连续时复用历史；
- 首帧、切换视野/相机 cut、尺寸变化、关闭 HIZ 时 `_hzb_history_valid=false`，自动降级为只做视锥+距离剔除；
- FoliageGBuffer 阶段读取历史 HZB，HZBPass 在之后覆盖它，形成天然的双缓冲式“本帧写、下帧读”时序。

### 2.3 D3D12 间接参数与 `SV_InstanceID`

D3D12 的 `D3D12_DRAW_INDEXED_ARGUMENTS` 是 20B（5 个 u32）。Compute 要原子累加每桶实例数，需要可写入的 atomic 目标。如果只把它当作不透明 20B 结构，Shader 无法方便地 `InterlockedAdd` 其中计数字段；或者要加独立计数 Pass，增加一次全局遍历。

这里把参数缓冲区按 `RWStructuredBuffer<uint>` 暴露，每桶 5 个 u32，与 D3D12 的 20B 记录逐字节一致：`[0]=IndexCountPerInstance, [1]=InstanceCount, [2]=StartIndexLocation, [3]=BaseVertexLocation, [4]=StartInstanceLocation`。`FoliagePrepare` 只重置计数，`FoliageCull` 直接对 `base + 1` 执行 `InterlockedAdd` 获得紧凑槽位。`CommandBuffer::DrawIndexedIndirect` / `D3DContext::ExecuteIndirect` 暴露了 `max_command_count` 与可选 `count_buffer`，同时保留单命令调用者兼容路径。

另一个容易踩坑的 D3D12 语义是：`SV_InstanceID` 从 0 开始，不包含 `StartInstanceLocation`。如果按 OpenGL/Vulkan 的 base instance 直觉写 shader，会导致读取 `_FoliageVisibleIndices` 时偏移错位。本实现将每桶预留切片起点 `bucket._visible_offset` 同时写入 per-object cbuffer 的 `_ObjectID`，shader 用 `_FoliageVisibleIndices[_ObjectID + SV_InstanceID]` 访问；`StartInstanceLocation` 仅作为兼容/预留字段写入参数，不依赖它影响 `SV_InstanceID`。

### 2.4 静态实例缓冲的跨帧 Upload 生命周期（实现期发现）

调试 GPU smoke 时观察到 D3D12 Debug Layer 在第 7 帧左右崩溃于 `D3DCommandBuffer::ApplyBufferVersion` 的 `CopyBufferRegion`。根因不是 cull shader，而是静态数据的上传生命周期：

- 100k 实例的 GPU 缓冲在 PrepareResources（frontend upload phase）中第一次 `GPUBuffer::SetData`；
- 前端 upload 会为这一帧分配 transient upload page，并把 `BufferDataVersion._upload` 指向该 page；
- 该版本被 `GPUBuffer` 作为 `_current_data_version` 保留，后续每帧 CommandBuffer 录制仍需要 `EnsureBufferVersion`，从旧 page 再复制到 GPU buffer；
- `FrameResourceManager` 在复用 frame slot 时 `UploadBuffer::Reset()`：小 page 重置复用，大 page（本例 3.2MB > 2MB）经过 retire 周期后被释放；
- 第 7 帧恰好轮到同一 slot 的大 page 释放，下一帧录制再拷贝旧 page 指针便触发 Debug Layer 侧访问违规。

修复方式是把跨帧复用、内容不随帧变化的实例缓冲上传改为 `GPUBuffer::SetPersistentData`：持久 upload owner 随 buffer 生命周期存活，CommandBuffer 的版本快照可以安全地跨帧使用。动态的 cull items / bucket descriptors 每帧重建，仍走普通版本上传；`FoliageVisibleIndices` / `BatchArgs` 由 Compute 直接写入，不经过 CPU upload。

## 3. 优化方案（Solution）

### 3.1 数据与接口

| 组件 | 内容 | 规模示例（100k / 3 LOD 桶） |
| --- | --- | --- |
| `_FoliageInstances` | `FoliageInstanceData` 32B，持久 SRV | 100000 × 32B = 3.2 MB |
| `_FoliageCullItems` | `FoliageCullItem` 48B，每可见候选 Chunk 一项 | 10 项 = 480B |
| `_FoliageBuckets` | `FoliageGpuBucketDesc` 32B，每 `(layer, lod)` 一项 | 3 项 = 96B |
| `_FoliageBatchArgs` | 每桶 5×u32 = 20B，兼容 `D3D12_DRAW_INDEXED_ARGUMENTS` | 3 × 20B = 60B |
| `_FoliageVisibleIndices` | 4B `uint`，每桶预留 `candidate_instances` 切片 | 100000 × 3 × 4B = 1.2 MB 预留；实际写 92134 项 |
| `_FoliageCullStats` | 8×u32，计数 / 测试回读 | 32B |

`FoliageRenderer` 每帧仍保留 CPU `PrepareView` 的粗筛统计（`_total_chunks/_visible_chunks/_visible_instances`），同时为 GPU 路径生成 `FoliageCullItem`（Chunk 在可见实例数组中的区间、候选实例数、首个桶索引、LOD 数、剔除半径/淡出参数）和桶描述（Mesh/材质/索引数量、LOD 选择阈值、可见索引切片偏移）。主视图按每层 LOD 数量循环，把同一层的 LOD0..N 描述放入一个 `FoliageGpuBucketDesc` 数组；阴影视图强制只取 LOD0 且 `_cast_shadow=true` 的桶。

### 3.2 Compute 剔除流程

`foliage_cull.hlsl` 包含两个 kernel：

1. `FoliagePrepare`：1 个线程组，初始化 `_FoliageCullStats`，为每个桶写参数初值（IndexCount、InstanceCount=0、StartIndex=0、BaseVertex=0、StartInstance=预留可见切片偏移）。
2. `FoliageCull`：每候选 Chunk 一个线程组（64 线程）。组内先读取 `FoliageCullItem`，按每线程步长 64 遍历该 Chunk 的实例：
   - 读取 32B `FoliageInstanceData`，用 Chunk 局部包围球中心/半径和实例缩放、世界矩阵计算世界空间球；
   - 6 平面视锥测试；阴影视图对近平面放宽（Directional Shadow 允许视锥后方长影）；
   - 相机距离剔除（`_cull_distance`）；
   - 若历史 HZB 可用且非阴影视图，则用上一帧 VP 将包围球 8 角点投到上一帧 HZB，取屏幕矩形并选择合适 mip，采样 4 角 `.y` 最远深度做保守遮挡测试；
   - 若主视图且多层 LOD，则计算屏幕相对半径，与 `FoliageGpuBucketDesc._screen_transition`/`_max_distance` 比较，结合 `inst._packed_rot_seed` 的 seed 抖动选择 LOD（避免整块同时切换造成闪烁）；
   - 通过后对目标桶的 `_FoliageBatchArgs[base + 1]` 做 `InterlockedAdd` 获得槽位，写 `visible_indices[bucket_visible_offset + slot] = instance_index`，并累加 `_FoliageCullStats._visible_instances`。

CPU 只在候选 Chunk 集合变化时更新 `FoliageCullItem`/`FoliageGpuBucketDesc`；实例缓冲只在 `FoliageComponent::_revision` 变化时重新上传。读取侧材质通过 `GetOrCreateFoliageMaterial(..., indirect=true)` 缓存派生材质，并启用 `FOLIAGE_INSTANCED` + `FOLIAGE_INDIRECT`；`foliage_common.hlsli` 在 `FOLIAGE_INDIRECT` 下用 `_ObjectID + instance_id` 间接读取 `_FoliageInstances`。主视图、MotionVector、Wireframe 与 ShadowCaster 共用同一套参数/索引布局，但阴影视图关闭 HZB、固定 LOD0。

### 3.3 历史 HZB 与多级 LOD 数据

- `Renderer::PrepareViewTargets` 创建/复用 `RendererHZBHistory_<view_id>` 持久纹理（半分辨率 `RGFloat`、完整 mip 链、`_is_random_access=true`），并通过 `RenderGraph::Import` 交给 HZBPass 写、FoliageCullMain 读；`RenderViewContext::_hzb_history_valid` 仅表示“可安全启动历史 HZB”，具体连续性仍由 `FoliageRenderer` 检查相机、投影、分辨率与帧号连续。
- `hzb.hlsl` 使用 `float2` min-max mip 链；修正 2x2 偏移表和 Reversed-Z 分支，并让 `HZBPass` 继续在事件 200 运行。主视图读取的是上一帧内容；当前帧 Foliage 提交之后，HZBPass 再覆盖纹理供下一帧使用，SSR 消费当前帧结果。
- `FoliageLayerDesc::_lods` 最多 4 项 `FoliageLodDesc`（独立 Mesh/Material/Submesh、`_screen_relative_transition`、`_max_distance`、`_cast_shadow`）；旧字段 `_mesh/_material/_submesh_index` 保留为 LOD0 兼容字段，`NormalizeFoliageLayerLods()` 负责双向归一化。`EntitySerializer` 读旧 `.almap` 时无 `_lods` 自动迁移为 LOD0；`FoliagePayload` v2 保存 LOD 数组，仍可读 v1 sidecar。渲染时主视图按屏幕高度占空比抖动切 LOD，阴影视图仅用 LOD0。

## 4. 性能原理（Why It Works）

### 4.1 为什么用 4B 索引间接而不是搬 32B 实例

- Compute 写出每个可见实例只需一次 4B 存储；相比把 `FoliageInstanceData`（32B）重排或复制到渲染缓冲，写出带宽降为 1/8。100k 可见实例时可见索引写入约 0.4 MB；若复制完整实例则是 3.2 MB。
- GPU 顶点着色器仍按实例需要读取原始实例数据一次；但顶点读取有硬件缓存，且只针对实际进入绘制的实例（被剔除的实例完全不进入顶点阶段）。
- 索引间接还使可见列表与实例缓冲解耦：修改/编辑实例缓冲不需要改变可见索引缓冲的布局。

### 4.2 CPU 粗筛 + GPU 细筛的分工

- 先把距离/视锥外的整个 Chunk 留在 CPU 粗筛阶段，避免为远处完全不可见的 Chunk 启动 Compute 线程组；对千万级大地图尤其重要。
- 进入候选集合的 Chunk 再逐实例测试。CPU 只处理 O(Chunk) 级别数据（测试中 10 个可见 Chunk），GPU 处理 O(可见候选实例) 的并行工作。
- 测试场景（100k 实例、chunk_size=16）CPU 粗筛 stats 为 `total_chunks=10, visible_chunks=10, buckets=3`：M1 CPU 路径会提交 10 个 Chunk 批次，而 GPU 路径主视图只提交 3 个 `(layer, lod)` 桶的间接 draw（每个桶一个 `DrawIndexedIndirect`，总提交数从 Chunk 数降为桶数）。阴影视图仍存在，但同样由每层 LOD0 桶收敛。

### 4.3 一次 Prepare + 一次 Cull 的权衡

只要候选实例数为 N、LOD 桶数为 L，可见索引预留 `N × L × 4B` 就能让每个桶拥有独立、固定起点的切片，单次 `FoliageCull` 直接原子写参数就能完成全部桶，无需两遍全局 Count → PrefixSum → Scatter。

- 对 100k 候选、3 LOD 的单层，预留 1.2 MB；对最多 4 LOD 约为 1.6 MB。当前场景和 100k 规模下该内存远小于实例缓冲，且只需一个 Compute 阶段。
- 代价是最坏情况下每个桶都按“全部候选实例”预留容量，实际可见率低（尤其在 HZB 遮挡后）时会浪费分配容量；且同桶多线程原子累加存在竞争。
- 当前用每 Chunk 一个线程组、组内遍历实例；多数实例只做少量算术/一次 mip 采样，未对原子竞争做微优化。未来若桶数/图层数增加到数百，或可见率长期很低，可以升级为两遍 Count/前缀和方案；若需要一次提交多桶，可再考虑把 CommandSignature 改为带 RootConstant 的多 draw 形式（M3 采用每桶独立 `DrawIndexedIndirect(max_command_count=1)`，先规避 `SV_InstanceID`/CommandSignature 复杂度）。

### 4.4 历史 HZB 为什么不插入本帧 Depth Pre-Pass

当前 HZBPass 在 GBuffer 后运行。如果在 FoliageGBuffer 前强制增加一遍全场景 DepthOnly Pre-Pass：

- 会把所有场景几何再绘制一遍（额外顶点/深度带宽和 draw 提交）；
- 需要额外 RDG 同步和资源状态切换。

采用上一帧 HZB 的代价是遮挡信息延迟一帧，且相机 cut/旋转过大时不能使用；此时 fallback 到视锥+距离剔除仍然安全。对静态或缓慢运动相机的草地/森林场景，上一帧 HZB 已经能覆盖绝大多数稳定遮挡，且无需额外几何渲染。测试中在静态相机、高墙遮挡下，HZB 将可见实例从 92,134 降到 21,934，剔除了 70,200 个被墙遮挡的实例（占通过视锥测试实例的 76.2%）。

### 4.5 抖动 LOD 而不是双 LOD 混合

多级 LOD 若在过渡带同时绘制相邻两级，会增加过渡带 overdraw；当前实现采用 seed 抖动阈值：每个实例的切换点偏移 `±10%`，相邻实例错开切换时刻，配合 TAA 在视觉上形成空间抖动，且每个实例每帧只进入一个 LOD 桶。代价是单帧可能出现同一空间区域 LOD0/LOD1 混绘的“散斑”，需要 TAA 收敛；好处是不增加顶点/像素吞吐。

## 5. 工程权衡与正确性（Trade-offs）

- **保守 HZB 包围球**：FoliageCull 按实例最大缩放、Chunk 局部包围半径、世界缩放和 1.35 倍安全系数（再 +0.05）计算世界球；半径大于实际风弯/几何厚度，宁可少剔除也不误剔。风弯动画不直接读取材质/风场数据进 Compute，因此用保守膨胀覆盖最大位移；HZB bias 为 0.002。相机 cut/旋转/分辨率/焦距变化或首帧时自动禁用历史 HZB，避免错误遮挡。
- **HZB min-max 格式**：`RGFloat` 每像素 8B，比单通道多一倍带宽，但保留了 SSR 所需的最近/最远语义，并让 foliage 用 `.y` 做保守远深度判断；mip 链最多 8 级（半分辨率 mip0..7），HZBPass 分两次 dispatch 写入。
- **静态实例缓冲持久上传**：`SetPersistentData` 会在缓冲 revision 变化时保留一个新的持久 upload owner；编辑期高频修改实例应继续依赖 1.5x 容量复用，避免每次都重建 GPU 缓冲。持久 owner 生命周期必须覆盖旧版本在途 CommandBuffer；当前由绑定 snapshot 的 `PinUploadOwner`/CommandBuffer 资源保留路径保证。普通每帧更新（如 cull items/buckets）仍使用 transient 上传，不应误改成 persistent 造成每帧创建 native upload resource。
- **可见索引预留的显存**：当前采用单遍方案，`visible_need = sum(layer.candidate_instances * valid_lod_count)`，100k×3×4B=1.2MB；对 1M 实例×4 LOD 会达到 16MB，仍是可接受上限；但若扩展到大量图层/桶，应改为两遍计数+前缀和以按实际可见数分配。
- **命令提交形态**：采用每桶一次 `DrawIndexedIndirect(max_command_count=1)`，避免自定义 CommandSignature 的 RootConstant/参数布局复杂度；如果未来图层×LOD 桶达到数百，可评估多指令 CommandSignature（RootConstant 携带每桶 base offset）。当前桶数（测试 3、一般几十）下 CPU 循环成本低于多桶 CommandSignature 的维护成本。
- **阴影视图**：Directions 阴影不启用历史 HZB（避免深度不连续/近平面问题），固定使用 LOD0，仅做光源视锥与 `_shadow_cull_distance` 剔除；它复用同一套 Compute 参数与可见索引缓冲，但 `use_hzb=false`。

## 6. 效果与验证（Validation）

### 6.1 测试场景与命令

- `FoliageGpuDrivenSmoke`：320×180 离屏应用；100,000 个草实例（200×500 网格覆盖 x∈[-25,25]、z∈[-4,100]）；相机位于 (0,2,-8)；高墙位于 z=12 遮挡后方；3 级 LOD 共享同一网格/材质，阈值 0.12/0.04/0；同时验证多 LOD `SceneDocument` 序列化往返和旧 `.almap`（无 `_lods`）自动迁移 LOD0。
- 验证路径：`F:\AiluEngine\TestArtifacts\FoliageM2M3\M3\gpu_driven_run23`、`F:\AiluEngine\TestArtifacts\FoliageM2M3\M3\render_smoke_run5`（Debug 构建，D3D12 Debug Layer 开启）。

### 6.2 实际 GPU 回读数据

| 指标 | 无历史 HZB（toggle off） | 开启历史 HZB |
| --- | ---: | ---: |
| 输入实例 | 100,000 | 100,000 |
| 视锥剔除 | 7,866 | 7,866 |
| 距离剔除 | 0 | 0 |
| 历史 HZB 剔除 | 0 | **70,200** |
| GPU 可见实例 | 92,134 | **21,934** |
| 可见 LOD 分布 LOD0 / LOD1 / LOD2 | 10,104 / 43,118 / 38,912 | —（HZB 断言通过，桶计数总和与 `visible_instances` 一致） |
| GPU 间接桶数 | 3 | 3 |

结论：

- 历史 HZB 使静态相机+高墙场景下最终可见实例从 92,134 降到 21,934，减少 76.19%（70,200 / 92,134）；输入的 70.2% 实例被遮挡剔除。
- 无 HZB 时 LOD0/1/2 均产生非零实例（10,104 / 43,118 / 38,912），证明多 LOD 选择不是只走单一级别。
- 间接参数回读校验：每桶 `IndexCountPerInstance=12`、`StartInstanceLocation == visible_offset`，所有桶实例数之和等于 `visible_instances`；证明 Compute 写入的参数与 ExecuteIndirect 使用的 20B 布局一致。
- `FoliageRenderSmoke`（含阴影、风场、Subsurface、远距搬移）实测 `green_gbuf_pixels=12076`、`nonzero_mv_pixels=10061`、`fade_green_gbuf=300`、`sss_on_green=15612.223` vs `sss_off_green=13974.555`；`FoliageGpuDrivenSmoke` 末尾通过 `SetGpuDrivenEnabled(false)` 切回 M1 CPU chunk instanced 路径并断言可见实例数仍大于 0。
- 两份测试的 `D3D12Validation.json` 均为 `completed=true, errors=0`（`FoliageGpuDrivenSmoke`: `frames=15`，`FoliageRenderSmoke`: `frames=15`）。

### 6.3 尚未验证的性能指标

- 本次没有在 Release/Profile 构建下采集 CPU `PrepareView`/RenderGraph 录制耗时、GPU Pass 时间或 DrawCall/Triangle 时间线；上述收益是**实例计数与路径结构证据**，不能表述为帧率或帧时间已提升。
- 需要后续按 M3.4 计划在统一 GPU/分辨率/场景条件下对比 M1 CPU Chunk 与 M3 GPU-Driven 的 CPU 提交耗时、GPU 时间、draw call 数和带宽；当前仅静态判断提交数从可见 Chunk 数（10）收敛到桶数（3），以及顶点阶段只处理可见实例。

## 7. 可迁移经验（Transferable Lessons）

1. **粗筛/细筛分层要考虑数据规模与粒度**：CPU 适合处理 Chunk/对象级粗筛，GPU Compute 适合处理实例级密集判决；不要为了“全 GPU”把明显不可见的大块数据送进 Compute，也不要用 CPU 逐实例循环拖慢提交线程。
2. **间接渲染数据的最小写回量**：GPU 可见性阶段只写索引（4B），保留原始实例缓冲只读，通常比复制/重排完整实例数据更省带宽、更少破坏缓存局部性。前提是 shader 端能用稳定基址 + `SV_InstanceID` 正确索引，且可见索引缓冲有明确容量/边界。
3. **历史资源是状态机，不是静态纹理**：跨帧 HZB/History 必须同时具备“持久存储”和“连续有效性”两个契约；首帧、cut、resize、disable 时显式失效，渲染图导入只解决资源可见性，不自动保证时间连续性。
4. **静态 GPU 缓冲要明确上传版本生命周期**：在 frontend upload phase 调用 `SetData` 产生的是 frame slot transient page；如果该 `BufferDataVersion` 要跨帧供 CommandBuffer 复用，必须使用 persistent upload owner（`SetPersistentData`）或确保每帧重新发布版本。此类错误在 D3D12 Debug Layer 下常表现为延迟数帧的崩溃，定位时应沿着 `ApplyBufferVersion -> CopyBufferRegion` 的源页面生命周期追查，而不是只怀疑新 shader。
5. **验证要分层且保留可观测数据**：GPU 回读的 `input/frustum/distance/hzb/visible/bucket` 计数、间接参数回读与 D3D12 Validation 报告共同证明“剔除逻辑/参数布局/屏障”正确；仅检查“帧能跑”不足以证明 GPU-driven 路径真的生效，也不足以证明性能目标达成。

## 8. 源码索引（Source Index）

| 文件 | 关键类型/函数 | 作用 |
| --- | --- | --- |
| `Engine/Inc/Render/GfxCommand.h` / `Engine/Src/Render/CommandBuffer.cpp` | `CommandDraw::_indirect_max_command_count`、`DrawIndexedIndirect` | 间接绘制命令字段与捕获/提交接口 |
| `Engine/Src/RHI/DX12/D3DContext.cpp` | `ProcessGpuCommand` 的 `ExecuteIndirect` 路径 | `max_command_count`/`count_buffer` 校验与参数/计数缓冲屏障 |
| `Engine/Inc/Render/Foliage/FoliageRenderer.h` / `Engine/Src/Render/Foliage/FoliageRenderer.cpp` | `FoliageRenderer::PrepareView`、`BuildGpuStageState`、`AddGpuCullPass`、`DrawBatchesIndirect`、`ReadBackViewGpuStats` | CPU 粗筛、GPU 桶描述、Compute pass、间接 draw、回读 |
| `Engine/Res/Shaders/hlsl/Compute/foliage_cull.hlsl` | `FoliagePrepare`、`FoliageCull` | 逐实例视锥/距离/HZB/LOD 判决与紧凑索引/参数写出 |
| `Engine/Inc/Render/ShaderFeatureInterop.h` | `FoliageGpuBucketDesc`、`FoliageCullItem`、`FoliageCullStats` | CPU/GPU 共享布局 |
| `Engine/Res/Shaders/hlsl/foliage_common.hlsli` / `foliage_lit.hlsl` | `DecodeFoliageInstance`、`FOLIAGE_INDIRECT` multi_compile | 顶点/像素着色器间接读取可见索引 |
| `Engine/Res/Shaders/hlsl/Compute/hzb.hlsl` / `Engine/Src/Render/Features/CommonPasses.cpp` | `CalculateHZ`、`kOffset`、`HZBPass` | min-max HZB 金字塔与历史纹理写入 |
| `Engine/Src/Render/Renderer.cpp` / `Engine/Inc/Render/RenderingData.h` | `PrepareViewTargets`、`RendererHzbHistory`、`RenderViewContext::_hzb_history_valid` | 持久历史 HZB 纹理的创建、复用与导入 |
| `Engine/Inc/Scene/Components/FoliageComponents.h` / `Engine/Src/Scene/FoliageComponents.cpp` | `FoliageLodDesc`、`FoliageLayerDesc::_lods`、`NormalizeFoliageLayerLods` | 多级 LOD 数据与兼容归一化 |
| `Engine/Src/Scene/EntitySerializer.cpp` / `Engine/Src/Assets/FoliagePayload.cpp` | `.almap` LOD 读写、旧文档迁移、payload v2 | 多级 LOD 序列化/兼容 |
| `Engine/Src/Render/Buffer.cpp` / `Engine/Src/RHI/DX12/D3DBuffer.cpp` | `GPUBuffer::SetPersistentData`、`ApplyUploadVersion` | 静态实例缓冲跨帧版本生命周期 |
| `Test/FoliageGpuDrivenSmoke.cpp` / `Test/FoliageRenderSmoke.cpp` | GPU 回读断言、HZB/LOD 计数、像素回归 | M3 无头回归验证 |
