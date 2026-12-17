# Game UI runtime

Game HUD/menu widgets are the same retained `Widget`/`UIElement` objects used by the Editor; they are not a second
renderer or a world-space UI. This document describes how runtime game UI is owned, presented, driven by scripts and
fed by input.

## Widget authoring validation

`WidgetAssetValidation` checks the existing WidgetAssetDocument JSON before reflected UI deserialization, and checks memory trees before the
Widget handler writes them. Diagnostics identify the asset path, control path and actual/expected types. Child slots are validated against
`UIElement::ChildSlotType()`, which queries the same parent factory as AddChild; there is no separate authoring slot mapping. An invalid Button
Text child slot is rejected before Button::PostDeserialize can assert. Unknown/non-UI types, invalid tree structure, invalid/duplicate element
GUIDs and invalid design size are rejected. Text/Image/ProgressBar leaves cannot contain controls; Border accepts at most one content child.
Failures point to the offending `_children` field or second Border child before construction. A leaf may use `_children: []` or omit `_children`;
omitted children deserialize as an empty list. Legacy missing element GUIDs retain constructor defaults and become persistent on the next save.

Editor Asset Browser and `asset.create kind=widget` share the project-domain `WidgetAuthoring` workflow. Registration of an existing document is
explicit and preserves its GUID; it does not copy a GUID to a different asset path or add Build Profile roots. See [content authoring](content-authoring.md).

## Ownership

`GameUIService` (`Engine/Inc/UI/GameUI.h`) owns every runtime game widget instance:

- `GameUIHandle { _index, _generation }` identifies a slot. Destroyed/reused slots bump the generation, so stale
  handles fail instead of resolving to a different widget.
- `EGameUIOwnership::kScene` instances are released when the active scene changes or shuts down.
  `kPersistent` instances survive scene switches until explicitly destroyed.
- A scene declares its HUD through `SceneAssetDocument._game_ui_asset_guid`; entering play mode instantiates the
  referenced `WidgetAsset` and exposes it as the scene HUD handle (`GetSceneHudHandle`). The non-const accessor synchronizes scene ownership
  on the calling main thread, so Lua `ui.get_scene_hud()` works inside the first `on_create` before UI Tick. The const accessor observes the last
  synchronized handle. Repeated lookup does not create another instance. `UpdateSceneOwnership` guards against synchronous re-entrancy and keeps
  `_auto_scene` null until `LoadSnapshot` finishes so an initial publication reload notification cannot instantiate a duplicate HUD. Widget instantiation uses
  `WidgetAsset::CreateInstance`, which clones the element tree and keeps the authored element GUIDs stable per
  instance; instances never share element objects or the source asset.
- `GameUIService` installs `UITheme::DefaultDark` only when no other theme is set. Packaged games therefore get
  readable defaults, while the Editor keeps its own theme.
- `CreateWidget` / `ui.create_widget` deliberately creates a new instance every time, including for the same template. If a scene-owned instance
  duplicates its scene's declared HUD template, the service logs the scene name, asset name/GUID and existing scene HUD handle. This diagnostic
  preserves intentional multiple instances, including popups.
- Widgets created by `ui.create_widget` inside a ScriptComponent callback belong to that script instance as well as its scene. Component destruction,
  scene unload and successful script prototype rebuild release them after unsubscribing callbacks, even when Lua omits `on_destroy`. Hot reload
  releases old dynamic widgets before `on_reload` (or fallback `on_create`) creates replacements. Explicit `destroy()` is safe and later cleanup
  tolerates its stale handle. A handle borrowed from `ui.get_scene_hud()` is never added to that script owner list. Lua chunk calls outside component
  callbacks remain scene-owned and require explicit `destroy()` or scene teardown. C++ `CreateWidget` ownership is unchanged.

## Presentation & scaling

Game widgets are composited into `RenderPipeline::GameViewOutput` (sRGB LDR). The Editor displays that texture in
GameView; the packaged Player presents the same surface to the window. Scene camera color remains a separate target.
When game UI exists the UI record is serialized after scene rendering so HUD/menu ordering stays deterministic.

`GameUIService::ComputeViewportTransform` maps each widget's `design_size` (or explicit `_reference_resolution`) to the
target viewport via `EGameUIScaleMode`:

- `kExpand` (default): uniformly scales by `min(view_w / design_w, view_h / design_h)` and expands layout along the
  wider/taller axis so edge-anchored elements do not drift.
- `kScaleWithScreenSize`: log-lerps width/height scale factors using `_match_width_or_height`.
- `kLetterbox`: uniformly fits `design_size` centered with viewport offset and hardware scissor clipping.
- `kConstantPixelSize`: 1:1 target pixels without scaling.

Authored Lua can set the presentation policy through `ui.set_scale_mode` and `ui.set_reference_resolution`. For a 1280×720
fixed-coordinate canvas intended to scale with a 16:9 Player window, set `scale_with_screen_size` and reference `(1280, 720)`.
An explicit `constant_pixel_size` requests original pixel geometry even when the window is larger; loading the widget's design size
alone does not override that policy. Mouse hit testing uses the same viewport transform as rendering.

The scale and offset are applied in `UIRenderer::SubmitBlock` (projection + custom scissor scaling/clipping) while layout
and SDF radii remain in design coordinates. For game UI widgets (`Widget::IsGameUI()`), `Widget::ContentScale()` returns
the runtime viewport scale factor instead of window DPI so text rasterization sharpens for viewport size without double
scaling on high-DPI displays.

## Input routing & navigation

`Widget` keeps two window pointers: `_parent` (the window used for editor content scale) and `_input_window` (the
window used only for event routing). `Widget::InputWindow()` prefers `_input_window` and falls back to `_parent`.
`GameUIService` binds `_input_window` directly in Player (`IsPresentingToWindow()`); in the Editor, `GameView` reports
its host window, `ContentWidget()`, arranged `_source` image rectangle, active flag and Dock focus state through
`GameUIService::SetEditorGameViewHost`. `Widget::SetInputViewport` + `WindowToLocalPosition` / `LocalToWindowPosition`
map Editor sub-rectangle or letterboxed Player coordinates cleanly back to design layout coordinates.

`UILayer` filters widgets by `InputWindow() == event._window` and routes Editor `GameView` hits through
`GameUIService::HandleMouseEvent` only inside the host sub-rectangle while `GameView` is active and not occluded by
higher Editor panels. Non-blocking HUD instances (`kHud` default) consume pointer events only when hitting interactive
controls (`Button`, `Slider`, `CheckBox`, `InputBlock`, `Dropdown`, scrolling lists/pickers, selectable text, or
subscribed mouse handlers); decorative or empty regions pass pointer events through to gameplay (`InputRouteState`).

Blocking instances (`kScreen` and `kPopup` default `EGameUIInputMode::kBlocking`) push the high-priority
`__GameUI_Blocking` `InputContext` (`BlocksLowerContexts=true`, `IsUIContext=true`), consuming keyboard/gamepad
channels and resetting blocked lower-priority `InputAction` bindings to neutral without clearing active gameplay
contexts. Closing blocking widgets or losing window focus restores prior contexts and reliably clears `UIManager`
mouse capture.

`UIElement` supports focusability (`SetFocusable`, `CanReceiveFocus` checking visibility/enabled ancestors), separate
`Focused` vs `Hovered` visual state (`UIManager::IsFocusVisible()`), and `OnNavigate` / `OnSubmit` / `OnCancel` events.
Each `GameUIService` widget owns an independent Focus Scope, and `UIManager` popups save/restore `_previous_focus` on
close. `GameUIService` handles keyboard navigation (`Tab`/`Shift+Tab`, arrow keys, `Enter`/`Space`, `Esc`) and drives
gamepad `InputAction` navigation (`UI_Navigate`/`UI_NavigateDpad`/`UI_NavigateStick` with hold-repeat, `UI_Submit`,
`UI_Cancel`) via `GamepadDevice` (XInput plus deterministic test simulation hooks).

## Element handles and control API

`GameUIElementHandle { GameUIHandle _widget, Guid _element }` is the stable element reference. Every operation
resolves the widget by generation and the element by its authored GUID, so stale handles fail with a deterministic
`false`/empty result instead of touching freed objects.

C++ control surface (`GameUIService`):

| Purpose | API |
| --- | --- |
| Lookup | `FindElement`, `FindElementByName` (ambiguity reported), `FindElementHandle`, `FindElementHandleByName` |
| Text | `SetText`, `GetText` (Text and Button labels) |
| Image | `SetImageTexture` (AssetSystem-resolved, service-pinned texture) |
| Progress | `SetProgress`, `GetProgress` (normalized `[0,1]`) |
| Visibility | `SetElementVisible`, `IsElementVisible`, `ShowWidget`, `IsWidgetVisible` |
| Lifetime | `DestroyWidget`, `DestroySceneWidgets` |
| Events | `GetButtonClickView(GameUIElementHandle)` |

`UI::ProgressBar` is a minimal retained control: `SetValue` clamps to `[0,1]`, normalizes non-finite values to zero,
supports four fill directions and background/fill `UIBrush` values, and calls only `InvalidatePaint()` on value change.
It is non-hit-testable by default. Brush GUIDs are resolved through `AssetSystem` and pinned by the element.

## Button events, reload safety & diagnostics

`GameUIService::BindButtonChannels` creates an instance-owned `Delegate<>` for every `Button::OnMouseClick`. Scripts and
native callers subscribe through `GetButtonClickView`. `Delegate::EventView` holds a weak reference to delegate state,
so it remains safe to unsubscribe after the widget is destroyed; the stale view becomes a no-op and cannot alias a
channel created when the instance slot is reused. The active instance owns channel state, with a temporary strong
reference retained during dispatch so a callback may destroy its own widget safely. Likewise, `Widget::OnEvent` holds a
`Ref<Object>` self-guard during dispatch, and `GameUIService` snapshots `_sorted_indices` and retains `Ref<Widget>`
while dispatching input/navigation/cancel handlers so callbacks that destroy or churn instances cannot invalidate loops.

`GameUIService::EnsureAssetReloadListener` subscribes to `AssetSystem::AddAssetReloadedListener`: reloading a `Texture2D`
drops `_bound_textures` so instances rebind safely, and reloading a `WidgetAsset` destroys stale runtime instances
(bumping handle generations so old `GameUIHandle` values fail) and rebuilds the active Scene HUD when in play mode.
`GameUIService::GetDiagnostics()` (`GameUIDiagnostics`) exposes active/total/free widget slots, click/cancel channel and
subscriber counts, pinned textures, blocking widget/context state, registered game widgets, and `UIManager` popup stack
counts (`UIManager::RegisteredWidgetCount`, `UIManager::PopupCount`).

Lua (`Engine/Inc/Framework/Script/ScriptUI.h`, global table `ui`) wraps the C++ API with small value types and GUID-
backed handles; it never exposes `UIElement*` or `Widget*` to Lua:

| Lua | Meaning |
| --- | --- |
| `ui.create_widget(asset_path)` -> `hud` | instantiate a WidgetAsset as a scene-owned widget |
| `ui.get_scene_hud()` -> `hud` | handle for the scene-declared HUD, invalid before it exists |
| `hud:is_valid()`, `hud:show(bool)`, `hud:is_visible()`, `hud:destroy()` | widget lifetime/visibility |
| `hud:find_text/image/progress_bar/button(name)` | typed element handle; invalid on missing/wrong type |
| `text:set_text/get_text/set_visible/is_visible`, `image:set_texture/set_visible/is_visible` | data updates |
| `bar:set_value/get_value/set_visible/is_visible` | progress updates |
| `button:set_text/get_text/set_visible/is_visible`, `button:on_click(fn)`, `button:off(token)` | button events |

`on_click` returns a subscription token. Subscriptions are owned by the invoking `ScriptSystem` instance: scene
unload, component destroy and script reload all clear them before the Lua table is discarded. Callback guards also
recheck that the instance still exists, is enabled and not faulted. Because `on_reload` replaces `on_create` on a
reload rebuild, scripts that define `on_reload` rebind handles/subscriptions there. Explicit bounded scalar `self.state` is migrated before the hook; other fields are recreated.
Faulted callbacks retain diagnostics and retire their epoch/owned UI at the next existing prune safe point after the callback unwinds; the trusted run caller explicitly stops its task run. Arbitrary callback side effects are not rolled back.

Use the declared HUD as a borrowed handle and dynamic creation for independent screens. Avoid recreating a declared HUD on every update:

```lua
function Controller:on_create()
    self.hud = ui.get_scene_hud()
    if self.hud:is_valid() then
        self.hud:find_text("Score"):set_text("0")
    end
    self.pause = ui.create_widget(self.pause_menu)
    self.pause:show(false)
end
```

`Text`, `Border`, `Canvas` and `LinearBox` persist their existing `UIControlVisualOverride` value and mask in `_style_override`. Public C++
`GetStyleOverride().Set...` calls therefore survive `WidgetAsset::CreateInstance()` cloning, handler save/reopen and either global theme.
After changing a live instance's override, call `InvalidateStyle()` on that element. An instance edit does not change its source asset or siblings:

```cpp
label->GetStyleOverride().SetContentColor(Color(0.9f, 0.2f, 0.1f, 1.0f));
label->GetStyleOverride().SetFontSize(27.0f);
label->InvalidateStyle();
UI::UIBrush brush;
brush._type = UI::EUIBrushType::kColor;
brush._tint = Color(0.02f, 0.09f, 0.17f, 0.85f);
panel->GetStyleOverride().SetBackground(brush);
panel->InvalidateStyle();
```

This does not infer overrides from raw default-valued fields. Reflected-property edits continue to restore their persisted
`_property_visual_override_flags`; older documents without `_style_override` keep constructor defaults. Other controls' specialized style overrides
retain their existing runtime-only persistence contract, except Button: it persists its per-state `UIButtonStyleOverride`. A WidgetAsset can supply
its own normal, hover, pressed and keyboard-focus visuals. Unspecified states continue to inherit the current theme.

## Validation

- `Test/GameUIRuntimeSmoke.cpp` covers element handles, instance isolation, scene ownership, serialized hit-test
  flags, click routing, ProgressBar repaint counts, Lua data API, Lua click subscriptions, script/WidgetAsset hot reload,
  callback self-destruction safety, and `GameUIDiagnostics`.
- The runtime smoke also checks scene HUD discovery before UI Tick, intentional same-template instances, automatic ScriptComponent dynamic widget
  teardown/reload, and Text/Border/Canvas overrides across clone/reopen under both light and dark themes. WidgetAssetValidationSmoke checks nonempty
  leaves, excess Border content, exact diagnostic paths and legacy omitted leaf children.
- `Test/GameUIM4AcceptanceSmoke.cpp` validates isolated cooked `manifest_v1` packaging (with `PauseMenu` via
  `additionalAssets` and source `Assets/` removed), Lua `HUDController.lua` + `PauseMenu` runtime/focus/error diagnostics,
  500-iteration create/destroy, blocking open/close and scene enter/exit stress loops, and `1920x1080` `kOnDemand` vs
  every-frame performance baselines.
  It requires an absolute `--runtime-suite` directory, validates/copies the real suite and configuration, and refuses reused/out-of-task output
  roots. The deliberately dynamic String menu path retains the missing-additionalAssets negative; literal/typed static dependencies are collected
  normally. Child stages use hidden startup. Performance metadata, historical image filenames and actual capture dimensions are separate facts;
  the native packaged harness is separate from official Player execution.
- `Test/GameUIInputScalingSmoke.cpp` covers the resolution matrix (`1280x720` to `3440x1440` and `800x600`), scaler
  presets, DPI invariance (`1.0`/`1.5`/`2.0`), Editor GameView sub-rect routing/pass-through, blocking input context
  shielding, mouse capture cancellation, keyboard navigation, UIManager popup focus restoration, and simulated
  `GamepadDevice` action navigation.
- Editor Play Mode and isolated Player acceptance runs verify scaled HUD layout and Dock/SceneView isolation.

## Reusable game UI composition and script ownership

WidgetAsset template/subtree copies are baked independent trees with fresh element GUIDs and recorded provenance. Control presets copy persistent fields; local override flags win. No separate StyleAsset, linked template graph or game-theme resolver is introduced. Runtime instance edits do not mutate source assets.
GameUIService owns bounded keyed lists in ordinary empty VerticalBox/HorizontalBox containers: at most128 keys, template128 nodes/depth128, whole Widget16384 nodes/depth128. Stable keys preserve row objects/GUIDs/focus/click channels; removed/re-added keys get new identity. Invalid keys/templates/capacity reject before mutation. Source-template revision changes require explicit list recreation.
Lua typed Slider/CheckBox data setters use native value semantics and do not synthesize input. List/item references validate full Widget/list generation and row identity. During mutation, owner destruction immediately retires old identity/channels and completes exact cleanup at the mutation boundary.
ScriptInstance tracks owned lists/tweens even on a borrowed Scene HUD. Reload/destroy invalidates callback epoch before unsubscribe, list/tween cleanup and owned-widget destruction; borrowed HUD and unrelated tweens survive. Copied callbacks validate source lifetime and exact instance epoch before delivery. All operations remain on the owner main thread.
Presentation fade/translate/scale uses existing UIAnimationSystem real-time clock and actual handles, cancel/restart, with no separate clock/group-opacity promise. Presentation transforms update geometry observation tokens; a stale ui.interact layout_revision rejects without applying input. Gameplay pause does not pause the UI clock.
Manual GameplayRunSession advances drain the existing ScriptSystem queue at the guarded step safe point, then recheck active run_instance and actual Scene. Domain assertions/captures associate completed-step/run_instance with actual readback frame; layout readiness frame is a separate clock.
Focused native/Lua/scoped NoLua and public MCP repair workflows cover these contracts. Domain Cook/official Player evidence is separate from static Verify and from joint gameplay integration; generated ScriptUI output comes from normal AHT.

## Native keyboard focus in a game HUD

A nonblocking Scene HUD does not automatically create a keyboard navigation scope. Game scripts can choose an initial native target with
`hud:focus("Attack")`; `ScriptUIHud::Focus` resolves the live Widget generation and a focusable named element. Blocking menus choose their
first navigable element. When destroying a menu, the game can explicitly return focus to its HUD opener, for example `hud:focus("Pause")`.
Native Player Tab/Enter events then use the ordinary GameUI navigation/Submit path and real Button callbacks, without Editor/MCP APIs.

Native mouse button UI events currently resolve the accurate platform cursor position, while MouseMoved carries message coordinates.
Posting background button messages alone therefore does not prove a pointer hit at their lParam coordinates. A keyboard acceptance run
must report keyboard Submit, not a strict pointer receipt; foreground physical-pointer behavior and semantic `ui.interact` are separate evidence.
For synthetic `pointer_click` actions, `GameUIService::Interact` calls `Widget::ResetClickState()` before dispatching `kMouseDown` so rapid fixed-step
automation clicks do not accumulate a wall-clock double-click streak and emit `kMouseClick` deterministically.

## Gameplay capture with live UI evidence

`gameplay.capture` optionally accepts 1..128 unique full `widget_handles` for the actual GameView composite. It validates current Widget generation,
completed gameplay step and active runtime Scene, then delegates to the existing ViewCaptureService metadata/readback path. The capture guard retains
a weak run lifetime and checks exact run ID/instance/step; stop, step advancement or scene replacement cannot become evidence for the earlier request.
Metadata includes actual layout revision/frame and output dimensions. Completed PNG transport alone does not prove UI visibility, hit-test correctness
or visual readability; callers compare live metadata, actual pixels and input-caused state changes separately.

Game UI callbacks run at the UI dispatch boundary. Scene mutations such as spawning a facility should be queued by the controller and consumed in
its normal `on_update` safe point so transform propagation finishes before scene render preparation. This is ordinary controller sequencing, without
new scheduling or rollback guarantees. The project-local M5 park example uses one bounded pending request and charges only after successful placement.
