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

M0 PASS; ready for M1.

## Milestones / Progress

| M | Gate | Commit | Evidence |
|---|---|---|---|
| M0 | PASS | milestone commit containing this record | `reports/m0-20261125-01/result.json` |
| M1 | NOT_STARTED | — | — |
| M2 | NOT_STARTED | — | — |
| M3 | NOT_STARTED | — | — |

## Decision Log

| ID | Date | Decision | Reason / Approval |
|---|---|---|---|
| D001 | 2026-11-25 | Standalone standard-library Python reader | No core API or shared registration is needed for deterministic offline input analysis. |
| D002 | 2026-11-25 | Preserve opaque GUID and embedded identity strings | Verified Guid.cpp accepts nonempty strings; UUID-only validation would reject valid embedded materials. |
| D003 | 2026-11-25 | Engine compilation N/A for standalone Python M0 | No C++/CMake/Engine inputs changed, per parallel protocol section 5. New-baseline full debug build is coordinated separately and is not replaced by old environment evidence. |

## Surprises & Discoveries

Build graph v1 lacks roots and project identity. No root inference or deletion claims; graph coverage is explicitly partial. Native path API and serialized field spellings are consumed without modifying producers.

## Validation

| Date | M | Command / oracle | Result | Evidence |
|---|---|---|---|---|
| 2026-11-25 | M0 | Suite Check s4 | PASS | wrapper output |
| 2026-11-25 | M0 | Suite Invoke Cpu → Run-Acceptance.ps1 → 5 fixed unittest cases | PASS, 5/5 | `reports/m0-20261125-01/acceptance.log`, `result.json` |
| 2026-11-25 | M0 | Engine build | N/A: standalone Python, no C++ changes | D003 |

The fixture checks repeated result equality, pre/post file SHA256, Unicode, opaque and missing/duplicate GUIDs, malformed JSON, permission-error classification, embedded materials/sprite subassets, empty input, path traversal/absolute paths and an actual Windows junction escape. Permission denial is injected at the read seam; junction rejection is a real filesystem check.

## Blockers

None for M0. GPU/Editor/Player, real Cook and integration have not run and are not claimed.

## Known Follow-ups

Graph provenance cannot be verified against a project with the existing export. Consumers must provide the intended report explicitly.

## Next Step

Read M1 only after M0 commit; implement diagnostic/reference rules against fixed fixtures.

## Outcomes

M0 delivered deterministic read-only inventory and producer format adapters with source locations and coverage gaps. No shared/core edits.

## Resume Protocol

Read task README, this file, protocol, current milestone and corresponding source. Required gates must PASS before advancing. Managed CMake bridge and artifacts are never staged.
