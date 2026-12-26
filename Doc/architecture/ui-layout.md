# UI layout

Editor UI 的配色、密度、字体/图标、控件状态与代码生成约束见 [UI design system](ui-design-system.md)。
本文描述布局、ownership 与当前实现行为；设计规范不替代这些边界。

## Ownership and update

UIRenderer builds paint input on Main and can record the ordinary Editor overlay in a single joined job. Its mutable materials, statistics and command
buffer have one producer during that job. DrawerBlock geometry and widget texture-cache quads are indexed by FrameResourceManager's fenced slot;
Prepare reserves popup-backdrop blocks for that slot so Record does not create geometry resources on demand. Shared RT content still follows queue order.
The pipeline consumes the job's completion result before submitting its commands, and cancels partial UI packets on failure.

`Widget` owns a root `UIElement`. Elements own their children and each child has a slot created by its parent.
`UIElement::MeasureDesiredSize` reports a desired size; containers arrange children into local rectangles during
`Update`. Slot size policies are interpreted by the parent. Several controls also apply fixed slot dimensions when
reporting desired size, independently for each axis. `MeasureDesiredSize(available_width)` adds an optional outer-width constraint;
negative width means unconstrained and the base implementation delegates to the existing no-argument virtual method for custom elements.
Canvas, LinearBox, Border, CollapsibleView, SplitView and ListView propagate width to their content. LinearBox allocates horizontal Fill widths before
remeasuring Auto heights. ScrollView solves scrollbar visibility from a no-bar candidate and remeasures at the resulting viewport width before
clamping offsets. Auto-width content keeps its intrinsic width unless it has an explicit wrap cap; Fixed/Fill content receives its final width.

`Text::SetAutoWrap(true)` enables measured UTF-8 soft wrapping; it defaults to false. `SetWrapWidth(width)` optionally caps text content width,
with zero selecting the supplied layout width. Text padding is subtracted from the outer constraint. Original `_text`, GetText(), text-change events,
serialization and clipboard copying retain the source string; synthetic line breaks only exist in the cached display layout. Display-to-source byte
offsets support hit testing and selection across wrapped lines, and pointer hits use UTF-8 codepoint boundaries. Explicit source newlines remain intact.
Text's no-argument measurement retains its last width constraint; explicit `MeasureDesiredSize(-1)` requests natural measurement. Actual arrangement
also updates the display width, while supported containers measure Auto height at the constrained width in the same layout pass.

The reflected `_auto_wrap=false` and `_wrap_width=0` defaults preserve old WidgetAssets that omit these properties. Font face/revision/size, host pixel ratio,
source text and effective width invalidate the layout cache. Memory Insights Snapshot details and CPU Owner Inspector use ordinary wrapping Text in
ScrollViews; Tooltip uses wrapping Text with a window-bounded cap. Table cells keep virtualization/self-painting and use the same wrapping kernel.
`TextRenderer::WrapTextToWidthResult` returns display text and source offsets; its optional line limit reports truncation and stops at the consumed
source prefix. Table rendering uses that bounded path and appends its existing ellipsis; long hidden suffixes are not laid out merely to discard them.
The String-only wrapper remains available for callers that only need unbounded display text.

Widget document validation rejects children on Text/Image/ProgressBar leaves and more than one content child on Border before deserialization
invokes parent callbacks. Empty `_children: []` and omitted `_children` both represent a leaf. Documents must preserve the parent-owned slot type.

DockManager::AddDock uses the focused native window as host and falls back to the main window when focus is temporarily null (for example during
native menu activation). A new dock must not enter the floating-node map with a null host.

Text/Border/Canvas/LinearBox local `GetStyleOverride()` data is reflected, including its explicit override mask, so WidgetAsset clones and handler
save/reopen retain authored styling independently of the global theme. Live override setters require `InvalidateStyle()` on that element.
Raw color fields alone do not establish a theme override; Inspector/reflected edits use the persisted property override flags.

Layout invalidation propagates towards ancestors; an allocation change also invalidates descendants. Transform
invalidation propagates downwards. Use `SetPadding` to change padding so the content rectangle and layout are
invalidated; `SlotPadding` is read-only. Slot setters and reflected property changes invalidate their owning element.

Inspector's Editor-local ComponentEditorHelpers owns the component property column policy: 120-unit labels, elastic value columns,
right-anchored intrinsic-width switches and 56-unit slider numeric fields. Long labels use measured UTF-8-safe ellipsis and full-label tooltips.
EditorPropertyValueBox clips value paint to its allocation. Theme traversal styles native controls as leaves rather than rewriting
their internal Text/HorizontalBox layout; explicit vector axis slots and compact Tag/Layer slots retain their geometry.
Reflected fallback rows are wrapped at the Editor boundary while keeping CompositeBuilder's original row and child indices alive for observers.
Engine CompositeBuilder retains its generic layout policy. InputBlock's opt-in runtime SetTextRightAligned uses one horizontal offset for
text, selection, caret and mouse hit testing; the default remains left-aligned and serialized content is unchanged. Inspector enables it for property inputs.

## Runtime transform animation

`UIManager` owns `UIAnimationSystem`; it references elements without owning them. `UIRenderer::Prepare` calls
`Animations().TickFrame(Application::Get().GetFrameCount(), TimeMgr::s_delta_time)` before collecting widgets or
testing `NeedsUpdate`. The application frame ID suppresses repeated Prepare calls, including callback reentry;
it is separate from the cyclic GPU frame slot. Evaluation and callbacks use the same thread as Widget updates,
before asynchronous command recording. No worker thread mutates UI elements.

`UIElement` allocates a runtime-only transform presentation on first non-neutral use. Update and Arrange compose
base translation plus offset, base scale times multiplier, and base rotation plus offset (degrees). Base reflected
fields and serialized widget data remain unchanged. Equal presentation values do not invalidate; changed values
use the existing recursive Transform/Paint invalidation and wake OnDemand widgets without Layout invalidation.
World matrices compose local times parent world for the math library's row-vector convention, so a child's scale
or rotation does not transform its parent's window/layout translation. Existing self-slot pivot semantics remain:
draw input includes the element's own arranged rect. A positioned container with a child at local (0,0) provides
a local origin for control scale/rotation without changing the shared layout contract.
UIRenderer encodes each quad vertex's shape-UV anchor in `rect.xy` and transformed edge lengths in `rect.zw`.
The existing vertex shader reconstructs local UV from `(position.xy - rect.xy) / rect.zw`, preserving rounded
brushes and borders under rotation without a new vertex attribute or shader format. Axis-aligned positive-scale
quads retain their previous anchors; uniform window-preview scale/translation preserves this encoding as well.
`ResetPresentation(property)` cancels that property's active tween and restores its neutral value. Presentation
storage adds one pointer to a static element; animated elements retain the small allocation after returning to neutral.

Explicit tweens replace the same target/property from its currently presented value. Different properties run
independently. Finish holds the exact endpoint; cancel holds the current value. Handles use slot plus generation,
survive vector growth, and cannot address reused slots. Completion callbacks are queued, handles retire before
delivery, and Tick dispatches after evaluation. Zero/negative duration writes the endpoint immediately and queues
completion for the next dispatch; callback-created animations advance on the next Tick. Non-finite inputs and
unmounted targets are rejected; non-positive or non-finite dt does not advance time.

Owner changes, unregister, root replacement, Widget destruction, element destruction and deserialization cancel
affected animations, including pending completion delivery. Detach preserves current presentation; remount does
not resume. Same-widget reparent preserves the tween. Hidden/disabled mounted targets continue on the UI clock.
Manager shutdown stops accepting animations and cancels before releasing widget owners. Callbacks should capture
weak references or stable handles. Empty Tick returns in constant time without traversing elements or dirtying UI;
statistics report active instances, evaluations and Tick wall time. Existing axis-aligned clipping and transform
limitations still apply. Animation stats expose one clock sample per UI frame (including an idle early return), active/evaluated
instances, Tick wall time, and sleeping-to-dirty Widget update transitions caused during animation evaluation. Paint-only changes
do not count as Widget update wakes. UIRenderStats mirrors these counters; sampling is distinct from evaluating an active tween.

## Live modal theme surfaces

UIManager keeps modal content opaque over its separately blurred backdrop. The generated color background override is refreshed from the current semantic
Popup surface on SetTheme as well as popup creation, then invalidates that content's paint/style. The same live popup, position, capture and focus remain owned
by the existing popup stack; theme switching does not close/rebuild it. Dialog borders use their dynamic Popup semantic style instead of snapshotting old theme
border colors/widths into overrides. Legacy color/thickness values remain the no-theme fallback.

## Popup and modal input priority

A visible modal consumes unhandled keyboard events after routing to its focused child, including key release and no-focus cases.
This prevents lower Editor layers from executing Delete or other scene commands through an open modal. Closing it restores ordinary key routing.

Without mouse capture, ordinary foreground Widgets also take priority over interaction zones whose registered owner is behind them in the same widget stack.
The zone of that foreground Widget itself and ownerless explicit zones remain exclusive; hidden/retired/other-window Widgets do not bypass zones.
Existing mouse capture dispatch remains authoritative. Floating tool close buttons therefore use their actual drawn z-order even over a Dock tab drag zone.

Active visible popups in the event window, including any open submenu/group member, route above underlying Dock drag/resize interaction zones.
Closing popups have input reception disabled and do not retain this priority. Same-window modal input blocking, existing capture routing and window boundaries
remain in the original UILayer paths. With no popup hit, interaction zones retain their exclusive input behavior. This prevents a visually foreground creation
menu from forwarding its click into the SceneView or a Dock zone beneath it. Implementation is in `UILayer::OnEvent`; native and focused regression evidence
is recorded in the Terrain M3 validation rather than inferred from this source description.

## Popup transitions and teardown

`ShowPopupAt` accepts runtime-only `UIPopupTransition` as its last optional argument. Enter/exit durations default to zero;
existing calls retain synchronous stack removal/unregister/on_close, followed by deferred root destruction in Manager Update.
Modal popups ignore transition configuration and retain their immediate lifecycle and input blocking.
Modal Border content uses an opaque surface from the current theme's `Popup` background tint. The separate window backdrop can still blur;
the dialog no longer samples the whole back buffer as its own panel image, which made Light text unreadable over dark scene pixels.
The shipped Light/Dark `Popup` Button/Input/Border styles use their existing state colors as color brushes; popup ListView menus retain backdrop blur.

Opt-in non-modal popups animate the manager-created Canvas's Y translation offset and opacity multiplier. Initial enter values
are written before first Prepare; widget position, size and serialized content remain base values. Opening can be interrupted
from its current presentation. Closing entries retain registration, z-order and GetPopupWidget identity until finalization;
repeated top-level Hide is a no-op while that top entry closes. Closing entries are excluded from popup-group hit regions and
receive no mouse or keyboard events. Capture/focus/hover/click state and element interaction flags clear immediately. Ordinary
widgets with global input routing disabled still support direct event forwarding, as required by Widget Designer previews.
The separate non-modal backdrop draw uses the root's already-transformed arranged rect and applies its opacity multiplier
once, retaining backdrop ordering through exit. This remains per-draw alpha rather than isolated group composition.

Manager-owned entries carry monotonic IDs, weak content identity and animation handles; completion callbacks capture IDs,
not Widget pointers. Finalization retires identity before cancellation/unregister or user callbacks. Ready exits finalize top
to bottom independently of animation slot order; group close snapshots current IDs, so callback-created popups belong to the
next request. Equal-duration group exits thus preserve top-first callbacks. Different-duration exits finish when ready.
Destroyed/replaced roots, detached content, and externally cancelled transitions are finalized by the next Manager Update.
An on_close callback is delayed only when exit is enabled; callers must keep callback captures valid through finalization.
The coordinate-based API has no anchor-owner relationship: destroying an unrelated anchor does not itself close a popup.

`ClosePopups(window)` synchronously finalizes that host's entries and drains deferred popup roots; null targets all hosts.
It rejects reopening during forced teardown. Application window-close and Editor floating-host reclamation call it before
host/swapchain removal. Dock layout clearing and explicit floating-host close finalize popups before releasing their controls,
since existing close callbacks can refer to those controls. Manager shutdown blocks new popups and finalizes callbacks before renderer shutdown. Direct Widget
Destory/unregister also finalizes its popup; strong references protect the active call from callback reentry. State clearing
snapshots strong element references, and deferred destruction consumes local queues so focus/delegate destructors can reenter.

Popup texture-cache requests retain the existing Geometry fallback. Ordinary widgets still use Geometry/OpaqueTexture/Texture
under their existing eligibility restrictions; animation invalidation rebuilds geometry and cached pixels, then idle reuses them.
OpaqueTexture owners retain an opaque surface while animating children. A nonopaque root (base, multiplier or visual opacity)
falls back to Geometry because the opaque composite forces alpha to one; restoring an opaque root rebuilds and resumes caching.

## Runtime style and opacity animation

`UIButtonStyle::_transition` stores opt-in duration, easing and property mask; missing fields default to zero duration
and mask. Theme/local overrides remain target data. Button and native IconButton draw stable runtime presentation
colors, and Button assigns the same presented foreground to its Text child in that paint. State priority and input
change immediately. State changes and Theme revision resolve once and retarget from the current visible value;
animation evaluation itself only invalidates Paint and never resolves style or layout each frame.

Widget hit paths own Hovered through Enter/Exit. Mouse capture continues delivering Move outside an element for
dragging, so a Move alone must not infer Hovered. Releasing outside clears Pressed/capture without clicking;
retained keyboard focus can still select the focused visual state.

Explicit background/content/border color tweens are supported for the Button family. Custom Button subclasses that
override painting must consume `GetPresentedVisual()` to opt into these colors; existing Editor toolbar subclasses
with custom state mapping retain their immediate rendering and default-disabled transitions. Non-Button color Tween
requests are rejected. Color interpolation uses runtime linear RGBA. Brush identity, texture, UV and slice fields
switch immediately; tint interpolates only when those fields match. Border dimensions and corner radii switch with
the target and are not tweened. Explicit color channels take priority over Theme channels, which retain the latest
resolved target. Completion refreshes revision and returns to that target; a return tween created in Tick first
advances on the following Tick. Cancellation holds the current value and releases priority for the next state or
revision change. Owner changes cancel and snap visual presentation to the latest resolved style.

Elements serialize base opacity (default one); runtime `kOpacityMultiplier` is nonserialized and defaults to one.
`UIControlVisual::_opacity` also defaults to one, including old themes; its local override is applied. Element Render
enters an RAII opacity scope with base opacity times multiplier times presented visual opacity. The renderer multiplies
the parent scope and applies the result once to new vertex alpha at `AppendNode`; RGB, blend modes and scissor are
unchanged. Text, images/icons, quads, borders, lines and window draw routes share that point. Geometry cache/preview
copy the already composed alpha, and texture-cache composition keeps its existing premultiplied-RT blend. Alpha zero
does not change input, visibility or layout. This is per-draw alpha, not isolated Group Opacity; overlapping children
still blend independently. Custom shaders must consume vertex alpha to participate.

## Visibility

`kVisible` participates in layout, drawing and hit testing. `kHide` retains layout space but is not drawn or hit
tested. `kCollapsed` is excluded from parent layout and is also hidden. `SetVisible(false)` retains the historical
hidden-and-occupying-space behavior; use `SetVisibility(kCollapsed)` for no layout space. `SetVisible(true)` restores
visible participation. The existing serialized `kVisible` and `kHide` values retain their numeric values.

## Native hover tooltips

Any native `UIElement` can opt into hover help with `SetTooltip(text)` and read it with `GetTooltip()`. The text is runtime-only;
it does not add reflection or asset serialization fields. Empty text disables that element's hint. A nonempty tooltip also makes
an otherwise decorative leaf eligible for hover hit testing, while preserving its mouse-event flags and explicit hit-test visibility.

`UIManager` owns one `Tooltip` presentation. After its normal update/destruction traversals, it finds the nearest tooltip-bearing
ancestor of the current hover target and waits 0.35s. It creates an input-transparent Widget using the native `Popup` border style
and wrapped text in the source's actual window. Its background is the theme's opaque semantic surface; the Popup style supplies its
border and corner shape. It does not sample a potentially contrasting preview backdrop. Showing it does not open a menu, capture input or change keyboard/preview focus.
Text spacing uses the child's slot margin; Border padding remains its resolved border inset so its background covers the entire hint interior.
The passive Tooltip frame paints the existing floating-window shadow material before its Popup Border, with the same shared16px spread and26%
black opacity as floating Dock windows. It uses widget-local paint order so other floating panels cannot cover the hint's shadow; the shadow adds
no hit area or layout padding and is naturally clipped at the native client edge.
The passive widget uses the existing popup rendering flag so it draws after window decorations such as floating Dock shadows;
it is registered as an ordinary widget, without a popup-stack entry or menu lifecycle.
The controller preserves explicit newlines and literal text, measures soft wrapping with the active font/scale, and positions the
hint beside the cursor in the source's actual native client window, flipping left/up at its edges and clamping to that client area. Position updates
independently of text wrapping, so unchanged text follows movement within large controls without restarting the hover delay. The normal popup/modal
layer remains authoritative; hints are suppressed during modal or drag capture.

Changing source/host, leaving its hover path, hiding any ancestor, clearing its text, destroying its element/widget or losing window
focus hides the presentation. Destruction hooks clear borrowed source pointers immediately; widget unregister happens at the safe
end-of-update phase. UIManager destroys the Tooltip owner before its widget collection. No application-dispatcher callbacks or
new global tooltip service outlive the manager. On-demand source widgets do not need to tick for the hover delay.

Example: `capture_button->SetTooltip("Capture the next frame using the selected mode.");` Text and other native controls use the same API.

## Hit testing

`UIElement::HitTest` walks children first and returns the deepest element under the point. A leaf is returned when
`_is_hit_test_visible` is true and either runtime `_state_flags` keeps `EUIElementState::kMouseEvents` or runtime tooltip text is nonempty.
Tooltip eligibility does not enable action handling. `_state_flags` holds transient interaction state and is not serialized, so authored
click-through chrome uses the serialized `_is_hit_test_visible` flag (`SetHitTestVisible(false)`); it also excludes the
whole subtree. A click-through background panel therefore cannot swallow clicks intended for sibling controls loaded
from a WidgetAsset, and `ProgressBar` is non-hit-testable because it is a read-only display control.

## Containers and slots

- `LinearBox` distributes remaining main-axis space among Fill children by nonnegative weight after fixed/auto sizes
  and margins. Fixed and Auto children may overflow if space is insufficient. Cross-axis size policy selects the size;
  cross alignment positions it. A collapsed child consumes no slot or margin.
- `Canvas` uses position and fixed size, or the child's desired size when size-to-content is set. Anchor layout is
  enabled by `_use_anchor_layout`: child origin equals the parent content origin plus anchor times content size plus
  position, minus the alignment fraction of child size. Old serialized slots without the flag retain their legacy
  position semantics. Desired size does not solve the circular dependency between an anchor and parent size.
- `Border` arranges one child inside its padding and margins. Legacy slots retain left positioning; the serialized
  `_use_border_alignment` flag enables explicit cross alignment. `CrossAlignment` enables this flag.
- `ScrollView` overlays its direct children; use a LinearBox as a child for a sequence. Scroll offsets belong to the
  parent and compose with each child's transform. The viewport excludes padding and visible scrollbar space. ScrollView
  and ListView use a window-space axis-aligned scissor bounding the transformed viewport; rotation is not clipped
  exactly. ListView size-to-content uses its content box's desired height.

`ListView`, `TreeView` and `Dropdown` rebind their internal content pointers after deserialization. A Dropdown with
missing standard content creates a usable hierarchy while retaining other loaded children. Canvas and Border layout
compatibility flags are serialized; changes to their interpretation must account for old assets and Widget Designer.
Widget Designer clamps edited design sizes to 16383 and applies the same limit when sizing its preview render target,
keeping it below the engine's strict 16384 texture assertion.

## Control state and text

Button paint uses the current visual state's foreground after resolving its Text child. Hover, pressed, focused and disabled
state changes invalidate paint, so their text colors do not depend on a separate style-resolution event.

InputBlock font/theme metrics recalculation preserves cursor and selection positions, clamped to valid UTF-8 boundaries.
Replacing the content clears selection as before; empty content resets cursor/selection to zero. Initial mouse-selection state
is false. Theme changes therefore update input metrics without discarding an active selection.

## Dynamic hinted fonts

`UI::UIManager` owns the runtime `Render::FontRasterCache` and `UI::FontAtlasCache`. A theme font may carry a
`FontRasterFace` plus `EFontHinting`; `LayoutRasterText` selects a `FontRasterSize` from logical size times the
owning window's content scale, retains 26.6 physical metrics, and divides metrics back into logical UI units.
Glyph keys are FreeType glyph indices. Pages are 512² linear RGBA8 with white RGB and coverage alpha, appended
without reordering; existing glyph page/UV/revision stays fixed. `FontAtlasCache` publishes one immutable
`Texture2D` per dirty page revision at the UI update point. Draw blocks retain the texture versions they bind;
old versions retire through the GPU resource registry after the submit fence. A layout whose required page
revision is not published is skipped and repainted after publication, so no live atlas is edited in place.
Failing glyph rasterization increments a diagnostic counter and leaves a question-mark fallback rather than
permanently caching a missing glyph.

Raster layouts keep the same font size, local glyph positions and atlas through presentation scale/rotation.
Draw-time physical-pixel origin snapping applies only to translation with an identity 2D linear transform;
scaled, reflected, rotated or sheared text retains continuous transformed vertices instead of rounding each glyph separately.
This preserves static hinted text alignment without introducing per-glyph spacing jumps during scale animation.

`EditorStyle` selects `_ui_font_mode` (`atlas` or `dynamic_hinted`), `_ui_font_hinting` (`native` or
`auto_light`) and per-role TTF fields. The three roles load transactionally; a failed TTF or metrics load
retains the active theme and font references. The old atlas/MSDF path remains available.

`Window::GetContentScale()` is the host-pixel-per-logical-unit contract. `WinWindow` derives it from
`GetDpiForWindow`; the Debug automation method `editor.content_scale` can override it for controlled tests.
`Window::SetMinimumClientSize()` specifies a native client-area minimum; `WinWindow` converts it to the outer tracking rectangle
in `WM_GETMINMAXINFO`, including the active non-client frame.
`Text`, `InputBlock` and `UITableElement` use the owning widget's scale for measurement, paint and caret/hit
tests, and a scale change invalidates layout/paint and selects new size instances. The current process is not
per-monitor DPI aware and Editor control geometry is not rescaled; 1.25/1.5 controlled runs validate text
instances, logical metrics and hit consistency only. Real per-monitor DPI and `WM_DPICHANGED` remain follow-up
work until the window/cache coordinate spaces are migrated together.

## Validation boundary

Coordinate and serialization smoke tests exercise representative layout paths. Live Editor window captures additionally
cover scroll clipping, Dropdown popups, TreeView drag indicators and Widget Designer move/resize/undo/redo/anchor drag.
Exact rotated clipping and third-party custom layouts remain outside that coverage; the completed UI layout ExecPlan
records the evidence and follow-ups.


## Editor Dock chrome geometry

DockManager 的生命周期/布局恢复入口、Workspace、布局树操作、交互反馈和浮动宿主分别位于 `Editor/Src/Dock/DockManager*.cpp`。
私有 `DockManagerInternal.h` 共享 DockNode/DockNodeTabItem 模型，类外节点实现只在 `DockNode.cpp` 定义；进程级 DockManager owner 仍仅一份。
拆分不改变节点 ID、布局序列化、输入命中或 Popup/浮窗销毁顺序。

DockTab passes its semantic title height to the active IDockTabItem before applying its rect. DockWindow reserves that
host height when its own title is hidden; nested DockNodeTabItem reserves it before updating the child Dock tree.
EditorStyle supplies the title heights and shared overlap. A title/overlap change invalidates Window geometry and notifies
size subscribers, keeping viewport image bounds and render-output resize inputs consistent. Dock tab inner boxes fill the
actual bar height; close buttons keep a 22px hit region. An Editor-local header draws a solid 2px active rule after its label,
using the shell focus color, without changing the general Border SDF shader or Widget cache modes.
Dock workspace/restore and close actions are atlas icon buttons rather than text placeholders; The Workspace
Reset Layout uses the outlined toolbar style and legacy themes fall back to the flat toolbar style.

Explicit AddDock and ActivateDock recover floating root positions against the owning host: the main host uses its Dock
area, and auxiliary hosts use their local window bounds. Recovery preserves size and positions already inside the area;
oversized roots align to the area origin on the affected axis. Docked children and full-size roots are excluded.
This runs when opening or activating a panel, without changing live drag or resize behavior.


Borderless main-window drag hit testing supports multiple disjoint client rectangles. EditorLayer derives the Toolbar gaps from the arranged left, centered playback and right groups, so playback and window-control buttons stay interactive.


CheckBox supports an opt-in runtime switch appearance through `SetSwitchAppearance`; the default checkbox presentation
and serialized checked state are unchanged. The switch uses the same state brushes, focus, mixed state and change delegate.
Its thumb/track geometry is paint only; the arranged control remains the input target. Inspector enables this presentation.
TreeView rows and their empty drop region explicitly override generic Border backgrounds and borders so flat tree surfaces
do not inherit boxed row edges from the global Border style.

TreeView can opt into transient row numbers with `SetShowRowNumbers`; numbers follow the currently visible, filtered
hierarchy and do not change item IDs or serialized data. WorldOutline enables them. Rebuilt empty drop regions apply
the same transparent, borderless overrides as their initial instances.

The main Workspace tab bar owns a deferred Reset Layout button and a width-dependent drag hint. Reset uses DockManager's
existing backup/reset request; it does not mutate the Dock tree inside the input callback. SceneView reserves a 12px
inset in the source image, output sizing and overlay positions together; GameView retains zero inset.
SceneView glass uses an explicit opt-in brush type (`kBackdropGlassPanel` or `kBackdropGlassLens`) and
`ui_viewport_glass` material, while existing color, texture, backdrop and text shaders are unchanged.
Both use the existing per-source frame blur cache; no extra render target or blur dispatch is created.
The strengthened lens binds the original viewport as a second source; only its narrow interior bevel samples it.
The raw source must not alias the UI output attachment; otherwise the existing blurred texture is used.
`UIBrush::_lens_offset_px` supplies the screen-pixel strength, with EditorStyle `_viewport_lens_offset_px`
clamped to 1.5-8; 1.5 keeps the previous single blurred sample, 5 is the default. The smooth side-normal
blend avoids the signed-distance medial-axis gradient flip inside rectangular corners.
The specialized quad expands only its painted geometry for a small outer shadow, bounded by source UV coverage;
layout, clipping ownership and hit-testing remain the existing Border/Canvas contract.
The glass material uses the existing border-thickness vertex channel as per-material SDF/lens parameters.
These draw nodes retain the backdrop flag, so the dynamic glass is neither cached as a static widget texture nor warped as a window preview.
Its tint is integrated in the backdrop shader; the live child controls are painted afterwards without refraction.
The EditorStyle mode can independently disable the panel or lens material and preserve the plain glass path.
The viewport status displays current projection, entity count and selection. Narrow Output uses time/level/message
columns; full details remain available through the existing context menu and expanded view.
B1 disables full-frame focus borders through EditorStyle while retaining tab accent rules. The optional field defaults
to true for older styles. Theme JSON merging accepts both boolean values as the same semantic type. Consecutive Dock
resets choose distinct backup filenames even when they occur within one second.
Inspector component headers own a native disclosure button that reads the CollapsibleView state, including title-driven
and programmatic changes. CollapsibleView propagates header visual overrides through style invalidation, matching its
content override path. Component More menus validate the scene and selection/structure revisions before removal.

UIManager can own an optional default font. TextRenderer uses it for both layout and drawing, falling back to the
AssetSystem startup font when unset. Changing it invalidates descendant style/layout/paint, including hidden widgets;
Text also keys its layout cache by font identity. The font lives through widget destruction; atlas textures use the
existing AssetSystem resource ownership. Engine does not select Editor presets.

EditorStyle's optional `_ui_font_atlas` and `_ui_font_metrics` contain logical resource URIs. Editor theme application
loads and validates these before committing the theme pair, binds linear non-mipmapped atlas textures, then hands the
font to UIManager. Empty fields retain the startup font for custom styles. Built-in Light/Dark use bundled IBM Plex
Sans Regular MSDF atlas with pinned source/license and generation instructions under `Editor/Res/Fonts/IBMPlexSans`.

The legacy ImGui Common debug window is opt-in through Menu > Window > Common Debug and starts closed. Its visibility
belongs to EditorLayer; closing it does not disable other debug windows or ImGui input routing. An ImGui window can
intercept input above native controls. `render.capture_window` captures native UI before the later ImGui composition;
use an additional presented desktop-window capture when validating ImGui overlays or their absence.

DockWindow has an optional native header-actions container beside its drag spacer and standard window buttons.
AssetBrowser retains references to its navigation and view-control rows and reparents those same elements into the
header for panels with a visible title bar at sufficient width, including panels inside the main Workspace dock.
Narrower panels use the content rows. Reparenting updates the owning Widget
through UIElement::AddChild; there are no duplicate input models.
The zoom slider and item/selection counts occupy the content footer. Compact header breadcrumbs expose ancestors
through a real navigation menu and bound the current folder label width.

InputBlock can display a transient placeholder while empty and unfocused. It does not participate in content, caret
offsets, selection, clipboard or serialization. AssetBrowser enables its Search placeholder when the separate search
label is hidden in the header.

UI text supports body, emphasis and monospace font roles. UIManager owns the three optional font references and
increments a family revision when they change. Missing role faces fall back to the body font, then the startup font.
Editor theme application validates all supplied faces before committing any theme/font state. Text layout caches
include the family revision; measurement, wrapping, hit testing, caret positioning and painting use the same face.
Button, input, table and collapsible-header styles expose the corresponding role without changing content data.
Collapsible headers can uppercase their displayed title; GetTitle and serialized logical titles preserve their case.
B1 supplies Plex Sans Regular, Sans SemiBold and Mono Regular locally; custom themes with empty font paths retain the startup font.

UIControlVisual border widths are independent left/top/right/bottom thicknesses. The default UI shader computes
border coverage as the saturated difference of outer and inner rounded-rectangle coverage; coincident zero-width
edges cancel. Border quads apply this coverage once, while filled rounded brushes retain their outer coverage mask.


## Static images in Widget texture caches

A Widget may retain audited `Texture2D` atlases through `SetTextureCacheStaticImages`. Only draw nodes referencing those
exact textures gain eligibility; readiness, shader/material and backdrop restrictions still apply. Existing per-node
UploadRevision hashing repaints the cache after any used atlas upload. Replacing/removing the declarations dirties the texture cache.
`SetTextureCacheStaticImage` replaces the list with one atlas, or clears it for null, preserving the single-atlas API.
The declaration is runtime-only and separate from `SetTextureCacheImageRevision`, which is the stronger owner contract
for versioned images and published preview RTs. Static-atlas registration does not authorize other images or RenderTextures.
ObjectDetail retains the shared Editor icon atlas and reapplies this declaration to its current content Widget during Update,
including after layout deserialization. Engine UI does not load or recognize Editor resource paths.
WorldOutline likewise retains and reapplies both the Editor B1Controls atlas and Engine UIControls atlas, covering entity/action
icons and native TreeView disclosure arrows without authorizing other images or preview RTs.
Debug `editor.chrome` includes each visible Widget's latest Prepare cache status (Geometry/Repaint/Hit) and invalidation count.
These diagnostics are sampled on the main thread; cache status is not a claim of native-input or visual acceptance.


Dock drag feedback is transient window-local UIRenderer paint owned by DockManager. Workspace and panel tab bars
share a tinted rail, accent baseline and dashed candidate tab; split targets use the same hint fill/border and show
the prospective half-panel. DockTab derives candidate space from arranged titles and action controls; insufficient
space suppresses text rather than drawing over controls. Release instructions occupy available rail space, with a
short label on narrow rails. The source panel is veiled with a dashed outline while dragging. The cursor card uses
DrawWindowWidgetPreview to replay the prepared CPU geometry of the actual content; whole Dock groups replay visible
child widgets in their relative positions. The helper uniformly scales geometry, SDF dimensions and source scissors
into the destination and rebases indices in the current fence-protected window frame blocks. It does not mutate source
paint/cache state, read back GPU pixels, retain source widgets or introduce render targets. Backdrop-sampling quads
are skipped because their source-window dependency is not portable to the preview. Existing Dock hit testing,
commit/cancel, serialization and ownership are unchanged; colors come from the current EditorStyle dock hint fields.


Dock preview placement keeps the rotated card bounds 24 logical units from the cursor, normally to its lower right;
each axis flips at the window edge before final viewport clamping. The card uses a -2.5 degree transform about its
center. UIRenderer window overlays consume frame-local blocks in paint order and separate transform groups so the
card shadow, chrome, text and replayed content share one object transform. The transform is restored before release
badges and other overlays. Ordinary UI keeps the identity object buffer and original scissor path; transformed
blocks use their existing per-block object buffer and transformed axis-aligned scissor bounds. Exact rotated
scissor clipping remains outside the current UI clipping contract. Pools and transform state reset per frame slot
after the existing fence wait; cursor movement does not create a new pool for every matrix value.


During Dock drag paint, the hovered destination receives a 30% black backdrop before target rails, candidate tabs and
release hints. This covers panel/tab destinations and the main Dock fallback area, skips the source/self branch, and
uses the same opacity in Light/Dark. It only emits transient draw commands; hit testing and widget/theme/cache state
are not modified. Moving away or ending/cancelling the drag therefore removes the backdrop on the next frame.


Every Dock drag leaves a visible cancel drop zone over the source title/tab strip (the host title height, clamped
to source bounds). It stays visible while hovering other targets. Returning to this zone shows Release to cancel;
the remaining source content retains the detach action for docked nodes. Floating source/self releases keep the
existing cancel behavior. Paint and hit testing use DockCancelDropRect for identical geometry. EndFloatWindow
handles cancellation before any detach, active-tab extraction or whole-node transfer, retaining the original
node ownership, tab order and active item.

## Shared UI icon atlas

ScrollView arranges children at its padding origin, matching its content scissor; TreeView row numbers do not add the same left inset twice.
Engine UI owns `Icons/UIControls.alasset` and transient `UI::Icon` / `UI::IconButton` helpers in `UI/Icon.h`.
Controls retain AssetSystem texture references and tint white atlas geometry with the current visual foreground.
Tree disclosure, submenu arrows and table sorting use this atlas without an Editor dependency.
Editor may reuse these helpers; texture-cached Widgets must explicitly declare every static atlas they use.
The SVG source and offline rasterizer are documented in `Engine/Res/Icons/UIControls.README.md`.


Dock detach accepts direct Tab-owned DockNodeTabItems as well as Split children and roots. Workspace removal uses the
matching item index through DockTab::RemoveItemAt and normalizes the remaining container before publishing the
detached node as floating. DetachFromTree retains strong references to the source and its parent for the entire
operation, since removing a tab item or floating root may release the last previous owner.


## Dock gestures and native hosts

Dock title/grip and individual Tab handlers initiate docking. Generic client MouseMoved events do not establish
Dock intent: content SplitView, table columns, selections and scrollbars retain their own drag gestures.
Native title whitespace and outer edges belong to Win32 move/resize; only title whitespace is reserved as HTCAPTION.
Dock transfer drains the previous render frame before changing widget hosts or cache resources. Empty native hosts
are reclaimed through the main-thread dispatcher after submission, with render/GPU work drained before swapchain removal.
A center merge can consume its source node; focus must be resolved from the surviving DockWindow after tree normalization.
In hidden-compat mode, floating Dock hosts inherit the hidden window flag. Positioning a hidden WinWindow only moves it;
it does not show or activate the window or change its Z order.


Toolbar focus outlines use UIManager::IsFocusVisible in addition to actual element focus. UILayer switches the
focus indication off on mouse button press and on on keyboard press; mouse movement alone does not hide keyboard
focus. Changing this indication invalidates the focused element's paint without changing focus/capture or layout.
This records input modality; it does not add Tab traversal or keyboard activation to controls that do not implement them.

Table selection and activation are separate. `UITableElement` forwards native left-button double-clicks on valid body cells to the optional
`TableDataSource::OnCellDoubleClicked` callback. It reuses table row/column hit testing and excludes headers, empty space and scrollbars;
the default callback is unhandled. Consumers can inspect selection on a single click and activate a row only on double-click.

`SplitView` reserves and hit-tests its existing 6-unit divider region. Divider painting uses a centered 70% thickness (4.2 units) in both orientations;
layout spacing, cursor feedback and drag hit regions continue to use the full divider thickness.


## Shared Editor asset forms and preview input

`Editor/Inc/Inspector/ComponentEditorHelpers.h` owns the property-row implementation used by Inspector, asset editors and Editor popups.
Inspector labels default to 120 logical units; `AddAssetPropertyRow` takes an explicit width and returns the value container. Asset editors retain
specialized label widths while sharing row geometry. `EditorText` resolves the `Editor.SecondaryText` semantic style when the theme changes;
`Editor.AssetPanel` and `Editor.AssetPreview` are native Border styles defined in both bundled Light and Dark themes. These are Editor-only helpers;
Engine UI retains no dependency on them. Domain colors for curves, axes, warnings and asset previews remain separate from theme surface colors.

`AssetPreviewViewport3D::BindViewportInput` owns the shared orbit, pan, wheel zoom and click-versus-drag handling. `AnimationClipPreview` forwards
binding to its viewport; asset editors supply their joint-selection callback. The image is owned by its Editor window and the viewport must outlive
its input callbacks. This avoids separate camera-input implementations without merging the specialized asset editors.

The retained ImGui Resource Browser keeps its state in `EditorLayer`, clears previews on close, and releases them on layer detach before runtime
shutdown. Sprite previews are keyed by ObjectId instead of raw Sprite addresses. `Common/EditorTheme.h` exposes active theme load/save APIs;
the retired ImGui StyleThemeEditor window is not part of that API.

EditorLayer 保留原生 Toolbar、业务更新和任务状态编排；`EditorDebugImGuiPanels.cpp` 的静态 facade 负责活跃 ImGui 调试面板、UI Reflector 和 Profile 绘制。
面板沿用原 static 状态存储期，ProfileWindow 仍在 Layer 原有构造/析构位置创建和销毁；绘制入口借用 Layer，不新增面板实例 owner。

## Virtualized TreeView and Editor panel invalidation

`UI::TreeView` retains its full logical `_visible_items` hierarchy and 64-bit `TreeItemId` selection/expansion state while virtualizing row widgets inside `ScrollView`: only viewport rows plus a small overscan range are realized between top and bottom spacers, while inactive `TreeViewRow` widgets remain pooled (`EVisibility::kCollapsed`) inside `_content_box` (skipping inline-editing rows and rebuilding only on real model resets). `TreeView::ApplyIncrementalUpdate` splices/removes/refreshes affected subtrees and rebinds visible row presentations without recreating rows, and `RealizeRowForItem` / immediate `ScrollItemIntoView` realize offscreen items on demand (such as inline rename).

Editor panels separate streaming residency churn from user edits and scene identity:
- `WorldOutline` coalesces pure streaming structure batches (excluding cycle caps cleanly via live entity-count guards instead of fixed `1000` caps), applies `Scene::QueryStructureDelta` incrementally, pauses while hidden, and flushes immediately on settle, selection sync, search, or user mutations.
- `ObjectDetail` keys rebuilds on `Scene` lifetime/ID, selection, component-type set, and component-editor `NeedsRebuild`, not global streaming `StructureRevision`; `CompositeBuilder`, `ReflectedPropertyPanel`, and `ComponentEditorContext` re-resolve component instances dynamically via entity handles and `_is_current` predicates rather than storing raw component or widget pointers across dense ECS vector reallocations.
- `SceneStreamingWindow` reuses group rows keyed by root `Guid` and updates only changed text/visibility while skipping hidden frames and redundant `GetAssetDiagnostics(false)` scans; `SceneSettingsWindow` keys root capture on scene lifetime/authoring/non-streaming structure/asset-reload revisions and uses batch `SceneStreamingSystem::BakeGroupBounds`.

These implementation facts do not constitute Light/Dark visual or native-input acceptance; those require current runtime evidence.

## Frontend automation subscribers

UIRenderer::FrontendUpdate returns an event view for main-thread owner callbacks. PrepareFrontend invokes it once per application frame after the fenced frame slot is acquired, before widgets update.
RenderPipeline also invokes PrepareFrontend for offscreen frames that omit UI drawing; Prepare covers the UI-only path. Subscribers must unsubscribe before owner shutdown. The event does not transfer work to a render worker or open a GPU phase.
EditorAutomationService retains RPC futures for methods declaring requires_frontend_upload, then executes them at this point through TickFrontend.
VFX Preview Tick/render submission follows those requests in the same callback; business Update only queues. Registry direct invocation outside the
required phase returns a structured error. Existing methods keep their ordinary main-thread Tick unless explicitly marked.
