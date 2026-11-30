# Progress — Free Range & GPU Physical Memory Allocator

## Current Milestone

**M2 — Legacy Upload Page Migration / PASS; checkpoint pending**. Save explicit checkpoint before M3.

- Source baseline: local master `17ace692e590b3c982005f475f66cbe7621e4f8e`.
- Worktree: `C:/Users/BoomBac/.codex/worktrees/gpu-memory-allocator/AiluEngine`; branch `codex/gpu-memory-allocator`.
- Evidence: `F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261130-01/`; relative evidence paths below start at its `M0/`.
- Coordinator dirty code was excluded; all eight submodules use pinned revisions. Private `CMakePresets.json` / `CMakeUserPresets.json` MUST NOT be committed.

## Progress

| Milestone | Status | Evidence / remaining |
|---|---|---|
| M0 | PASS | `cd0100800ec696b87422d97fa0ec6652a596616c`; m0-validation-report.md +external evidence |
| M1 | PASS | `0ea24ffd4ff184350a1a0ffdec17998783f7f625`; m1-validation-report.md |
| M2 | PASS | m2-validation-report.md; M2/acceptance.json:7 native processes, normal+GBV384-word independent oracle each, source/lifecycle/rollback checks |
| M3 | NOT STARTED | — |
| M4 | NOT STARTED | — |
| M5 | NOT STARTED | — |

## Decision Log

| ID | 日期 | 决策 | 原因 |
|---|---|---|---|
| D001 | 2026-11-30 | 从 DX12 Page 提取 API-independent FreeRangeAllocator | 复用已有双索引算法，不重写 |
| D002 | 2026-11-30 | 算法与 owner/fence 分离；复用原有队列生命周期 | 避免双重同步系统 |
| D003 | 2026-11-30 | 第一版自研 Free List，不用 Buddy/TLSF/D3D12MA | 实现简单且可测试 |
| D004 | 2026-11-30 | 新 allocator 由 D3DContext 持有，公开 RHI API 不变 | 保持 backend 边界 |
| D005 | 2026-11-30 | 采用 Tier 1 兼容 Heap Class；普通 GPU-only Buffer/非 RTDS Texture 首批接入 | 减少硬件/初始化差异 |
| D006 | 2026-11-30 | RTDS Native fixture 必做；生产 RTDS/MSAA/AS/Interop 保持 Committed | 避免扩大为渲染 Pass 初始化重构 |
| D007 | 2026-11-30 | Native destruction event + 保守实际提交 Fence；简单模型 activation | 覆盖 raw COM 与资源区间重新使用 |
| D008 | 2026-11-30 | DescriptorPage、RG Aliasing、Residency 均作为 follow-up | 限定范围 |
| D009 | 2026-11-30 | 生产迁移须有 Committed 对照开关，默认策略在 M5 验证后启用 | 可回归、可定位、可恢复 |

| D010 | 2026-11-30 | 从本地主干17ace692建独立worktree；仅复制用户指定计划，不继承dirty源码 | 隔离并行工作与冻结真实baseline |
| D011 | 2026-11-30 | M0补齐测试collector所缺的CPU submit/create数据，不改生产分配逻辑 | 现有帧快照已有submit计数；受控创建probe提供明确scope真实样本 |
| D012 | 2026-11-30 | 创建probe在采样与golden之后opt-in运行；复用shared notifier inbox模式 | 300 native同时存活并验证销毁；异常/late callback不访问栈或裸Context |

| D013 | 2026-11-30 | Refreeze frame lane to supported hidden render.cpu.submission.1k.same,1000 visible primitives/native704x384 | Foreground app prevents valid visible Editor timing; unchanged existing hidden-mode numerical/image oracle |
| D014 | 2026-11-30 | v2 post-scene create probe releases CPU refs; sole normal Application Finalize drains natives | Remove test-injected post-loop frame/Wait protocol; old v1 stack overflow remains unexplained, never counted PASS |
| D015 | 2026-11-30 | Batch current-stage edits, minimum necessary correctness checks and one build per stage/configuration | User speed instruction; never skip hard Acceptance Criteria or repeat unaffected accepted baseline |

## Surprises & Discoveries

- Four real CPU RED reproduce exact-fit zero node, release u16 truncation, fragmented page selection and >2MiB request handling. Last two are source-checked policy models, not GPU corruption.
- CB root GPU VA has no slice-specific recording lease; M2 must protect early-record/late-submit slice identity. Wrapper/parent COM retention is insufficient.
- Raw native retain/UAV/native callbacks can bypass state tracker registration. M4 activation must cover these seams, not only RequireState.
- Device-removed UINT64_MAX is not completed Fence; new collector must reject it. Lock order/notifier restrictions are in lifetime-audit.md.
- E2e isolated user-dir/layout and runtime log scan corrected test setup. Probe v2 distinguishes native allocation validity from creation-Fence readiness snapshot.
- First inventory sidecar cohort01 had transient pipe unavailable in repeats1/2; not accepted. Bounded test-client connect retry for Win32 errors2/231 passed4 CPU mocks; fresh cohort02 complete for all3 processes, natural WM_CLOSE exit0/noERROR. No C++ rebuild required.

## Validation

| Layer | Actual evidence / status |
|---|---|
| Debug + optimized build | PASS; RhiValidation/Editor and default autoload plugins, private roots; Release /O2, profiler/Tracy/debug/PIX OFF |
| Source coverage/lifetime | creation-coverage.md + lifetime-audit.md complete; no unknown production native creation sites found |
| CPU RED | page-red-final/, four expected failures reproduced |
| Native GPU baseline | native-accepted-evidence.json + native-acceptance-summary.json:13 normal +4 fresh GBV +1 CREATE-SCENES, numeric/Fence assertions, exit0, complete error/corruption0 through teardown |
| Actual frame/probe | current-v2-baseline-measurements.json: Debug1 +Release3, each120 warmup/300 valid samples; real GPU timestamps/image/geometry oracle;300 creates/destruction callbacks and normal Finalize |
| Collector CPU checks |44 existing E2e tests and12 probe v2 acceptance/rejection/percentile cases PASS; synthetic data never performance evidence |
| Memory lane | ordinary3d-memory-inventory-v2-02 all3 PASS; memory-v2-independent-measurements.json independently validates complete row sums/backing dedup/DXGI/logs/natural exit |
| M1 | PASS; M1/acceptance.json +both configurations logs; one build per configuration, Debug Engine link PASS |
| M2 | PASS: seven final native processes, one executable/DLL pair, normal+GBV explicit GPU and shutdown oracles; all exit0/complete errors0 |
| M3–M5 | NOT RUN |

Frame lane: hidden `render.cpu.submission.1k.same`, fixed pose/1000 visible primitives, window1280x720/native704x384, seed17/serialized_main/VSyncOFF.
Memory lane: original static Baseline3D9 meshes+1 directional light, same Release binary, ready+steady/settle120, separate scope.
GPU queue elapsed includes queue/CPU gaps, not GPU busy. Inventory allocation-info/shared backing bytes are estimates, not residency; DXGI segment usage/budget is process observation.
See baseline.md and m0-validation-report.md for exact tables/commands/paths.

## Blockers

No current blocker or required Architecture Constraint/Non-goal exception. M0 checkpoint is saved; no current M1 blocker.
Old v1 probe manual-drain cohort stack overflow (0xC00000FD) had no captured fault stack and did not reproduce in18 diagnostic children. Entire old cohort INVALID; v2 all four normal processes PASS. Do not call it a proven production fix.

## Next Step

1. Final M2 diff and explicit checkpoint excluding private presets; no further M2 rebuild or native rerun required.
2. Record M2 hash and switch Current Milestone to M3; only then read m3-gpu-heap-allocator.md and owning DX12 Context/Queue/Factory sources.
3. All remaining work is Debug only per D017. M3 production factories remain Committed until independent Heap fixture gate passes. Do not start M4 early.

## Known Follow-ups

Tier1 policy will be fixture-tested on Tier2 hardware; no physical Tier1 device. Production RTDS/MSAA/AS/interop remain excluded by scope. Perpass GPU busy and actual residency not measured. Full deterministic churn definition frozen for same-version committed/placed A/B in M5, not yet implemented. Old experimental probe crash diagnosis retained in release-crash-diagnostic/.

## Outcomes

M0 PASS: production allocation strategy unchanged; complete source/native/slice audit, four CPU RED,18 native processes, Debug reference, three optimized scene/probe processes and three complete inventory/natural-exit processes. Reports preserve all failed/diagnostic evidence and precise measurement limits. M0 checkpoint `cd0100800ec696b87422d97fa0ec6652a596616c`, M1 checkpoint `0ea24ffd4ff184350a1a0ffdec17998783f7f625` saved; M2 now in progress.

## Resume Protocol

Read README.md +this file +only current milestone. Check git status, current task processes and latest evidence before launch. Never reuse original checkout/shared build binaries. Keep private presets out of commits. Stage hard gates remain sequential; independent source/test work may be parallel within current stage. All test artifacts stay on F:.

Full pre-consolidation M0 working chronology is retained at `M0/progress-before-m0-consolidation.md`; authoritative current state is above.

M1 outcome: new pure integer dual-index allocator only; no old production Page changes. Independent metadata-failure and randomized oracles pass in both configurations. Service403 interrupted the test subagent; parent completed the test and another agent independently reviewed it. Checkpoint `0ea24ffd4ff184350a1a0ffdec17998783f7f625` saved.

M2 decision: shared token is immutable and holds its native upload page; manager weak records defer pure-range Free until owner+all recording/submission leases expire. No destructor callback, new singleton or frame guess. Existing command completion is reused; empty oversized pages and excess default pages are released outside the pool mutex.

D017 (2026-11-30, explicit user instruction): remainder of the entire plan uses Debug only. This overrides original Release build/performance requirements in later milestone files; preserve actual M0/M1 Release results historically. No further Release configure/build/run. M5 must compare same-version/same-Debug committed vs placed and report that scope; no optimized-throughput claim. Pending M2 Release lane was prequeued before this instruction and is being cancelled without interrupting Debug. Numerical/GBV/lifetime/stress gates stay mandatory.

M2 first Debug RhiValidation+Editor build PASS. User-cancelled prequeued Release is CANCELLED, not a failed acceptance. Source review found constructor-unwind local native Release could occur under pool mutex; poolagent splitting metadata construction from member-owned native initialization so complete outerPage survives lock on every failure. One targeted Debug rebuild is required after this real fix, then native cohort. No M3 work.

M2 outcome (2026-12-01): PAGE01–07 PASS normal+GBV,2669 native checks per process,2048 guarded+4096 concurrent logical slices (not native-resource counts), one native page peak for guard workload, full2MiB release count,384 independent exact GPU words/process, completed86<submitted87<88, actual safe reuse, unsignaled pin until normal teardown/weak expiration. Related BUFFER-POOL39, DYNAMIC49/two gates, READBACK98, CMD-WORKER packet lifetime/failure oracles and STATE-SUBMIT-FAILURE64 words PASS. Source and current architecture updated; M2/acceptance.json and native-final/ preserve evidence. Original runner missing parent launched no native process and is excluded. Debug retry1 passed after required failure-cleanup fix; queued Release cancelled per user. No M3 implementation yet.
