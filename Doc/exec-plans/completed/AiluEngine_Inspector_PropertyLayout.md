# Inspector property layout

## Purpose
Unify component property columns after material and physics panels showed per-label width changes and centered switches.

## Scope
Audit every registration in ComponentEditorRegistration.cpp: custom editors, MultiComponentEditor, reflected fallback and multi-selection.
Use one ordinary property-row contract, including nested component sections. Reuse the existing native controls and bindings.

## Non-goals
No component data, serialization, undo, physics or scene rendering behavior changes. Do not restyle standalone asset editors or compact object metadata.

## Architecture Constraints
Editor owns this presentation policy. Engine CompositeBuilder remains generic. Existing slots, element ownership, callbacks and observers remain intact.
Retain vector axis grouping, compact Tag/Layer and the separate persistent GUID line. Preserve unrelated dirty Dock layout.

## Baseline
2026-11-29: shared helper and style traversal calculate label fill from each label's byte count; MultiComponentEditor gives switches fill width.
The preceding material fix locally uses 120-unit labels and 56-unit range value fields. Debug and targeted material captures passed.
Doc/exec-plans/TEMPLATE.md is absent; this single-file plan follows the repository's required sections directly.

## Target Outcome
Ordinary labels use 120 logical units and full-label tooltips with measured UTF-8-safe ellipsis. Value controls fill the remaining column and share its right edge.
Following the user's refinement, switches use intrinsic width anchored right, input text and read-only values align right, and slider numeric fields use 56 units.
Long value drawing stays inside its allocated column. Input caret, selection and mouse hit testing must agree with the aligned text origin.
Light/Dark and theme refresh preserve geometry; small axis labels and compact metadata retain their explicit dimensions.

## Relevant Files
- Editor/Inc/Inspector/ComponentEditorHelpers.h
- Editor/Src/Inspector/ComponentEditorRegistration.cpp
- Editor/Src/Inspector/MultiComponentEditor.cpp
- Editor/Src/Inspector/ReflectedPropertyPanel.cpp
- Editor/Src/Inspector/ComponentEditors/StaticMeshComponentEditor.cpp
- Editor/Src/Inspector/ComponentEditors/PersistentIdComponentEditor.cpp
- Engine/Inc/UI/Basic.h and Engine/Src/UI/Basic.cpp
- Doc/architecture/ui-design-system.md
- Doc/architecture/ui-layout.md

## Milestones
### M1 — Shared layout and component audit
Audit every registered component; implement shared label, switch and slider rules; remove the redundant mesh-only layout pass.
Validate source coverage, Debug build, real wide/narrow Light/Dark component geometry and representative images, plus native editing/mixed-state behavior.
Acceptance: all ordinary rows use shared rules; specialized rows are explicitly accounted for; no per-label fill heuristic remains in Inspector;
tested values, undo and mixed selection retain their existing behavior; configuration restoration succeeds.

## Current Milestone
M1 complete for the layout scope. Live coverage limits and a separate reflected-input failure remain explicit below; no subsequent milestone was started.

## Progress
- [x] Inspected UI contracts, component registrations, shared helpers, physics wrappers, multi-edit and reflected fallback.
- [x] Implement common layout and inspect complete diff.
- [x] Debug build and scoped native validation, with individual outcomes and retained failures recorded below.
- [x] Record evidence and synchronize architecture documentation.

## Decision Log
- One subsystem and one independently accepted milestone: use a single ExecPlan.
- Prefer fixed labels with elastic values over a panel-wide percentage, preserving editing space as the Inspector grows.
- Do not rewrite row internals by guessing that every HorizontalBox beginning with Text is a property row; preserve explicit compact/axis layouts.
- User requested evaluating right alignment; adopt a common right boundary for switches, input text and read-only values while retaining full-width dropdowns/sliders.
- Wrap reflected rows without changing the original child indices required by CompositeBuilder observers.
- Use opt-in runtime InputBlock text alignment; preserve serialized data and the default left alignment outside Inspector.
- Expose checkbox checked/mixed and input caret/alignment diagnostics in the existing Debug editor.chrome response to verify native behavior.

## Surprises & Discoveries
- RigidBody/Collider wrappers delegate to MultiComponentEditor even for single selection.
- Fixed axis and metadata slots already distinguish specialized layouts from ordinary fill-label rows.
- Default Light Probe creation aborted the isolated Editor in DX12 draw submission with an unresolved shader (D3DContext.cpp:2873).
- Default empty Skeleton Mesh selection aborted in PickPass.cpp:453 (AABB vector index). These are recorded separately from UI layout results.
- Native property edits use the Editor command history; automation editor.undo uses a different history. Native edit validation must use native Undo/Redo.

## Validation
Artifacts: `F:/AiluEngine/TestArtifacts/InspectorPropertyLayout/`.

- Source: all 25 registrations reviewed. Detailed routes, empty default panels and dynamic-section limits are in `20261130-10/source-audit.md`.
- Build: final `cmake --build --preset build-debug` exited 0. Normal codegen refreshed Basic.gen.h line macros; generated files were not edited manually.
- CPU regression: current Debug UIAnimationSmoke passed; log in `20261129-06/UIAnimationSmoke.log`.
- Geometry/capture: `20261129-06/matrix-verification.json` checks 92 width/theme cases across 23 default panels and 968 labels, including value origins,
  intrinsic-control right edges and preserved vector-axis geometry. PNG transport was verified separately. Conditions: 1920x1080 / 1280x900, 96 DPI, Light/Dark.
- Images: representative physics, reflection, camera, light/probe, sprite, animator and postprocess crops were reviewed at native scale; contact grids retained.
  This is not exhaustive visual acceptance of every collapsed/dynamic branch, popup or control state.
- Bound-material regression: `20261130-11/result.json` passed six width/theme-round-trip captures on an actual assigned material.
- Native input: four groups in `20261130-09/result.json` passed scalar edit/Undo/Redo, right-aligned mouse caret positioning and character insertion,
  switch edit/Undo, mixed-value multi-edit and recovery of distinct original values. The same run's later exploratory reflected typing test failed; its overall FAIL is retained.
- Reflected observers: isolated `20261130-10/result.json` passed scalar dragging and switch writing after reselecting the entity and rebuilding its Inspector.
- Restoration: tracked configurations and scene files restored byte-for-byte. Original dirty Dock bytes match `20261129-01/backup_2.bin`.
- Consolidated report: `20261130-10/report.md` and `acceptance-summary.json`, including final binary hashes and the retained limitations.

## Known Follow-ups
- Light Probe: no live visual PASS; default creation aborts in DX12 draw submission with an unresolved shader. Evidence: `20261129-03/profile/crash.log`.
- Empty Skeleton Mesh: no live visual PASS; selection aborts in PickPass AABB indexing. Evidence: `20261129-04/profile/crash.log`.
- Reflected range character-by-character decimal entry did not retain `0.37` after reselecting in run09; drag and switch writes passed separately in run10.
  Original synchronous observer formatting is a possible cause based on source inspection; no old-binary A/B established attribution. Investigate separately rather than
  claiming that dragging fixes text entry or changing property-commit behavior in this layout task.
- Default empty panels and collapsed/dynamic sections have the source/default-view coverage described in source-audit.md, not exhaustive branch-level acceptance.

## Blockers
No remaining layout implementation blocker. The two rendering assertions block those panels' live validation, not the shared source/layout change.

## Next Step
Layout work is finished. Follow-ups above require separate targeted investigations; preserve their failed evidence.

## Outcomes
Ordinary component rows now use one 120-unit label column, elastic values and a common right boundary for intrinsic controls and input/read-only text.
Slider numbers use 56 units; vector groups, compact metadata and the standalone GUID value retain their dedicated structure. The mesh-only alignment pass was removed.
Reflection wrappers preserve observer row identity and child indices. No scene was saved; unrelated dirty Dock changes were preserved. No commit or push.

## Resume Protocol
Read this file, the relevant UI architecture sections, current helper/registry code and git diff. Preserve the preceding material edits and unrelated Dock changes.
Use cmake --build --preset build-debug only. Resume at the first unchecked item; do not inherit a visual PASS from the preceding material-only task.
