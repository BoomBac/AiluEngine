# S1 · Progress

## Purpose / Scope

Independent inventory, isolated Python standard library runner, offline reports and extension entry points. Scope/allowlist remain in README.md.

## Non-goals / Architecture Constraints

No Engine/shared registration/CMake/CI changes. Native/benchmark/image oracles stay authoritative; no new dependencies or thresholds.

## Baseline

- Frozen SHA: `7d079cd1cc8000bdf677fcb07db1a1477c5ef8a8`.
- Branch: `codex/ai-peripheral/ai-peripheral-dev-20261125/s1`.
- Worktree: `F:\AiluEngine\Parallel\ai-peripheral-dev-20261125\worktrees\s1`.
- Suite build/artifacts: `F:\AiluEngine\Parallel\ai-peripheral-dev-20261125\build\s1` / `artifacts\s1`.
- Evidence root: `F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\ai-peripheral-dev-20261125\s1`.
- Project/runtime: evidence root `project` / `runtime`. All paths validated against tasks/s1.json by the execution adapter.
- Initial dirty: environment CMakePresets.json bridge/CMakeUserPresets.json only, never committed. No generated source dirty after build.
- Reference-plan SHA is older. Rechecked actual native main/wmain, CMake targets, PowerShell params, Benchmark argparse and case definitions.

## Target Outcome / Relevant Files

`Tools/TestPlatform/platform.py`, cases.json, Run-TestPlatform.ps1, report.py, capture.py, README; `Test/TestPlatform/*_test.py`.

## Current Milestone

M0–M3 independent Gates PASS; shared integration remains NOT_RUN.

## Milestones / Progress

| M | Gate | Commit | Evidence relative to evidence root |
|---|---|---|---|
| M0 | PASS | 2d0dd6e1 | durable Python replay: reports/m2-20261125/unit-capture-final |
| M1 | PASS | e1d854fd | reports/m1-20261125/native-run-b and native-run-c |
| M2 | PASS | 9effdbf0 | reports/m2-20261125/unit-capture-final and native-run-e |
| M3 | PASS | this milestone commit | reports/m3-20261125/unit-capture-final-pass and quick-profile |

## Decision Log

| ID | Date | Decision | Reason / Approval |
|---|---|---|---|
| D001 | 2026-11-25 | No dependency install | Use existing local tools |
| D002 | 2026-11-25 | Legacy panel/Release benchmark UNVERIFIED | Existing checkout writes/Release prerequisites not isolated and built |
| D003 | 2026-11-25 | C++ rebuild N/A per pure Python milestone | Protocol permits language tests; fresh full default ALL Debug build separately completed |
| D004 | 2026-11-25 | Migrate temporary M0 Node validator to Python | M1 expressly requires Python stdlib; one schema authority avoids drift |
| D005 | 2026-11-25 | Match adapter and wrapper resource; GPU/Desktop jobs=1 | Wrapper owns common OS lock and task lease; no second lock implementation |
| D006 | 2026-11-25 | Missing/skip/not-run never compared as PASS | History reports factual status/duration; no performance verdict |

## Surprises & Discoveries

- GPU timestamp requires fresh --output. PlayerBootstrapSmoke is CPU only and accepts artifact-parent arg; it proves no Player visual behavior.
- Some CMake test targets are EXCLUDE_FROM_ALL. Default full Debug builds Engine+Editor but not Player. No Player build/visual PASS is claimed.
- Tee-Object and Start-Transcript did not capture native output inherited by wrapper child. Early validate.log/tests.log never persisted;
  original build-debug-transcript.log contains only host transcript metadata. None are cited as full test/build output.
- Coordinator corrected evidence collection using outer ProcessStartInfo stdout/stderr redirection. Fresh first build finished exit 0 in live tool output;
  detailed first-build log was not captured. Incremental default ALL build has durable actual target output (below).
- M2 actual CLI exposed a same-name stdlib platform import collision; replaced machine discovery with socket/sys/os and added actual CLI dry-run regression.
  Failed native-run-d retains case outputs but no aggregate result; final native-run-e passed. Adapter parser regression was corrected before M2 acceptance.

## Validation

All paths below are real files/directories relative to the evidence root.

| Stage | Command / oracle | Result | Evidence |
|---|---|---|---|
| M0 | Check; 12-entry inventory / five categories, schema/id/placeholder/real-source checks | PASS | replay in reports/m2-20261125/unit-capture-final/stderr.log |
| Baseline build | wrapper Configure then full default Build build-debug | live exit 0; incremental durable replay PASS | reports/coordinator-build-capture-20261125-01/result.json and stdout.log |
| M1 | fixed child success/exit7/exit23/missingSDK/timeout/cancel/resource/unverified/tree cleanup/concurrent paths | 6 tests PASS; now included in final 10-test suite | reports/m2-20261125/unit-capture-final |
| M1 | native-run-a, CPU inventory | 4 PASS + 4 missing-target SKIP; aggregate FAIL preserved | reports/m1-20261125/native-run-a/results.json |
| M1 | two runs core-smoke jobs=3 | 4/4 PASS each | reports/m1-20261125/native-run-b/results.json and native-run-c/results.json |
| M2 | synthetic PASS/FAIL/SKIP/TIMEOUT, missing evidence, HTML escaping, relative links, path escape, history NOT_RUN | PASS; full suite 10 tests / 0 failures | reports/m2-20261125/unit-capture-final/capture.json, stderr.log |
| M2 | actual core-smoke + HTML/JSON + compare native-run-b | 4/4 PASS; counts match native JSON, frozen baseline and machine recorded | reports/m2-20261125/native-run-e/results.json, summary.json, report.html |

Actual CPU cases: RhiDeviceCapsSmoke, DescriptorLifetimeModelSmoke, RhiCommandTypesSmoke, RhiStateMappingSmoke. Native assertions/exit unchanged.
Reports are standalone HTML with no remote content/scripts; links are relative, missing evidence says unavailable. Missing durations remain null.
GPU, actual Editor/native input/MCP, Player visual and benchmarks: NOT_RUN. Shared integration Gate: NOT_RUN. No test classification substitutes for these.

## Blockers

No blocker for completed M0-M2. Legacy Editor and Release benchmark entries remain UNVERIFIED; only discoverable, never auto-executed.

## Known Follow-ups

Public CI/registration glue belongs to maintainer; M3 will deliver integration request, not modify shared files.

## Next Step

Coordinator reviews commits/evidence/allowlist. Maintainer may later integrate optional workflow; no merge/push or cross-task integration in this batch.

## Outcomes

Inventory 12 real entries; Python list/validate/run, tags/jobs/dry-run, explicit paths/environment, Windows Job process tree cleanup,
per-case stdout/stderr/native exit/result, offline summary/report and factual two-run comparison. No Engine or shared source modification.

## Resume Protocol

Read task README, global protocol, this progress and current milestone. Use tasks/s1.json paths and actual durable evidence, never old console-only references.

### M3 delivery

- Quick/full profiles and explicit version 1 namespace fragments implemented; no automatic external registrations.
- 13 stdlib tests PASS including simulated s2/s4/s7 fragments, collision/out-of-namespace refusal, profile selection and JSON-valid-YAML CI lint.
- Real `-Profile quick -Jobs 3 -Report` through matching Cpu Invoke: 4/4 CPU PASS, original exit codes 0; results.json, summary.json and offline
  report.html exist at reports/m3-20261125/quick-profile-final. Unit raw stdout/stderr/exit captured at reports/m3-20261125/unit-capture-final-pass.
- CI draft runs only stdlib fixtures on explicit self-hosted Windows/Python/F-drive capability; no native SDK/GPU/Editor assumption. Live CI NOT_RUN.
- Full profile is implemented but execution NOT_RUN; unavailable/UNVERIFIED entries were not bypassed. Independent platform Gate uses actual quick flow.
- External report CLI entry delivered; optional shared workflow copy is documented in integration-request.md. No Editor/global menu claim or change.
- Public API/ownership/lifecycle/threading/data flow/dependencies/failures/removal/validation documented in maintainer-guide.md.
- Pure Python/scripts/JSON changes: further C++ build N/A under protocol; default ALL Engine+Editor build already passed with durable native stdout.
- Completed task plans stay in their original active S1 directory for this unmerged parallel batch: moving to completed would exceed task write allowlist.
  Maintainer may relocate after integrating. No core API gap blocks the independent tool; no fabricated feature request is needed.
- Final review also made Windows environment allowlist names case-insensitive and avoids launching queued work after cancellation.
  Original report CSS line-wrap syntax failure is retained in unit-capture-final; corrected code passes unit-capture-final-pass (13/13).
  Final native profile evidence is quick-profile-final (4/4 PASS); no failed artifact was overwritten.

### Post-delivery coordination fix — report output ownership and links

- Review found final report paths used exists()+write_text(), which could follow a dangling symlink and overwrite a path won by another writer.
- First correction using Python open('x') still followed a newly injected dangling link on this Windows/Python 3.14 installation. Real failures
  are retained under reports/report-exclusive-fix-20261125/unit-capture and unit-capture-pass; no thresholds or fixture assertions were relaxed.
- Final OpenExclusive uses Windows CreateFileW CREATE_NEW with FILE_FLAG_OPEN_REPARSE_POINT and no sharing. Existing ordinary files, links and
  dangling links are refused atomically at final-component creation. POSIX fallback uses O_CREAT|O_EXCL plus O_NOFOLLOW when available (not run here).
- Ownership: raw HANDLE is closed if CRT descriptor conversion fails. After conversion the descriptor owns the HANDLE; stream construction failure
  closes that descriptor once. Successful stream owns final close. Both outputs are reserved before content writes; second reservation failure may
  retain the empty first file as evidence, never overwrite the competing owner or follow a link. Existing reports are never deleted/replaced.
- New fixtures create actual dangling symlinks for summary.json/report.html, inject file/link after preflight for each output, verify external target
  remains absent and concurrent file content unchanged, and verify HANDLE→fd/stream failure release by reopening no-share files plus exact fd close.
- Full suite: 16 tests / 0 failures, including original 13. Durable stdout/stderr/exit: reports/report-exclusive-fix-20261125/windows-capture.
- Pure Python boundary fix: C++ build N/A per protocol; previous default ALL Engine+Editor build evidence and non-runtime acceptance limits unchanged.
- Scope remains S1 report implementation/tests/progress/guide only. This fix is a separate follow-up commit after 4a8284f6; no shared module or S4
  code dependency was introduced, no merge/push performed.
