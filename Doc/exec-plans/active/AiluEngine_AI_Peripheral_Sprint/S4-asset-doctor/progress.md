# S4 · Progress

## Purpose / Scope

Read-only Asset Doctor. The task README owns scope/allowlist; this file is the implementation resume record. Standalone M0–M3 gates are PASS. Cross-task/production integration is NOT_RUN.

## Non-goals / Architecture Constraints

No asset repair/deletion/cache cleanup; no core/shared/CMake/producer contract change. Explicit project/engine inputs. The M3 Editor panel is optional and not part of this CLI delivery. Task documents stay in their agreed active allowlist pending maintainer integration bookkeeping.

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

M3 PASS, including post-review report-boundary fix (18/18 regression). Independent implementation complete; no automatic merge/push or cross-task integration.

## Milestones / Progress

| M | Gate | Commit | Evidence relative to evidence root |
|---|---|---|---|
| M0 | PASS | `bd5f2d13` | `reports/m0-20261125-01` |
| M1 | PASS | `5991ac39` | `reports/m1-20261125-02`; `reports/producer-20261125-02` / `-03` |
| M2 | PASS | `d5a5b7f7` | `reports/m2-20261125-02` |
| M3 | PASS | `987d0be4` plus independent report-boundary fix commit | `reports/m3-20261125-03`; `reports/producer-20261125-04` |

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

## Surprises & Discoveries

- Build graph v1 has no roots/project identity; report selection is explicit and provenance coverage is partial.
- Existing CPU producer uses legacy document suffixes (.almap/.almat/.almesh etc.); scanner includes AssetDB-registered documents regardless of suffix.
- First producer Invoke failed -1073741515 (missing DLL search paths). S4 runner now supplies only own binary/PIX directories, read-only SDK snapshot and System32. No shared script changed.
- Tee-Object could not capture wrapper native children inheriting OS handles. Initial full build stdout remained only in the tool transcript. Actual incremental Configure/Build were repeated with redirected outer-process handles; logs and exit-code JSON really exist in producer-20261125-02.
- First M3 subprocess run found redirected Windows stdout encoding corrupting Unicode. Explicit UTF-8 fixed the implementation; original failure remains in m3-20261125-01.
- A junction created by initial M0 validation initially remained in evidence and blocked the next environment Check. Only that verified test-created junction was removed without touching its target; fixtures now clean junctions in finally blocks. Subsequent Check PASS.

- Report-boundary review reproduced a real input-side write through a dangling output-slot symlink. The first attempted fix using open('x') failed the after-mkdir injection fixture: `report-boundary-20261125-01/failure-target-proof.json` records the actual created 890-byte target and SHA256, confirming insertion happened rather than a path-comparison mistake. Failure logs and target remain as evidence. Final implementation uses fresh output directory creation, lstat slot refusal and Windows CREATE_NEW + OPEN_REPARSE_POINT. No input cleanup/deletion occurs.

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

## Blockers

None for defined standalone M0–M3 gates. Full ALL/Editor/Player compilation, GPU/visual/native UI, real MCP, Cook/package execution and cross-task integration were not performed by S4 and are not claimed.

## Known Follow-ups

Nonblocking producer export gaps are in feature-requests.md. Optional future registration is in integration-request.md; no shared patch is needed for current CLI. Authoritative cache orphan/project provenance data remain unavailable. No candidate is safe-to-delete. Post-review report-boundary fix is a separate commit; Python-only change, no new C++ build needed.

## Next Step

Coordinator reviews allowlist/commits/evidence and decides separate integration. Do not merge/push or start another Sprint task. Resume only from actual task branch and manifests.

## Outcomes

Complete standalone CLI and Python API: deterministic inventory, source-located health diagnostics, typed dependency/reverse indexes and reproducible chains/cycles, conservative unused candidates, hardlink-aware disk totals and deterministic standalone JSON/HTML with file links. No new dependency/core/shared source changes. Maintainer-guide covers API, ownership, lifecycle, threading, data flow, dependencies, failures, removal and validation.

## Resume Protocol

Read task README, this file, protocol and relevant source. Use Suite tasks/s4.json and START-HERE.md for actual paths. Keep managed CMake bridge, user presets, generated outputs and evidence out of commits. Independent PASS and production integration NOT_RUN remain separate.
