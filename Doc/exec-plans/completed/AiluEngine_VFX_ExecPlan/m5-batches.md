# M5 implementation batches


## Final user release — 2026-12-09

**USER_RELEASED_FUNCTIONAL_PERFORMANCE_SKIPPED.** The user explicitly said “性能检测可以跳过”.
M1–M4 and M5 B1–B5 retain their recorded functional acceptance; the remaining optimized performance check is **USER_SKIPPED_NOT_VALIDATED**, not PASS.
No Release configure/build, new performance native run, GPU simulation or new milestone was started. The actual local CMakePresets.json is unchanged.
This final decision supersedes older NOT_ACCEPTED / PERFORMANCE_GATE_PENDING, NOT_STARTED and active-coordination wording retained below as history.
Original thresholds, failed attempts and experiment/physical-input/art/platform/allocator limitations remain in the existing evidence.
See [final outcome](m5-outcome.md) and [user-release receipt](F:/AiluEngine/TestArtifacts/VFX/M5-20261209-performance-prepare-01/user-release-decision.json). The plan is archived under `Doc/exec-plans/completed/AiluEngine_VFX_ExecPlan`.
Do not automatically resume skipped tests or infer authorization for optimized builds. No commit/push/merge.

## Purpose / Scope / Non-goals

Deliver the full original [M5 gate](m5-composition-acceptance.md) in independently reviewable batches. This file controls sequencing, not scope reduction.
CPU simulation only; no VFX Graph, modeler, shared Material mutation or recursive child stepping.

## Architecture Constraints / Baseline

Confirmed 2026-12-07: branch `codex/vfx-m4`, HEAD `c8fcde32b8116a4b1dc1b70ee9de954b07d67875`; M4 is dirty work above HEAD.
Baseline hashes/backups and status: `F:/AiluEngine/TestArtifacts/VFX/M5-20261207-mesh-01/baseline*`.
Git status/diff use `-c diff.ignoreSubmodules=all`: shared Ext junction submodule metadata cannot resolve in this checkout; no Ext edits.
No Editor/Player/cmake/MSBuild/cl process was present at preflight. Cache source is this checkout; Debug output remains M4's isolated build/artifact roots.
M5 logs/images/fixtures use a new M5 artifact directory. CMakePresets.json is local isolation configuration, never task delivery.

## Capability inventory at B1 baseline / Relevant Files

- `VfxInstance` owns emitter clocks/particles; render extraction copies one emitter packet with multiple outputs. Views consume immutable snapshots, never step.
- `Mesh` supplies asset GUID, submeshes, CPU AABBs, versioned VB/IB. `CommandBuffer::DrawMesh` supports indexed instancing and captures native geometry versions.
- `VfxSystem::ResolveRendererResources` runs on owner thread; extend renderer-aligned pinned snapshots. Render worker must not load GUIDs.
- Dependencies have three owners: VfxAuthoring publication, VfxAssetHandler document Header, BuildAssetGraph independent body decode. Add every resource to all three.
- No Trail/Ribbon implementation exists. Dynamic VB/IB and `Gizmo::AcquireGeometryBuffers` demonstrate fenced frame slots plus independent same-frame View geometry.
- Lua uses ScriptSpriteRenderer/ScriptEntity and AiluHeadTool. No VFX handle/factory/GetVfx/AddComponentByName path exists. Use weak Scene lifetime guards.
- ScriptAssetValue, ScriptSystem core factory and ScriptDeclarations must agree if adding VFX factory/dependencies. Prefab Spawn can own one-shot entities.
- VfxComponent serialization/Prefab/clone already separate persistent config from live state. Typed runtime overrides can remain ephemeral initially.
- Preview resources/advance remain in UIRenderer frontend upload. Business Update only queues requests. GUI edits use canonical draft + VfxAuthoring commands.

## Target Outcome / Milestones

| Batch | Implementation and independent acceptance |
|---|---|
| B1 Mesh (accepted) | codec/schema + type/dependencies + pinned Mesh + unlit instanced outputs + GUI/Agent; old asset defaults, two outputs one simulation, multi-View and GPU pixels/resources |
| B2 finite Trail (accepted) | emitter trajectory ring sampled at simulation time; copied centerline, stable per-View facing and dynamic geometry; pause/drain/clear/teleport/budget and motion Preview |
| B3 typed parameters + Lua (accepted) | resolved typed slots and step-boundary overrides; GUI/Agent/Preview; normal script codegen, safe target lifetime, one-shot repeated gameplay and release |
| B4 child events | on-demand ordered next-step events; child owner, depth/count/event budgets, cycle checks and dependencies; stop/drain/clear/Scene destruction |
| B5 final acceptance | T1–T7, independent T2/T4/T5 A/B, CPU stress/multi-View/release/Player/dependencies and future GPU note; full M5 checklist remains authoritative |

## Current Milestone / Progress

M5 IN_PROGRESS, B1 PASS_FUNCTIONAL; see [B1 implementation/validation](m5-b1-mesh.md). B2 PASS_FUNCTIONAL; see [B2 implementation/validation](m5-b2-trail.md). B3 PASS_FUNCTIONAL; B4 PASS_FUNCTIONAL (scoped); B5 NOT_STARTED. Full M5 is not accepted.

## Decision Log

- B1 Mesh uses explicit submesh default 0 and explicit VFX material contract, never inherited mesh materials. No opaque/lit/shadow/GBuffer/RT integration.
- Size (x,y) maps to mesh local (x,y,x), then mesh_scale. Particle Z spin precedes fixed XYZ Euler, then world/velocity alignment (+Y forward); zero velocity uses world axes.
- Mesh GUID is required for Mesh. Nonmesh outputs reject nondefault Mesh fields rather than silently ignoring configuration.
- Existing shader gains separate mesh passes; billboard procedural vertex contract stays unchanged. Private Material instances carry per-draw constants.

## Surprises & Discoveries / Blockers

No functional baseline blocker. Debug-only build policy leaves M5 Release/Development performance gate unverified; Debug cannot satisfy it.

## Validation

B1 passed the separately scoped build/CPU/GPU/GUI/Agent/Preview/lifetime gates in m5-b1-mesh.md. Do not repeat unaffected M1–M4 suites.

## Known Follow-ups / Outcomes

Full M5 gates retained. No GPU backend or performance/artistic/platform claim. M4 retracted visual-loss diagnosis stays retracted.

## Next Step / Resume Protocol

Read README/progress/current M5 plus this current batch. Inspect actual diff before resuming. B1/B2/B3 accepted within their reports; begin B4 child events with explicit parent ownership, budgets, stable next-step dispatch and dependency/cycle validation.
Update this file/progress with commands, failures and artifacts after each batch. No commit/push/merge.

## B2 implementation contract (2026-12-07)

One finite mode: world-space emitter trajectory. Per-output fixed-capacity ring belongs to VfxInstance; fixed-step sampling, no render-frame sampling.
Trail settings: point_lifetime, min_distance, sample_interval, max_points(2..1024), width, width_over_length, color_over_age,
uv_distance (world units per repeat), teleport_distance; explicit space=world and uv_mode=distance. Local/per-particle variants are unsupported.
Sample only changed position after both time/distance thresholds; Pause freezes, StopEmitting stops new points and drains, StopClear clears;
Teleport inserts a segment break. Width curve follows normalized retained length, color follows normalized point age; UV uses cumulative distance.
Total reserved trail points are bounded in codec/instance/Scene, reported separately from particle payload. No allocation per point/step.
Snapshot copies centerline values; per-View camera-facing triangle geometry uses stable tangent/reference fallback, dynamic VB/IB and pinned versions.
Shared Authoring/schema feeds GUI/Agent. Preview gains explicit bounded linear emitter motion evaluated at simulation ticks (not render frames).
Acceptance: codec/old assets/budgets, deterministic sampling/ring/drain/pause/teleport, geometry degeneracies/UV/winding, real multi-View/GPU,
GUI/Agent/motion Preview parity and clear/release. B1 remains accepted; B2 or M5 is not passed until actual evidence exists.

B3 implementation/validation: [typed parameters / Lua](m5-b3-parameters-lua.md). Full M5 is not accepted.

B5 reproducibility note: simulation RNG also derives from emitter GUIDs. Controlled A/B must freeze/record those IDs as well as effect seed/camera/time; a seed alone does not prove identical stochastic inputs.

B4 current contract/validation: [child events](m5-b4-child-events.md). Inventory above describes the pre-B1 baseline; accepted B2/B3 now provide Trail and Lua.

Current B4: final owner build05/CPU passed; Dark functional/native revision+child Mesh passed. Light/offscreen/image review/diff receipts remain. See m5-b4-child-events.md.

## Final B4 outcome (2026-12-07; supersedes pending states above)

B4 PASS_FUNCTIONAL within the recorded candidate/evidence limits. build09 exit0; offscreen03 functional/pixels PASS and automatic exit0.
Final aggregation: M5-20261207-children-01/acceptance.json; binary provenance: final-binary-evidence.json/.md.
Final task patch: review/b4-from-b3-final.patch/.json; read-only reverse-check-final.json exit0, zero deletions, local preset unchanged/excluded.
All owned Editors exited. The ordered external window was RELEASED. B5 NOT_STARTED; full M5 IN_PROGRESS_NOT_ACCEPTED.
Next: original T1–T7, controlled T2/T4/T5 A/B, stress/multi-View/release/Player and future GPU note.
Logs retain an optional missing Blender plugin error and framework Type allocation warnings; no whole-process leak-free claim.
No physical-input/art/performance/platform/Player/M5 acceptance follows from B4. No commit/push/merge.

B5 IN_PROGRESS_PREPARATION: [final acceptance](m5-b5-final-acceptance.md). T1–T7, controlled A/B and integrated final gates are pending.
