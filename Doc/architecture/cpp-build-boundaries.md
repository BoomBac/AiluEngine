# C++ compilation boundaries

## Implementation ownership

StringUtils and the compatibility ToChar/ToWChar functions are exported implementations in Utils.cpp; UTF conversion uses the existing StringEncoding.cpp.
RenderGraphCanvasModelSmoke, ConsoleCommandRegistrySmoke and AutomationConsoleBridgeSmoke compile those two production sources locally, with
AILU_BUILD_DLL declarations, rather than linking the Engine DLL. Both implementation files include their actual contracts and platform headers without
an explicit pch.h dependency. Other tests configured through ailu_configure_test_target continue to link Engine (or its existing import library).

`RHI/Types/Binding.h` and `PipelineDesc.h` declare portable value types and exported algorithms. Non-template validation,
normalization, canonical hashing and byte serialization are implemented in `Engine/Src/RHI/Types/{Binding,PipelineDesc}.cpp`.
These implementations have no Scene, Editor or DX12 API dependency. Engine compiles them through its source glob.
Normal consumers link the matching Engine import library. Independent RHI value tests compile the required implementation
sources explicitly with `AILU_BUILD_DLL`; they do not gain an implicit dependency on Engine's runtime initialization.

`TextureUtils` implementations belong to `Render/Texture.cpp`. Allocator, logging and ThreadPool implementation includes
are not part of `Texture.h`'s direct interface dependencies. Mesh/SkeletonMesh vector-to-span getter bodies belong to
`Render/Mesh.cpp`; the returned spans continue to borrow their owning mesh arrays.

`ScriptSystem` owns its Lua implementation through a private `Impl` held by `Scope`. Lua state, instances, prototypes,
subscriptions and event sources are defined in `Engine/Src/Framework/Script/ScriptSystemImpl.h`, outside the public include tree.
`ScriptSystem.h` and `ScriptLuaBindingRegistry.h` use sol2 forward declarations. Callers instantiating the Lua event-binding
templates include `Framework/Script/ScriptSystemLua.h`; consumers operating directly on `GetState()` need complete sol2 definitions.
The active callback epoch remains strongly held for the callback duration; cleanup/ownership still belongs to ScriptSystem.

Application exposes forward declarations for Window, InputSystem, Layer/LayerStack, events and RenderPipeline; consumers
performing operations on these types include their actual headers. RenderPipeline retains FrameResource's complete type
because it owns an array by value. Environment needs the component value definitions and only a forward declaration of Scene.
DockWindow's public declaration uses an incomplete Widget; its implementation includes Widget. Widget's paint-cache slot
count comes from `Render/FrameResourceConstants.h`, shared by RenderConstants and FrameResourceManager, without including
the full frame-resource implementation. These include boundaries do not transfer ownership or change serialized fields.

## Build configuration ownership

`AssetSystem.h` uses thin typed wrappers over out-of-line handle/load/acquire helpers. Concrete asset subsystem state lives in
`Engine/Src/Assets/AssetSystemImpl.h`; only the Facade, its existing Loader/Editor collaborators and the white-box test access path include it.
Public handle/publication/load/catalog/storage contracts are re-exported by their original subsystem headers. `AssetRef.h` includes the
handle and residency contracts without Registry's implementation. Consumers performing Database/Storage/Authoring/Registry operations or
instantiating concrete import settings include those actual headers. Import settings and their reflection definitions belong to `Framework/Interface/ImportSettings.h`; legacy sampler authoring values belong to
`Render/SamplerTypes.h`. `IParser.h` retains the parser interface, resource forward declarations and its existing compatibility aliases.

The Impl uses ordinary `MakeScope` allocation with the matching default deleter. This adds one standard heap allocation outside the
outer AssetSystem's resource-tag allocation; it does not transfer escaped Handle/Pin controls to the engine allocator. AssetSystem object
layout and out-of-line exports require all consumers to rebuild together; old DLL binary layout compatibility is not provided.

Engine's private PCH is `Engine/Inc/pch.h`. Editor and EditorTestHarness each compile a private PCH from
`Editor/Inc/EditorPch.h`; they do not reuse Engine's PCH or each other's PCH because their definitions differ.
The PCH contents are stable platform/STL definitions, not Scene, resource, UI, sol2 or reflection business headers.
The Engine and Editor PCH headers include `<future>`; business declarations retain their own required standard-library includes.

Engine, Editor, EditorTestHarness and AiluHeadTool declare `CXX_SCAN_FOR_MODULES OFF`. Their current sources are ordinary
C++20 and contain no module interface/import declarations. Introducing real C++ modules requires revisiting this target
property. Third-party targets and global compiler settings are not changed by this policy.

## Generated binding inputs

AiluHeadTool emits `ScriptSystemLua.h` for generated Lua bindings. Its runtime `generated-output-version.txt` records the
generator output contract independently of input hashes and the `cache.txt` timestamp. An absent/different contract version
forces the existing full-regeneration path on the next normal codegen run. Generated files remain build outputs in the
source tree and are never hand-edited to repair include dependencies.

## Reflection, resource values and backend declarations

`Render/DrawSubmission.h` owns the draw sort/command/state/geometry values and their hash declarations. It does not own Registry storage.
`Render/DrawSubmissionRegistry.h` includes that value contract before instantiating its four unordered maps. DrawSubmission.cpp, Material.cpp and
SceneRenderPreparation.cpp include the Registry contract for interning; RenderingData.h, Material.h and SceneDrawSubmission.h retain the value contract.
The original process-local Registry, intern order/IDs, hashes, sorting and resource borrow lifetimes remain unchanged in DrawSubmission.cpp.

`Objects/SerializeObject.h` owns the reflected SerializeObject base and forward-declares FArchive. `Serialize.h` owns archive
interfaces and typed serializer adapters without including the full Type definition. Type-independent property enumeration,
enum lookup and reflected object construction are implemented in Serialize.cpp. Callers operating on Type/PropertyInfo include
Type.h themselves. `PropertyObserverHandle.h` exposes the observer lifetime handle without the full reflection implementation.
MemberBuilder's non-template factories are implemented in Type.cpp.

ObjectRegister keeps its non-owning process index, mutex and containers in an implementation owned by its existing singleton.
That implementation uses the standard heap, independently of engine allocator shutdown. Allocator's detailed allocation map
and AllocationInfo are private to Allocator.cpp; the tracker uses the standard heap and is created only in Debug. The existing
allocator mutex and telemetry/snapshot semantics remain in place. These changes alter private DLL layouts and require matched consumers.

`Render/TextureTypes.h` owns TextureDesc, RTHandle and the legacy texture dimension/target-format enums. Texture.h includes this
value contract for compatibility; RenderingData needs the value contract rather than full Texture resource classes. TextureDesc
constructors and BufferDataVersion::PinUploadOwner are implemented out of line. Camera's FArchive and RenderTexture references use
forward declarations. UIElement/UISlot use the lightweight SerializeObject boundary; archive bodies belong in their CPP files.

D3DContext declarations retain complete types for by-value services and state. Shader, native allocation, descriptor-manager,
PSO-compiler and window implementations are included at actual implementation/consumer sites. Descriptor accessors and retired
resource collection are out of line. D3DFormat declarations need DXGI formats and a forward-declared ID3D12Device, rather than d3d12.h.

Scene includes `Scene/SceneStreamingTypes.h` for its complete streaming budget/configuration/settings values. The three reflected structs
keep their original identities and public property metadata; their archive bodies belong to `SceneStreamingTypes.cpp`. AssetDocument includes
the same value contract. Its non-template archive bodies belong to `AssetDocument.cpp`; its declaration no longer includes JsonArchive or
SerializeSpecializations. Code operating on document/archive fields includes their complete definitions directly.

## Reflection, resource values and backend declarations

`Objects/SerializeObject.h` owns the reflected SerializeObject base and forward-declares FArchive. `Serialize.h` owns archive
interfaces and typed serializer adapters without including the full Type definition. Type-independent property enumeration,
enum lookup and reflected object construction are implemented in Serialize.cpp. Callers operating on Type/PropertyInfo include
Type.h themselves. `PropertyObserverHandle.h` exposes the observer lifetime handle without the full reflection implementation.
MemberBuilder's non-template factories are implemented in Type.cpp.

ObjectRegister keeps its non-owning process index, mutex and containers in an implementation owned by its existing singleton.
That implementation uses the standard heap, independently of engine allocator shutdown. Allocator's detailed allocation map
and AllocationInfo are private to Allocator.cpp; the tracker uses the standard heap and is created only in Debug. The existing
allocator mutex and telemetry/snapshot semantics remain in place. These changes alter private DLL layouts and require matched consumers.

`Render/TextureTypes.h` owns TextureDesc, RTHandle and the legacy texture dimension/target-format enums. Texture.h includes this
value contract for compatibility; RenderingData needs the value contract rather than full Texture resource classes. TextureDesc
constructors and BufferDataVersion::PinUploadOwner are implemented out of line. Camera's FArchive and RenderTexture references use
forward declarations. UIElement/UISlot use the lightweight SerializeObject boundary; archive bodies belong in their CPP files.

D3DContext declarations retain complete types for by-value services and state. Shader, native allocation, descriptor-manager,
PSO-compiler and window implementations are included at actual implementation/consumer sites. Descriptor accessors and retired
resource collection are out of line. D3DFormat declarations need DXGI formats and a forward-declared ID3D12Device, rather than d3d12.h.

Scene includes `Scene/SceneStreamingTypes.h` for its complete streaming budget/configuration/settings values. The three reflected structs
keep their original identities and public property metadata; their archive bodies belong to `SceneStreamingTypes.cpp`. AssetDocument includes
the same value contract. Its non-template archive bodies belong to `AssetDocument.cpp`; its declaration no longer includes JsonArchive or
SerializeSpecializations. Code operating on document/archive fields includes their complete definitions directly.

## Entity, GPU and frame value boundaries

`Scene/EntityTypes.h` owns the unchanged u64 entity packing helpers, component ID and entity constants. Register, System, system IDs,
ComponentManager and Entity.inl remain in Entity.h. `Register::SystemView()` returns a span over the existing Ref<System> array; const
Register exposes const Ref elements. The span borrows storage; callers must not structurally modify the system array while traversing it.

`Render/GpuHandle.h` owns generational GPU handle values. GpuResource.h owns the resource base and Adopt/Publish templates, without the
complete registry. `GpuResourceRegistry.h` owns its original slots, queues, statistics and synchronization declarations. Registry algorithms
remain in GpuResource.cpp. Exported non-template Detail functions forward Add/Release/Publish to the same singleton; the Ref deleter still
queues Release using the captured handle. GfxCommand's PendingResourceReleases destructor and Retire body are exported from GfxCommand.cpp.
Resource reclamation still follows the original CPU reader and actual GPU fence protocol.

`ShaderBindingLayout.h` owns complete shader property/native binding records and the layout containers. CoreType retains basic property IDs,
reflection records and the forward-declared layout API; it still requires RHI Binding types and the reflection resource map. Shader/Material
implementations that inspect a layout include its complete definition. This boundary adds no per-resource allocation or dispatch abstraction.

`RenderFrameContext.h` owns the five-field frame index/resource/slot/allocator/epoch value. It forward-declares the borrowed FrameResource
and FrameAllocator. GraphicsContext and RenderingData include this contract; GraphicsContext does not include RenderingData. Callers that
inspect frame resource/allocator state or render-view/scene data include the corresponding complete headers. Frame admission, sealing,
submission and fence ownership are unchanged.

## Component and diagnostic contracts

`Scene/ComponentTypes.h` owns component registration declarations, stable FNV identities and the unchanged DECLARE_COMPONENT macro;
Physics2D includes this contract without the default component aggregate. The 13 Scene/Components family headers own default component
definitions and do not depend on one another or Component.h. Component.h is an SDK compatibility aggregate with its legacy resource using
declarations; internal callers include actual families, ID contracts and resource/math owners. MeshComponents uses forward-declared
Mesh/SkeletonMesh resources, and Mesh uses forward-declared Vertex/IndexBuffer resources. Implementations inspect complete resources explicitly.
Scene declares its StaticMeshComponent vector query with incomplete elements and implements the original value copy in Scene.cpp.
AssetDocument retains Light/Script/Environment/GI value dependencies, plus complete Camera/Sampler/Probe settings where held by value;
component types used only by reference are forward-declared. Component.cpp retains the component registry, methods and DebugWireframe definitions.
Check-ComponentFamilies.py verifies exact type bodies after equivalent qualification, family ownership, aggregate allowlist and textual reachability.

`Framework/Common/CpuPayloadContext.h` owns one capture's pointer-deduplication set. CpuPayload.h retains the usage value/provider contract
and a Context forward declaration; actual capture creators and Claim callers include the concrete context explicitly.

## Shader name ownership

`Render/ShaderNameRegistry.h` declares property/kernel registries and includes CoreType for canonical IDs. ShaderNameRegistry.cpp in Engine
owns the unique function-local registry instances, name resolution, metadata constructors and the reserved-name set definition.
Shader/Material/RayTracingShader non-template name wrappers are implemented out of line; ID paths keep their existing inline behavior.
CoreType does not include the registry header. It retains unordered_map for ShaderReflectionResourceMap and set for the public reserved-name
member declaration. Registry locks, insertion order, invalid IDs and returned-name reference lifetimes follow the original implementation.

## Texture management and vertex layout

`Render/RenderTexturePool.h` owns the pool interface and lease/persistent-index management state; ordinary Texture.h users do not include it.
The original pool implementation remains in Texture.cpp. The global pool pointer is still defined and initialized/shut down by GraphicsContext.
RenderTexture's public backbuffer map/mutex remain declared in Texture.h, with their unique definitions and four registry operations in Texture.cpp.
Their locks, borrowed pointers, address keys, snapshot copy and expected-instance removal condition are unchanged.

`Render/VertexInputLayout.h` owns EShaderDateType, size calculation, attribute descriptors and VertexBufferLayout/VertexInputLayout values.
Buffer.h includes this value contract; PipelineState.h also includes it for existing PSO callers. The public hash object is declared using an
incomplete PipelineStateHash specialization; callers directly operating that object must include PipelineState.h. Constructors, stride validation
and the unique hash object definition live in Engine's VertexInputLayout.cpp. They use the existing hash specialization/TLS path.
Independent tests that compile PipelineState.cpp locally import layout constructors from Engine rather than defining DLL-imported functions locally.

## Reflection and vector formatting implementations

Type.h retains complete per-object reflection values and open templates. Meta's non-template methods, ClassTypeRegister/EnumTypeRegister
constructors and private Type/Enum registration state are implemented in Type.cpp. The registries are Engine-owned function-local statics,
initialized by their first registration/use; enum registration retains its FIFO. Registry containers store borrowed metadata pointers and do
not become metadata owners. Registration synchronization, generated owners, caches and plugin unload limitations are unchanged.

Vector2/3/4 float/double ToString branches and Quaternion::ToString call ordinary VectorFormatDetail overloads in AiluMath/VectorFormat.cpp;
generic Vector T keeps the original format expression. Quaternion reuses the float FormatVector4 expression with unchanged x/y/z/w order and precision.
The helper namespace is deliberately distinct from Detail: ALMath imports Math names into Ailu, which already owns serialization Detail helpers.
The same implementation file is compiled into the Math static library and Engine DLL. Engine's PRIVATE AILU_VECTOR_FORMAT_EXPORTS definition
applies consistently to its PCH and translation units, exporting the six helpers. Math-only builds retain ordinary static-library symbols.
SDK consumers can still link only the Engine import library, whose function thunks resolve the ordinary helper declarations; they do not require
the repository's transitive CMake Math target. There is no Math whole-archive link. The two formatting smoke targets verify these separate links.

## Render recording and UI value contracts

`Render/BufferDataTypes.h` owns FrameUploadAllocation, BufferDataVersion and the persistent-upload declaration. NativeHandle is a value from
GpuResource.h; upload-owner pinning and allocation remain in Buffer.cpp. MaterialDrawState includes this contract without the complete Buffer classes.
Shader includes its GpuResource base, TextureTypes and pipeline/layout values; resources used only by pointer are forward-declared. Its global
Texture-to-GpuResource setter is an individually exported method implemented in Shader.cpp, where the inheritance conversion is complete.

`Assets/AssetRegistryLifetime.h` owns the existing read gate, borrowed registry pointer and acquire publication epoch. AssetRegistry includes it
for compatibility. Material includes Handle/Residency/Lifetime, sampler and draw-state values, without Registry, Allocator or complete Shader/Texture/Buffer.
Material's inline epoch/version fast path is unchanged; its nested PropertyBlock destructor is exported from Material.cpp and uses the original allocator.
Typed asset-handle resolution still requires complete resource types at the implementation's dynamic_pointer_cast instantiation.

CoreType owns the ShaderVariantHash alias. `PsoRuntimeTypes.h` owns the process-local runtime key and hash declarations; canonical native PsoKey remains
separate. `CommandRecordingContext.h` owns the recording-local replay values, fixed cache and binding buffer. It forward-declares PSO/request/Shader
resources and does not include their manager. Its non-template methods and runtime-key algorithms remain in GraphicsPipelineStateObject.cpp.
The complete PSO header re-exports these contracts, while CommandBuffer uses Context, TextureTypes and Object directly.

ImageCaptureTypes includes texture/format/state values without the complete Texture resource. `FrameDebugger/CapturePassMetadata.h` owns the
immutable graph snapshot Ref and recording indices; full FrameCaptureTypes includes it. CommandBuffer's debugger branch needs only this metadata.
The existing command submission, GPU fence, resource retention and frame-slot protocols remain owned by their original implementations.

UIRenderer uses `FrameResourceConstants.h` for all slot array bounds and forward-declares DrawerBlock and resource classes. Its constructor/destructor
remain in UIRenderer.cpp with complete TextRenderer; AssetRef<ComputeShader> resolution is also instantiated there with complete Shader definitions.
UIStyleBasic owns the UIStyleId alias. `Render/TextLayoutTypes.h` owns GlyphRenderInfo and TextLayoutResult, retaining the exact FontRasterSize through
Ref without including Font or FontRasterCache. Basic includes the layout/style values; theme/font/raster operations include complete definitions in CPP.

ComponentEditorHelpers retains complete EditorText/EditorPropertyValueBox classes, inherited constructors, constants and declarations in its public
Editor header. Its 26 free functions and four ordinary methods are implemented in Editor/Src/Inspector/ComponentEditorHelpers.cpp, where native
controls, renderer, theme and text-measurement implementations are complete. Editor/EditorTestHarness collect it through their existing source glob;
InspectorMultiEditSmoke, EditorStreamingUiSmoke and AssetImportQueueSmoke explicitly compile the same source in their own executables.

SceneLightComponentDocument's three light migration methods belong to AssetDocument.cpp, where Enum/StaticEnum and LightComponent are complete.
AssetDocument.h no longer includes Type.h for those methods. Schema versions, reflected fields and legacy migration order remain unchanged.
Scene, CpuTraceScene and AnimationEvent span getters explicitly use their existing arrays' data()/size(); the views keep their original borrow lifetime.

AnimationSystem owns its SkinningSystem through the existing Scope; constructor, destructor, Clone and default move operations are defined with complete SkinningSystem in CPP.
`Animation/SkinningTypes.h` owns the unchanged PoseHandle/SkinHandle values. `Render/CullingTypes.h` owns only the existing CullResult container alias
and a forward declaration of RenderableObjectData; that element layout remains in RenderingData.h. The two systems borrow CullResult by reference.
Skinning keeps its AssetRef<ComputeShader> and shared WaitHandle tasks, resolving/dispatching/waiting only where complete definitions are included.
`Framework/Common/JobGroup.h` supplies the existing atomic/mutex/condition-variable value contract without future or scheduler implementation.

Renderer retains EnvironmentSystem, ShadowSystem and view/frame data as real values. Concrete passes, TerrainRenderer and RenderFeature are forward-declared;
construction, destruction and the motion-vector setter operate in Renderer.cpp. `Render/BillboardMaterials.h` owns the unchanged six Material shared references;
`Render/Terrain/TerrainRenderStatus.h` owns the copied terrain status values, sharing `Terrain/TerrainDerivedState.h` with runtime code.
Environment retains only a shared CubeMapGenPass reference in its public declaration and includes CommonPasses where it creates/uses the pass.
RenderViewRequest keeps its existing Camera contract and shared output reference without including the complete Texture implementation.

Shader global-registry lock/map operations and the ordinary binding-layout/variant-state queries are defined in Shader.cpp with their original snapshots,
versions and return lifetimes. ShaderCommand inline String constants remain unchanged because no new cross-module initialization/data-symbol contract was established.
`Framework/Math/BVHNode.h` supplies the original node layout to Scene, Mesh and CpuTraceScene. Builder construction and Build belong to BVHBuilder.cpp;
public moved calls are exported and retain the existing 4/16 defaults. SAH partitioning, node/index ordering and build result ownership remain unchanged.

## Undo, JSON reflection and serializer implementations

Editor/Common/Undo.h declares Editor command classes (`AssetEditCommand`, `AssetSnapshotCommand`,
`TransformCommand`, `SceneQueuedCommand`, `FoliageStrokeCommand`) implementing `IEditorCommand` with stable
Scene lifetime/entity GUID identities. `EditorCommandManager` is declared in
Editor/Inc/Automation/AutomationCommand.h and is the single Editor history; its history implementation along
with asset snapshot traversal belongs to Editor/Src/Common/Undo.cpp. `SceneQueuedCommand`'s constructor,
destructor and defaulted move operations are out of line so its unique scene-command owner is destroyed only
where `ISceneCommand` is complete. Asset snapshot traversal still walks `BaseType` up to, excluding,
`Object`; it does not use the current-type-only helper. `TerrainEditSession.h` provides the inline shared
terrain history budget access so `Undo.cpp` and standalone test binaries do not need to compile
`TerrainEditSession.cpp`. Editor and EditorTestHarness discover Undo.cpp through their source glob.
Standalone tests compiling these Editor commands include Undo.cpp in their existing source sets, including
the VFX/physics source lists reused by their dependent test targets.

JsonArchive.h includes the archive/value contracts without Type.h. Generic reflected branches and the out-of-line Object overloads reuse the
exported current-Type-only property helpers implemented in Serialize.cpp. JsonArchive.cpp owns the SerializeObject custom branch and its existing
PostDeserialize call. Consumers inspecting reflection metadata include Type.h directly; passing borrowed Type pointers needs no complete metadata.

SerializeSpecializations.h keeps the exported complete specializations for Matrix4x4f, Color, Quaternion and Transform visible before use;
their ordinary static method bodies belong to SerializeSpecializations.cpp alongside String/WString/Guid. Open container/vector templates retain
visible definitions and complete JsonArchive support for JSON-specific array navigation. This boundary does not change serialized formats or ownership.
