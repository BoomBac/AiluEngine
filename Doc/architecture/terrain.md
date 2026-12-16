# Terrain

## Purpose and boundaries

Terrain separates immutable CPU assets and scene configuration from renderer-owned raster resources and physics-owned static collision.
This document describes the implemented source contract. Compilation, native checks, image analysis and stage acceptance are separate evidence in
`Doc/exec-plans/active/AiluEngine_Terrain_ExecPlan/progress.md`; the presence of the M2 paths below does not establish their runtime acceptance.
Terrain authoring uses the pure CPU operations, Editor sessions and registry tools below. M5 adds bounded mask/spline/scatter authoring below. GPU patch selection remains a separate, unimplemented performance milestone.

## Canonical data and ownership

`TerrainAsset` owns one continuous float32 height field, cell-centered RGBA UNorm8 weights and one to four stable-GUID material layers.
`SetData` validates and seals a new object once. Editing builds new `TerrainData` and a new object; published objects cannot be overwritten or reinitialized.
Registry publication and exact snapshot lifetimes follow the existing asset system. Terrain does not add another current cache.

Local coordinates use XZ meters, Y up, and the minimum XZ corner as origin. Resolution axes are independently 129/257/513/1025/2049.
Height sample `(x,z)` uses `z * width + x`. Logical tiles have 128 cells and share source samples. Height edits affect cells on both sides of a sample;
weight coordinates already describe cells. Authoritative arrays are bounded to 128 MiB before allocation. Heights are finite and within ±10000 meters.

Layer textures are typed GUID references. Empty channels select default material inputs. Nonempty references must identify runtime Texture2D metadata.
These OnDemand references remain in build closure without causing CPU-only terrain loading to hydrate graphics resources. CPU snapshots own no RHI/Jolt objects.
`ICpuPayloadProvider` counts owned arrays and external metadata strings; it does not report process RAM or future GPU/physics allocations.

## Query and instance contract

`TerrainQuery` has no Scene, Editor, Jolt or RHI dependency. Queries consume validated data and check layout/local inputs without rescanning the whole source.
The full-resolution diagonal is h00–h11: triangles p00/p01/p11 and p00/p11/p10. Height and geometric normal use piecewise triangle interpolation.
Weights use cell centers and linear clamp; equal dominant weights choose the lowest active layer index. Region statistics state their lattice sample step.
Raycasts normalize direction, report distance in meters and traverse cells with bounded 2D DDA instead of scanning every triangle.

`ECS::TerrainComponent` has stable name `Ailu.ECS.TerrainComponent`, holding `AssetRef<TerrainAsset>` and instance options.
`TerrainInstanceQuery` runs at an owner/stable point. It checks full Entity identity and scene, walks every parent local transform and requires finite translation,
identity rotation and unit scale. Invalid transforms cannot cancel into an accepted world transform. Results distinguish disabled, missing, invalid transform,
invalid entity and out-of-bounds states. Instances do not own duplicate editable heights or runtime derived resources.

Scene/Prefab documents persist asset GUID and options through the common EntitySerializer. Missing terrain fields preserve old scene compatibility.
Entity duplication and Play deep clones copy identity demand with independent entity/scene identities. No terrain system or global instance map is introduced.

## Durable payload and loading

`TerrainAssetDocument` carries versioned metadata, layer dependencies, optional import provenance and native `.alterrain` payload identity.
Encoding uses explicit little-endian fields, section lengths/counts and hash checks; it never dumps C++ object layout.
Worker Prepare validates metadata, mount containment, expected byte length and hash before decode. Owner Load checks typed texture metadata and constructs the sealed object.

Saving produces a content-addressed immutable sidecar through AssetEditor, then commits the manifest through the existing file transaction.
An existing sidecar must have identical bytes and is never overwritten; old sidecars remain after publication or save failure. This is not cross-asset atomicity.
Raw imports support little-endian R16 UNorm and float32, row zero at minimum Z, without implicit gamma conversion or vertical flip. Source/options are provenance only.
BuildAssetGraph includes native payload and layer closure; strict package verification checks typed texture dependencies. Baked runtime loading needs no source image/DDC.

## CPU patch selection and raster ownership

`TerrainLod` builds a forest of square source-cell nodes covering independent-axis resolutions without extending outside the source. Each node describes
a shared logical 16-cell grid, source-cell origin and stride `1 << lod`. Bounds inspect every covered source sample, including boundaries and interior peaks.
Geometric error compares source samples with the node's coarse h00-h11 triangles and conservatively includes child error. The renderer caches this work
for an exact TerrainAsset object/revision; view selection does not rescan heights or rebuild the static hierarchy.

Perspective selection projects geometric error using conservative camera-to-node-AABB distance; orthographic selection uses that view's projection scale.
Selection first covers the whole terrain, refines adjacent LOD differences to at most one, freezes coarse-neighbor edge bits and then performs frustum culling.
Left/right/top/bottom bits are 1/2/4/8 and mean -X/+X/-Z/+Z. Along a stitched fine edge, only odd grid vertices replace their height with the average of
the adjacent canonical coarse-edge endpoints; integer source XZ and corners stay fixed. This rule is shared by CPU vertex queries and all raster passes.
Capacity errors reject the new result without silently dropping patches. Fixed LOD is an explicit diagnostic override;
projected error is the production default.

`SceneRenderPreparation` extracts full Entity plus Scene ObjectId, exact CPU snapshot, translated bounds, revision, previous translation and instance epoch.
It retains the asset in the frame resource. `TerrainRenderer`, registered as a native RenderFeature, owns exact-version height/weight uploads, layer demands,
static LOD data and per-view patch buffers/materials. R32_FLOAT heights and RGBA8_UNORM weights upload on source changes, not each view/frame.
Published terrain change sets carry the exact old/new snapshot revisions, baked content hashes and changed channel blocks. The renderer reuses its current
texture generation only when the source revision/hash and layout match, metadata is compatible, and all earlier admitted frame producers are sealed. Missing,
discontinuous or unsupported changes create a separate full generation. Eligible height/weight blocks use the narrow `Texture2D::UpdateRegion` path;
mask-only and recipe-only changes do not copy terrain textures. The DX12 upload uses aligned staging and retains it through the actual command-buffer fence.
The API intentionally supports only single-mip uncompressed non-array 2D textures; other uploads continue through the existing full-resource path.
The native Terrain shader is loaded only while preparing a valid required Terrain instance; constructing a Renderer for a non-terrain package does not demand it.
A requested version is usable only after native texture readiness; an older complete version may remain visible with an explicit stale status
while replacement is pending/failed.
Pass packets and frame-resource retention keep concrete textures, patch buffers and material snapshots alive through the existing recording/fence protocol.

The deferred lit camera/probe path adds Terrain GBuffer/depth, independent per-shadow-view draws, motion, Editor ID/selection and an optional lit wireframe
overlay. Height and patch SRVs are declared even for vertex-only depth/shadow/pick consumers. Four layer inputs use existing material bindings; albedo uses
texture color sampling, normal/mask channels require linear textures, weights are cell-centered linear clamp,
and smooth shading normals remain distinct from queries.
Each non-leaf `TerrainLodNode` retains a 16×16 coarse-cell residual cache. A compatible height change recomputes touched leaf extrema, affected coarse cells
(including cells controlled by edited coarse-grid vertices), and ancestors while retaining topology. ScenePreparation keeps 64×64 sample-block extrema so bounds
for a continuous change set can be updated without rescanning the complete height lattice; unsupported lineage falls back to a full scan/build.
Directional shadows keep XY/far culling while allowing near-plane pancaking; point/spot views retain their complete frusta.
Shadow visibility never reuses the main list. Shadow drawing also requires the instance Tag layer mask to intersect the configured ShadowCaster layer.
LOD/source changes or a gap in a view's terrain draws reset its camera history; translation motion uses the previous extracted translation.
History therefore requires both an equal patch/source signature and consecutive view frames, including after disable or component removal/re-addition.
Existing Editor pick readback maps the encoded index
back to the recorded full Entity and validates Scene identity/generation. Terrain does not create ScenePrimitive rows or claim GI/RT geometry support.
Path-traced, voxel-debug and pure-wireframe views report unsupported state; the ordinary deferred lit path remains the supported geometry route.

## Static collision and observable versions

`Physics3DSystem` recognizes TerrainComponent directly, without a second authored Collider/Rigidbody. Its existing full-Entity map owns one static body per
instance. Each body uses a private Jolt StaticCompoundShape of 128-cell heightfield tiles; tiles own shared immutable canonical source borders for SDK ownership.
An exact collision-applied revision/hash chain and compatible layout allow height dirty blocks to expand across shared sample borders and map to dirty tiles.
Only those tiles copy samples and rebuild Jolt heightfields; unchanged source buffers and shapes are retained. Weight/mask/Recipe-only publications advance the
applied logical revision without replacing collision geometry. A complete replacement compound is still assembled before installation at the existing serialized
structural boundary. Missing/discontinuous change sets, incompatible metadata/layout and first builds use the full validation/build fallback.
Quantization uses 16 bits and block size 2; construction checks decoded source vertices and rejects missing/nonfinite samples or error above 9.5 mm.
That construction check does not replace actual SDK raycast/contact/seam acceptance or promise arbitrary-world simulation precision.

Only translation is supported. An enabled ordinary 3D/2D collider or body on the same Terrain entity is an explicit conflict. Disabled/deleted instances remove
their terrain body; failed valid-instance updates retain the prior body and expose stale/failed status. Scene clones have independent Worlds and bodies.
Physics retains SDK shape ownership and source tiles, and releases them through the existing World/Scene/runtime shutdown order;
no Jolt type enters CPU terrain APIs.

Render and collision status APIs expose requested asset revision, CPU payload hash, instance epoch,
independent ready/recorded/applied versions, counts and errors.
CPU Registry publication, texture upload/readiness, graph recording and collision installation remain distinct events. Player run-probe snapshots include these
actual per-instance states; recording/capture transport alone does not establish correct pixels, contact behavior or stage acceptance.

## Relevant source

- `Engine/Inc/Terrain/`, `Engine/Src/Terrain/`
- `Engine/Inc/Assets/TerrainAssetDocument.h`, `Engine/Src/Assets/TerrainAssetHandler.cpp`
- `Engine/Inc/Scene/Component.h`, `Engine/Src/Scene/EntitySerializer.cpp`
- `Engine/Inc/Render/Terrain/TerrainRenderer.h`, `Engine/Src/Render/Terrain/TerrainRenderer.cpp`, `Engine/Res/Shaders/hlsl/terrain_native.hlsl`
- `Engine/Src/Render/SceneRenderPreparation.cpp`, `Engine/Src/Physics/3D/TerrainPhysicsShape.cpp`, `Engine/Src/Physics/3D/Physics3DSystem.cpp`
- `Engine/Src/BuildPipeline/BuildAssetGraph.cpp`, `Engine/Src/BuildPipeline/PackageVerification.cpp`
- `Editor/Inc/Automation/AutomationTerrainService.h`, `Editor/Src/Automation/AutomationTerrain{Service,Creation,Analysis}.cpp`
- `Test/TerrainQuerySmoke.cpp`, `Test/TerrainFoundationSmoke.cpp`, `Test/TerrainLodSmoke.cpp`, `Test/TerrainPhysicsSmoke.cpp`, `Test/TerrainRenderSmoke.cpp`

## Authoring operations and replay (algorithm version 1)

`TerrainAuthoring` is an Engine CPU module with no Scene mutation, IO, RHI, Jolt or Editor dependency. Operations consume validated immutable source data and
produce a private candidate. A failed batch preserves its caller output/result. Stable nonempty operation GUIDs, finite parameters, operation count, lattice
footprint and working-memory budgets are checked before applying the ordered batch. Each operation reads the complete preceding result; Smooth freezes its
input for each iteration instead of reading partially written scanlines. The current defaults are 4096 operations, 64 Mi budgeted visits and 256 MiB working
memory. The visit budget includes spline segment/rule work and protected-region validation; it is not only the count of edited samples. Large recipes can be rejected before publication; these limits are not a promise to edit every supported asset with every tool at once.

Regions use terrain-local XZ meters: all, circle, rectangle (positive rotation turns +X toward +Z), and a simple polygon with either winding, at most 256 vertices,
no self-intersection or overlapping adjacent edges. Interior/boundary coverage is one; outside coverage is `1-smoothstep(0,falloff,distance)` with falloff in
meters. Zero falloff is a hard boundary. Zero-radius circles and rectangles with a zero axis are empty editing regions. Clipped/outside regions return no change.
Only the region AABB is visited for writes; dirty height/weight rectangles use half-open sample/texel coordinates. Dirty tiles include both sides of shared samples.

SetHeight/Flatten use absolute meters with `lerp(old,target,coverage*strength)`; AddHeight uses signed meters. Smooth v1 is a separable box filter using ceil of
meter radius per sample axis, clamped boundary neighborhoods and frozen iteration input. Noise v1 is normalized signed value-fBm with a fixed integer hash,
seed/offset and bounded octave/lacunarity/persistence parameters; it uses no global RNG, clock or thread scheduling state. Stamp owns a bounded immutable
row-major patch with validated content hash, bilinear clamp sampling, meter-sized rotated placement and add/replace modes. No algorithm opens the provenance URI.

PaintLayer lerps toward the chosen stable layer GUID; choosing the base layer erases. PaintByRule samples the M1 triangle surface at cell centers and applies
height/slope-degree masks in declaration order; later rules have priority through successive lerps. Feather extends outside inclusive intervals. Optional
reset-to-base is regional and strength weighted. Quantization floors normalized weights to 255 and distributes the remainder by descending fractional part,
using stable layer-index ties. Active channels sum exactly to 255, inactive channels stay zero; zero-sum input is rejected.

`TerrainRecipe` is an immutable V3 authoring value with a shared immutable baked base and ordered immutable records; records represent legacy operations,
versioned brush strokes, or complete stable-GUID `LayerConfig` values. LayerConfig edits name, texture references and material scalars without changing
height/weight payloads or layer identity/order. Replay starts from the stored base and applies enabled records in order. Baked height/weights/layers/masks remain the sole runtime authority;
asset loading never replays authoring history. Schema 1/2 documents can carry bounded V1 inline JSON for migration. Schema 3 stores only an empty legacy
`_recipe_json` compatibility field and a content-addressed `.alterrainrecipe` sidecar reference. Its V3 record discriminants include operations, brush strokes
and LayerConfig; readers reject unknown kinds instead of ignoring them. The sidecar has a fixed little-endian header, bounded base
metadata, the existing binary Terrain payload for the base, and bounded record metadata. Its file hash, section lengths, path containment, base hash and baked
hash are checked before accepting it; malformed or missing authoring data fails closed. Saving commits the V3 manifest after its native sidecars are prepared;
no cross-asset disk atomicity is claimed. Checkpoint/rebase remains an explicit Editor or authorized Automation operation. `TerrainContentHash` covers layout,
layers, heights, weights and semantic mask identity/metadata/bytes, excluding authoring metadata and import provenance. CPU payload telemetry counts baked arrays,
import payloads and recipe base/record memory conservatively.

## Editor ownership, publication and Undo

`TerrainEditSession` is owned by the Editor editing context, on the asset owner/main thread. It retains the base GUID, handle/generation, edit revision, exact
snapshot revision, immutable snapshot and private candidate. SceneView starts this private session on pointer press and applies bounded distance-sampled batches
to owner-thread Working data during the stroke. Brush parameters are frozen for that stroke. Mouse-up commits the accumulated result once through the existing
`EditorCommandManager`; a stroke appends one Recipe record and at most one Undo command. Preview never publishes or rebuilds Jolt collision. Esc, capture loss,
asset/entity/scene changes, close and entering Play cancel uncommitted input. SceneView uses TerrainQuery plus the existing depth-tested GPU picking result; an
occlusion gap breaks the sampling path instead of connecting a stroke across hidden geometry. Noise, Stamp and rules use the parameter panel. Game/Play views never
write terrain.

Each batch exports owning dirty-block packets tagged by scene, asset GUID, exact base revision, session generation and contiguous preview sequence. The native
`TerrainRenderer` consumes them at scene preparation into a renderer-owned preview generation, separate from published textures. All matching GUID instances in
the editing scene use that preview; other scenes and runtime consumers continue using the immutable published snapshot. Cancel discards the private generation.
Promote succeeds only when the committed change set and final preview sequence match, then adopts that generation as the published GPU version. Preview changes
update terrain LOD/bounds without publishing CPU data or resetting unrelated scene temporal history. Preview packet status exposes queued, consumed, recorded and
completed sequence counters.

SceneView keeps at most one GPU ID readback in flight and coalesces intervening pointer positions to the latest bounded sample. Each callback is tied to its
captured request position, scene/entity, generation, camera pose and viewport/output size. Mouse-up freezes further input and waits for any accepted tail request
before committing; a stale context or a 120-frame readback timeout cancels the session. Coalesced gaps break stroke interpolation so the brush does not bridge
unverified occlusion. GPU ID testing remains the authority for ordinary mesh occlusion.

`TerrainEditCommand` uses `AssetEditor::PublishEditedAsset` to publish a fresh sealed object. Same-layout local edits retain packed raw before/after bytes for
changed 64×64 sample/texel blocks, plus immutable Recipe refs; ordinary brush commands do not retain full Terrain snapshots. Mask patches carry their stable
mask GUID. Layout, mask/layer metadata, replay and rebase changes use the bounded full-snapshot fallback. Undo/Redo verify the current revision lineage, baked
hash, Recipe identity and expected patch bytes, then apply the inverse/forward bytes to a private copy of the current immutable snapshot and publish a new sealed
object. They never invert AddHeight or reuse old revision values. Shared context lineage tracks managed revisions; external publication, including identical
bytes, conflicts rather than overwriting. No-change batches and net-zero ordinary edits create no revision or history entry. Replay/reset may not resize Terrain.

The default shared history budget is 64 MiB. Delta commands account patch allocations and the Recipe version/ref-list retained for that command; the first
command on a new replay base also accounts that base. The budget manager still performs global oldest-prefix eviction only after a successful command and
releases retained costs when history entries are removed. Over-budget edits reject atomically by default. A user-confirmed Editor `Commit Without Undo` or
Automation `allow_non_undo:true` with `destructive_write` publishes without a command and clears all Editor command history after publication succeeds. The UI
reports the cleared-history consequence. Save is explicit, uses the native Terrain handler, keeps dirty state on failure and updates own-save lineage; a brush
does not auto-save.

Each Terrain authoring publication carries an optional runtime-only `TerrainPublishedChangeSet` in the immutable `TerrainAsset` snapshot. It contains exact
source/target hashes and monotonically increasing from/to snapshot revisions, sparse dirty block rects by data channel, and metadata fallback flags. It is not
reflected or persisted. The existing `AssetPublishedEvent` carries the same old/new revision pair; consumers must match both identities and use full fallback
when a set is absent, unsupported metadata/layout changed or revisions are discontinuous. Same-layout metadata-only publications carry no dirty height blocks;
Physics advances their applied revision without rebuilding collision. TerrainRenderer currently uses its conservative derived-state rebuild for layer metadata
changes, so texture/material rebinding may also rebuild height/weight resources. Asset creation and Make Unique retain
the existing non-Undo asset-creation semantics; rebinding the component uses a normal managed command.
Discard of already-published unsaved edits uses the existing authoring owner plus its explicit authorized loader path to publish saved baked data and Recipe anew,
then mark clean. Ordinary reload still rejects dirty/edit-pinned data. A failed discard preserves the old CPU snapshot, dirty state and modal error for retry;
private preview cancellation remains a separate operation that publishes nothing. Pre-discard Undo detects the new external lineage and refuses to overwrite it.

Native `TerrainAssetEditor`, Terrain Inspector and AssetBrowser creation use existing B1 Light/Dark controls, asset pickers, Dock ownership and semantic styles.
Terrain Inspector reports actual CPU revision and per-instance render/collision applied state. Publication only requests derivation and reports pending; Renderer/Physics
owners independently report completion or failure. The renderer consumes only a continuous published change set for region uploads and otherwise rebuilds from the
complete latest immutable source; physics compares actual source tile bytes and reuses unchanged tiles. Skipping intermediate CPU revisions cannot omit a dirty region.
Editor derived callbacks do not mutate CPU snapshots and no Editor types enter the Engine authoring API. Build, CPU smoke, transport, image analysis and native
visual acceptance are recorded separately in the active Terrain ExecPlan; these source descriptions are not acceptance receipts.
## Structured Terrain Automation (v1)

`AutomationTerrainService` registers `terrain.describe/query/preview/apply/capture/validate` in the existing EditorAutomationRegistry. Asset creation extends
`asset.create kind=terrain`; component creation and property writes remain ordinary scene commands/transactions. The Engine has no Automation dependency.
Editor transport drains requests on the main thread. CPU/headless hosts invoke the same registry/schema and trusted permission checks; request JSON cannot
self-grant permission. Method versions, typed nested input/output schemas, enums, numeric ranges and bounded arrays are discovered through
`automation.list_methods` and the existing MCP catalog. A malformed schema request is rejected before its handler. Output schema describes result data;
`AutomationResult` remains the success/error envelope. No per-Terrain C# transport handler is introduced.

### Target, version and units

- Reads accept `asset_guid`, or explicit `scene_guid` plus `entity_guid`; mutations require `asset_guid` even when an instance is supplied. Supplying both
  requires the instance binding to match. Scene/entity selects the active Scene by persistent GUID and a full live Entity, including its generation.
- `coordinate_space=local|world` defaults local. World requests require the explicit instance and validated translation-only parent chain. The service
  converts inputs to local coordinates; shared pure authoring/query algorithms execute only on local data. Dimensions/heights/falloff are meters,
  geometric slopes are degrees. AddHeight remains a signed delta under translation; absolute height targets include translation Y.
- `expected_revision` and response `revision` are decimal u64 strings representing the Registry snapshot revision. `editing_revision` reports the separate
  AssetEditor dirty/save lineage as an informational integer and is not the Terrain concurrency token. Neither counter identifies content across Editor restarts. `content_hash` is a fixed
  16-digit hexadecimal baked TerrainContentHash; `base_hash` and `recipe_hash` expose immutable replay origin and metadata identities separately.
- `derived_data` contains instance-owner observations. Render and physics epochs are independent counters, qualified by Scene lifetime, full Entity and
  asset GUID. An asset alone has no instance epoch. Active-scene `affected_instances` reports its scoped total plus at most 128 identity rows; publication
  affects every consumer of the shared asset, including consumers beyond that reported identity-list scope.

| Method | Permission / mode | Core input and result |
| --- | --- | --- |
| `terrain.describe` | read-only / any | Target; size/resolution/bounds/layer GUIDs and channels, hashes, revisions, limits, supported operations, affected instances and derived observations. |
| `terrain.query` | read-only / any | Target; `kind=sample/region_stats/find_flat_regions/raycast`, typed points/rectangle/ray; structured bounded numeric result from one snapshot. |
| `terrain.preview` | read-only / Edit | Explicit asset, expected revision, operations or recipe; candidate hash, dirty counts/tiles, before/after height range, affected instances; no publication/history/save. |
| `terrain.apply` | safe-write / Edit | Same evaluator and concurrency inputs, optional candidate hash and `save`; one managed Undo command, committed/no_change plus independent persistence and derived states. |
| `terrain.capture` | read-only / any | Data-map kind, region and bounded dimensions; controlled PNG artifact, content/image hash, revision, mapping/legend/numeric metadata and generic MCP image transport. |
| `terrain.validate` | read-only / any | Explicit check names/thresholds; check/status/measured/limit/reason records and actual derived observations; read never requests a rebuild. |

### Preview, command commit and persistence

The service creates a private TerrainEditSession using the existing evaluator. It does not edit a published height vector, call Jolt/RHI, retain a global
preview candidate or create another command manager. Operations and recipe are mutually exclusive. Ordered batches contain at most 128 stable, nonempty,
unique operation GUIDs; the existing persistent recipe may accumulate multiple batches up to its 4096-operation limit. Authoring footprint and working-byte
budgets still apply. Region types and operation semantics are the same M3 all/rectangle/circle/polygon and Set/Add/Flatten/Smooth/Noise/Stamp/Paint paths.
Embedded stamps are limited to 64 samples per axis and 4096 heights. Paint rule count is bounded to 32 per operation.

Preview and Apply parse/evaluate the same inputs against one exact immutable source. Both compare the required snapshot revision and optional current
`expected_hash`; optional `expected_candidate_hash` must match the computed candidate. Apply's existing TerrainEditCommand checks current registry/edit
lineage again at the main-thread publication boundary. Failure publishes nothing. Repeating a relative operation against the old revision gives
`revision_conflict`; clients must inspect and decide how to proceed rather than automatically updating the token and repeating a delta.

Recipe replay accepts `{version,algorithm_version,base_hash,operations}` and reuses the stored immutable base, rather than accepting an arbitrary replacement
base payload. The asset must already carry valid authoring metadata and the base hash must match. Replay preserves every existing operation GUID as an
ordered prefix; omission/reordering of existing/manual history conflicts. Same-ID parameter changes and appended operations are supported. Manual/non-owned or mismatched-base assets conflict;
ordinary operations remain the explicit editing path. Replaying identical content/metadata yields no_change without publishing or growing history.

The registry editing context retains its bounded M3 history budget. Its default is 64 MiB, including exact before/after snapshots and Recipe metadata;
exceeding it returns budget_exceeded and preserves existing Undo. Undo/Redo restore exact snapshots/Recipe through the existing manager and publish new
revisions. They do not invert deltas, silently discard older history or reuse prior revision numbers.

CPU commit, durable save, GPU upload/recording and collision application remain separate. Without `save`, successful edits are explicitly dirty. With save,
commit happens first, then the ordinary AssetEditor handler persists the immutable baked payload plus Recipe. A save_failed error retains publication/Undo
and carries committed, revision/hash, persistence and derived information in error details. A client can Undo or retry explicit save. `asset.save` is the
existing standalone destructive-write save route; its expected_revision is the integer editing_revision, not the Terrain snapshot token. Saving an asset does not save its scene instance; persistent scene commands use the existing scene/document owner path.
Cross-session checks compare asset/entity GUIDs plus content hashes, not process-local revision values. M3 ordinary-reload dirty/edit-pin guards and explicit
Discard authorization are unchanged.

### Numeric queries and maps

`sample` takes `points:[{x,z}]`, with at most 4096 entries. Each result retains its input coordinates and reports valid/out_of_bounds independently, height,
normal, slope_deg, dominant-layer GUID and active layer weights. Top-level partial reports any rejected point without dropping good samples. Raycast uses
explicit XYZ origin/direction and a meter distance limit, retaining the M1 triangle/DDA semantics.

Rectangle queries use `{min_x,min_z,max_x,max_z}` and clip to the terrain. Region statistics report valid=false for empty overlap without invented zero
height extrema. Otherwise they return sampled min/max/mean height and slope, mean normalized layer coverage, sample count/step and projected XZ area.
The endpoint lattice is explicitly approximate and bounded to 4096 points; decreasing sample_step_m beyond that budget is rejected with a chunking hint.

Flat-region discovery uses a fixed meter stride, at most 4096 cells, five geometric corner/center probes per cell and a 4-connected flood fill. Slope,
height-span and optional layer-weight criteria form its cell mask. Connected candidates also obey the full component's sampled height-span limit, and are
ordered by area descending then smallest source cell index. A max_results limit selects up to 128 results and exposes total_candidates/limited. Returned
area/centroid/bounds/representative-cell data is a coarse placement candidate: centroid may be outside the component, local unsampled peaks may be missed,
and a connected area does not certify that any rectangular building footprint fits. Use the independent full-source footprint query for that conservative AABB check.

Data maps support height/slope/weights/dominant_layer. Dimensions default to 128x128 and are bounded to 256 per axis. Endpoint pixel columns run +X and rows
run +Z over the clipped region. The response and standalone metadata record local pixel origin, meter step, dimensions, units, numeric data range, color
range/mapping, alpha-zero no-data convention, layer GUID/channel/color legend, source content hash and decimal-string revision. Height and weight queries
remain numeric; callers must not reverse 8-bit visualization colors into validation data. The same source content/region/options reproduce PNG pixels.

Capture gets the project root from the existing AssetStorage mount, so CPU/headless and Editor share path policy. It generates a unique
`<project>/Saved/Automation/TerrainCapture/capture_<GUID>/` containing map.png and metadata.json, with canonical containment beneath that project and no
caller-selected output path or overwrite. It reuses the Engine PNG encoder; the bounded image_base64/mime_type result is read by the existing generic MCP
image transport. These file artifacts do not change asset dirty state, Undo, render or collision data.

CPU checks cover data_valid, finite_heights, weight_sum, masks_valid, recipe_consistency and conservative source-triangle footprint_max_slope. Omitted checks select CPU defaults only.
Explicit derived checks observe actual owner statuses,
with pending/ready/failed/stale/not_required/unsupported distinctions. An unsupported collision comparison is reported as unsupported, not inferred from
matching CPU publication. passed is false if any requested check fails, remains pending or is unsupported. Path/mask/Scatter extensions are described below. Source contract, Debug build, business/transport tests,
image analysis, native input and actual visual acceptance remain separate evidence in the ExecPlan.
`terrain.apply save:true` additionally requires the trusted existing `destructive_write` save grant before candidate evaluation/commit;
`safe_write` alone permits unsaved edits. A refused save grant publishes nothing. Successful saves, including no-change saves, use
`TerrainEditSession::Save` to refresh the existing Undo lineage. Asset and Scene persistence remain separate explicit operations.

Terrain `describe` and `asset.create kind=terrain` expose typed `instance_binding.component_type` and `asset_property` metadata,
so clients discover the existing component/asset GUID binding without engine-source knowledge. Instance creation still uses ordinary
scene.create_entity/add_component/set_property or the existing transaction. scene.create_entity returns entity_guid/scene_guid;
the command manager extracts its existing temporary result while owning the command, preserving the same Undo command and lifetime.

Disabled optional render/collision checks retain per-check `not_required`; they are not labeled `pass` or `ready`.
The overall `passed` aggregation means applicable requested checks have no failure/pending/unsupported result, and must be read with checks[].

## Scene integration: paths, semantic masks and conservative footprints

Polyline regions (`region.type=path`) have2–256 finite local-XZ control points, full width and exterior falloff, round caps and deterministic nearest-segment
coverage. Zero-length, overlapping adjacent and nonadjacent intersecting segments are rejected. Each source sample is written once. CarveSpline subtracts
nonnegative depth, or only lowers toward a constant/profile bed. FlattenSpline lerps toward a constant or per-control-point elevation profile. Path queries
state their step and report the sampled maximum adjacent height grade, not a continuous derivative bound or average grade.

`TerrainData::_masks` stores at most8 stable canonical GUID/name UNorm8 scalar maps at the existing cell-centered weight resolution. These are independent
of PBR weights. GenerateMask set/max/subtract operates through the same region, ordered batch, immutable candidate, Recipe and Undo path. Names do not confer
protection. Only the explicit protected flag matters; any nonzero cell protects its four adjacent height vertices and weight/mask writes. Whole-batch
conflicts are rejected, including protection created earlier in that batch. Ordinary safe writes cannot disable/override protection. An explicit request
and trusted destructive capability are both required; preview uses the same permission checks and never publishes.

Masks and metadata participate in content hash, payload/history/working budgets and exact Undo/Redo. Metadata changes are counted separately from changed
texels. Snapshot publication stays immutable; default64MiB history rejects overflow without evicting older commands. Recipe replay/rebase additionally
checks the currently published protection, preventing a caller-supplied older unprotected base from bypassing it. Undo/Redo restores previously authorized
exact snapshots via the existing managed command lineage. Ordinary dirty/edit-pin reload and explicit Discard retain their asset-system semantics.

Protection preflight charges complete before/after snapshot validation, every protected-mask cell scan and bounded per-protected-cell comparisons to the
same64Mi visit budget before allocating/applying the candidate. It keeps a conservative nonzero-cell upper bound per mask GUID across the ordered batch:
repeated set/max growth accumulates up to the map cell count, including writes before that mask first becomes protected. Subsequent operations therefore
cannot hide progressively expanding guard work behind a small brush footprint. Budget refusal preserves caller output/result, publication and history;
explicit authorized override skips protection checks, without changing payload/history/working-memory limits. Direct protection checks and commit remain
owner-side guards; published snapshots are never edited in place.

Maskless v1 bytes/hash are unchanged. V2 appends bounded self-contained GUID/name/protected/scalar sections after canonical height/weight arrays, included
in payload checksums and the total128MiB budget. Loader validates version, lengths, identities, metadata and exact section coverage before accepting a sealed
snapshot; old assets default to no masks. Recipe base payload embeds the same sections. Runtime loads baked data, without replaying authoring algorithms.

`AnalyzeTerrainFootprint` inspects every closed-AABB-touching source cell and both canonical triangles, reporting conservative maximum slope, height span
and per-mask maximum byte. It rejects out-of-terrain requests and bounds work; it does not certify exact arbitrary mesh collision clearance.

## Independent bounded Scatter authoring

`TerrainScatter` is a pure CPU planner consuming one exact TerrainData snapshot and a translation-only surface origin. It owns neither Scene nor assets.
Candidates are counted from the region's projected AABB area times density, capped at65536 and accepted in stable candidate order with independent seeded
substreams. Region rejection, source height/slope/layer/include/exclude mask filters, conservative full rotated source-bounds footprint checks, minimum
center distance and accepted-footprint overlap rejection determine the actual count. Protected and explicit forbidden masks reject any nonzero footprint
cell. Include/layer thresholds apply throughout the footprint. The result reports real visited/rejected/accepted/cap statistics and a stable placement hash.
Bottom anchoring uses loaded source bounds plus an explicit persisted world-meter offset. Normal alignment and yaw use existing math conventions.

`AutomationScatterService` resolves actual static Prefab meshes/bounds, revisions and valid Terrain instance translation on the main owner thread. Prefab
root rotation/scale must be identity (scaled/rotated child geometry is supported); scripted/animated/dynamic sources are explicitly unsupported. Normal
Scene Prefab instances are created through existing managed transactions, up to256 roots and1024 Prefab members per batch. Optional requested GUID maps
on the existing Prefab instantiate path preserve all member identities during Undo/Redo and reject collisions; normal default callers keep their behavior.

A bounded canonical configuration marker and `recipe:<id>:<stable_id>` root tags persist seed, algorithm, filters, region and source content identity.
Exact replays create nothing. Stale outputs, changed configuration, user component/parent/subtree edits or revision/hash conflicts are reported before mutation.
Automatic group replacement/deletion is unsupported and explicitly rejected, rather than deleting user content. The tools do not introduce a foliage
renderer, PCG manager, parallel command stack or per-frame generation. GPU foliage, navigation, actual Water/Road mesh generation and performance selection
remain separate follow-ups. Current acceptance evidence and the benchmark fixture path live in the active Terrain ExecPlan, not this architecture claim.

## Prefab command identity and history guards

New Scatter and public Prefab placement transactions bind their original persistent Scene GUID and weak Scene lifetime at execution. Execute, Redo and
Undo require that exact live active Scene in Edit mode. A different Scene or same-GUID clone fails before mutation; Play/Simulate history requests reject.
The persisted internal Prefab snapshot revision token is independent of Terrain's public decimal revision string. A source revision change after Undo
rejects the entire Redo before even creating a preceding recipe marker. The existing transaction and command manager remain the only history owners.

`InstantiatePrefabCommand` passes a private document copy with its validated Registry GUID to `PrefabSystem`; it never fills identity into the published
Prefab object. Persisted source GUID is recorded separately from the authored-content hash, whose header excludes save-derived identity/name/dependency
fields while retaining format version, root and all authored member content. This supports exact replay immediately after creation and after disk reopen.

Commands retain full runtime Entity handles, persistent/member identities, instance asset/root metadata and sealed final parents. Before any reverse
property/reparent/sibling-root operation, a new Prefab transaction preflights all owned Prefab subtrees and its marker as one group. Foreign descendants,
pending/dead members, changed full Entity generations, altered membership or parents fail without changing Scene revisions or history stacks. A same-GUID
replacement cannot satisfy this guard. Only children created by that transaction are allowed beneath its owned marker; ordinary user children are preserved
by rejecting the whole Undo. Cleanup still uses the existing queued owner deletion safe point; Redo does not reuse a GUID while its old entity remains live.

If a later operation fails after Prefab creation, synchronous rollback reports `state_restored:false` and retains managed Undo recovery; queued deletion
cannot truthfully restore the original Scene revisions immediately. Normal recovery reaches the existing Scene deletion safe point and does not make the
failed transaction redoable. After complete ownership preflight, normal batch Undo deletes newly instantiated Prefab roots in place instead of restoring
their temporary pre-creation sibling positions. Ordinary surviving-entity reparent Undo and failed-execution rollback retain exact hierarchy restoration.


## M5 benchmark fixture and acceptance boundary

The accepted task fixture is external at `F:/AiluEngine/TestArtifacts/Terrain/M5/20261206-01/seed-03/project`; the strict delivery copy is
`delivery-package-23` and source-unavailable Player evidence is `player-final-26`. The saved-world/E2E regression clone has additional probe content
and is not the delivery source. The independent Agent's original transcript, numerical/footprint oracles and binary identities are indexed by
`Doc/exec-plans/active/AiluEngine_Terrain_ExecPlan/m5-validation.md`. Test art uses original flat-color layers and capsule/sphere Prefabs; no realistic
house/tree, complete FPS or performance claim follows. Runtime masks remain embedded in the cooked v2 Terrain payload; authoring Recipe sidecars
are unnecessary for Player. Source-free readiness still requires actual renderer/collision owner receipts, not CPU publication.

Terrain and ordinary Prefab instances use the existing raster/shadow path. The current default directional-light CSM range is80m; the accepted
near camera is within that range. A far-view shadow toggle is not a useful oracle for this default. Native captures, support telemetry and schema
checks are independent; unsupported height-query-versus-collision validation remains unsupported. No new Editor UI was introduced in M5.

Terrain derived-state enum/name values are declared in `Terrain/TerrainDerivedState.h`; `TerrainRuntime.h` retains the existing shader identity constants.
Renderer-facing copied diagnostic values belong to `Render/Terrain/TerrainRenderStatus.h`, independent of the TerrainRenderer implementation.
This changes include ownership only; state values, counters, preview revisions and terrain resource ownership remain unchanged.
