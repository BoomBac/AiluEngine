# M2: providers and generic telemetry

## Implementation
Implement capability on all M1 runtime owner types and measurable inherited variants. Replace ResourceMgr sizing branches with capability querying;
remove old pair getters/category aggregate fields and use generic per-type counts/bytes/capacity/availability and per-object coverage throughout.
All consumers/exporters must preserve unknowns.
Add provider fixtures and registration/ownership/generic-summary regression tests. Update memory/asset architecture once validated.

## Acceptance Criteria
Every registered handler type has provider support; shared references are excluded/deduplicated. Empty, growth, nested containers, missing payload and totals are tested.
Debug build and MemoryTelemetrySmoke pass; generic JSON and native snapshot models include every supported type without per-type UI dispatch.
Document coverage and any unavailable native/private payload explicitly. Existing tests and prior dirty changes preserved.

## Provider Coverage
| Owners | Measured retained payload | Explicit exclusions |
| --- | --- | --- |
| Mesh / SkeletonMesh | Geometry, nested indices, bounds/triangle/BVH/import data, bone/previous-vertex arrays, actual capacities | Referenced Skeleton/GPU buffers |
| Texture2D / 3D / Cube / RenderTexture | Recorded actual CPU pixel allocations, imported byte/subresource arrays and mip bookkeeping | GPU textures/views/upload pools |
| Shader / ComputeShader / RayTracingShader | Published unique bytecode, CPU constants and retained compute root-signature bytes | Reflection/COM/PSO/driver and externally retired versions |
| Material | Persistent pass property blocks and cached value vectors | Binding metadata/referenced assets/frame-upload pools |
| Sprite / SpriteAtlas | Authored scalar payload, external strings, reference-slot arrays | Referenced Sprites/Textures |
| SkeletonAsset / AnimationClip | Joints/children/bind pose, tracks/keyframes/sprite frames/events/root name | Referenced assets |
| AnimationControllerAsset / BlendSpaceAsset | Parameters/states/conditions/indices/names and motion sample arrays | Referenced motion assets |
| InputActionAsset | Maps/actions/bindings, owned built-in processor/interaction/composite objects, nested storage | Context map targets; unknown custom objects are unavailable |
| AudioClip | Owned format/load metadata and retained runtime path | Backend PCM/decoder/sound slots, which AudioClip does not own |
| ScriptAsset | Retained path/dependencies | Source text not retained by the asset; Lua VM storage |
| PrefabAssetDocument / GraphAsset | Owned document/entity/node/pin/link/comment arrays and nested buffers | Referenced assets and allocator node overhead |
| WidgetAsset (+ document) | Owned UI tree objects/child arrays/known strings, shared nodes once per capture | Slot/layout/control/event caches and referenced assets |
| Scene | ECS packed arrays, identity/hierarchy/BVH/prefab and known nested component storage | Systems/private/native caches, callback closure internals, referenced assets/GPU |
| StaticDiffuseProbeData | Probe coefficient array used/capacity | Referenced assets/GPU |
| Default Font (auxiliary non-Object owner) | Glyph/kerning/page tables and external strings | Shared raster face/cache and referenced atlas textures |

## Validation
Capability assertions cover all 21 registered asset handler return types, plus polymorphic texture families and the auxiliary Font.
Focused Debug target passed; MemoryTelemetrySmoke passed 87 checks / 0 failures. JSON report parsed successfully.
Old pair getter and classified CPU aggregate consumer scan is empty in Engine/Editor/Test. Full build-debug consumer validation passed.
Generic JSON type counts/used/capacity sums match engine totals. Source audit artifact confirms 21 handler types with no missing capability assertions.
No full Editor launch, live automation RPC export, or theme/native-input/visual acceptance is claimed for this data extension.
