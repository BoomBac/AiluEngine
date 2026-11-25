# Sprint Integration Status（维护者独占）

## Purpose / Scope / Non-goals

Integrate the user-authorized first wave S1/S2/S4 into local master. Include the real S4 Window menu entry. No push, S2 GPU preview, other Sprint task, new project-lifecycle API or live CI activation.

## Architecture Constraints / Baseline / Target Outcome

Frozen development baseline: 7d079cd1cc8000bdf677fcb07db1a1477c5ef8a8. Preserve independent task histories and managed local presets. Validate committed merged source in a new isolated Suite; old Suite baselines stay unchanged. Integration does not turn an independent BLOCKED item into PASS.

## Current Milestone / Progress

2026-11-25 (Asia/Hong_Kong): the user explicitly authorized merging the delivered branches into main. All three non-fast-forward merges completed without source conflicts. Shared S4 menu registration is applied by the coordinator; merged-source verification is in progress.

| Task | Independent Gate | Source commit | Merge commit | Shared glue | Integration Gate |
|---|---|---|---|---|---|
| S1 | M0–M3 PASS | f9b92540af9817be45628c0b356996e023f6a4ef | 5c700115 | None required; optional CI draft remains inactive | IN_PROGRESS |
| S2 | M0–M3 PASS; GPU preview canceled | 18f072cb83703e2c6bd97d3c39ea21db72b4ad2d | 6ed0854e | No Engine/CMake registration needed | IN_PROGRESS |
| S3 | NOT_STARTED | — | — | — | NOT_RUN |
| S4 | CLI M0–M3 + panel M4 PASS; M5 BLOCKED | 1d023e272d9858535da605643d684f37a7cf2dc6 | f63373a9 | Window → Asset Doctor, reflected Dock factory | IN_PROGRESS |
| S5 | NOT_STARTED | — | — | — | NOT_RUN |
| S6 | NOT_STARTED | — | — | — | NOT_RUN |
| S7 | NOT_STARTED | — | — | — | NOT_RUN |

## Relevant Files / Milestones / Decision Log

S1: Tools/TestPlatform and Test/TestPlatform. S2: Tools/AiluShaderTools and Test/ShaderTools. S4: Tools/AssetDoctor, Editor/{Inc,Src}/AssetDoctor, Test/AssetDoctor and one EditorLayer menu line. Each task's existing progress/guide remains its independent acceptance record.

1. Preserve individual histories using three --no-ff merges.
2. Apply the reviewed one-line S4 menu patch permanently; no new global service or Engine dependency.
3. Run merged-source CPU/tool checks and full build-debug in a fresh Suite, then verify the native menu entry with an isolated project and unified Desktop lock.
4. Record exact evidence/remaining limitations; leave remote branches and old task worktrees unchanged.

## Surprises & Discoveries

The first merge could not write the index because .git/index.lock was a pre-existing zero-byte file dated before this run. No Git process was active. The valid main index and old lock were backed up, then only that verified stale lock was removed. The failed attempt changed no source or HEAD; only its own merge metadata was cleared before retry. No index reset, stash or unrelated worktree cleanup occurred. After the three merges the index also became truncated; its damaged bytes were preserved, and git read-tree HEAD rebuilt only the index from the committed merged tree. The three uncommitted menu/document edits were retained and verified. The external cause of repeated index corruption is unconfirmed.

## Validation / Blockers / Known Follow-ups

Evidence: F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/integration-20261125-s1-s2-s4-01. New merged-source Suite baseline/build receipts will be recorded here after validation. S4 M5 project-switch/no-project host support remains BLOCKED; native drag/horizontal movement and full global B1 certification are not passed. No core changes or acceptance waiver are implied by this merge authorization. S1's optional self-hosted CI workflow is not activated by this integration.

## Outcomes / Next Step / Resume Protocol

All three deliveries are in local master; validation pending. Read this file and the fresh Suite manifest before resuming. Use build-debug only, own fixture/config/session, and the uniform resource lock. Revert individual merge commits with the correct mainline only after explicit rollback authorization; do not reset/clean/stash another worktree. No push.
