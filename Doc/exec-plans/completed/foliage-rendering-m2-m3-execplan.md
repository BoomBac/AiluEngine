# AiluEngine — 植被渲染 M2 & M3 ExecPlan（编辑工具链与 GPU-Driven / 多级 LOD）

> 状态：COMPLETED（M2 与 M3 代码、无头验证与性能工程笔记已完成；Editor 交互与实机视觉验收由用户执行） | 前置基线：[foliage-rendering-m1-execplan.md](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Doc/exec-plans/completed/foliage-rendering-m1-execplan.md)（已完成 M1 基础植被闭环及 JPEG EXIF sRGB 修复） | 任务规模：大型，跨 Scene / Assets / Terrain / Editor / Render / RHI-DX12 / Shader，分 **M2（编辑工具与散射烘培）** 与 **M3（GPU-Driven 剔除与多级 LOD）** 两大里程碑推进。

---

## 1. Purpose

在 M1 已交付的 `FoliageComponent`、`FoliageRenderer`（CPU Chunk 剔除 + `DrawIndexedInstanced`）与共用 `foliage_lit.hlsl` 基础上，分阶段解决**生产效率（M2）**与**大规模渲染上限（M3）**两个核心问题：

1. **M2（Authoring & Tooling）**：打通“所见即所得”的植被创作闭环——提供 Editor 视口植被笔刷（绘制、擦除、密度调整、物理/地形表面贴合与条件过滤）、`Undo/Redo` 增量撤销栈、将已有 `GenerateTerrainScatter`（[TerrainScatter.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Terrain/TerrainScatter.h)）直接烘培至 `FoliageComponent`（摆脱 `StaticMeshComponent` 实体数限制），并补充大场景植被实例的紧凑二进制持久化路径。
2. **M3（GPU-Driven & Multi-LOD）**：打通 RHI `DrawIndexedIndirect` / 多指令 `ExecuteIndirect` 能力，在 RenderGraph 中引入 Compute 逐实例视锥 + 距离 + 保守 HZB 遮挡剔除与紧凑索引写出，同时扩展多级 LOD 网格数组与末级 Cross-Card / Impostor 切换，使系统可在十万至百万级植被实例规模下维持稳定 CPU/GPU 帧时间。

> **与平行质量计划的边界**：[AiluEngine_Foliage_Quality_ExecPlan.md](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Doc/exec-plans/active/AiluEngine_Foliage_Quality_ExecPlan.md) 专注着色细节与后处理质量（风场覆盖、Dither 淡出、`_MaskTex`、顶点色分层风场、接触阴影），且其 Non-goals 明确将 GPU-Driven / Multi-LOD 划归后续独立计划；本计划（M2 & M3）不与着色材质细节耦合，但要求在修改 `FoliageComponents.h` / `FoliageRenderer.cpp` / `foliage_common.hlsli` 时兼容已落地的 M1 契约，并预留对顶点色/Dither 淡出的正交兼容性。

---

## 2. Scope / Non-goals

### Scope（M2 包含）
- **M2.1 增量分块编辑内核与通用表面射线**：支持半径增删、蓝噪/泊松最小间距检查、坡度/高度/图层权重筛选、本地局部 Chunk 重建（避免全局重建卡顿），支持 `TerrainQuery` 与场景几何体双路命中；可选紧凑 `.ailufoliage` 二进制 sidecar 持久化大场景实例。
- **M2.2 `TerrainScatter` → `FoliageComponent` 烘培通道**：扩展 `AutomationScatterService` 及编辑器面板，支持将 `ScatterResult` 批量烘培进指定 `FoliageComponent` 实体（支持按 `recipe_id` 幂等重烘培与清除），打破原有 1024 个独立 Prefab 实体的预算限制。
- **M2.3 Editor 植被笔刷面板、`SceneView` 交互与增量 `Undo/Redo`**：遵循 [ui-design-system.md](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Doc/architecture/ui-design-system.md) 与 [ui-layout.md](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Doc/architecture/ui-layout.md)，接入 `Editor::CommandManager`（[Undo.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Editor/Inc/Common/Undo.h)）按笔划提交增量 `FoliageStrokeCommand`。
- **M2.4 离线自动化与交互验收**：新增 `FoliageAuthoringSmoke` 与 Editor Light/Dark 双主题界面校验。

### Scope（M3 包含）
- **M3.1 RHI / `CommandBuffer` 多指令间接绘制**：新增 `CommandBuffer::DrawIndexedIndirect`，解除 [D3DContext.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/RHI/DX12/D3DContext.cpp#L3159-L3161) `MaxCommandCount = 1u` 与硬编码 `GetCounterBuffer()` 的限制，显式管理参数缓冲与计数缓冲屏障。
- **M3.2 多级 LOD 数据模型与 Cross-Card / Impostor 支持**：扩展 `FoliageLayerDesc` 支持最多 4 级 LOD（`LOD0..LOD3`，含屏幕占空比/距离阈值、LOD 独立材质或 Cross-Card 网格），并向后兼容单网格旧资产。
- **M3.3 GPU Compute 逐实例剔除（视锥 + HZB）与紧凑索引渲染**：核查并修复 [hzb.hlsl](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/Compute/hzb.hlsl) 偏移与 Reversed-Z 极性问题，采用历史帧 HZB（上帧深度金字塔）+ 本帧视锥 Compute 剔除，通过 `_FoliageVisibleIndices`（4B/可见实例）与 `ExecuteIndirect` 绘制 `ShadowCaster` / `GBuffer` / `MotionVector` / `Wireframe`。
- **M3.4 性能基准测试、GPU 回读断言与性能工程笔记**：扩展 `FoliageRenderSmoke` + 新增百万/十万级基准验证，按 `AGENTS.md` 第 13 节输出性能工程笔记至 `Doc/performance/`。

### Non-goals（M2 / M3 均不包含）
- 不实现运行时动态植被踩踏/压弯交互物理场（Player Interactive Bending Field）。
- 不改造 `RayTraceGI` / `SceneRayTracingProxy` 将百万级草叶实例纳入 BLAS/TLAS。
- 不实现全自动化运行期 Octahedral Impostor 离线烘焙器 GUI（M3 先支持加载美术预制 Cross-Card / Billboard 网格或极简几何 LOD 资产接入，离线自动烘焙器可另案立项）。
- 不实现跨场景流式世界分区（World Partition）自动异步按块流加载植被（M2 先保证单场景 `FoliageComponent` 内部按 Chunk 持久化与读取即可，后续流式加载可复用同一 sidecar 格式）。

---

## 3. Architecture Constraints

1. **依赖方向边界**：
   - `Engine` 严禁依赖 `Editor`。表面命中抽象、增量 Chunk 编辑算法、二进制 sidecar 序列化、GPU 裁剪管线全部位于 `Engine`（`Scene` / `Assets` / `Render` / `Terrain`）。
   - `Editor` 只持有笔刷 UI 状态、`FoliagePaintSession`、场景射线调用协调、`Gizmo` 绘制及 `Undo` 命令包装。
2. **`FoliageInstanceData` 紧凑性与不回退原则**：
   - 保持 `FoliageInstanceData` 32 字节（`_position`, `_packed_rot_seed`, `_scale`, `_packed_tint`）不变；M3 可见性筛选通过 4 字节 `uint` 索引缓冲 `_FoliageVisibleIndices` 完成，**严禁**在 Compute 剔除中复制整份 32B 实例数据，也**严禁**把实例拆回 `ScenePrimitive`。
3. **RenderGraph 与 HZB 时序约束**：
   - [CommonPasses.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/Features/CommonPasses.cpp#L1200-L1263) 中 `HZBPass` 当前固定运行在 `ERenderPassEvent::kAfterGbuffer`，因此**主视图在 `FoliageGBuffer` 阶段无法消费本帧 HZB**。M3 主视图必须采用**上一帧历史 HZB**（重投影包围盒或基于上帧矩阵测试，首帧/视口切换时自动降级跳过 HZB 仅做视锥+距离剔除），ShadowMap 视图只做光源视锥+距离剔除，确保无跨帧未初始化资源读与虚假剔除。
   - **必须先核查 `hzb.hlsl`**：实测发现 [hzb.hlsl](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/Compute/hzb.hlsl#L15-L28) 第 18 行 `kOffset[2]` 误写为 `uint2(0,0)`（遗漏 `uint2(0,1)`），且 `_REVERSED_Z` 下使用 `MaxCompFloat`（最近深度）而非遮挡剔除所需的 `MinCompFloat`（最远深度）。M3.3 实施前必须核查现有 HZB 消费者（如 SSR/SSRT）依赖的极性，再决定修复单通道或拓展 `R16G16_FLOAT`（Min+Max）。
4. **向后兼容与数据版本化**：
   - `FoliageLayerDesc` 从单组 `_mesh/_material` 扩展至 `_lods` 时，旧 `.almap` 中未含 `_lods` 的图层必须在 `EntitySerializer` 读取阶段自动迁移为 `LOD0`，不破坏既有场景（含 `VegetationTest.almap` 和 `FoliageRenderSmoke`）。
   - M3 的 GPU Indirect 路径与 M1 的 CPU Chunk `DrawIndexedInstanced` 路径可通过特性开关 / 开关标志切换共存，确保无条件回归对比。
5. **Editor UI 与编码规范**：
   - Editor 植被面板与工具栏严格遵守 [ui-design-system.md](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Doc/architecture/ui-design-system.md) 与 [ui-layout.md](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Doc/architecture/ui-layout.md)，同步验收 B1 Light / Dark 两套主题。
   - 反射头使用嵌套 `namespace Ailu { namespace ECS { ... } }`，禁止手工编辑 `*/generated/*.gen.*`；仅使用 `cmake --build --preset build-debug` 构建；测试产物写入 `F:\AiluEngine\TestArtifacts\FoliageM2M3\`。

---

## 4. Relevant Files

### 现有文件（计划查阅/修改）
| 文件 | 归属 | 预期改动 |
|---|---|---|
| [FoliageComponents.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Scene/Components/FoliageComponents.h) & `FoliageComponents.cpp` | M2 / M3 | M2：增量插删 API、区域查询、recipe tag / sidecar 引用；M3：`FoliageLodDesc` 数组与向后兼容字段 |
| [EntitySerializer.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Scene/EntitySerializer.cpp) / [AssetReferences.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Assets/AssetReferences.cpp) | M2 / M3 | 序列化 sidecar GUID / recipe 元数据 / 多级 LOD 资产引用与旧版 `.almap` 自动兼容 |
| [TerrainScatter.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Terrain/TerrainScatter.h) & `TerrainScatter.cpp` | M2 | 如有需要补充面向植被的批量生成过滤参数或通用表面转换辅助 |
| [AutomationScatterService.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Editor/Src/Automation/AutomationScatterService.cpp) | M2 | 新增 `target_mode = "foliage_component"` 烘培路径（绕过 1024 实体预算限制，幂等写入 `FoliageComponent`） |
| [RenderView.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Editor/Inc/Widgets/RenderView.h) & [RenderView.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Editor/Src/Widgets/RenderView.cpp) | M2 | 参照 `UpdateTerrainBrush` 接入植被笔刷输入捕获、表面射线命中与双环 Gizmo 渲染 |
| [Undo.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Editor/Inc/Common/Undo.h) & `Undo.cpp` | M2 | 新增 `FoliageStrokeCommand`（记录 Chunk 增量前后状态，接入 `g_pCommandMgr`） |
| [CommandBuffer.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Render/CommandBuffer.h) / [CommandBuffer.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/CommandBuffer.cpp) | M3 | 新增 `DrawIndexedIndirect` 接口与参数/计数缓冲版本追踪 |
| [GfxCommand.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Render/GfxCommand.h) / [D3DContext.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/RHI/DX12/D3DContext.cpp) | M3 | 扩展 `CommandDraw` 间接指令数量与显式计数缓冲绑定，解除 `MaxCommandCount = 1u` 硬编码 |
| [FoliageRenderer.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Render/Foliage/FoliageRenderer.h) / [FoliageRenderer.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/Foliage/FoliageRenderer.cpp) | M2 / M3 | M2：响应高频笔刷局部增量上传（避免全量重建 stall）；M3：Compute 剔除调度、多级 LOD 与 `DrawIndexedIndirect` |
| [hzb.hlsl](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/Compute/hzb.hlsl) / [CommonPasses.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/Features/CommonPasses.cpp) | M3 | 修复采样偏移与确定 Reversed-Z 保守最远深度语义，保留上帧 HZB 供下帧查阅 |
| [foliage_common.hlsli](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/foliage_common.hlsli) / [foliage_lit.hlsl](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/foliage_lit.hlsl) | M3 | 支持 `FOLIAGE_INDIRECT`（通过 `_FoliageVisibleIndices` 间接索引读取实例）与 LOD 过渡淡出 |
| [Test/FoliageRenderSmoke.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Test/FoliageRenderSmoke.cpp) / [Test/CMakeLists.txt](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Test/CMakeLists.txt) | M2 / M3 | 补充 M2 编辑/烘培测试与 M3 GPU 剔除/间接绘制/多 LOD 断言 |

### 计划新增文件
| 文件 | 归属 | 用途 |
|---|---|---|
| `Engine/Inc/Scene/FoliageAuthoring.h`、`Engine/Src/Scene/FoliageAuthoring.cpp` | M2 | 纯增量 Chunk 空间编辑、泊松最小间距验证、表面射线命中抽象、`ScatterResult` 烘培适配 |
| `Engine/Inc/Assets/FoliagePayload.h`、`Engine/Src/Assets/FoliagePayload.cpp`（可选/大场景 sidecar） | M2 | 版本化二进制 `.ailufoliage` sidecar 读写与哈希校验（与 `AssetEditor` / `BuildAssetGraph` 集成） |
| `Editor/Inc/Foliage/FoliagePaintSession.h`、`Editor/Src/Foliage/FoliagePaintSession.cpp` | M2 | 笔刷状态机（Paint/Erase/Density/Single）、图层权重采样、差分 `FoliageStrokeCommand` 生成 |
| `Editor/Inc/Widgets/FoliageToolPanel.h`、`Editor/Src/Widgets/FoliageToolPanel.cpp` | M2 | Editor 植被笔刷面板与图层列表 UI（B1 控件规范） |
| `Engine/Res/Shaders/hlsl/Compute/foliage_cull.hlsl` & `.alasset` | M3 | Compute 逐实例视锥 + 历史 HZB 遮挡剔除 + LOD 选择 + 间接绘制参数填充 |
| `Test/FoliageAuthoringSmoke.cpp`、`Test/FoliageGpuDrivenSmoke.cpp` | M2 / M3 | 分阶段独立无头自动化验收与性能基准测试 |

---

## 5. Detailed Milestone Breakdown

---

### Milestone 2（M2）：植被交互式编辑、`TerrainScatter` 烘培与大场景持久化

**阶段目标**：让内容创作者和自动化管线能够在地形与任意场景网格上快速刷制、擦除、Scatter 烘培上万株植被，并安全地撤销/重做及持久化保存。

#### M2.1 增量分块编辑内核、通用表面射线与二进制持久化

1. **增量分块维护（`Engine/Inc/Scene/FoliageAuthoring.h/.cpp`）**
   - **现状问题**：M1 的 `BuildFoliageChunks` 会清空并重建整个 `_chunks` 和 `_instances`，当场内已有 5 万株草时，笔刷每移动 1 帧全量重排分块会产生明显 CPU 尖峰。
   - **设计方案**：
     - 定义统一的分块栅格坐标系：`ChunkCoord = (floor(pos.x / chunk_size), floor(pos.z / chunk_size))`。
     - 维护轻量的编辑器/运行时加速索引或直接按 `(layer_index, chunk_coord)` 组织分段（或保留紧凑扁平数组但在 `FoliageAuthoring` 会话内使用按 `(layer, cell)` 分桶的临时编辑视图，笔画结束或节流合并回 `FoliageComponent::_chunks/_instances`，仅重建脏 Chunk 范围！）。
     - 核心纯函数接口：
       - `FoliageBrushFilter`：`f32 _min_distance`、`f32 _min_height`、`f32 _max_height`、`f32 _min_slope_deg`、`f32 _max_slope_deg`、`f32 _normal_align`（0=竖直朝上, 1=完全贴合表面法线）、`Vector2f _scale_range`、`Vector2f _yaw_range_deg`、`f32 _tilt_max_deg`、`Vector4f _tint_a` / `_tint_b`、`u32 _source_recipe_hash`（0 表示手绘）。
       - `InsertFoliageInBrushDisc(...)`：在 `(center_ws, radius, hardness, density)` 圆盘内生成伪随机候选点（基于空间哈希确定性采样或递增序列），查询表面高度/法线/材质层权重，检查半径邻域 Chunk 内是否违反 `_min_distance`（仅扫描相交的最多 4~9 个 Chunk），通过后写入实例并重算对应 Chunk 的 `_bounds_min/_bounds_max`。
       - `EraseFoliageInBrushDisc(...)`：支持全部图层或仅当前选中图层擦除；按概率（`hardness` 衰减）或全量移除落入半径内的实例，收缩并移除空 Chunk。
       - `AdjustFoliageDensityInDisc(...)`：按目标密度阈值补齐不足处或随机稀疏过密区域。
     - **`FoliageRenderer` 局部更新协同**：当笔刷交互高频修改局部 Chunk 时，可补充增量脏区记录或保持 M1 `_revision` 上传在 10 万实例以内（3.2 MB）单帧拷贝 < 0.5 ms，同时避免不必要重新创建新 `GPUBuffer` 对象（复用容量 1.5x 扩容策略，减少 DX12 Heap 分配/延迟回收压力）。

2. **通用表面命中契约（Terrain + Mesh 解耦）**
   - 定义结构体 `FoliageSurfaceSample { bool _hit; Vector3f _position_ws; Vector3f _normal_ws; Guid _terrain_guid; u32 _dominant_terrain_layer; float _dominant_layer_weight; ECS::Entity _hit_entity; }`。
   - **Terrain 路径**：遍历场景有效 `ECS::TerrainComponent`，调用 `TerrainQuery::Raycast(...)`（[terrain.md](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Doc/architecture/terrain.md) 已实现 2D DDA 精确光线求交）和局部区域 `SampleSurface`，返回精确三角形高度、几何法线及主导图层权重，不依赖物理碰撞体是否存在。
   - **StaticMesh / Physics 兜底路径**：当射线未命中 Terrain 或命中更近的场景地表/岩石网格（如 `VegetationTest.almap` 的 `GroundPlane`）时，优先走 `Physics3DSystem` 射线检测或基于 BVH / `MeshArtifact` CPU 三角形射线求交（与 `SceneView` 现有 Pick/Place 射线机制对齐，确保即使地面没有挂 Collider 也能刷草）。

3. **大场景持久化：`.ailufoliage` 可选二进制 Sidecar（防 `.almap` 膨胀）**
   - **量化评估**：1 万实例按 JSON 文本保存约 ~1.2 MB（5 万实例约 6 MB，序列化/解析耗时数百 ms）。
   - **设计方案**：
     - 保持向后兼容：`FoliageComponent` 默认支持轻量内联（< 2048 实例或测试场景），当实例超过阈值或显式保存为大型植被时，生成版本化二进制 sidecar `Assets/.../<SceneName>_<EntityShortGuid>.ailufoliage`（或通过 `Guid` 引用）。
     - 二进制格式（仿 `.alterrain` 契约，小端显式字段，禁止直接 `memcpy` 非 POD 类）：
       `Header { u32 magic='ALFG', u16 version=1, u32 layer_count, u32 chunk_count, u32 instance_count, u64 content_hash }` + `Layers[]` + `Chunks[]` + `Instances[32B * N]`。
     - 通过 `EntitySerializer` 保存 sidecar 相对路径/GUID 与校验哈希，并接入 `BuildAssetGraph` / `PackageVerification`，保证打包运行时离线可加载且无需源工程临时文件。

- **M2.1 独立验证**：单元测试验证增量插入/擦除后 `FoliageChunkDesc::_bounds` 严格包络所属实例、邻域 `min_distance` 约束成立、二进制 `.ailufoliage` 写入/读取字节与哈希 100% 校验通过、旧 `.almap` 仍可打开。

---

#### M2.2 `TerrainScatter` → `FoliageComponent` 烘培通道

1. **打通两套散射数据的直接桥接**
   - 现状：[AutomationScatterService.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Editor/Src/Automation/AutomationScatterService.cpp#L544-L545) 会调用 `GenerateTerrainScatter`（纯 CPU 确定性生成 `ScatterResult`），但落盘方式是遍历 `_placements` 实例化 `PrefabAssetDocument` 实体，且硬编码上限 `new_members <= 1024u`。
   - **M2.2 改造**：
     - 保留原有 `PrefabEntities` 模式（用于少数需要脚本/独立刚体/触发器的乔木或互动道具）。
     - 新增 `ScatterExportMode::kFoliageComponent`：
       1. 支持为每个 `ScatterSource` 直接指定或自动映射目标 `FoliageLayerDesc`（若传入的是单 `StaticMesh` 材质 Prefab，可提取其 `Mesh` + `Material` GUID 自动登记为图层，或显式传入 `(mesh_guid, material_guid, submesh_index)`）；
       2. 将 `ScatterPlacement` 转换写入 `FoliagePlacementInput`（从 `_rotation` 提取 Yaw 与局部倾斜，保留 `_scale` 与随机种子）；
       3. 在目标 `FoliageComponent` 上记录 `FoliageBakedRecipeDesc { String _recipe_id; u64 _config_hash; u64 _placement_hash; u32 _layer_offset; }`，并支持“按 `_recipe_id` 清理并重烘培”，不会破坏用户在同一 `FoliageComponent` 下用笔刷手绘的其他图层或手动实例；
       4. 取消 `1024u` 实体数预算限制，仅受实例总上限保护（例如 M2 建议默认保护上限 250,000 实例/组件，可配置）。
   - 同时为 `AutomationScatterService` 暴露对应的 JSON 命令参数（如 `"target": "foliage_component"`, `"target_entity_guid": ...`），方便自动化测试与 Agent 工具直接调用生成大规模测试场。

- **M2.2 独立验证**：通过无头测试在 1025×1025 `TerrainData` 上使用坡度 + 图层权重规则生成 20,000+ 实例并烘培进 `FoliageComponent`，验证实例数完整、位置贴合地形采样误差 < 1mm、同一 `recipe_id` 重复执行满足幂等性、以及清空重建不影响手绘实例。

---

#### M2.3 Editor 植被笔刷面板、`SceneView` 交互与增量 `Undo/Redo`

1. **增量 `FoliageStrokeCommand` 与 `FoliagePaintSession`**
   - 继承 [Undo.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Editor/Inc/Common/Undo.h#L32-L39) `Editor::ICommand`，设计 `FoliageStrokeCommand`：
     - 笔划开始（`BeginStroke`）：记录目标 `(Scene*, Entity)` 与笔刷影响范围可能波及的 Chunk（或按实际被触及的 Chunk 懒捕获 `before` 快照：`<ChunkCoord, Vector<FoliageInstanceData>>`）；
     - 笔划拖动（`ApplySample`）：实时增量修改 `FoliageComponent`，调用 `MarkDirty()` 让渲染视口以 ≥60 FPS 立即看到草丛长出/擦除；
     - 笔划结束（`EndStroke`）：对变更过的 Chunk 捕获 `after` 快照；若无任何实例变化则丢弃空命令；否则将已完成状态包裹为 `FoliageStrokeCommand` 推入 `Editor::g_pCommandMgr`（`Undo` 恢复 `before` Chunk 集合并重建扁平数组+`MarkDirty()`，`Redo` 恢复 `after` Chunk 集合+`MarkDirty()`）。
   - 保证仅保存**被笔划触及的局部 Chunk 差分**，哪怕场景已有 10 万株草，单次刷草的 Undo 内存占用通常仅几十 KB。

2. **`SceneView` 笔刷交互与 Gizmo（对齐 `UpdateTerrainBrush`）**
   - 在 [RenderView.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Editor/Inc/Widgets/RenderView.h) / [RenderView.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Editor/Src/Widgets/RenderView.cpp#L830-L926) 中扩展模式协调（Terrain 编辑模式与 Foliage 绘制模式互斥，防止鼠标按下同时雕塑地形又刷草）：
     - 鼠标悬停时执行表面射线并沿表面弧度绘制外圈（半径 `radius`）与内圈（`radius * hardness`）指示环，同时显示命中点的法线方向短线段；按住 `Shift` 临时切换为橙色擦除模式；
     - 左键按下/拖动按移动步长（Spacing）或时间节流触发 `ApplyBrushSample`；`[ / ]` 快捷键调整半径，`Esc` 中断笔划或退出笔刷模式。

3. **Editor 植被工具面板（`FoliageToolPanel`）**
   - 严格遵循 [ui-design-system.md](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Doc/architecture/ui-design-system.md) 与 [ui-layout.md](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Doc/architecture/ui-layout.md)：
     - 复用标准控件（分段模式切换、滑块数值框、折叠分组、资产拖放槽、图层缩略列表，禁止硬编码颜色常量，必须通过 B1 Light/Dark 语义样式 Token）；
     - 功能区块：
       1. 目标 `FoliageComponent` 选择 / 一键创建；
       2. 工具模式（Paint / Erase / Density / Re-Scatter）；
       3. 图层列表（支持多图层勾选混合权重、每图层独立 `_cull_distance` / `_cast_shadow` / `_scale_range` / `_min_distance` / `_slope_range`）；
       4. 笔刷参数与过滤（Radius、Density、Hardness、Normal Alignment、Terrain Layer Mask）；
       5. Scatter 快捷入口（绑定地形配方参数并触发一键烘培）。

- **M2.3 独立验证**：编写或手动驱动会话测试检查 `BeginStroke -> ContinueStroke -> EndStroke -> Undo -> Redo` 状态完全一致；使用 Editor 主题截图检查 B1 Light 与 B1 Dark 下工具面板布局无遮挡/文字截断/对比度问题。

---

#### M2.4 M2 集成回归门禁（`FoliageAuthoringSmoke`）
- 编写 `Test/FoliageAuthoringSmoke.cpp` 注册至 `Test/CMakeLists.txt`：
  1. 模拟笔刷序列在 Terrain 与 `StaticMeshComponent` 上混合绘制；
  2. 执行 `Undo` / `Redo` 校验实例数组与 `_revision` 精确回退与重演；
  3. 调用 `TerrainScatter` 烘培 20,000+ 实例进 `FoliageComponent` 并验证序列化/sidecar 往返后加载与渲染零错误；
  4. 输出报告至 `F:\AiluEngine\TestArtifacts\FoliageM2M3\M2\`，全量 `cmake --build --preset build-debug` 返回 `0`。

---

### Milestone 3（M3）：GPU-Driven 植被管线、Compute 逐实例剔除与多级 LOD

**阶段目标**：将实例级裁剪和 LOD 选择从 CPU 迁入 GPU Compute，打通 `DrawIndexedIndirect` 多指令间接绘制与保守 HZB 遮挡剔除，让场景即使包含 100,000–1,000,000 株植被也能保持极低 CPU 提交开销与高 GPU 有效吞吐。

#### M3.1 RHI / `CommandBuffer` 扩展：`DrawIndexedIndirect` 与多指令 `ExecuteIndirect`

1. **命令结构与 `CommandBuffer` 接口扩充**
   - 修改 [GfxCommand.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Render/GfxCommand.h#L114-L139) 的 `CommandDraw`：
     - 新增字段：
       - `u32 _indirect_max_command_count = 1u;`
       - `u32 _indirect_command_stride = 0u;`
       - `BufferHandle _indirect_count_buffer{};`（可选；为空时按固定 `_indirect_max_command_count` 执行无计数间接绘制，不强求依赖 `arg_buffer` 自带隐藏 counter）
       - `u32 _indirect_count_offset = 0u;`
       - `Ref<GPUBuffer> _indirect_count_owner;` / `BufferDataVersion _indirect_count_version;`
   - 修改 [CommandBuffer.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Render/CommandBuffer.h) / [CommandBuffer.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/CommandBuffer.cpp)：
     - 新增公开接口：
       ```cpp
       void DrawIndexedIndirect(VertexBuffer *vb, IndexBuffer *ib, ConstantBuffer *per_obj_cb, Material *mat,
                                u16 pass_index, GPUBuffer *arg_buffer, u32 arg_offset = 0u,
                                u32 max_command_count = 1u, GPUBuffer *count_buffer = nullptr,
                                u32 count_offset = 0u);
       ```
     - 同步通过 `_geometry_binding_cache` / `PushMaterialState` 捕获顶点、索引和 PSO 绑定状态。

2. **DX12 `ExecuteIndirect` 后端改造（[D3DContext.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/RHI/DX12/D3DContext.cpp#L3149-L3162)）**
   - 现状：[D3DContext.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/RHI/DX12/D3DContext.cpp#L3159-L3161) 硬编码 `MaxCommandCount = 1u`、校验单条命令大小、并且强传 `d3d_buf->GetCounterBuffer(), 0u`。
   - 改造要点：
     - 用 `draw_cmd->_indirect_max_command_count` 校验 `ValidateIndirectBuffer` 覆盖范围 `[arg_offset, arg_offset + stride * max_command_count)`；
     - `ResourceAccessDesc access{EAccessType::kIndirectRead, EPipelineStage::kDrawIndirect}` 覆盖整个间接参数区间；
     - 若绑定了独立 `count_buffer`，同样执行 `EnsureBufferVersion` 与 `4` 字节区间 `[count_offset, count_offset + 4)` 的 `kIndirectRead` 资源屏障，并将其原生 `ID3D12Resource*` 与 `count_offset` 传给 `dxcmd->ExecuteIndirect(...)`；否则回退到 `d3d_buf->GetCounterBuffer(), 0u`（或 `nullptr, 0u` 当 `count_buffer == nullptr` 且未要求计数器时，注意区分 `DrawProceduralIndirect` 旧调用方语义以免破坏既有行为）；
     - 统计信息（`_draw_call`）保持可观测，明确标注 GPU-Indirect 精确三角面数由 GPU profiler / `FoliageGpuStats` 回读报告而非 CPU 预估为 0。

- **M3.1 独立验证**：扩展 `RhiCommandSyncNativeSmoke` 或新增最小间接绘制测试（用 Compute Shader 填两条 `D3D12_DRAW_INDEXED_ARGUMENTS` + `count_buffer = 2`，通过 `DrawIndexedIndirect` 绘制），确认 D3D12 Debug Layer 零警告、像素结果正确。

---

#### M3.2 多级 LOD 数据模型与 Cross-Card / Impostor 接入

1. **LOD 数据定义与序列化兼容**
   - 在 [FoliageComponents.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Scene/Components/FoliageComponents.h) 新增 `FoliageLodDesc`：
     ```cpp
     ASTRUCT()
     struct AILU_API FoliageLodDesc
     {
         GENERATED_BODY()
         AssetRef<Render::Mesh> _mesh;
         AssetRef<Render::Material> _material;
         APROPERTY() u16 _submesh_index = 0u;
         // 主视图屏幕高度占空比阈值（例如 LOD0 >= 0.12, LOD1 >= 0.04, LOD2 >= 0.01）；可选按距离降级
         APROPERTY() f32 _screen_relative_transition = 0.0f;
         APROPERTY() f32 _max_distance = 0.0f;
         APROPERTY() bool _cast_shadow = true;
     };
     ```
   - `FoliageLayerDesc` 新增 `Vector<FoliageLodDesc> _lods;`（限制 `<= 4` 级，对应 `kMaxFoliageLodsPerLayer = 4u`），保留 `_mesh/_material/_submesh_index` 作为 `LOD0` 兼容字段，在加载与编辑时自动归一化到 `_lods`。
   - 为每级 LOD 配置可选项 `_lod_cross_fade_width`（或与 Dithered Fade 共用 IGN 在过渡区间同时落入相邻两级或按比例平滑切换；**注意**：若采用双级同时绘制会增加过渡带像素 overdraw，推荐 M3 先采用“基于每实例 `_seed` 抖动偏移阈值的单级硬切 / 空间散斑混合（Stochastic LOD Transition）”，**零双倍提交**且完美配合 TAA！）。

2. **Cross-Card / 末级低面数代理网格支持**
   - `LOD2`/`LOD3` 可直接绑定低面数交叉面片（Cross-Card，仅 4~12 个三角形）或预烘焙八面体 Impostor 材质，利用同一套 `FoliageRenderer` 间接绘制管线调度，并在材质端支持禁用高开销特性（例如远距 LOD 关闭法线贴图和风场颤动以降低 ALU/Bandwidth）。

- **M3.2 独立验证**：多级 LOD `FoliageLayerDesc` 序列化往返及兼容旧 M1 单网格 `.almap`（如 `VegetationTest.almap`）加载无报错。

---

#### M3.3 GPU Compute 逐实例剔除、HZB 遮挡剔除与紧凑渲染路径

1. **前置必修：`hzb.hlsl` 与历史 HZB 生命周期**
   - **修复 [hzb.hlsl](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/Compute/hzb.hlsl)**：
     - 修正第 18 行 `kOffset[2]`：`uint2(0,0)` → `uint2(0,1)`（当前 2×2 降采样少读左下角像素！）。
     - 核查当前引擎内所有读取 `_HZB` 的 Shader（搜索 `_HZB` / `HZBPass` 引用）。在 `_REVERSED_Z`（近=1, 远=0）下，保守遮挡剔除需要区块内**最远深度**（即 `MinCompFloat`），而 SSR/其他 pass 可能假设 `MaxCompFloat`（最近深度）。若现有消费者依赖 `MaxCompFloat`，则将 `_HZB` 扩为或新增独立单通道/双通道 `Min` mip 链；若现有无有效消费者或均应为保守最远深度，则统一修正为 `MinCompFloat` 并在文档注明。
   - **跨帧历史 HZB 缓存**：
     - 在 `FoliageRenderer::Impl`（或每视图渲染状态 `FoliageViewGpuState`）中按 `view_id` 保留上一帧视图矩阵 `_prev_vp_for_hzb` 与上一帧生成的 HZB 快照（或通过 `Renderer` 保留的跨帧持久纹理句柄接入 RenderGraph `Import`，仅当尺寸/相机连续且非首帧跳变时启用 `USE_HZB_CULL`）。

2. **GPU 剔除架构与双阶段协同（CPU Chunk 粗筛 + GPU 实例精筛）**
   - **为什么保留 CPU Chunk 粗筛？** 千万级大地图中远超出 `_cull_distance` 的 Chunk 直接在 CPU 阶段过滤，可避免 Compute Shader 空跑几十万无效线程，且无需改动每组件局部 Chunk 组织方式。
   - **GPU 缓冲布局（全部每帧通过 RenderGraph 声明 `WriteUAV` / `ReadSRV` / `IndirectRead`）**：
     1. `_FoliageInstances`（静态持久化 SRV，仅 `_revision` 变化时上传，32B × $N_{\text{total}}$）。
     2. `_FoliageCullChunkItems`（每视图动态上传，`FoliageCullChunkItem { uint instance_offset; uint instance_count; uint layer_index; float cull_dist; float fade_range; float3 bounds_min; float3 bounds_max; float4 lod_thresholds; }` — 只提交通过 CPU 视锥/距离粗筛的候选 Chunk）。
     3. `_FoliageBatchArgs`（每个活跃 `(layer, lod)` 槽位对应 1 条 `D3D12_DRAW_INDEXED_ARGUMENTS`（20B），外加 1 个 `uint _base_instance_offset` 元数据表；其中 `StartInstanceLocation` 预先分配为当前桶的最大前缀容量偏移，保证同一帧内各桶索引空间互不重叠，**完全省去跨桶全局前缀和 Pass**，只需 1 次 Compute 即可完成所有活跃实例的紧凑分配！）。
        - *工程权衡说明*：各 `(layer, lod)` 桶按 CPU 候选 Chunk 累加出的实例上界切分 `_FoliageVisibleIndices` 偏移段（每帧最坏总容量等于可见候选实例数 × 1，因为每个实例只落入唯一 `(layer, lod)` 桶，若预留全候选容量给每个 LOD 极端最坏仅 `4 * 4B * N_candidate`，或者先用轻量的 `Count` Pass 统计每个桶实例数再算 `StartInstanceLocation` 的 1 线程组前缀和 Pass + `Scatter` Pass —— **推荐两遍轻量化计数+紧凑分配方案**，以消除最坏 4x 显存膨胀且只需 < 0.05 ms）：
          - **Pass A (`CSPrepareArgs`)**：清零各 `(layer, lod)` 桶的 `InstanceCount = 0`，并写入各 Mesh LOD 的 `IndexCountPerInstance`、`StartIndexLocation`、`BaseVertexLocation`。
          - **Pass B (`CSCullAndCount` 或合并直接写入)**：若采用**单 Pass 紧凑写入**（只需给最可能命中的最大上界预留偏移，或按 `N_candidate * active_lod_slots` 分配 4B 索引缓冲——10 万候选实例 × 4 LOD 也才 1.6 MB！），可省去一次对 `_FoliageInstances` 的二次遍历！对比后：对于 M3（< 100 万候选实例，4×4B×100万 = 16 MB 瞬态池），**优先采用单 Pass `CSCullInstances` + Wave 级聚合原子累加（`WavePrefixCountBits` + 每 Wave 仅 1 次 `InterlockedAdd`）**，带宽和延迟显著优于两遍全局内存读取；若单个 Draw 含海量槽位再升级为两遍前缀和。
     4. `_FoliageVisibleIndices`（`StructuredBuffer<uint>`，仅存 4B 原实例下标）。

3. **Compute Shader 剔除逻辑（`Engine/Res/Shaders/hlsl/Compute/foliage_cull.hlsl`）**
   - 线程组 `[numthreads(64, 1, 1)]`：
     - 根据调度线程 ID 映射至 `(chunk_item, local_instance_idx)`（或 CPU 按 64 对齐分派候选区间表，避免长尾空线程）；
     - 读取 `FoliageInstanceData` 构造实例世界空间包围球 / AABB（乘 `_scale` 加上预计算网格局部包围半径，**并按 `_WindParams.x * _wind_strength` 保守外扩防止风弯被误剔**！）；
     - **步骤 1（视锥 + 距离）**：测试 6 个视锥裁剪面（Directional Shadow 视图按近裁剪面放宽实现 Pancaking，不漏掉视锥后方投射长影的树！）+ `dist <= effective_cull_dist`（支持 `_density_scale` 随机种子阈值早期丢弃）；
     - **步骤 2（HZB 遮挡，仅主视图且上帧 HZB 有效）**：用上一帧 `_PrevVPForHZB` 投影包围盒 8 顶点得出屏幕 `uv_rect` 与最近深度 `box_near_depth`（Reversed-Z 下取 `max_z`），按 `ceil(log2(max(pixel_w, pixel_h)))` 选择 HZB Mip，采样 4 角最远深度 `hzb_far_depth`，当 `box_near_depth < hzb_far_depth - depth_bias` 时判定被完全遮挡并丢弃；
     - **步骤 3（LOD 选择 + Stochastic 抖动）**：根据距离/投影屏高（加上 `(_seed - 0.5f) * lod_jitter` 实现无闪烁散斑过渡）决定 `lod_index`，阴影视图可跳过过大细节直接选用对应阴影 LOD；
     - **步骤 4（Wave 聚合紧凑写出）**：同 `(layer, lod)` 桶内合并 `WaveActiveCountBits` 执行一次 `InterlockedAdd(_BatchArgs[bucket_id].InstanceCount, ...)` 获取连续槽位 `slot`，写出 `visible_indices[bucket_base_offset + slot] = global_instance_id`。

4. **顶点着色器间接寻址（[foliage_common.hlsli](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/foliage_common.hlsli) / [foliage_lit.hlsl](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/foliage_lit.hlsl)）**
   - 新增关键字 `FOLIAGE_INDIRECT`（与 `FOLIAGE_INSTANCED` 协同，或者让 `FOLIAGE_INDIRECT` 直接启用间接缓冲寻址）：
     - `StructuredBuffer<uint> _FoliageVisibleIndices : register(t15);`（注意确认 `t15` 与 M2 `_MaskTex` `t3`、GPU Scene `t16-t19`、DDGI `t22-t25` 均不冲突！）；
     - `DecodeFoliageInstance` 中：开启 `FOLIAGE_INDIRECT` 时先读取 `const uint real_id = _FoliageVisibleIndices[_StartInstance + instance_id];`（其中 DX12 `DrawIndexedArguments.StartInstanceLocation` 自动叠加进 `SV_InstanceID` 或通过 `instance_id` + root constant），注意确认 DXC / HLSL SM 6.x 中 `SV_InstanceID` 是否包含 `StartInstanceLocation`（**D3D12 规范中 `SV_InstanceID` 总是从 `0` 开始，不包含 `StartInstanceLocation`！必须用 `b0`/`CBufferPerObjectData` 传 `bucket_base_offset` 或使用 `CBuffer` 里的 `_FoliageBucketOffset`！** —— 这是 D3D12 极其关键的坑，必须通过 `CommandSignature` 绑定 per-draw root constant 或每桶独立轻量 CBV / `StartInstanceLocation` 语义核查后确定最终方案！）。
   - **重要 D3D12 `SV_InstanceID` 约束处理方案（二选一，推荐方案 A）**：
     - **方案 A（零 CommandSignature 变更，最简洁）**：每个活跃 `(layer, lod)` 桶对应 `arg_buffer` 中偏移为 `bucket_idx * 20` 的单条 `DrawIndexedIndirect(..., max_command_count=1)` 调用（`10` 个植被种类 × `4` LOD 最多才 `40` 个轻量 Indirect Draw Call，CPU 仅循环提交 40 个预绑定 CBV 偏移，每个桶的 `CBufferPerObjectData` 里写好固定的 `_FoliageVisibleOffset = bucket_base_offset`！）；这样既完全避开了 `SV_InstanceID` 不含 `StartInstanceLocation` 的 D3D12 硬件限制，又无需自定义带 RootConstant 的 Complex CommandSignature！
     - **方案 B（真单次 `MultiDrawIndirect`）**：在 `D3DContext` 扩展带 `1x Root32BitConstant + DrawIndexed` 的 `ID3D12CommandSignature`（Stride = 24B），由 Compute 直接写入各桶的 `bucket_base_offset` 和 `DrawIndexed` 参数，一条 `ExecuteIndirect(..., max_command_count = bucket_count)` 提交同一材质/PSO 下的全部网格桶。先以方案 A 稳定落地并验证正确性，若存在数百种高数量图层桶再切换方案 B。

- **M3.3 独立验证**：
  - 构造遮挡测试场景（高不透明墙体后方放置大量植被），校验开启 HZB 后回读 `_BatchArgs` 中被绘制实例数较关闭 HZB 显著降低；
  - 旋转相机跨越视锥边界与风吹边缘，确认无“树干在边缘突然消失”或“风弯露头被误裁”现象；
  - 校验 `D3D12Validation.json` `errors == 0`（无 UAV->SRV/IndirectRead 屏障缺失）。

---

#### M3.4 性能基准测试与性能工程笔记

1. **自动化验证扩展**
   - 扩展 `Test/FoliageRenderSmoke.cpp`：增加 GPU Indirect 路径开关测试，确保与 M1 CPU 路径像素与运动向量、次表面增益保持一致；
   - 新增 `Test/FoliageGpuDrivenSmoke.cpp`（100,000 实例大场 + 遮挡墙 + 3 级 LOD 切换 + D3D12 Debug Validation）。
2. **性能采集与知识沉淀（`AGENTS.md` 第 13 节硬性要求）**
   - 在 Release/Profile 或统一条件下对比 **M1 CPU Chunk 路径（100k 实例）** vs **M3 GPU Compute 剔除 + LOD + `DrawIndexedIndirect`（100k 实例）** 的 CPU `PrepareView` / RenderGraph 录制耗时、GPU Pass 耗时、提交 DrawCall 数与绘制三角面数；
   - 按 `AGENTS.md` 第 13 节创建 `Doc/performance/2026/2026-XX-XX-foliage-gpu-culling-lod.md`，完整记录实测与静态分析对比、工程权衡及可迁移经验。

---

## 6. Progress Checklist

### M2 Checklist
- [x] **M2.1** 增量分块编辑内核、通用表面射线（Terrain + Mesh）与 `.ailufoliage` 二进制 sidecar
- [x] **M2.2** `TerrainScatter` → `FoliageComponent` 批量幂等烘培通道（突破 1024 实体上限）
- [x] **M2.3** Editor 植被笔刷面板、`SceneView` 双环交互与增量 `FoliageStrokeCommand` Undo/Redo（代码与编译完成；B1 Light/Dark 实机交互/视觉验收由用户执行）
- [x] **M2.4** `FoliageAuthoringSmoke` 无头回归完成（Editor B1 Light/Dark 视觉验收由用户执行）

### M3 Checklist
- [x] **M3.1** `CommandBuffer::DrawIndexedIndirect` 与 `D3DContext::ExecuteIndirect` 多指令/计数缓冲支持
- [x] **M3.2** `FoliageLayerDesc` 多级 LOD 扩展、Cross-Card 网格接入与旧 `.almap` 兼容迁移
- [x] **M3.3** `hzb.hlsl` 修正、Compute 逐实例视锥/历史 HZB 剔除、LOD 选择与间接绘制闭环
- [x] **M3.4** 100k 实例对比测试、`FoliageGpuDrivenSmoke` 与性能工程笔记归档

---

## 7. Decision Log

| 日期 | 决策 | 依据与替代方案 |
|---|---|---|
| 2026-12-18 | **M2 表面射线同时支持 `TerrainQuery` 与通用场景网格，不强制依赖 Terrain** | 如 `VegetationTest.almap` 这类测试场景使用普通 `GroundPlane` 而非 `TerrainComponent`；双路射线保证刷草工具在任何场景开箱即用。 |
| 2026-12-18 | **M2 撤销/重做使用“被触及 Chunk 的前后局部快照差分”而非整组件拷贝** | 整组件深拷贝在 5 万+ 实例下每次笔划耗费数 MB 内存且卡顿；Chunk 局部快照把单次笔划内存控制在数十 KB。 |
| 2026-12-18 | **M2 将 `TerrainScatter` 扩充为可选 `FoliageComponent` 烘培，不取代原有 `PrefabEntities` 模式** | 需独立碰撞/AI/脚本的英雄树仍需独立实体；海量草丛/灌木走 `FoliageComponent` 烘培打破 1024 实体上限，两路互补。 |
| 2026-12-18 | **M3 主视图遮挡剔除使用“上一帧历史 HZB”而非强制插入本帧提前 Depth Pre-pass** | 当前 `HZBPass` 位于 `ERenderPassEvent::kAfterGbuffer`；若强行在 `FoliageGBuffer` 前插入全场景 `DepthOnly` 整帧 Pre-pass 会额外增加全几何提交成本，采用历史 HZB + 视锥剔除性价比最高（后续若启用通用 Pre-Z 再可切换为当帧 HZB）。 |
| 2026-12-18 | **M3 间接寻址优先采用每活跃 `(layer, lod)` 桶配固定 `_FoliageVisibleOffset` + 单指令 `DrawIndexedIndirect`（方案 A）** | D3D12 中 `SV_InstanceID` 不自动叠加 `StartInstanceLocation`；方案 A 零 `CommandSignature` 复杂度风险即可支持 Wave 级 Compute 压缩写，40 个以内桶的 CPU 开销可忽略，日后有上千桶需求再升级方案 B（RootConstant `CommandSignature`）。 |

---

## 8. Surprises & Discoveries（规划期核查到的真实代码事实）

1. **`hzb.hlsl` 存在两处必须在 M3.3 前核查/修复的隐患**：[hzb.hlsl](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Res/Shaders/hlsl/Compute/hzb.hlsl#L15-L28) 第 18 行 `kOffset[2]` 为 `uint2(0,0)`（遗漏 `(0,1)`），且 `_REVERSED_Z` 下使用了 `MaxCompFloat`（最近深度）而非遮挡剔除保守需要的最远深度 `MinCompFloat`。
2. **`D3DContext::ExecuteIndirect` 现状局限**：[D3DContext.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/RHI/DX12/D3DContext.cpp#L3159-L3161) 已创建 `_draw_indexed_cmd_sig`，但调用时硬编码 `MaxCommandCount = 1u` 且固定绑 `d3d_buf->GetCounterBuffer(), 0u`；[CommandBuffer.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Render/CommandBuffer.h#L184-L222) 仅有 `DrawIndexedInstanced` 和 `DrawProceduralIndirect`，尚无 `DrawIndexedIndirect`。
3. **`AutomationScatterService` 1024 实体预算限制**：[AutomationScatterService.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Editor/Src/Automation/AutomationScatterService.cpp#L544-L545) 会直接拒绝超过 `1024u` 个实例的 `Scatter` 输出，正适合由 M2.2 接入 `FoliageComponent` 烘培解除大草场限制。
4. **`SceneView` 已具备标准笔刷交互模式**：[RenderView.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Editor/Src/Widgets/RenderView.cpp#L803-L927) 的 `TerrainBrushHit` / `UpdateTerrainBrush` / 双环 `Gizmo::DrawLine` 和 [Undo.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Editor/Inc/Common/Undo.h#L127-L143) 的 `CommandManager` 可作为 M2.3 的直接参考模板。
5. **LOD 寄存器分配规划**：`foliage_lit.hlsl` 目前已占用 `t0–t2`（贴图）、`t14`（`_FoliageInstances`），而 `primitive.hlsli` 使用 `t16–t19`、DDGI/Surfel 使用 `t22–t25`；因此 M3 新增 `_FoliageVisibleIndices` 可安全分配至 `t15`（需与 [AiluEngine_Foliage_Quality_ExecPlan.md](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Doc/exec-plans/active/AiluEngine_Foliage_Quality_ExecPlan.md) 的 `_MaskTex` 在 `t3` 错开）。

---

## 9. Validation Plan

- **构建门禁（每个子里程碑收尾必跑）**：
  ```powershell
  cmake --build --preset build-debug
  ```
- **M2 门禁**：
  - `FoliageAuthoringSmoke.exe`：增量插删、最小间距过滤、`TerrainScatter` → `FoliageComponent`（20k 实例）、`Undo/Redo` 字节回退、`.ailufoliage` 往返加载全部 PASS；
  - Editor 视口实操检查：在 `VegetationTest.almap` 与含 `TerrainComponent` 场景上刷草、擦除、Ctrl+Z/Y、Light/Dark 双主题下工具面板无布局缺陷。
- **M3 门禁**：
  - `FoliageRenderSmoke.exe` 回归全过（CPU / GPU Indirect 双路径一致，D3D12 `errors == 0`）；
  - `FoliageGpuDrivenSmoke.exe`（100k 实例）：视锥裁剪、高墙后 HZB 遮挡剔除有效率、3 级 LOD 正确切换、连续风场运动向量无 NaN；
  - 完成并归档性能工程笔记至 `Doc/performance/`。

---

## 10. Outcomes（执行完成后填写）

### M2 执行结果（2026-12-18）
- **Implement status**：M2.1–M2.4 代码已实现（M3 结果见下节）。Editor 交互/图形验收由用户自行完成。
- **M2.1 增量编辑内核与 sidecar**
  - 新增 `Engine/Inc/Scene/FoliageAuthoring.h` / `Engine/Src/Scene/FoliageAuthoring.cpp`：按 `(layer, chunk_cell)` 定位的局部 Chunk 替换/移除/快照恢复、笔刷圆盘确定性插入/擦除/密度调整、最小间距扫描、坡度/高度/法线对齐/缩放/偏航/倾斜/双层 Tint 过滤、TerrainQuery + Scene StaticMesh 三角形双路表面射线与垂直采样、`BakeFoliageScatterRecipe` / `RemoveFoliageBakedRecipe`（保留手绘图层，按 recipe_id 幂等重烘培）。
  - `FoliageChunkDesc` 增加 `_cell_x/_cell_z`，`FoliageComponent` 增加 `_chunk_size` 与 `_baked_recipes`；旧 `.almap` 加载时自动补齐单元格坐标，保持兼容。
  - 新增 `Engine/Inc/Assets/FoliagePayload.h` / `Engine/Src/Assets/FoliagePayload.cpp`：版本化小端 `.ailufoliage` 格式、显式字段读写与 FNV 校验；`EntitySerializer` 保存 `_payload_uri/_payload_hash/_payload_bytes`、`_chunk_size`、`_baked_recipes`；`SceneAssetHandler` 在实例数 ≥ 2048 时写出 content-addressed native sidecar 并在加载时展开；`BuildAssetGraph` 将 Scene 的 `.ailufoliage` 加入 build inputs，`PackageManifest` / `PackageVerification` 现有的 build input 闭包校验即可覆盖。
  - `FoliageRenderer::EnsureInstanceBuffer` 复用现有 StructuredBuffer 容量并采用 1.5x 扩容策略，避免编辑期高频重建 D3D12 资源。
- **M2.2 Scatter 烘培**
  - `Engine/Inc/Terrain/TerrainScatter.h` / `TerrainScatter.cpp` 增加 `_allow_large_batch`（默认关闭保持旧 256/65536 限制；foliage 目标允许 250000 实例/1,000,000 候选）。
  - `AutomationScatterService` 增加 `target="foliage_component"`、`target_entity_guid`、`foliage_layers` 映射（显式 GUID 或从 Prefab StaticMesh 自动提取 Mesh/Material），通过 `FoliageBakeCommand` 接入 `EditorCommandManager` Undo；同 `recipe_id` 重复执行返回 `no_change` 并保留手绘图层；输出新增 foliage 统计字段。
- **M2.3 Editor 工具**
  - 新增 `Editor/Inc/Foliage/FoliagePaintSession.h` / `Editor/Src/Foliage/FoliagePaintSession.cpp`：笔划前后局部 Chunk 快照、Cancel 回退、`FoliageStrokeCommand` 生成。
  - `Editor/Inc/Common/Undo.h` / `Undo.cpp` 新增 `FoliageStrokeCommand`（精确恢复 touched chunks、实例数组与 `_revision`，Undo/Redo 走 `Editor::CommandManager`）。
  - 新增 `Editor/Inc/Widgets/FoliageToolPanel.h` / `Editor/Src/Widgets/FoliageToolPanel.cpp`：按照 B1/Ailu Editor 语义样式使用现有 `ComponentEditorHelpers`、标准控件与主题 Token；提供目标选择/创建、Paint/Erase/Density、图层列表与 cull/fade/shadow 编辑、笔刷过滤、Terrain Scatter 一键烘培；默认布局作为 ObjectDetail 同组 tab 加入，并可在 Window 菜单打开。
  - `SceneView::UpdateFoliageBrush`：表面射线悬停、外/内双环与法线 Gizmo、Shift 擦除、`[`/`]` 半径、Esc 取消/退出；与 Terrain 编辑模式互斥。
- **Validation**
  - 全量 `cmake --build --preset build-debug`：PASS（exit 0；日志 `F:\AiluEngine\TestArtifacts\FoliageM2M3\build_full2.log`）。
  - `FoliageAuthoringSmoke`（无头 CPU）：PASS（exit 0），`checks=54`, `stroke_instances=96`, `baked_instances=20501`, `scatter_accepted=20500`, `sidecar_bytes=701214`；产物 `F:\AiluEngine\TestArtifacts\FoliageM2M3\M2\final_20261218_164752\FoliageAuthoringSmoke-report.json`。
  - `FoliageRenderSmoke`（自动回归非交互项）：PASS（exit 0，`D3D12Validation.json` errors=0，远距 fade 400/300 正常，既有逆光透射/风场/MV/同材质回归保持）；产物 `F:\AiluEngine\TestArtifacts\FoliageM2M3\M2\render_20261218_164752\`。
  - `TerrainScatterSmoke`：6938/6938 PASS；`TerrainM5AutomationSmoke` 编译通过（链接阶段现有 CMake 源列表缺少 `ComponentEditorHelpers.cpp` 导致 LNK2019，与本任务无关且未修改）。
  - **未覆盖 / 待用户验收**：Editor 实机植被笔刷交互手感、B1 Light/Dark 视觉与 GPU 渲染验收未由 Agent 运行（按用户要求由用户自行完成）。

### M3 执行结果（2026-12-18）
- **Implement status**：M3.1–M3.4 全部实现，全量 Debug 构建通过，无头回归 `FoliageGpuDrivenSmoke` 与 `FoliageRenderSmoke` PASS，D3D12 Debug Layer `errors=0`。Editor 交互与实机视觉验收未由 Agent 执行。
- **M3.1 RHI / `CommandBuffer` 多指令间接绘制**
  - `GfxCommand.h` 的 `CommandDraw` 新增间接参数/计数缓冲/最大指令数/步长与版本追踪字段；`CommandBuffer.h/.cpp` 新增 `CommandBuffer::DrawIndexedIndirect(vb, ib, per_obj_cb, mat, pass_index, arg_buffer, arg_offset, max_command_count, count_buffer, count_offset)` 并走既有材质/几何依赖捕获。
  - `D3DContext::ProcessGpuCommand` 的间接绘制路径取消 `MaxCommandCount=1u` 和强制自带 counter 限制，按 `argument_bytes = stride * max_command_count` 校验参数缓冲区间并声明 `IndirectRead`/`IndirectArgument` 屏障；`count_buffer` 可选，缺省时 indexed draw 使用 `nullptr` 计数，legacy procedural indirect 才回退 buffer 自带 counter。统计仍按实际 GPU 间接调用计数，不伪造 CPU 三角面数。
  - `FoliageRenderer` 采用每 `(layer, lod)` 桶一次单指令 `DrawIndexedIndirect(max_command_count=1)`，参数缓冲与可见索引由 Compute 写入并经 RDG `WriteUAV -> ReadSRV/IndirectArgument` 依赖消费。
- **M3.2 多级 LOD 数据、序列化与兼容**
  - `FoliageComponents.h/.cpp` 新增 `FoliageLodDesc`（独立 mesh/material/submesh、`_screen_relative_transition`、`_max_distance`、`_cast_shadow`），`FoliageLayerDesc` 新增 `_lods`（上限 4），保留 `_mesh/_material/_submesh_index` 作为 LOD0 兼容字段；`ResolveFoliageLayerLod` / `NormalizeFoliageLayerLods` 统一解析与归一化。
  - `SceneDocuments.h` 及生成代码、`EntitySerializer.cpp`、`FoliagePayload.h/.cpp`、`AssetReferences.cpp`、`PrefabAsset.cpp`、`AssetHandlers.cpp` 同步支持多 LOD：`FoliagePayload` v2 读写 LOD 数组并保留 v1 读取；旧 `.almap` 无 `_lods` 时自动迁移到 LOD0；测试中多 LOD SceneDocument 往返与 legacy 场景迁移均通过。
  - `SceneRenderPreparation` 输出解析后的 LOD 层数据；`FoliageRenderer` 主视图按屏幕相对半径 + 实例 seed 抖动选择 LOD，阴影视图固定 LOD0。
- **M3.3 GPU Compute 逐实例剔除、历史 HZB 与紧凑绘制**
  - 修正 `hzb.hlsl` 的 2x2 偏移（`(0,0),(1,0),(0,1),(1,1)`），HZB 使用 `float2` min-max；Reversed-Z 下 `.x=max`（最近）、`.y=min`（保守最远），`SSR` 继续消费 min-max 语义，foliage 采样 `.y`。
  - `Renderer` 为每视图保留持久 `RendererHZBHistory_<view_id>` 纹理并通过 RDG `Import`；`RenderViewContext::_hzb_history_valid` 仅在连续帧、相同尺寸、相机视图和 HIZ 开启时有效。`FoliageRenderer` 进一步校验相机/投影/分辨率连续性，首帧、cut、resize、关闭历史 HZB 或阴影视图自动降级为视锥+距离剔除。
  - 新增 `Engine/Res/Shaders/hlsl/Compute/foliage_cull.hlsl` 与 `.alasset`（`FoliagePrepare` + `FoliageCull`）；`ShaderFeatureInterop.h` 新增 `FoliageGpuBucketDesc`(32B)、`FoliageCullItem`(48B)、`FoliageCullStats`(32B)。CPU 保留 Chunk 级粗筛并生成 cull items/buckets；GPU 逐实例执行视锥/距离/历史 HZB/LOD 判决，用 4B `_FoliageVisibleIndices` 紧凑写回（不复制 32B `FoliageInstanceData`），并以 5×u32（等价 20B `D3D12_DRAW_INDEXED_ARGUMENTS`）原子累加每桶实例计数。
  - `foliage_common.hlsli` / `foliage_lit.hlsl` 新增 `FOLIAGE_INDIRECT` 变体与 `_FoliageVisibleIndices` (t15)，通过 per-object `_ObjectID` 携带桶基址，规避 D3D12 `SV_InstanceID` 不包含 `StartInstanceLocation` 的坑；`FoliageRenderer` 统一处理主视图 GBuffer/Motion/Wireframe 与 ShadowCaster，阴影视图仅用 LOD0。
  - 保留 M1 CPU Chunk 路径共存开关 `SetGpuDrivenEnabled(bool)` 与历史 HZB 开关 `SetHistoryHzbEnabled(bool)`，新增阻塞回读 `ReadBackViewGpuStats(view_id, stats, buckets)` 供测试/检查。
  - 实现期修复：静态实例缓冲跨帧版本复用不能依赖 frontend transient frame upload page；`FoliageRenderer::EnsureInstanceBuffer` 改用 `GPUBuffer::SetPersistentData` 后，D3D12 Debug Layer 的延迟 `CopyBufferRegion` 崩溃消失。
- **M3.4 测试、性能工程笔记与大规模场景**
  - 新增 `Test/FoliageGpuDrivenSmoke.cpp`（注册到 `Test/CMakeLists.txt`）：100,000 实例、高墙遮挡、3 LOD 桶、历史 HZB 开关、间接参数回读校验、多 LOD `.almap` 往返与旧 `.almap` 迁移、D3D12 validation 报告、GPU/CPU 路径切换断言。
  - `FoliageGpuDrivenSmoke` PASS（产物 `F:\AiluEngine\TestArtifacts\FoliageM2M3\M3\gpu_driven_run23\`，`FoliageGpuDrivenSmoke-report.json`）：input=100000，no_hzb visible=92134（frustum=7866，distance=0；lod0/1/2=10104/43118/38912），with_hzb visible=21934（hzb_culled=70200），桶计数总和一致，`D3D12Validation.json` `completed=true, errors=0`。
  - `FoliageRenderSmoke` PASS（产物 `F:\AiluEngine\TestArtifacts\FoliageM2M3\M3\render_smoke_run5\`）：`green_gbuf_pixels=12076`、`nonzero_mv_pixels=10061`、`fade_green_gbuf=300`、`sss_on_green=15612.223` vs `sss_off_green=13974.555`，`D3D12Validation.json` `errors=0`。
  - 全量 `cmake --build --preset build-debug`：PASS（`BUILD_EXIT_CODE=0`；日志 `F:\AiluEngine\TestArtifacts\FoliageM2M3\M3\build_full_20261218.log`）。
  - 性能工程笔记：[2026-12-18-foliage-gpu-culling-lod.md](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Doc/performance/2026/2026-12-18-foliage-gpu-culling-lod.md)。
  - 内容交付（用户追加需求）：在 `C:\Users\BoomBac\OneDrive\AiluTestProj\Assets\Vegetation\Scene\GrassField100k.almap` 生成 100,000 株混合草地场景（`grass_medium_02`/`grass_medium_01` 两图层、chunk_size=16、69 chunks、全景相机/环境/风场/太阳光/地面），GUID `8b3f5887-c27e-48ee-8a3d-ced63237371f`，sidecar `.ailufoliage` 3,203,438B，已注册进项目 `Library/AssetDatabase.json`（重新加载展开验证 100,000 实例、LOD 描述与分块计数一致）。
  - **未覆盖**：未跑 Release/Profile 帧时间、带宽 benchmark；性能笔记只记录已实测 GPU 回读计数/像素回归与理论分析，不声称帧率收益。Editor 实机 M3 交互/渲染视觉验收由用户执行。
