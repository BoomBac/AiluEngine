# B1 as the default Editor themes

## Follow-up: remove historical compatibility

At the user's subsequent request, removed NormalizeThemePreset/NormalizeBuiltInThemePath and the old B1-name/path migration.
Repository EditorConfig.json explicitly selects Dark; existing Debug runtime configuration already contains canonical Light paths.
Automation and test callers now use Light/Dark directly. Regression coverage treats B1-prefixed preset IDs as unsupported.
The migration behavior and evidence below describe the earlier implementation, not the current contract.
Static theme contract and build-debug passed after removal; focused runtime evidence is stored under
`F:/AiluEngine/TestArtifacts/RemoveThemeCompatibility_20261030_01/`.
The focused runtime check passed: B1-prefixed preset requests are rejected without changing the active theme;
Light/Dark load successfully. Driver and Editor exited 0, and all 15 configuration/artifact restoration entries were verified.

## Purpose
Replace the legacy Light/Dark presets with the B1 resources and make their shared Editor presentation the default.

## Scope / Non-goals
Canonical Light/Dark selection, B1-name and built-in-path migration, Editor presentation branches, focused regression checks and documentation.
Preserve custom theme paths and unrelated dirty changes. Do not claim outstanding B1 milestone acceptance.

## Architecture constraints
Editor owns preset selection; Engine UI remains preset-independent. Publish both theme objects/fonts transactionally on the main thread.
Preserve source reflection headers and regenerate through build-debug. Preserve custom JSON loading and failure rollback.

## Relevant files
EditorTheme.cpp, StyleThemeEditor.cpp/.h, EditorPreferencesWindow.cpp, EditorLayer.cpp, AssetBrowser.cpp,
ObjectDetail.cpp/.h, OutputWindow.cpp, RenderView.cpp, Editor/Res/UI, theme acceptance tests and architecture docs.

## Current milestone
Complete.

## Progress
- [x] M1: Canonical resources match B1, aliases/stock paths normalized and B1-only presentation conditions removed. EditorB1ThemeAcceptance.py static checks and build-debug passed; focused diff check passed.
- [x] M2: Default Dark startup, alias/path normalization, custom-path preservation, JSON roundtrip, ten Light/Dark cycles, active/inactive hot reload and invalid/missing-file rollback passed. Independent legacy B1 Light startup migration passed. Both instances exited normally (driver/Editor 0); restoration verified by hashes or absence. Light/Dark screenshots reviewed. Architecture and validation docs updated; focused diff checks passed.

## Decision Log
- Canonical IDs remain Light/Dark; B1 Light/B1 Dark are compatibility aliases.
- Keep the existing B1 resource files as compatibility inputs; canonical stock files carry the new defaults.
- ExecPlan template is absent at the documented path; use the required sections directly.

## Surprises & Discoveries
- Output brightness adjustment was gated by both B1 names, even for dark surfaces; gate it by surface brightness instead.
- Initial Debug build found that RenderView/AssetBrowser still need StyleThemeEditor.h for g_editor_ui_theme; restored the dependency and rebuilt successfully.
- Editor prefers EditorConfig.json beside the executable. The initial harness expected the repository fallback and encountered Light instead of Dark; corrected the harness to back up/restore the executable-side configuration and explicitly control startup inputs.

## Validation
Focused resource/alias checks, build-debug, independent hidden Editor with backed-up configuration, RPC theme roundtrip/rollback and screenshots.
Store evidence under F:/AiluEngine/TestArtifacts in unique directories. Distinguish programmatic checks, image inspection and native input.

## Outcomes
Canonical Light/Dark now use the B1 resources, with B1 names/stock paths accepted as compatibility aliases. Editor presentation no longer branches on B1 preset names. Custom JSON paths remain usable and invalid changes retain the current theme.

Evidence: `F:/AiluEngine/TestArtifacts/DefaultEditorThemes_20261030_01/report.json`, `default-startup/run/result.json`,
`legacy-startup/run/startup-result.json`, per-run RPC records, screenshots, restoration and exit-code records.
Both 15-entry restore sets were rechecked against the actual post-run files, including absence for the two graph files.
Validation is programmatic theme switching plus rendered-window image inspection; native dropdown input and full B1 milestone acceptance are not claimed.
