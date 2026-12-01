# Progress — Free Range & GPU Physical Memory Allocator

## Current Milestone

**M4 — RHI Integration & Lifetime / NOT STARTED**. M3 gate is PASS; next work is production lifetime/activation integration after reading m4-rhi-integration-lifetime.md.

- Branch/worktree: `codex/gpu-memory-allocator`, `F:/AiluEngine/Worktrees/gpu-memory-allocator`.
- Source baseline master: `17ace692`; M2 checkpoint: `6bf0ceee`. M3 checkpoint is saved with this milestone; exact hash is indexed in current M3/acceptance.json after commit.
- Current evidence: `F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261201-resume/`; authoritative M3 index/report: `M3/acceptance.json`, m3-validation-report.md.
- All remaining work stays Debug only (D017). Private CMakePresets.json MUST NOT be committed.
- Original master dirty changes remain separate. Restored worktree pins all eight submodules and uses existing SDKs as input.

## Progress

| Milestone | Status | Checkpoint/evidence |
|---|---|---|
| M0 | PASS | `cd0100800ec696b87422d97fa0ec6652a596616c`; m0-validation-report.md; previous host |
| M1 | PASS | `0ea24ffd4ff184350a1a0ffdec17998783f7f625`; m1-validation-report.md |
| M2 | PASS | `6bf0ceee2d5c2dac47656ead34c4c05a1ce7bd28`; m2-validation-report.md; current-host Upload Page regression also PASS |
| M3 | PASS | m3-validation-report.md + current M3/acceptance.json; native normal/GBV and independent oracles |
| M4 | NOT STARTED | Production factories/queue remain unchanged/Committed |
| M5 | NOT STARTED | No telemetry integration, stress A/B or final production gate yet |

## Decision Log

| ID | Decision |
|---|---|
| D001–D004 | Reuse Page dual-index ranges in API-independent FreeRangeAllocator; separate ownership/fence; no Buddy/TLSF/D3D12MA; future allocator owner is D3DContext, public RHI API unchanged |
| D005–D008 | Conservative Tier1-compatible classes; ordinary GPU-only Buffer/non-RTDS Texture first production scope; production RTDS/MSAA/AS/interop excluded; notifier+actual fence+simple-model activation; DescriptorPage/RG aliasing/residency are follow-ups |
| D009 | Production integration must have committed control switch; default placed policy waits for M5 validation |
| D010–D014 | Isolated source baseline excludes coordinator dirty changes; M0 probes opt-in after measurement; hidden numerical/image lane refrozen; normal Application Finalize owns cleanup; old v1 manual-drain crash is not accepted or a proven production fix |
| D015 | Batch stage edits, minimal relevant checks, avoid unaffected rebuild/rerun |
| D017 | Explicit user instruction: Debug only for remainder. Historical M0/M1 optimized results stay historical; M5 uses same-version/same-Debug committed/placed A/B with limits stated |
| D018 | Restore branch from saved M2 checkpoint into current F: worktree; M2 pending-checkpoint text was stale |
| D019 | Budget is advisory growth hint, never reservation-available bytes. Existing ranges first; pressure trims then one explicit committed native attempt; native HRESULT decides failure |
| D020 | Stop/join creators before allocator destruction/ShutdownAfterQueueStopped; queue/native lifetime is owner's precondition. Callback owns Inbox only, no Heap/Context/native |
| D021 | M3 byte-centered RT clear input replaces a half-LSB input; preserve exact expected bytes/global thresholds. Independent committed/placed native control and spec confirm original127 result is valid |

## Surprises & Discoveries

- M0 reproduced exact-fit zero node, u16 release truncation, fragmented-page selection and >2MiB request policy defects. M1/M2 resolved their scoped paths; original source/policy evidence remains historical.
- CB root VA needs slice-specific recording/submission leases; parent COM alone cannot prevent slice overwrite. M2 immutable shared token plus manager weak records now reuse command completion/cancellation.
- Native allocation lifetime must follow exact native versions, including raw COM and replacements; state tracker registration alone cannot cover every first-use seam. M4 must cover raw retain/UAV/native callbacks and all production factory callers.
- UINT64_MAX is device removal, not GPU completion. Execute-before-failed-Signal must fail-stop instead of recycling from stale fences.
- Current host GTX1050 is **HeapTier1**, LUID0xD487, UMA=false; real Tier1 normal/GBV evidence is now available. Previous RTX5070 results are not current-host timing evidence.
- RT clear0.5 is an ambiguous exact-byte oracle: committed and placed both return green127 here. Byte-centered input gives exact64/128/191/255; full failed and independent-control evidence is retained.
- Two rejected native cohorts exposed fixture oracle/count/pointer defects, now corrected. Accepted native-normal-03 and native-gbv-01 have complete teardown evidence and matching binary pair; do not reuse failed cohorts.

## Validation

| Layer | Actual result |
|---|---|
| Historical M0 | Source/lifetime matrices, CPU RED, native baseline, hidden frame/probe/inventory; see baseline.md/m0-validation-report.md. Raw20261130-01 artifacts absent on current host |
| Historical M1/M2 | Stage PASS checkpoints above; original release evidence stays historical, no new Release work |
| Current Debug build | Engine and final RhiValidation PASS, build-debug-retry4.log/result; initial test linkage error and all diagnostic/redundant build logs retained/excluded as documented |
| Current range CPU | PASS:200000 random operations,21018621 checks,11 split/6 Free OOM sites |
| M3 normal +GBV | Each PASS:3065 checks,39120 independently recomputed values,74 live rows/3 classes, full Trim0, complete polling through teardown/errors0/exit0 |
| Current Upload Page | PASS:2669 checks,7 cases,384 exact GPU words,6144 logical slices, actual86<87<88 fence order and normal shutdown weak expiration |
| Native RT control | PASS:4 independent committed/placed cases×16 pixels, correct centered bytes,0 messages/errors/corruption |
| Analyzer CPU rejection | PASS:9 rejected corrupted/incomplete/overlap/GBV-mismatch cases; these are not extra GPU/performance runs |
| Production placed/visual/performance | NOT RUN; M4/M5 remain. No production Factory/Queue/RG/Descriptor integration changed |

## Blockers

No M3 blocker remains. No M4 implementation has started. Old M0 v1 stack-overflow cohort stays INVALID with unproven root cause; it is not a current-stage acceptance result.
A control-step mistakenly invoked a redundant full build in the isolated task build directory; invocation interrupted, completion unknown, no build process remains. Its log is excluded; accepted cohorts use final controlled build with stable pre/post hashes.

## Next Step

1. Confirm M3 checkpoint and private-preset-only dirty state. Do not rebuild or rerun accepted M3 lanes without a relevant change/failure.
2. Read README.md +this progress +only m4-rhi-integration-lifetime.md, then owning Context/Queue/Factory/native retention sources.
3. M4 must first prove exact native lifetime and activation across every seam, including raw COM/UAV/native callbacks and submission failure; only then migrate eligible production Buffer/Texture paths.
4. Keep committed control/default rule D009, RTDS/MSAA/AS/interop exclusions, Debug-only validation and F: artifacts. No M5 early work.

## Known Follow-ups

- Production RTDS/MSAA/AS/interop, descriptor allocator reuse, RG transient aliasing/defrag/residency/Vulkan remain excluded.
- M4 production ownership/activation and M5 diagnostics/fragmentation/budget/stress/A-B are unimplemented. No current performance or actual residency claim.
- M5 must collect fresh same-host/same-version Debug committed/placed data; old RTX5070 timing cannot be compared as a GTX1050 optimization result.
- Injected fail-stop is verified; physical device removal and recovery after timeout are not claimed. Failed cleanup cohorts never count as PASS.

## Outcomes

M0–M2 are saved PASS checkpoints. M2 native slice safety is additionally verified on current hardware.
M3 delivers standalone DEFAULT physical Heap allocation, shared pure ranges, explicit policy/reasons, immutable IDs, notifier/fence retirement, retry/fail-stop handling and bounded/full trim.
Real physical HeapTier1 normal/GBV fixtures and independent numeric/range analyzers pass. Production resources continue using the original committed factories.
Exact ownership/failure/lock rules and every accepted/rejected artifact are in m3-validation-report.md and current M3/acceptance.json.

## Resume Protocol

Read README.md +this file and only the current/next named milestone. Inspect git status, checkpoint, actual host and task processes before new work.
Use this F: worktree, its isolated Debug outputs and fresh F: artifact directories; keep private presets out of commits. Original master dirty code is outside this task.
Do not reread all older milestone files or repeat accepted unaffected checks. Preserve measured/expected/unsupported distinctions and progress hard gates sequentially.
Pre-consolidation chronology is preserved in current M3/progress-before-m3-consolidation.md; original M0 chronology was recorded at historical M0/progress-before-m0-consolidation.md.
