# M0 validation report — native regression and v2 measurements

Status: **M0 technical acceptance PASS**. Native regression, one Debug plus three optimized Release v2 scene/create processes, and three fresh complete static inventory/normal-exit processes passed. The coordinator records final diff/checkpoint before M1. No allocator algorithm or production allocation strategy has changed.

## Source / binary identity

Source checkpoint: local master `17ace692e590b3c982005f475f66cbe7621e4f8e`, isolated branch `codex/gpu-memory-allocator`. Source coverage: [creation-coverage.md](creation-coverage.md); ownership/retention/activation audit: [lifetime-audit.md](lifetime-audit.md). Input/configuration and exact commands: [baseline.md](baseline.md).

All 18 accepted native processes used these exact SHA256 values:

- RhiValidation.exe: `7D4AEABDAAC7E927A8096D3139AE6614ABF08F64498388121787177C1370EDE3`.
- Engine_d.dll: `8B2B5974E879C09D4FCE652A67B4E402865A90B1CA18C0AD6CA0F51EB04D57E1`.

External evidence root: `F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261130-01/M0/`. `native-accepted-evidence.json` independently rereads every native result and run summary; `native-acceptance-summary.json` confirms 13 normal cases +4 GBV cases +1 scene generation. Every accepted process exited0, did not time out, reported complete native message evidence and zero ERROR/CORRUPTION through teardown. Warnings/ordinary diagnostics are retained; zero errors is not a claim of zero messages or zero leaks.

## Normal Debug numerical / lifetime regression

| Case | Actual scope / result | Evidence directory under M0 |
|---|---|---|
| RG-UAV | 12 frames; independent float4 pixel oracle max absolute error0 | gpu-baseline/rg-uav |
| BUFFER-POOL | 39 checks; 64 exact words and CB byte165; blocked Fence94 < submitted96; return-to-slot completed96 | gpu-baseline/buffer-pool |
| BUFFER-DYNAMIC | 49 checks, two real gated native rebuilds, exact byte comparisons | gpu-baseline/buffer-dynamic |
| BUFFER-READBACK | 98 checks, iterations12, bounded pool churn and async callback/source retention | gpu-baseline/buffer-readback |
| TEXTURE-POOL | 41 checks; independent lease/hash collision/Fence analysis | gpu-baseline/texture-pool |
| VIEW-INTEGRATION | Native typed/structured/counter/CBV payload, three gated recreations, cache/destruction assertions | gpu-baseline/view-integration |
| STATE-CORRECTNESS | Independent 22 ST cases /38 transitions; native DXR nine checks/four dispatches (build/update/gated payload) | gpu-baseline/state-correctness |
| STATE-LIFETIME | 10000 real native churn; active/pending0 at1000/10000; state_entries=resident2; retired10000; completed=submitted647; four full-pixel async resizes | gpu-baseline-final/state-lifetime-10000 |
| STATE-SUBMIT-FAILURE | Independent reject/retry, after-execute fail-stop, unfenced pin and64 GPU words | gpu-baseline-final/state-submit-failure |
| DESC-BINDLESS | Independent64 textures/two submissions, pending peak32, capacity/rename/index/GPU payload assertions | gpu-baseline-final/desc-bindless |
| RG-CONTRACT | Native mip/array/subresource contract and complete GPU readback assertions | gpu-baseline-final/rg-contract |
| RG-STATIC | 12 frames,384 GPU pixels, three transient allocations; final six subresources, no pending retire | gpu-baseline-final/rg-static |
| CMD-RESIZE-STOP | Independent12 complete cycles and57845 pixels; Stop/cancel/native Fence pin/resize preservation | gpu-baseline-final/cmd-resize-stop |

The buffer/view/native graph tests without a dedicated Python analyzer contain real CPU-expected GPU payload/Fence assertions. Their CSV/JSON are retained. They are not labeled as independently reanalyzed offline payloads. Dedicated analyzer names and output are recorded in each cohort JSON.

## Fresh GBV processes

RG-UAV12, BUFFER-READBACK12, STATE-CORRECTNESS12 and STATE-LIFETIME10000 all PASS under `gpu-baseline-final/*-gbv/`. Each native result explicitly records `gpu_based_validation=true`, complete message evidence and zero errors. State/lifetime and RG outputs also pass their dedicated independent analysis. This is actual shader/work execution; the separate environment probe's GBV initialization is not substituted for these results.

CREATE-SCENES PASS: `gpu-baseline-final/scene-fixture/scene-fixture.json` freezes Baseline3D (nine mesh entities, one directional light) and EmptyEditor. Actual scene/config/asset hashes must be retained by the scene benchmark runner.

## RED and invalid invocations

Four original Page / manager-policy CPU RED cases are reproduced in `page-red-final/` (outer runner0, intentional fixture1). Exact-fit leaves one zero-length node; 131072-byte release reports0; source-checked manager models reproduce fragmentation selection and >2MiB default-page failure. These are CPU reproductions, not GPU corruption claims.

The first STATE-LIFETIME request incorrectly used iterations12. The fixture rejected it with `LIFE requires 10000 or 100000 churn resources`. That directory remains under `gpu-baseline/state-lifetime/` and is **INVALID INVOCATION**, not an accepted result or proof of a production regression. The correctly sized fresh normal and GBV runs above passed. No validation threshold was changed.

## Accepted v2 scene / controlled-create cohort

Authoritative aggregate index: `M0/current-v2-baseline-measurements.json`. Exact invocation is retained in `M0/RunM0HiddenSceneBaselinesV2.ps1` and each process run.json/launch record. The accepted paths are:

- Debug reference: `M0/hidden3d-debug-v2-01/20261130-223911-e2e-16667908/render.cpu.debug.submission.1k.same/01/`.
- Release repeats01–03: `M0/hidden3d-release-v2-01/20261130-224015-e2e-eef0e401/render.cpu.submission.1k.same/`.

All four have process/validation/probe PASS,420 raw/decoded frames,300 sampled frames, zero invalid/unvalidated rows and no discarded slow samples. Each preserves source/inputs, CSV, run.json, summary.json, validation.json and native golden output. Three Release processes use one binary/hash/config set and report source_unchanged=true.

The actual timing workload is an existing hidden real3D scene with1000 visible mesh primitives/one view and fixed manifest pose, native704x384 raster, window1280x720, VSync OFF, serialized_main, seed17,120 warmup+300 samples. Actual selected LUID is `0x000000000000FA10` (RTX5070), corroborating the independent capability probe. Workload fingerprint is `cf8b4d9467c0bf475e5665d7f65cb133b5e2ca60f1bb612d745f4ec5a4fe4450`; fixture SHA256 is `1ACEA694EC2F710BE4ACC87012BBAE5966A7C73BD3DFEEAD0C7CAD60928AD171`. Source/shader/config hashes remain per-run evidence; do not infer identity from Git HEAD alone.

### Process-level measurements

All cells below are **p50 / p95 in milliseconds**, independently computed per process. Frame/submit/queue each have300 samples; Buffer and Texture create each have150. No samples are pooled across repetitions or between Debug and Release.

| Process | CPU frame wall | CPU submit | GPU queue elapsed | Buffer create | Texture create |
|---|---|---|---|---|---|
| Debug reference | 39.973900 /41.739240 | 2.872050 /3.116360 | 40.058656 /41.847835 | 0.341750 /0.447190 | 0.342800 /0.469610 |
| Release01 | 4.836200 /5.946920 | 0.527800 /0.636790 | 4.882672 /5.976750 | 0.232150 /0.355755 | 0.242600 /0.423840 |
| Release02 | 4.692500 /6.282475 | 0.517150 /0.707515 | 4.705024 /6.249882 | 0.220350 /0.327735 | 0.228300 /0.310680 |
| Release03 | 4.520850 /5.384050 | 0.500850 /0.599925 | 4.546816 /5.428051 | 0.222700 /0.336870 | 0.232300 /0.312870 |

This is a committed-resource baseline, not an optimization comparison. Debug includes validation/profiler overhead and is not a Release throughput control. CPU frame is wall time; submit is the existing per-frame submission counter. GPU timestamps measure queue elapsed including gaps, not exclusive GPU busy. These hidden-workload timings do not establish interactive visible-Editor performance. Optimized Engine/Editor use Release /O2, with Tracy, engine profiler, D3D debug layer/GBV and PIX OFF. Debug keeps native validation ON. Exact compiler/SDK flags are in the run manifests and `M0/release-build/release-compile-settings.json`.

### V2 probe ownership and actual coverage

The probe runs after sampled scene frames and golden capture, measuring150 public RHIDevice Buffer creations and150 Texture creations using seed17. It includes descriptor validation, wrapper/Registry/CreateResourceSync and submit work. It does not isolate native API cost or initialize/read back resource contents. Native GPU payload correctness is covered by the separate RHI regression cohort, not inferred from successful creation.

Every accepted process has created=registered=destroyed=native_allocation_ready=300, application_finalized=true, requested_bytes=76566528 and GetResourceAllocationInfo bytes=83296256. The normal Application Finalize is the sole drain/cleanup owner; probe Finish reads preallocated native-destruction events afterward without retaining Context/native resources. Callback counts cover the exact probe natives only. The300 creation_fence_ready values are observed IsReady snapshots before CPU release, not a proof that synchronous allocation waited for GPU completion. Allocation-info bytes are not residency and cannot be added to DXGI usage as independent physical memory.

`Test/AnalyzeGpuMemoryAllocatorBaselineProbe.py` independently checks the descriptor stream, byte sums, finite samples, callback/registration counts and v2 finalized state. Twelve synthetic v2 rejection/schema/percentile tests and nine source checks passed; their evidence remains separate from real GPU/process measurements. The300-create probe does not implement the32-round GPU-token/Fence-readback churn workload frozen for M5 in [baseline.md](baseline.md).

### Image and geometry boundary

Debug golden preserves native704x384 DDS and PNG; native payload SHA256 `09072af7dd1dcc45b94a2383cfccbca95130898ed45efafe30c9d4ae8250dafa`. Every Release comparison reports24 changed pixels, max RGB ULP[1,0,1], exact=false and payload_match=false. Existing render_cpu_workload policy marks that cross-build payload comparison diagnostic-only; workload/geometry/instancing and image-integrity oracles pass. No exact-golden or live visual PASS is claimed. Numerical RHI assertions above provide their own stronger, differently scoped evidence.

### Current collector binary identity

These are distinct from the original18-process RHI binary set above. Source/build manifests retain the exact test collectors used for each measurement; subsequent build output is not substituted retroactively.

| Configuration | File | SHA256 |
|---|---|---|
| Debug v2 | Editor.exe | `27956639CDA5EEB795A45C7503F4EC4DDC16F6EF0C796D33C7C8B8BBB41F4621` |
| Debug v2 | Engine_d.dll | `2AABA702AA20D10596D5BF916840530DD5F9058DA31C4A34CED3C4730275F2F0` |
| Release v2 | Editor.exe | `4E8821021B1587834707CC52AE7E38F40BCD2193B20331413047418701170DA3` |
| Release v2 | Engine.dll | `4B7CF17A66D42AB51F984DB7BA746E59A76E2EC47678879F24B3A474080CA08B` |

## Separate memory lane and rejected evidence

Memory inventory uses the original static-camera Baseline3D scene (nine mesh entities/one directional light), private layout/user directory and `memory.editor.baseline3d.release`. Its actual viewport, resource inventory and DXGI local/nonlocal usage/budget must be taken from its own runs. It is a separate diagnostic lane from the hidden1000-primitive timing lane; do not merge their bytes, counts or timings. DXGI measurements describe process/segment observations and do not provide exact per-resource residency.

Fresh accepted suite: `M0/ordinary3d-memory-inventory-v2-02/20261130-225944-9211e533/memory.editor.baseline3d.release/{01,02,03}/`; independent aggregate `M0/memory-v2-independent-measurements.json`, status PASS. Each process exports complete `mem_snap_1`, fallback=false, pending_add_count=retiring_count=0; raw inventory has returned_count=alive_count=total_count and truncated=false. Every process stopped normally via WM_CLOSE, timeout=false, exit_code0, with no reported runtime errors. Existing v2 Release binary hashes match the preceding table. Camera color/depth attachments in these rows are768x384, while backbuffer/UI targets are1280x720; these are different from the hidden timing lane's704x384 raster.

### Raw inventory and process/segment observations

All values below are raw bytes or counts; no residency or cross-process aggregate is implied.

| Repeat | Rows | Logical bytes | Unique native backing bytes | Unique backings | Native-sized / none rows | Inventory / stats frame |
|---|---|---|---|---|---|---|
| 01 | 693 | 676907068 | 598081536 | 347 | 456 /237 | 460 /409 |
| 02 | 694 | 680593060 | 602013696 | 348 | 457 /237 | 435 /408 |
| 03 | 694 | 680593084 | 602013696 | 348 | 457 /237 | 449 /432 |

| Repeat | DXGI local current usage | Local budget | Nonlocal current usage | Nonlocal budget | Local reservation |
|---|---|---|---|---|---|
| 01 | 791011328 | 11717836800 | 52260864 | 15911036928 | 0 |
| 02 | 794943488 | 11717836800 | 52260864 | 15911036928 | 0 |
| 03 | 794943488 | 11717836800 | 53309440 | 15911036928 | 0 |

DXGI is available on node0, RTX5070 LUID high0/low64016 (0xFA10). Inventory and memory.stats/DXGI are separate samples at the two frames shown. Neither exact moment-to-moment equality nor subtraction as per-resource residency is valid. Snapshot count/byte variation is retained; these three snapshots alone do not establish a general bounded-growth stress guarantee.

Independent rereading of all original `gpu_resources` rows verifies sum(logical_bytes) equals each reported logical total. Grouping native-sized rows by nonzero shared_backing_id yields347/348/348 groups; each group has one consistent native allocation size, and summing it once gives598081536/602013696/602013696 bytes, exactly the reported unique backing totals. The full paged export is in each `engine_inventory_capture/raw/engine_inventory.json`; a last-page count181/182 in the transport manifest is not the merged snapshot's693/694 total.

The237 native-size-null rows are explained by the raw records, not extrapolated into GPU allocation estimates:

| Each repeat: ownership=none | Count | Native ID / logical bytes | Meaning |
|---|---|---|---|
| `Native GPU resource not materialized` | 69 | 0x0 /0 | Registered objects such as cubemap_gen/default_ui/gizmo without a materialized ID3D12Resource |
| `Pipeline state object has no ID3D12Resource backing` | 168 | 0x0 /0 | PSO-related registry objects; their driver/PSO internal memory is not reported as resource allocation bytes |

All237 are kind=unknown and native_allocation_bytes=null. Null does not establish zero total GPU/driver cost; it explicitly lacks an ID3D12Resource backing to size. No guessed native bytes are added.

Each repeat also contains110 ownership=shared rows, all owner_tag=ConstantBuffer. Their logical sizes sum70688B and all reference a single2097152B native backing. These are existing logical slices in one committed UPLOAD Page, not Placed Resource allocations or cross-resource Heap aliasing. Count the parent once. Dedicated ownership rows345/346/346 plus one shared native and one swapchain native account for the347/348/348 unique backings. Dedicated/shared telemetry labels do not imply the future allocator's Dedicated/Placed policy has been implemented.

Raw inventory SHA256 values (also present in each capture manifest):

- 01: `8ad1596ac3c9ec1c64d67ef12e37b03353d35b7d9ca3a1c561c9965520c8b388`.
- 02: `db0b97e7f07f3f41b82cf25c4df93050bc64609bf197361d1b1d3bfb1dd68c07`.
- 03: `a315cccdb27abb91b6cf5b8b0812a5a09a8c747bc58bd8f0fb6ca50c5f22f4c4`.

Each repetition retains `editor-stop.json`, stdout/stderr/runtime log, `l0_capture/validation.json`, memory/reconcile data and raw memory.stats, plus separate complete engine inventory and its source evidence manifest. Initial inventory cohort01 repeat01/02 pipe failures remain rejected even though all three WM_CLOSE shutdowns returned0. A minimal Python connection-race repair preceded this fresh successful cohort02; missing captures were not converted into PASS.

Earlier evidence stays retained and excluded from acceptance:

| Attempt / evidence | Outcome and interpretation |
|---|---|
| Visible ordinary3D attempts01–06 | Missing runtime/plugin setup, mismatched native viewport, obsolete probe assertion or foreground gate failures; no failed run reused as accepted timing or golden evidence. Thresholds were not relaxed. Workload was refrozen to the existing supported hidden case before Gate. |
| `M0/hidden3d-release-01/` old v1 probe cohort | Repeat02 exited0xC00000FD after teardown logs despite complete frames/probe callbacks; entire cohort INVALID. No fault module/stack was captured. It is not a passing teardown or a proven production bug. |
| `M0/hidden3d-release-control-probe-off-01/` | Three same-binary probe-OFF processes passed; useful control scope, not proof that the old probe caused the fault. No old-v1 create metrics enter v2 tables. |
| `M0/release-crash-diagnostic/` | Ten debug-heap and eight standard-heap debugger ON/OFF diagnostic children exited0 with no captured exception; no performance values accepted from debugger runs, and no root cause claimed. |
| Old v1 manual post-loop drain protocol | Replaced by v2 normal Application Finalize ownership; current fresh v2 cohort passed. This establishes acceptance of the new test protocol, not a diagnosed production fix. |

## Gate M0 outcome

Technical Acceptance Criteria **PASS**:

- Native creation/special-resource coverage and separate slice/native lifetime chains are audited, with ownership and later-stage seams explicit.
- Environment, isolated Debug/Release builds, numerical RHI/GBV regressions and reproducible CPU RED are recorded.
- One Debug and three optimized Release v2 scene/create processes, plus three complete independent static memory inventory/normal-exit processes, passed with the source/config/adapter/evidence boundaries above.
- M0 introduces test tooling and opt-in collection only; production allocation policy is unchanged. The coordinator performs final diff review and registers the independent checkpoint before M1. Checkpoint identity is maintained in progress.md.

This gate does not certify unimplemented FreeRangeAllocator/Placed lifetime/activation, full M5 churn, residency attribution, exact cross-build golden equality or a performance improvement. Those obligations remain in their specified milestones.