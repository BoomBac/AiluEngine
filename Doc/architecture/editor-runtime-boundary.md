# Editor and Runtime Boundary

## Purpose

本文档描述当前 Editor 与 Engine runtime 的依赖边界。

主要入口：

- `Editor/Inc/EditorApp.h`
- `Editor/Src`
- `Engine/Inc`
- `Player`

## Dependency direction

基本原则：

```text
Editor
  ↓
Engine
```

而不是：

```text
Engine
  ↓
Editor
```

Engine 中的 runtime subsystem 不应 include 或调用 Editor concrete implementation。

## EditorApp

`EditorApp` 继承 `Application`。

因此 Editor 使用与 Player 相同的基础 runtime lifecycle，再增加：

```text
EditorLayer
SceneLayer
Scene camera/controller
FileWatchService
ResourceReloadService
EditorAutomationService
AutomationPipeServer
Editor config
```

Editor-specific lifecycle 应在 Editor 层接入，而不是让 EngineRuntime 知道 Editor UI。

EditorApp 的应用编排保留在 `EditorApp.cpp`；`Launcher/EditorAppLauncher.cpp` 实现 Launcher 控件、最近工程、模板创建和键盘导航，
`Launcher/EditorAppProjectHandoff.cpp` 实现异步预检、分阶段项目交接、工作区服务与回滚。状态、线程和 delegate 仍由同一个 EditorApp 持有，
Finalize 继续先取消/join Launcher 工作并退订回调，再退出工作区和 Application；职责拆分没有增加独立 Controller owner。

EditorApp.h 仅前向声明借用的 EditorLayer 和由 Scope 持有的 EditorLogService、ConsoleCommandRegistry、EditorTaskService；
服务构造与异常清理所在的 EditorApp.cpp、析构所在的 EditorAppProjectHandoff.cpp 以及实际调用者包含完整定义。
文件监控、Progress、JobGroup、AutomationPermissionSet 与 Launcher 工程数据继续按值持有其真实契约。
ProjectBrowser.h 保留，因为 RecentProjectEntry 与 ProjectPreflightResult 是成员值类型；这些头边界不改变服务初始化或 shutdown 顺序。

EditorMain 在没有用户参数的情况下进入 UI-only launcher 启动路径；`--launcher-shell` 是该路径的验证入口。
基础 Window、图形上下文、Engine/Editor 资源与原生 UI 初始化后，EditorApp 显示项目浏览窗口，不创建 Project、Scene、Camera、
RenderPipeline 或工作区服务。`RecentProjectStore` 只读写 Editor 用户级 Launcher.json；`PreflightProject` 读取工程描述并返回校验结果，
不调用 `ProjectManager::OpenProject`、不创建项目目录，也不改变当前工程。当前打开操作可保留一个预检成功的请求；实际工作区交接仍由后续 Editor 生命周期阶段消费。
启动场景预检与工作区解析都支持资源目录相对路径、`project://` URI、绝对路径，以及带 `_asset_directory` 前缀的旧路径；
例如 `Assets/scene/empty.almap` 不会重复拼成 `Assets/Assets/scene/empty.almap`。预检不改写工程描述。

Launcher 的 New Project 菜单从 `Engine/Res/ProjTemplate/templates.json` 读取模板，创建时将用户选中的 ID、父目录和项目名传给 Engine 的 `ProjectTemplate` API。
创建器校验相对路径，在同一父目录暂存文件，生成项目 GUID，保留有效的模板项目设置，缺省时生成默认设置。若模板含资源登记种子，创建器将其安装到新项目的 Library，保留模板内资产 GUID。校验通过后发布为目标目录。
创建成功后 Launcher 将新项目路径填回选择页，用户点击 Open Project 进入工作区。

Editor 默认把布局、主 Widget 实例和 Editor/Engine 配置保存在 `%LOCALAPPDATA%/AiluEngine/Editor/`。首次打开会读取仓库布局和 Widget 作为初值，默认配置也可继承旧可执行文件旁的配置。
Launcher 与项目均支持 `--editor-user-dir <目录>`，用独立的配置、布局、相对日志和最近项目记录启动。项目自身的资产及会话文件仍随项目保存。
显式 `--dock-layout` 优先。未指定用户目录的 `--e2e-capture` 沿用运行器在可执行文件旁准备的布局。Editor 退出时保留已有 PIX 捕获文件。
资源管理器退出时的自动场景与材质保存仅作用于项目域。加载引擎内置材质进行预览或运行后关闭工作区时，内置文件仍作为只读输入。

## Test harness boundary

`AILU_ENABLE_EDITOR_TEST_HARNESSES` enables acceptance drivers only in Debug `Editor.exe`. Production Release and RelWithDebInfo Editor builds exclude
`AutomationBatchRunner`, `E2EGameAcceptance` and the application test driver, and reject their batch/E2E/physics validation CLI modes.
The explicit `EditorTestHarness` executable is excluded from the default build and supports these CLI modes in every configuration. The optimized
`build-benchmark` preset targets it; `E2eBenchmark.py` requires that target for optimized Editor runs while still accepting Debug Editor.
The test executable has its own generated build identity; shared Editor code accesses it through the existing Editor identity contract.

`EditorMain` depends on `Automation/EditorTestHarness.h`, a small application lifecycle interface implemented in `Test/EditorTestHarness.cpp`.
It creates acceptance observers after Editor initialization, drains captures and removes observers before application finalization, then checks
shutdown-only telemetry. Production Editor/Engine source does not include files from `Test/`. Debug picking acceptance lives in the Editor automation
module and is used only by the conditional batch runner. Capture PNG validation uses Engine's CPU-only `TextureImporter::DecodeRgba8`, which preserves
raw RGBA8 values without sRGB conversion; no second `STB_IMAGE_IMPLEMENTATION` is compiled into Editor.

Automation discovery includes input schemas, trusted permissions and run-mode metadata; the unused output-schema field and unregistered specialized
adapter table are removed. Resolution uses component descriptors followed by reflection. Request JSON permission flags remain ignored: the host grants
permissions, and client test payloads do not send legacy `allow_write`/`allow_destructive` fields. Memory summary callers use `memory.stats`.

## Editor-only data

以下类型的信息通常应位于 Editor：

- dock/window state；
- selection；
- inspector state；
- timeline UI；
- asset browser UI；
- scene view camera control；
- editor automation presentation；
- drag/drop UI；
- editor-only render pass。

如果某功能在 Player 运行时不需要，应先问是否真的应该放 Engine。

## Entity Inspector selection and edits

`WorldOutline` publishes its multi-selection to Editor `Selection`. `ObjectDetail` filters valid entities,
shows the intersection of their registered components, and rebuilds on selection, active scene or scene
structure changes. `ComponentEditorContext::_entities` is the selected target snapshot; `_entity` remains
available to single-entity editors. `ComponentEditorRegistry::CreateEditor()` retains editors with native
multi-edit support and otherwise uses `MultiComponentEditor`; existing single-selection editors remain.

The single-camera Inspector binds its header enable switch, projection type, near/far planes, aspect, orthographic size
and editable vertical FOV to the same fields and Undo/Redo commands as multi-selection. Its custom layout controls when
size and FOV appear. In physical focal length mode it shows the computed vertical FOV as read-only.

The multi-editor uses explicit schemas for custom components and reflection bindings for generic components.
It reads every selected entity before showing a field, indicates mixed boolean/enum/asset/scalar values,
and writes absolute values only to that field (one axis for vectors). Script properties intersect by asset,
name and value type; Collider2D shapes and material slots intersect by index and compatible field type.
Subtype-specific fields require compatibility on every target. Component enabled state supports multi-edit;
persistent identity and hierarchy relationships remain read-only. Schema signatures detect dynamic changes
without recreating all bindings every frame. Popup callbacks reject changed selections and expired panels.

Transform supports per-axis mixed values and absolute local-coordinate multi-edit. Its commands retain
weak Scene ownership and entity GUIDs, resolve components for each application, and use existing setters
plus interpolation reset and scene dirty tracking. Live input changes become one command on Return,
focus loss, drag release or panel destruction. `EditorCommandManager::BeforeHistoryChange()` lets an active
edit commit before Undo/Redo. Generic property commands also retain weak Scene ownership and entity GUIDs,
and own value snapshots (including coupled animator state and dynamic arrays), never component addresses.
Material parameter snapshots retain their original asset so reassignment cannot redirect Undo. UI input
constraints do not clamp restored snapshots. Serialized changes mark the scene/material asset dirty;
runtime probe/bake/spawn actions stay transient. Existing component serialization coverage remains unchanged.
Raw SceneMgr-owned play-mode copies retain direct editing without runtime pointers in Undo. Multi-selection
component add/remove, entity enabled state and Prefab actions are currently unavailable.

`EditorCommandManager` is the single Editor Undo/Redo history. Inspector property/transform/physics
commands, Scene Settings, Scene Streaming, Foliage, Transform Gizmo, asset editors and Automation share one
stack; the former `CommandManager` / `g_pCommandMgr` / `ICommand` system has been removed. Editor
shortcuts and panel Undo/Redo actions route to `EditorCommandManager`; `EditorApp` explicitly clears it
before Engine teardown so retained command snapshots release Asset/Scene resources. Custom component
editors use `ComponentEditSession` / `ComponentStateCommand` to capture component or material snapshots,
coalesce continuous edits until Return, focus loss, drag release, color-picker close, field switch, history
navigation or panel destruction, and restore through weak Scene lifetime plus entity GUID. Serialized
component/material edits mark the Scene or material asset dirty; runtime probe/bake/diagnostic actions stay
transient. Components without a custom editor still use `ReflectedPropertyPanel` for single selection.

## Runtime-facing extension

Editor 经常需要驱动 Engine，例如：

- mutate Scene；
- import/reload Asset；
- request render capture；
- add Editor render feature/pass；
- control preview camera；
- inspect reflection data。

正确方向是 Engine 暴露足够的稳定 API/extension point，Editor 调用这些 API。

不要为了 Editor 方便在 Engine 中加入对具体 Editor class 的反向引用。

## File watching and reload

EditorApp 当前拥有 file watcher/reload integration。

这意味着“检测外部文件变化”是 Editor-side concern，而 runtime asset publish/reload core 可以继续位于 Engine。

保持：

```text
Editor detects / coordinates
→ Engine asset system applies runtime update
```

比让 AssetSystem 直接依赖 Editor watcher 更清晰。

## Editor rendering

### Editor theme application

`EditorConfig` stores the active preset ID and the EditorStyle/UITheme file paths. Old configurations without these fields
retain the Dark default. `Widgets/EditorTheme.cpp` coordinates startup, Preferences, Style Theme Editor and file reloads:
it reads both files into temporary objects, overlays missing fields on the preset defaults, validates them, and then publishes
to the existing `g_editor_style` and `g_editor_ui_theme`. JSON colors pass through the existing sRGB serializer. Object and
key/value-array named-style maps are accepted locally without changing Engine serialization.

UITheme 保留全部反射命名样式表，包括当前没有内置调用方的表，以支持旧文件与自定义主题 roundtrip。
程序化命名样式 setter 只保留实际使用的 Button 与 ElementVisual 两类；其余控件继续通过原有 direct style/local override 和主题 JSON 加载路径取值。

The canonical `Dark` and `Light` presets now use the B1 design. Dark pairs `EditorStyle.json` with `UITheme_Dark.json`;
Light pairs `EditorStyle_Light.json` with `UITheme_Light.json`. Preferences exposes only these two choices; a missing theme
configuration starts with Dark. Configurations and automation callers must use Light/Dark and the canonical stock paths
directly; there is no historical preset-name or stock-path migration. Explicit custom file paths are loaded as supplied.
Named styles `Editor.IconButton`, `Editor.ToolbarButton`, `Editor.PropertyInput`, `Editor.SectionHeader`,
`Editor.SecondaryTree` and `Editor.AssetTile` provide reusable compact variants without new global color fields. Custom paths are tracked by
EditorApp's file watcher. Reload compares canonical case-insensitive full paths against the active pair. File watching retains
the existing focus-regain polling behavior. A rejected file retains both active objects and their paths.

Theme publication invalidates layout and paint on every registered Widget descendant, including hidden/floating content,
without changing OnDemand or texture-cache modes. EditorLayer and Dock controls synchronize their shell colors through their
normal update paths; the toolbar applies its shell background through explicit style overrides.
EditorStyle separately controls window-title, ordinary-panel-tab and Workspace-tab heights. Missing JSON fields retain
20px titles/tabs and the legacy 1px overlap; B1 uses 32/32/34px with zero overlap, a 40px toolbar and 24px status bar.
DockTab derives Workspace semantics from its host's `kKeepTabBar` flag and forwards its height to IDockTabItem.
DockWindow and DockNodeTabItem share ContentOffset; RenderView/SceneView/AssetBrowser use TitleContentOffset instead
of a fixed title constant. Geometry changes notify existing size listeners even when the outer window size is unchanged.
The toolbar uses three Canvas groups with the playback group centered on the full window. Existing Open/Pause actions
are placeholders and their toolbar controls are disabled; Play/Stop/Save retain their existing callbacks.
Debug read-only `editor.chrome` reports actual arranged Widget/element rectangles for capture validation.

Debug automation `editor.theme_preview` opens a transient popup of real UI controls for state/pixel validation. UIManager
owns the popup and its temporary data source; it adds no persistent Dock window. Programmatic fixture states are not
evidence of native mouse/keyboard interaction acceptance.

### Panel refresh during Play mode

Play-mode runtime mutation must not be treated as an authoring edit by Editor panels. Script-driven transforms bump
`Scene::EditRevision` on every write, so a panel that rebuilds its whole content on each edit-revision change turns a
running game into per-frame panel rebuilds: with 183 entities the World Outline needs 20–58 ms per frame, which dropped
a playable scene from 111 fps (idle) to 17 fps (moving). Panels therefore follow `StructureRevision` (entity
create/destroy/reparent) during Play mode and only use `EditRevision` for content refreshes outside Play.
`WorldOutline::Update` implements this rule; new panels that watch scene revisions must do the same.

### Optional ImGui build capability

`AILU_WITH_IMGUI` controls Engine's ImGui implementation and backends at compile time. Editor builds require it;
`AILU_BUILD_EDITOR=OFF` permits a runtime-only build. The Debug `debug` and `player-debug` presets share the
`F:/AiluEngine/build/debug` CMake tree and one ImGui-enabled Engine target; Player executable/package output remains
under `F:/AiluEngine/artifacts/player`. Packaged Player initializes `Application` with `kPackagedPlayer`, which skips
creation of `ImGUILayer` even when the shared Engine includes ImGui support. The Release `player-release` preset remains
a separate runtime-only configuration with Editor and ImGui disabled, and its Engine DLL is not shared with Editor.

With ImGui disabled, Application does not create its layer or dispatch ImGui input/frame calls, GraphicsContext
does not initialize its renderer, and WinWindow/DX12 omit backend input and rendering. ImGui, ImPlot, ImGuizmo,
ImNodes and the Engine ImGui implementation sources are excluded. Runtime UI clipboard access uses the Win32
`Clipboard` platform service and does not require an ImGui context. This service expects the UI thread's active
window when writing, uses UTF-8 at the Engine boundary and CF_UNICODETEXT in Windows.

Native runtime text still requires the MSDF font atlas. `BuildPipeline/RuntimeSupportFiles.h` explicitly lists
AssetSystem's initialization files (font atlas, primitives, default material, LUT/noise/terrain inputs), independently
of the project GUID closure. PackageBuilder stages and verifies them as runtime support, failing if a source is absent.
This list is a compatibility contract for the current eager initialization, not a general copy of Engine/Res.

### Static package verification adapter

CPU-only package verification uses Engine's `PackageVerifier` directly. `Editor/BuildPipeline/BuildVerification` reads completed reports. Editor Build still launches AiluBuild
through its existing task service; CLI, candidate and adapter use the same backend and additive verification report. The UI reads that report on
task completion, requires three passed static phases with runtime `not_run`, and resolves the suite's exact Player.exe. It does not scan arbitrary
executables or perform another full package hash on the UI thread. Existing status text states runtime remains unverified. Default Build does not
launch Player; the existing explicit Build and Run/Run action remains separate. No new runtime service, thread owner or Engine-to-Editor dependency
is introduced. See [build identity and static verification](build-identity.md) for report paths, legacy semantics and read-only boundaries.

Editor-specific rendering，例如 picking/debug overlay，可通过 Engine rendering data 和 feature/pass extension 接入。

Engine Renderer 不应硬编码 Editor type。

In edit mode, the active GameView selects the active scene's main camera for the existing primary render output;
returning to SceneView restores the editor scene camera. GameView displays the no-main-camera message in either mode.
Hidden SceneView panels unregister their selected-camera preview so it cannot redirect the GameView camera into a preview RT.
Play mode retains runtime scene/camera selection and simulation behavior.

Selected-camera previews retain their output RT between renders. RenderPipeline schedules the preview only after
selection/target changes or a change in the active Scene ID/EditRevision; the main SceneView camera remains per-frame.
This uses editing revisions, not the persistent unsaved flag; changes that bypass MarkEdited/TouchStructure do not refresh
the preview. Preview temporal effects therefore advance only on requested refreshes.

UI layout invalidation propagates upward even when the source or an intermediate ancestor is already dirty.
Hidden elements can retain local dirty state while visible ancestors complete layout; local dirtiness is not evidence
that ancestors were notified. Explicit downward invalidation visits the full subtree independently. Visibility changes
use the same hierarchy/layout invalidation path, so newly shown children are arranged before normal painting.

## Widget paint and texture caches

Editor Widgets retain the Engine UI paint invalidation chain and per-frame geometry buffers. Geometry remains the default;
optional texture caching changes draw submission, not Dock/business Tick or Scene rendering.
DockTab synchronizes its active item's rect before Update, including nested tabs whose outer node rect is unchanged;
hidden tabs defer business updates and receive current bounds when active. The experimental Editor switch
opts in toolbar/status, Dock title/tab bars and selected WorldOutline/Inspector/AssetBrowser content Widgets. It does not opt in
SceneView/GameView, Popup or arbitrary plugin content.

`Widget::SetTextureCacheMode(kTexture)` requests a persistent local sRGB RT. UIRenderer validates the actual DrawNodes and
falls back to Geometry for untracked RenderTexture/backdrop reads, unknown materials, untracked image dependencies, depth
outputs or invalid/oversized bounds. Standard UI/color/image geometry and the established font shader are supported; images
require an owner revision contract through Widget::SetTextureCacheImageRevision. AssetBrowser supplies PreviewRevision for
published static preview RTs; it still rebuilds content when previews change. Upload revisions additionally invalidate cached
pixels after texture/font reuploads. Live RenderTextures without an audited owner revision still fall back to Geometry.
Existing `InvalidatePaint`, size/position and output changes dirty the texture; moving or changing its composite material also
forces repaint. Prepare owns resource selection and submission snapshots; Record uses the snapshotted origin/material mode
and updates renderer-owned validity. RenderPipeline waits for its UI recording job before submission/frame advancement.

Cache-only UI/font shaders accumulate alpha with `Src,OneMinusSrc,One,OneMinusSrc`; the transparent RT therefore stores
premultiplied RGB and coverage. Composition uses `One,OneMinusSrc,One,OneMinusSrc`. Shader metadata accepts optional four-factor
Blend syntax (color source/destination, alpha source/destination); existing two-factor shaders preserve their alpha state.
Fractional Dock bounds are enclosed by integer pixel edges to preserve sample centers. Local projection and clamped scissor subtract the cache origin, while the composite quad remains in window coordinates.
UI DrawNode scissors encode `(left, top, right, bottom)` in `Rect.left/top/width/height`, matching DX12 `ToD3DRect`.
Cache translation subtracts its origin from all four endpoints, clamps them to the target and keeps right/bottom as endpoints;
it must not add left/top to the width/height fields or convert the result back to extents. Viewport Rect fields still use extents.
The experimental opt-in is stored in `EngineConfig::_enable_editor_widget_texture_cache` (default false), loaded from
`Editor/EngineConfig.json` before Dock creation and reapplied after layout restoration. The Reflector checkbox edits this
configuration directly; normal Application finalization saves it with the other EngineConfig properties. Individual Widget
modes remain runtime-only. `AILU_EDITOR_UI_TEXTURE_CACHE` is a process-local profiling override (0 = Geometry, 1 = opaque
toolbar only, 2 = expanded texture caches); it does not change the persisted preference.
The historical `kOpaqueTexture` toolbar trial remains available; default Geometry and
unsupported-content fallback remain available for comparison. Live visual/performance acceptance is tracked in the active CPU ExecPlan.

Reflector visibility alone preserves normal Widget update scheduling and texture caches. Its opt-in
`Visualize paint dirty state` mode snapshots paint dirty state, forces visible Widget updates and falls back to Geometry;
the Reflector displays this measurement caveat. Selection highlighting is drawn separately and remains available with caches.
Closing the Reflector disables dirty visualization. These debug flags are runtime-only and are not serialized.

## Automation

Editor 当前已有 automation service/pipe。`EditorAutomationRegistry` 是 automation method 的唯一注册源；`Invoke` 是唯一执行
gateway，先检查可信 `AutomationPermissionSet`，再按 `AutomationSchema` 校验必填参数、嵌套 object 字段、enum 与 range。
方法声明的 `EAutomationPermission` 区分 `read_only`、`safe_write`、`destructive_write` 与 `external_effect`；请求 JSON 中的
`caller`/`interactive` 仅用于审计和交互语义，历史 `allow_write`/`allow_destructive` 字段被忽略，不能提升权限。

`EditorAutomationService::Submit` 必须由调用方显式传入 host-issued policy。外部 named pipe 的 policy 由 `EditorApp` 在启动时
确定，默认 read-only；只有显式 `--automation-grant=safe_write,destructive_write,external_effect`（或 `all`）才授予对应效果。
本地 Editor Terminal 与经过 Preview/Apply 的内置 AI 是可信交互界面，使用显式 full policy；BatchRunner 对普通请求保持
read-only，仅对明确的 trusted automation capture 测试提交 full policy。`automation.list_methods` 返回
`schema_version`、`registry_revision`、method `version`、`permission`、`run_mode`、input/output schema 及嵌套字段元数据；
MCP ToolCatalog 从该响应递归生成 JSON Schema，并在每次 `tools/list` 重建，以适配 Editor 重连或方法集合变化。

Batch 验证不通过命令行传入 M1/M5/M6 专用路径：`AutomationBatchRunner` 按构建约定解析（`AiluPluginAgentProbe.dll`
在测试输出 `Plugins/AgentProbePlugin/`，`AiluAgentPlugin.dll` 在
`<source>/Plugins/AiluAgentPlugin/bin/<config>/`），M6 fixture 则从 `AILU_E2E_FIXTURES` 指向的外部 fixture 根
读取 `space-shooter/`（该目录不放在引擎 checkout 内），缺失时对应测试以明确的错误码失败。
`EditorMain` 只保留通用 host 选项（`--automation-grant`、`--plugin`）；新增测试不得再向 Editor 命令行添加专用参数。

Editor plugin 可在 Automation core 注册完成后通过 additive v1 side interface 注册/注销 Automation Method。
`EditorApp` 先注册 Automation core/Editor services，再创建 `EditorPluginAutomationHost`，然后执行 plugin autoload 和显式
startup plugin load，最后启动 pipe/session。插件 method 由 owner token 绑定，unload 时先注销 registry 回调再执行
`OnUnload`/Destroy/FreeLibrary；`EditorPluginAutomationHost` 的生命周期长于 `PluginManager` shutdown。
详见 [plugin-system.md](plugin-system.md)。

### Agent observation and view capture

`ViewCaptureService` 在 `ImageCaptureService` 之上提供异步 view capture。`render.capture_view` 接受
`view_kind=scene|game|camera`；`scene` 使用 SceneView camera，`game` 使用 active scene 的 MainCamera，`camera` 使用
`camera_guid` 指定实体的 `CCamera`。请求只创建一个 active job；`EditorApp` 在 `_before_render` 中临时切换
`Camera::sCurrent` 和输出尺寸，下一帧由 `_before_update` 对 `RenderPipeline::GetTarget(0)` 发起一次 ImageCapture readback，
随后立即恢复 camera selection。`frame_index` 是实际渲染该画面的 engine frame；`scene_revision` 是请求时的 scene edit
revision。文件固定写入 `<project>/Saved/Automation/ViewCapture/session_<id>/`，不接受客户端绝对路径。

`render.capture_view_status` 返回 `waiting_render`/`waiting_capture`/`capturing`/`completed`/`failed`/`cancelled`、camera/view
metadata、files 与错误；`render.capture_view_read` 在文件不超过 8 MiB 时返回 `image_base64`、`mime_type` 和元数据，
超过限制返回 `image_available=false` 与 `artifact_too_large`。`render.capture_view_cancel` 取消 active session 并恢复
camera。Editor shutdown 会取消 session、恢复 camera 并清理 job 元数据；capture job 数和返回实体/日志数都有上限。

`editor.observe` 是 read-only 的有界聚合：editor mode/project、scene GUID/name/structure/edit revision、selection、
最多 N 个 entity 摘要、最近 warning/error log、`log_revision` 和 last completed capture id；支持 `since_revision` 与
`since_log_id` 减少重复输出。MCP 对 `render.capture_view_read` 的 `image_base64` 输出 `image/png` content，同时在 text
content 中保留去掉 base64 的元数据/files；不支持图片 content 的 Host 可读取文本/files 降级。

`AutomationGameplayService` exposes the Engine `GameplayRunSession`: `gameplay.start/step/pause/resume/input/snapshot/
status/assert/capture/stop`. It installs a runtime `GameplayHarness` action map and a `GameplayProbeSystem` on the cloned
Play scene. `gameplay.start` accepts optional `input_actions: [{name,type}]`; when omitted the map keeps
`HarnessMove/Jump/Attack`. The Editor adapter owns the action map/probe fixture and converts Automation values; stepping
and state capture remain Engine primitives. `gameplay.capture` calls `ViewCaptureService` with the active `run_id` and
current fixed `gameplay_step`, so MCP image content is tied to both.
See [runtime-lifecycle.md](runtime-lifecycle.md) for the fixed-step/bootstrap contract.

### Optional agent dock

`AgentDockService` watches `EditorAutomationRegistry` for `agent.session.state` and adds/removes the core-owned
`AgentDockWindow`; the optional `AiluAgentPlugin` only supplies bounded JSON sessions/plans through
`agent.session.begin/plan/state/complete/reject/cancel`. `AgentSessionClient` resolves each step's declared permission from
the registry and executes an approved plan through the normal Automation gateway. Destructive/external steps require an
explicit dock checkbox and are refused by default; Reject/Cancel do not touch the scene. `plugin.list/load/unload` expose
plugin lifecycle for user tooling/tests. No plugin UI object or Editor pointer crosses the DLL boundary; plugin unload
removes methods first and the dock disappears on the next tick.
See [plugin-system.md](plugin-system.md) for the plugin session contract.

### Structured content authoring

`AutomationContentService` owns the agent-facing content pipeline: `asset.create`, `asset.write_script`,
`game.recipe.preview` and `game.recipe.apply`. Asset creation is limited to `project://`, never overwrites existing
assets, persists the project asset database after a successful create, and rolls back assets/files when a later operation
in the same recipe fails. `asset.write_script` is destructive because it replaces Lua source without Undo; recipes therefore
report `script_content_conflict` instead of silently overwriting scripts. `game.recipe.apply` compiles its entity/component
part into the existing `scene.create_entity/add_component/set_property` transaction, so structural edits stay undoable.
See [content-authoring.md](content-authoring.md) for the schema, idempotency key and component descriptor coverage.

Editor Terminal 通过 `AutomationConsoleBridge` 将这些 method 以同名 console command 暴露给本地交互调用，复用原 handler、schema、
权限描述和 Editor main-thread 执行边界。Terminal 参数使用 `name=value`，复杂值使用现有 automation JSON 表示；这条桥接使用
本地可信 policy，不改变 pipe 或远程 caller 的权限策略。`AutomationEditorService` 只注册 theme/content-scale/Debug chrome 等
Editor UI 方法，core automation registry 与 transport 不链接 EditorApp/UI 实现。

`render.submission_stats` 读取 `RenderingStates::DisplayData()` 上次发布的帧快照，不提供独立 engine/GPU frame ID。
`cpu_render_recording_us` 是 RenderGraph 前端录制累计毫秒值乘 1000 后截断的整数微秒；历史字段
`cpu_render_recording_ms` 为兼容旧客户端保留完全相同的微秒数值，名称不代表实际单位。两字段转为毫秒均除以 1000。
该范围不等于整帧或 native replay；`render.gpu_timings` 则是可能滞后的 GPU pass 滚动均值，仅用于诊断。

`EditorMain --benchmark-frame-capture <warmup> <samples> <csv>` 是显式、串行主线程的有界测量入口。
EditorMain 持有 collector 和 before-update 订阅，预分配逐帧记录；正常退出及异常路径均解除该订阅。
记录实际前一 engine frame ID 与相邻 steady_clock 边界间隔，包含 Present/wait/循环开销，不等于 CPU work sum 或 GPU busy。
RenderingStates 计数仍是上次发布快照。测量期间不写逐帧文件、不截图、不发同步 GPU readback；Tick 返回后、Editor finalization 前
批量导出 CSV 并通过现有 ImageCaptureService 捕获 SceneView 原生 golden。该入口将配置相机 SnapTo 并关闭插值，避免静止相机的 dt 相关漂移。
GPU 计时在此入口不可用。独立 benchmark Release preset 通过 AILU_BENCHMARK_ROOT 指定构建与产物根，关闭重型 profiler/Tracy/debug/PIX；
不改变日常 Debug preset。Test/RunBenchmark.ps1 的 legacy Debug adapter 继续使用原验证探针和分析器，其时间范围与此 wall 入口不同。

新的外部工具、AI、Live Link 或 DCC integration 需要先判断：

```text
Is this editor integration?
Is this reusable runtime transport?
Is this plugin infrastructure?
```

例如 Blender Live Link 可以由：

```text
Engine/plugin infrastructure
+ Editor-side plugin/bridge
```

共同组成，而不必把所有协议和 UI 都放进 Engine core。

## Editor progress

`EditorApp` owns `EditorProgressService`; `EditorLayer` owns the floating `EditorProgressPanel` and unregisters it in OnDetach.
The service is state only and does not schedule work or reference UI. Copyable handles share task ownership, so producers can
outlive registry cleanup without holding a service or Widget pointer. Per-task short locks serialize counters, messages and terminal
transitions; registry locks only protect membership. Terminal updates are immutable and cancellation requests remain distinct
from producer acknowledgement. Completed/cancelled rows expire after two seconds; failures retain their reason until dismissed,
with a maximum of sixteen retained failures. The panel uses three persistent rows, Canvas fill bars, popup ordering and a status
summary while retaining Scene/Selection/FPS information. Cards use the existing backdrop-blur brush with a translucent dark tint
and 10px rounded corners; inset progress tracks/fills use 3px corners. UI mutation stays on the main thread.

The Debug toolbar Menu > Progress Demo dispatches three test producers through JobSystem. EditorApp stops accepting tasks and
requests cancellation before waiting for its demo JobGroup, then proceeds with normal Editor/Engine shutdown. Other producer owners
must stop/wait their own work; a progress task does not own execution and cancelling it cannot kill a worker or synchronous operation.
`AssetBrowser` supplies the EditorApp-owned service to its `AssetImportController`. Each batch retains one progress handle;
appended files increase its total and each queued item preserves its destination. Browser Update ticks the main-thread queue:
a preparation frame precedes each synchronous direct import, and the next file never starts recursively from a dialog callback.
Texture/Mesh confirmation, skipping and external popup closure account for one file exactly once. Group-scoped popup closure and
weak lifetime guards keep callbacks from touching a destroyed Browser/controller. Successful imports notify the Browser once;
null results/exceptions count as failures while remaining files continue. Queue cancellation only stops pending files at a safe point;
it cannot interrupt synchronous ImportResource. Batch summaries report success/skipped/failed totals. The active ExecPlan tracks
M2 runtime acceptance; yielding between files does not make single-file import asynchronous.

## Graphics Analyzer ownership

The native `GraphicsAnalyzerWindow` owns one `GraphicsAnalyzerModel` over immutable FrameCapture and RenderGraph snapshot values.
Captured selection is qualified by capture revision, frame, ViewId, execution ID, pass record index and access/handle version;
event IDs are looked up as identities rather than vector offsets. Live observation follows the selected declaration/access slot
into the next execution, keeping the user's mip/slice within the new physical descriptor. It never rebinds captured metadata to live pixels.

`FrameDebuggerPanel` and `RenderGraphTexturePanel` are composed by the workbench and by the retained legacy windows.
The workbench requests a single frame capture, defaulting new windows to Full frame (per pass), with explicit metadata and staged alternatives.
It retains pass-boundary texture states, not multi-frame or per-draw history. Outputs receive new snapshots; read-only consumers can share the preceding unchanged image.
Full-frame readback and CPU limits are selectable at 512 MiB / 1 GiB / 2 GiB / 4 GiB each (default 2 GiB); its on-demand GPU preview cache is 256 MiB.
Staging controls appear only in selected-thumbnail/full-history modes. The embedded event panel receives capture and selection values.
`EditorApp` owns lightweight `GraphicsAnalyzerPreviewState` arbitration, without owning GPU targets. Only an explicitly focused
or interacted live resource panel can claim the Renderer preview/thumbnail/freeze request slot. Automatic refresh and injected
selection do not claim it; hidden/destroyed panels clear Engine requests only while they still own that slot.
Renderer/RenderGraphTextureDebugger retain request generations, freeze state and GPU target lifetime.

Within the workbench resource area, the left pane contains resource search/filtering and the resource table. The right preview pane groups the
native status/logical-lifetime text, mip/slice and display controls, Freeze/Thumbnails/All Live/Capture All/Pin actions, and the actual image or thumbnails.
Standalone mode also exposes its Source selector there; embedded mode follows the workbench's source selection. Controls use native widgets in
scrollable rows so narrower panes preserve access to the same actions.

The preview status and pixel-value rows are compact native `GraphicsAnalyzerSummaryText` controls, without ScrollViews. The visible status contains
readiness, extent, format and mip/layer; the pixel row contains hover/lock, coordinates and values. Complete capture/access/handle identity and diagnostic
details use the shared native `UIElement::SetTooltip` API. Engine UIManager owns the passive, themed hover presentation and its lifecycle; Editor's
summary control only fits its caption and supplies the full text. Narrow rows use measured ellipsis; the tooltip retains all details.
The Editor chrome observation exposes visible `text` separately from the complete `tooltip`, so diagnostic consumers need not move the pointer during
pixel or drag sampling. After leaving an unlocked image, tooltip details explicitly label the last sampled pixel rather than claiming a current hit.
The preview overlays a square outline at the actual picked texel center, following the same zoom/pan mapping and viewport scissor as the image.
It follows hover, persists for a locked pick, and clears with the pick/source. Below 8x zoom it uses an 8-unit locator; above that it outlines the texel footprint.
The theme accent line has a black contrast outline so it remains visible over arbitrary resource colors; volume projections without a unique voxel do not show it.

Live color capability uses the shared public IsDebugTextureColorFormatSupported helper, covering 26 float/normalized, 21 uint/sint and 14 BC formats.
Integer views use matching uint/int shader bindings; BC views use hardware decoding. The backend checks typed-SRV Load support and target renderability.
Live preview targets are RGBA32Float;
the 64 MiB limit accounts for their actual 16-byte/pixel color payload (projected 3D views additionally reserve their depth target). Scalar gray,
single sRGB decoding and explicit mip/slice SRV selection are Engine
presentation contracts. Array/cube-face views use the separate array shader, including single-layer imported arrays; Editor does not reinterpret
or flatten their native view dimension.

Single-sample uncompressed 3D color resources expose XYZ plane/voxel indices in the same right pane. Float/normalized Live sources can also use orbit
slices, and explicitly producer-tagged density sources can use Volume. Accumulated transmittance and unspecified alpha stay raw-slice data. Orbit uses
the existing camera controller; its default/reset frames the unit cube, while the ordinary 2D Fit/1:1/zoom/pan path remains available for planar views.
Freeze locks source, mip, mode, XYZ indices and camera, retaining the last rendered 2D projection. Projection/integral pixels never claim one voxel.
The right pane additionally exposes Density gain (1x/10x/100x/1000x, UI default100x) for Live Volume only, explicitly labeled as a debug display setting.
It is disabled for raw slices and Captured views, and Freeze locks it. Low world-space extinction can otherwise be almost invisible in a normalized unit box;
the gain makes that inspection useful without changing raw values or their picks. Soft orbit updates preserve the previous valid frame while the next pose records.
The old reflected Texture3DView and Show3DTexture entry are removed. DockManager migrates serialized legacy leaves before type construction, prefers an
existing Analyzer, and normalizes only branches affected by duplicate removal; it does not reset a workspace.

Captured resource panels consume `FrameCapture::CapturedImages()` slots in addition to immutable metadata. The Engine API's MetadataOnly default records
no images; the workbench explicitly requests FullFrame by default, without staging, for all declared texture accesses/subresources. OutputThumbnails and explicit FullOutputHistory requests freeze ViewId/execution ordinal, pass declaration/access, Before/After and
mip/slice ranges before capture. Each result carries the actual capture revision/frame/execution/handle version and owns immutable linear RGBA32F
CPU pixels after its readback fence completes.
Integer images additionally retain exact widened component bits; their float upload maps the complete integer type range to 0–1 for display.
BC images retain decoded linear values, with sRGB conversion applied once. Pixel inspection reads immutable CPU values with full capture/access/subresource
identity checks; it never reconstructs integers from float display values. Hover inspects a texel; a stationary click locks/unlocks it while drag still pans.
A direct Live image click requests one full selected mip/slice through the existing frame capture service and switches to its actual next-frame Captured image.
The original clicked coordinates are inspected/locked when that matching image becomes ready; selection/identity changes discard the pending pick.
There is no separate pixel-capture button. Hover alone never requests capture or freezes Live. Staged selections and capture-mode/range controls stay intact.
Pending, unsupported, discarded, uninitialized, missing, cancelled and failed results remain explicit; an absent image never falls back to a live resource.
Captured resource-table cells derive ready/pending/unavailable counts from the actual slots matching capture/frame/view/execution/handle identity.
MetadataOnly displays Metadata only; an unselected or absent historical image displays Not retained, with a capability reason when available.
Live format admission alone never marks a captured row ready or proves that its historical pixels were retained.

`RenderGraphTexturePanel` polls these value slots on the main/UI thread and creates private Texture2D uploads there, using copied upload backing
and the ordinary RHI resource lifetime. Background conversion never mutates Editor widgets or creates UI textures. Per-capture upload caches are
keyed by the retained CPU image; channel/exposure/color-space presentation does not modify historical pixels. GPU preview budgets account for
logical RGBA32F payload, not physical heap allocation.
For FullFrame, browsing evicts old preview uploads when this cache fills, while immutable CPU history remains available. Normal native packet/fence
retention protects prior submissions; browsing another captured resource never needs a new frame capture.
For a captured 3D mip, the panel retains the complete CPU volume and replaces one independent XYZ plane/upload when its axis/index changes. Raw alpha
and exact integer bits remain unchanged; the presentation upload is opaque, and picks report the original source XYZ, including thumbnail provenance.
Captured 3D modes are XYZ planes only. The CPU budget includes the full volume, one maximum plane/sidecar and its retained RGBA32F upload backing;
the GPU payload budget covers that maximum plane. Array slice remains zero for 3D; W belongs to the voxel coordinates.
Reliable GPU timestamps associated with the captured execution/pass are unavailable; the workbench reports this explicitly.

The retained image sequence action separately exports future live frames (native DDS by default) using ViewId/pass declaration filters; repeated
executions cannot be identified by replaying a captured execution ID through that bridge. S7 offline JSON v1 remains a metadata format and does
not embed historical image payloads.
Native interaction, Light/Dark visual and GPU lifetime acceptance are separately recorded in the corresponding ExecPlan.

The workbench's read-only `RenderGraphCanvas` owns a `RenderGraphCanvasModel` retaining one immutable captured graph snapshot.
It validates pass/access identities, producer/consumer version and range mappings, compiled order and acyclicity before drawing;
invalid data produces an error rather than a partial inferred graph. Layout uses deterministic dependency layers and compiled order.
Search/type/resource filters dim nonmatches while preserving context; debugger-internal passes are hidden by default and can be shown explicitly.
Canvas selection uses the snapshot dependency index. Ordinary edges navigate to the exact consumer access; ordering-only WriteAfter edges navigate
to the producer output, since no consumer GPU read exists. Graph/event/resource navigation shares the window's qualified selection model.
Identical repeated input records are matched by occurrence within the same consumer/handle/range/usage group, preserving Compile's input emission order.
Live snapshots omit capture-only dependencies, and truncated captures cannot prove completeness, so neither is presented as a complete DAG.
Canvas pan/zoom/Fit/MiniMap affect presentation only; it has no GraphDocument, GraphAsset, edit command, resource resolve or GPU request path.

## Shutdown ordering

Editor-owned service shutdown 应早于其依赖的 Engine subsystem 完全销毁。

特别检查：

- watcher callback；
- automation pipe；
- background tasks；
- render callbacks；
- plugin callback；
- Scene pointer；
- AssetSystem callback。

## Future plugin system constraint

Current plugin hosting is implemented by Engine `PluginManager` and owned by `EditorApp`. The manager is
initialized after successful base Application initialization, ticked from an Editor-owned before-update delegate,
and shut down/destroyed after unsubscribing that delegate and before other Editor service/Application teardown.
`GetPluginManager()` permits explicit manual loading. Editor scans Engine and Project Plugins roots, then loads
only manifests marked autoload. There is no plugin UI. Engine-owned registration records release before
OnUnload/Destroy; concrete Editor menu/panel/callback extension services remain follow-up work.

若动态插件同时支持 runtime 和 Editor：

建议从一开始区分 capability：

```text
Runtime plugin
Editor plugin
Rendering extension
Importer/tool extension
```

Engine core 的 plugin manager 可以负责 DLL/lifecycle，但 Editor-specific registration 应通过 Editor 提供的 host API 完成。

不要让 Engine plugin ABI 直接依赖 Editor concrete class。

## Blender Live Link progress reporting

PluginManager implements an optional IPluginProgressHost side interface, discovered through RTTI from IPluginHost.
The existing ABI v1 host vtable and PluginContext layout remain unchanged; compatible C++ toolchains remain required.
EditorApp supplies a host-owned callback that copies strings into EditorProgressHandle state, retaining one handle per title.
The Engine host checks owner-thread affinity and contains callback exceptions. No Editor types or plugin closures cross the ABI.
Blender Full Sync begins one non-cancellable indeterminate task, reports apply stages and packet counts, and terminates on End,
disconnect, overflow, replacement Begin or unload. LiveLinkSession exposes the last Apply result so failed data does not report
successful completion. Begin yields the current Tick; subsequent batches yield after approximately 4ms between commands.
Individual synchronous Apply calls remain non-interruptible. Incremental updates do not create progress cards. The transport
and Blender add-on protocol remain unchanged; this task is not a percentage of Blender bake or network byte completion.


Editor native icon controls sample `editor://Icons/B1Controls.alasset`, an offline raster atlas extracted from the B1
reference SVGs by `Tools/BuildEditorIconAtlas.py`. AssetSystem caches the texture and controls/data sources retain shared
references for their own lifetimes; there is no static owning texture. Generated semantic indices and UV geometry are in
`Common/EditorIconAtlasData.h`. Runtime rendering uses UIRenderer image UVs and state tint, with no SVG/browser dependency.
Scene/asset thumbnails keep their actual preview textures. Tree item presentations may supply a transient icon UV and tint;
their defaults preserve the previous full-texture white-tint behavior.

## Launcher-to-Workspace Handoff

`EditorApp` coordinates same-process transition from launcher `kBrowsing` into `kWorkspaceReady` across async preflight and
six ordered stages (`BindProject`, `MountAssets`, `RuntimeServices`, `LoadScene`, `EditorServices`, `CommitWorkspace`).
`EditorApp::CanPersistWorkspace()` and `Application::_can_persist_engine_config` stay false until `CommitWorkspace`
completes its first rendered workspace frame; uncommitted failure or cancellation triggers `RollbackProjectStages()` in
reverse dependency order, drops project-domain previews (`AssetTypeRegistry::ClearProjectPreviews()`), detaches
`DockManager`/`EditorLayer` subscriptions cleanly, restores launcher window geometry/config snapshots, and records
`RecentProjectStore::RecordOpened()` only upon workspace commit. Direct CLI project launches retain `--scene` precedence
above `_editor_config._scene_path`, whereas launcher handoff uses the project's `_startup_scene`.


## Asset Doctor peripheral panel

The Window menu opens the reflected AssetDoctorWindow in the Editor module. It runs the explicit Python Asset Doctor CLI
through EditorTaskService and reports progress through EditorProgressService. Its report reader dispatches a bounded immutable
snapshot job through JobSystem; the worker captures plain shared state, never the panel or live Scene/AssetSystem pointers.
Main-thread polling applies matching-project results. Cancel/close cancels the owned child and discards pending reader results;
discarding a future does not terminate the bounded worker. The panel exposes read-only diagnostics, dependency navigation and
safe local source reveal. Full live workspace project switching remains an unavailable host integration, not a new panel-owned
ProjectManager lifecycle. Standalone TestPlatform/ShaderTools/AssetDoctor tooling has no Engine-to-Editor dependency.
