# Object identity

## Instance identity

`Framework/Core/Types.h` defines `ObjectId = u64` and `kInvalidObjectId = 0`. `Object::ID() const noexcept` returns the immutable,
private ID by value. One atomic generator in Engine's `Object.cpp` allocates nonzero IDs process-wide without reuse, including
across runtime shutdown/reinitialization. Relaxed CAS only provides numeric uniqueness, not object publication. `UINT64_MAX`
is the exhausted counter state; allocation throws before wrapping or registering an invalid object.

Construction, copy construction and move construction each create a new identity and registration. Copy/move assignment
only changes business data and retains both instances' identity, registry entries and `enable_shared_from_this` bindings.
Move construction can allocate/register and is not `noexcept`. Moving data does not transfer instance identity.
Value containers can create new instances during relocation; callers needing stable instance identity retain existing Ref/Scope owners.
Mesh explicitly forbids copy/move of the instance; its existing geometry container transfer APIs and Ref ownership remain available.

There is no ID setter, Object hash, shader-specific ID range or separate memory owner identity. `_name` remains reflected;
runtime IDs are neither reflected nor serialized. Loading or copying business data never restores an old runtime ID.

## Non-owning registry and lifetime

`ObjectRegister::Get()` returns one function-static Engine instance. Its standard unordered map/set storage is independent of
the engine Allocator. Register, Unregister, Find and Alive use the same mutex. Registration rejects duplicate addresses/IDs
without overwriting another object; a failed second index insertion rolls back the first. Destruction removes only the exact
ID/address pair and terminates on an invariant violation. Unused reference graph APIs and explicit Initialize/Shutdown are removed.

Find returns a borrowed pointer and Alive can probe an untyped address without dereferencing it. Neither retains the object
after unlocking. Callers must hold a legitimate owner or use an existing synchronized lifetime boundary. Base construction
registers a partially constructed object; registry membership never proves safe publication or readiness of derived fields.
Allocators must not query the registry while holding allocator locks.

Generated Type and Enum owners initialize the registry in their owning unique_ptr initializer before registering their own
destructor. Thus those owners are destroyed before the registry. All generated files must be regenerated with the current
AiluHeadTool; old modules must be rebuilt. Consumers/plugins release Engine objects before unloading the Engine module.
Built-in raw Type metadata retention remains a separate pre-existing reflection lifetime issue.

## Independent identity domains

| Domain | Meaning |
|---|---|
| ObjectId | one C++ instance; in-process diagnostics and attribution |
| Guid / AssetHandle | persistent asset identity / registry slot access |
| Entity / Entity GUID | ECS entity / persistent scene entity |
| GpuResourceHandle / ResourceStateId | GPU resource access / native-version state |
| Camera RuntimeId / RenderViewId | logical view and temporal history; snapshots may share |
| Shader snapshot runtime ID / revision | immutable compiled result and version |
| PsoKey / artifact key | canonical content and persistent cache |
| CaptureObjectId / picking `_ObjectID` | capture-local identity / ECS GPU picking encoding |

Shader uses ordinary ObjectId and explicit shader/pass/variant selection. The old 6/3/32 bit encoding is gone; canonical PSO
keys and snapshot revisions keep their own semantics. Scene/material/texture instance caches use ID and retain existing
revision invalidation. Reloading the same asset GUID creates a distinct ObjectId. Camera snapshots have their own ObjectId
while retaining their logical RuntimeId contract. Runtime IDs emitted to JSON use decimal strings when consumed outside native integer code.

## Future allocation attribution

Future `MemoryAllocationContext::_owner_id` should use `ObjectId` directly; 0 means no Object attribution. Allocation records
retain the numeric owner captured at allocation, even after that object has died. Free and delayed GPU retirement must not
depend on resolving a live Object or acquiring ResourceMgr ownership. Optional UI name resolution needs an existing safe
snapshot/publication boundary, never worker traversal of borrowed registry pointers.

GPU allocation attribution may name a Mesh instead of its VertexBuffer. This describes attribution, not resource ownership
or a replacement GPU registry key. Shared backing allocations are deduplicated by allocation identity, independently of matching owner IDs.
Moving attributed containers requires an explicit policy to retain or transfer attribution; it must not mutate Object identity.
The allocation made by allocate_shared before Object construction requires a separate
future solution; this interface deliberately exposes no public ID reservation/seed API.
