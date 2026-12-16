# Runtime Lifecycle

## Purpose

本文档描述 AiluEngine 当前应用和 runtime subsystem 的 ownership、初始化、frame orchestration 与 shutdown 边界。

主要入口：

- `Engine/Inc/Framework/Common/Application.h`
- `Engine/Inc/Framework/Common/EngineRuntime.h`
- `Editor/Inc/EditorApp.h`
- `Engine/Inc/Render/GraphicsContext.h`

## Ownership overview

当前核心关系可概括为：

```text
Application
├── Window
├── InputSystem
├── LayerStack
├── RenderPipeline
└── EngineRuntime
    ├── Core::ThreadPool
    ├── JobSystem
    ├── AssetSystem
    ├── RenderDefaults
    ├── ScriptSystem
    ├── Physics3DRuntime
    ├── SceneMgr
    └── GraphicsContext reference/lifecycle integration
```

`Application` 是应用层 orchestrator。

`EngineRuntime` 集中管理主要 runtime subsystem 的生命周期。

`EngineRuntime::Initialize()` 仍是完整 Editor/Player 兼容入口，并串联基础服务与工程服务初始化。
`InitializeBase(context, window, desc, resource_config)` 可单独创建 ThreadPool、JobSystem、GraphicsContext 和 AssetSystem；
它不会创建 Physics3DRuntime、ScriptSystem、Audio、Gizmo、UIManager、GameUIService 或 SceneMgr。
`InitializeProjectServices(context)` 在基础阶段成功后创建这些服务。旧完整入口保留 Physics3DRuntime 在图形/资源前初始化的顺序；
单独调用工程服务入口时，Physics3DRuntime 在该阶段创建。

Editor 通过 `EditorApp : Application` 在基础 runtime 上增加 Editor-only 服务，例如：

- file watcher / reload integration；
- scene camera；
- editor layers；
- automation service；
- automation pipe server；
- ViewCaptureService（EditorApp owns; before-update Tick + before-render camera selection）；
- GameplayRunSession / AutomationGameplayService（EditorApp owns; explicit fixed-step Tick, Play-mode clone/restore）；
- PluginManager（EditorApp owns; before-update Tick; unload before other Editor services and Application teardown）。

`RenderPipeline` has a virtual destructor. Editor owns `CommonRenderPipeline` through a `RenderPipeline*` and destroys
it before Application/runtime teardown; its embedded PickFeature, PickPass and SpriteBatcher must release their
materials while AssetSystem, the graphics context and Allocator are still alive. Destroying only the base subobject
would leave the derived feature's property blocks allocated through allocator shutdown.

`EditorApp::ShutdownEditorServices` stops render-thread work and waits for the GPU before releasing Editor rendering
owners, including ImGui and asset previews. This boundary also applies to batch mode, which can own ImGui GPU buffers
without creating an EditorLayer; the wait must not depend on that layer's existence.

`Application::SetMultiThreadRendering(false)` is synchronous: it waits for a sealed submission generation, or cancels an unsealed frame, then joins
the worker before returning. Dock and teardown callers can subsequently wait for GPU completion and release owners. Configuration reload uses
`RequestMultiThreadRendering`, which defers unsealed-frame mode changes until Application seals the frame; it is not a teardown synchronization API.

The Editor manager scans Engine/Project Plugins roots after base initialization and explicitly loads autoload
manifests. Each module owns an Engine-side registration scope. Shutdown stops Tick/new registration entry,
releases host records, calls OnUnload (including worker/job drain), destroys the plugin instance, clears exports
and finally unloads the DLL. Scope metadata contains no plugin-owned cleanup closure.

## Application responsibilities

`Application` 当前负责：

- application initialization；
- window；
- input/events；
- layer update；
- resource update；
- scene update；
- render preparation；
- rendering/present；
- main/render thread synchronization；
- frame/fixed update state；
- shutdown orchestration。

渲染帧交接由 Application 与 GraphicsContext/GpuCommandWorker 共同完成。渲染安全帧界先等待上一代 CPU Complete，再完成帧槽/resize/Setup 并 Begin；Application 的 Present/EndFrame 入队 terminal，`_after_update` 完成后 Seal。Worker 只有在 Seal 后执行 terminal、frame cleanup 并发布带 generation 的 CPU Complete；这不代表 GPU fence 已完成。Immediate 操作可请求 sequence pause，由 Worker 在释放 pump 与 Registry ReadScope 后交 Main 独占，操作完成后恢复消费。M3 的真实 DX12/GBV、Editor Dock、UI-only 与 offscreen 生命周期证据见 Streaming Render Submission ExecPlan；正式性能 A/B 尚未验收。

手动驱动帧的 standalone/test host 同样使用 BeginSubmissionFrame、terminal、Application::EndFrame Seal 和 generation wait。
BeginSubmissionFrame 已通知 worker；其完成后再次发送旧式 NotifyRender 会开启没有 terminal 的额外隐式帧。
Physics3DRetirementSmoke 的 borrowed-callback 帧和随后 production Render 帧均遵循这个边界。

Editor 的显式 `--graphics`、`--fixed-delta` 和 render-size 参数写入普通启动及 batch 共用的 ApplicationInitContext。
未显式选择 graphics 的 batch 仍默认 hidden-compat；专用 lifecycle harness 的模式覆盖在公共参数之后应用。

`ApplicationInitContext::_require_project=false` selects the no-project base path: Application still creates its window/input
and global initialization state, configures Engine/Editor resource roots, and calls `EngineRuntime::InitializeBase` without opening
a Project. It loads the configured global EngineConfig when a path is supplied. In this path EngineRuntime receives
`Application::GetAppCachePath()` as the explicit writable resource-cache root.
The ordinary `_require_project=true` path continues to open the project and call the full `EngineRuntime::Initialize` composition.

`ApplicationInitContext::_ui_only=true` is an Editor launcher validation/startup mode layered on the no-project base path.
After `InitializeBase`, `EngineRuntime::InitializeUIOnly()` creates `UIManager` without Physics3DRuntime, ScriptSystem,
Audio, Gizmo, GameUIService or SceneMgr. `Application::LogicLoop` still updates input, resources and layers, then uses
`RenderUIOnly` to advance the existing GPU frame slot, prepare/record `UIRenderer` into the current window backbuffers,
submit through GraphicsContext and Present; it skips scene update and RenderPipeline. UI-only mode forces serialized
render submission and does not create ImGui. It uses the same Begin/terminal/Seal/CPU Complete lifecycle; frame-resource
and temporary render-target cleanup runs at CPU Complete, not when Main merely enqueues Present. UIManager shuts down after the Application
GPU wait and before AssetSystem/GraphicsContext teardown. This path is opt-in and does not change normal Editor or Player startup.

`ApplicationInitContext::_ui_only_capture_directory` optionally starts a one-frame PNG sequence against the main window
backbuffer after UIRenderer records UI-only commands. The service warms up for 60 application frames, or 120 when the
explicit HWND resize/minimize smoke is enabled, and waits for GPU readback/encoding before shutdown. Editor's opt-in
`--launcher-native-input-smoke` sends Win32 `SendInput` events to the launcher controls; `--launcher-window-smoke` resizes,
minimizes and restores the same HWND. These validation switches are disabled in normal startup and do not start the
AutomationPipeServer or Scene/RenderPipeline services.

这意味着 `Application` 是“调度者”，不应成为任意 subsystem 业务逻辑的存放位置。

新增系统时，优先问：

1. 谁拥有它？
2. 谁创建它？
3. 谁 tick 它？
4. shutdown 前需要 drain 什么？
5. 是否需要 main thread？
6. 是否依赖 GraphicsContext/Scene/AssetSystem？
7. Editor 和 Player 是否都需要？

## Deterministic gameplay run

`GameplayRunSession` is an Editor-owned Engine runtime primitive. `Application` exposes
`SetAutomaticInputUpdateEnabled` / `SetAutomaticSceneUpdateEnabled`; while a run is active these are disabled so normal
render frames cannot advance SceneMgr or reset InputSystem frame state. `Application::UpdateScenes` must early-out on
`!_automatic_scene_update` before scripts, the fixed-step accumulator or `SceneMgr::Update/LateUpdate`: that guard is the
only thing that keeps rendered frames from stepping the scene on top of explicit `gameplay.step` calls, so removing it
makes every scripted run advance with wall-clock frames and breaks deterministic step/position results. The session tick (after Automation tick in
`_before_update`) advances at most `steps_per_tick` fixed simulation steps. Each step applies action overrides, calls
`InputSystem::Update(fixed_dt)`, then `SceneMgr::FixedUpdate(fixed_dt)`, `SceneMgr::Update(fixed_dt)` and
`SceneMgr::LateUpdate(fixed_dt, 0)`. `gameplay.step(N)` therefore means N fixed steps, not N rendered frames.

`Start` uses existing `SceneMgr::EnterPlayMode()` clone/restore semantics. `Stop`, `Cancel`, failure and Editor teardown
clear action overrides, re-enable hardware polling, restore Application automatic-update flags, unsubscribe Physics2D
contact events and exit Play mode before runtime-scene destruction. The source scene edit revision remains unchanged.
Input injection is action-layer only (`InputSystem::SetActionOverride` plus a runtime GameplayHarness action map); the
feature does not synthesize Win32 keyboard/mouse events or depend on `AiluAgentPlugin`. Play/Simulate already active at
start is rejected rather than taken over. The Editor adapter also accepts `gameplay.start input_actions: [{name,type}]`
so generated Lua content can declare its own action names; omitting the argument keeps `HarnessMove/Jump/Attack`.

### Relative mouse input

`Application` owns the main `Window`; `WinWindow` owns optional foreground raw-mouse registration, native capture,
client-area cursor clipping, cursor restoration and the pending device-delta accumulator. These operations and Lua
requests run on the window owner/main thread. No raw device registration is acquired during ordinary startup.
An existing process raw-mouse registration is treated as an ownership conflict and the request fails instead of
replacing it. Release removes only a registration still targeting this window with the flags it registered.

Lua exposes `input:set_relative_mouse_mode(enabled)`, `input:is_relative_mouse_mode()` and
`input:is_relative_mouse_mode_requested()`. A successful enable returns true when the request is accepted; actual
capture additionally requires this HWND to have both foreground activation and keyboard focus and to be restored.
Focus loss, minimize and native move/resize suspend capture and restore cursor visibility while retaining the request;
focus regain or move/resize completion can activate it again. Native cancellation/deactivation suspends before capture
cleanup: cross-process focus transfers can send `WM_CANCELMODE` and `WM_CAPTURECHANGED` before `WM_KILLFOCUS`.
Capture stolen while this game HWND still retains both foreground activation and focus cancels the request; capture
loss during a foreground/focus transfer preserves it.
Explicit disable, window close/destruction, Play/Simulate stop, scene shutdown and Application finalization clear it.
Menus should explicitly disable relative mode and gameplay should explicitly enable it on resume/start.
Cursor visibility uses an exact number of balanced `ShowCursor` calls. Release restores the previous clip only if the
current rectangle still matches this window's last clip; it does not remove a newly installed third-party clip.
Cursor position is restored only on explicit release while this HWND still has focus and foreground activation, so
focus transitions do not warp the pointer over another application. In relative mode WinWindow processes legacy
mouse messages without invoking ImGui's native capture handler, preventing its button-up release from breaking the
game's persistent capture. Normal absolute-mode UI/Editor message routing is unchanged.

Actual capture/request transitions emit `MouseModeChangedEvent` through the existing Window/Application event route.
`InputSystem::InvalidateMouseDelta` synchronously clears the gameplay delta snapshot and the native MouseDevice delta
cache, then refreshes only the current values of active actions that reference those delta controls, including composite
children. This applies to native C++ callers as well as Lua: enabling mode during `on_update` immediately makes a
delta-only action read zero even if that frame's normal input update already cached menu cursor motion. Refresh uses
the existing binding merge and consumption state, preserving keyboard/gamepad contributions and explicit action value
overrides. It leaves previous values, button edges and interaction state intact and emits no additional events.
The active-context traversal stops at the first context that blocks lower contexts, so neutral blocked actions cannot
be reactivated by this refresh. Repeating the same mode request does not invalidate valid current-frame raw movement.

`WM_INPUT` relative mouse packets accumulate raw device counts without screen-position differencing, acceleration,
normalization or delta-time scaling. Absolute raw-input packets (for example some tablets/remote devices) are ignored.
At `Input::BeginFrame`, the accumulator is consumed exactly once into the gameplay mouse device snapshot. Existing
`<Mouse>/delta`, `<Mouse>/delta_x` and `<Mouse>/delta_y` bindings therefore deliver unlimited relative movement while
active: X is positive rightward, Y positive downward. While a request is suspended, these controls are zero. Outside
relative mode they retain their existing absolute-position-difference behavior. Absolute position and legacy UI mouse
delta remain separate. A capture-generation change resets absolute delta so cursor restoration cannot become a large
first-frame camera movement after Stop/restart or focus transitions.

The API adds functions only; it changes no serialized input assets or reflected fields. Generated Lua bindings are
produced from `ScriptInput.h` by the normal build/codegen pipeline.

### Input action context activation

`InputSystem::PushContext(name)` 从模板创建实例；同名 context 已处于 active 时只重新激活已有实例，不再叠加新实例。
context 是逻辑层而不是计数：重复 push 会让同一批 action map 每帧被更新两次，而 `InputAction::ResetFrameState()` 会在
后一次更新中清掉前一次刚设置的 `_performed_this_frame`，导致 `WasPerformedThisFrame()` 恒为 false——典型表现是
Play → Stop → Play 之后跳跃（按钮 rising edge）失效，而连续值读取（移动轴）仍然正常。需要重置绑定或启用状态时使用
`RemoveAllContexts()` + `LoadAsset()` 或 `PopContext()`，不要依赖重复 push。

## EngineRuntime responsibilities

`EngineRuntime` 当前拥有或管理：

```text
Core::ThreadPool
JobSystem
AssetSystem
ScriptSystem
Physics3DRuntime
SceneMgr
GameUIService
GraphicsContext
audio / gizmo / UI initialization state
```

`GameUIService` is initialized after `UIManager` and released before `UIManager::Shutdown()` so its widget
instances unregister while the manager is still alive. Its `Tick()` runs on the main thread from
`Application::PrepareRender()` after pre-render editor/automation hooks, before `RenderPipeline::Render()`.
Scene-declared HUDs follow the active Play-mode runtime scene; persistent instances survive scene changes and
are released by the service shutdown.

其生命周期接口包括：

```text
InitializeBase
InitializeProjectServices
Initialize
BeginShutdown
Drain
Shutdown
```

AssetSystem owns Catalog (`AssetDatabase`), Storage, Registry and its concrete Engine `AssetEditor`. Registry is the sole registered-current cache;
there are no Asset payload adapters or parallel global/subasset owning pools. Catalog owns persistent metadata/edit state; Storage owns roots/DDC/locators.
Explicit init/project-mount configuration supplies paths. Unmount drains the owner queue/watcher and removes only project-domain Catalog/Registry identities,
retaining Engine/Editor domains. Runtime `LoadAsync` uses the AssetSystem-owned AssetLoader with ThreadPool immutable preparation and owner integration/publication.
`AssetRef` pins registered canonical owner groups, while `Ref` snapshots retain concrete versions. BeginShutdown rejects new requests/pins and inactivates pin
controls before worker drain; Scene/Editor/default owners release before Registry/graphics destruction. Late pin destructors touch only independent standard storage.
Owner trim joins CPU render readers and clears current cache, while existing RHI fence retirement independently protects submitted native backing.
See [asset-system.md](asset-system.md) for the current candidate/session/group-commit contracts; validation status remains in ExecPlan.

In graphical base initialization, EngineRuntime creates GraphicsContext, initializes AssetSystem metadata, then constructs and initializes its `RenderDefaults`.
Defaults serially load the existing builtin shader/mesh assets and own generated textures/materials/fullscreen geometry/Font. Project services, Gizmo and UI
consumers initialize afterwards; UIManager receives the default Font through its existing setter. CPU-only base initialization does not create RenderDefaults.
Full shutdown stops/drains resources/jobs/GPU, shuts down project services (including scenes, scripts, Gizmo, GameUI, UI and audio), then releases remaining
UIManager state. It destroys RenderDefaults before clearing AssetSystem's Registry and before graphics teardown, so generated defaults release while their
asset handles and graphics services still exist. JobSystem/ThreadPool and Allocator outlive these resource owners. Project unmount does not destroy defaults.
GraphicsContext PSO-cache paths and window icon root still come from explicit startup configuration before Storage exists.

这是新增长期 runtime subsystem 时优先考虑的 owner。

Base initialization acquires the process JobSystem before starting graphics and resources. A pool explicitly started by a standalone host transfers to
EngineRuntime at this point. Runtime keeps it available through resource/GPU teardown. See [threading.md](threading.md) for the standalone lifecycle.

Physics3DRuntime initializes before SceneMgr, including CPU-only mode. BeginShutdown stops new physics submissions and Drain joins
the synchronous SDK work. ShutdownScenes and SceneMgr destruction precede SDK teardown; the existing retired-scene render synchronization
is retained. SceneMgr receives the owner explicitly; each Scene's Physics3DSystem builds its own World. Scene::Shutdown clears that
World even when outside Scene references survive. Play retirement retains the Scene/World until the render-recording join;
CPU-only Scenes release without a render wait. See [physics3d.md](physics3d.md) for synchronization and capacity/error semantics.

不要仅因为已有某些 subsystem 提供静态 `Get()`，就绕过 runtime ownership 再创建新的独立 singleton。

静态访问接口和实际 ownership 是两个问题。

## Frame orchestration

`Application` 的 frame loop 被拆成多个阶段，包括：

```text
BeginFrame
UpdateInputAndEvents
UpdateResources
UpdateLayers
UpdateScenes
PrepareRender
RenderFrame
RenderEditor
PresentFrame
EndFrame
```

具体调用顺序应以 `Application.cpp` 当前实现为准。

`Application::_before_render` is an owner-thread delegate invoked by `PrepareRender`, after scene update and before
`RenderPipeline::Render`. Entry-point-owned diagnostics can pair it with `_before_update` / `_after_update` to measure
the logic span separately from rendering. Callers must unsubscribe before destruction. It does not imply that native
recording/submission has finished: serialized DX12 drains queued render commands during Present. M4's opt-in tool
collector retains separate logic, frontend, native-recording and frame-fence-wait scopes; it does not sum them into frame wall time.

新增帧级同步点时，必须先明确它属于：

- 输入/事件；
- resource publish/reload；
- scene mutation；
- render preparation；
- render submission；
- frame cleanup。

不要把“任何需要每帧执行的工作”都塞入一个通用 Tick。

## Main thread and render thread

`Application` 暴露：

```text
WaitForRender
WaitForMain
NotifyMain
NotifyRender
SetMultiThreadRendering
```

`RenderPipeline` 也通过 frame pending 状态与 Application 协调。
该状态初始为 false，仅实际提交 Present/terminal 后置为 pending；`WaitForPendingRenderFrame` 只 join 真实 pending 工作，frame 0 的首次提交也必须恰好消费一次完成通知。

因此修改以下内容时必须检查 render thread 同步：

- Scene lifetime；
- runtime scene retirement；
- GPU resource destruction；
- render command ownership；
- frame resource reuse；
- Editor 切换场景/play mode。

## Shutdown model

Thread scratch pages are owned by the scratch registry initialized by `Allocator::Init()`. Runtime/host teardown must first stop and join
scratch users. `Allocator::Shutdown()` then releases every registered scratch instance before allocator leak reporting and destruction.
An active scratch marker refuses teardown; thread-local borrowed pointers never free pages during TLS destruction. Explicit standalone
LinearAllocator instances remain caller-owned and must also be destroyed before this allocator boundary.

当前存在明确的 staged shutdown 概念：

```text
BeginShutdown
Drain
Shutdown
```

新增 subsystem 不应只有析构函数兜底。

如果 subsystem 可能拥有：

- worker jobs；
- async IO；
- callbacks；
- queued main-thread operations；
- GPU resources；
- external connection；
- plugin DLL code；

则应设计明确的：

```text
stop accepting new work
→ drain/cancel outstanding work
→ detach callbacks
→ release dependent resources
→ destroy subsystem
```

插件系统尤其必须遵守这一点：不能在仍有 callback/job/RenderFeature 指向 DLL 代码时卸载动态库。

### Frame/image capture retirement

`EngineRuntime::Shutdown` calls BeginShutdown and Drain before cancelling FrameCapture and shutting down ImageCaptureService. Drain joins
recording/jobs, waits for GPU completion and joins jobs again because fence callbacks can enqueue work. FrameCapture cancellation detaches pending
result transports while the shared image service still exists; ImageCaptureService then stops accepting requests, cancels unfinished sessions,
joins its existing background encoding/conversion futures outside the session lock, and clears sessions before graphics resources and the
background pool are destroyed.

A historical image slot owns immutable CPU pixels when ready and uses weak-slot callbacks for pending readbacks. Cancellation/release suppresses
later publication but retains submitted native resources and readback accounting until their actual fence retires. `ReleaseMemorySession` requests
cleanup rather than immediately erasing a session: Tick removes only terminal memory sessions with no in-flight readbacks and no unfinished
encoding futures. UI upload textures belong to the Editor main-thread panel cache and retire through the ordinary RHI resource lifetime;
background image completion does not own Editor widgets.

## New subsystem checklist

新增长期 runtime subsystem 前至少回答：

```text
Owner:
Initialize after:
Initialize before:
Tick phase:
Thread affinity:
Dependencies:
Shutdown before:
Drain requirements:
Editor-only or runtime:
Static access required:
```

这些信息应写入 architecture 文档或对应 ExecPlan。

## Current limitation

当前 runtime 仍混合使用：

- explicit owner；
- static `Get()` / singleton access；
- raw pointer to global service；
- subsystem-internal global state。

架构文档不假设这些问题已经被完全解决。

新增代码的目标是不要继续扩大隐式 ownership。

During shutdown, Application disables event handling before releasing layers and runtime services. OnEvent checks this
flag before platform/layer dispatch, since DestroyWindow can synchronously emit events after LayerStack destruction.

Packaged Player loads the startup scene, enters SceneMgr Play mode, then ticks and binds the runtime scene camera.
This is the ordinary startup path, including launches without validation flags; scripts and Physics3D use that mode.

Player owns its RenderPipeline. After stopping render submission, Player waits for GPU completion
before deleting that pipeline and its renderers/features. Application's subsequent shutdown wait is
still retained; it does not authorize releasing Player-owned GPU resources before the earlier wait.

Player's `player.json` optionally accepts `userDataRoot`, a nonempty absolute directory without `..` components.
It supplies the existing runtime project's user-data root and default cache directory; omitting it retains
the system-profile `AiluEngine/Player/` default. Invalid overrides are rejected before Application/GPU initialization
with an explicit stderr diagnostic. This permits isolated runtime validation without writing into the user's profile.

The main Win32 window consumes WM_CLOSE as an application exit request and keeps its HWND alive. Runtime graphics
shutdown releases GPU/swapchain state before the owned window reaches WinWindow::Shutdown and DestroyWindow.
WM_DESTROY remains the actual destruction notification/fallback. Application's event-handling gate suppresses repeated
close notifications during teardown. Secondary windows retain the default WM_CLOSE behavior. Destroying the main HWND
before GPU drain can stall queue completion when the PIX GPU Capturer is loaded.

After successful initialization, Editor's WinMain owns a local finalizer for the concrete EditorApp. Normal exits and
handled C++ exceptions run EditorApp::Finalize before Application/EngineRuntime member destruction. Finalization is not
retried after partial teardown failure. Partial initialization and fatal native exceptions remain separate failure paths.

When `Editor.exe` starts in UI-only launcher mode (`_require_project=false`, `_ui_only=true`), `Application` keeps base
`GraphicsContext`, `AssetSystem` (Engine/Editor domains), `JobSystem`, `InputSystem`, and `UI::UIManager`
(`_ui_only_manager_owned`) alive across project load failures. Launcher handoff mounts the project via
`AssetSystem::MountProject` / `UnmountProject` and starts/stops per-project runtime subsystems through
`EngineRuntime::InitializeProjectServices` / `ShutdownProjectServices` (skipping `UIManager` re-init/teardown when
launcher-owned) plus `Application::CreateAndPushImGuiLayerForHandoff` / `DestroyImGuiLayerForRollback`. While `_ui_only_mode`
is true, `Application::RenderEditor()` skips ImGui frame recording even if `ImGUILayer` has been constructed during an
uncommitted stage, and `Render::GpuCommandWorker::Stop()` (owned by `GraphicsContext`) clears `_worker_thread` after join so `SetMultiThreadRendering`
toggles safely across commit and rollback.

## Native window move/size frames


WinWindow starts a per-window 16 ms Win32 timer inside WM_ENTERSIZEMOVE and removes it on
WM_EXITSIZEMOVE or destruction. WM_TIMER emits WindowModalTickEvent through the existing platform event path
(including floating Dock hosts). Application consumes it before layer dispatch and runs LogicLoop plus the
main-thread dispatcher without pumping window messages. Frame and modal callback guards reject reentry;
paused, exiting, batch, and separate-logic-thread modes do not execute modal frames. Simulation time keeps
advancing while moving or resizing. Resize continues through the existing swapchain synchronization path.
WM_PAINT validates the native update region with BeginPaint/EndPaint; DX12 owns content presentation.
Returning without validating that region causes repeated WM_PAINT messages to starve the lower-priority WM_TIMER.

## Default keyboard Button press edges

The window event bridge latches physical pressed/released edges in `Input` before the Application frame snapshot.
`KeyboardDevice::Poll` preserves both the final held value and the latched press independently. For a default Button action that ends up released,
InputAction can emit the missed press from an unconsumed binding after applying its processors. `GetValue()` and composite/value axes retain the real
released value; `GetPerformedValue()` carries the instantaneous press to both action and InputSystem listeners.
Overrides, composites and explicit interactions retain their own evaluation path. Another held binding does not cause a duplicate press.
This does not change the polling owner or introduce a second input update loop. `InputButtonEdgeSmoke` exercises the actual DLL/backend without a window.

## Concrete lifecycle APIs

Application, TimeMgr and ScriptSystem expose their lifecycle methods directly; the unused IRuntimeModule base was removed.
Application retains its virtual destructor and overridable Initialize/Finalize/Tick contract for Editor/Player subclasses.
Lua lifecycle lookup uses only `on_create`, `on_enable`, `on_disable`, `on_fixed_update`, `on_update`, `on_late_update`, `on_destroy`, `on_reload`.
No PascalCase fallback remains; shipped script fixtures use the snake_case contract.

### VFX authoring preview owner

EditorApp's project services own AutomationVfxPreviewService. Its existing update/render subscriptions drive bounded independent previews;
ShutdownEditorServices unsubscribes those hooks, drains rendering, cancels capture work and closes previews before deleting the render pipeline
or runtime project services. Readback jobs retain owned image/resource data and generation guards, never a borrowed Editor widget or active Scene.
The existing `--exit-after-frames` lifecycle option requests application exit when no native Window exists, so offscreen validation can shut down normally.

ImageCaptureService::ReleaseSession requests retirement of either file or memory session metadata. Existing Tick cleanup still requires a
terminal state, no in-flight readbacks and ready encoding futures. VFX capture owners copy final metadata before release; read APIs use only
their bounded retained manifest and internally generated artifact paths. ReleaseMemorySession keeps its memory-sink-only compatibility behavior.

AnimationClipLibrary was removed by asset-system convergence. AssetSystem still drains work before releasing runtime/Registry owners and allocator teardown;
there is no legacy static Clip owning cache to clear or preserve.


## Scene documents and runtime owners

AssetSystem/Registry own published SceneAssetDocument versions, not active ECS Scene instances. SceneMgr owns editing, Play and temporary instances and
retains the appropriate document identity pin/snapshot for opened assets. Open prepares and validates a complete replacement before changing mode/active Scene;
load failure preserves the previous scene and Play/Simulate state. Play clones its editing snapshot with independent runtime systems and GPU caches, and Ref
retirement retains the previous instance through the existing render recording join. ShutdownScenes clears worlds/scripts and owned prepared resource bundles
before Physics3DRuntime/resource/GPU teardown, including when external Scene references survive. Document reload never automatically replaces live ECS.

### Streaming delivery owners

SceneMgr transfers the authored streaming budget into its runtime coordinator at creation. An opted-in Editor host can open streaming-enabled documents as partial Edit Scenes while retaining the complete immutable SceneAssetDocument snapshot; Save overlays loaded entity edits and subtree tombstones onto the full document. A partial Play/runtime Scene remains rejected as EntitySerializer's complete Scene capture or SceneMgr Save input. Editor edit sessions owner-pin each loaded optional root and use a runtime-only minimum 1,000,000-unit unload radius. Disabling Edit streaming drains all roots through owner ticks before the Scene returns to eager mode. The native Scene Streaming panel owns manual demand tokens and debug source revision plus coordinator epoch, so an old panel cannot release requests or clear a replacement scheduler override. Automation owns bounded request/session records with weak Scene identities and coordinator epochs; owner Tick performs cleanup on the logic thread. These adapters do not extend Scene lifetime, create a resource cache, or mutate ECS from workers. Actual group deletion/resource release retain the existing Scene mutation/render join and independent GPU fence retirement boundaries.

Scene Settings edits the complete active Edit Scene through shared authored-state validation and the existing native command history. It holds weak Scene identity and value-only group/root rows, refreshes on Scene/structure/streaming-authoring changes and releases focused drafts before history navigation. Named configuration groups own no runtime demand or entity lifetime; their atomic roots remain independent scheduler groups. Runtime budget edits cannot change default policy after the immutable policy graph has been resolved.

EditorApp owns a before-update adapter for the active streaming instance. It updates the real SceneView source in Edit and MainCamera source in Play each
frame, preserving independent debug overrides. It samples actual desired group states at 100 ms intervals through the existing EditorProgressService:
only Loaded contributes completion; Queued/Loading and Ready awaiting ECS integration remain pending. Failures terminate the task; instance/coordinator
changes cancel old tasks, while completing a disable-to-full-load transition completes its task. The adapter retains values and a progress handle, not
Scene/resource ownership. Finalize unsubscribes before progress/project teardown. Temporary Scene entry suspends the editing coordinator and close rebuilds
it over the retained full document/live overlay; disabled-but-still-partial Scenes cannot enter Play, and partial Edit simulation is explicitly rejected.

## Background script source changes

EditorApp owns a before_update subscription parallel to its existing scene progress tick. When resource reload is configured,
a steady-clock 250ms throttle polls only ScriptSystem tracked loaded sources and known module paths through FileWatchService::PollFiles
and the existing dispatcher. It does not depend on foreground focus or paused game delta time. PollFiles shares the normal watcher baseline
without clearing unrelated paths; the existing OnGetFocus full scan remains. The subscription is removed before project service shutdown.
Manual GameplayRunSession still needs an explicit step safe point to apply queued reloads; status reads do not advance simulation.
NoLua returns no tracked script paths. File polling compares modification timestamps; preserving the same timestamp can hide an external edit.
