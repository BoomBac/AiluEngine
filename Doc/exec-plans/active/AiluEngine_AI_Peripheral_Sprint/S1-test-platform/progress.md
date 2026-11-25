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

`Tools/TestPlatform/platform.py`, `cases.json`, README and `Test/TestPlatform/runner_test.py`.

## Current Milestone

M1 PASS; ready for M2.

## Milestones / Progress

| M | Gate | Commit | Evidence |
|---|---|---|---|
| M0 | PASS | 2d0dd6e1 | reports/m1-20261125/final-tests-transcript.log (durable replay) |
| M1 | PASS | this milestone commit | reports/m1-20261125 |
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

Full fresh default ALL Debug build succeeded; incremental replay is preserved as reports/m0-20261125/build-debug-transcript.log (SHA256 AFAAC022C953EAE391298E3C9FF60392BD344F7981871838C8D91529213FD38D). Engine+Editor built; Player is EXCLUDE_FROM_ALL and its build/visual acceptance is NOT_RUN. Original Tee-Object files did not persist; M0 historical validate/test output was replayed to the M1 final transcript, never cited as an existing file.
Shared integration, GPU, Editor, Player visual and benchmark acceptance remain NOT_RUN.

## Blockers

No M0 gate blocker. Legacy Editor runner and Release benchmark remain deliberately UNVERIFIED.

## Known Follow-ups

Public integration will be proposed separately. No shared registration changed.

## Next Step

Read M2; implement aggregate reports/history comparison without reinterpreting underlying metrics.

## Outcomes

M0 usable inventory/list/validate delivered. Schema/duplicate/placeholder failures are rejected; no unknown command executes.

## Resume Protocol

Read README, protocol, this progress and current M file. Do not reread other tasks or enter a later gate before PASS.

### M1 implementation and validation

- Python standard library implementation now owns all list/validate/run rules. Temporary M0 Node files removed to prevent validator drift.
- Tags, dry-run, explicit path variables, fresh per-case cwd/TEMP/logs/results, environment allowlist and configurable CPU jobs implemented.
- Audited PowerShell adapter runs inside matching PeripheralWorkspace Invoke resource lease; GPU/Desktop serialized under the common wrapper lock.
- Windows Job is configured kill-on-close before supervisor releases the workload; descendants are cleaned even after successful parent exit.
- Fixed child fixtures: success, native exit 7, abnormal exit 23, missing SDK/path SKIP, timeout+grandchild cleanup, successful abandoned child cleanup,
  cancellation, resource waiting, UNVERIFIED refusal, concurrent independent logs and repeat-run no-overwrite. 6 unittest cases PASS.
- Durable test evidence: reports/m1-20261125/final-tests-transcript.log; inventory replay: 12 entries / five categories.
- Real native evidence: native-run-b and native-run-c under reports/m1-20261125, each 4/4 PASS at jobs=3: RhiDeviceCapsSmoke,
  DescriptorLifetimeModelSmoke, RhiCommandTypesSmoke, RhiStateMappingSmoke. Native assertions and exit codes unchanged.
- First native-run-a: 4 PASS / 4 declared missing target SKIP; overall FAIL preserved. No case deleted; core-smoke tag explicitly selects four ALL targets.
- Build N/A for Python-only changes per protocol; full fresh baseline and incremental ALL Debug build already passed, no C++ touched/generated dirty.
- D004: 2026-11-25 — M1 explicitly requires Python; migrated M0 implementation after locating existing Python 3.14.7. No install or exemption.
