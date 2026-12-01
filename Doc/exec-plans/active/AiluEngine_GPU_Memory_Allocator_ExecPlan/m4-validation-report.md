# M4 — Production integration and lifetime validation

## Status

PASS_WITH_CAPABILITY_EXCLUSIONS for M4 ordinary production/lifetime scope. LIFE/ACT normal+GBV, both production normal modes, placed production GBV and the full supported regression matrix pass. Strict DXR subcases remain NOT RUN; their raw failures are retained.
All new work is Debug only under D017. Production defaults to committed-only; M5 has not started.

## Source and environment

- Branch/worktree: `codex/gpu-memory-allocator`, `F:/AiluEngine/Worktrees/gpu-memory-allocator`.
- Base checkpoint: M3 `84031a1967b2d7381e9916b6fb66c911d7748d10`; original master dirty work and private CMakePresets.json are excluded.
- Artifacts: `F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261201-resume/M4/`.
- Current GPU: GTX1050, HeapTier1, LUID0xD487, UMA=false, DXR unsupported. Native M3 fixture rechecks the actual selected adapter; system GPU inventory alone is not that proof.
- Build-debug03 passes Engine/Editor/Player/RhiValidation. Builds04–06 update only test fixtures; Engine DLL is unchanged across accepted core cohorts.

## Implementation outcome

Context owns the DEFAULT allocator before ordinary assets and destroys it after native owners/recorders/descriptors drain, while the device still lives.
Fixed startup modes select committed control versus eligible placement. Ordinary RHI and legacy GPU-only buffers, static V/I and counters, Device/legacy 2D/cube/3D
textures and ordinary RG pool creation use the production dispatchers. RTDS/MSAA/CPU upload/readback/AS remain committed with dispatcher reasons; explicit
committed staging/vendor/control paths retain their old owners and are outside dispatcher counters.

Exact native private tags and destruction notifications separate wrapper/state IDs from physical lifetime. Submitted closed lists gather touched state, raw retain
and descriptor owners only when an atomic pending activation count is nonzero. Null-to-native preludes precede the first submitted list's initial transitions;
activation commits only after successful Signal. Canceled/pre-execute work can retry. Unfenced execution and UINT64_MAX freeze recycling.
WaitIdle and legacy fence waits now reject the removal sentinel before/after their event and latch wait failures.

Ordinary RG pool textures now create their native version before pool publication using the existing synchronous creation path, without an additional GPU-idle wait.
Shared physical backing byte totals are deliberately unavailable for placed inventory entries until M5: a per-resource range must not masquerade as heap capacity.
The detailed owner/event/fence/call-site and lock audit is [native-ownership-and-activation.md](native-ownership-and-activation.md).

## Accepted core evidence

| Lane | Accepted cohort | Result |
|---|---|---|
| LIFE normal | lifetime-normal-03 | 34 assertions; 320 independent GPU words; normal Application Finalize; errors0 |
| LIFE GBV | lifetime-gbv-01 | Same oracle and finalizer; complete message evidence/errors0 |
| ACT normal | activation-normal-02 | 11 assertions, 9 activation barriers, 2624 independent payload values |
| ACT GBV | activation-gbv-01 | Same trace/order and exact word/float-bit oracles; errors0 |
| Production committed | production-committed-normal-02 | 2455 assertions,20 allocation records,0 placed production buffers/textures |
| Production placed | production-placed-normal-01 | 2544 assertions,20 records,9 placed buffers +7 placed textures; real shared heaps and disjoint ranges |
| Production placed GBV | production-placed-gbv-01 | Same2544 production +1774 shape assertions, complete native message evidence/errors0 |
| Shape per production mode | Same production cohorts | 1774 assertions; array,cube,3D and legacy CubeMap; all mip/layer/depth upload/Load/readback |

The final independent repository analyzer `Test/AnalyzeRhiGpuHeapIntegration.py` validates12848 LIFE/ACT/production values plus4902 shape values across7 core runs,
including production GBV. It reconciles allocation IDs/ranges/reasons, barrier order and all core exit/teardown reports. The committed/placed normal production pair
has one EXE SHA; all49 stage cohorts share Engine DLL SHA6FD8F34B06EF4442A9E98C160DFCE007934DF1712C3C1A37651BC355D85FB2E2. Fixture-only EXE epochs are reported.
A copied-evidence baseline and7 independent corrupted metadata/payload variants exercise analyzer rejection; all seven are rejected. These are CPU checks, not GPU/performance runs.
Authoritative final numerical report is `M4/m4-final-numeric-report.json`; the aggregate is `M4/acceptance.json`.

Internal fixture PASS JSON covers only its checks before Application Finalize. It is never sufficient alone: `result.json`, `run-summary.json`, full native logs,
binary-pair and integrity evidence determine runtime acceptance. Native debug errors0 without a correct payload or complete teardown is not PASS.

## Regression and final acceptance

COMPLETE. The serial `RunRegressionMatrix.py` covers the same20 existing cases in each startup mode: the17 cases in T4.4 plus FORMAT-LEGACY, UPLOAD-PAGE and DEVICE-INTEGRATION.
It additionally reruns standalone GPU-HEAP-NATIVE normal/GBV and production placed GBV. All43 planned rows finished:41 raw PASS and2 explicit supported-state subsets; the6 earlier core cohorts bring the unique total to49, with47 raw PASS,0 native errors and49 complete teardown reports. Both10000-resource STATE-LIFETIME runs and both UPLOAD-PAGE runs pass their existing independent analyzers. Native normal/GBV each pass3065 assertions/39120 independent values/74 simultaneous allocations/3 heap classes on actual HeapTier1. Device integration each passes460 checks/768 words,18 window cycles and36 resizes, confirming rt_supported=0 against native queries. `regression-progress.json` records each actual exit; failures stop the queue.
STATE-CORRECTNESS preserves its strict DXR gate: on this adapter it exits1 with exactly ST-AS unsupported after all21 non-DXR state cases pass. The separate m4-supported-state-analysis.json checks the complete supported case domain, physical StateBefore traces, actual no-DXR device log, final error0/teardown/integrity and stable binary evidence; it never rewrites the raw FAIL to PASS. ST-AS and the DXR sync companion remain NOT RUN. No performance, residency, whole-Editor visual equivalence, supported DXR or vendor interop execution is inferred from these checks.

## Rejected and diagnostic cohorts

- Build01: production targets built; new test headers had namespace ambiguity/missing preprocessor terminator. Corrected in fixtures.
- Build02: test direct calls devirtualized backend final methods that are not exported. Fixtures use the existing public RHI virtual facade; no production export expansion.
- lifetime-normal01/02: Windows PowerShell runner lacked Get-FileHash before GPU launch; neither is GPU evidence. Driver now uses the actual host PowerShell7.
- activation-normal01: pixel UAV u0 overlaps RTV0. Independent CPU D3DCompile control reproduces X4509 for u0 and success for u1; shader+root range changed to u1.
  Exact numeric/float-bit oracles are unchanged. The failed cohort has errors0 and complete teardown, but still fails acceptance.
- production-committed-normal01: fixture read a pre-graph fence because graph.Execute enqueues frontend packets. Added the ordinary EndFrame boundary before sampling
  the submitted fence and kept exact byte comparison. No placed production cohort ran before this committed control passed.
- regression-committed-state-lifetime01: invalid generic12 parameter; original fixture requires10000 or100000. Fresh02 cohorts use10000 in both modes and pass unchanged oracles.
- Test source review corrected native-record COM ownership, counter preactivation expectations (zero initialization already submits GPU work), and a fabricated
  FreeTexture handle for a non-pool legacy texture. These are fixture corrections, not relaxed production contracts.

## Reproduction

Use the isolated private Debug preset and fresh F: directories. Build only with `cmake --build --preset build-debug` (optional explicit targets).
`RunM4.py <committed-only|placed-enabled> <CASE> <fresh-label> [--gbv]` wraps `Test/RunRhiValidation.ps1`, preserves pre/post EXE+DLL hashes and checks final results.
The exact commands, seed17, GPU/native messages and binaries are in each cohort. `Test/AnalyzeRhiGpuHeapIntegration.py <M4_ROOT>` independently reconstructs payloads and reconciles native metadata;
its own CPU analysis does not run GPU work. Final acceptance and exact saved checkpoint are indexed in M4/acceptance.json. The source report/architecture and private-preset exclusion are included in that checkpoint; M5 remains unstarted.
