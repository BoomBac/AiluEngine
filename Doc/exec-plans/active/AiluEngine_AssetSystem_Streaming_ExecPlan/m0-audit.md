# M0 — Source Audit (974fa4a2)

## Baseline / Scope

- Date: 2026-12-04 (Asia/Hong_Kong). Isolated branch `codex/asset-system-streaming`.
- Checkout: `C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine`.
- Source HEAD: `974fa4a2fed7ed33bf9318813ef369d72138f5bf` (master, VFX integration). The only production differences are the two user-approved B01/B02 baseline prerequisites; the tables below describe the original HEAD audit.
- Evidence root: `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/M0/`.
- Source worktree has unrelated pending render-submission M3 and VFX edits; full inventory: `source-dirty-status.txt`. Do not copy or overwrite them.
  Related overlap: Application, GraphicsContext, GpuCommandWorker, CommandBuffer, RenderPipeline, RHI tests and runtime/threading/RHI architecture docs.
  This baseline uses committed HEAD, not those unvalidated edits. Other active gameplay worktrees are separate; do not merge their changes implicitly.
- Only README, progress, M0 and related source/architecture were consulted. No future milestone implementation started.

## API and ownership audit

Paths below are relative to the isolated checkout; line numbers refer to the unchanged baseline unless explicitly noted.

| Entry / consumer | Current ownership, thread and version behavior | Required migration |
|---|---|---|
| Asset metadata `GetAsset`, Begin/End, GetLinkedAsset | ResourceMgr.h:228–232; owner-thread borrowed Asset*. Scene.cpp:267 runtime clone has no linked Asset. | M1 Database record; edit revision separate from published revision. |
| Asset::As / AsRef | Asset.h:54–62 borrow raw / copy exact Ref; Asset.h:72 owns `_p_obj`. | M1/M2 metadata no Object; Registry Resolve for object. |
| Load URI/GUID | ResourceMgr.h:541–572 returns Ref; GUID branches runtime/subasset/persistent. Recursive loads in handlers. | M3 canonical owner single-flight, candidate/validate/commit. |
| LoadAsync | ResourceMgr.h:575–605 TaskGroup worker invokes Load and callback directly. | M3 worker immutable prepare; owner completion/integrate/callback. |
| Get / GetRef | ResourceMgr.h:608–674 raw borrow / strong snapshot from old pool. | M2 Registry; M4 explicit pin versus exact snapshot. |
| ResourceBegin/End / IterToRefPtr | ResourceMgr.h:694–711 resident LUT; AssetBrowserOperations.cpp:234 enumerates Shader. | M2 distinguish metadata enumeration from resident snapshots; no implicit load. |
| AssetRef / SetGuid / LoadAssetRef | AssetRef.h:37–48 handle lookup; 73–74 get() returns pointer from temporary Ref; 85–87 Weak fallback, no residency pin. | M4 RAII pin, remove unsafe temporary raw borrow; nonassets retain Ref. |
| AssetHandle / Resolve | AssetRegistry.cpp:70–78 copies `_current` under slot mutex; AssetRegistry.h:161–165 typed cast. | Retain nonowning stable identity and exact-version Ref semantics. |
| Publish / Unregister / Clear | AssetRegistry.cpp:200–230 replaces current; 269–302 invalidates generation immediately. Last owner may die under slot/registry lock. | M2/M3 transaction; M4 move retired owners outside locks. |
| Subassets | ResourceMgr.cpp:1535–1584 locators + strong objects + reverse GUID map; Unregister also removes locators. | M1 locators in Database, M2 current in Registry, M4 evict owner group without identity deletion. |
| Persistent registration | ResourceMgr.cpp:2705–2795 already uses deferred Publish, unlock-before-notify, observer requery. | Preserve existing coherent registration; remove parallel caches. |
| Reload | ResourceMgr.cpp:1360–1447 already updates caches before notification. Handler/dependency/subasset side effects remain split. | M3 common transaction; no regression to old notification ordering. |
| LUT | ResourceMgr.cpp:2956–2970 full pool traversal on rebuild. | M2 incremental indices. |

### Nonasset owners and consumer inventory

| Resource / consumer | Source evidence and existing ownership | M2/M4 migration destination |
|---|---|---|
| Default white/black/gray/normal | ResourceMgr.cpp:721–761 local Ref then pool; Texture.h:695–698 static raw aliases. | Explicit builtin owner; no fake persistent asset. |
| LTC/noise/terrain alias | ResourceMgr.cpp:763–790 load/cache; terrain alias duplicates existing asset identity. | Builtin/render owner for procedural data; pin actual persistent identity. |
| Fullscreen quad/triangle | ResourceMgr.cpp:845–853 pool and Mesh static refs. | Explicit builtin owner; no replacement global pool. |
| File-backed Mesh/Shader | ResourceMgr.cpp:695–718,795–834; Shader.h:256 weak standard alias. | Persistent AssetRef pins; Weak does not provide residency. |
| Runtime Materials | ResourceMgr.cpp:874–884 Wireframe/Skybox/CubemapGen/EnvmapFilter/Blit/Gizmo/GridPlane/ForwardLit/Texture3dDrawer. | Actual Render/feature/Gizmo/Editor defaults owner. |
| Font | ResourceMgr.cpp:892–899,1166 owns `_default_font`; Font.h:47 atlas pages own texture Refs. | Keep Font owner, existing diagnostic owner key; Font is not Object. |
| Clouds | VolumetricClouds.h:44–55 owns Material/noise/RT Refs and compute AssetRef. | Keep feature ownership; asset shaders/textures pin. |
| Editor billboard | EditorApp.cpp:441–472 RegisterRuntimeResource runtime://editor/billboard/*. | Editor defaults/service owns Refs through render drain; Debug index nonowning. |
| Pick/Gizmo/Grid/preview | PickPass.cpp:150–159/246; Gizmo.cpp:54; AssetPreviewViewport3D.cpp:361 raw Grid borrow. | Pass/service Refs cover record/execute lifetime. |
| Derived wireframe Shader | CommonPasses.cpp:1339 renderer cache. | Keep renderer-owned derived cache, not asset current cache. |
| Material PSO/descriptors | Material.h:407–426 Shader strong refs + handles; textures raw bindings; Material.cpp:270–302 temporary Resolve,1580–1674 sampler/layout caches. | Dependency pins and revision invalidation; extraction retains exact owners. |
| Static probe | StaticDiffuseProbeSystem.cpp:48–49 Load/GetRef; header:29–37 per-group Ref payload. | Consumer pin/snapshot; derived GPU state follows revision. |
| ECS meshes | Component.h:528–541 Mesh/material strong Refs; Mesh.h:253–261 skeleton AssetRef. | M4 pins and M5 instance/document separation. |
| Animation | AnimationSystem.cpp:206/318 controller/blend refs; SkinningSystem.cpp:350 shader AssetRef. | Instance state stays consumer-owned; dependencies pin. |
| AnimationClipLibrary | Clip.h:125 static map<String,Ref<AnimationClip>>; Clip.cpp:238–248 insert-only; FbxParser.cpp:1821 raw clip insertion. | Remove registered-asset parallel strong cache; preserve owner for importer-only raw clips. |
| Lua | ScriptSystem.cpp:238–242 Load; ScriptEntity.cpp:497–525 identity; ScriptScene.cpp:58–59 Prefab Load/GetRef. | M1 query/M3 load/M4 pin; prototype state is not asset current. |
| Game UI | GameUI.cpp:261/1793 Widget Load,1237 Texture Load; UIRenderer.h:249–256 Material owners; Widget.h:165–170 texture caches. | Separate document/instance/generated-RT owners and asset pins. |
| Dropdown / texture preview | ObjectAssetDropdown.cpp:151 temporary GetRef then raw entry; TexturePreviewWidget.h:87 raw texture. | Verify Editor owner; no permanent Debug snapshot and no unowned borrow. |
| Audio | MiniaudioBackend.cpp:137–161 obtains Ref then source path; ma_sound voice lifetime is separate. | Explicit clip residency where needed; do not infer voice stop or file deletion from eviction. |
| BuildTool | BuildAssetGraph.cpp:333/484/695/1095/1149 DB + typed field extraction; no runtime Load for closure. | M1/M3 share typed extraction, retain CPU-only closure. |
| Player / SDK | PlayerApp.cpp:114–115 validation before Application,161 OpenScene,171 Play; ResourceMgr.cpp:572–581/2440–2478 manifest; NativeSdkConsumer runtime API. | Preserve strict cooked/alias behavior; migrate generated runtime owners and tests, do not remove capability. |

## Handler matrix (22 registered handlers)

Registration: ResourceMgr.cpp:603–624. Handler line numbers below are in Engine/Src/Assets/AssetHandlers.cpp.
All have authoring Save methods with document disk writes; DDC writes during Load are separate from authoring Save.
All final Catalog/Registry/Scene/Editor mutation belongs to owner integrate. Worker eligibility requires immutable inputs and verified construction safety.

| Handler / Load | Input and current side effects | Prepare / integrate split |
|---|---|---|
| Script 213 | document/source, resource declaration/header lookup | immutable source/parse; owner dependency publication |
| Sprite 618 | document, recursive Texture Load 626 | document; owner dependency Ref/pin and final object |
| SpriteAtlas 673 | document, Texture Load681, RegisterSubAsset703, generate missing GUID | document/sprite candidates; owner identity/group transaction |
| AudioClip 754 | document/source path; no playback/decode in handler | CPU description; owner publish; voice readiness is separate |
| Shader 806 | source/doc, Shader::Create817; compile/cache/GPU registry/PSO notification | immutable source/artifact; owner visible GPU instance and publication |
| ComputeShader 848 | source/doc, Create/defer_compile, global variant update map | immutable preparation; owner instance; retain deferred compile semantics |
| RayTracingShader 901 | source/doc, constructor Compile/state object | immutable source/artifact; owner GPU state integrate |
| Texture 940 | source/cooked/DDC; decode/fingerprint; DDC Store1056; Apply1090; SetImportSetting1111 | CPU decode/artifact; owner wrapper/Apply/import state/commit |
| Material 1149 | Shader Load1157/Texture Load1201; Construct/listeners/property router | immutable properties/dependencies; owner Construct/bind/publish |
| Skeleton 1352 | joints document + Rebuild; no direct GPU | CPU candidate; owner commit |
| Mesh 1646 / impl1410 | source/cooked/DDC/sidecar; Skeleton Load1476/1602; Apply1486/1513/1622; embedded registration1495/1641; Store1589/import state1642 | CPU import/geometry; owner dependencies/upload/embedded identity transaction |
| SkeletonMesh 1779 | same LoadMeshImpl + skinned buffers/Skeleton relation | same, keep exact skeleton lifetime |
| Prefab 1811 | PrefabAssetDocument + Physics validation; no ECS | CPU document; owner publish |
| Scene 1897 | document, Scene1910, entities1948, components/resources2004+, hierarchy2343+, HUD/Prefab2402 | worker document only; owner ECS at joined stable point; M5 shared restore |
| AnimationClip 2536 | source/cooked/DDC tracks; Store2675; AddClip2572/2595/2688 | immutable data; remove global-library mutation from candidate prepare |
| AnimationController 2786 | parameter/state/transition document | CPU candidate; owner commit |
| BlendSpace 2846 | samples/ranges and sorting | CPU candidate; owner commit |
| InputAction 2907 | action maps/context descriptions, no activation | CPU descriptions; owner publish/activation |
| Graph 2956 | nodes/links/comments/schema | CPU candidate; owner commit |
| StaticDiffuseProbeData 3006 | grid/revision/SH CPU data | CPU payload; owner publish; GPU derivation belongs to consumer |
| Widget 3062 | document validation and reflection tree construction, no UIManager registration | immutable document; reflection construction thread safety unproven, keep owner until verified |
| Vfx 3120 | DecodeVfxEffect document validation, no GPU instance | CPU description; owner publish; instances keep separate owner |

Mesh Save1727–1762 may write durable `.almesh` sidecars; Prefab Save1834–1894 validates/fixes document; Scene Save2416–2518 repairs identities and exports ECS.

## Thread and lifetime protocol

- EngineRuntime.cpp:93–161 InitializeBase: JobSystem acquire → Core::ThreadPool → GraphicsContext when enabled → ResourceSystem.
  InitializeProjectServices163–240 owns Physics/Script/Audio/UI/GameUI/SceneMgr. CPU-only base has no graphics; project services are separate.
- Application.cpp:904–944 LogicLoop and1059–1063 resource tick identify current owner-thread integration point.
  Bootstrap also dispatches Shader/Texture loads to JobSystem (ResourceMgr.cpp:695–718/775–790); M3 must migrate bootstrap too.
- Watcher events are coalesced with 150ms quiet interval and consumed by Tick (ResourceMgr.cpp:1198–1240).
- UnmountProject989–1087 waits TaskGroup, removes project state under lock, destroys retired vectors outside lock. Mount epoch validation is absent.
- BeginShutdown1136–1148 closes TaskGroup; Drain1150–1153 waits. EngineRuntime.cpp:328–345 drains resources/jobs/GPU/jobs;
  shutdown348–393 releases project services/resources before graphics, then worker pools.
- Scene::BeginUpdate951–954 only processes commands, not a global reader/job join. EndUpdate1240–1245 waits systems, flushes destruction, deletes pending entities.
  PrepareForRender/LateUpdate1252–1289 then update AS/GPU Scene. Entity.cpp:459–467 WaitForSystems and AnimationSystem.cpp:721–724 skinning join.
- RenderingData.h:85–113 ScenePrimitive has Mesh*/Material*/VB*/IB*; ViewRenderData239–250 contains raw-bearing CullResult, not owning snapshots.
  Strong owners usually remain in ECS components. M4 must retain exact Refs during existing extraction/command ownership.
- Scene.cpp:1722–1732 retains exited Play clone in retirement vector. RenderPipeline.cpp:169–177 joins recording then ReleaseRetiredRuntimeScene;
  Scene.cpp:1742–1749 actually deletes. SceneLifetimeReference.h:7–10 is weak identity only.
- CommandBuffer.h:231/GraphicsContext.cpp:176 transfers GPU owner sidecars. CommandBuffer.cpp:1101–1106 owns exact TLAS/VB/IB inputs.
  This is not proof that every raw Scene/Material/Texture borrow is protected.

## GPU readiness and retirement evidence

- GpuResource.cpp:781–785 / D3DContext.cpp:2285–2312: Apply/BeginCreation sets sentinel creation fence, publishes wrapper and enqueues upload.
  Apply return does not mean native resource created or copy completed.
- D3DContext.cpp:2484–2500 records Upload; actual post-submit callback assigns submission fence. D3DTexture.cpp:266–340 allocates/copies/transitions.
- GpuResource.cpp:822–857 IsReady: zero fence immediate, sentinel pending, otherwise actual GPU completion fence check; creation revision guards stale callbacks.
- Mesh.cpp:434–499 (skinned612–689) creates VB/IB and queues them separately; Mesh object construction is not GPU readiness.
- Shader.cpp:268–287 constructs/adopts/publishes D3DShader then notifies Ready variants; D3DShader.cpp:682–697 compiles in constructor.
  Compute Shader.cpp:1204–1215 mutates global update map; RayTracingShader.cpp:39–50 and D3DRayTracingShader.cpp:495 compile native object.
- Material.cpp:32–55 owns Shader Ref, changes Shader material set/listeners; SetTexture964–999 mutates bindings/router. Not a pure worker operation.
- AssetRegistry.cpp:200–224 sets kReady on Publish, with no GPU-fence test. ResourceMgr.cpp:1915–1923 registers handler result before dependencies/embedded subassets.
  This name does not prove target asset-consumable Ready semantics.
- GpuResourceRegistry::Release250–263 enqueues retirement; terminal attaches pending releases (D3DContext.cpp:1505–1512).
  GpuResource.cpp:76–105/641–701 requires CPU quiescence, invalidates generation, retains native owner until actual completed fence, then destroys outside lock.
  Main-only immediate recording is asserted in D3DContext.cpp:847–852. CPU join and GPU completion are distinct.

### Unconfirmed points / explicit blocking ownership

| Gate | Required evidence before that milestone can pass |
|---|---|
| M3 | Real Texture/Mesh upload-before-consume and synchronous Load semantics; shader/material side-effect affinity; bootstrap migration; callback affinity; immutable Widget construction. |
| M4 | Last-pin release with old Ref and in-flight commands, CPU payload and actual native retirement; raw extraction/binding ownership; AnimationClipLibrary migration; no final destruction under Registry lock. |
| M5 | Document load with no ECS/GPU side effect and two independent instances; instantiate only after ECS jobs and old render readers exit. Current ResourceMgr.cpp:1844–1850 explicitly rejects CPU-only Scene load. |

No core architecture change is proposed by these discoveries. Target ownership contracts remain intact.

## Validation and fixture status

See progress.md and task evidence JSON/logs for actual commands/results. Static source audit is not GPU or visual acceptance.
`Test/RunAssetStreamingBaseline.ps1` runs real existing executables in fresh F-drive directories with per-run TEMP/TMP, timeout and captured stdout/stderr.
Its median/max are fresh-process smoke wall time only; they do not measure load CPU time, DDC cold/hot behavior or payload reclamation.
Full required GPU/Editor/Play/package/cold-hot/payload baseline must still be completed before M0 PASS.

## Approved prerequisite results

B01 now clears the legacy clip library at the existing drained ResourceMgr release boundary before Allocator shutdown. M2 must still migrate/remove that cache. B02 now preserves explicit Engine/Project shader source URI identity through cook, recipe lookup and strict manifest verification, including Unicode and lexical aliases. Missing keys, variant types, hashes and root containment remain required. Exact validation and accepted baseline locations are in progress.md.
