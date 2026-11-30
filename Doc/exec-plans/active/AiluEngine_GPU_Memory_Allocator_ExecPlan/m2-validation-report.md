# M2 validation — Upload Page migration

**Technical PASS (Debug, 2026-12-01).** Base: M1 checkpoint 0ea24ffd4ff184350a1a0ffdec17998783f7f625.
Stage checkpoint and final offline CSV/hash index are recorded by the coordinator in progress.md.

Evidence root: F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261130-01/M2/.
Accepted cohort: native-final-cohort.json; table paths below are under native-final/.
Only this final cohort is accepted for the final implementation.

## Implemented scope

GpuResourceManager owns stable shared UPLOAD pages containing the M1 FreeRangeAllocator; the old RHI Page algorithm/files are removed.
Only UPLOAD and explicit 256-byte alignment are accepted. Sizes/IDs/counters are u64 with checked rounding; the default page is 2 MiB,
and a legal larger request receives a sufficiently large aligned page. Native Width equals range capacity.
The complete Page owns Map state and COM. Initialization happens after an outer Page owner exists; initialization/publication failure
and discarded-page final Unmap/COM release occur after the pool mutex unlocks.

Move-only Allocation tokens hold exact slices/pages. Manager records hold weak tokens plus exact ranges.
D3DConstantBuffer records its token in D3DCommandBuffer before emitting the root CBV.
Existing cancellation or actual Fence-ready cleanup releases command leases; executed work without a successful Signal stays pinned.
Only expired tokens allow range reuse. ReleaseSpace retains at most two empty default pages and drops empty oversized pages,
without frame-age retirement or a new GPU wait. ConstBufferPool requires exclusive storage-token ownership as well as completed-slot availability.

These are logical slices inside committed UPLOAD buffers, not DEFAULT heaps/placed resources.
UploadBuffer linear allocation, DescriptorPage, RenderGraph physical allocation, readback, DXR and SDK-owned storage remain outside this migration.

## Accepted native runs

| Directory | Native case / iterations | GBV | Result |
|---|---|---|---|
| upload-page | UPLOAD-PAGE / 1 | off | PASS |
| upload-page-gbv | UPLOAD-PAGE / 1 | on | PASS |
| buffer-pool | BUFFER-POOL / 1 | off | PASS |
| buffer-dynamic | BUFFER-DYNAMIC / 1 | off | PASS |
| buffer-readback | BUFFER-READBACK / 12 | off | PASS |
| cmd-worker | CMD-WORKER / 12 | off | PASS |
| state-submit-failure | STATE-SUBMIT-FAILURE / 1 | off | PASS |

All seven processes exited 0 without timeout. Their result.json files report Debug Layer enabled, errors=0,
and complete callback/message evidence through teardown. Each directory preserves the exact command, binary hashes in run-summary.json,
result/debug messages, stdout/stderr and workspace integrity. The Git SHA in run-summary.json is the pre-change M1 base;
pair it with the M2 source manifest/checkpoint.

Both Upload Page runs independently report:

| Measure | Observed per run |
|---|---:|
| PAGE cases / checks | 7 / 2669 |
| Guarded logical slice allocations | 2048 |
| Concurrent logical slice allocations | 4096 |
| Peak native pages during guard workload | 1 |
| Released large allocation bytes | 2097152 |
| GPU readback words checked by native fixture | 384 |
| Injected allocation failures | 3 |

Logical allocation counts are not native Page counts; the one-page peak applies only to the guard workload.
page-gpu-words.csv preserves 384 expected/actual words per run. Test/AnalyzeRhiUploadPageValidation.py independently rechecks all six fixed CPU sentinel bases and all384 word indices, with max_integer_error=0 in both processes. Results and the common executable/DLL hashes are in M2/acceptance.json and each independent-page-analysis.json.

The real DIRECT QueueGate records completed Fence 86 while gated submission Fences 87–88 are pending.
The fixture confirms actual reuse after completion (reused_after_completion=true), retention after execute without a successful Fence
(unfenced_pinned_before_shutdown=true), and lease expiration after ordinary teardown (page-shutdown.json: lease_expired=true).
These are actual queue-Fence/readback observations, not frame-count proxies.

PAGE-01–04 cover shared backing, CPU/GPU offsets, alignment/guard bytes, fragment selection, exact fit, wide release counts,
large/invalid requests, move identity and bounded reclamation. PAGE-05–06 cover blocked GPU work, early-record/late-submit,
cancellation, submission order and failure boundaries. PAGE-07 adds concurrent allocation/reclaim and shutdown ownership checks.
The three Debug per-manager bad_alloc points use fresh local managers before native creation, before Map after native creation,
and before record publication after Map; each checks no published page/range leak and successful retry.
These are deterministic fault-injected rollback proofs, not real device-OOM observations.

## Build, history and limits

The initial batched Debug build of RhiValidation and Editor passed. Source review then found a strict failure-lifetime edge:
a constructor-local native COM owner could perform its last Release under the pool mutex.
Splitting metadata construction from outer-owned Native initialization fixed this.
The necessary incremental Debug rebuild of the same targets passed (debug-retry1-build.json: exit 0, 36.109 seconds),
followed by the seven fresh final native runs. Only related buffer/worker/submission regressions were rerun; no unrelated scene/performance baseline was repeated.

The first invalid runner attempt lacked its output parent/WorkingDirectory and launched no native process; invalid-start-note.md preserves it.
It contributes no GPU evidence. Earlier cohorts remain separate from native-final.
The queued Release build was cancelled after the user's explicit end-of-2026-11-30/start-of-2026-12-01 instruction to use Debug for all remaining work.
release-cancelled-by-user.json records the decision; the partial attempt is neither a successful Release build nor an allocator failure gate.
M0/M1 historical Release results remain historical evidence. M2 and later acceptance use the authorized Debug-only configuration.

Source review, Debug compile/link, native numerical checks, exact Fence/lease behavior and Debug/GBV teardown evidence are distinct completed levels.
GPU frame/creation/submit performance and production frame/image acceptance were not measured in M2.
No performance or physical-residency improvement is claimed.

## Gate M2

The scoped criteria pass: a single range algorithm; corrected input/fragment/large-request/u64 behavior; existing buffer/worker/failure regression;
real QueueGate and delayed-use slice safety; unchanged excluded allocators/data model; authorized Debug build and numerical/GBV acceptance.
No Architecture Constraint or Non-goal exception was needed. M3 requires independent GPU Heap fixtures before production allocation changes.
