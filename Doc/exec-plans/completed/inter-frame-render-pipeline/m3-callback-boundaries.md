# M3 callback and special-boundary audit

## Scope and baseline

Source audit at M2 checkpoint `a81b09c0`, with M3 edits occurring concurrently in the independent checkout.
CPU admission capacity remains 1. This is a source inventory, not M3 runtime acceptance. No build or runtime was started for this audit.
Read architecture: `index.md`, `threading.md`, `rendering.md`, `rhi-dx12.md`; active requirement: `m3-shared-state-retirement.md`.

`RecordNativeCallback` production callers are exhaustively enumerated by the source search: Streamline/SR evaluate,
OIDN pack, OIDN unpack, and synchronous D3DRenderTexture readback. The public callback method is the sole producer of
`CommandCustom`; its opaque closure cannot be enumerated by generic resource-handle collection.
Other deferred consumers below include post-submit callbacks, readback jobs, capture completion, and frontend graph jobs.

Status: **FIX** = concrete source gap; **BOUNDARY** = safe only under the named boundary; **OWNED** = inspected owner chain;
**DELEGATED** = another M3 owner is changing it; **SOURCE FIXED** = implementation exists, validation pending. None implies a runtime PASS.

## Ownership matrix

| Producer / consumer | Ticket / identity | Owner | Mutation boundary | Fence | Fix / status | Evidence |
| --- | --- | --- | --- | --- | --- | --- |
| SR graph / native custom | copied admitted frame ID + view reset revision | four exact wrapper/native snapshot owners | scoped creation-prefix CPU pause before native capture | snapshot transferred to actual-fence native retention | SOURCE FIXED A | E1 |
| OIDN pack / native custom | generation, backend ID, request, input frame ID | captured input has radiance/guide Refs; shared session, buffer, Ticket | history replacement creates new wrappers; session mutex | actual pack submit + external ready/done | SOURCE FIXED A identity assertion | E2 |
| OIDN unpack / native custom | captured request + shared phase Ticket | session, output buffer, preview Ref | session single-request state; descriptor heap session-owned | actual unpack submit | SOURCE FIXED B sentinel; SDK OFF | E2 |
| OIDN initialize/filter/retire / ThreadPool | generation + request | shared Session in every task | atomics + session mutex; activation flag cancels old work | native-pending + last native fence + external completion | OWNED | E2 |
| FSR Evaluate / post-submit | admitted frame ID, camera/reset revision | context callback lease, native RetainResource | runtime mutex; old contexts retired rather than overwritten | callback records actual fence; collect checks use_count | SOURCE FIXED C maintenance clock | E3 |
| Streamline Evaluate / SDK | admitted frame ID, camera ID | runtime context + retained native resources | global Streamline API mutex; immutable frame_data | native command actual fence | SOURCE FIXED A snapshot; SDK OFF | E1,E3 |
| D3D RT ReadBack / native custom | explicit subresource; synchronous operation | caller this + local native source; readback ComPtr | Main-only; ExecuteCommandBufferSync then WaitForGpu before return | synchronous native completion | BOUNDARY; preserve Main guard | E4 |
| buffer readback / post-submit + JobSystem | command buffer version; actual fence | source ComPtr + readback-pool Lease + callback value | copy bytes before delivering callback | exact callback fence wait | OWNED transport; destination remains caller contract | E5 |
| D3DGPUBuffer::ReadBackAsync / callback | requested range | caller-owned raw destination, callback value | caller must keep destination alive until callback | delegates to owned readback transport | BOUNDARY; no in-tree production caller found | E5 |
| image capture / post-submit + JobSystem | session/readback/capture IDs + admitted engine frame | readback ComPtr, moved layouts/callback | service session mutex; cancel drops publication, not submitted owner | exact callback fence wait | OWNED transport; target handle pin delegated | E6 |
| captured texture sink / ImageCaptureService | checks frame/mip/slice/format vs immutable slot identity | weak result slot + owning CPU image | locked slot complete/fail; cancellation by session ID | transport completes after native fence | OWNED | E6 |
| static probe readback / Main dispatcher | weak bake state + probe index | copied coefficients; weak invalidation guard | worker copies bytes; Main resolves/publishes Scene | transport exact fence | OWNED | E7 |
| Pick readback / Main dispatcher | captured Scene ID + packed entity index | callback by value; no Scene pointer escapes | Main rechecks active Scene ID and resolves alive entity | transport exact fence | OWNED | E7 |
| RenderGraph pass lambdas / frontend Execute | explicit RenderPassContext frame/view | graph/pass captures borrowed from Main build | Execute invokes each pass before enqueue; joined jobs complete before mutation | typed snapshots retain native owners later | BOUNDARY D; not backend closures | E8 |
| temporal history / frontend record, backend typed commands | admitted frame/view/reset revision | exact per-view handles, Refs in dispatch snapshots | Main updates ping-pong metadata; resize replaces wrappers | ordered DIRECT queue, exact native retention | BOUNDARY D; no GPU-idle per frame | E9 |
| Scene mutation/save/play/temp / Main | relevant outstanding admitted frames | retired Scene vectors retain destruction only | TryWait rejects open production; existing mode queue defers before mutation | exact CPU boundary; GPU retained independently | SOURCE FIXED D | E10 |
| Scene retired-list release / Main | caller assumes previous frame joined | retired vectors | empty path returns; nonempty TryWait before clear | native resources separately fence-retired | SOURCE FIXED D | E10 |
| asset replacement/trim / Main | loader generation/revision; canonical current owner | exact candidate/retired asset Refs | replacement integration/publication and eviction use explicit boundary | CPU join distinct from upload/native fence | SOURCE FIXED E11; initial add-only load preserved | E11 |
| shader/PSO hot reload / Main | captured request, shader revision | pending Ref<Object>; immutable PSO request owners | pending check then scoped ordered Pause; mutation on owner | PSO/native owners retained on command use | OWNED boundary; root verifies pause semantics | E12 |
| swapchain logical target / native record/Present | consuming backend image, not frame-ID modulo | pinned wrapper/physical native | stable logical view key; CPU boundary before window lock; no-op resize deferred | per-window fence + completed refs | SOURCE FIXED root; runtime pending | E13 |
| ImGui / native Present | sealed source frame/payload ID | cloned lists, owned viewport description, backend snapshot | captured vendor IO; callback Main terminal compatibility; device mutation rejects outstanding | exact descriptor/native/IB-VB actual fence | SOURCE FIXED root; runtime pending | E14 |
| FrameDebugger/PIX / singleton capture | target admitted frame/session | capture service session, native capture hook | arm/finalize serialized at capture boundary | required readback/native fence | DELEGATED root; runtime pending | E6,E14 |
| descriptor preparation / backend adoption | per-group/terminal payload | moved token + pinned exact native refs | Main prepares; Worker adopts; cancellation exactly once | actual submit fence | SOURCE FIXED root; runtime pending | E14 |
| stats / Worker finalization, Main read | explicit consuming frame ID | copied command statistics; backend counters | Renderer::FrameCleanup empty; global reset must affect consumed frame only | CPU finalization distinct from GPU | EXISTING SOURCE VERIFIED | E15 |
| external GPU collection / Main | FSR backend maintenance age; OIDN request | locked external lifetime list, shared session | callbacks run under external-lifetime mutex; inspected callbacks do not re-register | actual completed native fence | SOURCE FIXED C; no recursive registration found | E2,E3 |

## Source fixes and remaining actions

A. **Source fixed, unbuilt:** `SuperResolution::CaptureResources` captures four exact wrapper Refs, verifies identity/valid handles,
and retains four exact native revisions in opaque shared owners. RG attachments are initially created asynchronously, so capture uses a
scoped ordered CPU prefix pause before metadata-locked native lookup/AddRef. This is an enabled-SR compatibility boundary, not a GPU idle.
The native closure move-owns the snapshot; both Evaluate paths consume those native pointers and retain them through actual submission fence.
They no longer re-resolve mutable wrappers. Public snapshot headers introduce no DX12 includes. OIDN pack now rejects a resolved resource
that differs from captured `_radiance_owner`/Handle; its existing new-wrapper history replacement remains the native-revision invariant.

B. **Source fixed, unbuilt:** OIDN reads its unpack completion once, rejects `UINT64_MAX`, sets Failed and returns no result.
The same sampled value authorizes the normal Ready path, preventing a second sample from treating device removal as success.

C. **Source fixed, unbuilt:** FSR Evaluate receives a separate backend maintenance frame value, sampled at native evaluation from
`context->GetFrameCount()`. `_last_access_frame` and collection age now use that same domain. Admitted `frame_data._frame_index`
remains the SDK/history identity. The real completed fence and callback lease/use_count remain the only native-retirement proof.

D. **Source fixed, unbuilt:** Scene entity mutation rejects a reserved/open-unsealed producing frame without modifying transaction flags or
revisions. Open/temporary/play/simulate mode operations check true no-op conditions first, then use the owning
`TryWaitForDestructiveRenderBoundary(reason)`; rejection follows existing `_deferred_mode_commands` and FixedUpdate replay.
Nonempty retired-list release uses the same boundary before clear; empty cleanup returns before any boundary request.
The owning GraphicsContext API is supplied separately by root: Main-only, exact sealed CPU join/prefix drain, no GPU idle.

SaveScene remains a Main snapshot operation: it joins scene systems, repairs only PersistentId/UUID/index authoring metadata,
serializes a new SceneAssetDocument and publishes that document. It does not remove a runtime Scene/GPU owner or recreate native resources.
Its existing pending-reader helper still joins sealed old work; open-frame UI Save remains available because backend commands consume
immutable snapshots. It is not falsely classified as a destructive owner retirement. Asset integration/trim remains root's separate boundary audit.

## SDK capability and validation limits

Historical M2 baseline `build/CMakeCache.txt` inspected at audit start (before root requested the SDK-enabled M3 batch):

| Capability | Configured value | Established result |
| --- | --- | --- |
| AILU_WITH_STREAMLINE | OFF | M2 baseline disabled; M3 enabled compile/runtime pending |
| AILU_WITH_FSR | OFF | M2 baseline disabled; M3 enabled compile/runtime pending |
| AILU_WITH_OIDN_GPU | OFF | M2 baseline disabled; M3 enabled compile/runtime pending |

SDK directory cache entries exist; they do not establish SDK loading, GPU support or evaluation success. No feature was disabled by this audit.
Root has now requested STREAMLINE/FSR/OIDN enabled in the isolated local Debug preset with SDK smoke targets. That source/configuration decision is not a compile or runtime PASS. The next concentrated batch must validate the conditional SDK branches.

Existing M2 genuine joined blur/MaxZ and post-submit lifetime checks remain historical M2 evidence, not evidence for the new Scene,
SR, UI, resize or capture boundaries. Proposed focused M3 tests must follow the owning fix: reject/defer destructive open-unsealed
operations without side effects; release delayed sealed consumers before destruction; no-op resize/hot-reload paths add no drains;
callback payload N retains its owner/revision while the frontend replaces current state. Tests must keep capacity 1.

## Source evidence index

Line numbers are audit pointers and may move during concurrent M3 edits.

- E1: `Engine/Src/Render/Features/StreamlineSrPass.cpp:121,148`; `Engine/Src/Render/StreamlineSR.cpp:164,190,243`;
  `Engine/Src/Render/CommandBuffer.cpp:400,1673`; `Engine/Inc/Render/GfxCommand.h:214`.
- E2: `Engine/Inc/Render/Denoiser/PathTracingDenoiser.h:45`; `Engine/Src/Render/Denoiser/OIDN/OidnGpuDenoiser.cpp:59,154,199,283,351,365,456,566`;
  `Engine/Src/Render/Features/RayTraceGI.cpp:963,1049`.
- E3: `Engine/Src/RHI/DX12/FsrRuntime.cpp:427,514,547,605`; `Engine/Src/RHI/DX12/D3DContext.cpp:891,897`;
  `Engine/Src/Render/StreamlineSR.cpp:225,372`; `Engine/Src/RHI/DX12/StreamlineRuntime.cpp:16`.
- E4: `Engine/Src/RHI/DX12/D3DTexture.cpp:1073,1076,1163,1185,1217`.
- E5: `Engine/Src/RHI/DX12/D3DContext.cpp:147,2273,3085`; `Engine/Src/RHI/DX12/D3DBuffer.cpp:523,545`;
  `Engine/Src/Render/CommandBuffer.cpp:1131`.
- E6: `Engine/Src/RHI/DX12/D3DContext.cpp:3271`; `Engine/Src/Render/FrameDebugger/CapturedTextureCapture.cpp:44`;
  `Engine/Src/Render/ImageCapture/ImageCaptureService.cpp`; `Engine/Src/Render/FrameDebugger/FrameCaptureService.cpp`.
- E7: `Engine/Src/Scene/RenderSystem.cpp:535,553,566`; `Editor/Src/Render/PickPass.cpp:677,687,692`.
- E8: `Engine/Src/Render/RenderGraph/RenderGraph.cpp:964,1198`; `Engine/Src/Render/Renderer.cpp:532`.
- E9: `Engine/Src/Render/Features/AutoExposurePass.cpp:94,108,264`; `Engine/Src/Render/Features/VolumetricClouds.cpp:149,245,291,330`;
  `Engine/Src/Render/Features/DDGI.cpp:349`; `Engine/Src/Render/Features/RayTraceGI.cpp:963,1049`.
- E10: `Engine/Src/Framework/Common/Application.cpp:610`; `Engine/Src/Scene/Scene.cpp:309,2141,2179,2204,2225,2296,2330`;
  `Engine/Src/Render/RenderPipeline.cpp:168`.
- E11: `Engine/Src/Assets/AssetLoader.cpp:811`; `Engine/Src/Framework/Common/ResourceMgr.cpp:2518,2626`.
- E12: `Engine/Src/Render/GraphicsContext.cpp:311`; `Engine/Src/Render/GpuCommandWorker.cpp:1227`.
- E13: `Engine/Src/RHI/DX12/D3DContext.cpp:1839,1854,1877,2426,2481`;
  `Engine/Src/RHI/DX12/D3DSwapchain.cpp:164`; `Engine/Src/Render/RenderPipeline.cpp:263`; `Engine/Src/Framework/Common/Application.cpp:997`.
- E14: `Engine/Src/RHI/DX12/D3DContext.cpp:1516,1534,1877,1883,1977`; `Engine/Src/Render/ImGuiRenderer.cpp`;
  `Engine/Src/Framework/ImGui/ImGUILayer.cpp`.
- E15: `Engine/Src/Render/GpuCommandWorker.cpp:1281`; `Engine/Src/Render/RenderPipeline.cpp:448`;
  `Engine/Src/Render/Renderer.cpp:532`; `Engine/Src/Render/RenderingStates.cpp`.
## Focused source checks

The six authorized SDK files passed targeted `git diff --check` and a 160-column source scan. No build/runtime was invoked.
The default OFF build can compile the snapshot helper and signature surfaces, but excludes the actual SDK conditional branches.
Full-repository diff checking encounters the existing DirectXTex submodule gitdir link problem; targeted owning-file diff checking succeeds.
Scene boundary test source is implemented against root's owning API; runtime validation is pending. No SDK-enabled runtime or visual result is established.
## Legacy RT test migration (source only)

| Existing test | Preserved oracle | Migrated identity / retirement assertion |
| --- | --- | --- |
| RhiTexturePoolValidation | forced hash collisions, complete physical key/topology, pool rehash lookup, mutable attachment metadata, gated GPU reuse/cleanup | local standalone Seal list then independently observed actual native callback fence; same pointer/Registry handle/native allocation under new lease; old handle invalid |
| RhiCommandPacketValidation | frontend destructor/Clear, queued Stop, immediate exception, native allocator return | cancellation return request found by lease ID; real global EndFrame closes standalone leases; same physical pointer/Registry/native allocation after completion under fresh lease |
| RhiTextureIntegrationValidation | sRGB/readability/load/store/clear refresh, resize/native dimensions, imports/exports, owner counts, all exact float4 pixel readbacks | same wrapper/Registry/native allocation survives metadata change; new lease ID required and old lease rejected |

The local-pool completion helper is the pool owner's `SubmitLegacyRTPoolFenceForValidation`: its native AddPostSubmitCallback fence
must match the actual ExecuteRHICommandBuffers return. It does not use GetFenceValueCPU, signal synthetic completion or wait for GPU.
After sealing the explicit local list, the test publishes that exact last-use fence to that local pool, then independently waits/checks GPU progress.
Normal global EndFrame retirement remains the owning production path; tests do not manually retire the global pool.

`SealStandaloneRTs` closes all local standalone leases in that operation, including leases not explicitly returned. Collision/topology tests therefore
reacquire both completed candidates with new lease IDs, rather than trying to return an already-retired old ID later. Their physical-key/pointer
oracles still distinguish the collision candidates. Duplicate return now must throw and leave GPU-pending reuse blocked; the deleted global
RelesaeUnusedRT sweep is not replaced with a no-op. A persistent-only registration is excluded from standalone Seal and survives temporary cleanup.

Targeted diff/whitespace review passed. All modified/new lines fit 160 columns; three untouched long lines in RhiCommandPacketValidation remain
unchanged. No build, runtime or binary helper was invoked during the coordination sampling window. Runtime validation is pending root's batch.
## Scene boundary regression (source only)

`Test/RhiSceneSubmissionBoundaryValidation.h` exports `RunSceneSubmissionBoundaryValidation(Application&, path)`; root owns driver registration.
Four genuine admitted mode frames check unsealed mutation revision/transaction rejection and deferred play/simulation/temporary owner changes,
then prove replay after sealed CPU completion. An empty retired list returns while a sealed native reader remains deliberately blocked.
A second callback borrows a Scene whose only owner is the real retired list: unsealed cleanup preserves it; sealed cleanup joins the reader
before a custom deleter records destruction. An independent GPU QueueGate still blocks the actual terminal fence when CPU cleanup returns,
so this gate distinguishes CPU quiescence from GPU idle. Gate RAII and a joined releaser protect all exception paths.

The fixture restores the original Scene, camera statics, FrameResource active borrow and optional temporary RenderPipeline.
No document formats, serializers, Application/Graphics shared code or main RhiValidation driver were edited by this delivery.
Targeted source diff/whitespace and new-header 160-column review passed. The new header is untracked until root stages the M3 batch.
No build/runtime was invoked; source checks are not runtime acceptance.
## Owner-terminal CPU regression (source only)

`GpuCommandWorkerSmoke.cpp` adds 64 async/jobs-on owner/ordinary frame pairs. The flagged terminal has a custom callback and EndFrame
in the same group, observes Main thread identity, and publishes the mock native Execute fence into its shared completion record.
Seal is followed immediately by Reserve/Begin of N+1 before consuming the old completion mailbox. A controlled N+1 callback proves that
an older worker cannot clear the new open frame; final checks require exactly two terminal executions, hooks, completion notifications,
CPU-completion flags, ordered payloads and begun IDs. The defer-until-Seal diagnostic is respected without claiming its reader ran early.
This is a CPU mock protocol test, not SDK/UI or native fence acceptance. Mock fence publication is explicitly scoped to that test.

## Asset boundary follow-through (source only)

Only `Assets/AssetLoader.cpp` and `Framework/Common/ResourceMgr.cpp` were changed for E11.

- Replacement is determined from the existing canonical published owner, not an assumed frame count or merely a requested revision.
  Prepared replacement domain integration and GPU-usable publication call the explicit destructive boundary. If unsealed, their original
  flight/candidate stays queued. A private per-Pump deferred flag lets blocking Wait/Drain reject only an actually blocked integration,
  preserving a caller-owned async ticket for a later retry. Already terminal queries and pure background IO waiting are unaffected.
- Initial publication is add-only under the existing isolated-candidate contract: new wrapper/native owners cannot revoke a current version.
  It retains normal frontend first-load support and existing ordered upload/actual creation-fence waits. This distinction is necessary for
  `Environment.cpp:88,95` and `EditorDebugFeature.cpp:156` LoadSnapshot paths; constructors also use LoadAssetRef/LoadSnapshot.
  AssetRef::Get/GetRef remain nonloading Resolve operations. No rendering feature was disabled to avoid a blocked first load.
- Force reload, unregister, force trim and whole-project unmount use the existing owner sync-task queue on boundary rejection.
  Normal trim retries on its next Tick; no-candidate/grace/budget/pin-blocked paths return before a render boundary.
  Project mount returns an explicit error without touching storage if the boundary is unavailable. Unmount defers before clearing queues,
  invalidating identities or changing storage, preventing a partial unmount when individual unregister operations would otherwise defer.
- ResourceMgr synchronous replacement preflight rejects before allocating a blocking request/ticket. Polymorphic borrowed ImportSetting is
  not silently copied/dropped for an implicit retry. Initial uncached loads and cache hits remain supported.
- The sync-task loop retains its pre-Tick count bound, so a task that requeues itself cannot create an unbounded same-Tick while loop.
  It additionally checks queue nonempty because a deferred whole-unmount can clear the remaining queue during a task.
- ResidencyDiagnostics and Scene Save remain read-only/Main snapshot classifications; no native owner retirement is hidden behind their
  early-returning helper. Generic authoring document CommitCandidate was not globally gated, preserving the explicit Save exception.

Targeted diff/whitespace review passed; no build/runtime or binary helper was invoked. Actual loader/trim/deferred-unmount runtime
acceptance remains pending the concentrated M3 batch and focused scenarios. No asset format, serializer or public asset API was changed.
## Root integration additions — source / compile facts only

- Native Present consumes a sealed UI payload; no live Main DrawData/GetIO access remains in its ordinary backend path. The owned adapter includes
  unchanged vendor source once, supplies scoped captured IO, and keeps the two-slot upload ring behind its actual per-slot fence. Font/device mutation
  rejects unsubmitted snapshots, including manually recorded lists, rather than treating GPU idle as proof that all CPU payloads were consumed.
- Runtime render config writes (Graphics Jobs, State Batching and EngineConfig reload) queue on Application and execute after Seal/CPU completion under
  scoped Pause. The empty queue does not drain; mode Start/Stop follows pause exit. Inventory NativeResource and Present index publication share
  the resource metadata lock. These close additional Main-mutates/backend-reads edges discovered during source review.
- Queued typed commands and direct asynchronous resource-create packets retain exact wrapper owners before enqueue. Explicit destroy decode rejects
  packets that could invalidate a generation needed by a later consumer. See m3-queued-owners.md.
- SDK branches and the ImGui adapter compiled in the current SDK-enabled Engine. Editor, Player and Worker built; RhiValidation failed on a new test
  header's missing direct EngineConfig include, now fixed in source. Remaining targets and all M3 runtime gates are NOT established.

### Read-only residency and real trim pressure

ResidencyDiagnostics requires Main but no longer waits for an unrelated render frame. Resident entries return strong snapshots; inspected CPU payload
providers only read Main-owned data, and shared shader/allocator/Registry telemetry uses its own locks/atomics. Trim first checks actual budget pressure
(or force/grace expiry), then enters the destructive boundary only for potential eviction. A nonzero but unpressured budget does not itself justify
CPU serialization. The config/Scene native fixture checks diagnostics while a sealed reader remains blocked; nonforce under-budget candidate coverage
is explicitly absent because the current public test API exposes force eviction and budget mutation without a budget getter.

## E15 final source verification — no additional source change

Main-only frontend counters move by value through terminal SubmitParams. Parallel recording jobs accumulate command-local data; the backend owner
merges it after job joins / ordered submit. Terminal boundary recording runs only when in-flight jobs are empty. DisplayData takes the publication
mutex and returns a value copy; Editor UI, automation and profile capture use that copy. Profiler CPU/GPU collections have separate mutexes; GPU
panel queries return locked copies. Profile cache / record controls have only Main production callers in the inspected tree. Immediate work first
pauses/drains the prefix. Raw RenderData/profile-pointer APIs still rely on their owner contract; no production caller violating it was found.
Source pointers: RenderingStates.cpp:22,33,58,64; GraphicsContext.cpp:164; GpuCommandWorker.cpp:588,629,808; D3DCommandBuffer.cpp:267;
EditorLayer.cpp:1342; EditorDebugImGuiPanels.cpp:1237; EditorMain.cpp:1152; Profiler.cpp:232; Profiler.h:129. Existing focused concurrency evidence is
retained. This read-only review found no actual E15 race and required no new framework, test or build.