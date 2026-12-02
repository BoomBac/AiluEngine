# M1 — CPU Owner Allocation

## Purpose

让 AiluEngine Allocator 同时支持固定 Per-Tag 统计和 Debug Per-Owner 统计，为对象拥有的长期容器提供显式 Owner-aware STL Allocator。

## Scope

1. 增加 Per-Tag 实时计数。
2. 新增 `OwnedHeapAllocator<T, Tag>` / `OwnedHeapVector`。
3. 将 OwnerId 传递到 `Allocator::Allocate`。
4. Debug AllocationInfo / Snapshot / Event 保存 OwnerId。
5. 提供按 OwnerId + Tag 聚合的 Debug 统计。
6. 保持当前无状态 `HeapAllocator` 语义完全不变。

## Non-goals

- 不迁移 Mesh 或其他资产容器（由 M2 完成）。
- 不改变现有 `HeapVector` 类型。
- 不为每个 Object 创建独立 Arena / Page / Allocator。
- 不在 Release 增加动态 per-owner HashMap。
- 不把 `Allocator::_actual_size` 直接改名为“物理实际占用”。
- 不统计 std::allocator / CRT 分配，除非调用方显式改用 Owner-aware allocator。

## Architecture Constraints

### A. Per-Tag

- `EMemoryTag` 是固定枚举；使用 `std::array<..., EMemoryTag::kCount>`。
- 统计字段建议至少包含：
  - active requested bytes
  - active allocator charge bytes
  - active allocation count
  - total allocation count
  - total free count
  - peak requested bytes
- 计数在已有 Allocator `_mutex` 保护下更新，不新增热路径动态容器或额外全局锁。
- Allocate 失败不增加计数；Deallocate 只对有效活跃分配扣减；Invalid / Double Free 不得污染 Tag totals。
- `AllocatorTelemetryStats` 提供 Per-Tag 固定数组，供 Overview 轻量读取。

### B. Owner-aware allocator

新增独立 adapter，不修改当前 `HeapAllocator<T, Tag>`：

```cpp
template<typename T, EMemoryTag Tag = EMemoryTag::kDefault>
class OwnedHeapAllocator;
```

建议配套：

```cpp
template<typename T, EMemoryTag Tag = EMemoryTag::kDefault>
using OwnedHeapVector = std::vector<T, OwnedHeapAllocator<T, Tag>>;
```

Allocator 持有 `ObjectId _owner_id`，通过独立 DLL bridge：

```cpp
void *AllocateOwnedHeap(std::size_t bytes, std::size_t alignment,
                        EMemoryTag tag, ObjectId owner_id);
```

传入 `Allocator::Allocate` 的 OwnerId 是纯数值，不得依赖 Object / ResourceMgr / ObjectRegister。

### C. STL allocator traits

必须显式实现并测试：

- `value_type` / `rebind` / converting constructor。
- `is_always_equal = false_type`。
- equality 比较 Tag + OwnerId。
- `propagate_on_container_copy_assignment = false_type`。
- `propagate_on_container_move_assignment = false_type`。
- `propagate_on_container_swap = false_type`。
- `select_on_container_copy_construction()` 不得让新副本继承源对象 OwnerId；返回无 Owner 的 allocator，或提供明确的新 Owner 构造路径。
- 不允许不同 Owner 的容器直接 `swap`；审计现有调用点，必要时使用目标 Owner allocator 重新分配元素。
- 不同 Owner 的 move assignment 必须保留目标 allocator，并由标准容器按目标 allocator 重新分配；不得把源 OwnerId 偷渡到目标对象。
- 同 Owner 的 move / reallocation 应能正常接管存储。

### D. Allocation metadata

- `Allocator::AllocationInfo` 在 Debug 增加 `_owner_id`。
- `AllocatorAllocationSnapshot` / `MemoryDebugEvent` 增加 `_owner_id`。
- 增加 `_allocator_charge_bytes`，名称必须准确：
  - small allocation：Bin Block Size；
  - system allocation：Allocator 向系统分配 API 请求的 `allocation_size`。
- `_allocator_charge_bytes` 不等于 Page Reserved，也不等于 OS 实际 Commit。
- Debug `CaptureOwnerStats` 按 `(OwnerId, Tag)` 聚合 Requested / Allocator Charge / Count。
- OwnerId 为 `kInvalidObjectId` 的分配归入 Unowned，不进入对象行。
- Release 不承诺逐 Owner 明细；Per-Tag 统计仍可用。

## Baseline

- `HeapAllocator` 当前 `is_always_equal=true`，不能直接加入 OwnerId 后保留原 traits。
- `Allocator::_allocations` 仅在 Debug 维护。
- `Allocator::_actual_size` 当前是 `size + sizeof(AllocHeader) + align - 1`。
- `Allocator::CaptureTelemetryStats` 目前没有 Per-Tag 统计。

## Target Outcome

- 默认 HeapAllocator 的行为和性能路径不变。
- OwnedHeapAllocator 的每个 allocation 能在 Debug 中回溯 OwnerId。
- Per-Tag counters 在 Debug / Release 都正确。
- Owner 聚合不需要每帧遍历所有 allocations；只在显式详细采集时扫描 Debug AllocationInfo。

## Relevant Files

- `Engine/Inc/Framework/Common/HeapAllocator.h`
- `Engine/Src/Framework/Common/HeapAllocator.cpp`
- `Engine/Inc/Framework/Common/Allocator.hpp`
- `Engine/Src/Framework/Common/Allocator.cpp`
- `Engine/Inc/Framework/Common/MemoryDebugTypes.h`
- `Engine/Inc/Framework/Common/MemoryTelemetryTypes.h`
- `Engine/Inc/Framework/Common/MemoryTag.h`
- `Engine/Inc/Framework/Core/Containers/AllocatorContainers.h`

## Milestones

1. Add owner-aware bridge and allocator adapter.
2. Add Per-Tag fixed counters and telemetry export.
3. Add Debug OwnerId allocation records / events / snapshots.
4. Add on-demand Owner + Tag aggregation.
5. Add focused allocator tests.

## Current Milestone

M1.

## Progress

- [x] OwnedHeapAllocator implementation.
- [x] STL traits and cross-owner move/copy tests.
- [x] Per-Tag counters.
- [x] Debug owner metadata and aggregate.
- [x] Targeted build / tests.

## Decision Log

- Existing HeapAllocator remains stateless and source-compatible.
- Owner metadata is not stored as an Object pointer.
- Owner-level aggregation is Debug-only initially.
- Per-Tag counters use fixed arrays and the existing allocator lock.

## Surprises & Discoveries

Record allocator trait or lock-order issues discovered during implementation.

## Validation

Required tests:

1. Default HeapAllocator has invalid OwnerId and retains existing equality semantics.
2. Owned allocator allocates under Owner A and Owner B independently.
3. Vector growth preserves OwnerId.
4. Same-owner move assignment can transfer storage.
5. Cross-owner move assignment keeps destination OwnerId and reattributes new allocation to destination.
6. Copy construction does not accidentally attribute destination allocation to source OwnerId.
7. Cross-owner swap is rejected / not used.
8. Small Bin and system allocation update Per-Tag Requested / Charge / Count correctly.
9. Failed allocation, invalid free, double free do not corrupt counters.
10. Debug owner aggregation equals the sum of its active allocation records.

Run focused tests, then one targeted Engine Debug build at the end of M1. Do not rebuild after every helper change.

## Acceptance Criteria

- [x] Existing HeapAllocator traits and behavior unchanged.
- [x] Owner-aware allocator passes the full trait / move / copy test matrix.
- [x] Per-Tag active bytes and counts match global totals when summing all tags (excluding any explicitly untagged system paths).
- [x] Debug OwnerId is visible in allocation snapshots and events.
- [x] Owner aggregation is opt-in / detailed and does not add per-allocation dynamic map work in Release.
- [x] No Object pointer or ObjectRegister dependency in Allocator.

## Known Follow-ups

- M2 migrates Mesh persistent vectors.
- Other asset classes remain unowned until explicitly migrated.
- Object / shared_ptr control block allocation remains outside per-owner coverage.

## Outcomes

PASS — 2026-12-02: Engine Debug build, MemoryOwnerAllocatorSmoke 42 checks / 0 failures; AllocatorAdaptersSmoke 1711 checks / 0 failures. Evidence under F:/AiluEngine/TestArtifacts/MemoryAccounting_20261202/M1/. Debug numeric acceptance only; Release owner unavailability source-reviewed, no Release runtime claim.

## Resume Protocol

After M1 acceptance, update progress and proceed to M2. If allocator traits require changing existing HeapAllocator, stop and redesign; do not silently alter its semantics.
