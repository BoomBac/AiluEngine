# S2-M1 authoring API (implementation candidate; public integration pending)

## Scope / ownership

The DTOs in `Animation/AnimationAuthoring.h` are temporary native authoring values, not a persistent asset format.
Builders return complete existing AnimationClip/AnimationControllerAsset/BlendSpaceAsset objects only after validation succeeds.
All operations run on their owning thread; ResourceMgr/Editor entry points require Main. Assets, AnimationInstance runtime state and preview clones are separate.
Existing controller evaluator, Any State ordering, Clip artifact and asset handlers remain authoritative.

Public asset.create routing and production service registration await S2-IR-001; no method below is advertised as live before that approval.

## Creation

Use existing `asset.create` with `kind`, legal `asset_path=project://...alasset`, and `animation` body. No Header, GUID, private index or runtime data input.
Creation uses ResourceMgr::CreateAndSaveAsset after candidate validation; it retains existing duplicate-content/GUID and failure rollback behavior.

Sprite Clip body (FPS is the single primary timing input):

```json
{"sprites":["<sprite-guid-or-uri>","<sprite-guid-or-uri>","<sprite-guid-or-uri>"],"fps":3,
 "events":[{"time":0.33333334,"name":"Footstep","kind":"cosmetic"}]}
```

Frames start at `i / fps` seconds; duration is `frame_count / fps`, including the last frame's display interval.
Loop is authored on Controller state; direct Clip playback retains existing Clip default looping. Events use seconds in `[0,duration]`.
Existing event collection uses `(previous,current]`, including zero on loop wrap; zero-time events do not emit on an unchanged initial sample.
Names hash through AnimationEventNameHash; persisted inspection returns stable u32 event_id. Exactly one of `name`/`event_id` is accepted per event.
Imported skeleton Clips are inspected/validated/referenced with existing SkeletonAsset GUID; M1 does not synthesize skeleton keys.

Controller body:

```json
{"parameters":[{"name":"Speed","type":"float"},{"name":"Attack","type":"trigger"}],"entry":"Idle",
 "states":[{"name":"Idle","motion":{"kind":"clip","asset":"<clip>"},"loop":true,"speed":1},
           {"name":"Run","motion":{"kind":"blend_space","asset":"<blend>","parameter":"Speed"}},
           {"name":"Attack","motion":{"kind":"clip","asset":"<attack>"},"loop":false}],
 "transitions":[{"from":"Idle","to":"Run","conditions":[{"parameter":"Speed","op":"greater","value":0.1}],"duration":0.15},
                {"from":"","to":"Attack","conditions":[{"parameter":"Attack","op":"triggered"}],"duration":0.1},
                {"from":"Attack","to":"Idle","has_exit_time":true,"exit_time":1,"duration":0.1}]}
```

**Empty `from` denotes Any State**. Literal `any` is not reserved and may be a real state name. All other state/parameter references are exact unique names.
This avoids a sentinel string colliding with a legal authored state. Any State runs before ordinary transitions; each source list retains input order.
Exit time is normalized state-time/current-motion-duration (not seconds, not necessarily clamped to one), following the existing evaluator.
Transition duration is seconds; speed is finite positive. Numeric operators: equal/not_equal/greater/greater_equal/less/less_equal.
Bool supports equal/not_equal; trigger supports triggered with no value. No parameter default values are added to the persistent format.
A BlendSpace motion explicitly names float parameter and (2D only) parameter_y. Repeated/unknown names, hash collisions and u16 invalid-index overflow reject.

BlendSpace body:

```json
{"dimensions":1,"x_range":[0,1],"samples":[{"position":[0,0],"clip":"<idle>"},{"position":[1,0],"clip":"<run>"}]}
```

2D additionally requires y_range. One-dimensional sample y must be zero. Samples resolve to existing Clips with finite positive duration and compatible track kind/skeleton.
Exact duplicate positions reject. One-dimensional runtime uses sorted linear interpolation; 2D uses at most four nearest inverse-distance samples.
Two-point 2D degeneracy is a warning, since the existing evaluator supports it; this API does not invent triangulation.

## Inspection / validation

`animation.inspect` / `animation.validate`: exactly one registered asset_guid or asset_path. Read-only, no Scene advancement or asset save.
Response: schema_version=1, source=authored, GUID/path, integer revision and snapshot_revision, dirty, kind, valid and diagnostics.
Valid controllers/BlendSpaces/Sprite Clips expose a name/reference-based animation body. Skeleton Clips expose skeleton GUID, duration, track count and events.
Diagnostics have code/severity/message/target/property_path. Structural reachability is a warning only; it does not prove condition satisfiability.

## Patch

`animation.patch` is destructive-write/Edit. Required: asset identity, exact expected_revision and expected_snapshot_revision from inspection, 1..256 operations.
Stale edit or published revision rejects. A dirty editor asset rejects. All operations build a fresh candidate; any failure leaves the asset untouched.
On success it uses existing PublishEditedAsset and returns the new dirty revision. **Call existing asset.save with that revision to persist**.
No Undo claim is made for this endpoint. Shared publication/editor lifecycle support must be approved via S2-IR-002 before production registration.

Controller operations:

- rename_state / rename_parameter: name, replacement; preserve entry/endpoints/conditions/axis names and node order.
- remove_state / remove_parameter: name; reject referenced names. Explicitly disconnect first; final candidate remaps private indices once.
- add_state / add_parameter / add_transition: state / parameter / transition object using creation schema.
- replace_motion: state, motion. set_state: name plus speed and/or loop. set_entry: name.
- remove_transition: from, to. update_transition: from, to, transition replacement (including conditions). Multiple matching endpoints reject as ambiguous.

Sprite Clip: set_fps (fps), replace_frame (frame ordinal, sprite), set_events (events). Frame ordinal is an authored sequence position, not a runtime index.
Changing FPS preserves event seconds; newly out-of-range events reject instead of silently retiming them.
Skeleton Clip M1 patch only supports set_events, preserving tracks/skeleton/root motion/preview metadata.
BlendSpace: add_sample (sample), remove_sample (position), replace_sample (position, sample).

Caller-owned AutomationValue containers are deep-copied before working-copy mutation. No borrowed ECS/UI values escape.
GUID and unrelated content/order stay unchanged. Runtime source snapshots are refreshed on the **next Play-session clone**;
M1 does not promise live same-GUID Controller/BlendSpace hot reload.

## Animator binding

Domain Register installs the Animator descriptor only if no existing descriptor owns it. Fields: _controller, _clip, _speed, _play_on_awake.
Reference writers resolve GUID/URI, verify real type and validate content; empty GUID clears. Existing controller-over-direct-clip precedence remains.
Use existing scene.add_component / scene.set_property or editor transactions so Scene revisions/Undo remain owned by the existing write service.
Existing serializers/Prefab instantiate/Clone already preserve authored fields and reset runtime instance/start state.
Per-field Prefab override/revert and richer root-motion descriptor coverage remain unverified and must not be inferred from basic binding.

## Validation status

Native source and fixture are implemented; shared service registration/CMake target/preview dependency/editor notification requests remain PROPOSED.
Consult progress.md for actual build/test receipts. No API, Editor behavior, Cook closure or milestone PASS is claimed by this document alone.

## Additional M1 regression preparation (not executed)

AnimationAutomationSmoke now independently reads a newly saved Clip header and full document after two handler saves:
PreviewMesh is kBuild, three distinct Sprite GUIDs remain kRuntime, persistent GUID/PreviewMesh/frame identity and dependency cardinality stay stable.
The fixture's preview mesh is registered SkeletonMesh metadata solely for dependency classification; it is not rendering or Cook evidence.

AnimationEditorLifecycleSmoke supplies a joined owner-thread Run(EditorApp &, fresh_output, expected_project) function for Integration's existing real Editor harness.
It strictly matches the actual project to the explicit expected_project supplied by the trusted runner and uses that app's production Automation registry, three actual native editors, and guarded test-friend access to their existing cached pointers.
An independent AssetEditor Probe counts base notifications. Cached-pointer/content/Controller working-copy checks and Probe counts are separate oracles;
no production listener counters or fake UI state are introduced. Same-asset Open is idempotent; dirty working copies survive Open and reject external patch.
The fixture covers clean publication, native Save, explicit reload exactly once, Close/Open, failed Open, destruction, post-close publication,
and a copied notification invalidated by an earlier fixture-owned callback. No frame advancement, capture, native input or visual acceptance is claimed.

The three Debug-only friend declarations contain no runtime data or generated-code edits. BlendSpaceAssetEditor.h test access was explicitly approved
by Integration document commit 3bcdbd27dae13af4d3cb821b34fa63969afe35e3; this is not a shared implementation commit.
All new fixture code remains NOT_RUN pending the approved shared source/harness SHA. No new build was launched for this preparation.
CPU smoke argument forms (invoke each executable through the current task's wrapper Cpu action):

```text
AnimationAuthoringSmoke <fresh-run> [--expected-tests <current-task-manifest.tests>]
AnimationAutomationSmoke <fresh-run> [--expected-tests <current-task-manifest.tests>]
AnimationAutomationSmoke --reload <existing-run> --expected-tests <same-task-manifest.tests>
```

The default remains native-animation for existing S2 calls. Integration supplies its own explicit expected root; no outputs are written into S2's task.
Each run is canonically confined to its selected standard suite task-root and outside that task's project source tree. The Automation parent always forwards
its validated root to the reload child; it never falls back to native-animation in the child of an Integration run.
Event kind persistence repair: EAnimationEventKind uses the existing normal reflected enum string serialization (kGameplay / kCosmetic), preserving u8 0/1
and the binary Clip artifact layout. A historical _kind:{} already lost its original value; Integration's document-local decoder retains Cosmetic for that exact
legacy empty object and for missing default fields, while rejecting malformed nonempty objects/unknown strings/wrong types. It does not reconstruct Gameplay.
The adapter loads a cold registered asset using its actual registered type/handler; parent in-memory inspection is not new-process acceptance.
Original failed roundtrip and independent child oracles remain required; repair codegen alone is not a runtime PASS.

## Patch preservation and event priority contract

Clip patch candidates start from the existing Clip copy. `replace_frame` changes only the selected Sprite GUID; `set_events` changes only events.
Both retain nonuniform Sprite times, duration/range, frame metadata, loop, Skeleton/Preview identities and RootMotion metadata.
Only explicit `set_fps` retimes Sprite frames to index/FPS, duration=count/FPS, frame duration=1/FPS and start/end=0/duration; event seconds stay unchanged.
Invalid final timing/reference data rejects the whole candidate without publication.

Events use ascending seconds with stable input order for equal times. The same policy applies to creation, public Sprite/Skeleton event patches,
normal document loading and artifact reconstruction. Event IDs and both Gameplay/Cosmetic kinds remain unchanged by ordering.
Controller descriptions preserve actual ordered source-state and Any State links; storage-array order is not transition priority.
Reading/editing/rebuilding retains canonical cross-source interleaving while preserving each source's runtime winner ordering.

These preservation/priority regressions and the real FBX-derived 3D query/bind/cold fixture are source-prepared, NOT_RUN until the next coordinated batch.
They add no import/trim public operation, new asset format or alternate animation evaluator.


Equal-X BlendSpace samples retain input order. This is observable priority for the existing stable distance sort and four-nearest limit;
patch/rebuild and normal/legacy document loading must not silently change that order. S2-IR-008 supplies the shared handler load counterpart.
