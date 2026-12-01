# LinearAllocator infrastructure refactor

## Purpose
Extract the paged frame allocation mechanism for reuse by frame and thread scratch memory.

## Scope / Non-goals
LinearAllocator, FrameAllocator composition, ScratchScope, minimal diagnostics, CPU tests and Release microbenchmark.
No business call-site migration, shared PagePool, STL adapter, GPU allocator or general allocator redesign.

## Architecture Constraints
Pages use AL_ALLOC_TAG / AL_FREE and remain instance-owned. LinearAllocator has no synchronization or object destruction.
FrameResourceManager slot/fence/worker retirement is unchanged. Shutdown requires worker drain before releasing scratch instances.

## Baseline
Clean checkout. FrameAllocator eagerly allocates 4 MiB, checks only the next cached page, and reads/writes last-frame outside its mutex.
Underlying Allocator currently dereferences failed system allocations; a minimal failure guard is required for safe page allocation failure.

## Target Outcome
Lazy stable pages, correct alignment/overflow handling, cached-page scan, strict LIFO markers, explicit safe trim,
thread scratch reuse without warm-path heap allocation or locking, coherent frame statistics.

## Relevant Files
Engine/{Inc,Src}/Framework/Common/{LinearAllocator,ScratchAllocator,Allocator}; Engine/{Inc,Src}/Render/FrameAllocator;
Engine/Src/Render/FrameResource.cpp; Test/LinearAllocator*; Doc/architecture/threading.md.

## Milestones
M1 (single acceptance unit): implement infrastructure, CPU correctness/lifecycle tests, Debug build, Release benchmark and report.

## Current Milestone
M1 complete.

## Progress
- Source ownership, allocation macros, diagnostics and runtime shutdown boundaries inspected.
- CPU test/benchmark implementation delegated in parallel; implementation remains scoped to allocator infrastructure.
- LinearAllocator, FrameAllocator composition and scratch registry/RAII scopes implemented; original paging code removed from FrameAllocator.
- Frame telemetry preserves existing counters and adds consumed/peak in pool notes, without registering suballocations as backing allocations.
- Independent source review completed; fixed registration generation recheck and limited Rewind work to touched pages.
- Independent CPU/ASAN suites, standalone CMake CPU target and full build-debug passed; optimized benchmark completed after compilation stopped.

## Decision Log
- Markers are opaque, single-use LIFO tokens; no dynamic marker stack. Reset invalidates all tokens.
- Trim refuses live markers and frees only pages with no current allocations.
- Scratch registry owns instances; trivial TLS stores only pointer/generation. Registry teardown precedes Allocator leak reporting.
- Requested, consumed, reserved and lifetime peak-requested statistics remain separate; suballocations are not general allocator records.

## Surprises & Discoveries
- Referenced Doc/exec-plans/TEMPLATE.md is absent; this file follows the prescribed sections directly.
- Thread registration rechecks generation under the registry lock; shutdown still requires all users joined before releasing borrowed instances.
- Initial build compiled sources but Engine link failed with LNK1000/C000007F when F: free space reached zero. Removed only the failed build's
  regenerable Engine_d.ilk cache and retried with `/p:LinkIncremental=false`; Engine subsequently linked successfully.

## Validation
- Independent Debug CPU suite: **10,680 checks, zero failures**, compiling the real Allocator/LinearAllocator/ScratchAllocator/FrameAllocator sources.
- The same suite with MSVC AddressSanitizer: **10,680 checks, zero failures**, no illegal-access report. The intentional impossible-size allocation
  emitted the expected allocation-failure warning (`ASAN_OPTIONS=allocator_may_return_null=1`).
- Warm 10,000-scope loop records zero new general Allocator allocations and zero ordinary C++ heap allocations; retained pages are reused.
- Debug leak messages are captured by the test logger and asserted absent after automatic worker-scratch cleanup at Allocator shutdown.
- Full build-debug **passed**, including Engine and Editor compile/link; retry command: `cmake --build --preset build-debug -- /p:LinkIncremental=false`.
- Repository test target also **passed**: `cmake --build --preset build-debug --target LinearAllocatorSmoke -- /p:LinkIncremental=false`,
  followed by the generated `LinearAllocatorSmoke.exe` (10,680 checks, zero failures).
- Independent optimized benchmark **passed**, compiled directly from production CPU sources without an Engine DLL:
  `cmake --build --preset build-release --target LinearAllocatorBenchmark` (only this CPU target, no full Release Engine build).
- `git diff --check` passed; new/changed allocator and test C++ lines remain within 160 columns.
- Evidence root: `F:/AiluEngine/TestArtifacts/LinearAllocator_20261130/`; CPU logs: `standalone-debug-direct/smoke.log`, `standalone-asan/smoke.log`.

### Release performance
Intel Core i7-8700, MSVC 14.50, Release optimized CPU executable. Each sample performs 1,048,576 allocations of 64 bytes at alignment 16;
results are the median of seven samples after warm-up. Batch size is 1,024. Every allocation is written/read through volatile access.
The legacy copy preserves the original allocation/reset hot path, mutex and requested-byte accounting, with no-inline calls matching the
original separate translation-unit boundary. No engine compiler workload was running during the final measurement.

| Path | Million allocations/s | Cold page allocations | Warm page allocations | Stable page reservation |
| --- | ---: | ---: | ---: | ---: |
| Original Frame baseline copy | 42.69 | 1 | 0 | 4 MiB |
| Current FrameAllocator | 37.90 | 1 | 0 | 4 MiB |
| ScratchScope, one scope per batch | 169.38 | 1 | 0 | 256 KiB |
| ScratchScope, one scope per allocation | 83.42 | 1 retained from batch | 0 | 256 KiB |
| malloc/free, batch lifetime | 15.42 | n/a | n/a | n/a |
| malloc/free, per-allocation lifetime | 17.71 | n/a | n/a | n/a |

FrameAllocator throughput is about 11.2% lower in this microbenchmark; the new path adds composition, validation and consumed/peak accounting.
The result does not isolate each cost and is not a frame-time measurement. Scratch's smaller reservation reflects its configured page size.
Heap reservation is not exposed by this harness; CSV zeros for the heap mean untracked, not zero CRT backing memory.
CSV/log: `benchmark-release.csv`, `benchmark-release.log`; original failed link and successful retry logs are retained beside them.

## Known Follow-ups
Business migration is explicitly deferred.
The measured throughput regression was subsequently addressed by the small hot-path optimization documented in
[frame-allocator-hotpath.md](frame-allocator-hotpath.md). The original measurements above remain historical evidence; no business migration was started.

## Outcomes
Infrastructure refactor completed, with no correctness failure observed in the CPU/ASAN suites.

### Final interface and files
- `Framework/Common/LinearAllocator.h/.cpp`: configurable page size/tag, lazy stable pages, checked raw/typed Allocate, Reset,
  bool Trim, opaque Mark/bool Rewind, PageSize/UsedSize/ConsumedSize/TotalSize/PeakUsage/PageCount/PageGrowthCount.
- `Framework/Common/ScratchAllocator.h/.cpp`: Get/Initialize/ShutdownThreadScratchAllocator and noncopyable/nonmovable ScratchScope;
  allocator lifecycle hooks release registry-owned instances before general allocator teardown. Explicit LinearAllocator injection is supported.
- `Render/FrameAllocator.h/.cpp`: existing allocation/reset/frame/stats API preserved, 4 MiB default; synchronized composition and expanded stats.
- `Framework/Common/Allocator.cpp`: scratch lifecycle hooks and minimal guards for failed backing system/slab allocations.
- `Render/FrameResource.cpp`: original pool diagnostics retained, consumed/peak exposed in notes. Slot/fence/CPU-worker retirement is unchanged.
- `Test/LinearAllocatorSmoke.cpp`, `LinearAllocatorBenchmark.cpp`, `LinearAllocatorTestSupport.cpp`, `BuildLinearAllocatorTests.ps1`,
  and Test/CMakeLists.txt: independent CPU regression suite, optimized baseline comparison and repeatable runner. Only logger/assert plumbing is stubbed.
- `Doc/architecture/threading.md` and `runtime-lifecycle.md`: current ownership, statistics and shutdown contracts documented.

### Lifetime and behavior contracts
Allocate returns raw storage only; no constructors/destructors are called. Zero size, invalid alignment and failed/overflowing requests return nullptr.
Zero page size is normalized to one byte. Reset retains pages and invalidates markers; peak and page-growth counters remain lifetime high-water/cumulative values.
Markers are single-use LIFO tokens. Invalid rewind or Trim with live markers returns false and asserts in Debug. Trim only frees currently empty pages.
Owners must end scopes and join all users before scratch/global allocator shutdown; custom LinearAllocator owners release their instances before Allocator shutdown.
Scratch memory cannot outlive its scope or escape into asynchronous/cross-frame storage. Registered exited-thread instances are retained until explicit
thread cleanup or global shutdown. Warm Scratch allocation/rewind has no heap allocation or lock; cold registration/growth and explicit cleanup can allocate/lock.

## Resume Protocol
M1 is complete and archived. Read this report and current allocator/threading sources for any separately requested follow-up; do not begin business migration implicitly.
