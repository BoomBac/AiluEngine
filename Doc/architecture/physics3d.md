# Physics3D runtime and world

## Boundary and ownership

`Physics3DRuntime` owns the private, statically linked Jolt 5.6.0 SDK registration, allocator hooks, diagnostic callbacks,
job pool and scratch allocator. It can initialize without Application, Scene, renderer or GPU. A second simultaneous owner
fails explicitly; it does not share another owner's SDK state. Public headers contain only engine/standard types.

`EngineRuntime` owns this service, initializes it before SceneMgr (also in CPU-only mode), stops submissions in BeginShutdown,
and drains it before Scene shutdown. Explicit SDK teardown occurs after ShutdownScenes and SceneMgr destruction. Scene retirement
retains the existing render-recording join boundary. `GetPhysics3DRuntime()` is an explicit owner accessor, not a global service locator.

`Physics3DWorld` is noncopyable and owns one PhysicsSystem, its filters, body slots and shapes. It needs an initialized runtime.
`Physics3DSystem` is the Scene/ECS bridge: it owns one World and a map keyed by the full 64-bit Entity (index and generation).
EngineRuntime injects its owner into SceneMgr; a standalone CPU Scene can explicitly call EnablePhysics3D with the same owner.
System cloning carries candidates/configuration, with an empty World, body map, command queue and contact subscription set. The 2D backend is unchanged.
CRigidBody/CCollider keep their identities. Rigidbody owns motion/mass/gravity/sleep/continuous configuration; Collider owns
shape/center/trigger/material/layer/mask. Asset documents use component-local schema versions and never save SDK handles or
instantaneous velocities/forces. No automatic asset rewrite is performed; see the persistence contract below.

Explicit runtime Shutdown stops submissions and refuses teardown while worlds remain. As a destructor safeguard, a world retains
its original owner's internal state if the runtime object is destroyed first; submissions remain stopped and final SDK cleanup
runs when the last world releases that state. This never permits a second owner to initialize concurrently. Normal callers must
still release worlds, then call runtime Shutdown. Cleanup releases bodies/shapes, PhysicsSystem, workers, scratch, registered types
and Factory, then restores prior SDK hooks. Initialization rollback and repeated Shutdown follow the same release order.

## Threading

Runtime/world Initialize, Shutdown and destruction require caller-owned lifetime synchronization. The runtime serializes world
operations with one mutex. Overlapping body operations or Step return `kBusy`; count queries and world Shutdown wait.
BeginShutdown prevents new worlds, body creation/mutation and Step; readback, body removal and world destruction remain available.
Drain waits for an in-flight synchronous Step. The private SDK contact listener only records value data into a mutex-protected,
preallocated queue. It never accesses ECS, scripts or UI. World contact merging follows the SDK join; the Scene update thread
performs entity validation and invokes user handlers after Dynamic writeback.

The shared pool uses SDK capacities (2048 jobs, 8 barriers), with zero workers; nonzero worker configuration is rejected.
SDK jobs execute on the calling thread. The locked SDK's thread-start exception path can terminate or leak when OS thread creation
fails, so internal parallelism is not exposed until that path is separately repaired and validated. The default SDK remains unmodified;
see the explicitly opt-in task-private provider below.
Step returns after SDK jobs/barriers complete. There is no second accumulator.

## Coordinates and configuration

Positions and collider dimensions use metres, mass uses kilograms, time uses seconds. Quaternion fields are converted by name
(x/y/z/w); finite nonzero quaternions normalize using double precision. Engine AngleAxis accepts degrees; SDK local-axis rotations
use radians. API pose read/write uses the body origin, not its center of mass.

Ordinary bodies have one Box, Sphere or Capsule collider; TerrainComponent uses the separate static terrain compound path described below.
Box uses half extents; capsule uses radius and cylinder half height,
so total height is `2 * (radius + cylinder_half_height)`; zero cylinder half height is a sphere. Capsule axis X/Y/Z is a local shape
rotation, independent of body rotation. Local collider center is applied through a rotated/translated SDK shape; SDK shape mass
properties provide inertia. Velocity refers to world-space center-of-mass m/s and angular rad/s.

Static bodies have no simulated velocity. Dynamic bodies use the configured mass and gravity scale; Kinematic bodies ignore gravity
and accept low-level World velocity/pose writes. The Scene facade separates Dynamic velocity writes from Kinematic pose targets.
Shape/motion changes require destroy/recreate. Sleeping uses SDK defaults and the per-body allow flag. Linear and angular damping
default to 0.05; standalone BodyDesc can set either to 0..1, while scene components currently use the defaults. Damping affects the
observed velocity after force/impulse integration; it is not a persisted component option. Pose/velocity writes choose whether to
wake the body; false preserves its current activation state.

## Validation and capacity limits

All calls return an explicit result with a diagnostic on invalid state/parameters/handle, busy runtime, capacity or SDK failure.
Body handles contain world identity, slot and 64-bit generation. Deletion/recreation, World shutdown/reinitialization and another World's
same-numbered slot cannot revive an old handle. Wrapped generations retire their slots. Body creation publishes a handle only on success.

Supported numeric ranges are checked before SDK calls:

| Field | Supported range |
| --- | --- |
| Origin position components | absolute value <= 1,000,000 m |
| Collider center components | absolute value <= 10,000 m |
| Box half extents / sphere or capsule radius | 0.0001..10,000 m |
| Capsule cylinder half height | 0..10,000 m |
| Mass | 0.0001..100,000,000 kg for moving bodies; Static permits zero and ignores mass |
| Friction / restitution | 0..10 / 0..1 |
| Gravity components / gravity scale | absolute value <= 10,000 m/s² / <= 100 |
| Step dt | 0.000001..1 s |
| Velocity input components | absolute value <= 500 m/s linear / <= 15*pi (about 47.1239) rad/s angular |
| Force / torque / impulse input components | absolute value <= 1e12 in their respective units |
| Linear / angular damping | 0..1; default 0.05 |

SDK velocity magnitudes also clamp to 500 m/s and 15*pi rad/s. Finite configuration and inertia are required. These are wrapper
input limits, not a guarantee of stable simulation for every extreme combination.

World defaults are 1024 bodies/pairs/contact constraints. Limits are 1..65536 bodies and 1..1048576 pairs/contact constraints.
Body capacity exhaustion fails without publishing a half-created body. Initial scratch defaults to 10 MiB (supported 16 bytes..64 MiB).
Jolt's fixed scratch allocator aborts on overflow; this wrapper instead finishes the synchronous update using a counted malloc fallback
and returns `kCapacity` with fallback allocation count. Contact/pair overflow returns SDK flags. Such a Step may already have advanced
the world, and contact overflow may omit contacts: never automatically retry the same dt. Increase capacity/rebuild as appropriate.
Hard allocation failure or native SDK abort is outside the recoverable C++ error contract.

`Physics3DWorldSmoke` links the Engine DLL and calls this production API without starting Application. `Physics3DFaultSmoke`
compiles the same production implementation in a standalone CPU executable with target-only test checkpoints; it does not link Engine.
Fault injection and a deterministic Step synchronization gate are absent from production builds. Allocation diagnostics count active
Jolt-hook allocations only, not every CRT/OS allocation. Detailed acceptance evidence belongs to the active Jolt ExecPlan.

## Scene synchronization and current restrictions

System candidates require Transform + Collider; Rigidbody is optional and a Collider without it is Static. Full Entity identities
prevent index reuse from reviving old mappings/commands. Synchronize scans current input, computes differences, then applies body
creation/removal/rebuild without changing ECS component structure. Shape/center/motion/mass/material/gravity changes rebuild only
the affected body; layer/mask/trigger/continuous changes also rebuild it. Same-motion rebuilds preserve component velocity;
motion changes clear velocity, force, torque and queued commands.
Disabled/missing components or entities remove bodies and their commands. The legacy PhysicsSystem does not integrate a Register
containing the new System; its AddForce overloads forward to the new command queue.

Finite positive local Transform scale and normalized quaternions are supported without a parent or directly under an identity Scene root.
Nonfinite/zero/negative scale, actual parent transforms and enabled 2D/3D components on the same entity produce a per-entity deduplicated diagnostic
and no 3D body. The engine World API still normalizes finite nonzero input quaternions; the stricter ECS boundary prevents raw
nonunit Transform matrices from disagreeing with normalized collision poses. Legacy Collider box param means half extents;
sphere uses param.x radius; capsule param.y is the cylinder segment length and param.z is axis 0/1/2.
Legacy schema-0 Collider trigger flags migrate to solid response. Schema-1 explicitly preserves the flag and creates an SDK sensor
when true; runtime flag changes rebuild the body. Layer/mask and continuous configuration are consumed by the World using the
filtering and CCD rules below; persisted values do not broaden the supported motion/shape combinations.

Collider dimensions and center remain authored in unscaled local space. The Scene bridge applies scale once when building the final
BodyDesc; the low-level World API already takes final dimensions and has no Transform scale. Both local and final dimensions/center
must satisfy the numeric ranges above (the authored capsule cylinder length permits 0..20,000 m). Center scales componentwise before
body rotation. Box half extents scale independently along X/Y/Z. Sphere radius uses the largest scale component, retaining a sphere
that encloses the scaled local sphere. Capsule radius uses the maximum of the two scale components perpendicular to its local axis;
total half height is `(local_radius + local_cylinder_length / 2) * axis_scale`, and final cylinder half height is
`max(0, total_half_height - final_radius)`. Thus a short/wide capsule becomes a sphere. Uniform scaling directly scales the original
radius and cylinder segment; unit scale retains the exact prior configuration. Capsule nonuniform scaling retains round caps and does
not promise an exact fit or enclosure of a stretched mesh. These rules are engine shape semantics, not ellipsoid collision support.

Scale edits rebuild only when final geometry changes, following the existing same-motion velocity/command preservation rules. The
configured total mass stays fixed; World recalculates inertia from the final shape. Dynamic writeback changes position/rotation only,
preserving authored scale. Assets/Prefab retain local Collider parameters and Transform scale separately, with no schema change or
automatic rewrite. Selected-body Gizmo reads final applied dimensions/center and the actual collision pose, without scaling again.
The Editor Simulate toggle and Stop retain selection because simulation uses the same Scene/entities, so selected collider Gizmos
continue through simulation, pause/step and return to edit mode. Play/Stop still clears selection when swapping the runtime Scene clone.
Parent transforms and hierarchy-induced shear remain outside this support boundary.

### Terrain static compounds

`Physics3DSystem` additionally scans enabled TerrainComponent instances and synchronizes one static body per full Entity through
`Physics3DWorld::SynchronizeTerrain`. A TerrainComponent needs no ordinary Collider/Rigidbody; enabled 3D/2D body or collider components on that same entity
are explicit conflicts. Terrain requires finite translation-only transforms through its complete parent chain, independently of ordinary collider scale rules.

The private `TerrainPhysicsShape` builds a Jolt StaticCompoundShape from square 128-cell tiles, each with 129x129 canonical row-major samples and
scale `(size.x/(Nx-1),1,size.y/(Nz-1))`. Tile offsets are source-cell XZ offsets times spacing. SDK padding remains noncolliding; source borders are copied
for shape ownership, not exposed as independently editable samples. Matching old tile source and spacing reuse exact SDK shape references.
Heightfield settings use 16 bits/sample and block size 2. Before installation, every decoded source vertex must be finite/colliding and differ from the source
by at most 9.5 mm; rejected data leaves the previous candidate/body state intact. This construction criterion is not a substitute for real non-diagonal
raycast, outer-boundary, quantization/seam and moving-body contact validation, nor a blanket precision guarantee for every supported numeric extreme.

Candidate tiles and compound are complete before the serialized World installs a new shape/pose. Initial creation publishes its body handle only on success;
replacement preserves that handle. Static replacement wakes overlapping moving bodies across the old/new support bounds. Failures retain the previous body
and report stale/failed state with requested versus applied revision/epoch. Disabling/deleting the terrain removes the body through existing safe boundaries.
Collision resolution is independent of render LOD. Contacts and queries keep the owning full Entity;
SDK tile/subshape identifiers do not become gameplay identity.

The World retains the compound, child shape references and source tiles. Cloned/retired Scenes retain their existing independent World ownership and render-join
shutdown ordering; all shapes release before SDK runtime teardown. `ReadTerrainStatus` exposes CPU hash, requested/applied versions, instance/applied epochs,
tile reuse/rebuild counts and construction error. No SDK pointer/type enters TerrainAsset or the public CPU query API.
The implementation boundary is documented here; actual build/SDK/contact/native acceptance remains evidence in the Terrain ExecPlan.

The fixed-step order is: resolve frame edits and capture previous Transform → synchronize structure → FixedScripts/PrePhysics →
apply queued deletions → synchronize structure/configuration and kinematic targets → consume queued controls and force/torque once →
synchronous Step → Dynamic origin/velocity writeback → contact dispatch → PostPhysics → Transform fixed update. New bodies/commands from
this step's scripts take effect
before that Step; deleted entities do not simulate again. Forces are in world space, with torque relative to the actual shape COM.

Dynamic pose belongs to physics. A changed component pose relative to the last writeback is an explicit teleport, with interpolation
history reset. Static edits update origin pose and wake nearby moving bodies; deleting a Static support also wakes that region.
Kinematic Transform edits are targets for MoveKinematic over this fixed dt, not per-frame teleports. Ordinary Dynamic movement
does not reset render history. Render interpolation writes render-only fields and never feeds back into physics.

Application retains its unscaled 60 Hz accumulator, four-step cap and excess-time truncation. Only Physics3DSystem multiplies Step dt
by TimeMgr::s_time_scale; scale zero freezes advancement, and unsupported/nonfinite scaled dt is diagnosed before force consumption.
SceneMgr provides 3D-specific pause and single-step APIs. Pause continues structural synchronization; a requested single step consumes
one token and advances exactly one raw fixed dt even if time scale is zero. The native Editor Pause button toggles this 3D-only state.
The native toolbar provides Step (enabled while paused), Simulate/Exit Sim and Stop. Scripts and 2D retain their existing scheduling.

Play uses a fresh Scene clone. Exit stops command submission and clears runtime velocities; a render-borrowed Scene keeps its World
until RenderPipeline joins that recording frame and releases retired Scenes. Retired vectors retain all pending Scenes instead of
overwriting one slot. Explicit Scene::Shutdown clears physics even if external Scene references survive runtime shutdown.
Simulate stores initial local transforms by full Entity and original Scene; exit restores only still-live matching generations,
does not resurrect deleted entities, and preserves newly created entity transforms. It clears the World/commands/velocities and resets
interpolation. Scene switching first ends the prior mode. Idle temporary/prefab Scenes do not Step; explicit synchronization may create
a World for read-only use, which follows the same Scene lifetime. CPU-only/no-Application temporary Scenes release without waiting
for a render boundary they cannot execute.

`Scene::FixedUpdate` and `SceneMgr::FixedUpdate` reject recursive fixed updates. While the manager's fixed-update stack is active,
OpenScene, Open/CloseTemporaryScene and Enter/ExitPlay/Simulate requests are queued and execute after that stack returns. Thus a contact
handler cannot destroy its World by switching scenes on the dispatch stack. Deferred OpenScene returns no loaded Scene immediately.
Scene::RemoveObject retains its existing pending-deletion boundary; pending entities and their descendants stop receiving contact
callbacks immediately and are destroyed at the next safe Scene boundary. Direct World/Scene ownership destruction still requires
caller synchronization; the mode queue does not make arbitrary lifetime operations reentrant.

## Scene gameplay facade and command timing

`Physics3D` is an explicit Scene-reference facade, not a global owner. It resolves the Scene's existing Physics3DSystem; entity-targeted
operations validate the full Entity generation and its enabled component configuration. New valid bodies created by FixedScripts or
PrePhysics are synchronized before the same Step; commands never bind to a reused entity index. The low-level World continues to use
BodyHandle rather than ECS components.

AddForce uses world-space N, AddForceAtPosition takes a world-space point, AddTorque uses N*m, and AddImpulse uses N*s without a dt
factor. Torque from an off-center force uses the actual primitive center of mass. Linear velocity is m/s and angular velocity rad/s.
Force/torque submissions consume one fixed step; continuous force requires a new submission each step. Impulse, velocity and wake
commands are also consumed once. FixedScripts/PrePhysics submissions affect that Step; contact/PostPhysics submissions first affect
the following Step. Pause/time-scale freeze retains commands until an advancing step, while Stop/Clear discards them.

The facade rejects simulation control outside simulation rather than accumulating edit-mode forces. Static bodies reject dynamic
force/impulse/wake controls. SetVelocity requires Dynamic; SetKinematicTarget requires Kinematic and updates the Transform target for
MoveKinematic. Teleport explicitly resets render interpolation and can clear velocity. Outside dispatch it writes the native pose
immediately; during contact dispatch it queues the pose change for the next step. Configuration can still be edited directly in ECS
and synchronized independently of simulation. Commands and contact subscriptions each have a 4096-entry System limit; exhausted
capacity or failed allocation returns kCapacity rather than accepting a partial command/subscription.

## Queries and filtering

Raycast returns the nearest hit; SphereCast returns the nearest swept-sphere hit; OverlapBox returns unique full Entities sorted in
ascending order. Cast directions normalize internally, distances are metres and equal-distance hits choose the lower full Entity.
A successful result with hit=false or an empty overlap is distinct from invalid input. Inputs require finite values, nonzero cast
direction, distance 0..1,000,000 m, dimensions/radius 0.0001..10,000 m and a valid pose; a zero distance is valid. Public results contain
only engine values and Entities, with no SDK pointers or IDs.

Physics3DQueryFilter has an independent 32-bit layer mask, include-triggers (default false) and an optional excluded full Entity.
A zero mask gives an empty result. Query filtering does not apply the body's collision mask or the simulation layer matrix. Queries
include Static/Kinematic/Dynamic shapes that pass the filter. Disabled/missing components are removed by Scene synchronization before
ordinary facade queries. Queries are owner-thread operations against a completed World; asynchronous concurrent queries are not a
public contract. During contact dispatch, queries observe the completed Step snapshot, so pending deletion/config edits synchronize
at the following fixed step instead of invalidating the current dispatch.

For an ordinary cast hit, point is on the target and normal points outward from the target surface. A ray starting inside a primitive
or an initially overlapping sphere cast reports distance=0, initial_overlap=true and zero normal; this is not a guaranteed separation
direction. OverlapBox reports membership only. Query errors return explicit parameter/state/busy/capacity/SDK diagnostics; callers
must inspect the result before consuming hit data.

Simulation pair acceptance requires both body masks to accept the other's 0..31 layer, the symmetric 32-by-32 World matrix to allow
the layer pair, and SDK motion/broadphase rules to allow detection. The default matrix accepts all layers. SetLayerCollision updates
both matrix directions, invalidates cached contacts and wakes moving bodies, with pair state refreshed at the next fixed step.
Layer/mask component edits rebuild the affected Scene body. Query masks remain independent of these simulation pair rules.

At least one body must be Dynamic: Dynamic versus Static/Dynamic/Kinematic supports solid contacts and sensors. Static-Static,
Static-Kinematic and Kinematic-Kinematic do not produce gameplay events, including sensor combinations. A Collider-only Static sensor
can be triggered by Dynamic. Sensors emit events without contact impulses; damping/gravity still follow the moving body's settings.

## Contact events and failure behavior

World events carry world epoch, full Entity A/B, type, representative point, normal and trigger flag, never raw components or SDK
body pointers. SDK callbacks append only value records under a mutex. After Step joins, the World merges subshape records into one
body pair. Active pair state persists across sleeping SDK contacts, so a continuing sleeping pair still yields one Stay per step.
A pair emits Begin once, then at most one Stay each advancing step, and End once when removed; Begin does not also emit Stay that step.
World event batches sort by full Entity pair. The representative point is a manifold sample, not an impulse or a stable averaged
contact position. World normal is A to B; Physics3DEntityContact uses self/other and reverses the normal for the second receiver.

System dispatch validates entity generation, enabled state and pending Scene deletion before each receiver and handler. A deleted or
disabled receiver is not invoked; the surviving receiver receives End at the structural boundary. Both invalid receivers are dropped.
Handlers execute after pose/velocity writeback and before PostPhysics. Token snapshots plus copied handlers allow unsubscribe and
self-unsubscribe during dispatch. Stop/Clear increments the dispatch generation and cancels all queued/active events without teardown
callbacks. Clear also invalidates all subscription tokens and releases their captured functions before script/Lua teardown; ordinary
Stop retains subscriptions while preserving the World. Scene/System clones start with no subscriptions. Ordinary handler exceptions
are diagnosed; allocation failures in token
or handler dispatch are diagnosed as kCapacity and latch simulation failure before Stop. Step kCapacity/kSdk failures preserve
that step's pose readback, then cancel events and latch the same failure instead of dispatching an incomplete batch. Contact-drain
capacity/SDK failures also latch. SetSimulating cannot reopen a failed System, including SceneMgr's per-step mode update; only Clear
rebuilds the World and resets the latch. Ordinary Stop does not create a failure latch.

Raw SDK contact records reserve `4 * max_contact_constraints + max_bodies` entries; pending World events reserve
`2 * max_body_pairs + max_bodies`. Overflow or merging allocation failure marks the event stream failed and returns kCapacity;
Step may already have advanced. Further stepping refuses that failed stream and callers must rebuild/reset the World rather than
retry dt or treat partial counts as complete. DrainEvents allocation failure retains the pending events and reports kCapacity so
callers can recover before another step. Hard native allocation failure/abort remains outside the recoverable SDK contract.

## Lua boundary and CCD

ScriptPhysics3D manually registers its physics3d table through the existing ScriptLuaBindingRegister registry, under
AILU_ENABLE_LUA_SCRIPTING. The C++ facade and public physics types do not depend on Lua or sol2. The table exposes the same minimal
force/impulse/torque, velocity, target/teleport/wake, layer matrix, query and contact-subscription operations. Script calls turn failed
Physics3DResult into Lua errors; contact callbacks receive begin/stay/end, the other body reference, normal, point and trigger flag.

ScriptPhysics3DBody stores the full Entity and a weak SceneLifetimeReference. Scene invalidates that reference on Shutdown/destruction;
a copied Scene publishes a distinct lifetime identity. This works for both shared Scenes and raw-owned Play clones without retaining
a Scene pointer in a long-lived callback closure. A body reference resolves only in its original live Scene and rechecks Entity identity.
Contact subscriptions belong to the invoking ScriptSystem instance; explicit unsubscribe, reload/unload, component destruction, Scene
removal and ScriptSystem finalization clear the existing instance subscription records. Dispatch also checks that the owner script
instance remains enabled, present and not faulted before invoking Lua, so unloading cannot leave a runnable callback.

Continuous=true maps to the locked SDK's LinearCast motion quality, only for Dynamic solid bodies; Static, Kinematic and sensor bodies
with continuous=true are rejected and diagnosed rather than silently accepting unsupported CCD. False selects Discrete. The option
is a limited swept-motion mode, not a guarantee against every high-speed shape/motion combination. Linear/angular damping default to
0.05 in both modes. Character controllers, joints, complex-shape cooking and arbitrary hierarchy/scale support remain outside this API.

## Physics component persistence

`SceneRigidBodyComponentDocument` and `SceneColliderComponentDocument` use `_physics_schema_version`: missing means 0;
new captures explicitly write 1. Scene format remains version 4; legacy scene format/GUID migration remains independent.
`CaptureFrom` writes configuration; `ApplyTo` converts and validates without publishing a partial target on error.
Scene load, EntitySerializer snapshots and Prefab instantiate/refresh/apply/revert use these same methods.

| Configuration | New default / meaning |
| --- | --- |
| Rigidbody motion / mass | Dynamic / 1 kg; explicit Static or Kinematic strings supported; mass zero does not choose Static |
| Gravity scale / allow sleeping / continuous | 1 / true / false; true requests Dynamic-solid LinearCast CCD |
| Collider shape / dimensions / center | Box / half extents (0.5,0.5,0.5) / zero |
| Friction / restitution | Collider-owned, 0.5 / 0; supported ranges remain 0..10 / 0..1 |
| Trigger / layer / mask | false / 0 / all 32 bits; layer is 0..31, mask participates in symmetric pair acceptance |

Schema 0 reads legacy mass, shape, center and explicit dimensions. A Rigidbody becomes Dynamic; Collider-only remains Static.
Legacy trigger=true is diagnosed with entity name/GUID and becomes solid, matching the old solver's response rather than a flag it
never consumed. Schema 1 preserves the explicit trigger. Box param stays half extents; sphere param.x stays radius; capsule param.y
is the segment between cap centers (cylinder half height=param.y/2), with param.z restricted to integer axes 0/1/2.
Explicit invalid/degenerate dimensions are rejected rather than replaced by new defaults. Legacy material/gravity/velocity fields that
were never persisted are not invented as saved initial state; new fields use the table above.

Unknown local schema/motion/shape, unsupported dimensions/material/layer and nonfinite configuration reject the Scene or Prefab
before creating any entities. The diagnostic identifies the entity and reason. Typed JSON errors and u32 overflow reject the document
with asset path and field path. Original documents/files stay intact; explicit save writes schema 1. Prefab save also normalizes a
loaded legacy nested component before writing. The physical World validates runtime component edits independently.

Ordinary entity duplication copies configuration, gives fresh persistent GUIDs, remaps subtree references and clears instantaneous
linear/angular velocity, force and torque. Play clones keep source entity GUIDs, start with empty World/body/command state and clear
runtime velocities through the existing Play initialization. Simulate's same-entity restore semantics are unchanged.
Prefab refresh copies physics configuration per property, preserving overrides and live velocity/force while updating non-overridden
siblings; each persistent field and component enabled state has a corresponding property revert path. Runtime integration still
handles body rebuilding and clearing velocity when motion type changes.

## Editor Inspector

The 3D Rigidbody and Collider custom editors delegate to the same `MultiComponentEditor` used for multi-selection.
Persistent fields resolve the current component through Scene identity and entity GUID at each access. Edit-mode changes use one
`InspectorPropertyCommand` for all selected entities; numeric physics edits commit on focus loss, Enter or drag release instead of
rebuilding bodies for every typed character. Nonfinite/out-of-range values are rejected before any selected target is changed.
Invalid text remains visible with a field-local message. World synchronization consumes accepted configuration at its existing boundary.
Raw-owned Play clones use the Scene lifetime token and do not enter the edit-scene undo stack.

Motion, mass, gravity scale, sleeping and CCD are exposed. Mass is disabled unless every selected Rigidbody is Dynamic, while its
stored value remains intact. Linear/angular velocities are read-only and refresh without marking the Scene edited; old force,
torque and inertia caches are not authoring controls. Collider exposes shape, center, half extents/radius/cylinder height/axis,
friction, restitution, trigger, layer 0..31 and a decimal u32 mask. Cylinder height is the segment length between cap centers;
no additional size conversion occurs in the Inspector. Shape changes initialize valid dimensions and undo restores the prior
shape and dimensions together. Physics body status/diagnostics come from the Scene's Physics3DSystem.

Persistent physics field transactions record the existing Prefab property names, including vector-wide center/param overrides.
Undo restores both the property value and the prior existence of its matching override without clearing other overrides.
Single/multi selection share native controls and theme styles. CPU Inspector smoke covers transactions, deferred input, range
rejection, read-only runtime state, Prefab override/revert, component add/remove undo and expired raw-Scene access. This mechanical
coverage does not certify native input or either theme's visual presentation; those require separate Editor acceptance evidence.

## Editor collision debug drawing

SceneMgr injects its Physics3DRuntime before LateUpdate, including the first edit frame without a fixed update. After the Transform
and PostAnimation phases, a nonsimulating Scene synchronizes its collision world on the calling thread. Edit-mode Kinematic pose
changes update the native pose without stepping; paused simulation retains its Kinematic target until an advancing fixed step.
Standalone CPU Scenes can follow the same SceneMgr edit-preview path without an Application. Idle scenes still do not simulate.

`Physics3DSystem::ReadBodyDescription` copies the applied body configuration and reads the current World origin pose. It never consumes
pending component edits or rebuilds a body. PickPass uses this readback for selected Collider entities in the Scene camera, on both
RenderGraph and legacy paths. Box half extents, sphere radius, capsule axis and cylinder half height come from the applied configuration;
local center is rotated by the body rotation before translation. Zero-cylinder capsules draw as spheres. Solid outlines are green,
sensor outlines cyan, and missing/rejected bodies show a red diagnostic cross projected from a finite entity origin instead of a normal primitive.
The marker uses the existing screen Gizmo path with its bottom-left origin so the visual mesh cannot occlude the failure indicator.
Center/orientation marks and the origin-to-center segment use the same collision pose.

Debug outlines intentionally show the actual collision pose. During movement this may lead the interpolated render mesh by less than
one fixed step; paused/edit previews align when both poses match. This is a collision-state visualization, not an interpolation oracle.
The existing PickFeature/selection path controls visibility; there is no independent all-body Physics toggle. Selecting multiple entities
shows their respective colliders. Disabling Pick also disables picking. Geometry readback and Gizmo emission occur in the calling-thread
RenderGraph pass loop; ExecuteCommandBuffer hands value commands to the GPU worker, without giving it access to the physics System map.
SDK and Scene lifetime synchronization retain the existing runtime/render retirement contract.

The Inspector Prefab actions use a dedicated row. Apply captures the existing Prefab document through the normal asset snapshot command,
updates it through PrefabSystem::UpdatePrefabDocument, and participates in asset Undo/Redo and Save All. Revert All and Refresh keep
their existing engine paths. Scene tag documents now preserve Prefab-local member identity independently of Scene entity GUIDs;
without that membership, a reloaded instance cannot resolve property overrides. Old missing fields remain empty rather than guessing identity.

Packaged Player enters SceneMgr Play mode after loading its startup scene and before its first tick/camera bind. This ordinary startup
path drives scripts and Physics3D; the opt-in shared delivery runner asserts the mode instead of being its only activator. Player stops
render recording and waits for GPU completion before releasing its own pipeline, then uses normal Application/EngineRuntime shutdown.


## Current creation-failure observation

`Physics3DSystem::ReadCreationFailure(Register&, Entity, Physics3DResult&)` is an owner-thread, read-only observation of a completed failed body-creation/setup attempt. It never synchronizes or creates a World/Body. Success requires the same Register identity, full live Entity handle, no pending deletion or existing Body, and a freshly described configuration matching the saved canonical creation description. Dynamic initial velocity/angular velocity inputs must still match. A miss leaves the output unchanged; an old diagnostic log string is not evidence of a current failure.

The existing System owner retains native World-initialization/CreateBody/initial-velocity failure results. Synchronization prunes changed/removed configurations; success clears the failure. Changed owner/runtime/root binding, Stop and Clear discard it; Clone starts without failures. Repeated unchanged Initialize calls do not erase the last valid observation. This is runtime observation, not serialized component state or a second physics validation implementation.

`physics.inspect` preserves configured/body_created/authored/applied distinctions. A valid configuration not yet synchronized remains `not_ready` without a creation-failure claim. A matching failed native attempt reports `availability:creation_failed` with diagnostic `body_creation_failed` and stable `physics_error` category (for example capacity or sdk). Once configuration changes, the old failure is unavailable until a new attempt; a successful normal synchronization restores available Body state. Public reads never trigger that attempt themselves.


## Character controller and Scene-authored collision configuration

Physics3DWorld owns bounded Jolt CharacterVirtual instances (64 default, at most128), with no inner proxy body. Physics3DSystem consumes
one world-XZ velocity/jump intent per existing fixed step after the body World advances, then writes back the actual character origin.
Missing intent means zero horizontal movement/no jump. Gravity and grounded jump are applied once; a failed/busy body step does not
advance characters. Full Entity, owner/world epoch, slot and generation protect lifetime; characters retire before the native World.
Static platforms are supported here; moving-platform transport, character-pair collision and dynamic pushing remain follow-ups.

CCharacterController3D stores configuration only: capsule radius/cylinder half height, local center, step height, maximum slope, gravity,
maximum speed/jump speed and layer/mask. Transform is the public feet/origin; total capsule height is2*(radius+half height). Active
characters require unit scale/yaw-only rotation and no parent or an identity Scene root, and exclude enabled ordinary3D/2D pose owners.
Disabled metadata may coexist. Numeric validation always applies, including on disabled entities; hierarchy enable gates active ownership.
Scene/Prefab documents carry optional local schema1 configuration/enabled state, never native handles, velocities or contact caches.
Scene/Prefab load, clone, override Refresh/Revert and final transactions validate the actual merged candidate before entity mutation.

Scene owns Physics3DCollisionConfig as exactly32 unique names and32 symmetric u32 masks. Old missing document fields use Layer0..31/all
bits; malformed count/type/name/matrix/version fails before Scene mutation. A changed-only owner-thread setter stages allocation before
swap, queues the existing safe synchronization boundary, and marks edited once; no-op changes nothing. Runtime Lua overrides persist
until a real authored change or new World. A failed A-to-B-to-A transaction before synchronization cancels pending work and retains the
previous runtime override; undo after B was actually applied queues the normal authored restoration.

Changed filters, geometry, teleport and body stepping invalidate contact proof until an actual character update. Numeric pose/velocity
remain readable; grounded/blocked/support/trigger absence require complete current contacts, valid full Entity identities and no
truncation. Lua omits unavailable proof fields rather than returning false. Read paths do not synchronize or advance simulation.
physics3d.character/move_character/teleport_character/character_state use the existing Script binding owner; AHT's normal workspace
index emits these manual binding declarations even when reflected Script headers are cached.

Character support preparation refreshes only solid contacts at initial creation or when support refresh is required. Jolt ExtendedUpdate uses the
full filter and retains actual end sensor contacts, including stationary zero-gravity overlap. Sensor sides must not seed its steep
slope cancellation. Empty support uses engine Entity0; query/hit exclusion sentinels retain their own existing conventions.


Character contact proof becomes stale on every completed body-world step until the explicit character update finishes. This proof flag
is separate from support-refresh-pending: actual geometry/filter edits and teleports request a solid-only support refresh, while ordinary
steps preserve Jolt's completed stair-transition support. Sensor-contaminated native support is refreshed without treating unrelated sensor
contacts as solid stair support. Native full BodyID/sequence ownership is checked before consulting contacts. ExtendedUpdate still produces
all real end contacts and sensors; no extra simulation loop or reader-side synchronization is introduced.

## Revision-locked optional stair-classification provider

The default readonly Jolt 5.6.0 provider remains `e77f175595e64cb44218cc9d9d56fc365ad0e36a`. A separately authorized task-private experiment
uses clean revision `dfcf8237225cd337d3a685dca20da1ec8c93ca27`. `Scripts/cmake/Jolt.cmake` accepts only those exact clean Git revisions,
records the actual revision on the Jolt target and uses a revision-specific build directory for the experiment. Selecting it is an explicit
`AILU_JOLT_SOURCE_DIR` cache input; it does not edit managed presets, the shared SDK or other tasks' providers.

The source patch is `Scripts/cmake/patches/jolt-5.6.0-stair-contact-normal.patch`. It changes the three existing stair qualification,
obstacle-normal collection and forward-direction decisions to use actual opposing steep contact normals and explicitly excludes sensors.
Support/landing normals, step height, geometry, solver count, velocity and acceptance tolerances are unchanged. The original sharp-Box
closest-face surface normal can select its top face for a genuinely steep edge contact and deny stair eligibility; replacing the capsule
wrapper or compensating velocity does not establish a general correction for that classification.

Evidence for the optional provider is revision- and binary-scoped: original allowed/high steps, slope/wall/ceiling, actual Lua yaw plus
fixed yaw variants, nearby/moving/stationary sensors and contact-proof boundaries retain their independent oracles. This is not an upstream
Jolt fix certification or an automatic promotion of the default provider. A consumer choosing the original provider retains its known
sharp-Box stair-classification limitation; the optional task-private validation must not be reported as original-provider PASS.

A Lua Character reference's `is_valid()` proves live Scene/Entity/component ownership, not that the World has synchronized native state.
`character_state` propagates an unavailable observation error rather than silently synchronizing. Ordinary Player initialization can run
script `on_create` during a zero-delta Scene Update before the first fixed Synchronize. Creation-only UI telemetry can use the entity's
existing numeric Transform; it must not label that value grounded/contact proof. Movement and contact predicates still require real native
synchronization/completed updates. A failed `on_create` callback is not automatically retried merely because its instance is already cached.
