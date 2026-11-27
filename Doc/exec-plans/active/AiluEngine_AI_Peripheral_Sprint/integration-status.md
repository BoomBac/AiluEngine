# Sprint Integration Status（维护者独占）

## Purpose / Scope / Non-goals

Wave 1 integrated S1/S2/S4 into local master, including the real S4 Window menu entry. No push, S2 GPU preview, other Sprint task, new project-lifecycle API or live CI activation.

## Architecture Constraints / Baseline / Target Outcome

Development baseline: 7d079cd1cc8000bdf677fcb07db1a1477c5ef8a8. Merged code + permanent menu commit validated: 1a5c0e6ede1e5968676b73b2689cf40210d01cdd. The final documentation commit changes no compiled source. Independent task histories, old Suite baselines and managed presets are preserved. Integration does not turn BLOCKED into PASS.

## Current Milestone / Progress

2026-11-25 (Asia/Hong_Kong): local main integration and the defined merged-source verification are complete. The user explicitly authorized merging the delivered branches after the S4 M5 limitation was reported. Three non-fast-forward merges completed without source conflicts.

| Task | Independent Gate | Source commit | Merge commit | Shared glue | Integration Gate |
|---|---|---|---|---|---|
| S1 | M0–M3 PASS | f9b92540af9817be45628c0b356996e023f6a4ef | 5c700115 | None required; optional CI draft inactive | PASS: 16 tests + 4 native quick cases |
| S2 | M0–M3 PASS; GPU preview canceled | 18f072cb83703e2c6bd97d3c39ea21db72b4ad2d | 6ed0854e | No Engine/CMake registration | PASS: TS/DXC/reflection/workflow/VSIX package |
| S3 | NOT_STARTED | — | — | — | NOT_RUN |
| S4 | CLI M0–M3 + panel M4 PASS; M5 BLOCKED | 1d023e272d9858535da605643d684f37a7cf2dc6 | f63373a9 | Window → Asset Doctor, reflected Dock factory | Supported integration checks PASS; full M5 still BLOCKED |
| S5 | NOT_STARTED | — | — | — | NOT_RUN |
| S6 | M0–M4 implementation delivered; remaining interactive checks USER_SKIPPED | 1cf96060 | 35f56abc | No shared registration required | PASS for merged Debug build and noninteractive regressions |
| S7 | M0–M4 PASS | 91055523 | 1e62b757 | Standalone CLI/HTML and a private native fixture | PASS for merged Debug build and 38 offline checks |

## Relevant Files / Milestones / Decision Log

S1: Tools/TestPlatform and Test/TestPlatform. S2: Tools/AiluShaderTools and Test/ShaderTools. S4: Tools/AssetDoctor, Editor/{Inc,Src}/AssetDoctor, Test/AssetDoctor and one EditorLayer menu line. Existing per-task progress remains its independent acceptance history; this file owns subsequent integration status.

1. Preserved individual histories with three --no-ff merges.
2. Applied the reviewed one-line S4 menu patch permanently; no core API, shared CMake change or new global service.
3. Created a fresh integration Suite/check-out from the committed merged SHA and ran CPU/tool checks, full build-debug and actual native menu/report-load verification.
4. Closed only the owned Editor and restored all five private config/source files. No push or unrelated task worktree edits.

## Surprises & Discoveries

The first merge could not write the index: .git/index.lock was a pre-existing zero-byte file with no active Git process. The valid index and stale lock were backed up; only that verified old lock was removed, and only the failed attempt's own merge metadata was cleared. The three merges then succeeded.

Git subsequently intermittently reported index file smaller than expected. The later captured index was 376094 bytes, so persistent zero-length corruption is not established. No external cause is confirmed. Index copies/status receipts were retained. Before reconstructing the index from committed HEAD, the coordinator verified the actual main source had no uncommitted changes and any stale staged entries were confined to its own menu/document files; no user source was reset/checked out/stashed. The first partially initialized integration Suite is retained, not overwritten.

## Validation

Actual Suite: F:/AiluEngine/Parallel/ai-peripheral-integration-20261125-02, task integration. Baseline 1a5c0e6ede1e5968676b73b2689cf40210d01cdd. Its repo provider is the existing S4 checkout for stable local object/submodule reads; the new Worktree itself contains the exact merged commit. No source was copied from dirty task trees. Old Suite baselines stay unchanged.

Evidence root E: F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-integration-20261125-02/integration.

| Check | Result | Evidence under E |
|---|---|---|
| New Suite Check / Configure | PASS | reports/merged-build-01/Configure.result.json; final guard receipts |
| Full default build-debug (ALL) | PASS, Engine + Editor compile/link; Player excluded from default ALL | reports/merged-build-01/Build.result.json, stdout/stderr |
| S1 Python unit/report/ownership regressions | PASS 16 | reports/merged-cpu-01/s1/{capture.json,stderr.log} |
| S1 actual native quick profile | PASS 4/4, exit0 | reports/native-quick-01/{results.json,summary.json,report.html} |
| S2 TypeScript / real DXC / reflection / variants / workflows | PASS, 81 repository shaders checked | reports/merged-cpu-01/s2/npm-test.log, result.json |
| S2 merged-source VSIX packaging | PASS, 33 files | reports/merged-cpu-01/s2/ailu-shader-tools.vsix, vsix.log |
| S4 CLI / native immutable model | PASS 18 / 14 | reports/merged-cpu-01/s4-cli and s4-model |
| Permanent menu / reflected Dock / real report load | PASS native mouse and keyboard; 169 assets, 0 findings, 4 edges | reports/merged-editor-01/coordinator-identity.json; native action receipt; capture |
| Capture transport / PNG review | completed 1491×902 Dark PNG, opened and visually inspected | reports/merged-editor-01/capture-status.json; capture/session_1/window_0000.png |
| Owned Editor shutdown / restoration | exit0, all five original byte hashes restored | reports/merged-editor-01/{exit.json,restore.json} |

The merged-code UI smoke covers permanent entry/report loading, not global B1 acceptance. Prior S4 paired-theme/cancel/close/navigation evidence remains in its independent records. Actual private VSIX host installation was previously validated; this integration reran compile/test/package and did not repeat unchanged host installation. Packaging retains existing repository/license metadata warnings. No Cook, Player visual or remote CI validation is claimed.

## Blockers / Known Follow-ups

S4 M5 project-switch/no-project host support remains BLOCKED by the missing safe public workspace lifecycle entry. Native drag/horizontal movement and full global B1 certification remain unpassed. No acceptance waiver/core workaround is implied by merging. S1's optional self-hosted CI workflow stays an inactive draft. S2 GPU preview remains explicitly canceled.

## Outcomes / Next Step / Resume Protocol

S1/S2/S4 and the permanent Asset Doctor menu are committed in local master; defined integration checks passed. Read current Git state and this record before resuming. Keep the fresh Suite and receipts, use build-debug only and own session/resource lease. Additional S4 M5 lifecycle work requires an owner-supported safe entry; it is not part of this integration. Rollback needs a reviewed revert with the correct merge mainline, never reset/clean/stash another worktree. No push was performed.

## S6 / S7 local master integration

The two merge commits preserve both task histories from the frozen baseline `b1fc386c`. Verification used an isolated worktree at `1e62b757`, separate from the uncommitted changes in the main checkout. Evidence is under `F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/wave2-merge-01/reports/`.

| Merged-source check | Result | Evidence |
|---|---|---|
| Native Debug build | PASS, default build-debug plus the S7 native fixture and S6 CLI/smoke targets | Private build tree `wave2-merge-01` |
| S6 CPU smoke | 52 checks passed, including BuildCliSmoke and PackageBuilderSmoke | `s6-native-02/baseline-result.json` |
| S6 managed build and reporting | All three .NET projects built; 38 model checks and 7 CLI executions passed | `s6-model/`, `s6-cli/` |
| S6 package verification and distribution | 13 verifier executions and 35 distribution checks/executions passed | `s6-verify/`, `s6-distribution/` |
| S7 diagnostic tools | All 38 checks passed, replaying the original benchmark/capture evidence with the merged native fixture | `s7-all/validation.json` |

The first S6 smoke attempt stopped before running AiluBuild because the default preset had not built the CLI. Explicitly building the three S6 targets and rerunning in fresh output resolved it. The S7 fixture used its task-local CMake include, and the isolated build used the documented SDK include path. The merge added no shared CMake registration. No new GPU measurement or interactive acceptance was performed.

[S6 delivery report](S6-build-release/delivery-report.md) · [S7 delivery report](S7-diagnostics/delivery-report.md)
