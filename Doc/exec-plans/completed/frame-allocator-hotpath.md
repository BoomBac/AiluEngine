# FrameAllocator hot-path optimization

## Purpose
Explain and remove the measured allocation throughput regression without weakening validation, statistics or synchronization.

## Scope / Non-goals
Small LinearAllocator hot-path changes and focused Release comparisons. No business migration, mutex replacement or allocator redesign.

## Architecture Constraints
Retain checked sizes/alignment, stable instance-owned pages, LIFO markers, scratch lifecycle and FrameResource slot/fence retirement.
Keep requested/consumed/reserved/peak counters and FrameAllocator's coherent locked statistics.

## Baseline
Previous single-process median: original Frame 42.69M/s, current Frame 37.90M/s (about 11.2% lower). These are microbenchmark results, not frame time.
Current workspace contains the previous refactor's uncommitted changes; preserve them. Frozen before binary/source/assembly are stored in the evidence root.

## Target Outcome
Explain generated-code differences; retain a small change only if repeated same-workload Release measurements improve Frame throughput with no correctness loss.

## Relevant Files
Engine/{Inc,Src}/Framework/Common/LinearAllocator; Engine/Src/Render/FrameAllocator.cpp; Test/LinearAllocator{Smoke,Benchmark}.cpp.

## Milestones
M1: inspect Release assembly, test minimal candidates, validate CPU/ASAN and build-debug, report paired measurements.

## Current Milestone
M1 complete.

## Progress
- Read owning architecture, sources and original report; saved before executable/source and Release object disassembly.
- Tested current-page-only, inline, equivalent-check/peak-write and padding-accounting candidates; preserved all candidate artifacts.
- Final candidate keeps the mutex/API and all checks/counters, with a short inline current-page path and out-of-line cached-page/growth fallback.
- Added an independent mixed-address/padding/Marker model and raw invalid-input tests; Debug suite passed 11,075 checks.
- Five longer alternating before/after cohorts place optimized Frame at the original Frame control's throughput; full Debug/ASAN checks passed.

## Decision Log
- Use optimized CPU-only production-source microbenchmarks and before/after/before repeats; do not infer whole-frame gains.
- Preserve validation and counters; use assembly and controlled variants to distinguish mechanism from timing noise.
- Keep Consumed as Requested + live Padding; update Padding only when nonzero and Peak only when it increases.
- Combine capacity checks only after proving size + align - 1 cannot overflow. Retain explicit requested-byte overflow checking via unsigned carry.

## Surprises & Discoveries
Fresh baseline differs from the earlier run, so use paired comparisons and report observed variability.
Short runs showed scheduling/clock noise large enough to make individual candidate percentages unreliable. Extended each sample to 8,388,608 allocations,
kept seven samples/process, alternated five before/after cohorts, and fixed task-only affinity to logical processor 4 and AboveNormal priority.
These process settings end with the task-owned driver; no system-wide profiling settings changed.

## Validation
- Debug CPU: **11,075 checks, zero failures**, including all original cases and new exact mixed padding / nested statistics / overflow checks.
- Full `cmake --build --preset build-debug -- /p:LinkIncremental=false` **passed** (Engine/Editor/default targets).
- AddressSanitizer: **11,075 checks, zero failures**, with only the expected impossible-size allocation warning.
- Engine DLL exports retain public Allocate and include AllocateSlow for non-inline/cold calls; source-level public interfaces are unchanged.
- `git diff --check` and 160-column checks passed. Final source/assembly/binary hashes are under `final/`.
- Release: fresh identical CPU-only harnesses compiled the frozen pre-optimization source and final source, without LTO or Engine DLL dependencies.
- Evidence: `F:/AiluEngine/TestArtifacts/FrameAllocatorHotPath_20261130/`.

### Diagnosis from actual optimized instructions
1. Before: Frame Allocate holds one mutex, then unconditionally calls the other translation unit's Linear Allocate. Linear Allocate has its own
   register-save/restore and return sequence. After: checked current-page allocation is inline within that same lock; only a miss calls AllocateSlow.
2. Before: even a current-page hit calculates `vector<Page>::size()` and enters the scan loop. With 24-byte Page records, MSVC generates a multiply
   by a reciprocal plus shifts/sign correction for the vector length. It also writes the unchanged current-page index on each successful allocation.
   After: the hot path tests only vector emptiness and the current Page; vector-length calculation, scanning and index changes stay on the slow path.
3. Before: every allocation writes Requested, full Consumed and Peak (even unchanged Peak). After: Requested is updated normally; live Padding is
   updated only when needed; Peak is written only on growth. Consumed remains exact and immediately queryable as Requested + Padding.
4. The equivalent overflow/capacity expressions avoid repeated arithmetic. Zero/invalid alignment, raw/typed size overflow, requested-stat overflow,
   backing allocation failure and page bounds checks remain in force. There was no second mutex or warm backing allocation to eliminate.

The short ablations support the combined direction, but do not establish additive per-instruction cost percentages; no VS sampled-stack timing
or whole-engine frame-time claim is made for these nanosecond allocation paths.

### Equivalence of checks and statistics
- For valid power-of-two align, padding is in [0, align - 1]. Entry checks size <= UINT64_MAX - (align - 1), so size + padding cannot overflow.
  Thus `size + padding <= page_size - old_offset` is equivalent to the old two capacity checks and also bounds new offset arithmetic.
- `new_used = old_used + size; new_used < old_used` detects exactly the same unsigned addition overflow as the previous subtraction-form guard.
- Old Consumed increments by `new_offset + size - old_offset = size + padding`. New Requested + Padding therefore has exactly the same value.
  Both are bounded by retained page capacity. Reset clears both parts; Marker records logical Consumed and Requested;
  Rewind restores Padding = marker.Consumed - marker.Requested. Lifetime Peak, LIFO validation and Trim rules are unchanged.

### Longer Release comparison
Intel Core i7-8700 / MSVC 14.50 / optimized CPU executable, 8,388,608 allocations per sample, seven-sample median per process,
five independent processes per version in alternating order. Batch/reset interval: 1,024. Each allocation has a volatile write/read.
The mixed case cycles sizes {1,7,31,65,3,127,128,15}, alignments {1,8,16,64,4,256,32,8} and exercises real padding.
Table values are medians of the five process medians, in million allocations/s.

| Harness/source | Original Frame control | Refactored Frame | Mixed original control | Mixed refactored Frame |
| --- | ---: | ---: | ---: | ---: |
| Frozen before optimization | 46.76 | 39.01 | 47.32 | 40.47 |
| Final optimization | 46.22 | 46.79 | 46.40 | 46.64 |

Versus frozen refactored Frame, the final code improves about 19.9% for 64B/16B and 15.2% for mixed requests.
Versus the same-process original control, final differences are about +1.2% and +0.5%, smaller than observed run variation;
the earlier regression is no longer measurable as a stable deficit in these cases. Final 64B Frame process medians range 44.54–48.10M/s;
do not treat the small positive control difference as a proven speedup over the original allocator.
All runs retain 4 MiB Frame pages, one initial page and zero steady-state page growth. Raw data/builds/driver are under `long/`;
`long/summary.json` and `long/paired.log` contain every run. Short candidate diagnostics remain under `paired/` and their stage directories.

## Known Follow-ups
None in scope beyond the measured allocator hot path.

## Outcomes
Completed: the regression is reduced to observed run variation for both fixed and mixed workloads, with all checks and logical statistics retained.
Production changes are limited to LinearAllocator.h/.cpp; FrameAllocator locking and callers are unchanged.
Tests add mixed workloads and independent exact-statistics checks. Inline code adds a small header/code-size tradeoff and normal dependent recompilation.

## Resume Protocol
M1 is complete. Read this report and evidence for any separately requested follow-up; do not extend into business migration implicitly.
