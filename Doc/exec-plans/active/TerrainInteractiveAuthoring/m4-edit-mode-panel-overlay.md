# M4 — Terrain Edit Mode, Tool Panel & Surface Overlay

## Purpose / Scope / Non-goals
Deliver a compact production workflow: target terrain → edit mode → tool → brush → viewport → Undo/Save. Match the attached `editor-panel.html` information hierarchy, not its HTML implementation. No redesign of entire Editor docking system, no general tool plugin framework or new terrain algorithms. Keep existing advanced region workflows.

## Baseline / Relevant Files
README B03/B04/B09. `TerrainAssetEditor.h/.cpp` BuildControls/RefreshStatus/RefreshLayers/RefreshHistory/SetBrushEnabled/OnOpen/OnClose/CheckSessionBoundary; `TerrainComponentEditor.cpp` Open Terrain Editor/Make Unique, `AssetEditorRegistry`, `RenderView.h/.cpp` SceneView input/hit, existing widget / toolbar / inspector infrastructure, `EditorLayer.cpp` global Undo/Redo, `TerrainRenderer.h/.cpp`, terrain shader and editor Gizmo/overlay features. Inspect actual input mapping and shader integration; do not assume HTML controls have direct equivalents.

## Architecture Constraints / Target Outcome
Single active editing target `{scene, entity, asset GUID}` with valid revision, explicit shared-asset indication and existing Make Unique route. Reuse `TerrainAssetEditor` as host if adequate; a small mode state and sampler may be separate, but no new global service or duplicate session. Mode, selected tool, brush settings, stroke state, operation UI params are separate. UI event callbacks modify settings, never author data directly outside session.

## Implementation

### 1. Entry and target lifecycle
- TerrainComponent inspector gets primary `Edit Terrain` action (open/reuse terrain asset editor, focus SceneView, enter target mode). Keep existing asset-open path for Generate/Settings if no matching entity; show actionable `Select a terrain instance to sculpt` instead of broken brush checkbox. Only one SceneView owns mode/capture; other views may display preview, not compete for input.
- `Enter` validates instance/permission/visibility/revision and pins via M3; target header shows asset name, instance, dimensions/resolution, shared instance count and Make Unique when supported. Do not Make Unique implicitly. Brush hit uses locked target, not arbitrary selection. Selection changing to another object exits or prompts only if unsaved/active; no paint on unintended entity. With no active stroke, mode switch retains valid session resources. Release or explicit cancel before mode switch; disable settings while draining/committing.
- Esc during stroke rolls back; Esc when idle exits brush mode, not closes asset editor. Scene/Play/close/capture loss follow M1/M3. RMB navigation idle works; LMB reserved for brush only in Sculpt/Paint. Generate/Settings do not consume scene LMB except explicit tool-owned interaction. Save uses existing SaveTerrain/asset save; dirty state actual asset state.

### 2. Panel hierarchy and control contract
Panel can be existing dockable AssetEditor; avoid new docking engine. Width ~300–360 logical px, scroll body, persistent header/footer, scaled for DPI. Use existing UI Button/Slider/Input/Dropdown/asset thumbnail widgets; if icon not available use compact text button rather than invent icon system. Do not recreate whole panel on slider drag; update visible subpanel on mode/tool change only. Preserve per-tool values for current editor/asset session (not global registry), shared size/strength/profile across related tools; do not serialize UI preferences into TerrainAsset content. Settings loaded on reopen if existing editor preference storage cheap; otherwise session-only acceptable.

| Mode | Controls |
|---|---|
| Sculpt | Icon/text grid: Sculpt, Smooth, Flatten. Brush profile Soft/Hard/Sphere/Tip; Size (diameter meters), Strength %, Hardness % (disabled for Hard), current tool-specific rate / kernel radius / target height. Defaults 16m, 35%, 20% hardness, 2m/s, response rate 6/s (M2); clamp by grid / safety limits and update UI |
| Paint | Paint tool and erase-to-base modifier/toggle; four layer slots with actual asset thumbnails or color placeholder, name, selection, layer GUID; base clearly marked. Same profile/size/strength/hardness; paint response. Sample layer via explicit button or shortcut, dominant weight at current hit. No new layer count beyond 4 |
| Generate | Existing Set Height, Raise/Lower, Flatten, Smooth, Noise, Stamp, Paint by Rule, Spline/Mask operations where already exposed; preserve existing Region and Apply Parameters/Preview/Commit behavior. Only show parameters relevant to chosen operation/region; never claim an operation editable by brush if it is procedural only. Agent operations not yet exposed in UI remain callable and historical names correct |
| Settings | Terrain dimensions/read-only resolution, existing RAW import, material layer configuration, shared asset, Recipe history/replay/checkpoint, Advanced Diagnostics collapsible; do not silently reset history. Layer config final transaction in M5; until then explicit destructive confirmation remains |

Footer: Ready, Editing, Finishing, Limit reached, Conflict, Read-only, or no target; concise reason plus actual save/derived readiness. Diagnostics expanded only on request: asset revision, recipe/undo bytes, preview generation and queued/recorded/completed sequence, CPU timing, memory, protection, render/collision state. Undo/Redo buttons use global manager; during active stroke disabled or routed explicitly to cancellation policy. History list refresh on commit, Undo/Redo or revision change only. Long lists virtualize/reuse existing UI if available; do not build a general UI virtualizer solely for this milestone.

### 3. Input affordances
Audit existing camera/editor shortcuts first; do not steal navigation or text field input. Reserve shortcut only while active SceneView has keyboard focus and brush mode owns input. Defaults (document actual mapping in progress if conflicts):
- LMB apply; Shift+LMB reverses Sculpt or paints base layer. Show current modifier with cursor/label. Smooth temporary via `S` if not camera movement; otherwise conflict-free shortcut (e.g. `Ctrl` only if not selection/paint), explicit tool button always works. For M2 semantics temporary smooth selection happens before press, not mid-stroke.
- `[` / `]` size multiplicative e.g. ×1.15 (clamp to safe range), Shift+[ / ] strength step 5%; only when SceneView focus and no text editing. Size updates hover overlay immediately. Parameter changes while pressed disabled/deferred to next stroke to match snapshot semantics.
- Height/layer pick via explicit `Pick` affordance, optionally Alt+LMB only if no conflict with camera navigation; one shot, no transaction, return prior tool. Flatten default first-hit local height; Fixed uses input. Paint dominant channel, base marker; no paint on pick.
- Ctrl+Z/Ctrl+Shift+Z follow existing EditorLayer. Save existing command; Escape behavior above. Mouse press/drag outside/capture release use M1 state machine. Show hints in footer for selected tool.

### 4. Accurate surface brush overlay
Goal: visible boundary is exact horizontal support radius in terrain-local XZ, not arbitrary world radius/falloff. Shader/CPU must share profile formulas/test values from M2. Choose minimal implementation:
1. Build one transient editor overlay descriptor per view `{scene, target entity, guid, center_xz, radius, hardness, profile, strength, reverse, valid, target_height?}` on owner thread; copy immutable descriptor through existing render submission path. No render thread reading editor widget or mutable Working Data. Hover raycast uses current Working; avoid duplicate raycasts within same tick if sample cached and revision/camera unchanged.
2. Prefer an editor-only overlay in existing terrain drawing/editor pass, evaluating local XZ of rendered surface and `EvaluateTerrainBrushWeight` equivalent in shader, color fill proportional to coverage plus antialiased outer and inner outline. Reuse actual preview height geometry/depth; ensure ordinary mesh occludes overlay normally; through-mesh brush policy clearly indicated, outline can be absent behind mesh (optional explicit xray toggle later). Scope overlay to target entity, not every instance sharing asset. Do not alter runtime terrain material state or permanent shader feature variants, no full-screen world position reconstruction if existing terrain draw can supply local coordinates. If current pass cannot safely add this in scope, use sampled draped ring from `SampleSurface` (outer + inner), depth-tested with small offset; fill only when can match surface. Document fallback and do not claim exact filled preview. No new RHI path or general decal system.
3. Visual state: pale cyan normal, orange reverse, muted/red blocked/no target; circle hidden on no hit, UI-hover, navigation or invalid context. Inner contour only where meaningful; hard profile outer outline only. Flatten shows picked height value (optional clipped plane if cheap, not required). Use display size as diameter with radius=half. Offset avoid z-fighting without floating far; test steep slopes and near boundary. Do not use a horizontal `Gizmo::DrawCircle` as final implementation.
4. Clear descriptor on scene switch, release mode, Play or renderer retirement; do not accidentally show overlay in GameView or screenshots unless editor overlay intentionally enabled. No update to published terrain for hover or parameter changes.

### 5. HTML reference
`editor-panel.html` is a self-contained UI demo. Left viewport is a synthetic top-down relief map, supports illustrative input and paint, not the engine algorithm; right panel and state/shortcut behavior are the primary reference. Match functional hierarchy, control labels and disabled states; exact colors/spacing not required. Generate and Settings show current capabilities/advanced controls; no need to implement their dummy simulation behaviors. Use existing editor theme and fonts. Review it before coding panel.

## Validation / Acceptance Criteria
| ID | Gate |
|---|---|
| M4-A | select terrain → Edit Terrain → Sculpt/Smooth/Flatten/Paint in one persistent mode; switching tools doesn't require checking brush enabled; no matching entity gives actionable message |
| M4-B | brush radius/strength/profile controls + keybindings respond immediately, text/camera controls unaffected; temporary modifier and picking semantics correct; proper capture/release and no mesh selection during brush |
| M4-C | on flat and steep slope, outer outline conforms to actual surface/radius, inner correct, invalid hover hides, target entity only, no runtime/game overlay; Undo preview/render state consistent |
| M4-D | 10-minute manual workflow: sculpt ridge, smooth, flatten building pad, paint grass/rock, undo/redo, save. No modal on ordinary operations, no history rebuild each Dab, no stale status |
| M4-E | Generate old operations remain reachable, Settings diagnostics/history accessible, Agent history names safe; test shared target/Make Unique, Play, scene switch, editor close and regression M1–M3 |

One relevant build and manual UI smoke + existing automated capture/harness. Save before/after screenshots locally if available, record path in progress. If actual widgets lack desired affordance, document smallest equivalent; don't silently defer core UI gate.

## Progress / Decision Log / Surprises & Discoveries / Outcomes / Resume Protocol
Record final control map and overlay route, rationale for fallback, screenshots and tests. Only M5 after all gates PASS.
