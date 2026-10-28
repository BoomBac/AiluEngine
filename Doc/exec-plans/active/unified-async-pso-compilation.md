# Unified asynchronous PSO compilation

## Purpose
Unify graphics, compute and DXR native pipeline creation behind one owned background compiler, controlled by EngineConfig, so optional recipe prewarm does not run driver compilation on the window thread.

## Scope / Non-goals
Include native creation, immutable input ownership, pending/ready/failure handling, synchronous fallback and shutdown. Preserve Shader artifact formats, strict package validation and existing user changes. DXC preprocessing/Shader reflection remain on their existing calling threads. First use of a required unfinished pipeline may wait; this change does not skip draws or dispatches.

## Architecture constraints
- D3DContext owns the compiler; no new singleton. A bounded set of compiler-owned background threads executes native work; neither JobSystem waiters nor the shared resource-loading pool execute it.
- Workers own native descriptors, bytecode, root signatures and result state; never mutate live Shader containers or capture Shader raw pointers.
- Graphics/compute share the existing driver library. DXR state objects and shader tables use the same scheduler.
- Drain/cancel compilation before destroying pipeline cache/device. Running driver calls cannot be forcibly canceled.
- Reflection changes come from normal code generation. Default build: cmake --build --preset build-debug.

## Relevant files
EngineConfig.h; Render/PsoCompiler; D3DContext; D3DGraphicsPipelineState; D3DShader; D3DRayTracingShader; GraphicsPipelineStateObject; focused PSO tests; Doc/architecture/rhi-dx12.md.

## Current milestone
M2: locally runnable validation complete; native DXR state-object/SBT acceptance awaits a capable adapter.

## Progress
- [x] Inspect graphics single-flight, compute hydration/bind, DXR builder/table creation and runtime teardown.
- [x] M1 implementation; PsoCompilerSmoke PASS (async/sync, all three task kinds, native failure, cancellation/drain, bounded parallel work); targeted diff --check passed.
- [x] M2 local checks: Debug Engine/Editor/Player build; scheduler priority/lifecycle; native graphics/compute async and sync paths, pending handles, dispatch, concurrent single-flight, hot reload and raster readback; strict-package native/RenderDoc/injected runs and image analysis; actual Player main-loop progression and close; architecture updated; targeted diff reviewed.
- [ ] M2 native DXR state-object/shader-table execution: UNAVAILABLE on this adapter (DXR Tier 0). Build/common task-kind coverage is not native DXR acceptance. Plan remains active for this external hardware gate.

## Decision Log
- Use context-owned dedicated workers: JobSystem waiters can steal work onto the main thread, and shared ThreadPool resource loaders could occupy every worker while waiting for a queued native PSO.
- Player preserves an explicit application cache override for isolated acceptance; normal user cache routing remains unchanged.
- A shared future owns each immutable native result. Shader metadata preparation stays on its existing thread; consumers wait only for required native state.
- Required consumption promotes a queued request ahead of optional prewarm; an active native call remains non-interruptible.
- Async mode is published by the main thread into an atomic compiler snapshot; producers never read mutable reflected config. Changes affect new requests.
- Native handle queries are passive before/pending upload. Late failed consumers cannot overwrite a newer retry generation.
- One bounded compiler worker initially; cancel unstarted work on shutdown and join running calls.

## Surprises & Discoveries
- Doc/exec-plans/TEMPLATE.md does not exist; this plan includes the repository-required sections directly.
- Compute currently modifies binding maps while hydrating; scheduling the whole CompileKernelVariant would race dispatch preparation.
- Initially graphics prewarm dispatched then joined JobSystem batches; the new implementation represents native Pending separately and removes that join.
- DXR native descriptors borrow builder storage; build those descriptors inside the owning worker, retaining DXIL/root signature references.

## Validation
Evidence: `F:\AiluEngine\TestArtifacts\unified-async-pso-20261028-001\report.md` and `image-analysis.json`. Final binaries: `runtime-delivery` (diagnostic overlay; original package untouched).
- Full Debug builds pass; final incremental release-check build covers the retry-generation guard. Normal codegen generated the new reflected EngineConfig property; no generated files were edited manually.
- Scheduler smoke covers all three kinds, async/sync, native exceptions, required-before-optional ordering, concurrency bound, shutdown cancellation and active-call drain. Existing PSO lifecycle smoke passes.
- Native Shader/PSO smoke passes async/sync graphics+compute, native compute dispatch, nonblocking handle inspection, 32 same-key consumers, different keys, Shader hot reload and native raster oracle [496,1024,496,0,1024,0]. No D3D12 error/corruption messages in that test.
- Original strict-package data: native 120-frame control and multiple 240-frame RenderDoc runs (engine loading and external injection), including multithreaded rendering and prewarm enabled, capture FinalBlit PNG x2, zero runtime Shader source compilation and successful harness shutdown.
- A 36.8757-second native Compute PSO call ran on a compiler worker while the main thread continued frames/capture. Shutdown waited for that active call and canceled five unstarted requests (failed=0).
- Actual final Player.exe main loop with RenderDoc: 739 -> 1817 frames, Responding=True in both probes; WM_CLOSE processed; render/context/input shutdown logged and process exited. This particular run did not retain the OS exit code; harness runs returned success.
- Four contiguous 1600x900 image sets were inspected/analyzed. Native vs RenderDoc max channel difference 2/255, P99=0, RMSE=0.01496/255. This is output analysis, not blanket Editor interaction acceptance.
- Native DXR is UNAVAILABLE (Tier 0). Conditional capable-adapter state-object/SBT coverage is in the GPU regression; no hardware DXR PASS claimed.
- Focused-test build failures were non-exported DX12 test calls and a missing required DXR Shader name; corrected to the public custom-command path/named factory. Final builds pass.
- Original package already reports optional missing terrain_height/color assets and reflected-type allocator leak notices; unchanged, not PSO regressions.
## Outcomes
Implementation and local acceptance completed. `_enable_async_pso_compilation` defaults true in both the source header and normal Editor/Player-staged JSON; false preserves synchronous new requests. `MaxConcurrentPrewarm` controls the context-owned worker count at startup. The original external package was not overwritten; isolated runtime copies are diagnostic overlays, not freshly staged/verified distribution packages.

Native DXR execution remains an explicit open acceptance item requiring a DXR-capable adapter. Do not archive or reinterpret build/common-queue coverage as hardware DXR PASS.
