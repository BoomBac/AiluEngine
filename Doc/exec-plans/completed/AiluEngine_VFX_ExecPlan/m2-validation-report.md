# M2 validation report

Status: PASS / M2 ACCEPTED (automated gates). Date: 2026-12-03. M2 only; M3 has not started.

## Isolation and baseline

Source `F:/AiluEngine/Worktrees/vfx-m1`, branch `codex/vfx-m1-isolated`, HEAD `0ea5818bdf559c62a5545e2455f509ec3288d8da`.
Accepted M1 comparison tree `e073d6fe7e5fef92ed7f4591000a9809aa14cb29`; original dirty baseline is preserved.
Build `E:/AiluEngineIsolated/vfx-m1/build/debug`; binaries `E:/AiluEngineIsolated/vfx-m1/artifacts`.
Evidence root `F:/AiluEngine/TestArtifacts/VFX/M2-20261203` (all runtime projects, configs, DDC, images and logs).
Main checkout is read-only. SDK/package junction sources are read-only; local output presets are excluded from delivery.

## Required gates

| Gate | Result | Evidence under the evidence root |
|---|---|---|
| Engine / Editor / Player + eight VFX targets | PASS | `build-17.log`; grouped `vfx_m2_acceptance_targets` via build-debug |
| Codec / simulator / immutable render data | PASS | `runtime-10/results.json`; Codec 108 checks, CPU particle stride 72 B, GPU instance stride 64 B |
| Scene persistence, modes, lifetime, identity | PASS | `runtime-10/VfxSceneSmoke*`; real slot reuse with fresh generation, stale handle rejection |
| Production Registry authoring/runtime methods | PASS | `runtime-10/VfxAuthoringSmoke*`, `runtime-10/VfxRuntimeAutomationSmoke*` |
| Actual VFX RenderGraph pixels / readback | PASS | All 17 `runtime-10/VfxRenderSmoke-fixture/captures`; float pixel oracles and PNG previews |
| Three-view / zero-view clock | PASS | `runtime-10/VfxPipelineSmoke-fixture/VfxPipelineSmoke-report.json`; all three images nonempty |
| TAA + Bloom / three authored effects | PASS within stated capture oracle | `runtime-10` three camera PNGs and linear VfxRenderPass capture |
| Native DX12 execution / teardown | PASS | `runtime-10` strict VFX scope: errors=0/unclassified=0; pipeline errors=0 over 667 frames |
| Full resource inventory / settled recovery | PASS | `runtime-10` complete GPU inventory, three cycles, pool details and post-cleanup sample |
| Native Editor SceneView + GameView | PASS | native-editor-run-03: both viewport pixels, real RPC, tick12 unchanged, graceful exit0 |
| Final task-only diff / patch review | PASS | `review/vfx-m2.patch`, private-index manifest (no shared-index mutation) |

All eight final results use build-17 binaries and the same Engine DLL SHA256 (see `final-binary-manifest.json`). Results record exact argv,
working directory, UTC start, exit code and executable/DLL SHA256. Earlier failures remain at their original locations.

## Delivered contracts

Scene Register owns VfxSystem. Its synchronous PostAnimation update follows transforms; rendering consumes owned immutable output and never
steps simulation. Components persist configuration only; Clone/PIE create fresh runtime state. Full Entity generation participates in ownership.
AssetHandle revision changes rebuild at the owner boundary while old descriptions/packets retain their versions. Disabled, deleted and unloaded
instances release current output ownership. Scene reserve budget is 262144 particles; per-view upload cap is one million instances.

AutoDestroy permission is separate from runtime playback: only PIE clones receive permission to delete opted-in owning entities after drain.
Simulate/manual Edit playback retain Finished authored entities. Runtime controls do not mutate Scene/asset revision or command history.
Configuration uses existing typed component commands/undo; strict UUID/type checks reject unresolved or wrong-type VFX references. The generic
scene.set_property schema accepts any JSON shape, then the existing concrete property writer validates its type. Permission/revision checks remain.

Packets contain copied world-space output, stable u64 birth IDs and resolved Material/Texture version references. Each View owns its upload and
private draw-material state. Feature order 485 lies after transparent meshes and before CopyColor on Camera deferred/path-tracing overlay paths;
Forward/probes are excluded. Color Load/write version, depth attachment, separate depth SRV, instance/texture reads and pre-exposure are explicit.
No new GPU particle pool, global manager, RHI API or simulation backend was added.

## Pixel and pipeline evidence

Controlled RGBA32F cases cover Alpha/Additive/Premultiplied, unsaturated HDR, two depth intersections/front occlusion/unavailable soft depth,
orthographic zero-velocity stretch, rotated nonsquare extents, four row-major atlas cells and two distinct camera/upload versions. PNGs are previews;
linear float readbacks are the numerical oracle. A draw counter alone is not accepted as pixel evidence.

The real Scene/Renderer fixture contains Fountain, Explosion and Fire assets and three camera outputs in one frame. Render-only captures retain
the same simulation time. TAA stays enabled: final capture-workload static-repeat energy delta was 17170 / 278736 (about 6.16%, within the declared 20% window).
These captures include readback frame gaps, so this is not a contiguous-frame temporal-quality or performance measurement. Bloom total energy
was 278736 on versus 93989 off; halo energy 258856 versus 87148. Zero-view one-shot simulation reached Finished at about 1.2 seconds.
Standalone camera tests do not initialize Editor overlays and do not substitute for native SceneView/GameView acceptance.

## Native messages and memory interpretation

The complete pipeline Application validation captures startup through queue/device teardown. Startup generic PSO prewarm warnings are retained
with actual counts and raw text; zero errors does not mean zero warnings. Strict raw VFX validation starts after initialization/job/GPU synchronization
and ends after completed VFX GPU work, before device teardown; holding the tooling InfoQueue through live-device reporting would report itself.
The controlled pixel fixture uses the existing synchronous-PSO option and independently captures its startup upload flush before creating a VFX pass.
The startup report retains 165 warnings: 139 cache misses and 26 generic PSO output/format warnings. Strict execution contains exactly three cache
misses (971) and 33 intentional optimized-clear mismatches (820), with zero native errors or unclassified warnings. Full pipeline teardown retains
252 warnings (224 cache misses and 28 generic PSO prewarm warnings), zero errors; see `native-message-classification.json`. GPU-based validation
is off; the real D3D12 debug-layer InfoQueue is enabled. Only those cache misses and fixture clear mismatches are classified in strict execution.
Other warnings, corruption and errors fail it. Transport must be a real InfoQueue callback or polling capture and Finish must complete.

Earlier quick memory summaries returned zero byte fields and were rejected as byte-recovery evidence. Final checkpoints use an unlimited full
GPU inventory after WaitForGpu + registry Sync, require nonzero byte totals, no truncation/pending adds, and retain every resource entry. Baseline
and each PIE exit render 128 global frames, exceeding the existing >120-frame per-slot cache retention interval. Source Scene preparation with
Tick(0) restores scene-owned skinning bindings after retiring PIE, then the authored camera is restored; no effect time advances. Cycle 2/3 must
match live resources, logical bytes, native backing and placed bytes exactly. Post-cleanup sampling follows local-reference destruction and a
submitted EndFrame/Wait. Final baseline, all three settled exits and the post-zero-view checkpoint each contain 666 live resources, 418400696 logical bytes,
623509504 unique native backing bytes and 87162880 placed bytes. After local cleanup, the live count falls to 579. These are whole-engine
registry totals, not the VFX payload cost. Pool used/capacity/retired bytes are recorded separately; retained capacity is not a leak, residency
or working-set claim.

## Failures and bounded corrections

- Early concentrated builds fixed const-query/capture/include/noncopyable-owner integration and test-only private-symbol linking. Normal AHT
  generation runs in the isolated source tree; generated code is not edited by hand.
- CPU tests exposed the real Simulate AutoDestroy authoring deletion and the generic object-only property schema; production fixes have strict
  state/revision/history regression coverage. Other Scene oracle fixes follow actual component presence and FIFO generation allocation.
- GPU fixtures needed LogMgr/GPU profiler initialization, proper upload completion, valid JSON fields, ordinary camera near clip 0.1 and correct
  alpha-over-opaque expected values. All failed logs/captures were preserved.
- build-13 passed and all six CPU gates passed. runtime-08 strict capture included generic prewarm/self-retained live-device warnings; its report
  counted unclassified warnings as errors (not actual severity errors). The updated report separates native errors from unclassified warnings.
- runtime-08 long-cycle test crashed in SkyPass -> SkinningSystem::ResolveVertexBuffer after PIE retirement. Native stack is `pipeline-cdb-01.log`.
  The render-only harness skipped normal source Scene preparation, leaving the legacy active skinning pointer on the deleted clone. Tick(0) in
  the fixture restores that binding; no generic animation refactor or reduced recovery threshold was introduced. build-14 groups both corrections.

- runtime-09 full inventory identified permanent TAA history retention per new PIE camera: four textures, +163840 logical and +262144 native bytes
  per cycle. A 10-line owner fix evicts non-current histories after >120 idle global frames; runtime-10 passes the original exact plateau gate.
- Native run-02 transport/readback success did not prove live SceneView content. Its Play branch cleared the preview camera and returned. The
  minimal owner/preview route now gives SceneView a real target, keeps Game main view first, refreshes Play/Simulate previews and avoids duplicate
  current/preview cameras. Source editing/gizmos stay disabled during Play. Final native run-03 pane-content gate passes.
- build-15/16 linked the production programs but the raw test referenced a non-exported internal query. The first scripted removal missed the
  formatted one-line call and wasted a retry; an explicit source assertion verified its removal. No Engine API was expanded. build-17 and all
  eight runtime-10 executables pass. Normal AHT output for TemporalAA/RenderView is included in the review patch.

## Limits and next step

No GPU simulation, independent VFX authoring preview (M3), human VFX editor (M4), motion vectors/reactive mask, cross-mesh global transparency
ordering, mesh/trail renderer or performance claim. Source/build, capture completion, numerical/image analysis and human live acceptance remain
separate levels. M2 gates are complete; stop here. M3 has not started. No commit, merge or push.


## Final native Editor acceptance

native-editor-run-03 uses final build-17 Editor/Engine, a fresh F: runtime-10 project copy, private user config/dock/cache and a verified PID/pipe.
Both live panes show Fountain/Explosion/Fire in the original 1491x902 window PNG, visually inspected. Interior ROI counts independently reject
black panes and gray camera icons: Scene blue1094/warm4928; Game blue2707/warm11870 (minimum8 each). Scene readback448x512 matches its native
output; Game readback320x180. Real vfx.control(set_speed=1) and inspect agree at tick12. All3effects retain tick12 across window and view captures,
at gameplay step12/run vfx-m2-native-1796292427. Gameplay stop, source camera restoration, Edit-mode check and owned HWND close finish with exit0.
Summary/rawRPC/PNGs: F:/AiluEngine/TestArtifacts/VFX/M2-20261203/native-editor-run-03/. Binary hashes: final-binary-manifest.json.
Main read-only final check: master, no VFX source in its Vfx directories. Task-only files pass private-index handwritten diff/apply checks against
accepted M1; original dirty changes, local presets, SDK mounts and artifacts are excluded. No shared-index or branch mutation, commit/merge/push.
This is automated Editor/capture/image validation, not interactive human or aesthetic acceptance. M2 complete; M3 not started.
