# M1 — Frame Identity & Context

Status: PASSED (2026-12-07; scoped runtime, native and temporal evidence in progress.md) · Prerequisite: baseline collected · CPU submission capacity = 1

## Purpose / Scope

分离 Logic Tick、Frontend Frame、Backend Completed Count、SwapChain Image、GPU Fence 五种身份。建立唯一的前端帧上下文，并让 Renderer/RG/Camera/Material/Stats 的帧语义显式。此阶段不改变 Worker 调度、不移除 `WaitForRender`、不变更资源回收时序。

## Baseline / Relevant Files

- `Engine/Inc/Render/RenderingData.h`: `RenderFrameContext` 已有 `_frame_index`, `_frame_resource`；扩展它而不是另造 Renderer 上下文体系。
- `Engine/Src/Render/RenderPipeline.cpp`: `Render`, `Setup`, `EnsureGameViewOutput`, `RenderCameraViews`；`Engine/Src/Framework/Common/Application.cpp`: `RenderUIOnly`, `PresentFrame`, `EndFrame`, `LogicLoop`。
- `Engine/{Inc,Src}/Render/GraphicsContext.*`, `GpuCommandWorker.*`, `CommandBuffer.*`, `Renderer.*`, `FrameResource.*`, `Material.*`, `RenderingStates.*`。
- `Engine/Src/RHI/DX12/D3DContext.cpp` (`PresentImpl`, `EndFrameImpl`), `Engine/Inc/RHI/DX12/D3DContext.h`；`Render/Camera.cpp`, `Render/SceneRenderPreparation.cpp`, `Render/RenderGraph/RenderGraph.cpp`, `Render/RenderGraph/RenderGraphTextureDebugger.cpp`。
- `Render/Features/{TemporalAA,AutoExposurePass,VolumetricFog,VolumetricClouds,DDGI,RayTraceGI,SunVisibilityPass,StreamlineSrPass}.cpp`, `Render/Features/Surfel/SurfelGI.cpp`, `Render/StreamlineSR.cpp`, `Render/ImageCapture/`, `Render/FrameDebugger/`, `Framework/Common/MemoryDebugService.cpp`。

## Design

### 1. Identity contract

| Identity | Owner / lifetime | Use |
| --- | --- | --- |
| Logic tick | Application | UI layout/animation tick, events, time, gameplay |
| Submission frame ID | Main admission, monotonic u64 | renderer, RG, scene/view data, jitter, material snapshot, terminal, capture correlation |
| Consuming frame ID | Worker, explicitly taken from frame/group | recording, job trace, backend statistics |
| Backend completed/present count | backend, atomic read-only progress | legacy progress telemetry; never a key for frontend work |
| Slot index + epoch | resource manager (M2) | frame allocations, reset and reuse |
| Backbuffer index | DX12 SwapChain | native image selection only |
| Fence value | queue timeline | GPU completion / resource retirement |

`frame_id == 0` is valid; use explicit invalid marker or optional when no frame is admitted. Do not use integer zero to mean missing ID. Preserve render ID monotonic across runtime mode toggles; do not reset it with Worker start/stop. An aborted admitted ID is never reused. Skipped logic ticks (minimized/CPU-only/no rendering) must not consume a render ID. Backend completed count may differ from ID after abort; do not manufacture equality by skipping IDs silently.

### 2. Extend existing RenderFrameContext and frame admission

Conceptual contract (adapt minimal fields to existing names, not an extra abstraction layer):

```cpp
struct RenderFrameContext
{
    u64 _frame_index = 0u;
    FrameResource *_frame_resource = nullptr;
    u32 _frame_slot = 0u;
};
```

- Keep render frame sequence generator at common frontend admission (GraphicsContext or existing central frontend owner); not DX12 backend. Use a single helper on the scene and UI-only path. Do not duplicate sequence counters in `RenderPipeline` and `Application`.
- M1 retain prior-frame wait. After skip/resize eligibility checks, reserve new frame ID before frame-related cache/capture/setup work. Pass ID into `FrameResourceManager::NewFrame(frame_id)`, Setup and `BeginSubmissionFrame(frame_id)`. Keep existing safe ordering of NewFrame and Begin (Prelude commands from setup must remain before draw). In M2 refine this into a reserved/active slot ticket.
- Maintain explicit producing context through `RenderEditor`, terminal enqueue, `Application::EndFrame` Seal. Frontend upload closes before terminal, not Seal. `after_update_delegate` may enqueue legal next-frame Prelude but cannot mutate current frame context. Clear producing context after Seal/abort.
- For internal code that cannot reasonably take a context argument in M1, allow a single Main-only accessor for admitted frame ID; assert it is valid and called on frontend owner or pass explicit ID to joined jobs. No implicit TLS-selected frame for mixed threads. Eliminate ambiguous renderer queries in hot path rather than implement GetFrameCount as thread-dependent.
- `GetFrameCount()` in DX12 remains existing backend counter temporarily for diagnostics; rename explicit backend query if helpful but do not repurpose it. Write a callsite inventory with file/function and intended domain; include Editor and framework files, not just Render.

### 3. Migrate frontend render data

- `Renderer::SetupFrameResource` binds explicit context once; `Renderer::RenderView` fills `_frame` from it, not `_p_context->GetFrameCount`. All views/cubemap faces/shadow passes of the same submission use same frame ID, separate view IDs. `_prev_fs` remains existing previous production slot; verify no backend uses it.
- `RenderPipeline::EnsureGameViewOutput`, view cache cleanup, Camera preparation, SceneRenderPreparation last-used keys: use producing frame ID. Calls outside frame use explicit logic tick/creation metadata as appropriate, never a bogus render ID.
- `Camera::PrepareRenderFrame` already accepts frame index; propagate it to jitter evaluation (`Camera.cpp` Halton code). Every call per camera/face within one frame uses intended sequence. Avoid advancing camera history twice for one view.
- Features (TAA, Fog, Clouds, DDGI, Surfel, exposure, RTGI, SR, sun visibility): use `rendering_data._frame._frame_index` or pass explicit ID to internal cache/prepare method. Use the correct existing per-view history rules; do not change sampling formulas or add frame duplication. `StreamlineSR` vendor frame token follows the frame data captured for that evaluation, not backend live counter.
- `CommandBuffer` draw snapshots (currently active slot / gfx count / frame allocator) use admitted context for all three. `Material::BuildDrawStateSnapshot` and related cache key must correspond to that same frame. Existing ownership and allocator behavior unchanged until M2.
- `RenderGraph` recording/compile, texture debugger and image capture bridge: attach frame ID at source. All asynchronous result/callback metadata captures ID by value. Do not rederive when callback fires.
- `ResourcePool`, `GpuResource::TouchUsageFrame`, memory age counters: classify producer/backend/logic/diagnostic. An age calculation must compare IDs in same domain and guard `current >= last`; keep actual resource retirement based on fences, not arbitrary frame age. `Application::GetFrameCount` legitimate UI/logic users remain unchanged. D3D descriptor retirement paths using logic count must be audited M2/M3 for actual fence safety, not mechanically replaced.

### 4. Submission ID and stats

- Add explicit ID to `SubmitParams`/group metadata with optional/no-frame semantics for legacy Prelude and standalone resource paths. At Begin assign existing Prelude to current frame before consuming; M4 formalizes multi-frame queue. Worker `OnWorkerBeginFrame`, `RecordCommandGroup`, `EndFrame`, capture/log zones use group/consuming ID. A frame-local submission index remains monotonic and starts at 1 (existing convention).
- `GraphicsContext::SubmitWorkerCommands` terminal takes frontend counters using producing ID, not backend counter. `RenderingStates::BeginBackendFrame(id)` starts matching backend aggregate; final snapshot explicitly tags ID. Audit aggregation reset and `TakeResolveStats` against async readers; M3/M4 finish independent frame stats as needed.
- Preserve existing single-frame terminal and seal semantics. No backend code may query Main's mutable `_cur_frame_res` to determine consumed frame. Do not introduce atomic frame ID as a replacement for explicit capture of commands.

## Implementation Steps

1. Inventory `GetFrameCount`, `_frame_count`, frame modulo, frontend stats, `GetActiveFrameSlot` callers. Save classifications and intentional exceptions in progress. Record baseline mode and render capture output before change.
2. Introduce shared render admission/ID generator and extend `RenderFrameContext`; route normal scene and UI-only paths, terminal/Seal. Check CPU-only, minimized/no-window, offscreen and first-frame conditions.
3. Migrate Renderer/Camera/RG and snapshot code; then feature/capture/debug/telemetry callsites. Maintain GPU history algorithms unchanged.
4. Bind worker group/record/capture stats to explicit ID; validate no ID changes during one admitted frame, no implicit live backend ID for frontend semantics.
5. Build and run gates; capacity still 1. Do not start M2 with unresolved wrong-domain caller that affects rendering or lifetime.

## Validation / Acceptance Criteria

- [x] Build succeeds with existing project configuration; editor + player + offscreen + UI-only smoke. Verify no frame admission when rendering skipped; frame 0 valid; abort/restart ID not reused.
- [x] Trace at least 100 frames each single-thread and multi-thread, verify one admitted ID maps to one terminal/Seal/completion, matching per-frame stats and captures; no ID changes inside renderer or jobs.
- [x] Fixed camera/scene: baseline vs new output for TAA jitter/history, auto exposure, DDGI/Surfel or other enabled GI, volumetrics; no new flicker or history resets. Multi-view/cubemap same frame ID, view IDs distinct.
- [x] Draw snapshot keys and frame allocator use same explicit producing ID and slot; `_prev_fs`/history behavior unchanged.
- [x] Inventory all frontend/backend count users, remaining calls justified by domain. No new data race introduced by accessor; no unconditional behavior changes to worker/pool/fence.
- [x] Record evidence in progress; M1 PASSED only after all gates. M2 is unlocked by this acceptance. Temporal evidence covers the fixed-scene captures; unaligned stochastic GI tails are retained as a limitation, not a claim of full stochastic equivalence.

## Progress / Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes / Resume Protocol

Use progress.md. Record source drift and classification exceptions. No M2 resource lifetime changes or capacity=2. Resume from last verified step; keep baseline synchronization.
