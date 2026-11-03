# M13 boundary acceptance resume — D100

2026-11-02. **M13 PASSED, key correctness acceptance (D102; D033/D036/D101 apply). M14 not started.**
This file records the current run separately from D095–D099. User D101 explicitly accepts automation commands instead of real clicks.

## Environment and versions

- Checkout: `C:/Users/BoomBac/OneDrive/AiluEngine`, HEAD `be86f556865240422c22eaa58d38a9a778cd8eac`; pre-existing M11–M13 dirty work retained.
- Artifact root: `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M13/2026-11-02/boundary-resume-01/`.
- NVIDIA RTX 5070, driver `32.0.16.1742`; actual Device/native queries report supported DXR. This differs from D095's GTX 1050.
- Historical M13 raw F: artifacts are absent on this machine. The repository's historical reports remain records, not newly rechecked raw evidence.
- First rebuilt Engine: `21ECC05489C6B9A7009DE1A81C41C1DF1638D7C3D728CE357B8277D79A9436F6`.
- PIX Present-order repair: `848405468118B7B7458E30A4D7AAEF0B2EC08CB9827C6C1CF55AAD762B2B7AE0`.
- Additional Buffer/Counter identity repair: `C147D178625785929342423583B45E61E3F3684389F4F7ABC7681FE8A8C35F54`.
- Dummy InfoQueue bounds checks: `E394210186F2F9E87AC8484E420514A98CA6884575147845B65460F25223DD13`.
- Final public `DeviceCaps` name, avoiding the actual Win32 `DeviceCapabilities` macro collision:
  `798493AC717FDBA83502C962AF2A005CCE9513AD1243308B222D7F3E7795B0C0`.
- Last capture-target selection increment, used by final command captures/DXR/native queue:
  `C9FB0465F27A3CF5C0C70F7E3BEE8FBA53699287CCC9B88388F982D872BD68A1`.
  Only focused-window-to-primary-window fallback changed after the core matrix; it is not claimed that every core run used this DLL.
- Debug profiler remains ON; performance matrices are deferred under D036, not measured PASS.

## Source changes and reasons

The context still owns the existing Device/Queue/Swapchain services, registry and retirement protocol. No new RHI owner or dispatch layer was added.

1. `D3DContext::PresentImpl` previously ended PIX immediately after the first registered window's Present, although Begin selected the focused window.
   End now follows all window Presents under the existing lock. Submission and fence order are unchanged.
2. RenderDoc startup exposed a real Buffer View rejection. `renderdoc-init-debug-04/cdb.log` records the local error string
   `Buffer view resource belongs to another device`, from `EnvironmentSHPartial` creation. RenderDoc's resource wrapper does not accept
   `GetDevice(IUnknown)`. Buffer and Counter now first obtain `ID3D12Device`, then compare canonical `IUnknown` identities, matching the existing Texture View path.
   Real foreign-device rejection remains required and is tested with WARP resources. The later destructor AV during exception unwind is separate evidence.
3. `render.capture_gpu` adds a small external-effect automation route to the unchanged legacy capture facade. It validates arguments, rejects absent
   graphics context, and returns `requested`, never `completed`. It does not create a new native capture state machine.
4. A real RenderDoc dummy InfoQueue returned success with a zero-sized retrieval filter. The diagnostic capture now checks both size responses and
   explicitly rejects unavailable evidence instead of dereferencing an empty buffer. Actual tool capture can run separately with the probe explicitly disabled.
5. The new public capability type is `DeviceCaps`: unlike `DeviceCapabilities`, Windows headers cannot silently rename it or create include-order ambiguity.
   No fields, serialization or reflection metadata changed. Full Debug, Player and fixtures were rebuilt.
6. A real Common-window capture click exposed a null Engine focus window. Capture now uses the focused Engine window when available, otherwise the
   existing application's primary window; no new owner/registry is added. Absence of both remains explicit failure. Final automation with no window input
   exercises this path successfully for both tools. Full final Debug/Player builds passed.

The new Editor runners use isolated runtime/project copies and current Engine resources. Native menu input uses actual arranged widget rectangles;
ImGui coordinates require an inspected screenshot. Input is restricted to the selected Editor PID/client area, with bounded foreground handoff.

## Completed evidence

| Evidence | Actual result and boundary |
| --- | --- |
| `build-debug-01/02.log`, `build-targets-01.log` | Complete Debug and explicit Player/RhiValidation build, first Engine version |
| CPU logs and `cpu-results.json` | DeviceCaps46, CommandTypes165, StateMapping57520, descriptor lifetime model and public headers16/18 PASS |
| `device-debug-01`, `device-gbv-01` | Each441 checks, 384 readback words, nine texture boundaries, 4xMSAA, 18 dual-window cycles/36resizes; complete message evidence/0errors |
| Device handles | Debug753→753/peak753; GBV788→788/peak788; DXR supported branch omits one unsupported-device negative, explaining441 versus old442 |
| `dxr-editor-01` | Actual RenderThread/graphics jobs, six window operations plus screenshot foreground step, RPC and two rendered FinalBlit frames after each operation; exit0 |
| `dxr-editor-01/numeric_analysis.json` | DXR→Compute→DXR, 12 native FP32 frames; all finite/nonblank, each group's engine-frame steps1/1/1; settings/camera/nine files restored |
| `dxr-editor-01/editor-presented.png` | Actual foreground screenshot inspected: native Editor, scene geometry and sky visible |
| `capture-pix-02` | Actual Editor/legacy facade PIX capture18,777,244bytes;720 frames/0validation errors/exit0; nine files restored; first Engine version |
| `capture-pix-02/replay-resource.log` | Actual single GPU playback and event268 RTV export exit0; resulting UI/scene PNG inspected |
| `pix-multiwindow-03` | PIX-order repair DLL: two known-color backbuffers, target ordinal1, actual capture5823bytes, complete callback evidence/0errors |
| `pix-multiwindow-03/events.csv` | Actual PIX export includes two ClearRenderTargetView and two Present events, followed by successful single playback |
| `build-debug-08.log`, `build-targets-08.log` | Complete Debug and explicit RhiValidation/Player after identity repair PASS |
| `build-view-09.log`, `view-native-gbv-01` | Current identity repair:71 checks/19GPU/0errors, including real second-device Buffer and Counter negatives |
| `build-debug-12.log`, `build-targets-12.log` | Full final Debug, Player, RhiValidation and native View fixtures PASS |
| Final Device / production matrix | Device Debug/GBV each441; CMD-WORKER, BUFFER-READBACK, CMD-RESIZE-STOP, STATE-OVERLAY, STATE-SUBMIT-FAILURE, DESC-WORKER, VIEW-INTEGRATION and RG-UAV PASS/0errors |
| `state-lifetime-final-debug-d033` | Full100k, all20 branch checks and independent numeric analysis PASS; resident/state entries2, pending0, retired100000, submitted=completed6273 |
| `state-lifetime-final-gbv-d033` |10k GBV, all19 applicable branch checks and independent numeric analysis PASS; original100k GBV failure below retained |
| `view-native-final2-gbv` | Final73 checks/19GPU/0errors, exact WARP native/public capability comparison, AS allocation and foreign-device negatives |
| `caps-final.log` / final public-header scan |46 checks and SDK-free16roots/18headers PASS; Windows-first native and public-only includes both compile |
| `infoqueue-dummy-01` | Real RenderDoc dummy queue:4 checks PASS; unavailable evidence rejected, preservation and message-limit policy restored |
| `infoqueue-native-debug-01`, `infoqueue-native-gbv-01` | Each35 checks PASS; normal callback and forced polling/injected-message integrity preserved |
| `pix-multiwindow-final/replay` | Core798 DLL, two actual clear events/two Presents, successful full PIX GPU playback and capture-SHA-bound analysis PASS |
| `build-debug-15.log`, `build-targets-15.log` | Complete finalC9 Debug and explicit RhiValidation/Player PASS; packet target built in14 |
| `packet-final/result.log` |28478 packet constructors/destructors, live0, expected failure/duplicate-return coverage PASS |
| `capture-auto-renderdoc-final` | FinalC9 actual Editor automation→legacy facade→26,172,158byte RDC; request/frame/completion/exit0/restoration PASS; NoWindowInput=true |
| RDC `replay-summary.json` / `thumbnail.png` | Actual local single GPU replay exit0, capture SHA matches; extracted rendered Editor/scene thumbnail inspected |
| `capture-auto-pix-final/replay` | FinalC9 actual Editor automation→legacy facade→18,751,519byte PIX; full actual single GPU playback exit0, SHA matches, normal exit and restoration |
| `dxr-editor-final` | FinalC9 actual RenderThread/graphics jobs, NoWindowInput=true; DXR→Compute→DXR12 native FP32 frames, each1/1/1; independent numeric analysis PASS, settings/camera/nine files restored |
| `native-queue-final-{debug,gbv}` | Each13 checks/0errors/exit0; independent native three-queue Wait/Fence, Resolve and Indirect; production public Queue remains Graphics only |
| `validation-summary.json` / `delivery-manifest.json` | Cross-version evidence, raw-failure dispositions, hashes and restoration; `PASSED_KEY_CORRECTNESS_D033_D101`, failures=[] |

The window run observes real foreground/background HWNDs, IsIconic, resize bounds and restored bounds; API returns alone are insufficient.
The native DXR output sanity check is not a bitwise Monte Carlo golden comparison or a full UI theme acceptance.

## Retained failures and corrections

- Initial sandboxed build could not write F: outputs; authorized unsandboxed build succeeded without changing presets.
- `capture-pix-01`:360 clean frames/exit0, but hidden-window discovery and buffered CSV trigger assumptions prevented a request. Remains FAIL.
- `build-debug-03.log`:LNK1201 writing Engine PDB while an isolated PIX Editor was active; after process exit, serial full build04 succeeded.
  PIX can inspect original symbol paths even when the executable/DLL is copied; subsequent build/capture operations are serialized.
- `build-targets-04.log`:new fixture accessed protected Application::OnEvent through its base type. Corrected only the test derived type/template; targets05 passed.
- `pix-multiwindow-01/02`:fixture's PIXGetCaptureState GPU-bit assumption failed. First run also loaded PIX after D3D12 debug initialization.
  The fixture now loads PIX first, records state values without claiming their semantics, and requires independent actual replay events.
- `capture-pix-02/replay.log`:PIX embedded screenshot export failed with `0x80004003` after event export. The separate full GPU playback/RTV export succeeded;
  the original screenshot error remains recorded.
- `pix-multiwindow-03/resource.log`:PIxtool cannot export an unbound RTV at a clear event. The independent two-Present event oracle remains the acceptance evidence.
- `capture-menu-renderdoc-01`:startup failed before menu. `debug01` had an invalid quoted project argument and is not evidence of the original failure;
  debug02/03/04 correctly isolated the Buffer identity exception and secondary unwind fault. Debugger exit0 only means debugger command completion.
- `capture-menu-renderdoc-02`:identity fix passed the original failure and Renderer feature initialization; a later AV is being diagnosed. No RenderDoc/menu PASS claimed.
- The second RenderDoc failure is now identified by `renderdoc-init-debug-05`:dummy InfoQueue returns S_OK/size0. The standalone4-check negative above
  validates explicit rejection. Skipped-probe tool runs set `ValidationClean=null`; their transport cannot stand for a zero-error Debug/GBV run.
- `view-native-final-gbv`:the fixture assumed WARP was unsupported for DXR. This machine actually reports tier1.1 and creates an AS buffer.
  The corrected test compares actual queries/allocation behavior; it does not label software rendering as unsupported hardware.
- `state-lifetime-final-gbv`:100k GBV encountered838/232 after the10k checkpoint and lost the device, with secondary failure-path cleanup exceptions.
  The already accepted D033 contract uses100k Debug plus10k GBV. Actual old `M3/2026-11-01/standalone-native-gbv` independently reproduces838/232 at75449
  with `engine_loaded=false`; both environments identify RTX5070/driver32.0.16.1742/Windows26220. Old SDK hashes/Windows revision are unavailable;
  this is not proof of an identical SDK cause. The original current FAIL is not promoted to PASS, and no RHI algorithm was changed to bypass it.
- Menu runs03–06 retain their driver/transport failures. Run06 actually opened Common Debug through native input, but its fixed profiling window expired
  before the external screenshot-guided capture click. A bounded capture-only mode now exits gracefully after actual file completion, with no RHI-message
  or performance claim. The visible Window-row center also overlaps the existing SceneView resize zone; another point inside the same native label works.
  Popup-versus-resize input priority is an existing UI follow-up; no production UI state or geometry was modified for this RHI task.
- Menu07 genuinely clicked Capture RenderDoc; the service rejected null Engine focus. Its complete warning is preserved. This led to the primary-window
  fallback increment above, not weakening tool validation. After D101, no further desktop input was sent; both final captures and final DXR use commands only.
- Earlier partial `pix-multiwindow-03/replay-analysis.json` predates strict replay-summary input. The final analyzer requires successful real replay exit code
  and matching capture SHA. `pix-multiwindow-final/replay-analysis.json` uses this corrected route; event export alone is not a GPU replay PASS.

## Acceptance disposition and remaining follow-ups

- DEV-01/02/03/06/07 and BND-01/02/03/04/07: actual Device/Queue/Swapchain/async Shader/native/header/core matrix passed; API/ownership audit remains in its companion files.
- DEV-04/BND-06: dual-window native lifecycle/36resizes and earlier actual foreground/background/minimize/resize plus rendered-output observations passed.
  The final increment changes Capture target selection only; no window lifecycle or queue scheduling algorithm changed.
- DEV-05/BND-05: D101 accepts commands instead of real clicks. Both actual Editor tool requests produced real files and successful real replay; no desktop input
  was sent in final captures. RenderDoc's dummy InfoQueue remains explicitly unavailable, with separate4-check rejection and35×2 normal Debug/GBV evidence.
- BND-08: supported RTX5070 real AS/DispatchRays and Compute fallback now have actual12-frame evidence. The unsupported-device gate is the historical D095
  GTX1050 report plus unchanged query/gating source and current explicit capability-negative tests; its old raw F: directory is not present on this machine.
  WARP currently supports DXR1.1 and is not relabeled as an unsupported environment. This does not close M12's separately retained dynamic Upload/AS update tests.
- DEV-09: complete accepted runtime message evidence, real fence/readback and bounded lifecycle passed under D033. Extra100k GBV FAIL remains recorded as above.
- DEV-10/performance: D036 deferred, not measured PASS. Full matrices, strict historical M0 image comparisons and full B1 Light/Dark UI acceptance were not rerun.

No remaining key correctness blocker under D033/D036/D101; M13 is closed. General initialization-failure cleanup, long-GBV instrumentation cause,
Popup/resize priority and Common-window sizing are follow-ups, not claims of fixes. Existing M11/M12 user-release limits remain intact.
The plan stays active because later milestones remain; this run stops at M13, with M14 untouched. Existing dirty work is retained and uncommitted.
