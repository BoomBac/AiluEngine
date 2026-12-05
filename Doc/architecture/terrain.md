# Terrain

## Purpose and boundaries

Terrain separates immutable CPU assets and scene configuration from renderer-owned raster resources and physics-owned static collision.
This document describes the implemented source contract. Compilation, native checks, image analysis and stage acceptance are separate evidence in
`Doc/exec-plans/active/AiluEngine_Terrain_ExecPlan/progress.md`; the presence of the M2 paths below does not establish their runtime acceptance.
Editing tools, Terrain Automation operations and GPU patch selection remain outside the current implementation.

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
The native Terrain shader is loaded only while preparing a valid required Terrain instance; constructing a Renderer for a non-terrain package does not demand it.
A requested version is usable only after native texture readiness; an older complete version may remain visible with an explicit stale status
while replacement is pending/failed.
Pass packets and frame-resource retention keep concrete textures, patch buffers and material snapshots alive through the existing recording/fence protocol.

The deferred lit camera/probe path adds Terrain GBuffer/depth, independent per-shadow-view draws, motion, Editor ID/selection and an optional lit wireframe
overlay. Height and patch SRVs are declared even for vertex-only depth/shadow/pick consumers. Four layer inputs use existing material bindings; albedo uses
texture color sampling, normal/mask channels require linear textures, weights are cell-centered linear clamp,
and smooth shading normals remain distinct from queries.
Directional shadows keep XY/far culling while allowing near-plane pancaking; point/spot views retain their complete frusta.
Shadow visibility never reuses the main list. Shadow drawing also requires the instance Tag layer mask to intersect the configured ShadowCaster layer.
LOD/source changes or a gap in a view's terrain draws reset its camera history; translation motion uses the previous extracted translation.
History therefore requires both an equal patch/source signature and consecutive view frames, including after disable or component removal/re-addition.
Existing Editor pick readback maps the encoded index
back to the recorded full Entity and validates Scene identity/generation. Terrain does not create ScenePrimitive rows or claim GI/RT geometry support.
Path-traced, voxel-debug and pure-wireframe views report unsupported state; the ordinary deferred lit path remains the supported geometry route.

## Static collision and observable versions

`Physics3DSystem` recognizes TerrainComponent directly, without a second authored Collider/Rigidbody. Its existing full-Entity map owns one static body per
instance. Each body uses a private Jolt StaticCompoundShape of 128-cell heightfield tiles; tiles copy their shared canonical source borders for SDK ownership.
Unchanged tile source/spacing reuses the previous shape. A replacement compound is fully built before installation
at the existing serialized structural boundary.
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
- `Test/TerrainQuerySmoke.cpp`, `Test/TerrainFoundationSmoke.cpp`, `Test/TerrainLodSmoke.cpp`, `Test/TerrainPhysicsSmoke.cpp`, `Test/TerrainRenderSmoke.cpp`
