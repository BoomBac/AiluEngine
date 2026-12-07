# M3 legacy RenderTexturePool ownership audit

Status: SOURCE IMPLEMENTED, NOT BUILT / NOT RUN. CPU submission credit remains one. This is the implementation audit for the RT-pool portion of M3;
`progress.md` owns milestone acceptance. No M4/M5 behavior is enabled here.

## Purpose / Scope / Non-goals

Replace implicit frame-age/future-CPU-fence retirement in the legacy temporary RT pool with exact lease identity, full frame tickets and actual
terminal submission fences. Preserve physical-key/topology equality, attachment lease refresh, persistent non-owning registrations and current callers'
`RTHandle::_id` representation. This is separate from M2's FrameResourceManager RG texture/buffer pools. No new collector, queue or general pool layer.

## Baseline and relevant files

M2 checkpoint: local `a81b09c0`. Baseline `RTInfo` reused physical Object IDs as lease handles, marked `_is_available` at return, then inferred a later
fence from global backend frame count/current CPU fence. Worker cleanup swept all unreleased entries. Cleanup destroyed entries while holding a
recursive pool mutex. These facts are replaced in `Engine/{Inc,Src}/Render/Texture.*`.

`Engine/{Inc,Src}/Objects/Object.*` narrowly exports the existing `AllocateObjectId()` implementation. It uses the same Engine-owned atomic counter,
nonzero IDs and overflow policy as all Object constructors. Reserving an opaque RT lease identity does not construct/register a fake Object.
There is no independent RT counter, tagged high-bit domain or assumption about current Object-ID magnitudes. A temporary lease ID cannot collide with
another pool's lease, a persistent RT Object ID, or a later Object, including after runtime reinitialization. `ObjectRegister::Find(lease_id)` has no
corresponding Object entry. Numeric identity does not publish or own a GPU resource.

Integration ownership: root owns CommandBuffer / SubmitParams / Worker / DX12 / GraphicsContext / Application / Pipeline changes; this owner changes
only the pool, shared allocator export, focused new test header and this audit. The test owner migrates the three existing RT test headers.

## Ownership and data-flow matrix

| Producer / source | Consumer | Identity and lifetime | Mutation boundary / required fix | Evidence |
| --- | --- | --- | --- | --- |
| Main direct `RenderTexture::GetTempRT` | UI composites, blur, Editor/animation/asset previews, material/shader binding | Fresh opaque lease -> stable physical RTInfo; full producing ticket or standalone | Default overload reads manager only on Main; prepared jobs pass explicit ticket; high-level valid ticket must be producing | Texture.cpp owner overloads |
| CommandBuffer acquisition and release | SubmitParams / CommandGroup / native recording | Existing vectors transfer lease IDs; raw resource commands retain existing GPU owners | Return does not prove last use; shared lease can be referenced in later groups of the owning frame | Root integration + focused two-consumer fixture |
| Native post-submit callback | Pool metadata | `ReleaseSubmittedRT(handle, actual_fence)`; monotonically retain max observed fence | Exact callback only, never global CPU fence or later backend frame count; prefix does not complete CPU ownership | Root DX12 callback integration |
| Unsubmitted CommandBuffer/Group/native cancellation | Pool metadata | `CancelUnsubmittedRT(handle)` is fail-safe/idempotent for stale IDs | Only requests return; no exclusive-alias assumption, zero-fence completion or immediate reuse | Pool implementation / existing packet oracles |
| Owning frame Worker CPU completion | Pool metadata | `RetireFrameRTs(full_ticket, final_fence)` | After jobs/group borrowers/read scope exit; validates every matching entry before changing any; no N+1 ticket affected | Root CompleteFrame + focused N/N+1 fixture |
| Main terminal enqueue | Frame completion record | `SealStandaloneRTs()` returns exactly that moment's standalone lease list | Main-only, seal all snapshot entries after successful list allocation; excludes persistent registrations and later acquisitions | Focused standalone snapshot fixture |
| Standalone terminal Worker CPU completion | Pool metadata | `RetireStandaloneRTs(list, actual_terminal_fence)` | Strict IDs/seals/duplicate checks and all-entry prevalidation; later standalone list untouched | Focused snapshot and duplicate tests |
| Worker abort, stop, uncertain partial submission | Pool metadata | `FailFrameRTs(ticket)` / `FailStandaloneRTs(list)` | Failed current generation remains CPU-pending and pinned; never reinterpret known prefix fence as final success | Root abort integration / failure tests |
| Main periodic maintenance | Pool cache / Registry release | Exact CPU-complete and GPU-complete lease required | Metadata remove under mutex; retained resource Ref destruction outside; steady-clock inactivity only | TryCleanUp source audit |
| Memory debug snapshot | UI telemetry | Copy locked RTInfo metadata and strong physical Refs | Release mutex before GetSize and snapshot destruction; pending/failed/standalone counts retain unknown-fence visibility | CapturePoolStats + focused stats oracle |
| RenderTexture constructor/destructor | Persistent non-owning index | Physical Object ID, independent of lease ID | Register/UnRegister only changes persistent metadata; registration alone never creates a temporary lease | Persistent-exclusion fixture |

## Lifecycle and API contract

- Acquisition inserts a fresh process-unique lease ID into the lookup, preserving the physical RT and canonical key. Successful re-acquisition inserts
  the new lookup before removing the old one, so allocation failure retains the old completed entry. Old IDs no longer resolve or return the RT.
- `_is_available` retains its legacy field spelling for existing diagnostics; it means return requested, not permission to reuse. Reuse additionally
  requires `_cpu_complete`, not `_failed`, and the exact submitted fence completed. An observed GPU device-removal sentinel never proves completion.
- `ReleaseRT` is a strict frontend return; a stale, wrong-pool or duplicate current return throws before modifying live metadata.
  `ReleaseSubmittedRT` accepts valid actual callback fences and records max observed use. It does not publish CPU completion.
- `CancelUnsubmittedRT` only requests return; stale IDs are harmless. It does not clear known fences, complete CPU ownership or unpin failure.
  This intentionally retains canceled frontend leases until their frame/standalone terminal because other admitted groups may alias the same lease.
- Frame retirement matches all three ticket fields. It rejects failed, duplicate-complete or earlier-than-observed-use completion before changing
  entries. Auto-retirement includes leases that the frontend did not explicitly return. The final queue fence covers later same-frame groups.
- Standalone sealing snapshots only invalid-ticket, unsealed, incomplete, nonfailed temporary entries. A sealed standalone ID cannot be borrowed by
  `Get`; already-recorded commands use their captured strong native/resource ownership. Acquisitions after seal obtain independent IDs/list membership.
  The completion record owns the snapshot until success or failure. Empty snapshots are legal; final success still requires a real nonzero fence.
- Get returns null for unknown/stale, sealed standalone, CPU-complete or failed leases. A live returned-but-not-retired frame lease remains resolvable
  for a later consumer in the same producing frame. Callers must not retain a raw pointer/old lease into a new frontend ownership window.
- Explicit local pools are not silently enrolled in global frame cleanup. Their owner supplies a sealed list and an actual ordered last-use fence.
  The focused native helper is only that local boundary, not a replacement for the application's global terminal protocol.
- Failure preserves pending memory until proven drained teardown. A later healthy frame/fence cannot turn failure into success or alter a new lease
  generation. Returning or resolving a persistent Object ID as though it were a temporary lease is not a valid temporary-pool operation.

## Lock order, callbacks and cleanup

The pool uses one ordinary metadata mutex; recursive destruction is no longer required. Worker protocol/slot/Registry locks must be released before
entering pool retirement. Pool code performs no GPU wait, job join, callback, ApplyLease, Registry collect, GetSize or resource destruction while
holding the metadata mutex. GPU completed-fence queries occur before locking. AllocateObjectId is an allocation-free relaxed CAS with no Registry lock.

`Add` keeps its input physical owner outside the lock lifetime; lookup-allocation rollback moves ownership out before erasing a pool node. Completion
and failure only mutate primitive metadata. Cleanup moves physical Refs to an external vector, erases lookup/nodes under lock, then destroys outside.
Pool destruction swaps all entries out before their destructors can call UnRegister. Statistics copy strong Refs under lock and inspect sizes later.

Physical cache age uses `steady_clock` consistently, with a 10-second inactivity threshold. It is cache eviction only, never GPU lifetime evidence.
A backend cleanup call only requests maintenance; actual deletion occurs on the constructing Main thread at root's periodic maintenance boundary.
Existing exposed iterators remain diagnostic/quiescent-only; their presence is not a concurrent snapshot API. Use CapturePoolStats during concurrency.

## Validation / acceptance evidence

Source implementation only as of this audit. The coordinated CPU/GPU sampling window prohibits build/native/helper execution until root releases it.
`Test/RhiLegacyRTLeaseValidation.h` supplies `RunLegacyRTLeaseValidation(directory)` and an explicit local-pool native callback-fence helper. Its fixture:

1. Completes an actual first clear submission; that completed prefix still cannot release the frame-owned lease.
2. Uses a gated later clear of the same lease; only actual final callback fence plus CPU retirement can make it reusable.
3. Keeps synthetic pool-metadata N+1 producing while retiring N; this simulates conflicting pool owners without admitting two Worker frames.
4. Performs actual standalone GPU use, seals its exact list, creates a later standalone lease and proves old cleanup cannot affect it.
5. Checks duplicate snapshot atomic rejection, duplicate completion, actual pointer/Registry-generation reuse with a fresh opaque ID, stale and
   duplicate returns, failed-frame/standalone pinning and corresponding cache/pending stats. No pixel-equivalence or cross-frame overlap is claimed.

Root will batch build and integrate the dispatch; the test owner retains and migrates old collision, topology, attachment, native-lifetime and pixel
oracles to physical identity plus new lease IDs. No test result is implied by source presence. Production actual terminal callback/Worker cleanup
wiring must be reviewed and exercised together; local metadata tests alone do not establish causal frame completion correctness.

## Known follow-ups / resume protocol

Read this audit plus current M3 plan and owning source, not later milestones. Root must remove both global `RelesaeUnusedRT` callsites and retire via
CPU completion, retain standalone lists through aborted terminal payloads, and call periodic Main cleanup. Update the obsolete temporary-pool fence
paragraph in `Doc/architecture/rhi-dx12.md` after implementation integration. Capacity remains one and prior-frame waits remain enabled.

### Started but unfenced submissions

Each native list marks its transferred RT leases before queue execution. A per-lease pending submit count is cleared only by actual submitted-fence
callbacks. Frame/standalone retirement and pool reuse reject a nonzero count; cancellation cannot erase it. This also covers manually submitted
standalone lists that have not yet entered a frame completion record. The focused lease test adds an uncertain-start/cancel/reject metadata check.
The implementation compiled after the first missing-interface integration error; runtime validation remains pending.
