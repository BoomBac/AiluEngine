# ObjectDetail static icon texture cache

## Purpose
Restore texture caching for a stationary selected-object Inspector whose component icons use the shared Editor atlas.

## Scope / Non-goals
Declare the exact static Texture2D dependency, retain its lifetime, and preserve unknown-image/dynamic-RT fallback.
Do not grant ObjectDetail the broad owner revision contract used by published AssetBrowser previews.

## Architecture constraints
Widget owns the declared texture reference; Engine UI has no Editor resource dependency. UploadRevision detects image changes.
The declaration is runtime-only; ObjectDetail reapplies it to its current content Widget after layout deserialization.

## Relevant files
Widget.h/.cpp, UIRenderer.h/.cpp, ObjectDetail.h/.cpp, AutomationService.cpp, UISliderHoverSmoke.cpp, ui-layout.md.

## Current milestone
Complete.

## Progress
- [x] M1: Exact static-image declaration and Inspector integration implemented. build-debug and targeted UISliderHoverSmoke build passed. GPU smoke exit 0 covers untracked fallback, exact-atlas hit, upload repaint/settling, another image fallback, live RT fallback, declaration removal and existing owner-versioned previews. Evidence: F:/AiluEngine/TestArtifacts/ObjectDetailTextureCache_20261030_01/smoke.*.
- [x] M2: Independent Geometry/Texture Editor runs used the same selected Static Mesh object. Light/Dark each produced 20/20 Hit samples with zero invalidation-count growth in Texture mode; Geometry samples remained Geometry. Both instances exited 0, and all 15 backup/absence entries per run were reverified. Inspector image comparison and image review passed; focused diff check passed.

## Decision Log
- A per-widget declaration of one shared Texture2D atlas is sufficient; do not whitelist arbitrary textures or RenderTextures.

## Surprises & Discoveries
- Existing ordinary-image fallback rejects Inspector component chevrons and More icons because no image contract is registered.
- AiluHeadTool misparsed a one-line namespace forward declaration. Changed it to the existing multiline form, regenerated and rebuilt successfully.
- The first Texture driver attempt failed opening the named pipe before collecting cache samples. Added bounded connection retry and preserved the failed run.
- This object's material Inspector has a large control tree; full-tree RPC log rewriting slowed the Geometry driver. Reduced repeated diagnostic logging for the Texture run. These runs do not establish FPS or CPU performance improvements.

## Validation
Use existing image-cache smoke, then actual Editor with configuration backup/restore. Evidence under a unique
F:/AiluEngine/TestArtifacts directory. Capture/cache transport, numerical checks and image review are separate levels.

## Outcomes
ObjectDetail now declares only its retained Texture2D icon atlas. Unknown images and live RTs still fall back; published
owner-versioned previews retain their existing behavior. Shader/readiness/backdrop restrictions remain in force.

Evidence: `F:/AiluEngine/TestArtifacts/ObjectDetailTextureCache_20261030_01/report.json`, `smoke.*`, `geometry/` and
`texture-retry/` (the unsuccessful `texture/` attempt is retained). Test executable: the current Debug Editor at
`F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe`; project: `F:/AiluEngine/AiluTestProj/empty.ailuproject`,
opened scene: `pref_test`, selected entity: `new_object_1`. Captures are from the hidden/offscreen 1600x900 test window.

Inspector ROI is 374x770. Geometry-vs-Texture RGB RMS/P99 are Light 0.2846/2 and Dark 1.2012/2
(8-bit channels; bounds RMS <= 3, P99 <= 8). Both cached crops were opened and reviewed: component icons, text, inputs,
sliders and the clipped scroll region remain visible. This covers native object selection, idle caching and programmatic
theme switching, not exhaustive component edit/menu/resize input states or full B1 visual acceptance.
