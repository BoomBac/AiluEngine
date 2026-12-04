# S1-M1 · Source audit and current delivery boundary

Audit baseline: 8d2c21e76ddc79e884db0fac4dba8d3e88bbd0e2. This is M1 evidence, not a replacement ExecPlan or gate acceptance.

## Ownership / lifetime / threading / data flow

- EngineRuntime owns Physics3DRuntime; the runtime owns Jolt registration/hooks/scratch. Scene owns Physics3DSystem, which owns one World and full Entity-generation body mappings.
- Physics synchronization and all ECS authoring are owner-thread operations. Step joins SDK jobs before pose/velocity writeback and contact dispatch. No worker touches ECS/Editor here.
- Collider + Transform is a Static candidate; Rigidbody is optional. Disabled entity/Transform/Collider or an existing disabled Rigidbody removes the body. No fit method enables components.
- Full persistent entity GUIDs resolve through the current Scene. Native configuration uses full Entity identity; external calls never expose SDK handles or raw pointers.
- Authoring value copies → native Describe (read-only) → normal EditorCommandManager transaction → next ordinary Scene synchronization → actual body.
  Preview allocates no World, creates no body, pushes no Undo and does not change Scene/assets. SDK body/inertia/capacity creation can still fail later; preview is not a creation guarantee.
- No new owner, singleton, general framework, solver, thread, asset format, persistent field, Lua API or generated file was introduced.

## Authored component contract

| Stable type | Persisted/default authored fields | Runtime/compatibility |
| --- | --- | --- |
| Ailu.ECS.CRigidBody | mass=1 kg; motion=kDynamic; gravity_scale=1; allow_sleeping=true; continuous=false | velocities, forces, torque and legacy inertia are not persisted/editable by the new descriptor; scene damping stays native 0.05 |
| Ailu.ECS.CCollider | type=kBox; center=(0,0,0); param=(0.5,0.5,0.5); trigger=false; friction=.5; restitution=0; layer=0; mask=0xffffffff | box param=half extents; sphere x=radius; capsule x=radius/y=cylinder full segment length/z=axis 0/1/2 |
| Ailu.ECS.RigidBody2DComponent | type=kDynamic; gravity=1; linear/angular damping=0; fixed_rotation=false; continuous=false; allow_sleep=true | existing descriptor/reflection/Box2D API retained |
| Ailu.ECS.Collider2DComponent | preset=kDefault; existing collision profile; empty shapes vector | shapes retain box/circle/capsule/polygon/chain, local center/rotation/size/radius/height, trigger/density/friction/restitution/layer |

3D distances use metres, time seconds and mass kilograms. Authored dimensions/center remain local. Finite positive scale is applied once by the Scene bridge.
Box scales independently, sphere uses the maximum scale, capsule retains existing radial-maximum/total-height round-cap rules. Nonidentity parents remain unsupported.
CCD remains Dynamic-solid-only. Layer/mask filtering is existing runtime behavior, not newly implemented M3 configuration.
2D fields, existing event normal(vec2), schema, scripting and runtime execution are unchanged.

## Serialization / clone / persistence

ScenePhysics3D.cpp schema-1 captures existing authored fields. Schema-0 legacy trigger migrates to solid as before; schema-1 preserves sensors. No automatic asset rewrite.
SceneCollider/RigidBody document ApplyTo validates copies before assigning; old data and Prefab/Clone contracts remain intact. Existing serialization smoke covers documents,
Scene save/reload, legacy response, Prefab overrides/local identity, clones and invalid atomic load (7 groups PASS). New descriptors do not serialize runtime payload.

## Implemented native code

- Physics3DWorld::ValidateDescription extracts the existing numerical creation checks, reused by CreateBody and authoring. Shape creation/inertia checks remain in the SDK creation path.
- Physics3DAuthoring::Describe is the actual Scene configuration path, including candidate overrides and stable structured diagnostics. Failed calls do not publish partial output.
- FitCollider uses real local min/max: centered Box; half-diagonal Sphere; conservative Capsule whose segment spans the full axial bounds and radius spans transverse corners.
  Flat geometry clamps a dimension to the native minimum; empty/inverted/nonfinite/oversized bounds are rejected without changing the caller's Collider.
- Physics3DSceneSmoke authoring independently checks local corner containment, expected applied dimensions/center against actual native bodies, preview side effects,
  shape/axis/padding/bounds errors, disabled/conflicting/parent/scale diagnostics and final Static+zero-mass validation.

## Implemented adapter, pending shared integration

AutomationPhysicsService compiles and links in Editor through existing globs but is not registered by the shared owner yet. New method availability is **not** claimed.
Its own methods strictly validate GUID arrays/fields/types/numeric values; cap selectors at 128; accept explicit motion intent; preserve material/layer data;
require Scene GUID + revision for apply; skip existing Collider by default; reuse normal Undo transactions; return no applicable partial transaction for an invalid batch.
M1 inspect separates authored/configured/body-created/availability/applied and copies the real applied body configuration when present, without synchronizing or reading stale log strings as status.
The final-state validation helpers are ready for the shared command owner. Generic property/transaction correctness remains blocked on S1-IR-002; do not register the descriptors alone.

## Remaining acceptance

S1-IR-001/002/003 need Integration approval and an explicit shared commit/glue provenance. The new domain Automation fixture source is not compiled or run yet;
M1 real public Automation scene creation, save/reload/Inspector checks, fit transaction/Undo/Redo/permission/rollback acceptance and visual evidence are pending.
Native CPU and Debug PASS do not satisfy these gates. No M2 snapshot/event/query or M3 controller implementation has begun.
