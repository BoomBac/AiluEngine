# S1 · Progress

## Purpose / Scope

S1 independent test inventory, runner and reports. Scope and allowlist remain in README.md.

## Non-goals / Architecture Constraints

No core/shared code changes, no new dependencies, no changes to native/benchmark oracles. All commands use the private S1 worktree.

## Baseline

- Actual SHA: `7d079cd1cc8000bdf677fcb07db1a1477c5ef8a8`.
- Branch: `codex/ai-peripheral/ai-peripheral-dev-20261125/s1`.
- Worktree: `F:\AiluEngine\Parallel\ai-peripheral-dev-20261125\worktrees\s1`.
- Build/binaries: Suite `build\s1` / `artifacts\s1`; project/runtime/evidence: `F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\ai-peripheral-dev-20261125\s1`.
- Initial dirty state: only environment-managed CMakePresets.json and CMakeUserPresets.json. Neither is committed.
- Reference-plan SHA was older; actual source and command parameters were rechecked. Baseline failures: none found in M0 checks;
  native workloads not yet run. Python command alias is not executable in the restricted shell; Node is available, no install required.

## Target Outcome / Relevant Files

`Tools/TestPlatform/platform.mjs`, `cases.json`, README and `Test/TestPlatform/*.test.mjs`.

## Current Milestone

M0 PASS; ready for M1.

## Milestones / Progress

| M | Gate | Commit | Evidence |
|---|---|---|---|
| M0 | PASS | this milestone commit | reports/m0-20261125 |
| M1 | NOT_STARTED | — | — |
| M2 | NOT_STARTED | — | — |
| M3 | NOT_STARTED | — | — |

Evidence paths below are relative to the S1 evidence root above.

## Decision Log

| ID | Date | Decision | Reason / Approval |
|---|---|---|---|
| D001 | 2026-11-25 | Node standard library CLI | Existing local Node; no package install or C++ changes needed |
| D002 | 2026-11-25 | Old panel/Release benchmark entries UNVERIFIED | Existing contracts touch checkout config / need unavailable Release prerequisites; never auto-run |
| D003 | 2026-11-25 | Engine build N/A for M0 JS manifest implementation | Protocol permits own-language tests for pure tools; fresh full Debug baseline build separately scheduled by coordinator |

## Surprises & Discoveries

Existing GPU native timestamp accepts fresh --output, while PlayerBootstrapSmoke accepts an artifact parent argument. CPU types checks have no args.
M0 records 12 real entries across all five categories; registration is not evidence that each workload ran.

## Validation

| Date | M | Command / oracle | Result | Evidence |
|---|---|---|---|---|
| 2026-11-25 | M0 | PeripheralWorkspace Check | PASS | task manifest and Check stdout |
| 2026-11-25 | M0 | wrapper Invoke node platform.mjs validate --var worktree=own-worktree | PASS: 12 cases / 5 categories | reports/m0-20261125/validate.log |
| 2026-11-25 | M0 | wrapper Invoke node --test manifest.test.mjs | PASS: 2 tests, schema/id/path/placeholder/real oracle checks | reports/m0-20261125/tests.log |

Full baseline Configure/build-debug is currently running in the coordinator-granted exclusive build slot; it is not used to claim native acceptance.
Shared integration, GPU, Editor, Player visual and benchmark acceptance remain NOT_RUN.

## Blockers

No M0 gate blocker. Legacy Editor runner and Release benchmark remain deliberately UNVERIFIED.

## Known Follow-ups

Public integration will be proposed separately. No shared registration changed.

## Next Step

Read M1 and implement isolated execution, timeout/cancellation and failure evidence.

## Outcomes

M0 usable inventory/list/validate delivered. Schema/duplicate/placeholder failures are rejected; no unknown command executes.

## Resume Protocol

Read README, protocol, this progress and current M file. Do not reread other tasks or enter a later gate before PASS.
