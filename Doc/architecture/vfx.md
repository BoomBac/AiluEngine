# VFX (CPU foundation)

## Current scope

VFX contains asset persistence, strict structured authoring, a device-independent CPU simulator, Scene/ECS playback and a dedicated
transparent RenderGraph feature, independent authoring preview sessions, bounded image capture jobs and numerical observation. A human asset editor belongs to a later milestone.
No GPU simulation backend is available. Current acceptance evidence remains in the ExecPlan; source/build/capture/visual gates are distinct.
Implementation entry points are `Engine/{Inc,Src}/Vfx`, `Editor/{Inc,Src}/Assets/VfxAuthoring.*` and
`Editor/{Inc,Src}/Automation/AutomationVfxService.*`. Acceptance evidence and current gate status live in
`Doc/exec-plans/active/AiluEngine_VFX_ExecPlan/progress.md`.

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
conflicts return structured diagnostics. Billboard, Stretched Billboard and normalized-age Flipbook are executable renderer capabilities; Mesh/Trail remain reserved.

Material and texture GUIDs are runtime dependencies. The asset handler writes the Header dependencies, copy-on-edit publication updates the runtime
dependency graph, and BuildAssetGraph independently decodes the body to collect references for packaging verification. VFX uses document-compatible
Cook/staging; no new artifact format or RHI API is introduced.

## Extension and removal boundaries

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
current pinned version. Close/create binds the latest version, while completed old captures retain their original metadata. Existing explicit asset.reimport
uses the ordinary AssetSystem reload/publish route; independent previews do not add a document file watcher.

Capture status copies the real ImageCaptureService state and requested/completed/in-flight counts. Finalizing can still contain native work in flight.
VfxRenderFeature pending_materials reports shader/texture/buffer readiness rather than a native PSO state; DX12 drawing retains its existing
kMustComplete/EnsureReady compilation contract. No native GPU timing or measured simulation performance is fabricated by observation.
