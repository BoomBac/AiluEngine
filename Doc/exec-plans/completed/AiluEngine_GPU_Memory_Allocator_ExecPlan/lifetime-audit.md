# M0 — Native Resource and Constant Slice Lifetime Audit

Source checkpoint: `17ace692e590b3c982005f475f66cbe7621e4f8e` (`master`, 2026-11-30).
All source findings below were read with `git show HEAD:<path>` from this checkpoint, excluding unrelated dirty changes in the original checkout.
This document is a source audit, **not GPU execution evidence**. Test presence and historical audit statements are not current PASS results.
No production allocation/lifetime logic was changed for this audit.

## Contract and identity

Three identities must remain separate:

- Registry `(index,generation)` identifies the logical wrapper. `AdoptGpuResource` gives the Registry a unique owner and returns a Ref whose deleter queues Release; Ref release does not directly delete the wrapper (`Engine/Inc/Render/GpuResource.h:298–309`).
- `D3DResource::_state_id` identifies one wrapper view of an exact native version; normal copy/move copies its COM reference and state ID. `Set`/construct/reset identity generates a fresh index; `GetAddressOf` clears identity and releases the old COM reference (`Engine/Inc/RHI/DX12/D3DResource.h:40–90`). A same-native rewrap can have a distinct StateId. Allocation identity must therefore follow native allocation, not StateId alone.
- A ConstantBuffer slice is `(page,offset,size)` inside a parent Upload resource. Keeping the parent COM object alive does not prevent another slice owner from overwriting or reallocating the same offset.

The owning architecture documents agree on native/Fence retention, frame-slot completion and publication boundaries: `Doc/architecture/rhi-dx12.md:385–405,478–495,563–566,649–688` and `runtime-lifecycle.md:14–62`.

## 1. ConstantBuffer slice chain

```mermaid
flowchart TD
    A[ConstantBuffer::Create / Registry owns wrapper] --> B[D3DConstantBuffer allocates aligned Upload slice]
    B --> C[CPU writes persistently mapped slice]
    C --> D[BindImpl records root GPU VA]
    D --> E[Pending native list]
    E --> F[DIRECT Execute + successful Signal]
    F --> G[GPU completes submission Fence]
    A --> H[Ref deleter queues Registry Release]
    H --> I[Present or EndFrame callback retires wrapper at its Fence]
    I --> J[Registry Sync destroys completed wrapper]
    J --> K[Manager Free queues slice with Application frame]
    K --> L[Page ReleaseAllStaleBlock uses frame age]
    P[ConstBufferPool owns persistent wrappers] --> Q[Acquire assigns current frame slot]
    Q --> C
    G --> R[FrameResourceManager waits before returning to slot]
    R --> S[ResetFrameSlot makes pooled wrapper reusable]
    S --> Q
    E -. no slice claim retained by BindImpl .-> K
```

### Confirmed source behavior

1. `D3DConstantBuffer` validates nonzero size and 256-byte padding overflow, then allocates from `GpuResourceManager`; destructor returns that allocation (`D3DBuffer.cpp:784–798`). `Reset` writes all slice capacity (`816–818`).
2. `BindImpl` checks GPU VA and directly calls graphics/compute root CBV (`799–815`). It does not retain a slice lease, the wrapper, or parent resource in the command. `GpuResource::Bind` only checks readiness and records usage frame before dispatching (`GpuResource.cpp:617–627`).
3. Registry Release is consumed at Present/EndFrame and converted by post-submit callbacks into `Retire(handle,fence)`; explicit destroy has the same mechanism (`D3DContext.cpp:3631–3664`). `Sync` publishes adds before applying retires and destroys completed wrappers outside pending/state locks (`GpuResource.cpp:459–524`). The recorded retirement Fence covers that submission boundary; it cannot cover an unrelated still-pending earlier-recorded list submitted later.
4. `GpuResourceManager::Free` supplies `Application::GetFrameCount()` to Page; `ReleaseSpace` uses Application frame again (`GPUResourceManager.cpp:109–131`). This is not a queue completion protocol and does not record per-slice pending users.
5. The **pooled lease reuse** path already uses actual frame-slot completion: `ConstBufferPool::Acquire` marks a node unavailable and assigns active slot, and `ResetFrameSlot` makes nodes of a slot available (`Buffer.cpp:405–428`). `FrameResourceManager::NewFrame` records the previous slot's final CPU Fence after prior frame submissions, waits for the target slot Fence, then resets pooled CB availability and frame upload (`FrameResource.cpp:253–287`). This protects normal frame-owned leases under the existing recording-job join boundary. It does not prove all direct ConstantBuffer lifetimes or arbitrary delayed recordings safe.
6. `CommandBuffer::AllocConstantBuffer`/frame upload and command-local `D3DCommandBuffer::AllocConstBuffer` are separate linear UploadBuffer paths. They must remain separate from this free-list migration (`CommandBuffer.cpp:705–713`, `D3DCommandBuffer.cpp:235–257`).

### M2 minimal required seam

The manager's individual slice needs a stable owner/claim retained from successful native CBV recording through cancellation or actual Fence completion. Owner destruction must only request retirement. Frame age and parent COM lifetime must not release the range. Reuse existing command retention/cancellation/MarkSubmitted boundaries rather than add a scheduler or global queue. Keep pooled frame-slot overwrite rules: range lifetime protection alone does not authorize CPU writes while a previous lease is in use.

Required proof: direct CB owner released before delayed submission; cancel without execute; real QueueGate with wrapper released; slot reuse; repeated slice reuse with distinct payload oracle. These are unresolved implementation/test obligations, not a claimed reproduced GPU defect.

## 2. Native allocation chain

```mermaid
flowchart TD
    A[Factory validates desc and allocates native resource] --> B[Native allocation identity + preallocated destruction event]
    B --> C[Publish resource / views / bindless]
    C --> D[Recording retains exact native COM]
    D --> E[Submit mutex plans ordered preludes and state overlay]
    E --> F[Mark executing then ExecuteCommandLists]
    F --> G[Signal succeeds: real Fence]
    G --> H[MarkSubmitted for every list]
    H --> I[Completed pool cleanup releases native references]
    C --> J[Wrapper / view / raw COM references eventually release]
    I --> K[Last native COM destruction]
    J --> K
    K --> L[Notifier publishes preallocated retirement event]
    L --> M[Serialized collection snapshots submitted Fence]
    M --> N[Completed valid Fence reaches safe Fence]
    N --> O[Return interval; later bounded empty-heap eviction]
    E --> P[Failure before execution: discard planned state; cancel recorded owners]
    F --> Q[Failure after execute or Signal: fail-stop and pin]
    Q --> R[Explicit stop / drain / shutdown]
```

This diagram includes the planned allocator event/range steps. Current native resources remain committed; M3/M4 must implement and validate allocation records and the final return protocol.

### Existing protection and exact-native holders

| Holder/path | Actual identity and establishment | Cancel / failed submit | Success / completion / release | M2/M4 implication |
|---|---|---|---|---|
| Registry wrapper | Logical handle; owns wrapper via unique_ptr, native resource member may be replaced | Ref queues release, not direct delete; pending frontend use still obeys existing publish/join contract | Present/EndFrame actual Fence retires wrapper; Sync destroys after completion | Never equate wrapper destruction with native allocation retirement |
| D3DResource normal copies/moves | Same native COM and StateId; creation/replacement obtains fresh identity | Local copies release independently | Last COM release governs native notifier | Register allocation per native at creation; lookup must survive raw COM copies and rewrapping |
| Local state tracker | `RequireState` stores `D3DResource` in per-list LocalResourceState (`D3DResourceStateTracker.cpp:60–83`) | Unexecuted Cancel releases it; execute-started owner stays pinned | `ReleaseRecordedResources` releases COM only at ready cleanup; states remain until Clear (`19–26`) | Natural activation/retention seam for typed state paths |
| Raw barrier/retain vector | `RetainResource(ID3D12Resource*)` appends raw COM (`D3DCommandBuffer.h:248–250`); UAV/alias barriers retain COM (`.cpp:309–315,416–420`) | Same command readiness/cancel boundary | `_barrier_resources.clear()` at ready cleanup (`214–225`) | Does not enter state map; cover first-use activation separately |
| GPUBuffer versions/counter | Base native, independent counter native and command-selected Upload snapshots; buffer view holds resource and counter (`D3DBuffer.cpp:268,327–347,411–414`) | Command version caches clear on cancellation | Exact old COM remains through list Fence even after wrapper replacement | Each counter/stream/version is a distinct native allocation; upload snapshots remain excluded |
| Vertex/index rebuild | Multiple stream natives, selected immutable allocation; old mapped resource survives initial-data copy (`D3DBuffer.cpp:653–672,707–732`) | Existing command retain cancels only when unexecuted | Default states or fixed Upload retain preserve native through Fence (`580,748`) | Factory coverage must include all GPU-only streams and replacements; Upload path is excluded |
| Texture view cache | Entry stores exact native COM (`D3DTextureView.cpp:180–185`); handle includes device/logical/native version | Cache clear invalidates borrowed handle; existing recorded COM copy remains | Bind/attachment declares range access and RetainResource (`243–269`) | View's COM must keep allocation alive; no new public view ownership |
| Bindless slot | MainHeap vectors retain resource and UAV counter at publication (`DescriptorManager.cpp:512–532`) | Retirement snapshots current recording users; executing owners cannot cancel | Queue Fence + all snapshot users complete before COM release (`447–455,494–508`) | Destruction notifier naturally observes this extended native lifetime; do not bypass it |
| ImGui descriptor owner | `GetImguiHandle` stores D3DResource in explicit frame recording (`DescriptorManager.cpp:689–695`) | BeginFrame/shutdown cancels unsubmitted preparation | Render calls RequireState for captured natives, adopts owner (`ImGuiRenderer.cpp:79–84`) | Not merely an untracked GPU handle. Secondary windows keep pre-submit state prepare and private queue wait (`95–111`); do not migrate external queues |
| Async buffer readback | Post-submit closure and job capture source COM, destination lease and Fence by value (`D3DContext.cpp:130–150`) | Cancel clears closure before execute | Job waits actual copy Fence; callback exceptions unmap; lease prevents pool reuse | Source native may outlive wrapper; retain exact allocation until native destruction |
| Texture capture/readback | Source state retained; readback raw COM retained and callback captures transport ownership (`D3DTexture.cpp:1190–1202`, `D3DContext.cpp:3561–3628`) | Cancel releases unexecuted closure/command references | Existing Fence/readback completion protocol | Capture completion is not content validity; source allocation follows exact native |
| Native callback/custom packet | Callback receives RHI command and can use NativeCmdList (`D3DContext.cpp:2823–2827`) | Concrete packet/callback cancellation follows existing command lifecycle | No automatic resource declaration or state discovery | Require explicit existing RequireAccess/RequireState/retain declaration for covered natives; cannot infer arbitrary raw GPU VA/native-list use |
| External SDK owner | OIDN session holds raw native refs and external fences; FSR/Streamline own external/native integration contracts | Existing stop hook cancels new work | Context drains external lifetimes before device teardown (`D3DContext.cpp:1426–1437,1457`) | Specialized allocations remain committed/excluded; DIRECT completion does not replace external completion |

### Notifier and collection

`D3DQueueResourceStateTracker::RegisterResource` allocates its event and shared inbox link before registering `ID3DDestructionNotifier`, and rolls back the registered-ID set on callback registration failure (`85–104`). The callback only moves the stored shared inbox and links the event under inbox mutex (`34–41`). It does not inspect the dying native or context, allocate, call GPU APIs or acquire submit lock.

Collection occurs under submit serialization, snapshots the latest submitted Fence the first time it sees the destruction event, then removes the exact StateId after completion (`123–139`; call in `D3DQueue.cpp:78–87`). The inbox outlives tracker destruction if a native callback is outstanding; it does not retain native resources. The existing LIFE-late-notification fixture specifically exercises that ownership shape (`RhiStateLifetimeValidation.h:129–133`).

For the allocator, create the destruction event at **native creation**, not first state use: a never-submitted allocation still needs reclamation, raw COM may be its only remaining reference, and StateId rewrapping does not define another physical allocation. Event storage and Heap Block lifetime must remain valid until collection. Callback publication must never release a Heap Block or take allocator/submit locks. Empty Heap release belongs to normal collection/cache policy after all ranges are safe, including shutdown.

## 3. First GPU use and activation

```mermaid
flowchart LR
    A[Typed buffer / texture / RG declaration] --> B[RequireState or RequireAccess]
    B --> C[Local state map retains native]
    C --> D[Submission-order prelude under submit mutex]
    E[Raw retain / UAV barrier / alias barrier] --> F[Native COM retained only]
    G[Native custom callback] --> H[Caller declares native access / retention]
    F --> I[Explicit placed first-use registration needed]
    H --> I
    I --> D
    D --> J[First-use alias activation before transition and resource use]
    J --> K[Execute resource list]
```

Current prelude sees only `command_state_tracker.States()` (`D3DQueueResourceStateTracker.cpp:173–221`). It resolves exact first-use transitions in per-list submission order, commits final states into a prepared overlay, and publishes only after successful Signal. This is a suitable ordered activation seam, but **its current state-map coverage alone is insufficient**.

| First-use route | Current state visibility | Required allocator integration / validation |
|---|---|---|
| DEFAULT GPUBuffer and Texture typed binding / copy | RequireState or RequireAccess enters local map and retains resource | Activate new placed native before its first prelude transition/use, once according to actual successful execution |
| RT/DS view target | View path declares native attachment state | Production stays committed; M3 placed RT/DS fixture must initialize legally |
| Upload/Readback fixed-state access | RequireAccess validates heap state, calls only RetainResource then returns (`D3DCommandBuffer.cpp:504–515`) | Excluded heaps; preserve existing fixed-state behavior |
| Raw RetainResource, resource UAV barrier, alias barrier | COM vector only; may have no state-map entry | Native allocation lookup/first-use registration must cover these owned recording seams, without per-draw heap scans |
| ImGui captured texture | Preparation holds native; actual Render inserts RequireState | Activation belongs before actual rendering; preserve secondary window prepare synchronization |
| Bindless GPU-index use | Descriptor publication retains native, but index itself does not declare state use | Preserve caller's explicit access declarations; test covered production binding path rather than assume every index automatically touches local map |
| Raw native callback | Callback has no automatic resource inspection | Caller must use explicit tracked native access/retention before raw use. Undeclared external use cannot be made safe by guessing; unknown covered caller blocks M4 migration |

No active-overlap conflict or completed prior Fence removes the simple-model activation requirement. Activation must precede resource use and its required state transitions. Do not mark a resource activated merely because an earlier-recorded unsubmitted list was closed. Before-execute failure leaves activation pending; post-execute Signal failure pins allocations and stops submission rather than rolling back an operation the GPU may have seen.

## Lock ordering

Confirmed source edges:

```text
submit mutex -> state retirement inbox
submit mutex -> command pool mutex (obtain/release prelude lists while planning)
submit mutex -> descriptor MainHeap mutex (MarkSubmissionStarted / MarkExecuting)
submit mutex -> command fence mutex (Signal)
command pool mutex -> descriptor MainHeap mutex (Clear/Cancel/ready cleanup)
command pool mutex -> COM Release -> state retirement inbox
view cache mutex -> descriptor allocation/publication locks
Registry Sync: pending/state mutex released -> wrapper/native destruction -> inbox
native destruction callback -> its shared inbox mutex only
```

`D3DQueue.cpp:208–240` marks all successfully submitted lists before draining post-submit callbacks; it releases submit mutex before completed command cleanup and then reacquires submit via state collection. `RetireBindless` and completion collect use MainHeap mutex; COM releases can occur inside it (`DescriptorManager.cpp:494–508`). The new callback must therefore never enter submit or allocator lock from either descriptor or command cleanup.

Recommended allocator edges for M3/M4: snapshot submitted/completed values under existing submit serialization, then allocator collection may lock allocator and briefly detach inbox events. Creation/allocator code must not call back into submit or wait while holding allocator lock. Callback acquires only inbox; collector must not release resources/Heap while holding inbox lock. Avoid allocator -> submit combined with submit -> allocator. Actual implemented lock graph remains an M4 acceptance obligation; this audit does not certify future code.

## Submission failure and device removal

- Before execute: Close/planning/overlay allocation or injected failure can throw; no native resource use occurred. Queue-state command owners are released/canceled; original command can be canceled/retried under its existing owner (`D3DQueue.cpp:92–119,149–154,193–199`).
- Execute boundary: all native commands, including preludes, are marked executing before `ExecuteCommandLists` (`159–163`). Descriptor owner Cancel deliberately ignores executing phase (`DescriptorLifetime.h:149–174`).
- After execute / Signal failure: `_submission_failed=true` prevents future submission. Command `_submission_started=true` without `_is_submitted` makes `IsReady=false`; retained natives stay pinned until explicit drain/shutdown (`D3DQueue.cpp:165–199`, `D3DCommandBuffer.cpp:189–225,625–629`). Overlay is not committed before successful Signal (`181`).
- Post-submit metadata/callback failure: failure marking metadata sets fail-stop; otherwise all lists get Fence before callbacks, all callbacks drain and first exception is rethrown (`D3DQueue.cpp:208–241`). Post-submit callback is not GPU completion.
- `RHIQueue::CompletedValue` explicitly rejects `UINT64_MAX` as device removed (`D3DQueue.cpp:21–26`). Lower-level state collector, command IsReady, legacy wait and readback loops currently compare raw `GetCompletedValue` values. The new allocator must explicitly reject this sentinel before any interval/Heap recycling; the unchecked inherited comparison is not proof of completion. A device-removed path must retain/fail-stop as required, not reinterpret removal as all fences completed.

## Shutdown ownership

Existing global order (`GraphicsContext.cpp:53–77`):

```text
stop/join rendering worker -> WaitForGpu
 -> frontend ReleaseAll / ImGui shutdown / ConstBufferPool clear
 -> RHI command pool shutdown / frontend pool shutdown / frame resources shutdown
 -> temporary RenderTexture pool deletion
 -> D3DContext destruction
 -> legacy GpuResourceManager deletion
 -> DXGI live-object report
```

Inside `D3DContext::Destroy` (`1439–1494`): stop worker; cancel descriptor preparation; drain PSO compiler; WaitForGpu; drain external GPU lifetimes; clear pipeline cache/FSR; Sync and Clear Registry; release windows/timer/root signatures; release queue and SDK proxy/runtime; close fence event; shut down descriptor manager; finish native debug capture. Device COM members subsequently destruct with the Context.

New device-scoped allocator must initialize after device creation and before ordinary factories can allocate placed resources. On teardown, **Registry clear alone is insufficient**: descriptor/bindless caches can still own natives until descriptor manager teardown. Release completed command/native references and all context-owned descriptors/resources first; collect native destruction events while the completed Fence and valid device remain available; only then destroy allocator Heap Blocks. Keep debug capture alive through Heap destruction. Do not retain a raw Context in late callbacks. If external user native references survive the authorized context boundary, report them explicitly rather than silently release their Heap.

The Upload manager currently dies after Context; its slice owners must be cleared by Registry/ConstBufferPool before manager deletion. Its shutdown pointer is not a new place to attach device-scoped placed allocation ownership.

## Validation obligations and current status

| Evidence | Existing fixture / source | Audit status |
|---|---|---|
| Exact native churn and bounded state retirement | `RhiStateLifetimeValidation.h:72–109` | Fixture inspected; fresh GPU run owned by M0 coordinator |
| Pending delayed recording + QueueGate | `RhiStateLifetimeValidation.h:136–159` | Fixture inspected; only state/native lifetime, not CB slice proof |
| Cancel without submit | `RhiStateLifetimeValidation.h:161–172` | Fixture inspected |
| Raw COM old/new version and same native rewrap | `RhiStateLifetimeValidation.h:174–197` | Fixture inspected |
| External COPY queue raw COM | `RhiStateLifetimeValidation.h:199+` | Existing distinct external completion control; specialized allocation exclusion retained |
| Real frame pool Fence reuse | `RhiFramePoolValidation.h:114–165` | Fixture inspected; not arbitrary direct CB lifetime proof |
| Execute/Signal failure ownership | `STATE-SUBMIT-FAILURE` runner case and queue injection hooks | Source seam inspected; fresh validation required |
| CB slice lease + numeric payload under gate | Missing at checkpoint | Required M2 implementation and test; no current PASS |
| Placed first-use activation through typed/raw paths | No production placed allocator at checkpoint | Required M3/M4 implementation and numerical/debug/GBV proof |
| Device removed sentinel and allocator shutdown boundedness | No physical range recycler at checkpoint | Required targeted allocator validation; do not assume inherited source comparisons suffice |

Reference audit `Doc/exec-plans/completed/AiluEngine_RHI_Rebuild_ExecPlan/state-lifetime-audit.md` was used only to locate contracts and fixtures; all behavioral claims above were checked against committed source. No earlier GPU PASS or performance result is adopted as M0 evidence.

## Outcome

The existing submission/notifier architecture is reusable without a new queue scheduler, Registry or global allocator. The two required additions are a **slice-specific pending/recording lifetime** for legacy CB ranges and a **native-allocation-specific destruction/activation protocol** for placed resources. The audit identifies their ownership and execution seams; it does not waive current or later stage acceptance gates.