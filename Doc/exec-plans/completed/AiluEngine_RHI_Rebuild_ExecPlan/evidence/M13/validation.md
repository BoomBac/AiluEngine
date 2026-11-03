# M13 validation — 2026-11-02

**Status: BLOCKED（D095）; M14 not started.** Implementation and available core correctness checks passed; remaining acceptance is explicit below.

Historical D095 snapshot. The later user-authorized sky repair and new DLL evidence are recorded in [sky-cubemap-fix.md](sky-cubemap-fix.md) (D097).
The original Editor sky failure below remains historical evidence; the latest Editor blocker is deferred_lighting.

## Version and scope

- Checkout: `C:/Users/liusongchen_e/OneDrive/AiluEngine`, master, HEAD `be86f556865240422c22eaa58d38a9a778cd8eac`.
- Existing M11/M12 dirty work was retained. This iteration is uncommitted; no whole-worktree reset or stage/commit was performed.
- Final Engine SHA256: `1FB0BAD4701A76975D88FE69FD2F875C01B147F3B267215AA3901224C3C49934`.
- Evidence root: `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M13/2026-11-02/`; `delivery-manifest.json` records actual binary hashes.
- Windows DX12 / NVIDIA GeForce GTX 1050; actual OPTIONS5 reports no DXR support. Debug profiler remains ON, source cache points to this checkout.
- User requested only key correctness acceptance. Full performance matrices/wrapper profiling were not rerun; D036 remains deferred, not measured PASS.

## Implemented boundary

The context remains the unique composition owner. SDK-free concrete Device/Queue/Swapchain/Render service references preserve existing ownership,
worker queues, registry publication and fence retirement. Queue core functions were moved without changing their algorithm or lock order.
The new physical texture adapter uses exact public descriptions without implicit SRV/bindless creation. Render resource wrappers and owned graphics
shader requests remain migration seams; this is not full Asset separation or a new Compute/DXR pipeline creation API.

Window teardown now drains submitted GPU owners before freeing its RTV allocation and closes its event. Zero-size resize is ignored; oversized resize
and duplicate registration fail explicitly. Native Present renders optional ImGui only when finalized DrawData exists.

See `api-audit.md`, `rhi-contract.md`, `rhi-dependency-before-after.md` and current `Doc/architecture/rhi-dx12.md`.

## Actual checks

| Evidence | Result | Meaning / limit |
|---|---|---|
| `build-debug-final05.log` | PASS | Full normal Debug build, including Editor; Player is excluded from ALL |
| `build-debug-device05.log` | PASS | Final Device fixture compiled/linked |
| `build-debug-player06.log` | PASS | Explicit Player Debug target compiled/linked |
| `cpu-final04/` | PASS | Caps46, CommandTypes165, StateMapping57520, DescriptorLifetimeModel, packet ctor/dtor28478 with live0 |
| `cpu-final04/headers.log` | PASS | 16 public roots / 18 transitive headers; no SDK or Render/Scene/Assets includes; standalone public-header compilation also passed |
| `device-debug-05/` | PASS | 442 checks; 384 actual GPU readback words; 9 physical texture cases; 4x MSAA; 18 dual-window cycles/36 resizes; HANDLE606→606 |
| `device-gbv-05/` | PASS | Same442/384/9/18/36 under GBV; HANDLE642→642 |
| `cmd-worker-04-gbv/` | PASS | 12 iterations, serial/parallel completion-order oracle, six active batches/stop, packet and fence retention |
| `buffer-readback-04-gbv/` | PASS | Six asynchronous readback iterations, callback/lifetime oracle |
| `cmd-resize-stop-04-gbv/` | PASS | Six GPU/worker-pending resize and stop cycles, pixel/readback oracle |
| `state-overlay-04-gbv/` | PASS | Overlay correctness and 64 real concurrent submits with increasing completion fences |
| `state-submit-failure-04-gbv/` | PASS | Pre-execute rollback and post-execute unfenced-failure stop behavior |
| `desc-worker-04-gbv/` | PASS | Six descriptor/worker lifetime cycles |
| `state-lifetime-04-gbv/` | PASS | 100k creation churn; active0/pending0/resident2/state entries2; submitted=completed6273 |
| `native-queue-05-debug/`, `native-queue-05-gbv/` | PASS | Each13 checks/0errors; native three-queue Wait/Fence, Resolve/Indirect; not production public multi-queue support |
| `editor-05/` | FAIL | Actual visible Baseline3D Editor, final DLL/current shader sources, exit1; known sky pipeline contract conflict, no presented screenshot |

All nine final Engine-dependent GPU fixture runs have zero Debug errors, complete InfoQueue polling evidence and unchanged protected workspace files.
The independent native fixtures also report zero errors and no runtime failure. Callback transport is unavailable on this runtime; polling is explicit.
Nine protected files were restored after the Editor run. No test Editor/RhiValidation/native-queue process remains.
Existing Type/Material allocator warnings remain; these checks do not assert whole-process leak freedom.

Texture boundary cases verify native allocation dimensions/formats/flags/mips/samples and typed-view interpretation/ranges, including independent D24S8
aspects and nonzero 3D W slices. They do not claim rendered pixel equivalence for every texture type. Actual words/pixel oracles belong to their separate
copy/worker/resize cases. Shader file edits use isolated output files: the original snapshot stays immutable, async service compilation changes content key,
and Device creation consumes the resulting owned request. Timer route identity was checked; timer accuracy was not benchmarked.

## DEV / BND disposition

| Gate | Current evidence / remaining condition |
|---|---|
| DEV-01 / DEV-02 | PASS on current device: Texture/Buffer/Sampler/View/Graphics PSO and native caps/format/MSAA queries; disabled AS and malformed requests reject |
| DEV-03 | PASS for supported production Graphics queue and independent native multi-queue fixture; no new public Compute/Copy queue advertised |
| DEV-04 / DEV-06 / BND-06 | Hidden multiwindow, imported backbuffer identity, delayed resize, stale View rejection and pending-GPU resize PASS; visible Editor/focus/background acceptance pending |
| DEV-05 / BND-02 | Async graphics Shader service, changed content key/old request retention, owned PSO and timer identity PASS; actual PIX/RenderDoc/menu pending |
| DEV-07 / BND-01 | Legacy routes preserved; native/frontend/worker regression PASS. Every method's owner/thread and retained behavior is listed in API audit; not every UI menu was exercised |
| BND-03 / BND-04 | Existing six-active-batch/parallel, concurrent submit and async readback/early-release regressions PASS |
| BND-05 | BLOCKED: actual PIX/RenderDoc capture/menu evidence absent; static forwarding is not a successful capture |
| BND-07 | PASS include scan + standalone headers + full Debug/explicit Player compilation |
| BND-08 | PARTIAL: real unsupported DXR device gates PASS; supported-hardware AS/DispatchRays run unavailable |
| DEV-08 | Not complete: BND-05/06/08 remaining acceptance is not promoted to PASS |
| DEV-09 | Available Debug/GBV and bounded churn PASS; does not replace supported-DXR or whole-process leak evidence |
| DEV-10 | Deferred D036; no measured performance PASS, not a correctness blocker |

## Failed and earlier attempts retained

- `device-debug-03/`: access violation in ImGui DX12 RenderDrawData during independent Present, because no ImGui frame had finalized. Fixed with the optional DrawData guard.
- `device-{debug,gbv}-04/`: early350-check fixture on the same final production DLL, before the additional texture/input boundaries. Do not relabel it as442 checks.
- `build-debug-player05.log`: post-build copy failed because it overlapped a running test. Retried serially after test exit; `player06` succeeded without configuration changes.
- `editor-05/`: `Graphics pipeline shader=sky_atmosphere ... colors=1 ... depth=0 write=true ... stencil=true ... Enabled depth or stencil requires a depth attachment`.
  This matches the preserved M11 baseline conflict. No M11 shader workaround or validator weakening was made in M13. The Editor test used current shader sources,
  copied into a fresh fixture alongside the previously generated Baseline3D assets; old evidence was not modified. No image or strict M0 comparison passed.

## Commands and resume

Build only with `cmake --build --preset build-debug`; excluded targets additionally use `--target RhiValidation` or `--target Player` on that same preset.
Device runtime command uses `Test/RunRhiValidation.ps1 -Case DEVICE-INTEGRATION -Iterations 6 -Warmup 0` and the same command with `-EnableGBV`, fresh output roots.
Each existing runner directory retains its exact command, binary hash, arguments, result and workspace-integrity files.

`Test/SummarizeRhiDevice.py --root F:/AiluEngine/TestArtifacts/RHI_Rebuild/M13/2026-11-02 --engine F:/AiluEngine/artifacts/out/engine/lib/x64/Debug/Engine_d.dll`
verifies final DLL identity, core results, debug evidence, bounded windows and restoration. It writes `validation-summary.json`; exit2 means
BLOCKED_BY_REMAINING_ACCEPTANCE, distinct from an internal check failure/exit1.

Resume M13/T13.4 only. First resolve or explicitly disposition the existing sky contract conflict, then rerun actual Editor/presentation and Capture acceptance.
Complete BND-08 on supported DXR hardware. Preserve these raw failures and version boundaries. M14 remains TODO.
