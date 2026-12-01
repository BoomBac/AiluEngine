# GPU memory allocator — final validation report

Status: **M0–M5 COMPLETE — supported scope, 2026-12-01**. Final default policy and Debug normal/GBV/Editor smokes pass.
D017 Debug-only and D024 capability exclusions remain explicit. Visible-window/interactive acceptance is user-owned and was not supplemented.
No optimized performance, exact residency, supported DXR or vendor-interoperability claim.

## Environment and provenance

- Branch/worktree: codex/gpu-memory-allocator, `F:/AiluEngine/Worktrees/gpu-memory-allocator`; M4 base495aa8a7.
- Current hardware independently queried by native normal/GBV fixtures: GTX1050, LUID0xD487, HeapTier1, UMA=false, driver31.0.15.5161, DXR unsupported.
- Fresh evidence root: `F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261201-resume/M5/`.
- All current builds and comparisons are Debug under D017. Original M0 optimized results are historical and not a current-host A/B baseline.
- Source/actual binaries/configuration for full functional regression are in source-epoch03. Final A/B diagnostics source/binary hashes are in source-epoch04/manifest.json; final default source/actual binaries are in source-epoch05.
  Private CMakePresets.json is evidence only and excluded from commits. Build01–05 use only cmake --build --preset build-debug.

## Milestone evidence

| Gate | Actual scope / result | Checkpoint or report |
|---|---|---|
| M0 | Historical baseline/audit PASS; original raw20261130 host artifacts absent here. Frozen workload is regenerated for current M5 comparison. | cd010080; m0-validation-report.md |
| M1 | Transactional ranges, arithmetic, bitmap/interval oracles and allocation-failure sites PASS. Current200000 operations/21018621 checks. | 0ea24ffd; M5/range-smoke.json |
| M2 | Upload slices, command retention and real-fence reuse PASS; both current production modes rerun. | 6bf0ceee; m2-validation-report.md |
| M3 | Native normal/GBV each3065 checks,39120 independently recomputed values,74 live allocations/3 classes, full Trim0. | 84031a19; native-{normal,gbv}-independent.json |
| M4 | Supported production/lifetime/activation scope PASS, strict unsupported DXR raw failures preserved. | 495aa8a7; m4-validation-report.md |
| M5 | Physical accounting, pressure/stress, Debug A/B, lifecycle, default normal/GBV/Editor PASS. | M5/acceptance.json; commit containing this report |

## Accepted functional checks

- Full epoch03 matrix:54 completed,51 raw PASS +3 strict no-DXR supported subsets; all54 complete native teardown and binary/workspace checks; errors0.
  Every supported-state subset has21 original assertions and38 StateBefore traces; it does not convert raw exit1 to raw PASS.
- Both normal modes and placed GBV production fixtures pass. Complete physical ledger contains native counters/versions missing from primary logical inventory:
  one placed cohort has179 ledger natives vs103 inventory-observed IDs; all20 deliberately inspected production natives reconcile, including the hidden counter.
- Known20-resource one-heap sequence, destruction-before-collect, raw COM hold, exact free layout/fragmentation and concurrent snapshots pass normal/GBV.
  Seven corrupted layout/count/fence inputs are independently rejected. First self-test setup did not actually corrupt an offset; its replacement cohort is authoritative.
- Original/new owner grouping on the same20 shared-heap allocations reproduces RED65536B ->GREEN1310720B requirements; heap capacity is a separate measurement.
- Initial same-stream mixed churn:12288 natives per normal mode; placed GBV1536; exact32-bit tokens independently recomputed. Owner drain/full Trim leaves0 blocks/records/events.
  Placed normal shows136 simultaneous allocations sharing one heap. This initial pair establishes correctness; final three-repeat timing data is separate.
- Metadata/notifier registration faults roll back committed identity/records; wrong requirement hints fail. Final managed request counters are verified in epoch04.

## Final A/B and Editor lifecycle

Raw mixed-churn A/B is complete:3 interleaved runs/mode on epoch04, identical descriptor SHA b493b0173d41f5aee5494054ddb269c54d0b6f816923727d2fbc302ea816bf34 and one EXE/DLL pair. Hidden-scene and Editor lifecycle lanes are complete. The regenerated1k fixture manifest SHA exactly matches M0:1ACEA694EC2F710BE4ACC87012BBAE5966A7C73BD3DFEEAD0C7CAD60928AD171.
Raw mixed churn is64 rounds x192 business natives. Timing covers factory creation, native batch submit and timestamped token-copy batches; staging/query calls
are outside business-native counters. The original hidden1k scene uses120 warmup +300 samples x3 per mode; its controlled creation probe is a separate300-native,
post-sampling measurement. Static Baseline3D inventory is a separate lane and must not share the timing lane's dimensions or throughput interpretation.

| Metric | Committed-only | Placed-enabled | Scope |
|---|---|---|---|
| Managed creates / token values | 12288/run,3 runs | 12288/run,3 runs | 73728 independently checked tokens total |
| Native factory CPU p50/p95 | 0.3249 /0.5910ms | 0.0440 /0.0670ms | Median of3 per-process quantiles; Debug diagnostic only |
| Batch submit CPU p50/p95 | 0.4478 /0.9585ms | 0.8531 /1.4469ms | Native activation preparation/commit included; not whole-frame work |
| Batch GPU p50/p95 | 0.9443 /1.8721ms | 1.3202 /1.6385ms | Wide inter-run fluctuation; no reliable GPU speedup inference |
| Peak placed reserve / max observed committed requirements | 0 /186.31MiB | 256MiB /0 | Median over3; placed reserve range256–384MiB |
| Max observed DXGI local usage | 211.88MiB | 400.64MiB | Median of3 observed maxima; not tracked residency peak |
| Hidden1k CPU frame p50/p95 | 115.1822 /171.3782ms | 102.0089 /163.8372ms | Median of3 process quantiles; wide Debug variation |
| Hidden1k submit p50/p95 | 7.5494 /13.1538ms | 7.7481 /14.9348ms | Same420-frame workload per process |
| Hidden1k GPU queue elapsed p50/p95 | 119.4035 /181.3943ms | 102.7302 /163.9890ms | Includes queue/CPU/measurement gaps; not GPU busy |
| Baseline3D managed backing | 667.125MiB | 770.750MiB | Median of3; managed committed requirements +heap capacity |
| Baseline3D placed reserved /allocated | 0 /0 | 256 /148.625MiB | All3 placed snapshots have4 physical heaps |
| Baseline3D DXGI observed local usage | 552.266MiB | 659.848MiB | Median of3 samples; independent of ledger |
| VMMap process private commit | 2397.082MiB | 2422.457MiB | CPU process domain, not GPU backing or residency |

Creation is substantially cheaper in this Debug fixture, while first-use batch submission costs more and explicit heap reserve/observed usage are higher.
The fixed64MiB block/cache policy and conservative actual-submitted-fence collection explain capacity retained between churn rounds. Native creation counts do
not decrease. GPU p50 ranges are0.879–1.880ms versus1.250–2.975ms; raw timestamps and application/background/clock noise prevent a general GPU performance claim.
Each run ends with0 managed blocks/records after full Trim. These are diagnostic tradeoffs, not optimized production gains. Full data: M5/stress-ab-report.json.

Rejected setup cohorts remain intact: scenes-committed-01 exited0xC0000135 before main because the isolated Editor lacked the linked PIX runtime; scenes-committed-02
rendered420 frames, passed native D3D/probe/normal teardown, but is INVALID because the default Blender plugin had not been built. Existing dependencies/default plugins
were staged/built without disabling checks or changing workload/thresholds. Engine/Editor hashes remain epoch04. Accepted scenes-committed-03 and scenes-placed-01 each contain3 full processes:2520 raw frames,1800 valid samples,720 warmup,0 discarded invalid/slow samples.
All six native DDS payloads are identical:704x384, format26,3944 distinct pixels, SHA256 fa3ece96237e342cbcc8ee20e68411c650286944698b0a322cf1c01a5bdabb4e.
Each placed output also passes the original committed-reference golden comparison with0 changed pixels. Six post-sampling300-native creation probes
pass created/registered/destroyed/readiness counts (1800 total); probe timings include wrapper/Registry/CreateResourceSync/submit and are separate from churn.
Full per-run metrics, quantile ranges, hashes and original golden/probe reports are in scene-ab-report.json.

## Inventory and Editor lifecycle

Original L1 Baseline3D capture passes3 repeats/mode using F:/VMMap/vmmap64.exe. The first attempt, memory-committed-01, is BLOCKED because VMMap was not on PATH;
its missing memory.json is excluded. Supplying the actual installed path restores the original L1 collection without reducing it to L0.
Eleven epoch04 detailed inventory exports plus the final default export pass independent heap/interval/alignment/fragmentation/class/count/current-reason checks. Seven deliberately corrupted
capacity/free/class/count/reason/paging/identity exports are rejected. Managed natives exceed logical inventory coverage: one static placed snapshot has680 ledger
natives vs338 inventory-managed IDs; summary/export resource counts and no-truncation flags match. Legacy UPLOAD parents retain identity deduplication;
managed placed resources deduplicate allocation IDs instead of collapsing every native in a shared heap. CPU analysis tests4 PASS; existing suite9 OK/1 existing skip.
Paged export now preserves gpu_memory; a two-page frozen-snapshot regression test protects that passthrough.

- Five actual load/unload cycles independently return11/1 entities with matching scene GUID/state; play/stop RPCs succeed. From cycle1 onward placed Buffer/Texture
  held bytes/native counts/heaps repeat exactly; the last two unload snapshots match all three classes. Five heaps retain actual owners after warmup.
- Original4-resize sequence passes; extensions use the identical sizes for3 and8 cycles and a committed-only3-cycle control. Buffer held bytes remain74711040;
  Texture held bytes follow81133568 ->95289344 ->49283072 ->81133568, with2–3 compatible Texture heaps and2 Buffer heaps. No per-resize placed live growth occurs.
- Legacy RTDS is still committed. Its warm cache varies with UI/frame owners: the8-cycle test observes late counts162–169; it is not expected to equal cold-start70.
  A separate3-cycle run holds the final size for30s (frame672 ->1762): RTDS count167 ->166, bytes460455936 ->461832192, while placed live bytes stay unchanged.
  The existing RenderTexturePool has500-inactive-frame expiry and fence/owner conditions. These finite observations show bounded sampled cohorts, not universal leak proof;
  no early release or forced owner destruction was introduced to improve the result. Further legacy RTDS/UI cache tuning is outside this allocator scope.
- All12 memory/lifecycle Editor processes exit by WM_CLOSE with exit0, no timeout, complete native polling through teardown/errors0. Existing warnings remain visible
  (typically244); zero-error acceptance does not claim zero warnings. All L1/L0 capture validations succeed in accepted cohorts.

Raw inventory/lifecycle audit: memory-ledger-independent.json plus per-capture physical-ledger-analysis.json. OS/process, allocator physical bytes and DXGI remain
separate domains; snapshot and logical-inventory samples are non-atomic, with temporal deltas explicitly recorded rather than false equality claims.

## Limits and reproduction

Production RTDS/MSAA/AS, vendor/external paths, DescriptorPage reuse, RG alias planning, defrag, residency and other backends remain excluded. Physical device
removal/recovery is not claimed. Debug measurements cannot establish optimized production speedups. No interactive UI/whole-Editor visual acceptance is inferred
from a passing native image transport or numerical oracle.

Use M5/RunM5.py with a fresh case label; RunM5Regression.py resumes indexed completed cases and requires reconciliation of any pre-existing unindexed cohort.
AnalyzeRhiGpuHeapValidation.py, AnalyzeRhiGpuHeapIntegration.py and AnalyzeRhiGpuHeapTelemetry.py independently validate their respective raw evidence.
RunM5Scenes.py and RunM5Memory.py retain original workload/oracle rules with task-owned runtime/config/output paths. Source versions, binary hashes, commands,
seed, validation reports, raw CSV and lifecycle outputs are retained. To save duplicate input space, completed native cohorts may refer to shared-engine-inputs
plus their exact engine-input-reference.json/delta/deleted lists; their numerical/log/teardown artifacts remain at the original paths.

## Final default policy gate and checkpoint

Build05 compiles Engine/RhiValidation/Editor/Player with four identical Engine DLL copies. Compared with epoch04, compiled behavior changes only the startup policy:
unset/empty AILU_GPU_MEMORY_MODE now selects placed-enabled; explicit committed-only remains the control and invalid values still fail. Two header comments were
synchronized. No eligibility, activation, native-owner or retirement algorithm changed between the accepted explicit A/B and final policy epoch.

Four final native processes pass complete teardown/zero-error checks and unchanged binary pairs: default production normal, default production GBV,
explicit committed production control and default telemetry. Independent production payload/shape checks confirm9 placed buffers +7 placed textures in both
default processes; explicit control has no placed production records. Default telemetry retains exact managed request/failure/retirement assertions.
Final hidden default Editor repeats the original420-frame scene (120 warmup/300 valid/0 invalid), with the same raw DDS SHA and0 changed golden pixels.
Final default Baseline3D L1/VMMap inventory independently reconciles4 heaps,680 managed natives,338 inventory-managed IDs and808189952 managed backing bytes.
Both final Editor processes complete native polling/errors0 and normal exits. This adds one complete inventory to the11 epoch04 exports.

The submit cost regression is isolated to the measured native first-use batch phase: PrepareActivationPlan, command Close, Execute/Signal and activation commit;
per-round diagnostic CaptureSnapshot is outside that timer. Each placed run commits12288 activations versus0 in the control, with identical business-native counts.
This is source/phase evidence, not a per-function causal profile. Exact driver-validation/plan/lock cost separation and block/cache tuning require a separate
optimized profiling task. Steady-scene submit medians are close but p95/noise overlap; no unconditional frame-time gain is claimed.

Authoritative index: M5/acceptance.json, updated with the exact M5 checkpoint after commit. Epoch03/04/05 manifests preserve provenance; final default-progress.json
and per-case independent reports preserve policy evidence. No full54-case repeat after a policy-only delta was needed; the new default exercises the already-tested
placed strategy. Private CMakePresets.json is excluded from the checkpoint. No push is performed.
