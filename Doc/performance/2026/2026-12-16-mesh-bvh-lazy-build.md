# Mesh BVH 按需延迟构建与 BVHBuilder 路径优化

> Performance Engineering Note

| 项目 | 内容 |
| --- | --- |
| 日期 | 2026-12-16 |
| 分类 | CPU / Memory / Asset Import / Software Ray Tracing |
| 核心思想 | 消除非必要场景下的急切构建、按需懒构建与并行化、精简热路径数据体量与遍历遍数 |
| 证据等级 | Debug 全量构建通过 + 6 项关联 Smoke 测试通过（静态复杂度/字节分析；大型 FBX 实测导入耗时未采样） |
| 状态 | 已实现并通过核心功能/等价性/内存/场景失效/FBX 与 Blender 导入 Smoke 验证 |

## 1. 问题与背景（Problem）

在原有实现中，AiluEngine 对所有导入或准备阶段的网格都会无条件构建软件光追用的三角形 BVH 及派生几何数据：

- `AssetSystem::LoadExternalMesh` 对解析出的每个网格串行调用 `mesh->Apply()`，而 `Mesh::Apply()` 与 `SkeletonMesh::Apply()` 均会在 `!_derived_data_ready` 时同步执行 `BuildDerivedData()`。
- `AssetHandlers.cpp` 中的 `PrepareMesh` 在 DDC 缓存未命中时也会显式调用 `(*selected)->BuildDerivedData()`，并将生成的 `_triangle_bounds`、`_triangle_data`、`_bvh_nodes` 与 `_submesh_bvh_ranges` 写入 `MeshArtifact`。
- 实际渲染管线中，软件光追（`g_blas_buffer` / `g_tlas_buffer`）仅在不支持或关闭硬件光追的 `RayTraceGI`、开启 `RTXDI` 或不支持 DXR Tier 1.1 Inline Ray Tracing 的 `DDGIFeature` 下使用；硬件光追 `RayTracingGeometry` 直接读取 GPU `VertexBuffer` / `IndexBuffer`，`CpuTraceScene` 也独立构建世界空间 BVH，而 `SkeletonMesh` 根本不进入 `Scene::UpdateGpuScene()`。

当一次性导入包含大量网格或高面数模型的场景资产时，即使项目只使用光栅化或 DXR 硬件光追，导入流程仍要支付漫长的单线程 CPU BVH 构建耗时，并在内存与 DDC 产物中额外保存大量三角形派生数据。

## 2. 根因与分析过程（Root Cause）

通过梳理 `Mesh`、`BVHBuilder`、`AssetSystem`、`AssetHandlers`、`MeshArtifact`、`Scene` 与 `Renderer` 源码，确认了三类主要成本来源：

1. **导入/准备路径急切构建且忽略实际需求**
   - `Mesh::Apply()` 将 GPU 资源上传与 CPU BVH 构建绑定在一起。
   - `SkeletonMesh` 不参与软件光追 BLAS 打包（`Scene::UpdateGpuScene()` 仅遍历 `StaticMeshComponent`），但 `SkeletonMesh::Apply()` 不仅触发 `BuildDerivedData()`，末尾还保留了一段在 `!_derived_data_ready` 时填充 `_triangle_data` 的死代码。
   - `PrepareMesh` 与 `CreateMeshFromArtifact` 耦合了派生数据状态：只要 `CreateMeshFromArtifact` 被调用就会无条件调用 `SetDerivedData` 并置 `_derived_data_ready = true`。

2. **三角形派生数据的构建冗余**
   - `Mesh::GenerateTriangleBounds()` 为单个 submesh 先分配临时 `Vector<AABB>` 与 `Vector<TriangleData>`（每三角形 96 字节），再按 `BVHBuilder` 返回的 `_reordered_indices` 逐个 `push_back` 到成员变量 `_triangle_bounds` 和 `_triangle_data`，产生临时数组分配与二次拷贝。
   - 索引重排耦合：`GenerateTriangleBounds()` 会原地重排 `submesh._indices` 以匹配 BVH 叶子索引顺序（供 `hit.hlsli` 中的 `LoadTraversalTriangleFromOriginalMesh` 通过 bindless `IndexBuffer` 直接读取三角形顶点）。

3. **`BVHBuilder` 算法局部性与内存传输瓶颈**
   - `TriRef` 结构体（40 字节）内嵌完整 `AABB`（24 字节），在 `PartitionByBin` 交换期间产生较高的内存读写量。
   - `BVHBuilder::BuildRange` 在每个递归节点对区间 `[begin, end)` 扫描 3 遍（求 `node_aabb` 与 `centroid_aabb`、binning、`PartitionByBin`），尽管父节点在评估最佳分割时已求出 `left_aabb[best_split]` 与 `right_aabb[best_split]`。
   - `BVHBuilder::Build()` 返回 `{_nodes, indices}` 时未对成员变量 `_nodes` 使用 `std::move`，导致整棵节点数组被复制一次；单 submesh 网格在 `Mesh::GenerateTriangleBounds()` 中通过 `insert` 又发生一次拷贝。

## 3. 优化方案（Solution）

### 3.1 导入与加载路径解耦（按需懒构建）

```text
Before:
  Import / PrepareMesh -> BuildDerivedData() [所有静态/骨骼网格同步建 BVH] -> UploadGpuResources()

After:
  Import / PrepareMesh -> RecalculateTriangleCount() -> UploadGpuResources() [0 BVH 构建]
                                  |
  Renderer::RequiresSoftwareRayTracing(scene) == true?
      |-- No  (光栅化 / DXR / InlineRT) -> 不构建 Mesh BVH
      +-- Yes (软件 PathTrace / RTXDI / 软件 DDGI)
             -> Scene::EnsureSoftwareRayTracingData()
                  |-- JobSystem 并行执行 Mesh::BuildDerivedDataCpu()
                  +-- 主线程 Mesh::SyncIndexBuffersFromSubmeshes() + UpdateGpuScene()
```

关键实现细节：

1. **`SkeletonMesh` 跳过 BVH 构建**：覆盖 `SkeletonMesh::BuildDerivedData()` 仅刷新 `_triangle_count`，移除 `SkeletonMesh::Apply()` 中的 `BuildDerivedData()` 调用及末尾冗余 `_triangle_data` 填充循环。
2. **分离 `Apply()` 与 `BuildDerivedData()`**：
   - `Mesh::AddSubmesh` 实时维护 `_triangle_count`，`Mesh::Apply()` 仅调用 `RecalculateTriangleCount()` 与 `UploadGpuResources()`，不再触发 `BuildDerivedData()`。
   - `Mesh::CreateFromData` 与 `Mesh::CreateFromStreams` 仍保留对显式 `build_derived_data` 参数的契约支持。
   - `AssetHandlers.cpp` 中 `PrepareMesh` 移除急切 `(*selected)->BuildDerivedData()`；`MeshArtifact` 的 `BuildMeshArtifact` 与 `CreateMeshFromArtifact` 仅在确实存在派生数据时序列化与恢复 `_derived_data_ready = true`。
3. **拆分 CPU 构建与 GPU 索引同步**：
   - 新增 `Mesh::BuildDerivedDataCpu()`（纯 CPU 构建 `BVH` 并重排 `submesh._indices`，不触碰 GPU 资源与全局非线程安全计时器 `TIMER_BLOCK`）和 `Mesh::SyncIndexBuffersFromSubmeshes()`（主线程通过 `IndexBuffer::SetData` 将重排后的索引同步回已有 GPU `IndexBuffer`）。
4. **软件光追触发器**：
   - 在 `RayTraceGI` 增加 `UsesSoftwareRayTracing()`，在 `DDGIFeature` 增加 `UsesInlineRayTracing()`。
   - 在 `Renderer::PrepareSceneRenderData` 中，通过 `Renderer::RequiresSoftwareRayTracing(scene)` 判断当前帧是否真的需要软件光追（软件 `RayTraceGI`、开启 `RTXDI` 的光追路径、或非 Inline RT 且存在 `DDGIVolumeComponent` 的 `DDGIFeature`）。仅在返回 `true` 时调用 `Scene::EnsureSoftwareRayTracingData()`。
   - `Scene::EnsureSoftwareRayTracingData()` 收集场景中启用的 `StaticMeshComponent` 且 `!HasDerivedData()` 的唯一网格，当待构建网格超过 1 个且 `JobSystem::TryGet()` 可用时并行执行 `BuildDerivedDataCpu()`，随后在主线程同步 GPU 索引缓冲并更新 `TLAS` / `BLAS`。
   - 为 `EditorDebugImGuiPanels` 的 `DrawMeshBVH` 调试开关增加按需构建，并为 `Tri Index` 面板补充边界校验。
5. **CPU-only 场景守卫**：修复 `Scene::UpdateGpuScene()` 在 `_tlas_buffer == nullptr`（如无图形上下文的 CPU-only 测试场景）时仍调用 `GPUBuffer::Create` 的问题，仅保留 CPU 统计与偏移映射更新。

### 3.2 `BVHBuilder` 与 `Mesh::GenerateTriangleBounds` 内部优化

1. **压缩 `TriRef` 体积**：移除 `TriRef::_aabb`，从 40 字节缩减为 16 字节（`i32 _tri_index` + `Vector3f _centroid`），分箱时按索引读取只读 `_tri_aabbs`。
2. **消除每层重复扫描与悬垂引用**：
   - 将父节点已求得的 `left_aabb[best_split]` / `right_aabb[best_split]` 直接下传给 `BuildRange`；在 `PartitionByBin` 交换元素的同时直接累加左右子区间的 `centroid_aabb`。正常内部节点从 3 遍区间扫描降为 2 遍，叶节点降为 0 遍。
   - 用下标 `_nodes[node_index]` 写回子节点链接，消除 `_nodes` 扩容潜在的悬垂引用。
3. **消除节点数组拷贝**：`BVHBuilder::Build()` 通过 `std::move(_nodes)` 与 `std::move(indices)` 返回结果；单 submesh 网格在 `Mesh::GenerateTriangleBounds()` 中直接 `MoveRangeToOwned(_bvh_nodes, result._nodes)`，同时移除临时 `local_triangle_data` 数组，直接按重排索引填充 `_triangle_data`。

## 4. 性能原理（Why It Works）

- **导入与普通场景期收益**：在光栅化、DXR 硬件光追、Inline RT DDGI 与所有骨骼网格导入场景下，`Mesh::BuildDerivedData()` 调用次数直接降为 **0**，彻底消除对应的 CPU BVH 构建时间、三角形派生数据内存以及 DDC/Artifact 序列化体量。
- **软件光追按需触发时收益**：
  - 多网格场景通过 `JobSystem` 并行构建各网格的 `BuildDerivedDataCpu()`，将串行耗时转化为多核并行吞吐。
  - `TriRef` 从 40B 降至 16B 后，一条 64B cache line 可容纳 4 个 `TriRef`（原仅 ~1.6 个），`PartitionByBin` 交换带宽理论减少约 60%。
  - `BuildRange` 下传 `node_aabb` 与在分区阶段顺带统计 `centroid_aabb`，去除了每层递归中一次全区间 AABB 封装遍历与叶节点遍历；`std::move(_nodes)` 去除了 `O(N)` 节点数组拷贝。

## 5. 工程权衡（Trade-offs）

1. **保留 `submesh._indices` 原地重排而非拆分软件光追独立索引缓冲**：
   - 收益：无需修改 `hit.hlsli` 遍历着色器或额外分配 GPU 索引映射缓冲，保持已有 `MeshArtifact` 布局与全部底层测试契约完全兼容。
   - 代价：若游戏运行中途从光栅化/DXR 首次切换为软件光追，首帧按需构建 BVH 后会通过 `IndexBuffer::SetData`（触发 `FlushPendingCommands` + `ApplySync`）更新已有网格的 GPU 索引缓冲。由于软件光追切换属于极低频配置动作，该一次性的同步代价可接受。
2. **暂保留 `BuildDerivedData()` 中的 `_triangle_data` 与 `_triangle_bounds` 生成**：
   - 虽然 `hit.hlsli` 当前默认启用 `RAYTRACE_GI_HIT_USE_BINDLESS_MESH_BUFFERS 1`，但现有 `SceneInvalidationSmoke`、`MeshMemoryAccountingSmoke`、`AssetHeapContainersSmoke`、`BlenderMeshIngestSmoke` 与 `DDGI` 的 `Scene::GetSceneMeshDataBuffer()` 仍依赖这两个字段。通过按需懒构建，普通导入与硬件光追路径已不再生成或序列化它们；本轮仅消除了 `GenerateTriangleBounds()` 内的临时 `local_triangle_data` 副本，未强行删改公共接口与多个既有测试契约。
3. **线程安全边界**：发现 `Mesh::GenerateTriangleBounds()` 原有的 `TIMER_BLOCK` 宏调用全局非线程安全单例 `TimeMgr::Get()`；为保证 `JobSystem` 并行执行 `BuildDerivedDataCpu()` 在 Debug 构建下的线程安全，已移除该局部 `TIMER_BLOCK`（保留线程本地安全的 `CpuDiagnosticScope` 与带锁 `PROFILE_BLOCK_CPU`）。

## 6. 效果与验证（Evidence & Validation）

| 验证项 | 结果 | 范围与说明 |
| --- | --- | --- |
| `cmake --build --preset build-debug` | 通过（exit code 0） | 最终修改后的全量 Debug 构建（Engine、Editor、Plugins、测试目标） |
| `BVHBuilderEquivalenceSmoke` | 通过（`checks=827 failures=0`） | 验证优化后的 `BVHBuilder` 确定性、节点链接、紧致包围盒与暴力射线求交等价性 |
| `AssetHeapContainersSmoke` | 通过（`PASS checks=41`） | 验证 `Mesh` 内存分配归属与 `MeshArtifact` 序列化往返 |
| `MeshMemoryAccountingSmoke` | 通过（`PASS checks=88`） | 验证 `Mesh` / `SkeletonMesh` CPU Payload 与分配器记账一致 |
| `SceneInvalidationSmoke` | 通过（`PASS 148 checks`） | 含新增用例：验证普通 `Mesh` 不急切建 BVH、`SkeletonMesh` 跳过 BVH、`EnsureSoftwareRayTracingData()` 对启用静态网格懒构建且跳过禁用实体 |
| `FbxSubmeshBoundsSmoke` | 通过（`PASS`） | 验证静态/骨骼 FBX 导入、submesh 包围盒与 `MeshArtifact`（无派生数据时）往返 |
| `BlenderMeshIngestSmoke` | 通过（`checks=67 result=0`） | 验证 `CreateFromStreams` / `CreateFromData` 启用与禁用 `build_derived_data` 的兼容路径 |
| 大型 FBX 批量导入对比计时 | 未实测 | 理论收益为导入期消除 100% BVH 构建与序列化开销；具体端到端毫秒级加速比尚未采样 |

> 注：构建 `Test` 时 `AssetImportEncodingSmoke`（`EXCLUDE_FROM_ALL`）存在既有 `Test/AssetImportEncodingSmoke.cpp(363)` 缺少 `Type.h` 定义的编译错误，与本次修改无关。

### 2026-12-16 Blender预览关联测试补充

`F:/AiluEngine/TestArtifacts/PS16-09/` 当前定向构建/相关smoke通过；SceneInvalidation补充两worker、两个唯一待构建Mesh，
共享去重/禁用跳过/重复Ensure幂等的Job派发分支，最终152项通过。Wait可由调用者协助，不能据此证明同时执行或GPU切换画面。
The Shed preview-only原生观测118.921s，旧162.855s，单次Debug观测减少27.0%，包含同期Mesh批量解包和其他改动，非单机制收益。
需要限定“导入期无BVH”的范围：LiveLink UpsertMesh默认build_derived_data仍为true，显式factory契约被保留，
所以本次Blender同步仍构建476次（11.636s）。普通Apply与AssetHandler懒构建通过，不代表LiveLink入口已请求延迟构建。
此例外已记录到预览计划，测试任务未修改创建策略。完整来源/退出/恢复审计见PS16-09/comparison.json。

## 7. 可迁移的经验（Lessons Learned）

1. **优先取消“不必要的工作”，再优化“必要时的工作”**：对于使用面已收缩的 fallback 路径（如软件光追 BVH），将其从所有资产的导入热路径移至实际消费者触发的懒加载路径，收益远大于局部微优化。
2. **警惕隐藏的数据耦合与状态污染**：`Mesh::Apply()` 把 GPU 上传与 CPU BVH 构建耦在一起、`CreateMeshFromArtifact` 无条件置 `_derived_data_ready = true`、`Scene::UpdateGpuScene()` 未区分 CPU-only 场景是否创建了 `_tlas_buffer`——这些隐式假设会在解耦时暴露，需要成对清理。
3. **并行化前逐项核查全局设施的线程安全性**：切勿默认宏（如 `TIMER_BLOCK`）是线程安全的，派发到 `JobSystem` 前必须确认其内部不读写无锁全局/共享状态。

## 8. 源码索引（Source References）

- `BVHBuilder` 结构与构建优化：
  - [BVHBuilder.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Framework/Math/BVHBuilder.h)
  - [BVHBuilder.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Framework/Math/BVHBuilder.cpp)
- `Mesh` / `SkeletonMesh` 懒构建与拆分：
  - [Mesh.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Render/Mesh.h)
  - [Mesh.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/Mesh.cpp)
  - [MeshArtifact.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Assets/MeshArtifact.cpp)
- 导入/准备路径去急切构建：
  - [AssetHandlers.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Assets/AssetHandlers.cpp)
  - [JobSystem.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Framework/Common/JobSystem.h) / [JobSystem.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Framework/Common/JobSystem.cpp)
- 软件光追按需触发与场景/调试面板：
  - [Scene.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Scene/Scene.h) / [Scene.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Scene/Scene.cpp)
  - [RayTraceGI.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Render/Features/RayTraceGI.h) / [RayTraceGI.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/Features/RayTraceGI.cpp)
  - [DDGI.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Render/Features/DDGI.h)
  - [Renderer.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Render/Renderer.h) / [Renderer.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/Renderer.cpp)
  - [EditorDebugImGuiPanels.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Editor/Src/Widgets/EditorDebugImGuiPanels.cpp)
- 测试验证：
  - [SceneInvalidationSmoke.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Test/SceneInvalidationSmoke.cpp)
