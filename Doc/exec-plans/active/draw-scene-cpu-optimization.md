# Draw scene CPU optimization

## Purpose
Reduce measured per-frame scene draw CPU work with small changes and comparable develop profiles.

## Scope / Non-goals
Focus on ready-state lookup and other independently measurable redundancies. Preserve draw ordering, resource
versions, shader hot reload, rendering behavior, and existing user changes. No submission architecture rewrite.

## Architecture constraints
Respect frame allocator and buffer version lifetimes, shader variant readiness and layout invalidation, and the
render-thread ownership of material binding caches. Source is authoritative.

## Relevant files
Material.cpp, Material.h, Buffer.h, GpuResource.h, Shader.cpp, RayTracingShader.cpp, CommandBuffer.cpp,
Renderer.cpp, D3DGraphicsPipelineState.cpp, D3DSwapchain.cpp, RenderingStates.h, AutomationCaptureService.cpp,
EngineConfig.h and its generated EngineConfig.gen.cpp.

## Current milestone
None active. M4 and M5 are complete; further work requires selecting a new measured hotspot.

## Progress
- M1 rejected: the ready-state cache was unsafe and the layout lookup experiment showed no detectable FPS gain.
  Both candidate changes were removed; this is a decision on an experiment, not a performance PASS.
- M2 PASSED for pref_test: source review, Debug/develop builds, offscreen capture, two-run FPS comparison, VS
  hotspots, frame comparison, and user-reported live material update and visual inspection. Additional scenes and
  automated material mutation regression remain deferred; this PASS is limited to the recorded conditions.
- M3 PASSED for pref_test under recorded conditions: debug build, develop build, uncapped FPS, VS profile,
  PSO preview capture set, and a comparison against the confirmed M2 profile. Visual acceptance beyond the
  offscreen preview is not claimed.
- M4 PASSED for pref_test under recorded conditions: debug/develop builds, offscreen scene captures, PSO
  preview/compute captures, two uncapped FPS runs, and a PNG comparison against the M2 capture.
- M5 RETAINED as a measured work reduction: the last measured frame resolved 0 sampler indices and reused
  the cached index set 225 times. FPS separation from M4 is not established because the runs overlap.
- M4 implemented: GpuResource exposes CurrentBufferDataVersion; Material, ComputeShader and RayTracingShader
  snapshot capture no longer run dynamic_cast<GPUBuffer*> for every binding.
- M5 implemented: FramePropertyBlockCache keeps the six standard-lit sampler indices and view-mip-bias mask
  while (texture sampler revision, material property version) is unchanged. Two diagnostic counters expose
  sampler index resolves and cache hits through render.submission_stats.
- M3 implemented: D3DGraphicsPipelineState resolves the five fixed global descriptor-table root slots once in
  UploadImpl and BindImpl replays them without per-draw name-map lookups.
- M2 implemented: within each PrepareMaterial call skip repeated material pointers for the same data key;
  distinct pointers sharing a key still execute in encounter order. No cross-frame caching or upload changes.
- Baseline: develop build passed; VS CPU session captured in F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/baseline.
- Ready-state cache experiment reverted: Shader::Compile transitions Ready to Compiling, so a persistent true cache
  is not safely terminal. Its single profile did not establish a performance improvement.
- M1 candidate: reuse the already resolved binding layout within one CaptureDrawState call (removed).
- The candidate builds with Debug and develop; frontend run and two-frame DeferredLightingPass capture completed.
- Original implementation rebuilt and profiled with confirmed pref_test scene and camera; hot-reload preview batch
  passed on the removed candidate. Broader variant transition and live visual acceptance were not claimed.
- User confirmed the temporary material edit was undone; the acceptance Editor was closed normally.

## Decision Log
- User explicitly authorized build-develop for performance comparison; build-debug remains required validation.
- Reuse the project from the existing Editor shortcut; record actual scene and limitations rather than assume it.
- Present(1,0) requests VSync, so 170 Hz measurements cannot establish uncapped throughput. A temporary,
  process-local AILU_PROFILE_UNCAPPED=1 switch used Present(0,ALLOW_TEARING) only after a DXGI support check;
  it was removed after the M5 measurement.
- The temporary switch was replaced by the reflected EngineConfig field `_enable_vsync` (default true).
  Disabling it selects Present(0,ALLOW_TEARING) only after a DXGI tearing feature check; unsupported systems
  warn once and fall back to VSync. The default remains VSync-on.

## Surprises & Discoveries
- The repository's specified ExecPlan template is absent; this plan retains the required sections.
- Active scene observed after the experiment: pref_test, 896x512 SceneView; baseline scene identity was not queried.
- Shader::Compile explicitly changes Ready to Compiling, contrary to the Material.cpp terminal-state comment.
- The M3 profile's top attributable self hotspot was the per-binding dynamic_cast<GPUBuffer*> in
  Material::CaptureDrawState (2,334 samples, 3.7%); the same pattern existed in compute and ray-tracing
  capture. This drove M4.
- M3 profiling also showed sampler index resolution at 2.6-3.5% inclusive on the per-frame material block
  rebuild path, which drove M5.
- Removing the sampler index work did not separate the uncapped FPS runs from M4, despite the counters
  reaching zero resolves per frame. The FPS harness has run-to-run spread comparable to the expected gain;
  the retained M5 justification is the measured per-frame work reduction, not an FPS delta.

## Validation
Compare matching binaries, PDBs, project, scene, window state and collection intervals. Report CPU sampling,
build, runtime, and visual checks separately. Preserve original evidence in F:/AiluEngine/TestArtifacts.
- Baseline 39.28 s: 57,040 samples, DrawSceneMesh 14.1%, CaptureDrawState 10.5% inclusive.
- Layout 38.87 s: 61,675 samples, DrawSceneMesh 14.0%, CaptureDrawState 10.0% inclusive. Sampling proportions
  and process load differ; one run does not demonstrate a speedup or comparable frame time.
- Ready-cache experiment and layout run both captured two consecutive 896x512 DeferredLightingPass frames.
  Their first PNGs differ by RGB mean absolute values 0.0174/0.0145/0.0123 on a 0-255 scale; camera positions
  differ by about 0.0001 and the experiment is not the original baseline. No before/after visual PASS claimed.
- After run: pref_test, 1,635 scene draws, 918 adjacent candidates, 1,041 queued batches. Original baseline
  scene/camera and frame counters were not recorded independently.
- Confirmed original baseline: pref_test, scene GUID 529dd5e8-0a5a-434c-b1b3-50769eddfcdf, 896x512,
  1,635 scene draws, 918 adjacent candidates, 1,041 batches. VS: 39.28 s, 62,543 samples,
  DrawSceneMesh 14.2% and CaptureDrawState 10.4% inclusive. Existing candidate run: 14.0% and 10.0%; these
  are not proof of improvement because there is only one controlled run each and no frame-normalized sample counts.
- Confirmed baseline and candidate DeferredLightingPass captures each contain two consecutive frames. First-frame RGB
  mean absolute differences were 0.00120/0.00100/0.00102 out of 255, RMS 0.139/0.135/0.155; camera position
  differs by approximately 0.000001. This is a narrow pass comparison, not live visual acceptance.
- Rendering.PsoHotReloadPreviewCapture passed in develop offscreen mode, including red-to-blue pixel checks; report
  F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/layout/hot-reload/report.json.
- Original develop baseline FPS: pref_test, 896x512, 1,635 scene draws, 1,677 total draw commands, 20 s warmup,
  foreground window, no VS collector during measurement. Over 35.308 s the graphics frame counter advanced 5,987
  frames (169.57 FPS, about 5.90 ms/frame). Thirty-one approximately one-second apart instantaneous FPS readings:
  minimum 157.49, median 170.78, mean 172.20, maximum 193.11. RPC polling perturbs the run; the first frame query
  round trip was 162 ms, so the counter-derived rate is approximate. This is not a frame-time percentile measurement.
  Raw samples: F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/baseline-fps/fps_samples.json.
- FPS baseline process PID 30992 did not exit promptly after WM_CLOSE and logged repeated asset-save warnings.
  The optimization source was restored; rebuilding the develop binary is deferred while that process owns it.
- PID 30992 subsequently exited; optimized develop build restored. Same-method candidate FPS run: pref_test,
  896x512, 1,635 scene draws, 1,677 total draw commands; 5,979 frames over 35.272 s = 169.51 FPS. The original
  baseline was 169.57 FPS. One run per version shows no discernible change and does not establish performance parity.
  Raw candidate samples: F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/layout-fps/fps_samples.json.
- Uncapped M2 baseline: 189.87 and 187.31 FPS; optimized: 197.87 and 205.29 FPS (second optimized sample in same
  process); 35 s each, 896x512, 1,635 scene and 1,677 total draws. Not a statistical estimate or frame-time percentile.
  Present interval 0 with tearing was confirmed in each first-run log; no display settings were modified.
- VS uncapped baseline: FillMaterialData 4,673 inclusive samples in 38.78 s; M2 1,687 in 37.57 s, approximately
  62.7% fewer samples per second. Engine PDB matched in both; M2 Editor PDB did not match and was not resolved.
- Uncapped baseline and M2 each captured two consecutive DeferredLightingPass frames. First-frame RGB mean absolute
  difference 0.00117/0.00105/0.00098 out of 255; RMS 0.139/0.143/0.156. Captures were visually inspected;
  repeatable performance across more scenarios remains open.
- User inspected the normal VSync foreground Editor and reported scene appearance and material updates normal;
  they confirmed the temporary edit was undone.
- Rendering.OffscreenSceneCapture passed for pref_test using the M2 develop binary; report is
  F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/material-dedup/offscreen/report.json.
- M3 uncapped FPS: pref_test, 896x512, 1,635 scene and 1,677 total draws; 7,933 frames over 35.226 s =
  225.21 FPS, versus uncapped M2 197.87/205.29 and baseline 189.87/187.31. Evidence:
  F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/pso-slots. One run per version; not a frame-time percentile.
- M3 VS profile (Engine PDB matched, Editor PDB mismatched): 39.84 s, 63,434 target samples, BindImpl
  inclusive 1,695 samples (2.7%) versus uncapped baseline 6,284 (9.9%) and M2 6,812 (10.7%); the fixed
  global bind lambda fell from 3,551 self samples (5.6%) to 50 (0.1%). Report:
  F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/pso-slots/analysis/report.md.
- M3 PSO preview set passed offscreen (PSO, wireframe PSO, PSO hot reload); report
  F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/pso-slots/preview/report.json.
- M3 debug build passed for all targets (Engine_d, Editor, AiluBlenderLiveLink).
- M4 uncapped FPS: two independent launches, pref_test, 896x512, 1,635 scene and 1,677 total draws.
  Run 1: 8,721 frames over 35.597 s = 244.99 FPS. Run 2: 8,970 frames over 35.630 s = 251.76 FPS.
  Same method as the M3 225.21 FPS run. One pair of runs per version; not a percentile measurement.
  Raw samples: F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/m4-dynamic-cast/fps-run1, fps-run2.
- M4 debug and develop builds passed. Rendering.OffscreenSceneCapture passed at 896x512 and at the default
  1491x902; the 1491x902 first frame differs from the M2 capture by RGB mean absolute 0.0164/0.0136/0.0120
  out of 255, RMS 0.671/0.585/0.518, with 469 pixels above a 10-level channel difference; the images were
  visually inspected and show the same scene. Reports:
  F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/m4-dynamic-cast/offscreen,
  F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/m4-dynamic-cast/offscreen-fullsize.
- M4 PSO preview, wireframe, hot-reload and compute captures passed offscreen. Rendering.PsoRecipeBudget
  failed its fixture precondition (requires 1,000 recipes; native_create_peak=1, runtime_producers=12) and is
  not attributed to this change. Report:
  F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/m4-dynamic-cast/pso/report.json.
- M5 first-frame image is pixel-identical to the M4 1491x902 OffscreenSceneCapture (all channels: mean
  absolute, RMS and max difference 0). Report:
  F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/m5-sampler-indices/offscreen-fullsize/report.json.
- M5 uncapped FPS: three independent launches, same scene/size/method. Run 1: 248.31 FPS, run 2: 251.47 FPS,
  run 3: 256.55 FPS. The M4 runs were 244.99 and 251.76 FPS. The ranges overlap, so no FPS separation is
  established. Raw samples: F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/m5-sampler-indices/fps-run1..3.
- M5 submission stats on run 3 (last completed frame): 1,677 material captures, 1,424 binding cache hits,
  14 full rebuilds, 239 global updates, 96 cbuffer uploads, 225 sampler index cache hits, and 0 sampler index
  resolves. File:
  F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/m5-sampler-indices/fps-run3/submission_stats.json.
- M5 PSO preview, wireframe, hot-reload and compute captures passed offscreen; debug and develop builds
  passed. Reports:
  F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/m5-sampler-indices/pso/preview-report.json,
  F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/m5-sampler-indices/pso/compute-report.json.
- After removing the temporary uncapped Present switch, develop and debug builds passed and
  Rendering.OffscreenSceneCapture still passed (105 CPU/GPU frames); report
  F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/m5-sampler-indices/final-offscreen/report.json.
- Permanent `_enable_vsync` toggle validated with the develop binary: true -> 169.49 FPS over 35.63 s
  (VSync-limited, 896x512, pref_test); false -> 239.55 FPS over 35.65 s with one RenderThread log line
  "VSync disabled: Present interval 0 with tearing." Debug and develop builds passed. Raw samples:
  F:/AiluEngine/TestArtifacts/draw-scene-cpu-20261027/vsync-config/vsync-on, vsync-off.
  The config was restored to true after validation.

## Outcomes
No M1 optimization retained. M2 lowers measured material preparation CPU under the tested conditions.
M3 passes the recorded build/FPS/profile/preview checks and removes the fixed global root-slot name lookups
from the per-draw bind path. M4 passes the recorded build/FPS/capture checks and removes per-binding RTTI
from draw-state snapshot capture. M5 is retained with pixel-identical output and zero sampler index resolves
per measured frame; its FPS gain is not established. Remaining measured hotspots (not started): per-frame
binding full rebuilds, draw submission bucketing/sorting, RHI command dispatch, and buffer-handle lookups.
VSync is now controlled by the reflected `_enable_vsync` EngineConfig field (default true); setting it false
uses tearing-aware uncapped presentation when the display supports it.
