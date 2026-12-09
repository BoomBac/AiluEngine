# M5 final outcome — functional scope and user performance waiver

## Purpose / Scope / Non-goals

Close this execution after the user's2026-12-09 instruction “性能检测可以跳过”. Status is **USER_RELEASED_FUNCTIONAL_PERFORMANCE_SKIPPED**.
This is a scoped functional delivery and explicit waiver, not an unconditional all-gates technical PASS. No GPU simulation, VFX Graph or modeler is added.

## Baseline / Architecture Constraints / Relevant Files

Existing dirty worktree `C:/Users/BoomBac/.codex/worktrees/vfx-m4/AiluEngine`, `codex/vfx-m4`, HEAD `c8fcde32b8116a4b1dc1b70ee9de954b07d67875`.
HEAD is not the M4 delivery commit. Shared Authoring/revision/CommandManager, Scene-owned bounded children, independent Preview/frontend GPU lifetime
and existing runtime evaluator remain intact. No runtime or generated source changed during closure; no reset/checkout/stage/commit/push/merge.
See [public usage](m5-usage.md), [runtime evidence](m5-b5-runtime-validation.md), [GPU integration note](m5-future-gpu-integration.md).

## Milestones / Current Milestone / Progress / Validation

| Gate | Final status and retained evidence |
|---|---|
| M1–M4 | Prior scoped acceptance retained; no unaffected test reruns |
| Mesh / finite Trail / GUI-Agent-Preview | B1/B2 PASS_FUNCTIONAL; shared multi-output simulation, per-View geometry and native evidence remain in their reports |
| Typed parameters / Lua / child composition | B3/B4 PASS_FUNCTIONAL scoped; actual Player05 demonstrates three casts, root1+child8, distinct committed parameters and later zero logical reserves/observed asset demand |
| T1–T7 | Recorded real public authoring/saved/reopened asset and capture evidence; T1/T3/T7 independent review, T6 packaged gameplay, T7 fault repair |
| T2/T4/T5 A/B/reference | comparison03 scoped review complete; saved/fresh canonical agreement, original-image review and subjective criteria retained |
| Stress / multi-View / release / package | CPU composition, GPU composition02, Preview lifecycle, external reload08-02, CPU reload02 and Package04/Player05 scoped PASS |
| Future GPU contract | Source-reviewed note complete; no backend implementation or empty interface shell |
| Optimized CPU/GPU performance | **USER_SKIPPED_NOT_VALIDATED**; no optimized build or22-case measurements executed |

Latest permitted build was build09, `cmake --build --preset build-debug`, exit0. Source-only closure needs no compilation or native repetition.
The original M5 criteria remain in [original milestone](m5-composition-acceptance.md); historical unchecked boxes are not silently converted to measured PASS.

## Decision Log / Surprises & Discoveries

- Explicit waiver: [user-release receipt](F:/AiluEngine/TestArtifacts/VFX/M5-20261209-performance-prepare-01/user-release-decision.json); only performance testing is skipped. Draft optimized presets were never installed.
- Previous25-file source review/index preservation and572 other source hashes remain historical immutable receipts. Current closure adds documentation/archive changes only.
- All cross-chat CPU/GPU windows were explicitly released; another chat's Release results are not VFX performance evidence.
- Optional subagent preparation failed at the session-store layer with ENOSPC; the task continued serially. Local C/F free space was independently sufficient; no deletion/cleanup was attempted.

## Known Follow-ups / Outcomes / Resume Protocol

No optimized timings, FPS threshold or speedup is certified. Debug costs do not substitute for Release performance. The proposed22-case matrix is preserved
under the new performance preparation directory as USER_SKIPPED, never executed. Restarting it requires a fresh explicit request and an applicable build exception.
Exact serving-model version is unavailable; reference is coordinator-assisted, T2 reference complete-card provenance differs while actual measurement settings
and neutral inputs agree. Subjective scores are one reviewer's judgments; five time samples do not certify full frame continuity or high artistic quality.
Retain45 Player warnings including22×488B Type records; logical reserve/pin zero is not physical GPU/whole-process leak proof.
Synthetic PostMessage input is not physical input certification. Material builtin state was not independently snapshotted in the final T5 A contrast check.
Earlier Player02/04 and fixture/exporter failures remain failed; no images or source were rewritten to relabel them.

The execution plan is archived per AGENTS.md. [Functionality acceptance](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/final-debug-functional-acceptance.json)
and [controlled comparison](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/ab-reference-comparison-03.md) remain preserved. Use the final user-release receipt for closure status;
read historical milestone reports only when a later change depends on them. No M6 or GPU work is authorized.
