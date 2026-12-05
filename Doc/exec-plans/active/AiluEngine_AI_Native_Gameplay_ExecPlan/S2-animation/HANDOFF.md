# S2 Animation — Safe-stop handoff

## Stop / Current Milestone

The user requested stopping at the nearest safe checkpoint (relayed by Integration). **Remain stopped until explicit user resume.**
No new implementation, approval request, build, Editor launch or test was started after that request. Only results/resource inspection and these handoff documents followed.
M1 is VALIDATING, **not PASS**. M2/M3 are NOT_STARTED and their files have not been loaded. No milestone checkboxes were promoted.

## Workspace / Baseline / Dirty ownership

- Worktree: `F:\AiluEngine\Parallel\ai-native-gameplay-20261204\worktrees\native-animation`
- Branch: `codex/ai-peripheral/ai-native-gameplay-20261204/native-animation`
- Final HEAD: `b84cd7cf52dfc13611c93e2eeada0bc7321e6f8d` (no commit created during safe stop).
- Latest compiled code/test freeze: `b3403c5ab8a3f936765962197e0ce91485737ae4`; later HEAD commits are documentation only.
- S0: `8d2c21e76ddc79e884db0fac4dba8d3e88bbd0e2`; baseline `ef80579663a948b9a581e9a509fd10f51fcb86af` and required `005b88504ad15d6edbeefbc6662e7ec2f20b614a` were verified ancestors. Never reset to them.
- Before handoff: modified `CMakePresets.json`, untracked `CMakeUserPresets.json` only; these are expected managed environment files, preserve and never commit.
- Safe-stop changes: modified own `S2-animation/progress.md`, untracked own `S2-animation/HANDOFF.md`. They are intentionally left uncommitted. Index is empty.
- No unfinished product source edits, draft glue, stash/reset/clean/push, worktree removal or shared hunks in a domain commit.
- S2 allowlist remains in PARALLEL_PROTOCOL/S2 README. Shared dispatch/registration/Component/Scene/serializer/CMake/asset handlers are Integration owned.

## Shared provenance / Generated outputs

| Origin approved shared commit | Applied local commit | Meaning |
| --- | --- | --- |
| `4ac5f63428100cb84f9fb38b353768b4f25aba76` | `84ee2686613c3156558ab2578cae0f0babedc76d` | 28-file shared-only M1 integration; cherry-pick -x |
| `527c81a0aeb8bdd0711c508f941eed827e61951f` | `c2e9ba9f5d09ce518535aab01df689d7c8105f66` | IR008 BlendSpace handler stable_sort; cherry-pick -x |

Approval release document is accessible from shared Git object `3f952548:Doc/exec-plans/active/AiluEngine_AI_Native_Gameplay_ExecPlan/integration-reviews/S2-M1.md`.
BlendSpace editor Debug friend accessor explicitly approved by `3bcdbd27dae13af4d3cb821b34fa63969afe35e3`.
Domain EventKind normal reflection/codegen is `381a6befcc9e35a0de66912a2c5792fbc209d6f8`; own AHT SHA256 `6BB963C73B967175EA9AEAE25EFD168CAC19FCA040B71DEDCD8A401D0AFBC882`.
Generated outputs were produced normally, never hand edited. No temporary glue/patch was applied, so no temporary patch SHA256 exists.
Full IR history and rollback/source notes: integration-request.md. Do not apply superseded draft glue or cherry-pick additional shared work speculatively.

## Final failure / Immediate unfinished item

All evidence root:
`F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\ai-native-gameplay-20261204\native-animation\m1\local-20261204-04`

Two final native public-pipe Editor runs used only own project/runtime/final linked binary through wrapper Desktop lock:

- `recipe-own-01/receipt.json`, calls.json, checks.json: positive preview/ref resolution/real Animator addition/property read/independent Scene save PASS.
  Negative returns command_failed/failed to write property and details `{rollback_failures:[]}`. Harness stopped because it wrongly expected `state_restored`.
  Source AutomationContentService.cpp constructs a new failure and only forwards asset rollback failures, discarding TransactionCommand details.
- Artifact-only runner corrected the unsupported response-field expectation, retained first FAIL, then necessary second run `recipe-own-02` also **FAIL**.
  Wrong-type Clip GUID in Controller asset_ref is rejected. Scene edit revision **4 -> 5**, asset revision **8 -> 18**.
  Structure revision **5 -> 9** is an existing monotonic invalidation epoch; it is not expected to rewind. Entity count is2 before/after.
  The compound assertion short-circuited at edit revision mismatch: post-negative full entity list, positive actor values and file-byte comparison were **NOT_RUN**.
  Do not claim full rollback/content preservation from count alone, and do not weaken edit/asset checks to obtain PASS.
- Investigate only on explicit resume: Recipe error propagation/TransactionCommand::Execute rollback/scene command mutation and asset dirty/revision behavior.
  Any shared implementation correction requires a new precise Integration request, not independent shared edits. No new request was made after stop.

Runner artifact: `run_recipe_owned.py`, second-run SHA256 `5CACE76DA3863B1D90A084D9FAF13A14EDF558614F8C0955D20B7161239DBAC2`.
Outer wrapper runner: run_owned.py. Native length-prefixed pipe public actions, not C# MCP bridge; no screenshot/visual/native-input claim.
Owned project Main.almap contains the two positive test actors from recipe-own-01/02. Preserve this fixture state; use fresh IDs/directories for any future authorized run.
Existing actual saved Clip/Controller fixtures are under project://AnimationLifecycle/animation-editor-own-01/.

## Passing evidence to preserve, not rerun without cause

| Check | Source | Exact relative evidence / result |
| --- | --- | --- |
| Default Debug build | a7e8da68 | build-debug-receipt.json PASS |
| Preservation affected targets incl Script/Editor | 03b326d4 | build-preservation-retry-01-receipt.json PASS |
| Native authoring / priority / stable events / legacy kind | 03b326d4 | authoring-preservation.log PASS170 |
| Public authoring, entity/Scene/Clone/Prefab/closure/preservation | 03b326d4 | automation-preservation.log parent315/real cold child54, exit0 |
| True FBX-derived Skeleton fixture | 03b326d4 | same log;78 joints/tracks, motion bytes/kinds preserved in child, source unchanged |
| Runtime animation baseline | 03b326d4 | animation-after-priority.log16/16 |
| Scripts | 03b326d4 | script-smoke-first.log PASS; script-regression-first.log13/13 |
| Latest necessary Engine/Automation/Editor Debug | b3403c5a | build-blend-priority-retry-01-receipt.json PASS |
|45-sample BlendSpace normal/legacy priority | b3403c5a | blend-priority-focused.log parent55/real child28, exit0 |
| Real three-editor lifecycle | a7e8da68, unchanged lifecycle paths | editor-own-01/receipt.json183, naturalexit0 |
| Graph closure / security | a7e8da68 | graph.log PASS; security-baseline.log31/31 |

Historical failures retained in m1-validation-history.md; do not confuse older contexts with current own tests.
Final runtime Engine/Test/Editor DLL SHA256: `132D8466B65807C386D3AF5554A1908BAAD9304070276B83ED40464A4716DDC9`.
Editor.exe SHA256: `2ED0694ADA7FEEB2C78569E87037BACF340E982118EFD51B7CF3A01B49F0F888`.
Recipe binary_source_head is b3403c5a although docs HEAD b84cd7cf. Native183 and final Recipe use hidden-compat with temporary serial render/jobs, not parallel-render or visual acceptance.
M1 remains blocked by failed final negative Recipe evidence; no M2/M3/Cook/Player/S4 claim.

## Resource / Runtime / MCP status

- Own Recipe Editor PID53984 and PID54524 both naturally exited0 after session-verified WM_CLOSE. No force kill.
- Both receipts record runtime_restored=true and session_file_remaining=false; own project editor_session.json absent.
- Native pipe closed. No separate MCP server launched for Recipe. No ongoing own build/smoke/Editor/Player/MCP session.
- Outer wrapper returned after child completion; task/Desktop lock streams released by finally. gpu-desktop.lock may retain stale JSON identifying wrapper52452/child32316; file existence/metadata is not a held lock. Do not delete it or affect other owners.
- No other task process was stopped. CPU/Desktop are released. Runtime/project/binaries remain task isolated.

## Resume Protocol / Next command

Only after explicit user resume, first confirm actual cwd/branch/HEAD/status and read AGENTS.md, this HANDOFF.md and progress.md.
Then required root README/PARALLEL_PROTOCOL/contract/root progress/agent-start, S2 README/current M1 and suite/s0/task manifests; do not preload M2/M3.
First environment command after those read-only checks:

```powershell
& .\Scripts\Parallel\PeripheralWorkspace.ps1 -action Check -suite_root 'F:\AiluEngine\Parallel\ai-native-gameplay-20261204' -task native-animation
```

Next work is read-only diagnosis of recipe-own-02 exact receipts/calls and owning shared source, not a blind retry or full rebuild.
Integration chat `01a24117-c99d-7863-9dda-89df4b0fa64b` (host local); user authorized direct messaging.
A future authorized test command, only after defect/expectation is resolved and resource coordination, is the artifact run_owned.py recipe-editor with a NEW label; do not overwrite01/02.
Keep latest preference: batch related edits, minimum necessary correctness tests, only wrapper build-debug, preserve unaffected successful evidence.
Never git add -A, commit managed presets/artifacts, reset/stash/clean/push, modify another tree, manually edit generated files, run setup/update SDK or enter M2 before actual M1 PASS.

## Known Follow-ups / Outcome

Keep existing asset/runtime/preview ownership separation and contract join/event-copy lifecycle. Reuse current evaluator/state machine/formats/ScriptAnimator.
Same-GUID Controller/Blend live refresh not promised (next Play clone); ClipLibrary first-name snapshot unchanged. Legacy {} kind cannot recover prior Gameplay.
No root-motion descriptor completeness/per-field prefab revert/visual/input/Cook/Player acceptance. Repeated Sprite dependency duplicates remain separate existing follow-up.
Work is safely stopped with a real unresolved negative oracle, full prior evidence and original source preserved.
