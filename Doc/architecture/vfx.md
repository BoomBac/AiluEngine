# VFX (CPU foundation)

## Current scope

VFX contains asset persistence, strict structured authoring, a device-independent CPU simulator, Scene/ECS playback and a dedicated
transparent RenderGraph feature, independent authoring preview sessions, bounded image capture jobs and numerical observation. The human asset editor uses the same canonical authoring commands.
No GPU simulation backend is available. Current acceptance evidence remains in the ExecPlan; source/build/capture/visual gates are distinct.
Implementation entry points are `Engine/{Inc,Src}/Vfx`, `Editor/{Inc,Src}/Assets/VfxAuthoring.*` and
`Editor/{Inc,Src}/Automation/AutomationVfxService.*`. Acceptance evidence and current gate status live in
`Doc/exec-plans/completed/AiluEngine_VFX_ExecPlan/progress.md`.

## Ownership and data flow

The built-in `engine://Vfx/DefaultParticle.alasset` is the default creation template: a looping upward cone of white CPU billboards,
with size and alpha fading over lifetime. `asset.create(kind=vfx)` copies this description when `vfx` is omitted; an explicit body
retains its existing codec defaults. Place Actor exposes `VFX / Particle System`, assigns the built-in asset GUID and explicitly starts
Edit-mode playback through VfxSystem. The component retains ordinary Play on Awake for runtime; manual preview state is not serialized.

`VfxAsset` is an Object containing a `VfxEffectDesc` value. `VfxAssetDocument` uses the existing `.alasset` Header and stores
canonical JSON in `_body`. The codec owns encoding, decoding, numeric constraints and machine-readable schema; the stored JSON and
Automation body map to the same typed description. Runtime instances never parse JSON in the simulation loop.

`VfxInstance` retains a shared immutable description and owns independent emitter clocks, random streams, reserved dense particle arrays
and diagnostics. Persistent emitter/particle arrays use the existing kScene HeapVector allocator; allocated_bytes reports reserved particle payload
only. Private particle age uses double precision. Particles are neither ECS entities nor reflected Objects. Simulation does not require a camera, GraphicsContext or Editor.
Samples are copied on demand; the API exposes no borrowed particle pointers. The mutable particle representation stays private to the CPU simulator.

`VfxAuthoring` validates a complete working copy before creating a command. Create delegates writable path validation, non-overwriting document
persistence and registration to AssetSystem. An existing asset is edited by publishing a fresh VfxAsset snapshot; previous consumers retain their
old Ref. Directly mutating a published VfxAsset is outside the authoring contract.

## Publication, revisions and threading

Authoring and publication run on the main thread. Asset::GetRevision is the editing token; AssetHandle::GetRevision is the published snapshot
token. Reload can advance the snapshot token while retaining the editing revision. Both are required when applying a VFX patch.
`AssetSystem::PublishEditedAsset` verifies ownership, writable project domain, type, fresh object identity and both tokens before replacing a snapshot.
It installs dependencies, marks the asset modified once and returns committed tokens before notifying observers outside the asset DB lock.
Observers may unregister an asset; callers must use cached GUIDs and publication tokens rather than dereferencing borrowed metadata after notification.

A patch is one IEditorCommand. Undo/redo restore descriptions and publish new tokens, rather than restoring an old writable revision. A rejected
operation does not enter history; a failed undo/redo remains on its original stack. Mixed Scene/asset transactions are not supported by M1's
existing Scene-oriented transaction rollback and must not be advertised as atomic.

## CPU simulation semantics

The default fixed step is 1/60 second with bounded per-Advance work, frame delta, prewarm and spawn budgets. Diagnostics distinguish dropped
spawn requests from discarded elapsed time. Pause does not accumulate time; StopEmitting drains live particles; StopAndClear resets state.
Loop restarts only the emitter emission clock and leaves surviving particles alive. Random values depend on effect seed, stable emitter GUID and
spawn serial rather than another emitter's progress or a process-local address.

Existing particles use semi-implicit Euler, exponential drag and SwapRemove death handling. Rate births are distributed at their crossing times,
bursts at their exact event times, and new particles advance only for the remainder of their birth step. Burst intervals are half open; a zero-time
burst triggers once per cycle. Forces are expressed in simulation space. Size and linear HDR color curves multiply birth values when sampled and
never accumulate on a previous frame's result.

Point is the origin, Box samples each axis, Sphere uses uniform direction and cube-root volume radius, Circle is an XZ disk, and Cone uses an XZ
base disk with solid-angle directions around +Y. Agent angles are degrees; runtime rotations are radians. World particles transform birth position
once and apply its linear matrix to velocity direction, then normalize to preserve authored speed; nonuniform scale can turn oblique directions.
Local particles retain local state and transform when sampled. World output size remains authored size; Local output size follows current scale
(width uses max absolute X/Z scale, height uses absolute Y scale). Inputs must be finite affine matrices; no perspective division is performed.

## Automation and dependencies

The production Editor registry exposes `vfx.describe`, `vfx.validate`, `vfx.patch`, `asset.create(kind=vfx)`, `asset.inspect` and existing asset query.
`asset.save` persists a registered project asset at its expected revision and requires DestructiveWrite; patch/create require SafeWrite. Read-only
validation and schema discovery do not modify an asset or undo history. Invalid backends, resource types, unknown fields, budgets and revision
conflicts return structured diagnostics. Billboard, Stretched Billboard, normalized-age Flipbook, Mesh and finite world emitter-trajectory Trail are executable renderer capabilities.

Material, texture and mesh GUIDs are runtime dependencies. The asset handler writes the Header dependencies, copy-on-edit publication updates the runtime
dependency graph, and BuildAssetGraph independently decodes the body to collect references for packaging verification. VFX uses document-compatible
Cook/staging; no new artifact format or RHI API is introduced.

## Extension and removal boundaries

The CPU global wind query (`Scene::GetWindFieldSnapshot` / `EvaluateGlobalWind`) is available to CPU particle consumers, but VFX's `update.wind` module remains unsupported in this phase and is not automatically injected into the CPU simulator.

There is no IVfxSimulator hierarchy, GPU placeholder class, GPU particle pool, new global manager or per-particle scripting. A future backend must
preserve asset/step/output semantics without requiring CPU particle layout or synchronous readback. GPU selection currently returns unsupported_backend.
The feature is registered through existing asset/Automation facilities; removing it requires removing those registrations and deciding how to handle
existing VFX documents and references. It must not silently reinterpret those assets as another type.

## Scene playback boundary

ECS::VfxComponent persists only asset GUID, Play on Awake, optional seed override, configured speed, AutoDestroy (default false) and visibility.
ECS::VfxSystem belongs to one Scene Register and keys runtime state by full Entity identity. Its Engine-owned SystemTypeId is exported;
module-local template counters are not used by clients. Scene cloning creates empty runtime state. Play/Simulate mode boundaries control
automatic playback; ordinary Edit-mode LateUpdate does not auto-play. Explicit control can start an Edit-mode instance.

kPostAnimation runs synchronously on the owner thread after logical transforms. The system resolves current asset versions, advances bounded
fixed-step CPU simulation and publishes an immutable render snapshot list. A View never steps a simulator. Scene shutdown/component removal,
disabling, pending entity destruction and mode exit retire runtime entries through existing Scene/Register boundaries. Asset revision/seed changes
reinitialize at this boundary with the previous explicit playback state; already borrowed packets keep their values and resource owners.

Runtime speed/control changes are ephemeral and do not write asset revisions or persistent component configuration. Persistent configuration still
uses existing Scene commands/undo. AutoDestroy is an explicit opt-in that destroys the entire owning entity after drain completes only in an allowed runtime clone. SceneMgr grants
this permission to PIE clones; Simulate and manual Edit-mode playback retain Finished entities and never auto-delete authored objects. Use dedicated
VFX entities, rather than enabling it on a character that also carries other components. Default scene reserve budget is 262144 particles;
excess instance requests fail with a diagnostic rather than reserving unbounded arrays.

## Drawing boundary

Render::VfxCpuRenderSnapshot owns per-emitter copied world-space output, conservative bounds, stable u64 birth IDs and renderer-index-aligned
Material/Texture version Refs. BuildVfxRenderSnapshot returns a construction value; the owner completes resource binding before publishing it
as Ref<const>. Resource loading belongs to the owner thread. CPU-only Scenes do not require graphics resources. The render worker consumes refs
and never resolves or loads an arbitrary asset GUID.

VfxRenderFeature registers VfxRenderPass at order 485, between transparent meshes and CopyColor. Camera-purpose Scene/Game/Preview/Capture
views use the existing deferred/path-tracing overlay path; probes and the reserved Forward path are excluded. Each view uses one merged,
independent structured buffer upload (64-byte records) plus batch offsets. Existing upload-version and native submission/fence retirement retain
resources; no separate ring or GPU particle pool exists. A per-view cap of one million uploaded instances rejects excess whole renderer batches
and reports the dropped count. Payload bytes do not include physical allocation padding or pool capacity.

Default vfx_particle.hlsl generates six procedural vertices per particle. Alpha, Additive and Premultiplied use separate named shader passes,
with depth writes disabled and the engine's reverse-Z depth-test convention. Private per-draw Material instances prevent writes to shared asset
snapshots. Custom materials must match the VFX named-pass/resource/constant/blend/depth contract; additional unowned buffers are rejected.
Missing, incompatible and pending resources have separate diagnostics, rather than implying a native draw succeeded.

The pass declares color Load and output version, depth attachment, separate opaque device-depth copy for soft fade, pre-exposure and actual
instance/texture reads. Missing depth copy disables soft fade with an explicit diagnostic. Scene depth and particle depth use positive eye-space
distance for both orthographic and perspective views. HDR RGB is pre-exposed once and is not saturated; premultiplication uses final alpha.

Renderer-local sorting uses view depth and stable birth IDs, with emitter representative-depth ordering and full entity/emitter ties. This does
not guarantee globally correct transparency against meshes or overlapping emitters. Stretch uses velocity projected into the view plane, a
one-second factor and a 100-unit extension cap; zero/parallel velocity falls back to an ordinary billboard. Flipbook uses normalized age,
row-major cells from the top left and half-texel inset. The existing pre-TAA policy has no particle motion vectors or reactive mask.


Generic scene.set_property accepts an explicit schema-only any JSON value, then delegates concrete type validation to the existing component
property writer. VFX uses that path for GUID/bool/number configuration with existing permission/revision/undo rules. Runtime controls remain
ephemeral. A nonempty VFX asset GUID must use strict UUID text and resolve to registered VFX metadata; lazy metadata need not be preloaded.

## Independent authoring preview

`EditorApp` owns `AutomationVfxPreviewService` for one project-services lifetime. The service owns a bounded set of `VfxPreview` sessions;
each session owns a separate Scene, effect entity, VfxSystem, Camera and output texture. The preview is never installed as SceneMgr's active
scene or the Editor SceneView camera. Scene::PrepareForRender refreshes its zero-delta render data without changing global cameras.
Preview shutdown precedes project runtime and pipeline destruction, after the existing render/GPU drain.

The Engine VfxSystem preview entry pins an immutable VfxAsset and its existing edit/published revisions. It uses the same CPU simulator,
resource resolution, immutable render snapshot publication and VfxRenderFeature as ordinary Scene playback. Preview controls provide bounded
fixed-step replay and copied samples/observations; they do not expose particle storage or introduce a second simulator. Rendering emitter filters
remove output packets only; all emitters continue simulating. Zero-time bursts are emitted by the common runtime on initial Advance, including zero delta,
with the current world transform, zero particle age and no tick increment. Subsequent advances do not duplicate those births.

RenderPipeline's owned-Scene capture overload retains the separate Scene until graph recording. Its camera/output are snapshots and the generation
predicate rejects obsolete requests. Ordinary Scene captures retain their active-Scene identity check. Preview rendering explicitly requests the
existing Deferred Lit path, fixed exposure and selected AA, with per-view background/exposure policy; normal camera requests keep their defaults.
The background override affects uncovered depth pixels in deferred lighting, preserving the optional ground's real depth for soft particles.

The existing Automation Registry provides write controls separately from read-only status, inspection, samples and capture reads. Asset editing
continues through the shared VfxAuthoring commands. Captures use the existing ImageCaptureService readback/encoding path and return bounded PNG
base64 plus per-frame metadata. Capture transport and image/numerical acceptance remain distinct; exact limits, command schemas and evidence
for the current implementation are recorded in the M3 milestone and validation report.

Preview projection is built only after the declared output dimensions are applied, including SetCamera resize. Its forced Deferred Lit policy resolves
postprocess after the mode override so a user Wireframe mode cannot disable fixed preview exposure. Captures are final postprocess PNGs with opaque
dark/black/light backgrounds; existing ToneMapping does not preserve transparent output.

An edit or published snapshot change marks the pinned session stale. All old-session controls except close are rejected; restart resets time on a
current pinned version. Close/create binds the latest version, while completed old captures retain their original metadata.

EditorApp focus-triggered directory scans dispatch registered, non-subasset VFX .alasset additions/modifications/renames through the Editor-only
RegisterVfxAssetFileReload handler to AssetSystem::MarkAssetForReload. The existing owner-thread queue deduplicates/debounces reloads and uses the
registered asset loader; dirty assets and active edit sessions retain the loader conflict guard. Successful publication stales pinned root or child-closure
Preview sessions; close/create binds the new snapshots. Preview owns no filesystem watcher, public force-reload or GUI asset-write shortcut.
Business Update only queues controls; Preview GPU work remains in the frontend upload owner phase.

Capture status copies the real ImageCaptureService state and requested/completed/in-flight counts. Finalizing can still contain native work in flight.
VfxRenderFeature pending_materials reports shader/texture/buffer readiness rather than a native PSO state; DX12 drawing retains its existing
kMustComplete/EnsureReady compilation contract. No native GPU timing or measured simulation performance is fabricated by observation.


## Native human editor

VfxAssetEditor is registered for VfxAsset; the AssetBrowser Create menu uses the shared blank template. Native module forms edit a canonical local
draft, never a mutable published payload, and use the same codec schema for supported choices and hints. Apply commits through VfxAuthoring's
existing command; typing and curve dragging do not create a revision per mouse event. Save and the generic close prompt dispatch draft-aware
overrides, so invalid/conflicted drafts prevent saving. The generic mutable edit-session clone is disabled for VFX. External edit/published token
changes retain and reject an old draft until explicit Cancel/refresh. Selection does not publish. Owner popups close before rebuilding controls.

Preview rebinding is coalesced. The preview Image update runs at UIRenderer Prepare inside the legal frontend upload phase, before pending capture
jobs are consumed; DockWindow's earlier logical Update only requests work. One application-frame guard prevents multiple UI traversals advancing
simulation twice. VfxEditorTimeline owns only view/zoom/temporary drag state and sends bounded seek or timing-draft callbacks once on release.
The existing VfxPreview runtime, RenderGraph and ImageCaptureService perform simulation/render/capture. Matching-view render diagnostics are copied
for UI display. Captures freeze time, reject unfinished seeks and cancel on asset/camera/seed/filter changes. Closing invalidates generations and
uses existing deferred resource retirement. Scene playback remains separate.

Blank/fountain/fire/smoke/explosion templates come from VfxAuthoring and vfx.describe; each construction regenerates emitter and renderer IDs.
The simulator's existing linear curve/gradient evaluators are shared with display. Discard validates the registered saved document's identity,
body and resources, then publishes it normally. It restores the saved edit token and advances the published snapshot token, without bypassing
the asset loader's dirty/edit-pin reload protection. Undo/Redo still issue new edit/publication tokens.

VfxComponent's Inspector uses the existing Automation adapter/SetPropertyCommand for persistent configuration, with Scene lifetime and full Entity
identity guards. Runtime Play/Pause/Resume/Restart/Drain/Clear use the scene-owned VfxSystem and do not edit shared assets. These implementation
facts do not claim physical-input or complete Light/Dark visual-state acceptance; current evidence is recorded in the M4 plan.

## Mesh output boundary

An emitter may publish multiple outputs from the same completed simulation. Mesh outputs resolve and pin renderer-aligned immutable Mesh snapshots
on the owner thread, alongside Material/Texture versions. Views do not advance simulation. Mesh output uses one indexed instanced draw per renderer,
never a particle Entity, Mesh or Material. The native command path captures VB/IB data versions and retains native owners until submission fences retire;
the RenderGraph declares the mesh vertex-buffer read. Static index-buffer state/version ownership uses the existing indexed-draw path.

Mesh GUID is required, submesh is an explicit zero-based index (default 0), and no inherited mesh material is selected. Mesh bounds follow Mesh's
`overall, submesh0, submesh1, ...` layout; conservative origin-centered radii include off-center pivots, particle size and authored scale for culling.
Particle size maps `(x,y)` to mesh local `(x,y,x)`, then componentwise mesh_scale. Particle Z spin precedes fixed authored XYZ Euler rotation and
world/velocity alignment. Velocity maps local +Y to world velocity; zero velocity retains world axes and the reference axis changes near world Z.
World particle size stays authored; Local output inherits the existing sampled X/Z-max and Y scale policy rather than a complete parent shear.

Mesh uses unlit transparent named passes `vfx_mesh_alpha`, `vfx_mesh_additive`, `vfx_mesh_premul` plus the existing VFX buffer/texture/depth contract.
Empty material GUID selects the built-in VFX shader. Per-draw scale/rotation/alignment are written only to private Material instances. Opaque/lit,
shadow, GBuffer and acceleration-structure participation are outside this output path. Missing/pending Mesh and invalid submesh produce explicit
render diagnostics. Nonmesh outputs reject nondefault Mesh fields, avoiding silent ignored authoring. Existing documents omit these additive fields
and decode to defaults; no reflected particle or asset-document layout change is introduced.

Preview auto-fit includes Mesh submesh geometry, authored scale and particle size. Mesh resource resolution remains in frontend Preview creation; camera setters borrow snapshots.

## Finite Trail boundary

Trail output supports world-space emitter trajectory with cumulative-distance UVs. Each enabled Trail output has a fixed-capacity ring owned by its
VfxInstance emitter state. Tick0 seeds its starting point; later samples require changed position plus both time/distance thresholds at simulation ticks.
Pause freezes sampling/expiration, StopEmitting forbids new points and drains existing points, StopAndClear clears points while retaining reusable
capacity, and natural completion waits for both particles and Trail points. Teleport or inactive emission gaps start a disconnected segment.
Local/per-particle Trail modes are explicitly unsupported. Width curve uses normalized retained arc length; color gradient uses normalized point age.

Trail capacity is validated per output/effect and reserved against a separate Scene point budget. Point count/reserved capacity/bytes/ring overwrites
are separate diagnostics from particle payload. Components, entity/Scene removal and System Reset release reservations; StopClear retains owned capacity.
Runtime copying returns values; a render packet owns renderer-aligned centerlines and no ring pointers. View extraction creates camera-facing geometry
using a FrameAllocator, then copies streams/indices into View-owned dynamic VB/IB versions. Views never sample or advance Trail state. Degenerate
segments use stable fallback directions, Teleport breaks omit connecting indices, and invalid/overflowing geometry is rejected with diagnostics.
No dummy instance buffer is allocated for Trail-only draws. Native draw snapshots/fences retain exact geometry; graph vertex-buffer reads are explicit.

Independent Preview supports a bounded create-time world emitter_velocity. VfxSystem StepPreview evaluates position from simulation time at every tick,
so seeking and playback consume the same motion inputs. GUI motion controls restart/rebind through the queued frontend path; Agent preview creation
uses the same settings. Preview motion does not mutate assets or the active Scene. Auto-fit includes motion bounds and Trail width. GPU resource
creation/advancement remains in the UIRenderer frontend owner phase; ordinary business Update only queues work.

## Typed public parameters and script ownership

VfxEffectDesc owns up to 64 typed public parameter declarations (stable GUID/name/default/component range/unit/tooltip) and up to 256 explicit
emitter-target bindings. Codec rejects duplicate emitter-target assignments, missing emitters, incompatible target types, nonfinite/out-of-range
values and invalid color alpha. Missing parameters in old documents defaults to an empty list. Parameter definitions use the existing VFX JSON
codec/handler, not reflection-generated component serialization.

VfxInstance resolves bindings to parameter/emitter indices once and owns bounded active/pending slots. Set/Clear validates then queues; initial
zero-time births and actual fixed simulation steps commit. Paused/stopped/sub-step updates keep pending values. StopClear/Restart retains this
instance's overrides; asset revision/rebinding creates fresh defaults. Overrides are ephemeral, absent from Scene/Prefab persistent configuration.
Rate multiplier affects continuous births, emission_enabled suppresses births/Trail sampling while clocks advance (no missed-event replay),
birth velocity is added in emitter-local coordinates before the birth direction transform (preserving velocity magnitude as for authored speed), acceleration applies in simulation space during update, and size/color/RGB intensity affect output samples.
Trail copies receive equivalent width/gradient modifiers. Render consumers neither resolve strings per particle nor write shared Materials.
Renderer intensity is the existing VFX output color RGB multiplier; arbitrary custom shader-constant paths are not exposed by this binding set.

Lua ScriptVfx is a reflected facade with a weak Scene lifetime identity, full Entity and captured owner thread. It rejects expired, pending-delete,
cross-active-Scene and wrong-thread targets before mutation. ScriptEntity.get_vfx and Scene.spawn_vfx use this facade and ordinary Scene entities;
the typed VfxAsset factory participates in shared ScriptDeclarations/ScriptAsset Header/build closure. One-shot spawning is restricted to Play/runtime
Scenes and uses existing VfxComponent auto_destroy ownership. No script-facing particle containers or new global object manager is introduced.

Preview parameters use the same evaluator. GUI callbacks enqueue requests consumed by frontend upload; asset default edits remain canonical
Authoring commands. Parameter setters and playback controls share one bounded FIFO; initial creation applies only leading setters before zero-time births.
Asset rebind clears old overrides unless new setters are explicitly queued. Agent controls report active/pending values and explicit ephemeral scope. Replay/seek retains current overrides, not a history
of parameter changes. Autofit updates after commit, so pending size changes preserve paused output. GPU creation/advancement and fenced resources
keep their existing frontend/render owners.

Preview camera position and target inputs are relative to the initial emitter origin: both creation and SetCamera add the configured initial
emitter_position. Capture metadata reports the resulting world camera coordinates. A fixed camera does not follow subsequent emitter_velocity
motion; auto-fit can choose a different camera position from the estimated effect bounds.

## Child events and composition ownership

VfxEffectDesc contains at most64 child-asset event bindings with stable GUIDs. Birth/death/emitter-complete bind a local emitter; effect-complete and
explicit gameplay events have global scope. A shared VfxDependencies helper supplies typed OptionalRuntime references to Authoring, AssetHandler,
worker-safe document reference extraction and independent BuildAssetGraph/package validation. Candidate-root closure checks reject self/cycles and
bound depth4/nodes256/edges1024. Editing a child does not promise every historical ancestor stays within depth; root playback validates its own closure.
Old documents omit events and keep an empty list. No reflected component/particle serialization or generated-code contract is replaced.

VfxInstance resolves subscribed bindings to numeric indices. Bounded records contain exact node-local event time, world position, particle serial and
binding index; particle loops do not copy asset GUIDs/strings or load assets. Birth is captured before remainder integration; finite natural death uses
terminal position. Node completion waits for its own particles and Trail points, occurs once per play, and does not wait for descendants. Explicit
StopEmit cancels pending automatic events and suppresses new ones. Prewarm uses the same initial boundary as ordinary playback.

Each Scene VfxSystem RuntimeEntry owns its root and a flat child list. Exact immutable VfxAsset snapshots retain their versions; explicit consumer
AssetResidencyPin values keep the root and child closure registered as demand. Acquisition stages the complete closure before committing owner pins.
No child ECS entities or cross-node particle pointers are created. Next-step dispatch is stable and bounded: root64 live children, depth4, step256 event
admissions, pending512, plus Scene particle/Trail reserve limits. Rejected requests retain deterministic source identities and report explicit reasons.
Child seeds derive from parent/asset seed and stable event/particle identities. Child parameter defaults are independent of root overrides.
Child placement uses the event world translation with identity linear transform; parent scale, rotation and velocity are not implicitly inherited.

The composition clock advances while a finished root still owns children or queued events. Pause freezes every node and queue; Play on a paused
composition resumes without replaying the root. StopEmit closes dispatch and drains; StopClear, explicit Restart, component removal, disable, revision
rebind, Scene destruction and Reset release child ownership through the existing System lifecycle. AutoDestroy waits for the complete composition.
Runtime inspection distinguishes aggregate composition counters, root state and per-child state. Default sampling remains root-only; a bounded
instance_serial selector samples an existing child without returning internal memory. Root source-emitter filters propagate to descendants; global
completion/gameplay descendants remain visible. Render snapshots identify each node independently, retain node-local elapsed for Trail, and never step. Mesh/Billboard animation uses particle normalized age; no effect-time shader constant is exposed.

Preview owns the same independent Scene/System. Whole-graph pins remain fixed for backward seek/replay; explicit close/create binds current revisions.
A bounded gameplay trigger plan records next composition ticks and requeues those events during backward replay. Explicit Restart/Stop clears the plan.
GUI trigger/stop actions enqueue frontend work; no business callback allocates GPU resources or advances simulation. Lua Trigger uses the existing
Scene lifetime/thread/full Entity guards and only queues a stable gameplay event ID. GPU packet owners, per-View geometry and native fence retention
remain in the established renderer paths; no GPU simulation or new resource-retirement mechanism is introduced.

## Public patch discovery and effect seed

Shared VfxAuthoring::DescribePatchOperations provides the operation grammar returned by vfx.describe (patch_operations/patch_usage).
set_effect_seed changes only the existing canonical unsigned64 seed on the same asset; it retains integer precision,双revision guards,
final normalization/graph validation,one atomic CommandManager command,Undo/Redo and explicit Save. Unsupported values/extra fields reject atomically.
GUI full-draft commits and this narrow Agent operation use the same immutable publication path. This adds no reflected field or asset format.

Source-free package verification checks each explicit nonempty VFX renderer Material/Texture/Mesh reference against the manifest's available
asset/subasset types,using the existing compatibility resolver. Empty default references remain legal; child closure/cycle validation is separate.
OptionalRuntime classification is unchanged; a declared renderer reference cannot silently disappear or resolve to an incompatible packaged type.

## Opt-in Player CPU observation

The existing PlayerRunProbe can journal bounded native VFX summaries only when the host explicitly enables the probe. Player owns its subscriptions
and output stream; the after-update hook reads completed CPU state after Scene destruction/flush and unsubscribes before teardown. It uses existing
VfxSystem::Inspect and Registry FindHandle/QueryResidency without loading, pinning, stepping, publishing or querying GPU resources. No Lua particle API
or Engine-to-Player dependency is introduced. Root/child ownership, root active/pending typed parameters, logical Scene reservations and global residency
counts for observed root/spawned-child GUIDs are distinct observations; they do not prove physical GPU/allocator release.

Version1 output limits are16roots,128returned children,128root parameter slots,256observed asset GUIDs and16384records/64MiB plus at most one
truncation marker. Empty state uses a one-second heartbeat; all truncation/availability is explicit. A probe-local Scene epoch uses a weak lifetime
identity; no cross-frame asset/Scene strong reference is retained. Within-frame births/deaths and unspawned dependency closure are not fully observed.
Component destruction can precede the next VfxSystem reconciliation; require a later reservation/residency sample before claiming logical release.

## Weather-driven snow world-cell consumer

Scene preparation passes all active camera positions (including capture jobs) to the GPU VFX runtime. The runtime uses stable world lattice IDs, scene clock, and authoritative accumulated wind phase, groups nearby views into at most four scene domains, and prepares retained domain resources once. Each camera draws that domain with independent fade; no per-camera simulation or particle-state duplication for nearby views. GPU hash density and position-level vertical exposure reject candidates and preserve cell identity. The dedicated snowflake texture uses premultiplied, soft alpha; no sort or additive emission. A cached R32F world-Y exposure field is supplied by Weather, not a persistent VFX collision or accumulation system. See weather.md for limitations.
