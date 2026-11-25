# S4 native panel integration request

## Exact shared glue / approval

Coordinator explicitly approved a temporary one-line menu entry in this private Worktree only, adjacent to Build Profiles in `Editor/Src/Widgets/EditorLayer.cpp`. The attached `asset-doctor-menu.patch` calls existing `DockManager::EnsureDockVisible("Ailu::Editor::AssetDoctorWindow")`; no include/CMake/core registration is needed. AHT supplies class reflection and source GLOB compiles it.

Original shared-file SHA256: `4d8666ffa00735e5e8271850047c737e6447d8da2b4609867beecdf9b5fc2b4a`.

Apply: `git apply --check <task>/asset-doctor-menu.patch`, then `git apply <task>/asset-doctor-menu.patch`.
Rollback after native acceptance: `git apply --reverse --check <task>/asset-doctor-menu.patch`, then reverse apply. Compare original SHA256 and inspect diff; never reset/overwrite other edits. Shared EditorLayer must not be staged/committed.

## Test / call direction / risk

Suite Configure/Build build-debug Editor; Suite Invoke Desktop with own project/session and private dock layout; native Window → Asset Doctor opens the reflected panel. Editor UI launches an explicitly bound Python CLI through existing task service; no Engine-to-Editor dependency.

One hardcoded menu-entry addition, adjacent-line conflict risk only. Final formal registration is pending maintainer integration; temporary glue validation is recorded separately. Revert only the one line; the independent panel/CLI can still be loaded by reflected dock layout.
