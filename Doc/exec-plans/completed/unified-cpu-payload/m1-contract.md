# M1: capability and inventory

## Implementation
CpuPayloadUsage carries used/capacity/availability/static coverage note, with helpers for retained arrays, node values and external string storage.
ICpuPayloadProvider has one const query and no registry/global state. Each provider preserves its existing first engine/reflected base.
Owners of shared CPU blocks can additionally accept a capture-local CpuPayloadContext; the default contextual query delegates to the ordinary owner query.

## Asset Inventory
ScriptAsset, Sprite, SpriteAtlas, Shader, ComputeShader, RayTracingShader, Texture2D (Texture family), Material, Mesh, SkeletonMesh, SkeletonAsset,
Scene, PrefabAssetDocument, AnimationClip, AnimationControllerAsset, BlendSpaceAsset, InputActionAsset, AudioClip, GraphAsset, WidgetAsset, StaticDiffuseProbeData.
Also inspect Font as an auxiliary non-asset resource, and all polymorphic Texture/Mesh/Shader subclasses for correct inherited/overridden behavior.

## Acceptance Criteria
Registry-to-runtime inventory checked against all ResourceMgr handler registrations; first-base parser compatibility confirmed; no Object/asset wire fields changed.
Capability/helper source checked for known zero, unavailable, overflow, inline strings, ownership and allocation-free empty queries. No build required at this design-only gate.

## Validation
Accepted: all 21 handler registrations mapped to runtime types. AiluHeadTool's regex captures only the first public base, so adding a secondary
non-reflected capability preserves the reflected inheritance and wire layout. Query helpers distinguish known zero/unavailable and checked totals;
string helper excludes SSO/in-object buffers to avoid double-counting nested inline storage. No serialized fields changed at this gate.
