# M4 — Unified Memory Insights

## Purpose

把现有 Payload、CPU Owner Allocation、GPU Logical Resource、GPU Physical Allocation 汇总为 ObjectId 维度的只读 Memory Insights 数据，并完成必要 UI / Snapshot 接入。

## Scope

1. 在 `MemoryDebugService` 详细 Inventory 路径中采集 CPU Owner aggregates。
2. 从 GPU Allocation Ledger 聚合 Owner Physical / Retiring bytes。
3. 将 CPU Payload objects、CPU Owner stats、GPU Resource inventory、GPU Allocation ledger 按 ObjectId 关联。
4. 增加统一 `ObjectMemorySnapshot`（或等价 DTO）。
5. 在 Overview / CPU / GPU / Snapshots 中显示 Owner / Payload / Allocation 数据。
6. 保留统计完整性、Unavailable / Partial 和截断状态。

## Non-goals

- 不重做 Memory Insights UI 架构。
- 不把完整逐 Allocation 记录复制进用户 Snapshot。
- 不将四个统计域相加。
- 不要求 Release 逐 Owner 明细可用。
- 不实现跨进程 ObjectId 对比。
- 不实现自动内存优化 / 自动释放功能。

## Architecture Constraints

### A. Unified object DTO

建议建立：

```cpp
struct ObjectMemorySnapshot
{
    ObjectId _object_id = kInvalidObjectId;
    String _name;
    String _type;
    String _asset_guid; // optional, only when safely resolved

    std::optional<u64> _cpu_payload_used_bytes;
    std::optional<u64> _cpu_payload_capacity_bytes;

    std::optional<u64> _cpu_allocation_requested_bytes;
    std::optional<u64> _cpu_allocator_charge_bytes;
    std::optional<u64> _cpu_allocation_count;

    std::optional<u64> _gpu_logical_bytes;
    std::optional<u64> _gpu_physical_bytes;
    std::optional<u64> _gpu_retiring_bytes;
    std::optional<u64> _gpu_allocation_count;

    String _coverage_note;
};
```

字段可按现有 DTO 复用或调整，但必须保留独立域和可用性信息。

- 不存在 Owner allocation row 不等于确认该对象没有 CPU allocation；可能只是该对象还未迁移到 Owner-aware allocator。
- GPU Physical bytes 只统计 Managed Ledger allocation。
- GPU Logical bytes 来自 GpuResource inventory。
- OwnerId 为 0 的分配放入 Unowned 汇总，不创建 Object row。
- Asset GUID 是可选持久标识，不替代 ObjectId。

### B. Capture cost

- `CaptureEngineStats` 保持快速：全局、Per-Tag、Payload Type、DXGI、GPU Heap summary。
- CPU Owner aggregate 在 `CaptureEngineInventory` / 手动详细采集时生成。
- GPU Owner aggregate 从 `GpuMemorySnapshot::_allocations` 生成。
- Owner aggregation 必须受 `kMemoryInventoryMaxExportLimit` 或明确容量上限约束。
- 如果任一来源被截断，Object row 和整体 Summary 必须标记 Partial。
- 不在每帧 Tick 里扫描所有活动 Allocation。

### C. Join semantics

对每个 ObjectId：

- Payload：从 `CpuAssetPayloadObject` join。
- CPU Allocation：按 OwnerId 聚合 `AllocatorOwnerStats`。
- GPU Logical：按 `GpuResourceInventoryEntry::_allocation_owner_id` 聚合逻辑资源大小。
- GPU Physical：按 `GpuNativeAllocationInfo::_owner_object_id` 聚合唯一 AllocationId。
- GPU Retiring：同样按 OwnerId 聚合，但单独显示。
- Resource ObjectId 与 Owner ObjectId 不同，不能用 ResourceId 代替 OwnerId。

CPU Payload / CPU Allocation、GPU Logical / GPU Physical 均为并列字段，不可相加。

### D. Memory Insights UI

最小必要改动：

1. Overview：
   - 用 Per-Tag counters 替换 `Scratch / per-tag totals: Unavailable` 占位。
   - CPU Payload Type breakdown 保持。
   - 增加 CPU Owner coverage 状态，不把未迁移对象显示成 0 allocation。

2. CPU Memory：
   - 增加 Owner / Asset 视图或等价筛选表。
   - 列：ObjectId、Name、Type、Tag、Payload Used、Payload Capacity、CPU Requested、Allocator Charge、Allocation Count。
   - 单击 Owner 选中并更新 Inspector；双击才筛选并跳转现有 Allocations 表。

3. GPU Memory：
   - Resource 行显示 Resource ObjectId / Allocation OwnerId。
   - Heap Allocation Range 详情显示 AllocationId / Resource ObjectId / Owner ObjectId / Retiring。
   - 同一 Resource ObjectId 可关联多个 Native Allocation（例如 VertexBuffer Streams）。

4. Snapshots：
   - 保存有界的 Owner aggregate rows，不保存完整实时 Allocation map。
   - A/B 在同一进程会话使用 ObjectId 比较。
   - 跨进程比较只有在 Asset GUID 存在且确认语义一致时才允许。
   - Snapshot 容量继续遵守现有上限。

## Baseline

- `MemoryInsightsWindow` Overview 当前有 CPU Payload Type Breakdown 和 per-Tag Unavailable 占位。
- CPU Panel 有 Allocator / Pages / Allocations / Events。
- GPU Panel 有 Resources / Heaps / Pools，Heap Range 可显示 AllocationId。
- Snapshot Panel 已保存 CPU Payload Objects，且可选 CPU Tag 详细统计。
- `EngineMemoryInventorySnapshot` 当前主要包含 `_stats` 与 `_gpu_resources`，还没有 CPU Owner aggregate / unified ObjectMemory rows。

## Target Outcome

用户选中 Mesh 时，能在一个 Object Memory Inspector 中看到：

| Metric | Example | Meaning |
|---|---:|---|
| CPU Payload Used | 18 MiB | provider 报告的有效数据 |
| CPU Payload Capacity | 23 MiB | provider 报告的容器容量 |
| CPU Requested | 23.2 MiB | Owner-aware Allocator 请求 |
| CPU Allocator Charge | 24 MiB | Bin Block / System allocator request |
| GPU Logical | 16 MiB | 逻辑 Resource 大小 |
| GPU Physical | 17 MiB | 唯一 Managed Allocation |
| GPU Retiring | 2 MiB | 尚未完成安全回收的物理 Allocation |

以上仅示例，真实 UI 必须来自遥测；任何未覆盖字段显示 Unavailable / Partial。

## Relevant Files

- `Engine/Inc/Framework/Common/MemoryTelemetryTypes.h`
- `Engine/Inc/Framework/Common/MemoryDebugTypes.h`
- `Engine/Inc/Framework/Common/MemoryDebugService.h`
- `Engine/Src/Framework/Common/MemoryDebugService.cpp`
- `Engine/Src/Framework/Common/ResourceMgr.cpp`
- `Engine/Src/Render/GpuResource.cpp`
- `Editor/Src/Widgets/MemoryInsightsWindow.cpp`
- `Editor/Src/Widgets/MemoryInsightsCpu.cpp`
- `Editor/Src/Widgets/MemoryInsightsGpu.cpp`
- `Editor/Src/Widgets/MemoryInsightsSnapshots.cpp`

## Milestones

1. Add CPU Owner aggregate DTO and on-demand capture.
2. Add GPU Owner aggregate from detailed allocation ledger.
3. Build bounded ObjectId join rows with per-domain availability.
4. Integrate Overview / CPU / GPU / Snapshot UI.
5. Run final integration and correctness validation.

## Current Milestone

M4 implementation/build/numerical validation complete. User-owned real Light/Dark UI acceptance remains pending.

## Progress

- [x] CPU Owner aggregate in EngineMemoryInventorySnapshot.
- [x] GPU Owner aggregate by AllocationId.
- [x] ObjectMemorySnapshot join.
- [x] Overview Per-Tag UI.
- [x] CPU Owner view / filter.
- [x] GPU resource and Heap Range owner details.
- [x] Snapshot A/B owner aggregate.
- [ ] Final Engine + Editor Debug build and smoke.

## Decision Log

- Fast stats remain aggregate-only.
- Detailed Owner scan is explicit / on demand.
- Store aggregate Owner rows in Snapshot, not all allocation records.
- Same-session ObjectId comparability only; optional Asset GUID for persistent comparison.
- The user explicitly owns real interaction, screenshots and image review in both themes. Automated UI work stopped; no visual PASS is claimed.

## Surprises & Discoveries

Record any UI / snapshot size or truncation issue.

## Validation

1. Object row appears when any one of Payload / CPU Allocation / GPU Resource / GPU Allocation domains knows the ObjectId.
2. Missing domain data remains Unavailable, not zero.
3. CPU Payload and CPU Allocation are never summed.
4. GPU Logical and GPU Physical are never summed.
5. GPU physical bytes equal the sum of unique AllocationIds for the Owner.
6. Multi-stream VertexBuffer physical bytes include every managed stream allocation.
7. Retiring bytes remain attributed until allocator collection.
8. Per-Tag totals match allocator counters.
9. Truncation is surfaced and does not masquerade as complete coverage.
10. Snapshot A/B compares same-session ObjectId and exports coverage notes.
11. Editor UI remains responsive with owner details disabled and bounded with details enabled.

Final validation:
- Run focused CPU allocator / Mesh / DX12 owner tests.
- Run Engine Debug build.
- Run Editor Debug build.
- Run one Memory Insights Editor smoke covering Overview, CPU Owner view, GPU Heap Range, Snapshot A/B.
- No Release build required unless a Release-only code path was changed.

## Acceptance Criteria

- [ ] All four domains appear as separate metrics.
- [x] No double counting across ResourceId / AllocationId / Heap / shared Pool.
- [x] ObjectId joins are typed, not string-parsed.
- [x] Owner metadata is numeric and does not extend object lifetime.
- [ ] Missing / partial coverage is visible.
- [x] Snapshot storage remains bounded.
- [ ] Existing Memory Insights pages still function.

## Known Follow-ups

- Broader asset migration to Owner-aware containers.
- Asset GUID cross-process identity.
- Shared ConstantBuffer logical suballocation.
- External Native Resource ownership.
- Per-owner Release telemetry only if a measured need justifies its cost.

## Outcomes

Code, final Engine/Editor Debug build and numerical gates passed (final Integration 37/0). See m4-validation-results.md.
The remaining UI criteria, Editor smoke, screenshots and real image review are user-owned and pending; see m4-user-acceptance.md.

## Resume Protocol

Record the user's UI outcome before final M4 acceptance and archiving. Do not restart automated UI work without a new request.
