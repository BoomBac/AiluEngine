# M14 key correctness validation

2026-11-02–03. **PASSED_KEY_CORRECTNESS (D106)**, failures=[] / blockers=[]. Read `validation-summary.json` and `delivery-manifest.json` in the artifact root for final status and version binding.
The tables below describe the actual validation scope, not an unconditional PASS over pending tests.

- Checkout: `C:/Users/BoomBac/OneDrive/AiluEngine`; HEAD `be86f556865240422c22eaa58d38a9a778cd8eac`, master.
- Existing M11–M13 dirty changes remain; M14 adds no commit and does not start M15.
- Root: `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M14/2026-11-02/`.
- Core Engine: `C0570352B01AEC2625ECC17F8C0BE13E972E82F72F0DF4A7FE42C0226302FA1E`.
- Final Engine: `C53CA00A2DFF30DC392BF739C3266666839D9D2F4E5529AC19D5881245FB91DB`.
  `version-boundary.json` binds eight source hashes and explicit core evidence directories. Five RHI source files remain unchanged;
  three later pass-integration files contain corrected old-version access declarations; Editor PickPass also declares/binds its existing depth input.
  `final-integration-delta.patch` records their exact delta against reconstructed core source hashes. The final Editor-only depth fix leaves Engine unchanged;
  its Editor EXE is `F27DC947ACE3743ECA8BDDCD55CBF9BBDBF026313F9E5E307B8B4075BE1BD982`.
- Current runtime reports Windows 11 `10.0.26220`, RTX 5070 driver `32.0.16.1742`; full adapter inventory is retained in runner summaries.
- Debug profiler ON; optional FSR/Streamline/OIDN_GPU OFF. Performance remains deferred under D036, not measured PASS.

## Source and lifetime contract

See `rg-contract.md`, `business-bridges.md` and `interop-audit.md` for actual owning functions and call paths.
Five production files implement the core defects: `RenderGraph.h/.cpp`, `D3DTexture.h/.cpp`, and `Shader.cpp`.
Actual Editor execution exposed three caller declarations in `CommonPasses.cpp`, `VolumetricClouds.cpp`, and Editor `PickPass.cpp`:
DynamicMotion and ApplyOutline load/blend into RTVs; TileReproject preserves a generated tile through its UAV. They now declare those
actual access kinds for the old-version dependency rather than claiming an SRV sample. Producer dependencies and strict validation remain.
SelectBuffer's existing second shader pass performs depth occlusion; RG now declares/binds FinalDepth with a command-local Load override,
matching the existing Immediate path. No DAG algorithm, resource registry, queue scheduler, UI widget, production shader, or external SDK feature is added.
Existing command-local attachment load overrides and explicit clears remain the executable pass-policy adapter; unused
`ResourceAccess` load/store/clear display fields are not claimed to have become an executable attachment API.

## Gate mapping

| M14 / archive IDs | Concrete evidence | What it establishes |
| --- | --- | --- |
| RG-01, RG-03 / RG01, RG02 | RG-CONTRACT; TEXTURE-INTEGRATION | Physical arrays/3D, pre-upload metadata/ReCreate, explicit 1D/MSAA legacy-query rejection; same-name native identity, imported/swapchain output ownership |
| RG-02 / RG01, RG04, RG05, RG10 | RG-CONTRACT, RG-IMPORT, RG-UAV, STATE-CORRECTNESS | Immediate→RG selected mip→native callback→readback, exact float4 values, untouched subresources, cross-version conflict rejection, native state/barriers |
| RG-04 / RG07 | TEXTURE-POOL, FRAME-POOL, CPU resource-pool smoke | Canonical physical equality independent of pass policies, forced hash collision, no reuse before actual submitted fence |
| RG-05 | Actual Editor/capture and business-effects captures | Only the actual active passes and exact selected resources identified in the resulting manifests count as covered |
| RG-06 / RG09 | Actual RenderThread DXR→Compute→DXR session | Real AS build/DispatchRays and twelve raw output frames, capability and numeric checks; not a Monte Carlo bitwise golden |
| RG-07 / RG07, RG08 | DEVICE-INTEGRATION, CMD-RESIZE-STOP, DESC-IMGUI, BUSINESS-BRIDGE, actual Editor | Native window/backbuffer and descriptor lifecycle, actual in-flight material publication, old/new pipeline pixels; desktop interaction evidence distinguished from hidden-window tests |
| RG-08 / RG08 | BUSINESS-BRIDGE, BIND-INTEGRATION, ShaderPsoIdentitySmoke | Typed and legacy 3D GPU write/read; old reflected bindings reject unsupported physical-wrapper usage; material publication and same-pointer Shader snapshot/recompile coverage distinguished |
| RG-09 / RG06, RG10 | Native callbacks, BUFFER-READBACK, current PIX/RDC capture + independent replay | Resource/list retention, delayed completion, entry/exit state and fence; OFF optional SDKs remain Not Configured |
| RG-10 | Individual rows above and final aggregate | No aggregate PASS over missing core evidence |
| RG-11 / RG03 | RG-STATIC 1000 frames; LIFE 100k Debug / 10k GBV | Persistent source identity, every copied pixel, bounded native pool/state/fence working set; layered D033 lifetime contract |
| RG-12 | Collected Editor samples only | Full performance matrix deferred by D036/current key-only scope; historical thresholds/FAIL preserved |

## Reproducible commands

Build uses only `cmake --build --preset build-debug`; explicit targets include RhiValidation, Player and the relevant standalone smoke tests.
`run-production.ps1` in the artifact root records the sequential runtime commands. Each case also has `command.txt`, `run-summary.json`,
`result.json`, complete native message evidence and workspace integrity. Existing PASS results are reused only for the same Engine DLL;
the final manifest preserves executable hashes rather than pretending all tests used one fixture executable.

Independent analyzers: `AnalyzeRhiValidation.py` for graph pixels/pool/descriptor cases; `AnalyzeRhiStateCorrectness.py` for the native barrier oracle;
`AnalyzeRhiCommandPacket.py` for worker/resize; `AnalyzeRhiBinding.py` for binding; `AnalyzeRhiStateLifetime.py` for actual lifetime counters.
`SummarizeRhiRenderGraph.py --root <root> --engine <Engine_d.dll>` validates run versions and independently checks business/static CSVs.
`evidence-index.json` selects explicit final attempts; failed directories are preserved.

## Retained failures and corrections

- `rg-contract-red-01`: original C9 DLL; initial handle, transient export identity and graph membership all failed, exit1/zero Debug errors.
- `business-bridge-red-01`: original C9 DLL; first physical-3D legacy-compatibility assertion failed, exit1/zero Debug errors. The negative
  check reproduces the unsafe bridge without deliberately dereferencing a null legacy `Texture3D` cast.
- `business-bridge-green-01`: typed and legacy volume GPU values passed; first Material Draw crashed because the standalone fixture omitted
  `FrameResourceManager::NewFrame`. Fixed only test initialization; the final 39-check run passed with two actual GPU-gated publications.
- `rg-static-final-gbv`: first copied GPU pattern matched, but baseline was frozen before startup worker uploads were drained. The first
  EndFrame added default resources. Fixed the fixture's bootstrap, without changing the working-set bound; `rendergraph-static-bootstrap.json`
  independently records state entries3→63 and submitted21→89/completed89 before the measured frames.
- `rg-static-final-gbv-02`: 1000 frames, 32000 matching pixels; three transient native resources, resident63/peak66/final66, pending0,
  submitted=completed3091; final six source subresources unchanged. This serialized readback workload is not a performance benchmark.
- `cpu-final-01/PathTracingDenoiserSmoke` and `denoiser-baseline-control`: both current and original C9 DLL asserted on missing TimeMgr under
  profiler ON. Added only CPU fixture LogMgr/TimeMgr RAII; `cpu-final-02` rechecks that fixture and explicitly reuses the other nine same-DLL PASS results.
- Historical M13/M3 100k GBV device errors, old performance FAIL and unavailable raw M0 evidence are not relabeled by this work.
- `editor-before-01`: the isolated fixture omitted `Engine/Inc/Render/ShaderInterop.h`, causing shader compile failure and secondary old-DLL teardown AV.
  After restoring the current include to the fixture, `editor-before-02` exited normally with240 frames/zero validation errors and a real foreground screenshot.
- `editor-final-01`: C057 strict graph validation rejected DynamicMotion's false SRV+RTV declaration before a valid frame. Normal close and restoration
  were recorded; it is not a visual PASS. C53 `editor-final-02` then passed240 frames/zero errors, native foreground screenshot and independent analysis.
- `editor-before-after.json`: old C9 and final C53 use the same138 shader sources; their704×384 native scene payloads match all1,081,344 bytes exactly.
  This single same-input correctness comparison is not the frozen M0 performance matrix.
- `rg-editor-final-01`: actual RPC rejected the owned but unregistered Cloud feature. No test settings were applied before that read-only failure;
  Editor exited normally. `Renderer::_features` deliberately omits Cloud; the independent existing Cloud fixture explicitly calls `AddFeature` instead.
- `rg-editor-final-02`: Fog and TAA native captures succeeded; Bloom was absent because `ResolvePostprocessSettings` disables it in scenes without a
  global PostprocessVolume. Runtime settings and selection were restored. The next fixture adds a default volume through existing undoable commands,
  then undoes it and verifies the original empty volume set; production registration/settings are not changed.
- `cloud-scene-final-01`: current production Cloud/TAA through the existing384-frame fixture,2110 native captures,185 reprojection frames, Debug error0.
  Transport, dependency/ping-pong/history/resize/cut and other algorithm gates passed. The existing `cloud_signal_present` threshold remains FAIL
  (RGB maximum about0.000112 versus required0.001); the full `acceptance_pass=false` is retained in both old and new runs.
- `rg-editor-final-03`: seven outputs captured; actual native selection exposed the missing SelectBuffer DSV. The failing isolated process could not
  complete runtime RPC restoration, but its source-file backups were restored and the temporary scene was never saved. The actual depth binding was fixed.
  `rg-editor-final-04` then passed eight outputs × four contiguous native frames, including Fog/TAA/Bloom/ToneMapping/FinalBlit/selected ApplyOutline;
  real foreground selection/clear, camera/settings/source restoration and temporary global-volume Undo were independently verified. The presented outline
  and transform gizmo were visually inspected. An analyzer boolean regex was corrected to accept the actual `input=false` log format; raw GPU output was reused.
- `cloud-before-after.json`: initial old/new raw comparison FAIL retained. The original fixture reset TimeMgr before BeginFrame, which immediately overwrote it.
  The test now freezes time in prepare_render after BeginFrame. `cloud-frozen-before-after.json` passes all2110 payloads bitwise and384 observations exactly;
  `cloud-scene-{before,final}-02` still have full quality `acceptance_pass=false`, solely the original signal gate. No shader/light/threshold change hides it.
- `dxr-editor-final-01`: final Engine, actual RenderThread/graphics jobs, DXR→Compute→DXR12 native frames; independent analysis PASS, errors=[];
  camera/settings/source files restored. This is actual AS/dispatch evidence, not merely capability or fixture allocation.

## Acceptance boundary

M14 is PASSED for the authorized key correctness scope. Core C057 and final C53/F27 evidence are bound separately.
PIX actual capture and pixtool open/save-event-list/single-playback pass; RenderDoc actual RDC, native one-loop replay and thumbnail export pass.
The thumbnail was visually inspected. Both replays bind the exact capture SHA256; capture workspace files were restored.
RenderDoc InfoQueue evidence remains unavailable, not zero errors. Native Debug/GBV and actual Editor message evidence are separate gates.
The full Cloud signal-quality result remains FAIL on both old and new binaries; all2110 controlled native payloads match exactly.
Performance matrix is deferred under D036; FSR/Streamline/OIDN_GPU remain Not Configured. M15 was not started.

