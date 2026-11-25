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

Single synchronous offline process; no Editor, ECS, ResourceMgr, GPU API, background runtime thread or global MCP session. Project switching means invoking the CLI with another explicit project. The optional Editor panel was not implemented; UI lifecycle/native input/B1 theme gates are N/A to this delivery, not a claimed panel PASS.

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
