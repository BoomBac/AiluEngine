# M3 — GPU Owner Attribution

## Purpose

把已有 GPU Physical Allocation Ledger 与 GpuResource / Mesh 的 ObjectId 关联，使每一笔受管 Native Allocation 都能回答“属于哪个 Resource Object、由哪个逻辑 Owner 持有”。

## Scope

1. `GpuResource` 增加可选 Allocation OwnerId override，默认归属自身 ObjectId。
2. Mesh 在创建 VertexBuffer / IndexBuffer 时传递 Mesh ObjectId。
3. 将 Resource ObjectId / Owner ObjectId 传入 DX12 GPU allocator request 与 committed tagging。
4. 在 AllocationRecord / GpuAllocationInfo / GpuNativeAllocationInfo 中保留这两个 ID。
5. 覆盖 VertexBuffer 多 Stream、GPUBuffer 版本化 Native Resource、Texture / DeviceTexture 创建路径。
6. GPU Inventory 和 Memory Insights 可以从 AllocationId 追溯到 Resource ObjectId / Owner ObjectId。

## Non-goals

- 不改变 GPU Heap 分配算法。
- 不引入 ObjectRegister 到 DX12 Allocator。
- 不持有 Object* / Ref<Object>。
- 不把 shared ConstantBuffer Page 物理容量分摊给每个 ConstantBuffer。
- 不强行把所有外部 / Staging / Swapchain / Ray Tracing 原生资源纳入本次归因。
- 不将 `_owner_tag` 改造成 Object Owner 字段。

## Architecture Constraints

### A. GpuResource owner contract

建议在 `GpuResource` 增加：

```cpp
ObjectId AllocationOwnerId() const noexcept;
bool SetAllocationOwnerId(ObjectId owner_id);
```

语义：

- 未显式设置时 `AllocationOwnerId() == ID()`。
- 显式 OwnerId 只能在首次 Native Resource materialization 前设置。
- 资源已经 Upload / 创建 Native Resource 后禁止修改 OwnerId。
- OwnerId 是数值，不持有 Owner 对象。
- 一个独占子资源（Mesh VertexBuffer / IndexBuffer）可归属于 Mesh。
- 被多个资产共享的资源默认归属于资源自身，不应随引用它的 Material / Mesh 改写 Owner。

### B. DX12 ledger metadata

在以下 DTO / Record 增加：

- `D3DGpuResourceRequest`: `_resource_object_id`, `_owner_object_id`
- `GpuAllocationInfo`: `_resource_object_id`, `_owner_object_id`
- `State::AllocationRecord`: `_resource_object_id`, `_owner_object_id`
- `NativeAllocationTag`（如用于私有数据验证 / 重建，也需保留相同身份）
- `GpuNativeAllocationInfo`: `_resource_object_id`, `_owner_object_id`

`CreateResource` 与 `TagCommittedResource` 都必须记录 IDs。Retiring 记录保留 IDs，直到 Allocation 真正回收。

### C. Creation path propagation

至少审计并传递以下路径：

- `D3DBufferFactory::CreateBufferResource`
- `D3DGPUBuffer::UploadImpl`
- `D3DGPUBuffer::ApplyUploadVersion`
- `D3DVertexBuffer::UploadImpl` 的每个 Stream
- `D3DIndexBuffer::UploadImpl`
- `D3DTextureFactory::CreateTextureResource`
- `D3DTexture2D` / `D3DCubeMap` / `D3DTexture3D` 通过 `CreateOwnedTextureResource`
- `D3DDeviceTexture::UploadImpl`
- Committed fallback 的 `TagCommittedResource`

每个 Native Allocation 需要：
- Resource ObjectId：创建该 Native Resource 的 GpuResource wrapper ID。
- Owner ObjectId：该 wrapper 的 AllocationOwnerId。

VertexBuffer 多 Stream 使用相同 Resource ObjectId / Owner ObjectId，但每个物理 Native Allocation 有不同 AllocationId。

### D. Inventory / dedup

- `GpuResourceInventoryEntry` 增加 `_object_id` / `_allocation_owner_id`。
- `_owner_tag` 继续表示 VertexBuffer / Texture / GPUBuffer 等分类。
- GPU owner physical aggregate 从 `GpuMemorySnapshot::_allocations` 计算，而不是仅从 `GpuResourceInventoryEntry::_allocation` 的单个 NativeResource 计算。
- 每个 AllocationId 只累计一次。
- 分别汇总 Live / Retiring / Dedicated / Placed；不把 Heap Capacity 当作对象占用。
- `GpuResourceRegistry::PopulateInventoryEntry` 仍可展示主 Native Resource，但不能声称它代表多 Stream 完整物理数据。
- `GpuResourceInventoryEntry::_logical_bytes` 仍表示逻辑资源数据大小；同一 Resource wrapper 只统计一次。
- `GpuMemorySnapshot` 详细记录是完整物理分配来源；`GpuResourceInventory` 是逻辑对象 / 资源来源。

### E. Shared / unowned domains

- ConstantBuffer `GpuResourceManager` Page 是共享 backing；逻辑 ConstantBuffer 可以有 Resource ObjectId，但不能把整页物理字节归给它。
- 直接创建且未进入 `D3DGpuMemoryAllocator` 的 Native Resource 归入 Unowned / Unavailable。
- Direct staging / swapchain / external resources 按当前 coverage note 显示，不推测 Owner。
- Owner 对象销毁后，AllocationRecord 仍保留 ObjectId，直至 Fence-safe collect。

## Baseline

- GPU Allocator 已有 AllocationId、HeapId、Offset、Size、Alignment、Retiring、Fence。
- `GpuNativeAllocationInfo` 没有 ObjectId。
- `GpuResource` 继承 Object，但没有 allocation-owner override。
- `D3DVertexBuffer::UploadImpl` 对每个 stream 分别调用 `CreateOwnedBuffer`。
- `GpuResourceRegistry::PopulateInventoryEntry` 通过无参数 `NativeResource()` 获取一个 Native Resource。
- GPU inventory `_owner_tag` 是资源分类字符串。

## Target Outcome

对于一个 Mesh：
- Mesh ObjectId 是 OwnerId。
- VertexBuffer ObjectId / IndexBuffer ObjectId 各自独立。
- 每个 Vertex Stream / Index Buffer Native Allocation 都能通过 AllocationId 追溯到 Resource ObjectId 和 Mesh OwnerId。
- Owner 汇总按 AllocationId 去重，并能区分 Retiring。
- 不需要 GPU Allocator 持有 Mesh 对象或访问 ObjectRegister。

## Relevant Files

- `Engine/Inc/Render/GpuResource.h`
- `Engine/Src/Render/GpuResource.cpp`
- `Engine/Inc/Framework/Common/MemoryTelemetryTypes.h`
- `Engine/Inc/RHI/DX12/D3DGpuMemoryAllocator.h`
- `Engine/Src/RHI/DX12/D3DGpuMemoryAllocator.cpp`
- `Engine/Inc/RHI/DX12/D3DBufferFactory.h`
- `Engine/Src/RHI/DX12/D3DBufferFactory.cpp`
- `Engine/Inc/RHI/DX12/D3DTextureFactory.h`
- `Engine/Src/RHI/DX12/D3DTextureFactory.cpp`
- `Engine/Src/RHI/DX12/D3DBuffer.cpp`
- `Engine/Src/RHI/DX12/D3DTexture.cpp`
- `Engine/Src/RHI/DX12/D3DDeviceTexture.cpp`
- `Engine/Src/Render/GpuResource.cpp`
- `Engine/Src/Render/Mesh.cpp`

## Milestones

1. Add GpuResource allocation-owner contract.
2. Add ResourceId / OwnerId to DX12 allocation request and record.
3. Propagate IDs through buffer / texture / committed fallback creation.
4. Propagate Mesh OwnerId to its VertexBuffer / IndexBuffer wrappers.
5. Verify multi-stream / versioned allocation ownership and retiring lifetime.
6. Extend inventory and physical allocation DTOs.

## Current Milestone

M3.

## Progress

- [x] GpuResource owner contract.
- [x] DX12 request / record / snapshot fields.
- [x] Buffer creation propagation.
- [x] Texture creation propagation.
- [x] Mesh child resource owner propagation.
- [x] Multi-stream / versioned / retiring tests.
- [x] Inventory owner fields.

## Decision Log

- GPU Allocator receives only opaque numeric IDs.
- Resource ObjectId and Owner ObjectId are distinct fields.
- AllocationId remains the unit of physical deduplication.
- Shared backing resources are not charged repeatedly to logical children.

## Surprises & Discoveries

Record additional native creation paths and any direct `CreateCommittedResource` bypass discovered in the full checkout.

## Validation

1. Create a placed GPU Buffer with Owner A; inspect `GpuMemorySnapshot::_allocations`.
2. Create a committed fallback Buffer / Texture with Owner A; verify owner metadata.
3. Create a Texture whose owner defaults to itself; verify ResourceId == OwnerId.
4. Create a Mesh with multiple vertex streams and multiple submesh index buffers; all native allocations must carry Mesh OwnerId, while each wrapper has its own Resource ObjectId.
5. Replace / version a GPU Buffer; old and new allocations retain the same owner and distinct AllocationIds.
6. Destroy the Owner while child GPU resources are retiring; numeric OwnerId remains in ledger until Fence-safe collect.
7. Verify after collection that retired allocations disappear and no owner metadata remains.
8. Verify external / unregistered native resources remain explicitly unowned / unavailable.
9. Verify shared ConstantBuffer pages are not counted as per-object physical bytes.

Run the focused DX12 allocator validation and one Engine incremental Debug build at milestone end.

## Acceptance Criteria

- [x] All planned factory paths pass ResourceId / OwnerId.
- [x] Multi-stream VertexBuffer allocations are not omitted from owner physical totals.
- [x] GPU snapshot records ResourceId / OwnerId for each managed allocation.
- [x] AllocationId dedup prevents duplicate physical bytes.
- [x] Retiring allocations preserve owner until safe collection.
- [x] No Object pointer / registry dependency is introduced into DX12 allocator.
- [x] Coverage notes distinguish managed and unregistered native resources.

## Known Follow-ups

- Direct RTAS / external / staging native resource attribution if justified.
- Shared ConstantBuffer logical slice attribution.
- Vulkan / other backend implementation of the same opaque owner contract.

## Outcomes

PASS — 2026-12-02. Engine Debug built; GPU Owner smoke 46/0; actual queue GPU-HEAP-LIFETIME 34 checks PASS, D3D12 errors 0. See m3-validation-results.md. User requested stopping after M3; M4 has not started.

## Resume Protocol

M3 accepted. STOP after M3 per user instruction. Resume M4 only on an explicit request, starting with README/progress and M4. Do not expand scope.
