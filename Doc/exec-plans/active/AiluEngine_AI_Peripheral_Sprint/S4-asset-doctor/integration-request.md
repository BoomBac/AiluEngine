# S4 native panel integration request

## Exact shared glue / approval

Coordinator explicitly approved a temporary one-line menu entry in this private Worktree only, adjacent to Build Profiles in `Editor/Src/Widgets/EditorLayer.cpp`. The attached `asset-doctor-menu.patch` calls existing `DockManager::EnsureDockVisible("Ailu::Editor::AssetDoctorWindow")`; no include/CMake/core registration is needed. AHT supplies class reflection and source GLOB compiles it.

Original shared-file SHA256: `4d8666ffa00735e5e8271850047c737e6447d8da2b4609867beecdf9b5fc2b4a`.

Apply: `git apply --check <task>/asset-doctor-menu.patch`, then `git apply <task>/asset-doctor-menu.patch`.
Rollback after native acceptance: `git apply --reverse --check <task>/asset-doctor-menu.patch`, then reverse apply. Compare original SHA256 and inspect diff; never reset/overwrite other edits. Shared EditorLayer must not be staged/committed.

## Test / call direction / risk

Suite Configure/Build build-debug Editor; Suite Invoke Desktop with own project/session and private dock layout; native Window → Asset Doctor opens the reflected panel. Editor UI launches an explicitly bound Python CLI through existing task service; no Engine-to-Editor dependency.

One hardcoded menu-entry addition, adjacent-line conflict risk only. Final formal registration is pending maintainer integration; temporary glue validation is recorded separately. Revert only the one line; the independent panel/CLI can still be loaded by reflected dock layout.


## Final private validation / rollback outcome

Real native menu/panel entry, actual CLI/report work, cancellation/navigation and paired-theme checks were performed with the approved temporary row; see m5-panel-acceptance.md. The row was removed by exact reverse-check/reverse git apply after all own Editor processes exited. Original/restored EditorLayer SHA256 match; `s4-panel-followup/menu-glue-restore.json` contains the receipt. No shared file is staged. The preserved patch is reviewable formal glue, not automatically merged integration.

M5 overall Gate remains BLOCKED by missing safe public workspace project-switch/no-project host support in feature-requests.md. Do not interpret foreign-report rejection or another process's project startup as that transition gate. Final branch delivers actual panel implementation/fixes and evidence with this limitation explicit.


## Subsequent main integration (2026-11-25)

The user explicitly authorized main integration. The coordinator merged S1/S2/S4 and committed the permanent Window-menu row in 1a5c0e6e. A fresh merged-source Suite passed full build-debug and native menu/report-load checks (169 assets, 0 findings, 4 typed edges). See ../integration-status.md for exact evidence. The earlier temporary rollback above remains historical fact; shared-menu registration is now integrated. M5 project-lifecycle acceptance remains BLOCKED and is not waived.
