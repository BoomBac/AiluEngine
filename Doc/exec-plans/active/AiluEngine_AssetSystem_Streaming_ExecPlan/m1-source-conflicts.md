# M1 source conflicts and minimal adjustments

## C01 — Owner-only catalog versus legacy worker mutation (user approved 2026-12-04)

- Contract: README Thread & commit protocol and M1 require owner-thread catalog mutation. M1 also defers the new asynchronous pipeline to M3.
- Source: ResourceMgr.h:575–605 dispatches LoadAsync directly through TaskGroup; its Load invokes ResourceMgr.cpp:1921 RegisterAsset.
- Source: ResourceMgr.cpp:693–719 and 773–857 dispatch shader/texture/mesh bootstrap Load on JobSystem workers and join them.
- Source: ResourceMgr.cpp:1250–1254 dispatches legacy async tasks to TaskGroup; ImportResourceAsync at 2994–3005 feeds this queue.
- Conflict: attaching the new owner-only catalog to RegisterAsset without changing these callers violates the contract; a mutex does not establish owner affinity.
- Proposed minimum: during M1–M2 execute bootstrap asset loads on the existing owner; send legacy LoadAsync/import work and callbacks to the existing owner tick queue. Retain non-asset worker facilities and existing shutdown drain. M3 replaces this temporary serial execution with immutable worker prepare and owner commit. No new queue abstraction, cache, singleton or compatibility layer.
- Observable temporary change: bootstrap may take longer; asynchronous asset callbacks run on owner tick. No current direct LoadAsync call sites were found outside its declarations/definitions.
- Validation: owner mutation rejection smoke; deferred callback/normal shutdown checks; existing asset load/save/reload, no-project and Editor/Player smoke.

### C01 runtime continuation — render workers consume prepared identity

- Native evidence (2026-12-04): Editor published its automation session but frame startup exited 1 with the Catalog owner diagnostic. Capturing C++
  exceptions (`0xe06d7363`) against the matching Engine/PDB identified six actual owner-check throws. One was `UIRenderer::Record/SubmitBlock:1572` ->
  `Material::SetTexture:970` -> `ResourceMgr::GetOrCreateAssetHandle<Texture>:220` -> `AssetDatabase::Find/CheckOwner`; five were GpuCommandWorker recording
  jobs -> `D3DContext::ProcessGpuCommand:2615` -> `CommandRecordingContext::FindMatchPSO:1092` -> `D3DGraphicsPipelineState::BuildRequest:162` ->
  `GetAssetPath/GuidToAssetPath:2163` -> Catalog. Player independently logged the same owner violation on RenderThread.
  Evidence: `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/M1/debug-owner-catalog/debug_events.jsonl`, `command.json`, `debug_owner.py`.
- The existing Registry lacked a noncreating GUID lookup. Add only `AssetRegistry::FindHandle`: under its existing mutex it returns an existing slot handle
  or an invalid handle. Off-owner facade handle requests use this lookup with the canonical GUID already supplied by the published object/owner; they do
  not access Catalog, canonicalize aliases, create a slot or publish metadata. Owner requests retain Catalog canonicalization and slot creation.
- ShaderAssetHandler/ComputeShaderAssetHandler explicitly pass their exact `context._asset_path` through existing Create/constructor calls. Concrete D3D
  shaders retain this immutable compilation input; graphics snapshots carry its value, graphics PSO requests copy the retained snapshot value, and compute
  capture lambdas copy the concrete shader's value. No worker queries Catalog or guesses another document by replacing the source suffix. Non-asset shaders
  retain an empty provenance input. This is version provenance for Recipe/diagnostics, not an identity index or a second metadata authority. Rename can leave
  retained requests with their earlier URI as before; existing stale-Recipe/content-revision checks remain the boundary, with no PSO/rename protocol expansion.
- The same concrete audit found EditorApp::LoadEditorResource still dispatching asset loads to workers. Execute these existing bootstrap loads on owner
  under approved C01; explicit engine-domain URIs are preserved. Render workers, UI job joining and multithread rendering remain enabled.
- Minimum pending validation: the existing ResourceRegistration CPU smoke now checks worker existing-handle resolution plus unknown GUID noncreation;
  run it once. Run the mandatory native Editor/Player correctness checks; for provenance, one isolated Editor Recipe capture with the existing fixture's
  project shader document referencing engine source must retain `project://Fixture/Shaders/S.alasset`, rather than an engine sibling inferred from HLSL.
  No new full GPU/performance suite is required by this correction. No owner check was weakened and no exception was swallowed.

## C02 — URI configuration precedes ResourceMgr construction (resolved without initialization-order change)

- Original source: EngineRuntime.cpp:120–147 creates GraphicsContext and output before ResourceSystem construction at 150. Before C02, Application configured static ResourceMgr roots before InitializeBase.
- CPU ShaderCook tools can resolve source paths while ResourceMgr::TryGet()==nullptr (M0 ShaderCookUriSmoke).
- A storage migration cannot silently introduce a new global storage owner or keep two independent root authorities. The explicit context correction below preserves this boundary and the existing initialization order.

- Runtime evidence (2026-12-04): the final combined Debug build passed, but the real offscreen no-project GPU smoke crashed before ResourceMgr construction.
  Native debugger first/second-chance stacks both report `0xC0000005`, read address `0x70`: `std::filesystem::path::empty` ->
  `GraphicsPipelineStateMgr::Init` (`GraphicsPipelineStateObject.cpp:135`) -> `GraphicsContext::InitGlobalContext` (`GraphicsContext.cpp:52`) ->
  `EngineRuntime::InitializeBase` (`EngineRuntime.cpp:125`) -> `Application::Initialize` (`Application.cpp:330`) -> `EngineRuntimeBaseSmoke.cpp:270`.
  Evidence: `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/M1/debug-no-project-gpu/debug_events.jsonl` and `debug_runtime.py`.
- Audit omission: PSO startup formerly read static `ProjectLibraryRootPath`/`HasRuntimeManifest`; after C02 removed those static root authorities, the getters
  correctly delegated to the unique Storage, but this pre-ResourceMgr consumer was missed. The crash is an initialization dependency, not worker Catalog access.
- Minimum correction: preserve GraphicsContext -> ResourceMgr initialization order. EngineRuntime passes the existing initialization config's project Library
  path (empty without a mounted project) and `!read_only && runtime_manifest_path.empty()` explicitly through GraphicsContext to PSO initialization. PSO creates
  its existing Recipe cache from these inputs and performs no ResourceMgr lookup. The standalone PSO smoke passes an empty path and `false` explicitly.
  No extra Storage, global root, configure wrapper, owner/thread change or lifetime-order change is introduced.
- Validation: failing native stack captured against the current Engine/PDB; declaration/caller and CRLF/160-column/diff checks accompany the source correction.
  The combined build plus no-project GPU, Editor and Player correctness runs remain pending; this correction is not a GPU acceptance result.

- Window startup evidence (2026-12-04): after the no-project GPU smoke passed, native Editor startup hit `0xC0000005`, read address `0x20`, before publishing
  its automation session. Both exception chances show `AssetStorage::FindMount` -> `Resolve` -> `ResolvePath` -> `ResourceMgr::GetResSysPath:297` ->
  `WinWindow::Init:338` -> window constructor/factory -> `Application::Initialize:300` -> `EditorApp::Initialize:142`.
  Evidence: `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/M1/debug-editor-final/debug_events.jsonl`.
- The two active pre-runtime window dependencies were the title/app icon paths in WinWindow. Application now passes its existing explicit runtime engine root
  (or the development engine root selected from GetAiluRoot) plus `Icons` through the existing WindowFactory/WindowProps. WinWindow loads those native paths
  directly. Later floating/test windows without an explicit directory reuse the existing main HWND's native icon handles; no ResourceMgr/storage lookup is needed.
  A standalone window without either input retains the OS default icon. This adds no root authority, Storage instance, lifecycle phase or compatibility overload.
- Validation for this additional correction: all WindowFactory callers and active platform ResourceMgr path consumers are statically audited. Combined Debug and
  native Editor correctness acceptance remain pending; the previous GPU result does not establish successful windowed Editor startup.

- ImGui bootstrap evidence (2026-12-04): the window-icon correction built successfully, but native Editor still failed before session publication.
  Both debugger exception chances show `0xC0000005`, read address `0x20`: `AssetStorage::FindMount` -> `Resolve` -> `ResolvePath` ->
  `ResourceMgr::GetResSysPath:297` -> `ImGUILayer::ImGUILayer:71` -> its delegating constructor -> `Application::Initialize:318` -> `EditorApp::Initialize:142`.
  Evidence: `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/M1/debug-editor-window-final/debug_events.jsonl`.
- Earlier audit omission: inspecting only GraphicsContext's ImGuiRenderer constructor did not cover Application's earlier direct ImGUILayer construction.
  The latter loaded its CPU font through ResourceMgr before Storage existed. ImGUILayer now requires an explicit native engine root; Application supplies
  the same local initialization root already used for its window icons and no-project resource config. The later handoff construction explicitly supplies
  the active Storage's engine root. Font file, 14-point size, styles, theme behavior and ImGui/ImPlot/backend ownership stay unchanged.
- Complete pre-Storage call-order audit for the current Application entry:
  - Enum registration, Allocator/scratch setup, RawEventQueue, TimeMgr and logging: metadata, memory and clock/file log setup; no asset path resolution.
  - ProjectManager/OpenProject or OpenRuntimeProject, Project document/settings validation, config directories and EngineConfig deserialization:
    native project/config inputs only; no ResourceMgr resolver. ProjectSettings validation only normalizes local layers/tags/collision masks.
  - WindowFactory/WinWindow and WinInput construction: explicit native icon directory (or existing main HWND icons); no active ResourceMgr path consumer.
  - InputSystem and WinInputBackend keyboard/mouse/gamepad creation: local devices and input registration; no asset loading.
  - LayerStack construction is local ownership setup. ImGUILayer's only asset-path consumer was the constructor font; OnAttach/OnDetach are empty.
    Both Application constructor call sites are migrated. Backend Win32 initialization consumes the already-created HWND.
  - EngineRuntime's pre-resource Physics3DRuntime initializes Jolt/allocator/scratch/jobs; JobSystem and ThreadPool initialize workers without asset work.
  - GraphicsContext creates D3D/command/resource/frame pools and ImGuiRenderer; PSO Recipe configuration is explicit from the prior correction.
    ImGuiRenderer creates only its descriptor/backend state. Native swapchain or offscreen output construction precedes ResourceMgr as before.
  - ResourceMgr construction establishes its existing instance; its Initialize configures the sole Storage before resolving asset locations.
  These findings come from the actual initialization bodies and their project/input/bootstrap callees, not a Platform-only text scan.
- Static validation covers every ImGUILayer construction/declaration and the audited pre-Storage path consumers; combined build/native startup remains
  pending. No compatibility constructor, new Storage/global root, initialization-order change or visual acceptance claim is introduced.
