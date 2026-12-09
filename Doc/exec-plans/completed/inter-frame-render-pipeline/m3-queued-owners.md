# M3 queued GPU wrapper owners

Status: source complete; combined Debug/native validation pending. Capacity remains 1.

## Recording and transfer contract

`CommandBuffer::Impl` pins every recorded handle at record time. Caller-provided pointers acquire their existing adopted shared owner immediately;
missing/expired owners reject recording. The existing pointer set deduplicates owners into the existing group-transfer vector. Handle conversion
helpers in Impl cover ordinary target/buffer/resource commands; compute/DXR shader conversion uses the same path. No group-dequeue resurrection,
new global owner pool, Registry publication, implicit flush or per-Resolve global mutex was introduced.

Snapshot entries are collected in one pass under a Registry ReadScope, including each upload allocation's exact wrapper owner. Published handles
resolve and pin while borrowed. A staged handle is accepted only when the same exact wrapper's live strong owner was already directly pinned by this
CommandBuffer; no staged wrapper is read through Resolve or silently published. Material active shader and its strong texture bindings are pinned before capture. Raw material buffer entries are pinned only when selected by the
actual snapshot, preserving the caller-live contract without dereferencing unused historical raw bindings.
Ordinary compute/DXR factory resources and slot UploadBuffer owners are already explicitly published; an otherwise unowned staged binding rejects.

| Recorded command / state | C++ owner before enqueue | Captured native/version state | Consumer / lifetime |
| --- | --- | --- | --- |
| SetTarget, state/access, UAV barrier | Direct resource pointer -> exact strong Ref | Handle/view/subresource values; buffer version where relevant | Existing SubmitParams/CommandGroup owners through CPU recording |
| Graphics draw | Active shader, bound resources, every resulting binding; VB/IB/per-object/argument wrapper | POD material snapshot, typed geometry native snapshots, indirect data version/upload owner | Group owners protect generations; native command tracking retains actual versions to fence |
| Compute direct/indirect | Shader input, every dispatch entry, scene-binding wrappers and argument wrapper | Dispatch constants copied; immutable scene bindings; upload/native page metadata and upload owners | Dispatch packet plus group owners; existing exact-native DX12 retention |
| DXR dispatch | Shader, explicit scene and each dispatch/auxiliary scene entry | Captured scene binding and dispatch constants/resource entries | Same CPU wrapper and GPU actual-fence separation |
| BLAS build | Geometry wrapper, captured vertex/index owners | Typed geometry binding snapshots | Existing packet and native build retention |
| TLAS build | Scene wrapper | Existing CaptureBuildSnapshot strong geometry/native inputs | Group scene owner plus existing immutable build snapshot |
| CopyCounter / ReadbackBuffer | Direct source/destination/buffer owner | Existing destination/readback buffer version and upload owner | Group CPU ownership; native exact revisions/fence handling unchanged |
| Texture readback | Direct texture owner (formerly bare Handle) | Request/subresource/restore/source-ID values | Group owner through readback recording; native callback/readback service owns later GPU result |
| Named command bindings | Exact per-property owner stored when SetGlobalBuffer/Texture or per-object binding is authored | Raw upload allocation/version or typed request values | Local authoring map survives TakeCommands; each later group pins current bindings again; overwrite/Clear releases authoring owner |
| Frozen global snapshot | Only resources actually selected by a recorded shader snapshot are pinned | Existing copied raw bindings and layout/binding versions | Main author remains responsible for raw globals being live when used; no ownership is inferred from the whole global table |
| Custom native closure | Caller captures explicit C++/native/SDK owners | Caller captures immutable revision/parameters and actual fence policy | Type-erased closure cannot be inspected; callback author must prove this boundary |
| Explicit DestroyGpuResource | No queued destruction accepted for nonnull resource | None | Retained API rejects and requires drained owner retirement; null remains no-op. Root also rejects directly constructed DX12 destroy packets |

Typed vertex/index snapshots and AS build snapshots retain their existing native revision contracts. Strong wrapper lifetime does not make mutable
texture/shader/native revisions immutable; recreation/hot reload/SDK custom callbacks still require the scoped mutation boundaries audited elsewhere.
The global table itself still owns no resources. Clear never dereferences/upgrades all global raw entries; unused historical entries remain untouched.
Cross-Take reuse of global authoring pointers retains the original caller-live contract, and a potentially dangling raw pointer is never a source for
late owner resurrection. PendingResourceReleases cancellation/terminal-fence behavior is unchanged. New rejection paths use the existing unsubmitted packet guard so partial
recording returns its concrete packet to CommandPool.

## Focused native regression

`Test/RhiQueuedResourceOwnerValidation.h` provides `RunQueuedResourceOwnerValidation(Application&, directory)` using the existing frame-ticket/native
command validation helpers, shader fixture and target types. Root integration adds its include and calls this function from the selected command test
case; no new executable or main edit is included here.

The test records a native CPU gate, target clear, compute Fill, state transition and independent native readback. It drops the final caller shader/target
Refs before enqueue, verifies no release request and live strong owners, transfers the group and clears its frontend CommandBuffer, then holds the CPU
consumer while checking generation visibility and Try's busy result. After the real terminal fence, all 64 float words must match the independent
RhiValidation Fill formula. The custom copy closure captures only the exact raw native source plus its readback owner, and explicitly RetainResource's
both native resources while the recorded typed commands provide the wrapper pin. It also verifies explicit queued destruction rejects.

Evidence output is `queued-resource-owners.json` beneath the root-supplied task artifact directory. Source checks only: targeted diff whitespace and
160-column checks. No build/runtime/native helper executed by this owner. Native PASS and wider command-packet regressions await the coordinated batch.
