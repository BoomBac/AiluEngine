# S2 M2 owner acceptance evidence

## Current gate

**M2 PASS (approved_shared_commit)** by Integration5a3285a1413267ca7ab66ac659aa5bd3626ddfdd.
Accepts085b08a2 documentation delivery and compiled/tested2ec26656/shared07155439. M3 precondition is released; no M3 runtime claim.
Compiled source `2ec266560bb29ce227c44862aa3949c8959d588c`; approved shared origin `07155439a872e1e42fcd7f4ed25ba46d50991a45`.
Approval `8e5499d5cb2e99186f314eef6479db750e549ae1:integration-reviews/S2-M2.md` final section authorizes application/validation, not final M2 gate.
Domain0c9 + exact8 shared paths applied-x; both provenance receipts verify parent/blob/normalized SHA/exact tree, managed hashes unchanged.
No production/test/source delta after compiled freeze; following checkpoint commit is documentation only.

## Purpose / Scope / Architecture constraints

Observe actual owning CPU values, predicates and events from existing evaluator. No new FSM, no RPC parameter/state mutation, no second recorder.
One run-opt-in earliest128/drop-new queue, full Entity/Scene/System weak identity, completed-step snapshot and per-assert run_instance/actual revision.
New service uses explicit actual RuntimeScene with no null fallback. Existing event/Lua/RootMotion and supported source-binding boundaries retained.

## Baseline / Relevant files / Milestones

M1 PASS stays in original source/binary context. M2 native/API implementation is documented in m2-runtime-api.md and IR010.
Source entries AnimationRuntimeSnapshot, AnimationSystem/Controller/Event, SpriteAnimationBinding and AutomationAnimationService;
shared Session/Gameplay/ViewCapture/CMake/architecture only came from approved071. M3 remains unopened.

## Validation / Acceptance mapping

Artifact root `F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/native-animation/m2/local-20261205-01`.

| Requirement | Exact current evidence |
| --- | --- |
| One necessary independent Debug batch | build-ir010-own-01-receipt.json PASS/exit0; Engine,Editor,both new smokes,Test,ScriptRegression;~211s |
| Actual native evaluation | native-ir010-own-01:84/0,exit0; actual60Hz two deterministic replays, midpoint0.5/0.5, commands, transition/loop/nonloop/Hit |
| Sprite and invisible Skeleton CPU | Same84: actual Sprite binding and one-joint no-VB/nonvisible Skeleton CPU, root delta1/60/extract/consume/apply; no GPU/visual claim |
| Real adapter | adapter-ir010-own-01:55/0,exit0; explicit Scene/no fallback, typed args, state/time/weight/parameter/bind, unavailable/truncated/wrong expectation refusal |
| Source review boundaries | Same84/55: component disable/remove/replacement between Update/read,129 invalid commands loss, real same-GUID Blend PublishEditedAsset old-weight refusal/new-binding0.125 oracle |
| Existing affected regression | animation-ir010-own-01:16/0; script-ir010-own-01:13/13; both exit0 |
| Actual public C# MCP | mcp-ir010-own-01/receipt.json main363checks/134calls; full raw logs including cleanup365checks/135calls, all PASS |
| Public fixed-step/replay | Two actual45-step replays through gameplay.input/step/snapshot/assert: Idle/Run/Idle, Attack trigger consumed, Hit once, LuaHit, midpoint weights and direct phase0.75 |
| Inspection/invalid cases | Runtime animation.inspect exact Scene revision/Animator, no step advance; wrong state/missing event fail, valid repairs pass; canonical string event ID succeeds, integer/leading0 fail invalid_argument |
| Same-caller identity | Two starts same caller/Scene/step1/revision8, instances05b542ea-7493-40f5-8eff-e602ae6c8eb5 and3b5552ad-7c9d-49f1-940d-00bd6d846380; new passes, old stale_gameplay_identity |
| Lifecycle/trace integrity | Seven actual Starts; Stop/new run, unobserved absence refusal,140 actual Lua emits expose truncation and absence refusal, real scene.open replacement returns gameplay_not_running |
| Independent cleanup | Editor5136 session/PID/project verified then WM_CLOSE naturalexit0; dotnet48160 EOF naturalexit0; runtime original bytes restored, actual .ailu/session absent, PIDs absent |

Native lifecycle adds full Entity generation/persistent GUID reuse, same-Entity Animator replacement, disable/reenable and observer unsubscribe.
Asset lifecycle evidence is source edit-revision invalidation plus actual same-GUID BlendSpace snapshot publication and fresh supported binding;
it does not claim live refresh of an already retained Controller/BlendSpace or a new reload API. Existing M1 actual handler/reload evidence is retained.
M2 native fixture did not call ReloadAsset literally; current pointer/revision publication boundary is tested directly, and no handler/reload behavior changed.

## Source / Binary / Runner freeze

cpu-validation-freeze-01.json binds actual build receipt, all four direct receipt/log hashes and all7 binary hashes, verified again after MCP.
Editor.exe `0eb1ec7b887d36fce5a9c5c84574d0e34c41b9470a58e65b9cae6f269d7c57ae`.
Editor/test Engine_d.dll `bbf910c3e89a89c2250e0ff9e4c40e525b4ae8d5ec4ece7a884f261beadcd0b5`.
Native smoke `1b3e70a24342e65066638c13d5ccbf9f36d007848b4e2ec9133adfd95c426152`;
adapter `4807d0d68037aa4bb27c7e6ce8333561bb39834d262b98ad77d807b400ac544f`.
Public runner `7eeb4ec8428457ea356f693def1de64898f61e1a1fccb0a04a0b4cd370c16128`;
actual C# MCP DLL `c789236802ea833afd4fe785af8dfdd04a9c7fd8b46c48b5b56aa31eb2ec8eba`.
Original M1 failing runner remains `5CACE76DA3863B1D90A084D9FAF13A14EDF558614F8C0955D20B7161239DBAC2`.
public-mcp-audit-01.json independently extracts same legacy four-field equality/token rejection, all11 expected negative assertion results,
actual runtime inspection/Scene replacement error and receipt/calls/checks/replay/recipe/driver hashes from raw successful C# protocol logs.

## Decision log / Surprises / Failure history

First private dfbd build failed four C2664 map conversions;0c9 explicit Value correction, unchanged public constructors/strong assertions.
Native finding R1/R2/R3 source33a closed before build; no fabricated runtime failure. Domain and common final source passed private then own exact-source checks.
Runner-only static corrections followed actual released schema: numeric ordering of canonical string sequences and exact per-assert invalid_argument,
not a transport-error expectation. Added runtime inspect/nonadvance entry coverage before first actual run. No M2 runtime FAIL occurred.
Outer nonbuild runner verifies all frozen binaries before invocation; aggregate freeze also checks after all direct and MCP runs.
Main MCP receipt counts363/134 before cleanup; full final checks/calls files include365/135. Both counts keep their proper meaning.
Early resource probe used project/editor_session.json; correction receipt preserves it and verifies real project/.ailu/editor_session.json. Actual runner always used .ailu.

## Known follow-ups / Outcomes / Resume protocol

No new performance, parallel-render, visual, capture, Cook, Player or S4 acceptance. Actual MCP uses hidden-compat and temporary serial render/jobs.
Owned fixture assets/three new actors remain in own project://AnimationM2/mcp-ir010-own-01 and saved Main; old M1 actors/evidence are retained.
No shared-independent edits, no merge/push/stash/reset/clean, no generated hand edits, no SDK setup or another-tree mutation.
Final Integration independent source/evidence review PASS; receipt R/s2-m2-final-review-20261205-01/receipt.json.
Reload row accepted with scoped publication/rebind + source-reviewed shared fresh-object path + unchanged M1 handler evidence; literal ReloadAsset remains NOT_RUN.
Do not rebuild/reopen Editor without a concrete gap. Planned M3 may proceed under Integration arrangement and existing ownership/resource rules.
On continuation read current AGENTS,progress,this evidence/API and approval; verify actual source/docs-only ancestry/binary hashes/resources.
Do not duplicate071 application or reopen M3 until M2 final gate PASS and applicable user milestone authorization.
