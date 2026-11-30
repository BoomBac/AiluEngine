# M1 validation — FreeRangeAllocator

**PASS**. Base: M0 checkpoint `cd0100800ec696b87422d97fa0ec6652a596616c`. Exact stage checkpoint is recorded in progress.md after commit.
Evidence: `F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261130-01/M1/acceptance.json`, per-configuration configure/build/test logs and result JSON.

## API and invariants

`Ailu::FreeRangeAllocator` owns metadata for integer ranges in `[0, capacity)`. It knows no GPU, pointer, fence, owner or lock. Callers serialize access and preserve unique lifetime/generation against ABA; exact offset/size is not a persistent handle. Capacity0 is a fixed empty allocator. Copy and move are deleted.

Allocate/CanAllocate share alignment-aware best-fit search through the size index. Padding remains free; exact fit leaves no empty node. Free accepts only an exact live allocation and coalesces adjacent free ranges. All arithmetic is bounded before addition. Capacity/available/largest/count getters do not scan.

Allocate and Free stage map nodes before publication, preflight destination max_size, then transfer equal-allocator nodes with integral comparators. Metadata allocation or length failures leave state/output unchanged. This uses the existing Page/DescriptorPage dual-index idea; it does not migrate either production path. Explicit `Validate()` scans the complete partition and both indexes only when called by diagnostics/tests. MSVC14.52 xtree node-transfer iterator reparenting was source-reviewed and exercised by the Debug checked-iterator build.

## Actual checks

| Configuration | Fixed cases | Random operations | Runtime checks | Split OOM sites | Free OOM sites | Process |
|---|---|---|---|---|---|---|
| Release | RANGE01–08 |200000 |21018575 |8 |4 |exit0 |
| Debug | RANGE01–08 |200000 |21018621 |11 |6 |exit0 |

Each configuration runs10 seeds ×10000 operations for each of two workloads: small-capacity per-byte bitmap feasibility/coverage; >4GiB sorted interval complement feasibility/best-fit/nonoverlap. Every operation checks capacity, live/free counts, largest free block and the explicit invariant scan; each seed drains completely. The two reference models do not use the production free indexes or alignment bit formula. Failed runs print workload/seed/step and the recent request trace; fixed deterministic generation supports rerun.

Fixed cases cover offset0/exact fit, prefix/suffix/both split, alignments1/256/4KiB/64KiB/4MiB, alignment candidate skip, insufficient contiguous space, left/right/both coalescing, zero/invalid/partial/duplicate/cross-allocation/out-of-bounds releases, `u64` overflow edges and >4GiB/131072-byte statistics. No multi-GiB host allocation occurs.

The independent executable compiles the actual production cpp without linking Engine. Its test-only global new countdown injects bad_alloc at every allocation site through first success, including intermediate split/free metadata; after every failure it validates unchanged state/output, retries and restores all capacity. Debug includes additional STL proxy allocation sites. Tests use throwing Require, not NDEBUG-sensitive assertions. No fault hook or global state was added to production code.

## Commands and build scope

```powershell
$env:AILU_BENCHMARK_ROOT='F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261130-01/optimized'
cmake --preset gpu-memory-benchmark
cmake --build --preset build-gpu-memory-benchmark --target FreeRangeAllocatorSmoke
<task Release test directory>/FreeRangeAllocatorSmoke.exe <M1>/release-result.json
cmake --preset gpu-memory-debug
cmake --build --preset build-debug --target FreeRangeAllocatorSmoke Engine
<task Debug test directory>/FreeRangeAllocatorSmoke.exe <M1>/debug-result.json
```

Release CPU test passed before Debug Engine integration build. Both configure/build/test processes exited0. Compiler19.52.37025 /SDK10.0.26100.0 and private isolated build roots match M0. Release CPU target and Debug CPU+Engine were each built once after the full edit batch. No GPU or unrelated baseline rerun was necessary because no production caller uses the new class yet.

## Gate M1

All four Acceptance Criteria PASS: fixed/random/exception checks in both configurations; synchronized indexes/no zero nodes/coalescing/u64; no DX12/Render/Fence dependencies or production Page behavior change; API/invariants, JSON/logs and checkpoint. No architecture constraint exception. Next stage M2 requires a separate Page/CB lease migration and native QueueGate proof; M1 does not certify those future behaviors.
