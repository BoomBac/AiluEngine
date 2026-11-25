# S4 · Progress

## Purpose / Scope

Read-only Asset Doctor; task scope and allowlist are in README.md. Shared integration remains separate.

## Non-goals / Architecture Constraints

No asset mutation, cache cleanup, core/shared source edits or producer schema changes. Explicit project/engine inputs only.

## Baseline

- Common SHA: `7d079cd1cc8000bdf677fcb07db1a1477c5ef8a8`.
- Branch: `codex/ai-peripheral/ai-peripheral-dev-20261125/s4`.
- Worktree: `F:\AiluEngine\Parallel\ai-peripheral-dev-20261125\worktrees\s4`.
- Build: Suite `build\s4`; binaries: Suite `artifacts\s4`.
- Evidence root: `F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\ai-peripheral-dev-20261125\s4`.
- Initial dirty files were exclusively tool-managed CMakePresets bridge / CMakeUserPresets. No baseline feature tests existed in this allowlist. Existing format evidence is pinned in Tools/AssetDoctor/README.md.

## Target Outcome / Relevant Files

Task README; implementation `Tools/AssetDoctor/asset_doctor.py`, acceptance `Test/AssetDoctor/`.

## Current Milestone

M2 PASS; ready for M3.

## Milestones / Progress

| M | Gate | Commit | Evidence |
|---|---|---|---|
| M0 | PASS | `bd5f2d13` | `reports/m0-20261125-01/result.json` |
| M1 | PASS | `5991ac39` | `reports/m1-20261125-02`, `reports/producer-20261125-02`, `reports/producer-20261125-03` |
| M2 | PASS | milestone commit containing this record | `reports/m2-20261125-02` |
| M3 | NOT_STARTED | — | — |

## Decision Log

| ID | Date | Decision | Reason / Approval |
|---|---|---|---|
| D001 | 2026-11-25 | Standalone standard-library Python reader | No core API or shared registration is needed for deterministic offline input analysis. |
| D002 | 2026-11-25 | Preserve opaque GUID and embedded identity strings | Verified Guid.cpp accepts nonempty strings; UUID-only validation would reject valid embedded materials. |
| D003 | 2026-11-25 | Engine compilation N/A for standalone Python M0 | No C++/CMake/Engine inputs changed, per parallel protocol section 5. New-baseline full debug build is coordinated separately and is not replaced by old environment evidence. |

| D004 | 2026-11-25 | Diagnose builds partial static indexes; outside-closure candidates always safe_to_delete=false | Existing graph v1 lacks roots, project identity and complete dynamic script closure. |
| D005 | 2026-11-25 | Allow Cloud reparse tags, reject aliases including ancestors | Same tag mask as existing environment tool, Python lstat st_reparse_tag; real junction regressions retained. |

| D006 | 2026-11-25 | Count physical file identity once globally; hardlinked files have no claimed exclusive bytes | st_dev/st_ino identity and st_nlink are observable; references do not imply exclusive disk ownership. |
| D007 | 2026-11-25 | Orphan cache/per-asset exclusivity unavailable | DerivedDataCache has no exported authoritative live-key index; no speculative orphan inference or cache mutation. |

## Surprises & Discoveries

Build graph v1 lacks roots and project identity. No root inference or deletion claims; graph coverage is explicitly partial. Native path API and serialized field spellings are consumed without modifying producers. Actual producer smoke uses legacy document suffixes (.almap/.almat/.almesh etc.); scanner also reads AssetDB-registered document paths regardless of suffix.

The first producer native Invoke failed -1073741515 because dependency DLL search paths were absent. S4-owned audited runner supplies only own binary directory, read-only SDK snapshot, own PIX DLL and System32. No shared script changed. Initial Tee-Object did not capture inherited native OS handles; incremental Configure/Build were repeated with redirected outer-process handles and real log files verified. First full build completed but its stdout was only in the tool transcript; retained file logs explicitly cover the actual incremental run.

## Validation

| Date | M | Command / oracle | Result | Evidence |
|---|---|---|---|---|
| 2026-11-25 | M0 | Suite Check s4 | PASS | wrapper output |
| 2026-11-25 | M0 | Suite Invoke Cpu → Run-Acceptance.ps1 → 5 fixed unittest cases | PASS, 5/5 | `reports/m0-20261125-01/acceptance.log`, `result.json` |
| 2026-11-25 | M0 | Engine build | N/A: standalone Python, no C++ changes | D003 |

The fixture checks repeated result equality, pre/post file SHA256, Unicode, opaque and missing/duplicate GUIDs, malformed JSON, permission-error classification, embedded materials/sprite subassets, empty input, path traversal/absolute paths and an actual Windows junction escape. Permission denial is injected at the read seam; junction rejection is a real filesystem check.

| 2026-11-25 | M1 | Suite Invoke Cpu → Run-Acceptance.ps1 | PASS 11/11, includes 1500-node cycle, actual ancestor junctions, malformed arrays, duplicate same-document identity and cloud-tag classification | `reports/m1-20261125-02/acceptance.log` |
| 2026-11-25 | M1 | Suite Configure + Build build-debug targets AiluBuild/BuildAssetGraphSmoke | PASS (Engine linked); full ALL/Editor/Player NOT_RUN | `reports/producer-20261125-02/{Configure,Build}.{stdout,stderr}.log`, exit-code JSON |
| 2026-11-25 | M1 | New-baseline BuildAssetGraphSmoke CPU producer, explicit isolated fixture | PASS | `reports/producer-20261125-03/smoke.result.json`, stdout/stderr |
| 2026-11-25 | M1 | Verify-ProducerGraph.py against actual producer reports | PASS: 21 nodes, 15 references, 2 mapped diagnostics; hash d437482ab28afe1f | `reports/producer-20261125-03/adapter-result.json` |

| 2026-11-25 | M2 | Suite Invoke Cpu → fixed byte/hardlink/report/hash fixtures | PASS 13/13 | `reports/m2-20261125-02/acceptance.log`, `result.json` |
| 2026-11-25 | M2 | C++ build | N/A: Python/HTML only, no C++ or CMake changes | D003; existing M1 actual producer build retained separately |

## Blockers

None for M0/M1/M2. GPU/Editor/Player, real Cook and integration have not run and are not claimed.

## Known Follow-ups

Graph provenance cannot be verified against a project with the existing export. Consumers must provide the intended report explicitly.

## Next Step

Read M3 after M2 commit; deliver CLI, stable exit codes and maintainer/integration instructions.

## Outcomes

M0/M1 deliver read-only inventory, typed forward/reverse edges, iterative cycle detection and shortest chains, evidence-backed rules, producer diagnostic mapping and conservative unused candidates. M2 adds deterministic HTML/JSON and file/type/directory/category sizes. Actual package files are measured only from an explicit root; unavailable totals stay null with a separate known-byte subtotal. No shared/core edits.

## Resume Protocol

Read task README, this file, protocol, current milestone and corresponding source. Required gates must PASS before advancing. Managed CMake bridge and artifacts are never staged.
