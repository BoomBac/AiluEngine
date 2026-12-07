# M3 ImGui vendor renderer audit and native adapter

Status: source implementation complete; combined Debug/native acceptance pending. CPU submission capacity remains 1.

## Scope and vendor evidence

Engine owns `Framework/ImGui/ImGuiBackendBridge.h` and `RHI/DX12/ImGuiBackendAdapter.cpp`. CMake compiles the adapter instead of a separate
`Ext/imgui/backends/imgui_impl_dx12.cpp` object. The adapter includes the unchanged vendor implementation, with PCH and unity inclusion disabled.
No vendor source, renderer body, shared Ext junction or per-frame ImGuiContext is copied/modified/created.

Audited vendor: ImGui 1.91.0 WIP (`IMGUI_VERSION_NUM=19096`); DX12 source SHA-256 `3db2da605d226ac513b681824514e74e94e49bbe624badc29cdddda37af995f9`.

| Vendor path | Context / mutable state reached | Engine treatment |
| --- | --- | --- |
| `ImGui_ImplDX12_GetBackendData` (77) | `GetCurrentContext`, `GetIO().BackendRendererUserData` | TU-local namespace redirection reads a scoped independent ImGuiIO and captured real context identity during primary rendering |
| `RenderDrawData` (240) / `SetupRenderState` (174) | Captured bd device/PSO/root/format, draw geometry/scalars, OwnerViewport renderer vd | Main captures bd POD plus strong native owners; root draw payload owns viewport scalars and cloned draw lists |
| `RenderDrawData` upload ring (248-319) | vd FrameIndex and two IB/VB upload slots; buffer growth/maps | Backend owns vd recording updates; per-slot pending use and actual fence prevent premature overwrite; exact resulting IB/VB retained by native list |
| Draw commands (332-362) | ClipRect, ElemCount, offsets, ImTextureID and optional user callback | Root captures descriptor token/exact texture revisions; reset-render-state uses captured bd; unsafe custom callbacks require Main compatibility |
| `NewFrame` (836) | Main backend pPipelineState | Public wrapper checks Main; ready PSO returns without pause/drain |
| `CreateDeviceObjects` / font upload (524 / 366) | Main font atlas/IO, device/PSO/root/font descriptor | Main ordered prefix pause plus GPU completion only when missing/recreating objects |
| `InvalidateDeviceObjects` (765) | Main bd and font atlas TexID | Public wrapper applies Main CPU/GPU boundary; internal unchecked calls occur only inside the already-safe create/shutdown paths |
| Platform-window functions (853 onward) | Actual global platform IO/viewports, private queues, window fences | Root retains existing single-thread owner path after primary TLS capture scope ends; multithread secondary windows remain disabled |
| `Shutdown` (809) | Deletes main vd/ring and backend data, clears Main IO | Existing application shutdown must drain CPU/native work before vendor shutdown; retained snapshots never dereference vd during destruction |

No additional IO, font, platform or global-context access was found inside the primary renderer after GetBackendData, apart from arbitrary user callbacks.
The namespace macro covers only this included vendor TU. Normal ImGui core/API users retain `GImGui`; the adapter never calls SetCurrentContext or
substitutes a rendering frame ID. Outside the native render scope, vendor helpers fall back to original ImGui APIs on Main.

## Ownership and lifecycle

- One `ImGuiBackendOwner` is created by the renderer immediately after vendor Init, before the first native render. It only captures initialized bd/vd
  and real context pointers plus ring metadata; it does not create device objects, touch GraphicsContext or wait during graphics initialization.
- Main public NewFrame/Capture later ensures device objects. Capture copies the trivially-copyable vendor bd into an opaque snapshot and AddRefs the
  exact device, PSO, root signature, font resource and descriptor heap. Capture never reads backend-mutable vd FrameIndex or upload buffers.
- Root owns draw payload cloning, descriptor preparation transfer and exactly-once payload consumption. Its owned viewport carries the captured vd
  pointer; adapter validates this identity before primary rendering. No backend live draw-data or Main IO read is needed.
- Before recording, adapter selects the vendor's exact next ring index. A pending slot without a submitted fence rejects reuse. The previous actual
  fence is waited without holding ring/queue/slot mutexes; no frame-ID modulo or guessed completion is used. The vendor ring count is unchanged (2).
- A per-render RingUse is retained with the snapshot by `D3DCommandBuffer::RetainSubmissionOwner(Ref<void>)`. Post-submit callback accepts only a true,
  nonzero/non-sentinel fence and publishes it to that slot. Exact current IB/VB are retained through the list's existing native resource tracking.
- Unsubmitted CancelRecording clears callbacks then safely releases tracked owners, allowing RingUse destruction to clear its pending slot. Started
  but unfenced submissions are not ready, so ReleaseTrackedResources leaves owners/pending state retained. An invalid post-submit fence marks uncertain
  state and never authorizes reuse. Native command-list teardown still requires the existing GPU drain/device teardown contract.
- Sidecar allocations are registered before vendor recording marks the slot pending. Snapshot/native owners release only through safe tracked-resource
  completion/cancellation (or the existing drained command-list destruction). CPU payload bulk draw lists need not remain alive until GPU completion.
- Each captured snapshot increments its owner's outstanding count. Recording alone does not decrement: a manually recorded list can still be unsubmitted.
  Actual successful post-submit callback decrements once; unrecorded snapshot destruction cancels once; safe native cancellation via retained RingUse
  decrements even if a consumed payload Ref remains. Uncertain started submissions retain their owner/count until the existing teardown contract.
- Device invalidation/recreation obtains the existing renderer owner, rejects an unsealed producing frame, drains the legal CPU boundary, pauses the prefix
  and waits GPU completion, then rejects any still-outstanding snapshot before changing the fixed font SRV slot. Merely retaining old font COM pointers
  cannot protect an overwritten descriptor. First device creation is allowed in frontend preparation with no older captured snapshots; ready NewFrame
  returns without any drain. Snapshot consumption is exactly once, including empty/minimized payloads. No additional global owner registry was added.
- Shutdown keeps its existing drained CPU/GPU contract. Capture accepts only the current renderer owner, and counter diagnostics use
  `ImGuiBackendOutstandingSnapshotCount(owner)` (thread-safe atomic read; null gives zero). Root's CurrentImGuiBackendOwner getter accesses the existing
  Main renderer owner rather than creating another singleton. Capture never reads backend ring fields.

## Integration and validation

Public bridge APIs are in `Ailu::Render`: `CreateImGuiBackendOwner`, `CaptureImGuiBackendSnapshot`, `RenderImGuiBackendSnapshot`, and
`EnsureImGuiBackendDeviceObjects`. Owner and snapshot remain opaque in the C++ header; no DX12 or ImGui implementation type leaks across the bridge.
Adapter binds the captured descriptor heap, applies the vendor primary renderer, retains exact upload resources, then invalidates the engine graphics
state cache. Root handles single-thread platform windows only after that scope returns, and custom callback terminals on Main.

Source checks: targeted diff whitespace check and adapter/header 160-column scan. No build, native helper, Editor or runtime was executed by this owner;
other-chat profiling reservation remains respected. Root's combined batch must verify native linking (one vendor symbol set), normal and delayed distinct
UI payloads, two-slot exact-fence reuse/cancel, outstanding capture/record/actual-submit/cancel counts, rejection before fixed-font descriptor rewrite,
resize/font invalidation, descriptor correctness and existing single-thread secondary-window behavior.
Source audit alone does not establish native or visual acceptance.

## Runtime-discovered payload destruction boundary

The first IMGUI-PAYLOAD run aborted because an owned viewport description still contained borrowed RendererUserData at its destructor. The corrected
payload clears both user-data pointers and DrawData before destroying that description. Source review also confirmed ImGui::MemAlloc/MemFree write
GImGui.DebugAllocInfo when debug tools are enabled; using CloneOutput plus IM_DELETE from Worker was therefore unsafe even though vendor rendering
uses captured IO. The payload now owns command/index/vertex buffers and its pointer array in standard containers. ImDrawList/ImDrawData ImVectors
only borrow those buffers and detach to empty/null before destruction; no vendor allocation/free hook executes on the consuming thread. Flags and
the three output buffers preserve CloneOutput semantics. Shared draw-list data is never used by the ordinary native renderer; custom callbacks retain
their Main-only compatibility contract. No global ImGui context switching, vendor edit or Main destruction queue was added.

`m3-core-runtime-recheck-01` IMGUI-PAYLOAD normal and GBV both PASS/errors0, 3 payloads/1296 exact pixels, actual two-slot wrap wait, two device-mutation
rejections, safe unrendered/recorded cancellation and legal subsequent rebuild. A final unrendered owner is destroyed on a separate thread while Main
is still; actual DebugAllocInfo allocation/free totals remain unchanged (worker_destructor_debug_checked=1). Legacy DESC-IMGUI also PASS/errors0.
These are focused rendering/lifetime gates; full Editor/Player and temporal visual checks remain owned by root.
