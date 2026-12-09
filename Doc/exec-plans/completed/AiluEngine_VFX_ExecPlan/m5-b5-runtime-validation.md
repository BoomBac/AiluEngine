# M5 B5 — Runtime validation checkpoints


## Final user release — 2026-12-09

**USER_RELEASED_FUNCTIONAL_PERFORMANCE_SKIPPED.** The user explicitly said “性能检测可以跳过”.
M1–M4 and M5 B1–B5 retain their recorded functional acceptance; the remaining optimized performance check is **USER_SKIPPED_NOT_VALIDATED**, not PASS.
No Release configure/build, new performance native run, GPU simulation or new milestone was started. The actual local CMakePresets.json is unchanged.
This final decision supersedes older NOT_ACCEPTED / PERFORMANCE_GATE_PENDING, NOT_STARTED and active-coordination wording retained below as history.
Original thresholds, failed attempts and experiment/physical-input/art/platform/allocator limitations remain in the existing evidence.
See [final outcome](m5-outcome.md) and [user-release receipt](F:/AiluEngine/TestArtifacts/VFX/M5-20261209-performance-prepare-01/user-release-decision.json). The plan is archived under `Doc/exec-plans/completed/AiluEngine_VFX_ExecPlan`.
Do not automatically resume skipped tests or infer authorization for optimized builds. No commit/push/merge.


Final source receipt: [25-file export / reverse-check / unchanged index and572-row preservation](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/review/final-debug-functional-05/manifest.json).
The first review exporter omitted no-final-newline markers; its failed check is preserved. Exporter-only correction changed no source bytes.
M5 remains NOT_ACCEPTED / UNVERIFIED_DEBUG_ONLY. No commit/push/merge or next milestone.

## Current evidence snapshot — build09 / Debug functional validation (2026-12-08)

**B5 DEBUG_FUNCTIONAL_VALIDATED; source preservation/review PASS. M5 NOT_ACCEPTED / PERFORMANCE_GATE_PENDING.**
The original optimized Release/Development performance gate remains **UNVERIFIED_DEBUG_ONLY**; this does not start or authorize M6.
This snapshot supersedes older current-state wording. All failed attempts, original evidence and original M5 checkboxes remain retained.

- [build09](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/build-09-result.json): exact `cmake --build --preset build-debug`, exit0.
  It repairs test Transform setup only; production Editor08 watcher/Engine07 remain unchanged. The official Debug Player suite remains
  `9ccc31112df8cc759bae590dc930c789208158400c770d488703c044ffc5128a`.
- [CPU reload02](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/cpu-file-reload-02/fixture/VfxFileReloadSmoke-report.json): PASS8groups.
  [External reload08-02](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/preview-external-reload-08-02/result.json) PASS65calls/two normal watcher
  publications/root+closure stale/fresh binds/blue900→blue900→red900, three sessions closed/native21704 exit0.
  [Independent review](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/preview-external-reload-08-02/independent-record-review.md) confirms versions,
  trace/staleness/cleanup/exit; it does not claim a second pixel analysis. Synthetic PostMessage focus is not physical input.
- [Player05 driver](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/player-run-05.driver-result.json):
  PASS_T6_PLAYER_SUPPLIED_TELEMETRY_PIXELS_NORMAL_EXIT, native41284 normal exit0, six post-telemetry wall seconds. Formal PNGs engine132/170 meet
  predeclared colored_foreground metric with8164/5048 pixels. [Source05](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/player-source-isolation-05.json)
  records restored55-file Assets/Library/Config. Same package/Scene/game/Lua, typed owner identity, transport/fence/hash and normal-exit guards remain in scope.
  [Independent native audit](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/player-05-native-counter-audit.md) confirms three owners/root1+child8,
  three distinct committed active parameter sets/pending=false. All owners are absent at frame300 but reserve/pins are not yet zero; first observed
  absolute CPU reserve/consumer zero is frame444, retained by later sparse heartbeats through1132. Six wall seconds are not continuous per-frame samples.
  Child-only and explicit Stop were not independently observed in this Player run. Retain45warnings including22×488B Type records; logical counts do not
  prove whole-process/GPU physical release. No new GPU debug-layer/GBV acceptance is claimed.
- [Player04 audit](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/player-04-observation-audit.md) retains its FAIL: visible yellow-green second image
  maxB72 rejects old B>=80 oracle. New05 was predeclared/11control tested; it does not upgrade04 or establish a rendering/PSO/alpha defect in04.
  CPU reload01's original dirty-Transform0x80000003 failure remains retained despite the successful02 rerun.
- [Three-reference reopen05](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/reference-reopen-05/result.json):
  PASS_THREE_REFERENCE_REOPEN_TRANSPORT_NUMERICS, same formal05 candidate, all three cases five captures/closed, owned native normal exit0.
  Reopened canonical equals each authored final; after canonical is unchanged. Comparison owner reports15 fresh original PNGs byte-equal to authored
  finals. [Comparison03](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/ab-reference-comparison-03.md) now records
  PASS_SCOPED_THREE_AB_REFERENCE_PUBLIC_AUTHORING_REOPEN_IMAGE_REVIEW. All45 final fresh condition originals were viewed;15 matching earlier reference
  originals were also viewed,60 views representing45 final samples. One reviewer uses explicit subjective axes, without significance or user artistic acceptance.
  T2/T4 B improves some sampled shape/layer readability; T5 A/B have trade-offs, so no blanket B>A. References are coordinator-assisted, not human/blind.
  T2 reference full card hash/prose/metadata differs from the formal card, including stale879-file text; measurement inputs match and actual neutral
  hashes are884equal. T4/T5 cards match. Full prompt byte parity/exact serving-model build is not attested. Sparse stills do not prove frame continuity.
- [T5 A post-freeze parameter check](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/t5-a-parameter-check-05/result.json):
  PASS_T5_A_INSTANCE_PARAMETERS_REOPEN_CAPTURE_NUMERICS_PIXELS, normal exit0. Tint/Intensity/combined each change369RGB pixels with maximum
  component deltas153/48/132; asset canonical unchanged. Built-in Material was not independently snapshotted. This coordinator verification does not
  change A's frozen authorship budget, revisions or absence of runtime/image design feedback.
- cpu-package05 graph9/cook9/seven negatives/source-free/restored/actual terrain contents and Package04 static compatibility15assets/294files keep PASS.
  T1/T3/T7, composed CPU/multi-View/release and repeated Preview keep existing scopes. Camera/instance/closure evidence remains versioned; no new all-task
  artistic, physical input, platform, whole-process or physical GPU leak certification is inferred.

Native06 was RELEASED; InterFrame build07 is START. Keep source/docs only during START until explicit RELEASE; no native/build/helper or heavy pixel/hash batch.
Source preservation/reverse-check PASS; see the final receipt. Debug functional validation does not satisfy the original
optimized Release/Development performance gate: UNVERIFIED_DEBUG_ONLY, M5 NOT_ACCEPTED / PERFORMANCE_GATE_PENDING. Do not start M6.

## Historical evidence map — build06 / Player03 and earlier (superseded for current status)

**B5 IN_PROGRESS_EXECUTION; M5 NOT_ACCEPTED.** This is the current evidence map, not a replacement for the original M5 gates.
It supersedes pending build04/build05, unstarted-scenario and prepared-only Player statements in older checkpoints.
[Evidence root](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01); [B5 plan](m5-b5-final-acceptance.md).

## Build, package and public contract

- [build06 receipt](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/build-06-result.json): exit0, exact permitted `cmake --build --preset build-debug`.
- [cpu-package-04](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/cpu-package-04/fixture/VfxPackageSmoke-report.json): strict nine-node graph/cook/package,
  seven hash-consistent manifest dependency negatives rejected, restored source-free package PASS; Player remained `not_run` in this CPU suite.
- [Script source contract](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/cpu-package-04/fixture/script-source-contract.json): real absolute ScriptAsset
  construction saves a portable sidecar; legacy same-domain absolute graph input works without rewriting its document; actual outside/traversal paths reject.
- [Public Script save migration](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/script-public-save-migration-06/result.json): same GUID and Lua bytes;
  existing T6 document migrated through public `asset.save`, without hand-editing its answer or adding profile roots.
- [Package03 actual CLI](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/player-package-03/driver-result.json): static compatibility PASS, 15 assets/292 files.
  Debug runtime suite `cad3d23fd49ed87083bd482da093f20cf4826bc3003bc5f9ab950d62e8fba57d`; Development profile is not an optimized Development binary.
- Root seed and cold-current Save defects are fixed/validated by [cpu-seed-02](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/cpu-seed-02)
  and public contract/cold-save receipts. Historical failed author Save remains failed; a later coordinator reproduction is not author success.

## Scenario authoring and independent evaluation

[T1/T3/T7 independent review](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/t1-t3-t7-independent-review.md) records scoped PASS after saved-asset reopen.
All three controlled groups have finished independent authorship and fresh five-frame evaluation; final A/B/reference aggregation is still pending.

| Group | A/B calls | Recorded RPC errors | Author and fresh evaluation evidence |
| --- | --- | --- | --- |
| T2 formal R2 | 8 / 25 | A0 / B1 | [A delivery](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/t2-r2-a-designer/delivery.json), [B delivery](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/t2-r2-b-designer/designer-delivery.json); `t2-r2-eval-{a,b}-05/result.json` |
| T4 | 10 / 39 | A0 / B0 | [A delivery](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/t4-a-designer/delivery-report.json), [B delivery](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/t4-b-designer/delivery.json); `t4-eval-{a,b}-05/result.json` |
| T5 | 11 / 38 | A0 / B0 | [A delivery](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/t5-a-designer/author-report.json), [B delivery](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/t5-b-designer/delivery.json); `t5-eval-{a,b}-05/result.json` |

Calls include discovery/failures; budgets/errors and revision counts remain those in each delivery, not reconstructed aesthetic scores.
A received no runtime/image/diagnostic design feedback. White-bank pilot and `t2-main-a-designer` Save failures remain separate historical groups.
Reference [coordinator-assisted planning](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/reference-planning/README.md) is complete only as planning.
Actual public-tool reference creation is still in progress on sealed05 `runtime-reference-formal05`, coordinator-observed private PID2616 at this checkpoint;
[launch receipt](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/runtime-reference-formal05/logs/reference-01.launch.json) is ownership evidence, not completion.
No reference PASS or final A/B artistic comparison is claimed yet; recheck live ownership before any launch/build/close.

## Preview lifecycle and existing integration scope

[Preview lifecycle](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/preview-lifecycle-01/result.json): PASS, 24 creates/closes, two paired-session groups,
three normal seed publications with stale old-control rejection and current reopen, 150 calls, logical particle payload 1728 bytes constant.
[Original first/last pixel audit](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/preview-lifecycle-01/raw-first-last-pixels.json): PNG SHA and all RGBA bytes
identical, 900 colored pixels; owned Editor47316 [normal exit0](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/runtime-preview-lifecycle/logs/run-01.launch.json).
This is public asset publication/reopen, not external filesystem hot reload or physical GPU/process-memory leak proof. Pinned-asset DTOs are not pin counts.
Existing `cpu-composition-01` six capacity rows/eight settled owner cycles and `gpu-composition-02` two-View/fence/no-repeat-simulation evidence remain separate;
Debug timings are diagnostic, not optimized performance. The [future GPU note](m5-future-gpu-integration.md) adds no backend.

## Actual packaged Player: preserve all three attempts

- [Player01 driver](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/player-run-01.driver-result.json) was rejected by the undeclared MacType-hook gate.
  Exit was requested normally during initialization; PID later absent and native finalized-normal is true. Original OS exit code was not captured: **do not call it exit0**.
  [Source01 audit](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/player-source-isolation-01.json): Assets matched the original package hashes;
  full original Library/Config hashes were not persisted, so only pre/post restoration equality is available for those roots, not full before-run equality.
- [Player02 driver](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/player-run-02.driver-result.json) remains FAIL: generic startup whole-image0.005 gate
  missed sparse intended output and led to a late second black capture. [Native audit](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/player-02-native-counter-audit.md)
  still records three actual casts, child/parameters/final-zero behavior and normal exit0. Do not turn this evidence into a passing driver receipt.
  [Source02](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/player-source-isolation-02.json): all 55 files had equal full pre/post fingerprints.
- [Player03 driver](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/player-run-03.driver-result.json): `PASS_T6_PLAYER_SUPPLIED_TELEMETRY_PIXELS_NORMAL_EXIT`.
  Same game/material/camera/package, explicit hashes for the same three MacType DLLs, and the originally frozen ROI25 green/blue positive-pixel predicate;
  positive startup was recognized earlier. [ROI equivalence audit](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/roi-policy-numeric-equivalence.json).
  Official captures at engine frames105/145 had ROI6280/2559; all supplied telemetry, six post-telemetry wall seconds and normal exit0 passed.
  [Source03](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/player-source-isolation-03.json) restored all source roots; native/log and final source-preservation gates remain open.

## Real startup errors and remaining gates

[Player03 native/log audit](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/player-03-native-counter-audit.md) retains four real startup ERROR records:
the package RuntimeSupport list omitted `terrain_height.alasset` and `terrain_color.alasset`, although both exist in source and baseline HEAD; PNGs were staged.
This is a package/default-resource defect, not a missing-source fixture, optional warning or reason to modify Terrain rendering. No placeholder is authorized.
The owner is authorized only for the minimal support-list/fixture repair; at this checkpoint its source is **not yet frozen/built as build07**.
Player03's supplied VFX functional PASS therefore does not establish a clean whole-package log or complete M5 acceptance.

Next: finish actual public reference creation/evidence; aggregate the three A/B groups against that reference; freeze/build the support-list repair and rerun
actual Player04/package startup/log gates; complete final source preservation and diff audit. Never build while an owned native is still active.
Release/Development optimized performance remains **UNVERIFIED_DEBUG_ONLY** under the exact Debug-only build rule. Do not silently remove this original gate.
No full M5, physical-input, artistic-quality, physical GPU leak or other-platform conclusion. All source changes remain uncommitted; local CMakePresets and
FileAppender log are excluded from delivery, unrelated/baseline edits are preserved, and no commit/push/merge is authorized.

## Historical failures retained

[Package01](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/player-package-01/driver-result.json) was a driver output-directory constraint failure;
[Package02](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/player-package-02/build-report.json) was the real Script absolute-source Build-reader bug, fixed by build06.
CPU package01 uncatalogued Shader, package02 renderer-negative gap, cold-save repro01/02 driver/process errors, contract-probe01 discovery/seed gap, and
build03 LNK1201 remain in their original receipts. Exact PDB lock ownership was never proved. Later successful receipts do not rewrite these failures.