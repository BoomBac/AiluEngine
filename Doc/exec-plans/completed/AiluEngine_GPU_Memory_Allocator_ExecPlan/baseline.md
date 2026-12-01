# M0 baseline — GPU Memory Allocator

Status: **M0 technical acceptance PASS**. Native regression, current v2 scene/create measurements and the fresh complete three-repeat inventory/normal-exit cohort passed. The coordinator records the final diff/checkpoint before advancing to M1.

## Frozen source and isolation

- Source baseline: local master `17ace692e590b3c982005f475f66cbe7621e4f8e`; isolated branch `codex/gpu-memory-allocator`.
- Worktree: `C:/Users/BoomBac/.codex/worktrees/gpu-memory-allocator/AiluEngine`. Coordinator dirty source is excluded. Only the requested untracked ExecPlan was copied from `C:/Users/BoomBac/OneDrive/AiluEngine/Doc/exec-plans/active/AiluEngine_GPU_Memory_Allocator_ExecPlan`.
- Evidence root: `F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261130-01/`; paths below prefixed `M0/` are relative to this root. Local-only `CMakePresets.json` and `CMakeUserPresets.json` must not be committed.
- All eight gitlinks use their source checkpoint revisions. Reused input-only SDK snapshot: `F:/AiluEngine/Parallel/ai-peripheral-wave3-edab2647/deps/`; Jolt `e77f175595e64cb44218cc9d9d56fc365ad0e36a`; FreeType 2.13.3. OIDN GPU, FSR and Streamline are OFF in these runs; their excluded creation paths are source-audited.
- M0 adds opt-in test collection and runner fixes only. Native creation policy and allocator algorithms remain unchanged. Exact test source/configuration snapshots and binary hashes are retained per process rather than inferred from the Git HEAD alone.

## Environment and builds

CMake 4.3.2; VS 2026 MSVC 19.52.37025.0; Windows SDK 10.0.26100.0; host Windows 10.0.26320. Actual scene processes report RTX 5070 LUID `0x000000000000FA10`, matching the independent native probe; host driver is `32.0.16.1742`. The probe reports dedicated capacity 12523143168 bytes, heap tier2 and UMA=false. Debug/GBV initialization and real GBV regression runs succeeded. Probe-only DXGI observations are not Engine memory measurements.

Evidence: `M0/environment.json`, `toolchains.json`, `windows-sdks.json`, `host-gpu.json`, `source-dirty-status.txt`, `native-environment/environment-probe.json` and its source/binary manifest. Host inventory also contains integrated/virtual adapters; CIM AdapterRAM is not VRAM capacity. Scene run.json records the selected LUID, source/shader/config hashes and clock observations. No unrelated process was stopped. GPU runs serialize through the shared GPU/desktop lock.

Independent Debug `RhiValidation` and `Editor` build PASS (`M0/build-retry1-summary.json`, exit0). Initial compilation required the existing test's `Packages/dxc/inc/dxcapi.h` path; the exact SDK headers were copied into the private ignored path, with hashes in `dxc-headers-local-copy.json`. No source workaround was added. Default runtime plugin targets were also built in both configurations; existing input WinPixEventRuntime.dll was staged beside the private Editor outputs.

Independent optimized Release Editor build PASS (`M0/release-build/build-result.json`, exit0). Engine and Editor Release use MaxSpeed (/O2), dynamic CRT, with Tracy/profiler/D3D debug layer/GBV/PIX OFF. Current v2 collector rebuilds PASS in `M0/editor-probe-v2-{debug,release}-build.json`; these later Editor binaries, not the first Release Editor build, produced the accepted v2 measurements. Private optimized build commands:

```powershell
$env:AILU_BENCHMARK_ROOT = 'F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261130-01/optimized'
cmake --preset gpu-memory-benchmark
cmake --build --preset build-gpu-memory-benchmark -- /m:2 /nr:false
```

## Functional baseline and executable entry points

`RhiValidation` and `Test/RunRhiValidation.ps1` are the existing target/runner. Exact accepted commands, hashes, parameters and exit codes are retained by `M0/RunM0GpuBaseline.ps1`, `native-accepted-evidence.json` and `native-acceptance-summary.json`. All13 normal cases, four fresh GBV cases and CREATE-SCENES passed. See [m0-validation-report.md](m0-validation-report.md) for numerical/Fence assertions and evidence paths.

```powershell
cmake --preset gpu-memory-debug
cmake --build --preset build-debug --target RhiValidation Editor
pwsh -NoProfile -File Test/RunRhiValidation.ps1 -Executable <TASK_TEST_DIR>/RhiValidation.exe -OutputDirectory <FRESH_M0_CASE_DIR> -Case RG-UAV -Seed 17 -Iterations 12 -Warmup 30
```

The accepted normal set is RG-UAV, BUFFER-POOL, BUFFER-DYNAMIC, BUFFER-READBACK, TEXTURE-POOL, VIEW-INTEGRATION, STATE-CORRECTNESS, STATE-LIFETIME, STATE-SUBMIT-FAILURE, DESC-BINDLESS, RG-CONTRACT, RG-STATIC and CMD-RESIZE-STOP. STATE-LIFETIME uses10000 resources; DESC-BINDLESS uses64 iterations; ordinary cases use12, seed17/warmup30. GBV separately covers RG-UAV, BUFFER-READBACK, STATE-CORRECTNESS and STATE-LIFETIME10000. Accepted native message evidence is complete through teardown with zero ERROR/CORRUPTION. Dedicated analyzers are used only for supported cases; buffer/view cases retain actual native numeric assertions, not a fabricated offline analyzer PASS.

## Old Page RED evidence

`M0/page-red-final/results.jsonl` contains four reproduced CPU failures; run-summary.json, source snapshots, compile command/log and binary hashes are retained. Compile succeeded; outer runner exit0 confirms intentional fixture exit1. The committed Page implementation runs with only a CoreMinimal integer-alias stub and the real Queue/NonCopyable declarations.

| Case | Desired invariant/policy | Observed |
|---|---|---|
| exact fit | zero free nodes after full allocation | 1 zero-length free node |
| release count | 131072 bytes reported | 0 reported; 131072 actually free |
| fragmented page selection | choose a fitting contiguous block | manager model selects512 total/256 largest for request384; original Page fails while another page fits |
| oversized request | create a sufficiently large page | default2097152-byte Page fails for2097408; request-sized Page fits |

First two execute original Page code directly. Last two combine frozen manager-policy source assertions with real Page operations: CPU policy reproductions, not GPU corruption claims. Reproduction is `Test/GpuMemoryAllocatorBaselineRed.ps1 -OutputDirectory <fresh-F:-artifact-dir>`.

## Frozen measurement workloads: two separate lanes

The original visible `editor.scene_dynamic` proposal was replaced before Gate M0 by an existing supported hidden 3D workload because autonomous foreground ownership was unstable. Failed visible runs were not accepted and foreground thresholds were not relaxed. The two lanes below have different scenes and collection overhead; their numbers must not be merged into one scene result. M5 must compare committed/placed within each same lane, descriptor stream, source/config and adapter contract.

| Lane | Actual workload/configuration | Evidence and current acceptance |
|---|---|---|
| Scene timing + controlled creation | `render.cpu.submission.1k.same`; Debug reference `render.cpu.debug.submission.1k.same`; CpuRender_submission_1k_same scene,1000 visible mesh primitives/one view, fixed manifest pose, native704x384 raster, hidden1280x720 window, VSync OFF, serialized_main, seed17;120 warmup+300 sampled frames | One Debug and three independent optimized Release processes PASS. Aggregate index `M0/current-v2-baseline-measurements.json`; launcher `M0/RunM0HiddenSceneBaselinesV2.ps1`. This is hidden real3D workload throughput, not interactive visible-Editor performance. |
| Static memory inventory | Original CREATE-SCENES Baseline3D: nine mesh entities/one directional light, static camera and private layout/user directory; native dimensions and snapshot/source/config hashes must be read from each memory run | Separate `memory.editor.baseline3d.release` diagnostic collection; three complete inventory/normal-exit processes PASS. Camera attachments are768x384; backbuffer/UI targets are1280x720 in the raw rows. Do not copy the timing lane's viewport or throughput into this lane. |

Timing lane source fixture hash: `1ACEA694EC2F710BE4ACC87012BBAE5966A7C73BD3DFEEAD0C7CAD60928AD171`; workload fingerprint: `cf8b4d9467c0bf475e5665d7f65cb133b5e2ca60f1bb612d745f4ec5a4fe4450`; shader tree SHA256: `CE4590F0547EFADE1A13A84530CCD513E2CE3121B832BD854336B084C2AB79A7`. Each run reports source_unchanged=true. Run/source snapshots retain individual hashes and exact commands. Native DIRECT submission identity is distinct from application/engine frame IDs.

Accepted v2 paths under M0:

- Debug: `hidden3d-debug-v2-01/20261130-223911-e2e-16667908/render.cpu.debug.submission.1k.same/01/`.
- Release: `hidden3d-release-v2-01/20261130-224015-e2e-eef0e401/render.cpu.submission.1k.same/{01,02,03}/`.

Every accepted timing process has420 decoded/raw frames,300 sampled frames, zero invalid/unvalidated samples and no removed slow frames. Its run.json, validation.json, summary.json, raw CSV, source/inputs and native/golden artifacts are authoritative. CPU frame is wall time; cpu_submit_ms exports the existing submission counter. GPU timestamps measure queue elapsed including queue gaps, not exclusive GPU busy. Heavy diagnostic overhead makes Debug values unsuitable as optimized performance comparisons. Quantiles are computed independently per process, with warmup excluded; no allocator optimization or speedup claim follows from this committed baseline.

### Controlled creation probe v2

After sampling and golden capture, `AILU_GPU_MEMORY_BASELINE_PROBE=1` invokes a fixed seed17 stream of150 Buffer and150 Texture public RHIDevice creations. Timings include validation, wrappers, Registry/CreateResourceSync and submission; they are not isolated native CreateCommittedResource cost. Source is `Test/GpuMemoryAllocatorBaselineProbe.h`; `Test/AnalyzeGpuMemoryAllocatorBaselineProbe.py` checks descriptor stream, byte sums, samples and exact callback counts. Twelve v2 CPU schema/oracle reject/percentile checks and nine source checks are retained separately from real measurements.

Each of the four accepted v2 processes reports created=registered=destroyed=native_allocation_ready=300, application_finalized=true, requested_bytes=76566528 and allocation_info_bytes=83296256. The normal Application Finalize owns cleanup; the probe keeps only numeric records/shared inbox across it, and the callback only publishes a preallocated event/count. The300 observed IsReady values are pre-release snapshots; native allocation readiness is not Fence completion. Destruction counts cover these exact300 native objects, not all scene resources. There is no initialized-content/payload oracle in this creation probe. Existing RHI regressions provide separate GPU-content evidence.

GetResourceAllocationInfo bytes are allocation requirements, not residency. DXGI local/nonlocal usage and budget are per-process/segment observations, not exact per-resource residency. Current unique-native-backing telemetry uses resource identity and cannot describe shared physical Heap capacity. Physical placed/live/retiring/cache data does not exist at the committed baseline and must not be invented.

### Full churn definition retained for M5

Version1: seed17 xorshift;32 rounds;128 GPU-only storage/copy buffers sized4KiB..1MiB plus64 non-RTDS RGBA8 sampled/copy textures of power-of-two32..512 extents; keep alternate generations alive for two submitted rounds; copy deterministic per-resource tokens; Fence-read back survivors and release all. No live range aliases another. Preserve descriptor stream hash, exact creates/destroys, logical/native/Heap reserved/live/retiring/cache bytes and DXGI local/nonlocal samples; separately instrument CPU creation/submission and same-workload GPU queue timestamps outside validation mode.

This is the M0-frozen workload definition allowed by T0.4 when no existing churn fixture exists. Implementation, numeric readback and same-version committed/placed measurements remain M5 obligations. The300-create probe is a separate creation-cost baseline and does not implement or validate this full churn protocol.

## Image acceptance and rejected evidence

The Debug reference preserves704x384 native DDS/payload and PNG; its golden native payload SHA256 is `09072af7dd1dcc45b94a2383cfccbca95130898ed45efafe30c9d4ae8250dafa`. All three Release image comparisons report24 changed pixels, max RGB ULP[1,0,1], exact=false and payload_match=false. Existing `render_cpu_workload` policy treats cross-build payload differences as diagnostic; Renderer workload, geometry/instancing and image-integrity oracles pass. This is not exact golden equality or live visual acceptance. RHI's independent numerical tests remain separate evidence.

Rejected setup/foreground/viewport/probe attempts and the old v1 abnormal exit are retained but excluded from accepted cohorts. The old probe-ON Release cohort had a0xC00000FD stack-overflow exit after teardown logs; no fault module/stack was captured. Probe-OFF three-process control passed, while debugger diagnostics (10 debug-heap plus8 standard-heap ON/OFF runs) did not reproduce an exception. These observations do not establish a root cause or production fix. V2 removes test-owned post-loop drain calls and uses normal Application Finalize; its complete fresh cohort is the accepted probe evidence.

Earlier inventory cohort01 pipe failures remain rejected even where WM_CLOSE shutdown returned0. After the Python connection-race repair, the fresh complete cohort02 below passed; failed captures were not counted or overwritten.

## Accepted static memory inventory

Independent raw-row reconciliation: `M0/memory-v2-independent-measurements.json`, PASS. Actual suite: `M0/ordinary3d-memory-inventory-v2-02/20261130-225944-9211e533/memory.editor.baseline3d.release/{01,02,03}/`. It uses the same current v2 Release Editor/Engine hashes as the timing lane, with its own static-scene/source/config manifests. All three exports are complete, nontruncated snapshots; WM_CLOSE exit0, no timeout/error, and fallback=false.

All byte values are integers, not estimates of physical residency:

| Repeat | Inventory rows / unique backings | Logical bytes | Unique native backing bytes | DXGI local usage | DXGI nonlocal usage | Inventory / stats frame |
|---|---|---|---|---|---|---|
| 01 | 693 /347 | 676907068 | 598081536 | 791011328 | 52260864 | 460 /409 |
| 02 | 694 /348 | 680593060 | 602013696 | 794943488 | 52260864 | 435 /408 |
| 03 | 694 /348 | 680593084 | 602013696 | 794943488 | 53309440 | 449 /432 |

All three report RTX5070 LUID0xFA10, local budget11717836800B, nonlocal budget15911036928B, local reservation0B. The independent reconciliation sums every raw logical_bytes and counts each nonzero shared_backing_id exactly once; equal IDs have equal allocation sizes and the deduplicated sums match the telemetry summary. Native-sized rows are456/457/457; the remaining237 rows each round have ownership=none, native ID0x0 and logical_bytes0:69 report `Native GPU resource not materialized`,168 report `Pipeline state object has no ID3D12Resource backing`. Their native allocation bytes intentionally remain null; no physical bytes are guessed for these rows or for driver/PSO internals.

The110 shared rows are ConstantBuffer logical slices totaling70688B, all referencing one existing2097152B committed UPLOAD parent native. They are not110 Heap allocations or Placed Resources; count the parent once. Dedicated rows345/346/346 plus that one shared parent and one swapchain backing yield347/348/348 unique backings. Telemetry ownership labels describe the existing committed-resource baseline; no placed allocator exists yet.

Inventory and memory.stats/DXGI were sampled at different frames, as listed above. Their totals must not be forced to reconcile at one instant or treated as byte-for-byte residency attribution. Snapshot variation is retained rather than normalized away. Detailed evidence/limits and raw snapshot hashes are in [m0-validation-report.md](m0-validation-report.md).

## Gate status and next step

**M0 technical acceptance PASS**: source coverage/lifetime audit, environment/build, numerical Debug/GBV regression, CPU RED, current v2 scene/create and complete static memory inventory/normal exits are recorded. Final diff review and independent checkpoint are registered by the coordinator before M1. No later-stage allocator, activation, residency or performance improvement is claimed by this baseline.