# Docking B-2 visual feedback

## Purpose
Match the supplied B-2 HTML and screenshot across Workspace, panel-tab and edge docking targets.

## Scope / Non-goals
Transient feedback, source dimming, real-content drag thumbnail, theme-driven target styling. Preserve existing hit testing,
commit/cancel, serialization, layout and ownership. No HTML runtime or fabricated AssetBrowser tiles.

## Architecture constraints
Editor DockManager owns interaction. Engine UIRenderer replays already prepared widget geometry during its overlay callback.
Source blocks are immutable. Destination blocks use the existing current frame slot and fence lifecycle. No new render targets,
GPU readback, globals or persisted drag state. Both themes use existing EditorStyle hint colors.

## Relevant files
Editor/Src/Dock/DockManager.cpp; Editor/Inc/Dock/DockWindow.h; Editor/Src/Dock/DockWindow.cpp;
Engine/Inc/UI/UIRenderer.h; Engine/Inc/UI/DrawerBlock.h; Engine/Src/UI/UIRenderer.cpp;
Test/UIWidgetPreviewRegression.py; Test/DockPreviewTransformRegression.py; Doc/architecture/ui-layout.md.

## Current milestone
M1 implementation and CPU/build checks complete; M2 native visual acceptance remains open.

## Progress
- Implemented shared target feedback, dashed tab candidate, rail release hint, source veil and real widget/group thumbnail.
- CPU regression passed for source scissors, letterboxing, nonzero index rebasing, SDF scale, resource identities and source immutability.
- Final screenshot-follow-up `cmake --build --preset build-debug`: PASS (exit 0), including Engine_d.dll and Editor.exe.
- Cursor/tilt follow-up: Debug build PASS (exit 0); production geometry replay regression PASS.
- Production placement/engine math/window block regression PASS: cursor exclusion across viewport grid, edge flipping, pivot/angle,
  scissor bounds, material paint order, transform isolation and stable pool size across 120 frames.
- Native drag screenshots are not yet available; cua inventory returned apps=[] and browsers=[] on this follow-up. No visual PASS is claimed.

## Decision Log
- Replay source geometry rather than cloning widgets or showing mock data. Backdrop sampling is skipped; the card surface remains beneath it.
- User follow-up: the cursor now sits above-left of the preview with a 24-unit gap to its rotated bounds; flip each axis at window edges.
- Implement -2.5 degree tilt as one window draw group, including shadow, chrome, title and content. Restore identity before other overlays.
- Preserve the ordinary UI identity-buffer/scissor path; rotated scissors follow the existing axis-aligned bounding-box contract.
- User follow-up: dim only the current destination with a 30% black backdrop before its hints, in both themes.
  Skip the source/self branch; no control opacity/state mutation or restoration bookkeeping.
- User follow-up: source title/tab strip is a persistent visible cancel drop zone during drag; remaining source content detaches.
  Cancel wins before every leaf/tab/split or whole-node ownership mutation, preserving active tab and order.
- Keep existing append-to-tab behavior; the candidate is a preview of that append, not a new reordering interaction.

## Workspace detach crash follow-up
- Root cause: DetachFromTree assumed every non-root parent was a Split. Direct Workspace items have Tab parents;
  releasing over the source content reached the Split assertion through EndFloatWindow.
- Fix: remove the exact DockNodeTabItem from its Tab parent, retain strong node/parent references across removal and
  normalization, publish the detached node in floating ownership and update both layouts. Keep normal cancel precedence.
- Existing parent/split paths also retain parent ownership until their final access; deleting the last floating parent
  owner otherwise left a raw parent in use.
- Regression now executes production DetachFromTree instead of a stub. It covers sole/multiple Workspace items,
  leaf/tab/split source nodes, sole owning Workspace references, and final-owner split parent removal.
- Old implementation reproduction: same parent Split assertion, expected exit 43 (test replaces assertion abort with a diagnostic exit).
- Fixed production control-flow regression PASS; AddressSanitizer PASS (exit 0); build-debug PASS (exit 0); scoped diff check PASS.
- Evidence: F:/AiluEngine/TestArtifacts/DockingB2_20261030_06/build-debug.log and dock-regression/{before-result.log,asan-result.log}.
- Host DockTab/UI doubles remain; native Editor drag and GPU lifecycle acceptance are still pending.

## Surprises & Discoveries
- Workspace files carry OneDrive reparse attributes; normal sandbox writes and apply_patch reject them. Authorized edits use elevated shell writes.
- No browser/native app surfaces were exposed by cua inventory during the initial reference inspection.
- Test/DockRegression.py defaults to a missing VS path; use the actual VS 18 BuildTools vcvars64.bat.
- Doc/exec-plans/TEMPLATE.md is absent; this record follows the required sections directly.

## Validation
Artifacts: F:/AiluEngine/TestArtifacts/DockingB2_20261030_01 and DockingB2_20261030_02.
Production CPU replay test: PASS, host doubles, no GPU. Final Dock control-flow regressions: PASS.
Final Debug build: PASS (exit 0). Scoped git diff --check: PASS.
Logs: DockingB2_20261030_02/build-debug-final.log; generated regression sources/binaries in preview-regression-final and dock-regression.
Latest follow-up artifacts: F:/AiluEngine/TestArtifacts/DockingB2_20261030_03; build-debug-final.log exit 0;
transform-regression-v2 and preview-regression PASS. Scoped diff check PASS.
Target-dimming follow-up: source guards/paint-order checks PASS; scoped diff check PASS; Debug build PASS (exit 0).
Artifacts: F:/AiluEngine/TestArtifacts/DockingB2_20261030_04/build-debug.log.
Cancel-zone follow-up artifacts: F:/AiluEngine/TestArtifacts/DockingB2_20261030_05.
Dock control-flow regressions PASS, including cancellation across leaf/tab/split and item/whole-node drags;
geometry regression PASS; Debug build PASS (exit 0). Scoped diff check PASS.
Pending: Light/Dark native drag and visual review for tab, edges, detach/cancel and composite groups.

## Outcomes
Implementation available for review; native visual/input acceptance remains open. Preserve this active plan until that evidence exists.
