# Execution Progress — Inter-frame Render Pipeline

## Current Milestone

M1 — Frame Identity · NOT STARTED. M2–M5 locked. Source reference: 2026-12-07 `AiluEngine_Source.zip`; source code has not been changed by author of this plan.

## Progress

| Milestone | Status | Evidence / commit |
| --- | --- | --- |
| M1 | NOT STARTED | — |
| M2 | LOCKED | — |
| M3 | LOCKED | — |
| M4 | LOCKED | — |
| M5 | LOCKED | — |

Status vocabulary: NOT STARTED / IN PROGRESS / BLOCKED / FAILED / PASSED. Only PASSED unlocks next milestone. Update this table at every handoff.

## Decision Log

| ID | Decision | Reason |
| --- | --- | --- |
| D01 | Single frontend / ordered single consumer; CPU credit=2 only at M5 | Reuse streaming Pump and avoid cross-frame backend recording |
| D02 | Keep 3 frame resource slots and GPU queue unchanged | Separate CPU lead from GPU lifetime |
| D03 | Explicit Frame ID, slot epoch, terminal actual fence and CPU completion | Remove implicit global counters and next-Begin fence inference |
| D04 | Preserve ordered Prelude and prefix drain; no default frame skipping | Maintain existing async creation, immediate and post-terminal delegates |
| D05 | Keep special operations conservative and observable | Avoid broad capture/SDK/scene redesign |
| D06 | ImGui immutable draw/descriptor payload preferred; if vendor contract cannot be isolated, gate only ImGui portion and report limitation | Existing vendor backend source absent in supplied archive; cloning draw lists alone is not proof of thread safety |
| D07 | Registry normal retirement remains Main-owned, nonblocking at safe boundaries; bounded maintenance drain only if needed | Avoid destructor thread migration or new epoch GC; protect reader admission and queued owner lifetimes |
| D08 | Mode initially opt-in; no automatic default flip | User did not explicitly request default enable; decide from validated evidence |

All decisions above are design choices, not implemented facts. Record changes with rationale, alternatives and impact.

## Surprises & Discoveries

- Terminal executes a real queue submit *inside* `D3DContext::PresentImpl` / `EndFrameImpl` while Worker also has an outer boundary Execute call. Need actual terminal callback fence, not global next-Begin sampling.
- `Application::EndFrame` invokes `_after_update_delegate` after terminal enqueue and before Seal. Its legal resource-only commands belong to next Prelude, not current frame; this is a deadlock risk if a global group credit prevents Seal.
- `RenderTexturePool` currently uses `_pending_fence` and `GetFrameCount`/global fence inference; there is also a separate RG resource pool with pending free lists. Both require lifecycle decisions.
- `ReadScope` currently throws if mutation gate is set; simply making `RetireAndCollect` a nonthrowing try is insufficient if new readers can arrive during mutation.
- ImGui draw data, descriptor recording, backend context, platform-window state have separate lifetimes. Multi-thread secondary platform windows already disabled; third-party implementation not included in archive.
- `Application::GetFrameCount` is a separate logic count (not DX12 backend frame count); offscreen EndFrame also advances backend count. Frame zero is legal.

## Validation

No build/run/benchmark performed for the plan itself. Before M1 record baseline:

| Item | Command/config/scene | Result/artifact |
| --- | --- | --- |
| git revision & build | TBD | TBD |
| single-thread / streaming capacity 1 | TBD | TBD |
| editor / player / offscreen / UI-only smoke | TBD | TBD |
| CPU-heavy benchmark + Tracy | TBD | TBD |
| GPU-heavy benchmark + memory | TBD | TBD |
| DX12 debug layer / native validation | TBD | TBD |

Per milestone append date, command, environment (GPU/driver, build type, graphics jobs, vsync), result, log/capture path, known limitations. Failed tests stay visible; do not overwrite history. If test automation requires unavailable executable/assets/SDK, record blocker.

## Blockers

- No active implementation blocker yet. Archive is static source snapshot; actual build system, runtime assets, vendor ImGui implementation and execution environment need verification in implementation checkout.
- Do not infer runtime correctness from static review or from absence of observed errors in this session.

## Next Step

Read M1. Inspect working tree and find existing build/test entry points; collect baseline at capacity=1; inventory all `GetFrameCount` callers, classify by domain before replacing. Stop if baseline cannot be established.

## Known Follow-ups

See README. Record out-of-scope findings here with file/symbol, risk, reason deferred; no speculative helper frameworks.

## Outcomes

Pending. Final entry must include actual overlap trace, CPU/GPU timings, peak memory, mode support, special-path fallback frequency, known regression/limitations, and recommended default mode. No performance targets are claimed measured yet.

## Resume Protocol

Read README, this file, current milestone. Restore latest evidence and inspect git diff; resume from last recorded incomplete step. Update this file before compaction, and only proceed after current milestone passes every gate.
