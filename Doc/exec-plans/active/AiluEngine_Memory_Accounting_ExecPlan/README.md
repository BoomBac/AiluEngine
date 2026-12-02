# AiluEngine Memory Accounting ExecPlan

> 基线：`AiluEngine_Source(6).zip`（2026-12-02）
>
> 目标：收敛 CPU Payload、CPU Allocator Allocation、GPU Logical Resource、GPU Physical Allocation 四套统计，通过 `ObjectId` 关联；不重做已有 Payload Provider 或 GPU Physical Allocator。

## Purpose

建立一套可解释、可去重、可追溯的引擎内存统计模型，使 Memory Insights 能针对同一个运行时对象同时回答：

1. 对象实际持有多少 CPU Payload（Used / Capacity）？
2. 其中有多少 CPU 内存经过 AiluEngine Allocator，能归因到该对象？
3. 该对象关联了多少 GPU 逻辑资源？
4. 这些 GPU 资源对应多少唯一的物理 Allocation，当前有多少仍在 Retiring？

本任务不是把所有数字合成一个“总内存”，而是把不同统计域并列呈现，并明确覆盖范围。

## Scope

- 保留现有 `ICpuPayloadProvider` / `CpuPayloadUsage`，补齐结构化 `ObjectId`。
- 为 CPU Allocator 增加固定容量的 Per-Tag 实时统计。
- 增加显式 Owner-aware STL Allocator，先在 Mesh 的长期持有数据上试点。
- 在 Debug Allocation 记录中保存 `ObjectId`，提供按 Owner + Tag 聚合。
- 为 `GpuResource` 增加可选 Allocation Owner 关系，默认归属自身 `ObjectId`。
- 将 Resource ObjectId / Owner ObjectId 传递到 DX12 GPU Allocation Ledger。
- 对多 Native Resource、VertexBuffer 多 Stream、版本化 Buffer 做 AllocationId 级去重。
- 在 `MemoryDebugService` 中关联 Payload、CPU Owner Allocation、GPU Logical、GPU Physical 数据。
- 将结果接入现有 Memory Insights Overview / CPU / GPU / Snapshots，避免重做 UI 框架。

## Non-goals

- 不重写 `ICpuPayloadProvider`，不以 Allocator 数据取代 Payload。
- 不全面替换 `std::vector` / `std::string`，不要求所有 C++ 分配都进入自研 Allocator。
- 第一阶段不归因 Object 自身及 `std::make_shared` 控制块分配；其分配发生在 Object 构造并生成 ObjectId 之前。
- 不把 `ObjectId` 当作 Asset GUID；不改变已有 Object Identity 语义。
- 不把 `ObjectId` 或 `Object*` 传入底层 Allocator；只传递不透明数值 ID。
- 不把共享 ConstantBuffer Page、Upload/Readback Page、Descriptor Heap 的整块容量重复分摊给每个逻辑对象。
- 不实现 GPU Heap Defragmentation、Residency Manager、RenderGraph Transient Aliasing。
- 不做全引擎所有资产容器迁移；先完成 Mesh 闭环，再评估 Texture / Animation 等后续迁移。
- 不将 Process Private Commit、Working Set、DXGI Residency、Heap Reserved、Payload、Allocation 相加成单一总量。

## Architecture Constraints

### 1. Identity

- `ObjectId` 是进程内运行时对象身份，来自 `Engine/Inc/Framework/Core/Types.h`。
- `kInvalidObjectId == 0` 表示没有对象归属。
- Asset GUID 是跨运行会话的持久资产身份；本任务不以 GUID 替代 Owner ObjectId。
- Allocation 只存储数值 ObjectId，不保存 `Object*`、`Ref<Object>` 或 `Weak<Object>`，不能延长对象生命周期。
- Owner 对象销毁后，CPU Allocation 记录在 Free 前、GPU Allocation 记录在 Fence-safe retirement 前，仍保留原 OwnerId。

### 2. CPU accounting

- `Payload Used / Capacity` 来自资源自身的 `ICpuPayloadProvider`。
- `CPU Requested / Allocator Charge` 来自真实经过 AiluEngine Allocator 的分配。
- Payload 和 Allocation 是不同视角，不能相加。
- Per-Tag 统计使用固定大小数组，Tag 数量由 `EMemoryTag::kCount` 决定；禁止在 Allocate/Deallocate 热路径增加动态 HashMap。
- Per-Owner 明细首版仅在 Debug 的活动 Allocation 记录中提供；Release 不承诺逐 Owner 明细。
- 现有无状态 `HeapAllocator<T, Tag>` 保持语义不变。新增独立的 `OwnedHeapAllocator<T, Tag>` / `OwnedHeapVector`，避免让全部现有容器变成有状态 Allocator。
- Owner-aware allocator 必须正确处理 STL allocator equality / propagation / rebind / copy / move。跨 Owner `swap` 不允许静默发生。
- `Allocator::_actual_size` 当前表示 `requested + AllocHeader + alignment slack`，不能直接称为底层真实物理占用。新增统计必须使用明确名称。

### 3. GPU accounting

- `GpuResource` 默认 Allocation Owner 为自身 `ID()`；只有明确被另一个对象独占持有的子资源才设置 Parent OwnerId。
- Owner 设置必须发生在首次 Native Resource 创建之前；创建后禁止修改归属。
- DX12 Allocator 只保存 opaque `resource_object_id` / `owner_object_id` 数值，不依赖 ObjectRegister。
- 每个 Native Allocation 有唯一 AllocationId；聚合物理字节时以 AllocationId 去重。
- 一个 GpuResource 可以对应多个 Native Resource / Stream / Version；不能假设 `NativeResource()` 返回的第一个指针代表全部物理分配。
- `GpuResourceInventoryEntry::_owner_tag` 当前表示资源分类（如 VertexBuffer / Texture），不得复用为对象 Owner。
- Shared Pool / ConstantBuffer Page 的物理容量只能在 Pool 域统计；逻辑子分配可单独统计，不得把整页容量归给每个 ConstantBuffer。
- 未注册的外部 Native Resource、Swapchain、直接创建的 Staging 等保持 Unowned / Unavailable，禁止推测归属。

### 4. Snapshot and UI

- `CaptureEngineStats` 保持轻量；Owner 明细在 `CaptureEngineInventory` / 手动 Snapshot 等详细路径按需采集。
- 对象汇总是不同统计域的 join，不是统一物理分配账本。
- 每个域独立报告 Available / Partial / Unavailable、截断数量和 Coverage Note。
- Snapshot A/B 使用 ObjectId 仅能保证同一进程会话内身份比较；跨会话需要 Asset GUID，未提供 GUID 时不宣称可比较。
- 不保存所有逐 Allocation 记录到用户 Snapshot；优先保存按 Owner 聚合的有界数据，避免突破现有 Snapshot 存储上限。

## Baseline

以下事实来自 `AiluEngine_Source(6).zip`：

### CPU Payload

- `Engine/Inc/Framework/Common/CpuPayload.h` 已有 `CpuPayloadUsage`、`AddVector`、`AddEntries`、`AddString` 和 `CpuPayloadContext::Claim`。
- Payload 注释明确排除 Object / Allocator / Node overhead、references、GPU / Pool backing。
- `ResourceMgr::CaptureCpuAssetPayloadStats` 遍历 `_global_resources` 与 `_sub_assets`，去重 `Ref<Object>`，调用 `ICpuPayloadProvider`；Default Font 另行加入。
- `CpuAssetPayloadObject::_identity` 当前是字符串（如 `object:<id>`），还没有结构化 `ObjectId` 字段。
- Payload 只覆盖 ResourceMgr 持有对象及明确 provider 数据，不代表进程中全部 Object。

### CPU Allocator

- `HeapAllocator<T, Tag>` 是无状态 allocator，`is_always_equal = true`，现有 copy/move/swap propagation traits 均为 true。
- `HeapVector` 等别名使用该 allocator；`HeapAllocator` 只向 `AllocateHeap` 传递 Size / Alignment / Tag。
- `Allocator::AllocationInfo` 在 Debug 下记录 Requested / Actual / Tag / Thread / Arena / Bin / Source Location，没有 OwnerId。
- `Allocator::CaptureTelemetryStats` 有全局统计，没有 Per-Tag 汇总。
- `_actual_size` 是 allocator 内部请求尺寸（包含 Header 与 Alignment slack）；小尺寸分配还会落到 Bin Block，Page Reserved 是另一个统计域。

### Mesh

- `Mesh` 的大部分长期数据已经使用 `HeapVector<..., EMemoryTag::kResource>`，包括 Geometry、Submesh、Bounds、TriangleData、BVH 和 IndexBuffer 引用数组。
- `SkeletonMesh` 的 Bone Weights / Bone Indices / Previous Vertices 也使用 HeapVector。
- `Mesh::GetCpuPayloadUsage()` / `SkeletonMesh::GetCpuPayloadUsage()` 已存在。
- `ImportedMaterialInfo` 及其 `std::string` / `Vector` 仍使用标准分配器；Payload 可统计已知字符串和容器数据，但这些分配不因此自动进入 AiluEngine Allocator Owner 记录。
- Mesh Copy / Move 已删除，适合将其长期容器绑定到构造时的 ObjectId。

### GPU

- `GpuResource` 继承 `Object`，目前没有 Allocation Owner override。
- `D3DGpuMemoryAllocator` 已记录 AllocationId / HeapId / Offset / Size / Alignment / Kind / Retiring / Fence 等数据，但没有 Resource ObjectId / Owner ObjectId。
- `GpuMemorySnapshot` 在 `include_details=true` 时输出逐 Allocation 记录。
- `D3DBufferFactory` / `D3DTextureFactory` 通过 `CreateResource` 或 `TagCommittedResource` 登记 Managed Native Allocation。
- `D3DVertexBuffer::UploadImpl` 会按 Stream 创建多个 Native Buffer；无参数 `NativeResource()` 只返回第一个 Stream。
- `GpuResourceRegistry::PopulateInventoryEntry` 当前只查询一个 Native Resource；`_owner_tag` 是资源类别，不是对象所有者。

### Memory Insights

- `MemoryInsightsWindow.cpp` 已显示 CPU Payload Type Breakdown、Process / Allocator / DXGI / GPU Heap 指标。
- Overview 当前有 `Scratch / per-tag totals: Unavailable` 占位。
- CPU Panel 已有 Allocator / Pages / Allocations / Events。
- GPU Panel 已有 Resources / Heaps / Pools。
- Snapshot Panel 已捕获 CPU Payload Objects 和 GPU Resource Inventory，但还没有按 ObjectId 关联 CPU Owner Allocation / GPU Physical Allocation。

### Source package limitation

上传的 Source(6) 压缩包只包含 `Engine/` 与 `Editor/` 源码目录，不包含根 CMake、Test、Doc 或构建脚本。M0 必须在实际完整 checkout 中确认测试目标、构建预设和现有 GPU allocator 验收入口；不得根据本计划臆造测试目标名称。

## Target Outcome

最终对每个可归因对象提供一个统一的只读 `ObjectMemorySnapshot`（或等价 DTO）：

| Domain | Fields | Source |
|---|---|---|
| CPU Payload | Used / Capacity / Availability | `ICpuPayloadProvider` |
| CPU Allocation | Requested / Allocator Charge / Count / Tag breakdown | Owner-aware Allocator |
| GPU Logical | Logical Resource Bytes / Resource Count | `GpuResourceInventoryEntry` |
| GPU Physical | Unique Allocation Bytes / Retiring Bytes / Allocation Count | `GpuMemorySnapshot::_allocations` |
| Identity | ObjectId / Name / Type / optional Asset GUID | Object / ResourceMgr |

- 未跟踪数据保持 Unavailable / Partial，不填造 0。
- 物理字节按 AllocationId 去重。
- Payload 与 Allocation、GPU Logical 与 GPU Physical 分列。
- 第一条完整闭环是 Mesh：CPU Payload + CPU Owner Allocation + GPU Logical + GPU Physical。

## Relevant Files

### CPU core
- `Engine/Inc/Framework/Core/Types.h`
- `Engine/Inc/Framework/Common/CpuPayload.h`
- `Engine/Inc/Framework/Common/MemoryTag.h`
- `Engine/Inc/Framework/Common/HeapAllocator.h`
- `Engine/Inc/Framework/Core/Containers/AllocatorContainers.h`
- `Engine/Inc/Framework/Common/Allocator.hpp`
- `Engine/Src/Framework/Common/Allocator.cpp`
- `Engine/Src/Framework/Common/HeapAllocator.cpp`
- `Engine/Inc/Framework/Common/MemoryDebugTypes.h`
- `Engine/Inc/Framework/Common/MemoryTelemetryTypes.h`

### Asset / Mesh
- `Engine/Inc/Framework/Common/ResourceMgr.h`
- `Engine/Src/Framework/Common/ResourceMgr.cpp`
- `Engine/Inc/Render/Mesh.h`
- `Engine/Src/Render/Mesh.cpp`
- `Engine/Inc/Assets/MeshArtifact.h`
- `Engine/Src/Assets/MeshArtifact.cpp`

### GPU
- `Engine/Inc/Render/GpuResource.h`
- `Engine/Src/Render/GpuResource.cpp`
- `Engine/Inc/RHI/DX12/D3DGpuMemoryAllocator.h`
- `Engine/Src/RHI/DX12/D3DGpuMemoryAllocator.cpp`
- `Engine/Inc/RHI/DX12/D3DBufferFactory.h`
- `Engine/Src/RHI/DX12/D3DBufferFactory.cpp`
- `Engine/Inc/RHI/DX12/D3DTextureFactory.h`
- `Engine/Src/RHI/DX12/D3DTextureFactory.cpp`
- `Engine/Src/RHI/DX12/D3DBuffer.cpp`
- `Engine/Src/RHI/DX12/D3DTexture.cpp`
- `Engine/Src/RHI/DX12/D3DDeviceTexture.cpp`

### Memory service / UI
- `Engine/Inc/Framework/Common/MemoryDebugService.h`
- `Engine/Src/Framework/Common/MemoryDebugService.cpp`
- `Editor/Src/Widgets/MemoryInsightsWindow.cpp`
- `Editor/Src/Widgets/MemoryInsightsCpu.cpp`
- `Editor/Src/Widgets/MemoryInsightsGpu.cpp`
- `Editor/Src/Widgets/MemoryInsightsSnapshots.cpp`

## Milestones

| Milestone | Outcome | Depends on |
|---|---|---|
| M0 — Baseline & Contract Audit | Exact allocation / ownership / coverage map and frozen accounting contract | — |
| M1 — CPU Owner Allocation | Per-Tag counters + Owner-aware allocator + Debug owner aggregates | M0 |
| M2 — Mesh Payload / CPU Allocation Join | Mesh persistent containers attributed to Mesh ObjectId; payload row has typed ObjectId | M1 |
| M3 — GPU Owner Attribution | Native allocations carry Resource ObjectId and Owner ObjectId, including streams / versions | M0 |
| M4 — Unified Memory Insights | Object-level joined snapshot, UI, bounded Snapshot A/B, final validation | M1–M3 |

## Current Milestone

M4 — implementation and numerical validation complete; real Light/Dark interaction, screenshots and image review are owned by the user. M0–M3 accepted.

## Progress

- [x] Source(6) inspected.
- [x] Current CPU Payload / Allocator / Mesh / GPU Allocator / Memory Insights baseline recorded.
- [x] Full checkout test/build entry points confirmed.
- [x] M0 audit artifact completed.
- [x] M1–M3 accepted independently; see progress.md and m3-validation-results.md.
- [x] M4 implementation, final Engine/Editor Debug build and numerical validation.
- [ ] M4 real Light/Dark UI acceptance, screenshots and image review (user-owned).
- [ ] Subsequent Owner click, Snapshot split/divider and generic Text auto-wrap follow-ups: source edits complete, combined build deferred by the user.

## Decision Log

1. Keep `ICpuPayloadProvider`; do not replace it with allocator scans.
2. Keep existing stateless `HeapAllocator` semantics; add an explicit owner-aware allocator adapter.
3. Use `ObjectId` as runtime Owner key; never use Object pointers as allocation metadata.
4. Per-Tag totals are fixed-array counters in all builds; Per-Owner allocation details are Debug-only in the first implementation.
5. Mesh is the first CPU owner attribution pilot; do not migrate every asset container.
6. GPU physical owner aggregation is based on the allocator ledger and unique AllocationId, not the first NativeResource returned by a wrapper.
7. Keep shared pools / constant-buffer pages in their existing Pool domain.
8. ObjectId is not a persistent snapshot identity; Asset GUID remains a separate optional persistent key.

## Surprises & Discoveries

- `HeapAllocator` currently advertises `is_always_equal=true`; adding an OwnerId directly to it would silently invalidate its allocator equality / propagation contract. A separate adapter is safer.
- Mesh already uses HeapVector for most large arrays, so CPU owner attribution can be proven without migrating the whole asset system.
- D3DVertexBuffer creates one native resource per stream, while inventory currently queries only the first NativeResource.
- GPU allocator already emits detailed Allocation records; adding two opaque IDs to that ledger is smaller than building a second GPU accounting system.
- Current `_owner_tag` in GPU inventory is a resource category label, not an object owner.
- The uploaded source archive omits the build and test harness; M0 must locate them in the real checkout.

## Validation

- M0: static source audit only; no build.
- M1: allocator unit/smoke tests for Tag counters, owner propagation, allocator traits, allocate/free, failure paths, small/system allocations. One targeted build at milestone end.
- M2: Mesh fixture validates Payload Used/Capacity and Owner Allocation Requested/Charge independently; nested Submesh and SkeletonMesh coverage; one Engine incremental build at milestone end.
- M3: DX12 validation for placed + committed fallback, multiple VertexBuffer streams, version replacement, retiring allocation ownership and Fence collection. One Engine incremental build and targeted GPU validation.
- M4: Memory Insights integration, owner joins, Snapshot A/B same-session identity, truncation / unavailable coverage, Engine + Editor Debug build and one Editor smoke.
- No milestone is accepted on compilation alone; numeric ownership / de-duplication assertions are required.
- Store evidence under the task-specific `TestArtifacts` directory in the full repository, following its AGENTS instructions.

## Known Follow-ups

- Expand Owner-aware containers to Texture / Animation / Skeleton / other high-memory assets after Mesh proves the design.
- Add optional Asset GUID metadata for cross-process snapshot comparison if needed.
- Attribute Object / shared_ptr control-block allocations via an explicit creation context only if the benefit justifies the pre-construction identity problem.
- Decide whether standard-library containers should migrate selectively or remain Payload-only.
- Add explicit ownership for direct external / staging / ray-tracing native allocations only when their lifetime contracts are understood.
- ConstantBuffer logical suballocation attribution can be designed separately; never divide shared page capacity across objects.

## Outcomes

M0–M3 accepted independently. M4 implementation/build/numerical gates passed. The user explicitly took ownership of both-theme real UI interaction,
screenshots and image review; these remain pending and are not reported as PASS. See m4-validation-results.md and m4-user-acceptance.md.

## Resume Protocol

Do not resume automated UI validation unless requested: the user owns that work. Record the user's UI outcome before final M4 acceptance and archiving.

1. Read this README and `progress.md`.
2. Read only the current milestone file.
3. Re-open the exact source files named by that milestone in the current checkout; Source(6) is the baseline, not a substitute for current working-tree changes.
4. Do not assume an earlier milestone is complete unless `progress.md` records its acceptance evidence.
5. Preserve the accounting contract and non-goals. If a contract must change, record the reason and update this README before implementation.
6. After acceptance, update `progress.md`, record changed files / validation / outcomes, then proceed.
