# M3 — Shared State, Deferred Ownership & Retirement

Status: PASSED (scoped source/runtime/image acceptance; see m3-validation.md) · Prerequisite: M2 PASSED · CPU submission capacity = 1

## Purpose / Scope

清除后端对 Main 可变“当前帧”的依赖，使 M4/M5 的跨帧协议安全。明确 Registry 读/退役、legacy RenderTexturePool lease、ImGui snapshot、descriptor/native callback、SwapChain、捕获及 destructive operations 的 ownership。不整体复制 Renderer/Scene/RG，不扩大 GPU 调度范围。默认仍保留上一帧 CPU wait。

## Baseline / Relevant Files

- `Engine/{Inc,Src}/Render/GpuResource.*`, `GpuCommandWorker.*`, `GraphicsContext.*`, `Texture.*`, `CommandBuffer.*`, `Engine/Inc/Render/GfxCommand.h`; `Engine/Src/RHI/DX12/D3DCommandBuffer.cpp`, `D3DContext.cpp`, `D3DQueue.cpp`, `DescriptorManager.cpp`。
- `Engine/Src/Render/RenderPipeline.cpp` (`FrameCleanup`, `ReleaseRetiredRuntimeScene` call), `Renderer.cpp`, `RenderGraph/RenderGraph.cpp`, `SceneRenderPreparation.cpp`。
- `Engine/{Inc,Src}/Render/ImGuiRenderer.*`, `Engine/Src/Framework/ImGui/ImGUILayer.cpp`; checkout `Ext/imgui/backends/imgui_impl_dx12.*` (not included in provided zip), Win32 backend, texture ID/descriptor queries, editor events.
- `Engine/Src/Render/Features/StreamlineSrPass.cpp`, `Render/Denoiser/OIDN/OidnGpuDenoiser.cpp`, `RHI/DX12/D3DTexture.cpp` (`RecordNativeCallback`), `Render/StreamlineSR.cpp`, external GPU lifetime service.
- `Engine/Src/RHI/DX12/D3DSwapchain*.cpp`, `D3DContext.cpp`; `Render/FrameDebugger/`, `Render/ImageCapture/`, `Framework/Common/Application.cpp`, `ResourceMgr.cpp`, `Scene/Scene.cpp`, `Assets/AssetLoader.cpp`, `Editor/Src/Automation/`, Surfel inspector/editor paths.

## Design

### 1. Establish an ownership audit matrix

Create an implementation-side audit record (in progress.md or a small adjacent evidence file) for every backend read / deferred callback that reaches frontend fields. Columns: producer, consumer, frame ticket, owner lifetime, mutation boundary, fence, required fix, evidence. Include worker recording jobs, immediate commands, async PSO, readback callbacks, resource destruction, memory stats, event handlers. Distinguish:

| Category | Rule |
| --- | --- |
| Main mutable | Scene, Renderer, RG build/compile, camera/view cache, authoring Material; no deferred raw borrow |
| Frame immutable | Draw state snapshot, command data, copied view/dispatch parameters, captured native revision, sealed UI draw data |
| Backend mutable | current consuming frame, recording jobs, native state cache, GPU timers, SwapChain image, queue tracker |
| Cross-thread service | Registry publication/resolve, queue, completion mailbox, readback, pool metadata; explicit thread-safe operations |
| GPU-owned | native resource/descriptor/command buffer, retire at actual fence, not Main tick |

A `Ref` only guarantees lifetime, not immutability or native revision stability. A mutex only protects structure, not frame ownership. If an object can change version between enqueue and Record, capture its immutable version or force a narrow explicit safe operation.

### 2. Registry retirement — keep Main collection owner

Existing `GpuResourceRegistry::RetireAndCollect` obtains `QuiescentMutation`, invalidates handle/generation, then keeps native owner until fence. `ReadScope` currently throws when gate set; `QuiescentMutation` throws when any reader exists. `Release` queues pending releases; terminal takes them and retires on PostSubmitCallback. Do not replace registry or introduce epochs.

**Chosen policy:** Main remains normal collection/destructor owner, as in scene/UI-only boundary today. Before M5, replace per-frame unconditional collection with a nonblocking `TryRetireAndCollect(completed_fence)` for regular maintenance; strict `RetireAndCollect/Clear/Sync` remain for proven quiescent teardown or drained special paths.

- Refactor shared mutation body so strict and try use same logic. Try attempts gate from reader count 0 with CAS. If readers present, return false without changing pending lists. Do not catch arbitrary exceptions and report false; device removal, allocation failure, corruption still propagate.
- If ordinary concurrent collection acquires the gate, new legitimate ReadScope admissions must not throw merely because of transient mutation. Extend existing reader gate with a rare slow wait/retry path for normal collection (atomic wait/notify if supported by project, otherwise CV with correct predicate and lost-wakeup prevention). Keep successful uncontended resolve/read admission cheap; no per-Resolve global lock. Release gate and notify before destructors execute. Strict clear/teardown still rejects illegal new admissions. Do not wait while holding queue/pool/slot lock or while calling code needing Main; review lock order. If this gate cannot be proven safe with actual reader callsites, use conservative maintenance only at drained boundaries and record blocker/behavior, do not enable unsafe Try.
- Acquire gate on Main at admission/maintenance boundary, not hot draw path. Registry publication synchronization must remain correct during collection. `ReadScope` includes all recording jobs; async PSO/other reader scopes may outlive frame. Worker complete alone is not proof of global quiescence.
- Keep pending releases tagged by last-use ownership. Audit `AdoptGpuResource`/`PublishGpuResource`, `SubmitParams::_resource_owners`, command buffer ownership collection, explicit `CommandDestroyGpuResource`. Queued N+1 references must prevent release request for the same generation, not just native deletion. For explicitly destroy/retire commands with possible queued consumers, route through owner lifetime or drain/reject illegal new use; never invalidate an admitted handle early. Release requests arising after N terminal snapshot naturally enter a later terminal (conservative), not be attached retroactively to N.
- Ensure pending release requests on stop/abort are not lost. Existing `PendingResourceReleases` cancellation/RAII must be preserved. Native destruction only after true completed fence; device removal sentinel invalid.
- Record collect attempts, success/skips, pending releases/retire/bytes, maximum age. If repeated skips cause backlog, use a bounded maintenance CPU drain at the next legal boundary (initial diagnostic trigger: 120 consecutive skipped frame-boundary collection attempts **with pending retirements**, or existing registry capacity pressure). Retry only after relevant reader jobs joined; do not GPU-idle every frame. Tune threshold only with data, log every drain. If async reader cannot quiesce safely, mark failure/blocker rather than busy-loop or arbitrarily force invalidate. No new garbage collection subsystem.

### 3. Legacy RenderTexturePool lease and cleanup

This pool is distinct from `FrameResourceManager` RG texture/buffer pools fixed in M2. Existing `RTInfo::_is_available/_released_frame/_pending_fence/_fence_value` and `RelesaeUnusedRT` global sweep are unsafe. `D3DCommandBuffer::RunPostSubmitCallbacks` releases `_released_temp_rts` after real submit but `ReleaseRT` currently ignores supplied fence (it infers later). Preserve ownership transfer from CommandBuffer -> SubmitParams -> D3DCommandBuffer and RAII cancellation.

Use lease identity `{rt_id, lease_generation, owner_frame_ticket}` (extend existing handle/metadata minimally). Add explicit release routes; semantics, not mandatory names:

```cpp
void ReleaseSubmittedRT(const RTLease &lease, u64 submitted_fence);
void CancelUnsubmittedRT(const RTLease &lease);
void RetireFrameRTs(const FrameCompletion &completion);
```

- Acquisition from `GetTempRT`/pool records current producing ticket or a standalone command owner. If re-acquired, increment lease generation. A stale release must never free newly acquired lease. Persistent registered RTs are not temp leases. Verify explicit persistent-vs-temp APIs and do not sweep all registered textures.
- On command-owned leases, existing `RunPostSubmitCallbacks(fence_value)` routes exact real fence into pool. Reuse only after lease's last use fence and CPU owners have stopped referencing it. If same lease is used by later groups, do **not** release at first group's fence: track owning frame terminal or explicit last-use transfer. Conservative default for frame leases: defer availability until owning frame terminal completion/fence, even if release earlier. Standalone actual last-use fence fast path only if proven. Preserve native tracked owners until actual fence.
- Cancellation before submit can release only if no admitted/recorded/submitted references. CommandBuffer/CommandGroup/D3DCommandBuffer destructor must know whether ownership was moved, canceled, or submitted. If partial submission uncertain, retain until known fence/drain, no fake zero fence.
- Replace `RelesaeUnusedRT()` global loop in Worker `Application::CleanupSubmittedRenderFrame` / `RenderPipeline::FrameCleanup` with owning-frame retirement (including UI-only). Unreleased transient leases in that frame can be auto-retired by its ticket only, after all frontend uses are closed. Leases of N+1 are untouched even if backend N is cleaning. Remove `_pending_fence` logic based on `GetFrameCount()` and current CPU fence. `IsComplete` compares real fence. Avoid redundant bookkeeping in both pool and manager.
- Prefer Main periodic stale pool cleanup; if backend DX12 cleanup still triggers `TryCleanUp`, ensure thread-safe lease metadata, no deletion of CPU-pending or GPU-pending resources, no recursive mutex through resource destructor. Keep memory age on one clock domain and guard underflow. `FrameCleanup` no longer mutates renderer frontend fields/pending flags for another frame.
- Audit Get/Release paths and lease generation through command-buffer reset, destroy, resize, UI and capture; add a deterministic regression where N cleanup runs after N+1 acquisition of a different lease.

### 4. ImGui — seal draw payload, not a global context

Existing `ImGUILayer::Begin` calls renderer BeginFrame, backend NewFrame and ImGui::NewFrame; `End` calls `ImGui::Render`. `ImGuiRenderer::BeginFrame` cancels/reset `_descriptor_recording`, `Render` adopts it and reads `ImGui::GetDrawData`, `GetIO`, `_frame_open`. `D3DContext::PresentImpl` checks global context/data and calls Render. N+1 Begin can invalidate N's draw pointers/descriptors. Secondary platform windows already disabled under multithreaded rendering; preserve that behavior.

Primary solution (required if feasible with actual vendor backend):

1. At `ImGUILayer::End` after `ImGui::Render`, build a move-owned snapshot for that frame's terminal. Copy `ImDrawData` scalar metadata (display pos/size, framebuffer scale, valid, list counts) and clone/copy each draw list's vertex/index/cmd buffers. Rebuild pointers only to snapshot-owned lists; no live viewport/context pointers used later. Do not memcpy a C++ container object. Store in one per-frame/terminal payload, reuse slot memory if safe, not a new full ImGui context per frame.
2. Move `_descriptor_recording` token and pinned native texture versions into same snapshot (Main closes its preparation state before handoff). Later `BeginFrame` may only cancel its own not-yet-transferred preparation, never N's snapshot. Preserve exactly-once adopt/submit/cancel; descriptor resource states required on terminal and recording token retained until actual fence. Include font atlas/texture refs and revisions; no raw deferred texture pointer requiring Main object.
3. Attach optional UI payload to terminal `CommandPresent`/backend payload. Offscreen/UI-only/no ImGui paths have explicit empty payload; preserve prior rendering behavior. `PresentImpl` checks payload, not `ImGui::GetCurrentContext/GetDrawData`. Render signature takes snapshot and command buffer. Backend must not write frontend `_frame_open`, `_descriptor_recording` or access Main-owned context to obtain draw data.
4. **Vendor audit is mandatory:** inspect `ImGui_ImplDX12_RenderDrawData`, `NewFrame`, callbacks, backend user data, font updates, vertex/index buffers, renderer ring/fence usage, ImDrawCallback/reset-render-state semantics. Snapshot only is not proof: vendor code may access `ImGui::GetIO`, context, `Renderer_RenderState`, texture updates or backend globals. Keep native renderer data backend-owned and use narrow explicit captured inputs/adapter where necessary; Main-side NewFrame/device/font modifications must be synchronized at safe boundaries. Keep existing backend upload-ring count unless actual use requires additional lifetime proof (don't silently assume two slots safe). Handle built-in reset callback and only supported user callbacks with captured immutable inputs. Unsafe user callbacks route to compatibility boundary, never run Main code asynchronously by default. Avoid broad vendor rewrite.
5. If vendor implementation cannot be isolated in this milestone, preserve a scoped compatibility gate: wait the older frame's CPU completion before the first conflicting ImGui access (including Win32 event/input paths, not merely `RenderEditor` if earlier access exists); keep all other rendering work eligible for overlap when safe. If it necessarily serializes the entire editor frontend, explicitly record that limitation and obtain design approval before treating editor overlap as achieved. No frame-skipping ImGui or silently disabling editor. Single-thread keeps native secondary-window behavior with original synchronized path.

Validation: two consecutive frames with distinct UI text/geometry/texture thumbnails; force N Render delay while N+1 draws (or demonstrate gate prevents unsafe overlap); verify N displays N data and uses N descriptor token, no double cancel, invalid ImTextureID, font/resize corruption. Stress editor texture preview, dock panels, viewport resize and mode switch.

### 5. Native callbacks, Scene and temporal resources

- Audit all `RecordNativeCallback`, readback callbacks, custom commands and group closures, especially Streamline SR, OIDN GPU, D3DTexture readback `[this,...]`. For deferred work capture immutable value parameters, strong resource/native revision/SDK handle owners, explicit Frame ID. `[this]` safe only if lifetime and all accessed state immutable/synchronized through consumption; otherwise capture required fields or use boundary.
- Streamline/OIDN and external GPU lifetime collection: maintain frame token/evaluate ordering, descriptor/native revision retention, async callback result ID; if SDK cannot support future-frame preparation while previous evaluate is active, gate only relevant feature operation. Do not rewrite SDK integrations or silently disable enabled features. Verify `CollectExternalGpuLifetimes` and `CollectRetiredResourceStates` thread ownership.
- `SceneMgr::ReleaseRetiredRuntimeScene` currently clears retired lists after joining previous recording. For initial cross-frame version, destructive Scene switch/play-stop/temporary scene release waits all admitted relevant frames at explicit Main boundary before clearing; ordinary per-frame no-op must not drain. Later optimize only if measured. `WaitForPendingRenderFrame` current unsealed early return cannot be interpreted as proof all CPU users finished; destructive work inside open frame must defer to post-Seal safe boundary or use proven safe prefix operation. M4 formalizes these API semantics.
- Maintain Main-owned Renderer/RG/Scene preparation, no global copies. GPU history ping-pong (TAA, DDGI, Surfel, exposure, clouds etc.) relies on actual queue order, not GPU-idle. Capture exact history resource/version in commands; CPU mapped mutable data per slot (M2); resize/history invalidation retires old versions. Audit `FrameResource` prior-slot borrows and `Material` snapshot caching.
- D3D descriptor preparation `_descriptor_preparation` is Main-owned and moved into per-group/terminal payload at enqueue; Worker only adopts payload. Audit descriptors created by native jobs and lifetime against actual fence, not Application frame age alone. Global stats/tracked resources/FSR runtime state must have clear ownership or locked snapshots; never clear N+1 stats during N cleanup.

### 6. SwapChain, captures and safe boundaries

| Operation | Required boundary / initial policy |
| --- | --- |
| Normal Present | Worker owns physical backbuffer selection, present and advance; no global Main read to bind actual image |
| Resize / window removal | request on Main, apply at legal boundary only when pending; CPU drain affected frames, wait required GPU fences/backbuffers before recreate; no unconditional drain on no-op resize |
| FrameDebugger / PIX capture | arm at safe admission; capacity=1 until captured frame CPU finalization (and required GPU readback); tag target ID; restore capacity only at boundary |
| Image capture / readback | explicit ID and owner through callback; if singleton cannot support overlap, serialize that operation; do not substitute latest backend count |
| Shader / PSO hot reload | existing pending check + scoped prefix pause; destructive update drains affected queued frame(s) / defers to boundary; no ordinary-frame pause if no updates |
| Mode switch / stop | deferred to legal frame boundary; drain sealed frames, join jobs and clear state, then switch (M4) |
| Immediate / resource creation | existing ordered prefix Pause/Flush; no full GPU idle unless operation genuinely requires GPU completion |

SwapChain wrapper uses current native resource/RTV index at backend execution. Audit every path that resolves physical RTV/DSV/SRV/native resource or descriptor during frontend recording, including window composite and capture. If a frontend command pre-binds physical index, replace with logical wrapper + immutable view request resolved against consuming frame; pin actual native image in backend command. Do not use `frame_id % kFrameCount`. Resize invalidates wrapper revision only after affected frames drained. Preserve multi-window Present order and DX12 state tracker. Audit locking of `_render_windows`, `_cur_backbuf_index`, frame count, pending resize.

## Implementation Steps

1. Complete audit matrix; fix registry retirement/admission and queued handle ownership. Preserve strict quiescence for teardown.
2. Fix legacy RT lease/fence lifecycle and remove global cleanup; verify independent RG pool from M2. Audit all deferred release/cancel paths.
3. Implement ImGui sealed payload and vendor isolation or explicit compatibility gate with evidence. Preserve single-thread behavior.
4. Resolve deferred callbacks, scene lifetime, history/native revisions, descriptors, SwapChain/capture/immediate/hot reload boundaries. Move ordinary maintenance to owner-specific points.
5. Add focused adversarial tests with delayed consumer while capacity remains 1; simulate different next-frame lease/payload/owner states without actually enabling two active submission frames. Record special-path matrix and blockers; build/runtime gates.

## Validation / Acceptance Criteria

- [x] Registry reader/retire stress with asynchronous reader and publication: Try skips safely; admitted reader during normal mutation waits/retries, no spurious throw/deadlock; queued owner not retired; after drain backlog falls, no invalid resolve/generation mismatch. Teardown strict checks preserved.
- [x] Legacy RT N cleanup cannot release N+1 lease; stale release rejected, submitted fence exact, cancellation doesn't reuse uncertain work; transient/descriptor memory plateaus. No global fence inference.
- [x] ImGui snapshot + vendor access audit proven safe or explicit compatibility gate proven; editor rendering and descriptors correct under delay, native validation clean. Unsupported callbacks/features reported, not silently disabled.
- [x] Deferred callback audit complete: every crossing raw reference has captured owner/version or proven boundary; `SceneMgr` destructive release and shader/resize/capture mode paths explicitly classified. All ordinary rendering paths avoid unnecessary new drains.
- [x] Fixed camera temporal effects, multi-window, offscreen/UI-only, resize/minimize/restore, capture, play/stop, scene switch, resource hot reload, immediate commands and SDK paths available in checkout pass smoke/regression; unavailable functionality noted as blocker or explicitly approved scope limitation.
- [x] Existing capacity=1 behavior preserved; no changed queue order or broad duplicate renderer/resources. M3 PASSED only after evidence and no unresolved unsafe ownership boundary for M5 scope.

## Progress / Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes / Resume Protocol

Use progress.md, attach audit matrix, ownership/fence examples, vendor findings and exact fallback conditions. Record intentional conservative drains; M4 locked until PASSED. No capacity=2 yet.


## Acceptance Outcome

M3 PASSED at capacity1. ART/M3-FINAL-ANALYSIS.json, m3-validation.md and visual-m3-02/analysis-streaming/VISUAL-REVIEW.json record exact cohort
identities, actual SDK execution and scoped temporal review. Parent application/native evidence is retained only for unchanged paths after the final
primary-window restore event fix; that changed path is directly verified with final runtime SDK/window/scene/capture gates. Warnings, short-window
DDGI variation, no strict stochastic equivalence, unverified PIX event replay and the public-API Trim fixture limitation remain explicit. No performance
gain or actual two-frame CPU overlap is claimed. M4 is unlocked; capacity stays1 until its own acceptance and M5 implementation.
