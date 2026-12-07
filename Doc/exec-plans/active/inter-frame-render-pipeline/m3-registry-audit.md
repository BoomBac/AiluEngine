# M3 Registry ownership and retirement audit

Status: source implementation complete; build/runtime validation pending the coordinator batch. CPU submission capacity remains 1.

## Scope and source facts

Owned changes: `Engine/Inc/Render/GpuResource.h`, `Engine/Src/Render/GpuResource.cpp`, and the existing
`Test/GpuResourceRegistryConcurrencySmoke.cpp` target. No Worker, command recording, DX12 or progress changes are included in this delivery.

| Producer / operation | Deferred reader / consumer | Owner and lifetime | Mutation / fence boundary | Required integration |
| --- | --- | --- | --- | --- |
| `AdoptGpuResource` / `PublishGpuResource` | Handle-based commands | Registry owns the unique wrapper; shared Ref last-drop queues `Release` | Add stages; explicit Publish release-publishes Alive; no native-readiness promise | Pin the existing shared owner while recording, before its last Ref drops |
| `CommandBuffer::CaptureDrawState`, dispatch and resource commands | Worker pump and joined recording jobs | Existing `SubmitParams::_resource_owners` transfers into CommandGroup | CPU group ownership must cover queued and recording work; native revisions remain fence-owned | Root must capture shader, binding, copy, readback, build and custom-resource owners, not only vertex/index/upload owners |
| `Release` / `TakePendingReleases` | Present / EndFrame post-submit callback | Pending handles move into `PendingResourceReleases` | Successful actual submit assigns fence; unsubmitted cancellation returns requests | Preserve existing cancellation RAII; do not assign late releases retroactively to an earlier terminal |
| `Retire(handle, fence)` | Main normal collection | Pending requests then retired unique owners | Generation invalidates only after reader gate admission; wrapper destruction waits true completed fence | Queued N+1 strong owners must prevent the last-ref release request, not only native deletion |
| `CommandDestroyGpuResource` | DX12 explicit-retire command | Direct Retire bypasses shared Ref last-drop | A later queued handle can be invalidated even when it has a Ref | Root must drain/reject unsafe explicit destroy. A strong Ref alone is insufficient |
| Registry inventory | Main/debug metadata snapshot | Complete ReadScope covers copied raw entries and metadata queries | Snapshot mutex is released before resource metadata locks | Keep the scope outside resource/queue/pool/slot locks |
| Async PSO notification | `GraphicsPipelineStateMgr::ProcessPendingShaderCompiles` | Existing notification owner and complete shader ReadScope | ReadScope enters before notification draining/processing | Main completion is not global reader quiescence |
| Immediate DX12 work | `ExecuteImmediate` and upload/readback recording | Existing ReadScope covers native decoding/submission | Prefix pause/drain before strict collection, actual fence after submit | Preserve separate CPU pause and GPU completion meanings |

`Object::SharedFromThis()` is `weak_from_this().lock()`. The registry unique owner cannot resurrect a shared owner after the last Ref drops.
A record-time pin may resolve within a ReadScope and obtain `dynamic_pointer_cast<GpuResource>(raw->SharedFromThis())`; a missing owner must be
rejected rather than ignored. Pinning only when Worker dequeues is too late. A Ref preserves the wrapper, not its mutable native revision.
Custom lambdas cannot be introspected for raw resource captures; SDK callbacks require explicit captured owners/revisions or their own safe boundary.
The source search found no business call to `DestroyGpuResource` outside its API/decoder definitions at audit time; root still owns its safe contract.

## Gate protocol and locking

- Normal `TryRetireAndCollect(completed_fence)` is restricted to the registry constructing thread. The global registry must be initialized on Main.
  It CASes reader state from zero to the normal collection bit. Busy readers/gate return false without touching pending lists. Exceptions propagate.
- A new ReadScope encountering the normal bit waits on the same atomic and retries admission. Uncontended admission remains a CAS, and Resolve
  takes no global mutex. Strict `RetireAndCollect`, `Clear`, `PublishPendingAdds` and `Sync` retain their existing fail-fast quiescence checks.
- Both collection APIs call the same mutation body. The gate clears with release ordering and notifies all waiters before any external destructor.
  Collection result owners live outside the gate scope, including exception unwinding. Clear similarly detaches pages/retirements before destruction.
- Collection lock order remains gate -> slot snapshot mutex -> pending mutation mutex. Publish uses slot snapshot -> pending mutation; Add and Retire
  use pending mutation. ReadScope is admitted before those locks, never while holding them. Atomic admission waiting holds no registry lock.
- Worker pump and each recording job enter ReadScope before consuming commands. Immediate paths enter before decoding. PSO processing enters before
  draining its notification queue. Inventory enters before snapshot/resource metadata locks. No audited gate waiter holds a lock required by collection.
- Publication remains independent and synchronized: Add stages under pending mutex; Publish validates and publishes under snapshot/pending locks;
  Resolve acquire-loads published page/Alive state. Normal collection does not bulk-publish unfinished producers. Strict Clear requires stopped producers.
- `UINT64_MAX` completion and retirement fences reject device-removal/unsubmitted sentinels. Known never-submitted initialization may still use fence 0.
  Pending retirement uses the maximum requested actual fence; nonmonotonic retired fences are scanned, not blocked by an incomplete front entry.

## Maintenance API and interpretation

```cpp
bool GpuResourceRegistry::TryRetireAndCollect(u64 completed_fence);
GpuResourceCollectionStats GpuResourceRegistry::GetCollectionStats() const;
```

All configurations expose attempt/success/skip counts, current/max consecutive skips, slow reader wait count, pending release count,
pending-retire count/logical bytes, GPU-pending retired count/logical bytes, oldest pending collection-attempt age, and available registry slots.
Logical bytes snapshot wrapper `GetSize()`; they are not physical committed/native-residency bytes. Releases have no assigned fence yet and only count.
Age is a normal maintenance attempt ordinal, independent of render IDs, logic ticks and GPU fence values. Queue snapshots use their owning locks;
separate release/retirement queues are safe diagnostic snapshots rather than one global atomic transaction. Strict successful collection/Clear resets
current consecutive skips; cumulative/max diagnostics remain.

Root integration: try normal maintenance on Main at the legal admission boundary, and use a scoped CPU drain when consecutive skips reach 120 with
pending/retired ownership, or slot capacity is under pressure. Retry only after relevant reader jobs are joined; log the drain and fail if unrelated
async readers cannot quiesce. Do not busy-loop, force generation invalidation, GPU-idle each frame, or move normal destruction onto Worker.

## Focused tests and validation

Extended the existing CPU-only `GpuResourceRegistryConcurrencySmoke` target; no `RhiValidation.cpp` or main registration change is needed.

- Existing page/publication stress, staged release, generation reuse, nonmonotonic fence, strict Clear with a live reader, inventory lock ordering,
  destructor reentry and shader-notification ownership/capacity tests remain.
- New tests cover Try skipping without list/generation changes; backlog bytes/age/counters; reset after quiescence; exact completed-fence destruction;
  invalid completion rejection; foreign normal collector rejection; queued Ref preventing release until the CPU owner drops; Main destructor ownership.
- Debug-only friend test access holds gate bits deterministically to exercise real ReadScope wait/retry and strict rejection, concurrent publication,
  and wakeup, without a production delay hook. Real Try/strict APIs separately exercise the mutation and destructor paths.
- Source validation: targeted `git diff --check` and new-line width check. No compilation, test executable or Editor/runtime run by this owner;
  coordinator runs the target with the combined Debug batch. Full Worker/native queued-owner coverage remains root integration validation.

## Remaining integration risks

Queued ownership and explicit-destroy fixes are required before removing the outer CPU wait in M5. Native revision pinning is separate from wrapper
ownership, and native GPU consumers still require their actual fence retention. Global registry construction on a foreign thread is rejected by the
normal-owner policy and must be prevented by Main initialization. Source implementation alone is not M3 acceptance.
