# M3 validation — independent Agent preview

**COMPLETE — automated acceptance passed on 2026-12-04.** M4 was not started.

## Scope and isolation

Source `F:/AiluEngine/Worktrees/vfx-m1`, branch `codex/vfx-m1-isolated`, baseline HEAD `0ea5818bdf559c62a5545e2455f509ec3288d8da`.
Build/cache outputs are under `E:/AiluEngineIsolated/vfx-m1`. The artifact root below is
`F:/AiluEngine/TestArtifacts/VFX/M3-20261204`. Verification processes were hidden/background; Editor used offscreen graphics and private fixture,
user/config/cache directories. No user Editor was closed. Changes remain uncommitted; original unrelated dirty baseline/presets were preserved.

## Final gates

| Check | Result | Evidence relative to artifact root |
|---|---|---|
| Debug compile/link | PASS Engine/Editor/Player + all8 smoke targets | build-08-result.json / build-08.log |
| CPU codec/simulation/authoring/render data/Scene/runtime Automation | PASS all6 | runtime-04/results.json, exact argv/cwd/exe+DLL hashes |
| Raw DX12 VFX pixels | PASS17 captures,all3 blend modes,HDR,flipbook,soft depth/per-view cases | gpu-01/VfxRenderSmoke-fixture/VfxRenderSmoke-report.json |
| Full renderer | PASS673frames,3views,TAA/Bloom,3lifecycle/resource cycles,native errors0 | gpu-02/VfxPipelineSmoke-fixture/VfxPipelineSmoke-report.json / D3D12Validation.json |
| Forced Lit / EV independence | PASS global Lit/Wireframe at EV-2:PNG delta0;EV0 output energy increases | gpu-02/VfxPipelineSmoke-fixture/vfx-forced-lit-policy.json / forced-lit-pixel-comparison.json |
| Native Registry/RPC + images | PASS8 real PNGs,discovery/limits/controls/versions/cancel/stale/close,ReadOnly probe,exits0 | run-06/native-editor-m3-summary.json / rpc.jsonl |
| Determinism / diagnosis and repair | PASS rewind2.0→.3 versus direct.3:pixel delta0;baseline/repair delta0;defect/repair6774 changed pixels | run-06/captures/ and workflow.determinism / defect_repair_pixel_comparison |
| Pending readback lifecycle | PASS3 cases with in_flight1,completed0/requested1;old work cancelled;new project PNG valid;exit0 | lifecycle-03/lifecycle-output/vfx-preview-lifecycle.json |
| Preview projection contract | PASS create square and resize to1.5/.5 aspect | lifecycle-03 report.preview_projection_create_and_resize |
| Real asset reload | PASS existing Registry asset.reimport→snapshot1→2;old capture retained;stale/recreate;PNG delta0;exit0 | reimport-launch-01/reload-01/TestVfxPreviewReimport-report.json |
| Same-config Scene/Preview | PASS entire256×256 originals:max channel delta1/255;mean RGB delta.011866;statistics equal at tick29 | scene-preview-final-images/same-config-acceptance.json |
| Real Agent image feedback | PASS root viewed defect and repair PNGs,diagnosed alpha0,then applied Registry patch | manual-feedback/run-01/agent-visual-review.json / agent-repair-report.json |
| Review / packaging | task-only private index diff and apply checks;no new P1/P2 in ownership/lifetime review | review/vfx-m3.patch / vfx-m3-manifest.json |

The machine aggregate `acceptance.json` verifies reports, PNG decode/hash, versions, permissions, lifecycle counts and matching Engine DLLs.
CPU simulation/authoring and raw shader evidence is retained from earlier runs because those paths were unchanged in the final Renderer/Editor
corrections. The final high-level renderer and native Editor paths were rerun. Raw native execution has errors0 and unclassified warnings0
(3cache-miss+33fixture-clear warnings). Final full pipeline has251generic startup/cache warnings and errors0. These are not performance results.

## Actual image feedback and equivalence

The model opened the PNG transported by vfx.capture_read for an intentionally defective rising grey plume. It showed only grey background;
CPU observation reported18finite live particles and alpha_max0. Only after that image/numerical diagnosis, a revision-checked Registry patch changed
the color-over-life opacity. A new preview with identical seed/camera/time showed the plume, alive remained18 and alpha_max became.586250007.
The model opened the repaired PNG too. Edit/published revisions1/1→2/2 and2439changed pixels are preserved in the manual report. This is functional
feedback acceptance, not an artistic-quality claim.

Final independent whole-frame comparison uses the real Scene main camera and independent Preview, same asset/seed41/tick29,256² output,
pose[0,1,-6] looking forward,FOV45,AA none,EV0,black background and no Bloom/Editor overlays. Both original PNGs were opened by the model.
All mandatory runtime statistics match;2742preview pixels are nonempty. Maximum channel delta1 is below the declared3-unit tolerance, with no crop,
mask,alignment or rescaling. The earlier SceneView ROI near-match and Game width mismatch were diagnostic failures, not the acceptance substitute.

## Corrections confirmed by regression

- Preview Create and resized SetCamera originally called LookTo before OutputSize. LookTo immediately rebuilt the projection with the old aspect;
  OutputSize only changed fields. Setting output dimensions first fixes stale16:9 projection on square targets. The global Camera API was left alone.
- Forced Deferred Lit originally gated postprocess before forcing Lit, dropping preview exposure under a global Wireframe mode. Final mode resolution
  gates postprocess after the override. Native GPU pixels are identical for the same EV, and a changed EV changes rendered energy.
- Typed VfxAsset is an Object payload; explicit Asset metadata and handle revisions now flow to the pinned preview rather than calling payload metadata APIs.
- Scene::PrepareForRender runs zero-clock transform/post-animation/render-data preparation without gameplay/scripts/global camera changes.
- Common initial/delayed zero-time bursts visit all simultaneous bursts using the immutable pre-loop duplicate flag, without incrementing tick.
- Valid all-disabled assets initialize as Finished without requiring Pause; Scene regression checks available/tick0/alive0/no particle packet.
- Capture observes actual graph output/readiness and ImageCaptureService in-flight status. Finalizing is not synonymous with GPU/readback completion.
- Separate Scene tests preserve the original authored Scene revision oracle. Source/observation/timing data remains explicit; unavailable timing is null.

## Lifecycle, versions and permissions

Lifecycle capture statuses prove render/readback submission and actual in-flight work before project-root switch, session close and project service
shutdown. Old jobs are cancelled, old sessions inaccessible and old reads not-ready; a replacement project/session returns a real PNG. Cleanup exits0.
The helper also validates each single capture grant is insufficient.

Ordinary preview controls require SafeWrite. Capture requires both Registry SafeWrite and trusted-host ExternalEffect. Reads remain ReadOnly.
The explicit reimport probe starts its own private fixture Editor with the existing DestructiveWrite grant solely for asset.reimport; no Registry
permission or persistent host policy changed. It loads the typed preview before requiring published tokens, forces reload without changing asset bytes,
then proves snapshot1→2,old session stale,restart rejected as preview_stale,old capture still0/1 and new capture0/2. New PNG/simulation match exactly.
Rebinding a stale session is explicitly close/create; restart only resets time on a current pinned snapshot. No .alasset auto-watch feature was added.

Native PSO compilation uses the existing DX12 kMustComplete/EnsureReady path before drawing. Actual native pending hits and zero skipped draws are
recorded by the aggregate. The resource field pending_materials is not a native PSO counter; its transient pending window was not observed by the
lifecycle probe and is not falsely counted as such. Failed shaders/unsupported resources are not declared visually accepted by this report.

## Bounds and limits

Two sessions;resolution dimensions8..512;up to16capture times;seek0..30seconds;fixed step1/240..1/15seconds;up to120manual/replay steps per update;
up to256particle samples;8MiBread limit;8retained captures. Describe/schema expose the actual contract. Requested times are quantized using the
reported f32 step and requested/actual times are separate. A Finished effect can stop before the requested time. Automatic playback clamps catch-up
at.25s/update; its requested speed is bounded by that work policy. PNG background choices are opaque dark/black/light; transparent output is not advertised.

M4 widgets,performance,artistic quality,external MCP bridge,non-DX12 platforms,GPU simulation,motion vectors/reactive masks and cross-type global
transparent sorting are outside this acceptance. Registry discovery and real Editor RPC are the validated Agent transport.

## Failure evidence and commands

Intermediate build/runtime/RPC failures and explicit user pauses remain under the artifact root. The full old progress history was preserved as
progress-before-m3-closeout.md. Compiler fixes, test-adapter mistakes and actual product defects are distinguished; no failed run was overwritten.
The final complete run-06 supersedes the earlier split run-05/permission-01 evidence.

- Build driver: `python <artifact-root>/run-build.py build-08` — configure debug, then
  `cmake --build --preset build-debug --target vfx_m3_acceptance_targets --parallel 2`.
- GPU: `python <artifact-root>/run-m3-smokes.py <artifact-root>/gpu-02 VfxPipelineSmoke`.
- Native RPC: `python Test/RunVfxM3Acceptance.py --project <M2-runtime-10-project>/Smoke.ailuproject --output <artifact-root>/run-06`.
- Native lifecycle: `python <artifact-root>/run-lifecycle.py --output <artifact-root>/lifecycle-03`.
- Reload: LaunchVfxReimportProbe.py + TestVfxPreviewReimport.py, exact CLI grants/argv/PID in reimport-launch-01/comparison-state.json.
- Matching images: LaunchVfxScenePreviewComparison.py + CompareVfxScenePreview.py with game/black, exact settings in final launch/compare reports.
- Aggregation: `python <artifact-root>/finalize-m3-evidence.py`; review export uses private GIT_INDEX_FILE indexes only.

## Outcome

M3 is independently accepted. Stop here with uncommitted changes; keep the parent ExecPlan active for M4/M5. M4 should reuse this preview/authoring
path and the existing UI contracts when separately requested.
