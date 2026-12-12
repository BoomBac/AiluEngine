# M1 — Target Lock & Immediate Stroke Input

## Purpose / Scope / Non-goals
Remove GPU ID picking from the terrain brush critical path, preserve input continuity and safe transaction boundaries. Keep legacy Region and spatial Dab algorithm temporarily. No new brush schema, overlay or session memory architecture yet.

## Baseline / Relevant Files
README B01/B02/B09. `RenderView.h/.cpp`: MouseDown/Move/Up callbacks, `TerrainBrushHit`, `TerrainPressIsCurrent`, `RequestTerrainBrushSample`, `UpdateTerrainBrush`, `SetTerrainEditor`, cancel/complete; `TerrainAssetEditor.h/.cpp`: Begin/Continue/Finish/Cancel, SetBrushEnabled, CheckSessionBoundary. Audit `UIManager::_capture_target`, viewport coordinate conversions, active camera, input routing, existing normal selection and camera controls. `PickPass.cpp` is evidence only: ordinary picking stays unchanged. `TerrainQuery.h`: RaycastTerrain.

## Architecture Constraints / Target Outcome
CPU terrain hit is authoritative for interactive brush when mode owns LMB. Do not modify world/asset or remove revision and permission checks. Keep the existing translation-only instance transform behavior. Target selection frozen for a press, later for edit mode in M4. A single valid click changes terrain once (legacy Dab), no asynchronous callback decides completion.

## Implementation

### 1. Measure first
Set up flat 1025²/1024² and 2049²/2048² terrains, one terrain under a mesh, one shared-asset instance. Default editor camera, fixed viewport, same resolution, 30/60/120 FPS caps if supported. Capture quick click, 2s hold, 3s drag, 100 short strokes. Add bounded Tracy scopes/counters or use existing instrumentation: input→CPU hit, hit→apply, apply→queue preview, preview recorded/completed sequences, Begin/Commit time, queued sample count, breaks by reason, memory and failed budget reason. Record baseline in progress. No per-Dab log spam or GPU wait solely for measuring. Distinguish CPU submit vs visible frame and GPU completion.

### 2. Input contract
Use one owner-thread press state (Idle, Pressed, StrokeActive, Ending; M3 may add draining). At down, verify edit mode, viewport, selected entity, visible/enabled TerrainComponent, GUID matches editor, scene and asset valid/writable, Play disabled, translation valid; resolve/pin baseline through existing session. Capture pointer through existing UI facilities, store scene/entity/GUID, snapshot and edit revisions. LMB owned by brush suppresses selection and transform gizmo. Mouse move contributes ordered positions; no GPU request, no last-move replacement with a path break. Use CPU hit against Working when active, otherwise snapshot (reuse `TryGetWorkingTerrain`). Reject non-finite/out-of-bounds positions. Reuse view conversion; do not assume pixel coordinates = render texture coordinates.

- On hit: first valid hit `BeginStroke`; subsequent hit `ContinueStroke`. Until M2, identical position can skip legacy Dab. Keep a real miss marker: outside viewport/terrain → `BreakStrokePath`, no bridge across invalid gap. When valid again, restart spatial path, not a huge line across gap. Ordinary Mesh occlusion is intentionally not a blocker in edit mode for this version; do not introduce expensive mesh raycast or GPU fence. Surface this policy in M4 status.
- On mouse up: consume last valid position exactly once (dedup identical position only in M1); if active, finish synchronously on owner thread. Release capture and clear press even when hit fails. No pending GPU state. If mouse exits viewport while captured, do not paint outside; valid prefix can commit at release.
- Esc/capture lost/focus lost (without release)/scene switch/Play/selection changed/asset changed/read-only/deletion/revision conflict/editor close: cancel safely, clear press and preview. Preserve current behavior for capture-loss cancellation; don't accidentally process normal click after brush cancellation. RMB navigation may be used while idle; while pressed end/cancel according to explicit policy: cancel on start of navigation. Never change camera mid-segment and then bridge old projection.
- Track one `_terrain_input_generation` if still useful for invalidation, remove `_terrain_pick_pending`, `_terrain_pick_pending_frames`, `_terrain_pick_request_id`, `_terrain_has_pending_move`, `_terrain_break_before_pending`, `_terrain_finish_pending` if no other uses. No remaining callback captures for brush. Keep `_terrain_press_snapshot` until finish/abort. Review stale state on all early returns and multi-SceneView switch.

### 3. Error / safety cleanup
Pass `String error` through `TerrainAssetEditor::ApplyStrokeSamples` into `TerrainEditSession` rather than generic report. Preserve existing rollback behavior in M1; classify error with operation/target context, do not print data every frame. Fix `kOperationNames` unsafe indexing by total `TerrainOperationName(ETerrainOperation)` switch including CarveSpline/FlattenSpline/GenerateMask and unknown fallback, separate user-visible tool selector list from enum indexes. No implicit addition of those tools to sculpt panel yet.

### 4. Code shape (illustrative names, reuse existing)
```cpp
void SceneView::HandleTerrainPointerDown(Vector2f view_position);
void SceneView::HandleTerrainPointerMove(Vector2f view_position);
void SceneView::HandleTerrainPointerUp(Vector2f view_position);
void SceneView::CancelTerrainPress();
bool SceneView::TerrainBrushHit(Vector2f view_position, Vector2f &terrain_position, Vector3f &world_position) const;
```
Do not add separate input routing framework. If existing callbacks suffice, keep methods minimal. One route for each mouse event; `UpdateTerrainBrush` validates context and hover, no duplicate spatial Dab. M2 adds continuous tick deliberately.

## Validation / Acceptance Criteria
| ID | Gate |
|---|---|
| M1-A | Instrumented baseline recorded or explicitly blocked with reason; same scene usable for later comparisons |
| M1-B | 20 quick clicks and 20 fast drags: immediate CPU Begin/Continue, no GPU PickID/Readback or GPU synchronous wait in brush path; no duplicate mouseup Dab |
| M1-C | CPU hit follows current working heightfield; no cross-gap bridge; same legacy profile and spacing; stationary still legacy until M2 |
| M1-D | release outside/capture loss/Esc/scene switch/Play/revision conflict/close tested; no stuck capture, no stale publish or preview; normal mesh picking works outside mode |
| M1-E | Correct error messages; history for all 11 operation types and unknown value does not crash; existing Agent region operation and Undo still work |

Run one relevant build (Editor/Engine as affected), existing picking/terrain harness, manual viewport smoke; record exact command and trace. Failure or unrun required test blocks M2.

## Progress / Decision Log / Surprises & Discoveries / Outcomes / Resume Protocol
Maintain in progress.md; phase completes only on all gates. Note intentional through-mesh edit policy and baseline measurements. Then move to M2, not UI polish.
