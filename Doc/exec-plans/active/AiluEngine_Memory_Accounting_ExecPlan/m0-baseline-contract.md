# M0 — Baseline & Contract Audit

## Purpose

在修改代码前确认当前完整 checkout 的实际分配路径、Owner 生命周期、Payload 覆盖范围和 GPU Native 创建路径。冻结统计契约，避免后续按错误假设实现。

## Scope

- 在完整仓库确认 Source(6) 后是否存在额外修改。
- 审计 CPU Allocator、HeapAllocator、HeapVector、Mesh Payload。
- 审计所有 GPU allocator request / committed tagging 调用路径。
- 确认 Memory Insights / Snapshot 当前采集频率与详细采集入口。
- 输出 Owner propagation map 和 coverage matrix。

## Non-goals

- 不修改代码。
- 不运行全量编译。
- 不设计新的 Memory Manager。
- 不迁移容器。
- 不为缺失测试入口臆造测试 target。

## Architecture Constraints

- `ObjectId` 是进程内运行时 ID，`kInvalidObjectId == 0`。
- Asset GUID 不替代 ObjectId。
- Payload 和 Allocation 不能相加。
- GPU Physical Allocation 必须按 AllocationId 去重。
- 不保存 Object 指针到 allocator metadata。
- 现有 HeapAllocator traits 不可在未审计所有容器操作前改变。

## Baseline

Source(6) 中的关键路径：

```text
HeapVector
  -> HeapAllocator<T, Tag>
  -> Memory::AllocateHeap(bytes, alignment, tag)
  -> Allocator::Allocate(..., tag)
  -> Debug AllocationInfo (only _DEBUG)

ResourceMgr
  -> ICpuPayloadProvider
  -> CpuPayloadUsage
  -> CpuAssetPayloadObject (identity string)

GpuResource
  -> DX12 factory
  -> D3DGpuMemoryAllocator::CreateResource / TagCommittedResource
  -> GpuMemorySnapshot::_allocations
```

目前三个 Owner 断点：

1. CPU HeapAllocator 没有 OwnerId。
2. CpuAssetPayloadObject 只有 string identity，没有 typed ObjectId。
3. GPU AllocationRecord / GpuNativeAllocationInfo 没有 Resource ObjectId / Owner ObjectId。

## Target Outcome

M0 交付一份审计记录，至少包含：

1. 完整 checkout 的 build preset、相关测试 target、DX12 GPU allocator 测试入口。
2. `HeapAllocator` 的 allocator traits、所有 `HeapVector` move / swap / copy 用法审计。
3. Mesh 所有长期容器及嵌套 Submesh 的构造、赋值和导入路径。
4. 所有 `D3DGpuResourceRequest`、`TagCommittedResource`、`CreateBufferResource`、`CreateTextureResource` 调用点。
5. GPU Resource 多 Native / 多 Stream / versioned native allocation 清单。
6. 当前可被 Payload 覆盖但未走自研 Allocator 的标准容器清单。
7. 未注册 Native / shared Pool / staging / swapchain 的统计边界。

## Relevant Files

- `Engine/Inc/Framework/Core/Types.h`
- `Engine/Inc/Framework/Common/CpuPayload.h`
- `Engine/Inc/Framework/Common/HeapAllocator.h`
- `Engine/Inc/Framework/Core/Containers/AllocatorContainers.h`
- `Engine/Inc/Framework/Common/Allocator.hpp`
- `Engine/Src/Framework/Common/Allocator.cpp`
- `Engine/Inc/Render/Mesh.h`
- `Engine/Src/Render/Mesh.cpp`
- `Engine/Src/RHI/DX12/D3DGpuMemoryAllocator.cpp`
- `Engine/Src/RHI/DX12/D3DBuffer.cpp`
- `Engine/Src/RHI/DX12/D3DTexture.cpp`
- `Editor/Src/Widgets/MemoryInsightsWindow.cpp`

## Milestones

M0 is a single audit milestone:

1. Confirm full checkout baseline.
2. Enumerate all CPU and GPU allocation paths.
3. Verify the Owner propagation API can be applied without changing current HeapAllocator semantics.
4. Freeze M1–M4 interface contracts.

## Current Milestone

M0.

## Progress

- [x] Build/test entry points confirmed.
- [x] HeapAllocator traits and operations audited.
- [x] Mesh nested container ownership paths audited.
- [x] DX12 resource creation and committed registration paths audited.
- [x] GPU multi-native coverage documented.
- [x] M0 audit summary written to `progress.md`.

## Decision Log

- Keep the existing `HeapAllocator` unchanged.
- Implement a separate `OwnedHeapAllocator` adapter for long-lived object-owned containers.
- `GpuResource` may hold an optional allocation-owner override; Object itself does not gain another owner field.
- Do not attribute shared ConstantBuffer page capacity to each ConstantBuffer.

## Surprises & Discoveries

Record any source divergence from Source(6), especially additional allocator or native resource creation paths.

## Validation

- Static source audit only.
- No build required.
- M0 passes only when every known allocation entry point is either covered by the planned owner propagation or explicitly marked Unowned / Out of Scope.

## Acceptance Criteria

- [x] No unknown `D3DGpuResourceRequest` creation path remains.
- [x] No unknown `TagCommittedResource` path remains.
- [x] `D3DVertexBuffer` stream creation and `D3DGPUBuffer` version creation are accounted for.
- [x] Mesh nested Submesh index storage and all persistent vectors have an owner propagation strategy.
- [x] Standard containers that remain outside HeapAllocator are explicitly documented as Payload-only / untracked Allocation.
- [x] Test/build commands are grounded in the actual checkout.

## Known Follow-ups

Any newly discovered direct native creation path is either added to M3 or explicitly documented as unavailable.

## Outcomes

PASS — static audit, 2026-12-02. See m0-audit-results.md for creation map, coverage matrix and actual build/test entry points.

## Resume Protocol

When accepted, update progress and begin M1. Do not read M2–M4 in detail until their dependencies are accepted.
