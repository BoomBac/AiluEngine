# M0 audit (2026-12-02)

Baseline commit: `b4f09f65af4571fefa3fd5502ea5b9673e08d3e9`. Dirty baseline (including memory payload, shader/material, UI and generated changes) preserved in `F:/AiluEngine/TestArtifacts/ObjectIdentity/20261202/baseline.patch` and `baseline-status.txt`. Full source callsite inventory: `baseline-audit.txt` in that directory. Debug preset uses F:/AiluEngine/build/debug; Player enabled. No baseline compilation.

| Location | Domain / consumer | Action |
|---|---|---|
| Objects/Object.h:33-48; Object.cpp:9-109 | mutable u32 ID, duplicate identity hash, unsafe registry | private const ObjectId; explicit special members; synchronized non-owning index |
| Render/Shader.cpp:261-312; Shader.h:257-284,403 | 6/3/32 legacy encoding and shader-only counter | delete in M1; explicit shader/pass/variant recording |
| GraphicsPipelineStateObject.h:88-89; D3DGraphicsPipelineState.cpp:159-160 | Shader Object IDs | ObjectId; canonical PSO/runtime snapshot identity unchanged |
| Shader.h global variant map; Material.h shadow cache | Shader instance keys | full-width ObjectId |
| ResourceMgr.h ResourcePoolLut/object maps/Get; ResourceMgr.cpp reload removal set | instance lookup, runtime resource lookup | ObjectId throughout; asset GUID/handle untouched |
| Texture.h/.cpp RenderTexturePool; SkinningSystem SkinCacheKey | texture / mesh instance keys | ObjectId throughout |
| SceneRenderPreparation / Renderer / FrameResource / RenderPipeline / PickPass | scene/material/texture instance HashCode | replace with ID; audit key widths |
| ResourceBrowser.cpp:434; EditorMain.cpp:92 | displayed/JSON runtime texture/Object ID | full-width format; JSON decimal string |
| Camera.cpp:298,807; CameraTemporalHistorySmoke.cpp:295-329 | distinct instance and temporal identity | preserve RuntimeId semantics; strengthen ObjectId assertions |
| Mesh.h:107; Material.h:158 | Mesh default move unusable (atomic GPU base); Material move can register/allocate | explicitly delete unused Mesh move; remove Material ctor noexcept; preserve Material assignment identity |
| EditorLayer example Vector<Object> | value instances, no stable identity consumer | new identity on relocation; no owner conversion required |
| Object.gen.cpp:11; AiluHeadTool.cpp:839,964 | static Type/Enum owners can predate lazy registry | establish Get dependency in generated owner initializer before destructor registration |
| Type.h:247 | Alive probes unknown addresses | locked pointer set, never dereference probe |
| ObjectRegister reference edge API | no production, test or binding calls | delete graph/maps/comparator, no replacement API |
| Application.cpp:246,490; standalone test Shutdown calls | obsolete allocator-owned registry lifecycle | remove; function-static standard-storage registry |
| ShaderInterop _ObjectID / ECS / CaptureObjectId / GPU Registry / Camera RuntimeId / PsoKey | independent identity domains | retain |

Registry lifetime: generated function-static Type unique_ptr is initialized before Type/Object construction, so merely creating Registry in Object ctor is insufficient. The minimal generator change initializes the Registry in the owner initializer itself (also Enum owners), ensuring reverse destruction ordering without leaks, explicit shutdown, allocator dependency or a reflection lifecycle rewrite. Clients must release Engine objects before unloading Engine; plugin unload retains existing owner-thread contract. Built-in raw Type metadata retention is pre-existing and out of scope.

Regression entry points verified in Test/CMakeLists.txt: CameraTemporalHistorySmoke, ShaderPsoIdentitySmoke, MaterialShaderLifetimeSmoke, AssetPathSmoke, InspectorMultiEditSmoke. New CPU ObjectIdentitySmoke will cover construction failure, special members, concurrent registry use, high-bit negative lookups, reflection and current serialization. M1 uses static gate; M2 aggregates Debug build; M3 reuses its artifacts.

M0 gate: PASS (source audit only).
