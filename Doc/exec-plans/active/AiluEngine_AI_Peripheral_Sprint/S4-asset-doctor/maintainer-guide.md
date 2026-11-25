# S4 maintainer guide

## Public API

Python 3.10+ standard library, no install: `python -B Tools/AssetDoctor/asset_doctor.py <list|scan|graph|report> --project <file.ailuproject> --engine-root <Engine/Res>`.

- `list`: document identities and subasset ownership; omits raw document payloads.
- `scan`: evidence-backed diagnostics and inventory.
- `graph`: typed forward/reverse edges and conservative unused candidates. Optional `--from-guid A --to-guid B` adds a deterministic shortest chain.
- `report --output <new-directory>`: read-only disk accounting plus standalone HTML/JSON.
- Optional `--graph-report <build-graph.json>` and `--dependency-report <dependency-report.json>` consume existing v1 exports. Reports are never auto-selected from another project.
- Optional `--artifact-root` / `--package-root` supply actual existing trees for report byte accounting.

Exit codes: 0 = no confirmed error diagnostics (warnings and coverage gaps may remain); 1 = confirmed error diagnostics; 2 = usage/explicit input/path policy error; 3 = I/O or unsupported malformed-input failure; 130 = KeyboardInterrupt cancellation. Output JSON uses UTF-8, including redirected Windows stdout. CLI usage/invalid-input errors go to stderr. The output directory must not already exist; existing reports, ordinary files and dangling symlink slots are refused rather than overwritten. Ctrl+C may leave a partial new output directory; inputs remain read-only.

## Ownership / Lifecycle

The caller owns explicit input paths and returned dictionaries. Scan/Diagnose/DiskUsage have no process-global project/session state and do not keep resource handles alive. Every file read closes immediately. WriteReports writes only new files in a fresh directory outside asset/project/cache/package inputs. On Windows, CREATE_NEW + FILE_FLAG_OPEN_REPARSE_POINT refuses report-slot symlinks without following even a missing target. INVALID_HANDLE_VALUE is checked. A failed handle-to-fd transfer closes the raw handle; after transfer the fd owns it, and stream creation failure closes that fd. Normal stream close releases it once. No failure cleanup deletes inputs. There is no fix, delete or cache cleanup command.

## Threading

Single synchronous offline process; no Editor, ECS, ResourceMgr, GPU API, background runtime thread or global MCP session. Project switching means invoking the CLI with another explicit project. M0–M3 omitted the then-optional panel; follow-up M4 implements the real native Dock. Current M5 accepted checks and the unwaived project-lifecycle blocker are documented below and in m5-panel-acceptance.md.

## Data Flow

Explicit project descriptor + engine mount → deterministic document/AssetDB inventory → optional producer graph/diagnostic adapters → indexed diagnostic report → optional physical file inventory → explicit JSON/HTML output. `Tools/AssetDoctor/README.md` pins producer fields, reference kinds and output schema v1.

## Dependencies

Python standard library only. Acceptance uses existing PowerShell and Windows filesystem junction/hardlink facilities. Optional real-producer check uses the same task's AiluBuild/BuildAssetGraphSmoke and Engine build plus the Suite's read-only SDK snapshot. It never consumes another task's binary. Test harnesses derive task/Suite paths from their own Worktree and verify its manifest.

## Failure Behavior / Limits

Missing and unreadable files differ. Invalid metadata is reported; optional graph absence is coverage loss. GUIDs are opaque per current engine implementation; generated embedded aliases are preserved. Input aliases/junctions and ancestor aliases are rejected; OneDrive Cloud storage tags are accepted. Output inside inputs is refused.

Build graph v1 lacks roots/project identity and is profile-specific. Dynamic Lua paths, other profiles and additionalAssets are not proven closed. Outside-closure candidates always `safe_to_delete=false`. Header dependencies alone are partial; type-specific references are consumed from the actual graph producer rather than guessed. Source-sidecar ownership and an authoritative live DDC key index are unavailable. Cache orphan candidates/per-asset exclusive bytes remain null. Disk byte lengths do not estimate GPU residency or filesystem allocated blocks. Actual package bytes require an explicit package root. Hardlink sizes are counted once by file identity globally and never claimed as exclusive.

## Removal

Revert S4 milestone commits in reverse order or remove only Tools/AssetDoctor and Test/AssetDoctor plus these task documents. There is no core API, CMake, menu registration, package dependency or runtime subsystem to undo. Preserve task evidence separately.

## Validation

Use the environment tool `Check`, then `Invoke -resource Cpu` with `Test/AssetDoctor/Run-Acceptance.ps1 -evidence_root <new task evidence path> -python <existing python.exe>`. Fixture evidence and logs remain outside Git. Tests include malformed inputs, real junctions/hardlinks, Unicode subprocesses, fixed bytes, exact result repetition, read-only hashes and CLI switching/cancellation seam.

For producer evidence, coordinate the full build slot, use Record-ProducerBuild.ps1 Configure/Build (these call the environment tool), then invoke Run-ProducerSmoke.ps1 through the environment tool and Verify-ProducerGraph.py against the produced fixture root. Build log capture redirects child OS handles; Tee-Object alone cannot capture the wrapper's inherited native output.

M0–M3 evidence and exact milestone SHAs are maintained in progress.md. New-baseline Engine/AiluBuild/BuildAssetGraphSmoke were compiled and real graph output checked. Full ALL, Editor, Player, GPU/visual, Cook/package execution and cross-task integration are separate and were not run for S4.

Post-review boundary regression: real dangling symlink slots and links inserted after mkdir are rejected with input hashes unchanged. Direct CreateReportFile tests exercise the OS creator independently of lstat. Fault injection verifies raw-handle and fd cleanup on transfer failures. Final suite is 18/18; the initial failed open(x) attempt and target proof remain in report-boundary-20261125-01.


## Native panel follow-up (M4/M5)

Reflected `Ailu::Editor::AssetDoctorWindow` is built by existing Editor GLOB/AHT. A shared Window-menu line is temporary coordinator-approved glue; it is not included in functional commits and must be reversed after acceptance. The reflected type can also be loaded by private Dock layout.

Panel uses explicit Python executable/engine/output/optional graph paths and the currently opened project. Scan launches the existing CLI `report` command using EditorApp-owned EditorTaskService. Exit 0/1 may both produce valid diagnostic reports; other exits show process failure. It reads only immutable report snapshots via existing JobSystem, then applies them on the main/UI thread. Job captures only owned values/state, never panel or resource pointers. Cancel/close/project switch cancel the Python job object and discard the old report future; dropping the future does not stop an already-running bounded file reader. Global JobSystem Wait drains such jobs during normal shutdown. M5 must verify observed close/switch/late-result behavior.

The adapter validates version/project/engine identity, limits reads to 32 MiB and 100k diagnostic/edge rows, and uses Windows filesystem equivalence for case variants. Native tables virtualize row painting; no per-diagnostic widget tree is created. Query any snapshot GUID independently of diagnostics; select a typed edge and Follow to navigate forward/reverse. A 64-step recent navigation history marks cycle revisits, while each display shows direct edges only.

Source reveal is enabled only for a real local file beneath the verified project/engine roots. URL/UNC/foreign evidence is disabled. Open HTML uses the successfully loaded report's sibling file, not a later edited input string. No asset repair/deletion is exposed. Controls use existing B1 semantic styles. Scoped normal/540/318 native visual checks passed; overall M5 remains blocked by the missing safe project-transition/no-project host.


## Native acceptance outcome and limits

Actual native scan, filtering, independent healthy-resource dependency navigation, consecutive Follow/cycle, safe source reveal, report open, bad/foreign rejection, real Python cancel and close/reopen were exercised. Final action layout uses two rows, and short GUID hint/Mono role fit observed compact width 318. Private serialized Dock geometry setup and native scroll/maximize are identified separately. Native drag resize and horizontal movement attempts did not establish success; no global Dock/input fix was made. No complete focus-visible/held-pressed or widths below 318 certification.

The current Light/Dark resource files are byte-identical to their B1 counterparts; exact hashes are in evidence. The coordinator viewed actual normal/compact Dark/Light PNGs, while the local reference HTML browser step remained policy-blocked. See m5-panel-acceptance.md for the per-check matrix and native fact logs. The immutable reader job is bounded and may finish after its future is discarded; no completion callback can target a destroyed panel.

Run-PanelEditor.ps1 launches only this task's visible Editor under Suite Invoke Desktop with explicit external_effect host grant and own runtime project/session. It backs up/restores four private runtime files plus the source main_widget file saved by existing shutdown. Use a new evidence directory and optional real layout_fixture; no test-only control/report state is injected. Never use another task's process, real AiluTestProj, global MCP config or overlapping native input/RPC clients.

Temporary Window-menu glue has been exactly reversed and original source SHA verified. The tested binary included that temporary row; the final committed shared source does not. That describes the standalone delivery. Subsequent user-authorized main integration added the permanent Window menu entry and passed merged-source build/native menu/report-load checks; see ../integration-status.md. Full M5 project-lifecycle acceptance remains BLOCKED. Remove/revert only S4 own native directories and milestone/fix commits, alongside its standalone paths; no core API/framework needs removal.
