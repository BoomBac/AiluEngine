# Terrain Foundation

## Purpose and boundaries

Terrain M1 adds a CPU asset and scene configuration. This document describes the source contract; build/native evidence belongs to
`Doc/exec-plans/active/AiluEngine_Terrain_ExecPlan/progress.md`. Rendering, Jolt collision, editing tools and Automation terrain operations are later stages.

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

## Relevant source

- `Engine/Inc/Terrain/`, `Engine/Src/Terrain/`
- `Engine/Inc/Assets/TerrainAssetDocument.h`, `Engine/Src/Assets/TerrainAssetHandler.cpp`
- `Engine/Inc/Scene/Component.h`, `Engine/Src/Scene/EntitySerializer.cpp`
- `Engine/Src/BuildPipeline/BuildAssetGraph.cpp`, `Engine/Src/BuildPipeline/PackageVerification.cpp`
- `Test/TerrainQuerySmoke.cpp`, `Test/TerrainFoundationSmoke.cpp`
