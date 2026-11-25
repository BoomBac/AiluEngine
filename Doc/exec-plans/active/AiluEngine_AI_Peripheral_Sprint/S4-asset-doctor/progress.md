# S4 · Progress

## Purpose / Scope

Read-only Asset Doctor. The task README owns scope/allowlist; this file is the implementation resume record. Standalone M0–M3 gates are PASS. Cross-task/production integration is NOT_RUN.

## Non-goals / Architecture Constraints

No asset repair/deletion/cache cleanup; no core/shared/CMake/producer contract change. Explicit project/engine inputs. M0–M3 omitted the then-optional panel; new D010 explicitly adds a native panel in M4/M5. Task documents stay in their agreed active allowlist pending maintainer integration bookkeeping.

## Baseline

- Common SHA: `7d079cd1cc8000bdf677fcb07db1a1477c5ef8a8`.
- Branch: `codex/ai-peripheral/ai-peripheral-dev-20261125/s4`.
- Worktree: `F:\AiluEngine\Parallel\ai-peripheral-dev-20261125\worktrees\s4`.
- Suite: `F:\AiluEngine\Parallel\ai-peripheral-dev-20261125`; build `build\s4`; binaries `artifacts\s4`.
- Evidence root: `F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\ai-peripheral-dev-20261125\s4`.
- Initial dirty files were exclusively tool-managed CMakePresets bridge / CMakeUserPresets. No baseline S4 tests existed. No uncommitted coordinator source was copied.

## Target Outcome / Relevant Files

`Tools/AssetDoctor/asset_doctor.py`, tool README, `Test/AssetDoctor/`, this task's maintainer-guide/integration-request/feature-requests. Python standard library only.

## Current Milestone

M4 — native Dock implementation PASS (compile/model gate); M5 native acceptance is next. User explicitly requested the formerly optional panel after standalone delivery; S2 GPU preview was cancelled and is out of scope.

M0–M3 standalone PASS, including report-boundary fix (18/18 regression); native extension M5 still pending; no automatic merge/push or cross-task integration.

## Milestones / Progress

| M | Gate | Commit | Evidence relative to evidence root |
|---|---|---|---|
| M0 | PASS | `bd5f2d13` | `reports/m0-20261125-01` |
| M1 | PASS | `5991ac39` | `reports/m1-20261125-02`; `reports/producer-20261125-02` / `-03` |
| M2 | PASS | `d5a5b7f7` | `reports/m2-20261125-02` |
| M3 | PASS | `987d0be4` plus independent report-boundary fix commit | `reports/m3-20261125-03`; `reports/producer-20261125-04` |

| M4 | PASS | this native-panel milestone commit | `../s4-panel-followup/m4-build-04`, `m4-model-03`, `m4-cli-01` |
| M5 | NOT_STARTED | — | native paired-theme acceptance pending |

## Decision Log

| ID | Date | Decision | Reason / Approval |
|---|---|---|---|
| D001 | 2026-11-25 | Standard-library Python reader | No Engine linkage/shared registration needed for offline functionality. |
| D002 | 2026-11-25 | Preserve opaque GUIDs/embedded identity strings | Guid.cpp permits nonempty strings; UUID-only filters reject valid embedded materials. |
| D003 | 2026-11-25 | C++ build N/A for Python-only milestone changes | Protocol section 5 permits this; actual new-baseline producer Engine build is separately verified, never substituted by old evidence. |
| D004 | 2026-11-25 | Outside-closure candidates always safe_to_delete=false | Graph v1 omits project identity, roots and complete dynamic closure. |
| D005 | 2026-11-25 | Cloud tags allowed; aliases/ancestors rejected | Same tag mask as existing environment tool; real junction checks preserved. |
| D006 | 2026-11-25 | Physical identity counted once globally; hardlinks have no exclusive bytes | st_dev/st_ino/st_nlink measured directly; no guessed per-asset ownership. |
| D007 | 2026-11-25 | Orphan cache and per-asset exclusivity remain unavailable | Existing DDC exports no authoritative live-key/ownership index. |
| D008 | 2026-11-25 | Deliver offline CLI; omit optional panel | M3 Scope explicitly marks the panel optional; no unregistered/fake UI or runtime thread coupling introduced. |

| D009 | 2026-11-25 | Reports require a fresh directory, lstat slots and non-following exclusive file creation | Coordination review found dangling-symlink input writes. Windows Python open('x') alone followed a dangling link in a real fixture, requiring CREATE_NEW + OPEN_REPARSE_POINT at this narrow write boundary. |

| D010 | 2026-11-25 | Implement real Asset Doctor Dock panel in M4/M5 | New user request supersedes D008 optional-panel omission. Reuse existing task/progress/CLI. Coordinator approved exact temporary menu patch for validation, never commit shared file. |

| D011 | 2026-11-25 | Bounded report parse uses existing JobSystem; UI only polls immutable snapshot and virtualized table rows | Worker captures state/path values, never this/UI/ECS/ResourceMgr. Dropping a future discards the result; it does not terminate the bounded reader. Global JobSystem destructor Wait() drains before joining workers. |
| D012 | 2026-11-25 | Navigation requires local existing file under verified project/engine roots | Imported report evidence is untrusted; URLs, UNC and foreign paths are never passed to shell. Project identity uses filesystem equivalent, including Windows drive/segment case variants. |

## Surprises & Discoveries

- Build graph v1 has no roots/project identity; report selection is explicit and provenance coverage is partial.
- Existing CPU producer uses legacy document suffixes (.almap/.almat/.almesh etc.); scanner includes AssetDB-registered documents regardless of suffix.
- First producer Invoke failed -1073741515 (missing DLL search paths). S4 runner now supplies only own binary/PIX directories, read-only SDK snapshot and System32. No shared script changed.
- Tee-Object could not capture wrapper native children inheriting OS handles. Initial full build stdout remained only in the tool transcript. Actual incremental Configure/Build were repeated with redirected outer-process handles; logs and exit-code JSON really exist in producer-20261125-02.
- First M3 subprocess run found redirected Windows stdout encoding corrupting Unicode. Explicit UTF-8 fixed the implementation; original failure remains in m3-20261125-01.
- A junction created by initial M0 validation initially remained in evidence and blocked the next environment Check. Only that verified test-created junction was removed without touching its target; fixtures now clean junctions in finally blocks. Subsequent Check PASS.

- Report-boundary review reproduced a real input-side write through a dangling output-slot symlink. The first attempted fix using open('x') failed the after-mkdir injection fixture: `report-boundary-20261125-01/failure-target-proof.json` records the actual created 890-byte target and SHA256, confirming insertion happened rather than a path-comparison mistake. Failure logs and target remain as evidence. Final implementation uses fresh output directory creation, lstat slot refusal and Windows CREATE_NEW + OPEN_REPARSE_POINT. No input cleanup/deletion occurs.

- New reflected headers require normal AHT generation before the first CMake configure because the source-tree generated files are enumerated. Wrapper Invoke ran the existing own-worktree AHT; no generated code was hand-edited. AHT misread one-line namespace forward declarations, causing a recorded compile failure; source headers now use the existing multiline namespace form and generated type is Ailu::Editor::AssetDoctorWindow.
- Existing EditorTaskServiceSmoke initially crashed with AV -1073741819 because the audited runner omitted the existing official WindowsPowerShell/v1.0 directory needed by its explicit PowerShell case. Adding only that system directory made the same binary/oracle PASS. The -01 failure remains; this is a runner precondition correction, not an owner baseline failure. Actual panel child start/cancel/close/switch remains mandatory in M5. Existing EditorProgressSmoke passed.

## Validation

All dated 2026-11-25; commands are launched from this Worktree through the environment Check/Configure/Build/Invoke entry points. Acceptance runner receives explicit existing Python and a fresh evidence directory. Full commands are in maintainer-guide and task scripts; no external downloads/install.

| M | Command / oracle | Result | Evidence relative to evidence root |
|---|---|---|---|
| M0 | Suite Check; 5 fixed unittest fixtures via Invoke Cpu | PASS 5/5 | `reports/m0-20261125-01/acceptance.log`, `result.json` |
| M1 | Fixed typed graph, 1500-node cycle, ancestor junction, malformed metadata, cloud and local-identity tests | PASS 11/11 | `reports/m1-20261125-02/acceptance.log` |
| M1 | Suite Configure + build-debug targets AiluBuild/BuildAssetGraphSmoke | PASS; Engine linked | `reports/producer-20261125-02/{Configure,Build}.{stdout,stderr}.log`, exit-code JSON |
| M1 | Fresh own-worktree BuildAssetGraphSmoke CPU producer | PASS | `reports/producer-20261125-03/smoke.{stdout,stderr}.log`, `smoke.result.json` |
| M1 | Field-for-field adapter vs actual graph | PASS: 21 nodes, 15 references, 2 producer diagnostics, hash d437482ab28afe1f | `reports/producer-20261125-03/adapter-result.json` |
| M2 | Fixed byte totals, real hardlinks, missing cache/index, SHA256 read-only, deterministic JSON/HTML | PASS 13/13 | `reports/m2-20261125-02/acceptance.log` |
| M3 | CLI list/scan/graph/report in subprocesses; Unicode, no-project, explicit project switch, error exits, KeyboardInterrupt seam, HTML escaping, prior regressions | PASS 15/15 | `reports/m3-20261125-03/acceptance.log`, `result.json` |
| M3 | Portable own-task producer runner + final adapter recheck | PASS; same 21 nodes/15 refs/hash | `reports/producer-20261125-04/smoke.result.json`, `adapter-result.json` |
| M3 | Final Suite Check s4 | PASS | coordinator/tool transcript |
| M3 fix | Real dangling JSON/HTML links, asserted after-mkdir insertion, independent exclusive OS creator, handle/fd failure cleanup and original 15 regressions | PASS 18/18, no skipped tests | `reports/report-boundary-20261125-03/acceptance.log`, `result.json` |
| M0/M2/M3 | Engine compile for pure Python/HTML changes | N/A | D003; actual producer build is separately recorded above |
| M3 | Panel native input/theme/project-switch/window-close | N/A: optional panel absent | D008; CLI project switching tested independently |

Permission-error classification and KeyboardInterrupt cancellation are injected at their seams, not claimed as native OS UI operations. Junction rejection/hardlinks and CLI subprocesses are real. Actual source directory hashes remain unchanged in fixed read-only fixtures. No GPU device is started.

| M4 | Suite build-debug Editor + existing owner smoke targets | PASS compile/link, generated reflected type validated | `../s4-panel-followup/m4-build-04/Build.{stdout,stderr}.log`, `Build.result.json` |
| M4 | Production C++ immutable report model | PASS 14/14: malformed/missing/foreign reports, case variants, healthy nodes, typed cycle edges, safe navigation | `../s4-panel-followup/m4-model-03/model.log`, `result.json` |
| M4 | Existing offline CLI regressions | PASS 18/18 | `../s4-panel-followup/m4-cli-01/acceptance.log` |
| M4 | Existing EditorProgressSmoke | PASS state/concurrency/lifetime | `../s4-panel-followup/m4-progress-service-01/smoke.result.json` |
| M4 | Existing EditorTaskServiceSmoke, unchanged binary/oracle | PASS after audited runner includes official Windows PowerShell; -01 AV retained | `../s4-panel-followup/m4-task-service-02/smoke.result.json`, `smoke.stdout.log` |

## Blockers

No M4 blocker. The initial task-smoke runner PATH omission is corrected with unchanged binary/oracle; M5 actual panel process/lifetime acceptance remains pending. Full ALL/Editor/Player compilation, GPU/visual/native UI, real MCP, Cook/package execution and cross-task integration were not performed by S4 and are not claimed.

## Known Follow-ups

Nonblocking producer export gaps are in feature-requests.md. Optional future registration is in integration-request.md; no shared patch is needed for current CLI. Authoritative cache orphan/project provenance data remain unavailable. No candidate is safe-to-delete. Post-review report-boundary fix is a separate commit; Python-only change, no new C++ build needed.

## Next Step

M4 commit then proceed to M5 real Editor/panel acceptance under the Desktop lease. Coordinator drives native CUA input; this agent owns process/fixture/RPC evidence. No shared line is committed. Do not merge/push or start another Sprint task. Resume only from actual task branch and manifests.

## Outcomes

Complete standalone CLI and Python API: deterministic inventory, source-located health diagnostics, typed dependency/reverse indexes and reproducible chains/cycles, conservative unused candidates, hardlink-aware disk totals and deterministic standalone JSON/HTML with file links. No new dependency/core/shared source changes. Maintainer-guide covers API, ownership, lifecycle, threading, data flow, dependencies, failures, removal and validation.

## Resume Protocol

Read task README, this file, protocol and relevant source. Use Suite tasks/s4.json and START-HERE.md for actual paths. Keep managed CMake bridge, user presets, generated outputs and evidence out of commits. Independent PASS and production integration NOT_RUN remain separate.
