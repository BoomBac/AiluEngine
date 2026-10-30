# Engine UI icon atlas

## Purpose / Scope
Replace character icons in shared UI and Editor with a tintable Engine-owned atlas matching B1Controls. Preserve text labels, callbacks, hit areas and serialization. No Engine dependency on Editor resources.

## Architecture constraints
ResourceMgr owns published textures; runtime controls retain texture references. No global texture owner. Existing UI visual states supply tint. Runtime-only helper classes do not change reflected asset schemas.

## Relevant files
Engine/Inc/UI/Icon.h; Engine/Src/UI/Icon.cpp; Engine/Res/Icons/UIControls.*; Tools/BuildUIIconAtlas.py; shared TreeView/Menu/Table/ScrollView and Editor call sites.

## Current milestone
Complete: M1 and M2 implemented and validated to the evidence levels below.

## Progress
- Source/data-flow and B1 style inspected. Existing dirty changes retained.
- M1: Engine atlas, shared Icon/IconButton and tree/menu/table integration implemented. Atlas regression PASS (enum/hash/gutters/import); Engine Debug compilation and linking passed.
- M2: audited Editor character icons, plus prefixes, selected arrows and separator glyphs migrated. Inspector reuses EditorIconButton to preserve its existing single-atlas texture cache.
- Final build-debug and cleanup build-debug: PASS (exit 0). Targeted diff whitespace checks and atlas regression: PASS.
- Native final run: four 1600x1000 PNGs in Light/Dark; all 10 glyphs, tree disclosure, table sort, icon-only and icon/text controls reviewed.
- Pixel shape regression: 12 instances per theme, minimum IoU 0.857143 in both themes (threshold 0.65).
- Editor/driver exit 0/0. Thirteen backup entries checked; existing files restored and two originally absent graph files remain absent.

## Decision Log
- Use Engine-owned SVG geometry and offline PNG generation; do not introduce browser dependencies at runtime.
- Keep ordinary labels, terminal prompts, axis names and empty-value markers as text.

## Surprises & Discoveries
- Doc/exec-plans/TEMPLATE.md is absent; this plan records the required sections directly.
- Native captures exposed Button::GetText's default "button" label when no Text child exists; IconButton explicitly creates an empty label.
- Tree arrows were clipped by ScrollView padding: its scissor starts at the content origin, while child arrangement started at (0,0). Align child arrangement with padding so layout, hit testing and scissor agree.
- Shared controls and helpers use exported Engine implementations, keeping construction and texture references in Engine rather than inline definitions on both sides of the DLL boundary.

## Validation
Atlas regression and targeted character scan passed. Evidence directory: F:/AiluEngine/TestArtifacts/UIIcons_20261030_01.
Initial build-debug exit 0. Iterative native captures transport succeeded and exposed the above issues; these are not final acceptance.
Final evidence: native-final/run/result.json, native-final/exit-codes.json, native-final/restoration.json, acceptance.md,
build-debug-final.log and build-debug-cleanup.log under the evidence directory.
Pixel comparisons model GPU bilinear sampling and linear-space tint coverage; earlier diagnostic failures are superseded by native-final.
Capture, image checks and representative native visual review passed. Programmatic states are not native input acceptance.
Individual asset-editor windows, real submenu interaction and full native mouse/keyboard regression were not exhaustively exercised.

## Outcomes
Engine owns a reusable white/tintable B1-style atlas and exported native icon helpers with no Editor resource dependency.
All previously audited character-icon call sites were migrated; normal labels, terminal/chat prompts, axis names and empty values remain text.
ScrollView content/scissor padding now agrees; duplicate WorldOutline row-number inset removed.
Runtime-only helper types do not alter serialized widget schemas. Inspector retains its existing Editor atlas cache contract.
Long-term behavior recorded in Doc/architecture/ui-layout.md; atlas regeneration documented in Engine/Res/Icons/UIControls.README.md.
