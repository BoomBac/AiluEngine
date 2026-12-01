# M3 validation report — Standalone DX12 GPU Physical Heap Allocator

Status: **M3 PASS — 2026-12-01**. Production factories/queue are unchanged and continue using Committed resources. M4 is not started.

## Source, environment and checkpoint

- Branch/worktree: `codex/gpu-memory-allocator`, `F:/AiluEngine/Worktrees/gpu-memory-allocator`.
- Source base: M2 checkpoint `6bf0ceee`; exact accepted source copies and SHA256 values: `M3/source/`, `M3/source-manifest.json`.
- Current evidence root: `F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261201-resume/`; paths below are relative to that directory.
- Windows 10 Enterprise 10.0.19045; NVIDIA GTX 1050 driver `31.0.15.5161`, actual LUID `0xD487`, **ResourceHeapTier=1**, UMA=false.
- CMake 4.2.0, VS Build Tools 18.4.1; only Debug configured/built/run. Input SDK/submodule identities are in resume-environment.json.
- Private preset/build/output directories are isolated on F:. Presets are excluded from the checkpoint. Master dirty changes were not imported.
- `M3/acceptance.json` is the aggregate index; its CheckpointCommit field is filled after the milestone checkpoint is saved. Embedded/native-run Git base remains `6bf0ceee` plus the hashed M3 source patch.

Accepted executable SHA256: `D35A7D52FEF00ABBE027E99F8F47AB7E8254336D1FC7C9181D41A731A06F708F`.
Accepted Engine DLL SHA256: `23D3BF69312832611D6F0EA8D8690801A97F9705FB0E527031F19051D3B09091`.
All three accepted Engine-native processes use this exact pair, with pre/post hashes verified. The independent RT control is a separate native program/binary.

## Implementation and ownership

`D3DGpuMemoryAllocator` is a standalone backend helper using M1 `FreeRangeAllocator`; M3 does not attach it to D3DContext or change production creation.
Final native desc/flags determine conservative Buffer/Texture/RTDS classes. DEFAULT heap properties and node masks 1/1 are fixed per device-scoped instance.
Native GetResourceAllocationInfo supplies resource size/alignment; integer bounds, power-of-two alignment and identity exhaustion are checked.
Default blocks are 64 MiB, with a configured 32 MiB inclusive dedicated threshold; disabled/MSAA paths have explicit committed reasons.
Fixtures use smaller blocks/thresholds to exercise policy without substantial GPU pressure. MSAA remains a production follow-up.

```text
create native + allocation record + preallocated notifier event
  -> exact native COM references protect legal recording/submission users
  -> final destruction publishes into an independent Inbox
  -> serialized Collect snapshots actual submitted fence
  -> valid completed fence reaches safe fence: return range, remove record/event
  -> automatic Trim keeps at most one configured empty heap/class; full Trim releases all empty heaps
```

Callback owns Inbox only: no Heap, native or Context owner, no event allocation/GPU API/GPU wait/Heap release. Lock order is Inbox then metadata; callback takes only Inbox.
Device calls and potentially final COM releases occur outside metadata locks. Blocks remain address-stable. Unpublished native references are released before range rollback.
Collector Free failures preserve event/record/range for retry; failed rollback latches failure and retains backing for explicit teardown.

Owner stops/joins creation callers before destruction. Normal teardown requires native refs released and retirement collected.
MarkSubmissionFailed and invalid UINT64_MAX fences stop creation/collection/Trim reuse. ShutdownAfterQueueStopped requires a quiescent/removed queue and all native refs released;
it verifies destruction events for remaining records before releasing heaps on the owner thread. It does not drain a queue or synchronize concurrent creators itself.

Budget is advisory growth input from existing DxgiVideoMemoryStats: try existing compatible ranges first, then saturating local budget minus current usage before growth.
Pressure trims empty blocks and selects exactly one committed native attempt; native HRESULT decides success/OOM. Large/disabled/unsupported routes are not hard-rejected by telemetry.
Reservation-available fields are observations, not budget headroom or residency. No production draw/dispatch path is modified.

## Measured validation

| Layer | Accepted result / evidence |
|---|---|
| Source/lifetime/lock audit | Parent plus independent read-only review; no new singleton or production queue/factory/RG/descriptor changes |
| Debug compile/link | PASS; build-debug-retry4-result.json, cached full Engine and final RhiValidation; earlier retries retained below |
| CPU range oracle | PASS; M3/range-cpu.json:8 fixed cases,20 randomized seeds,200000 operations,21018621 checks;11 split and6 Free metadata failure sites |
| Heap normal | PASS; M3/native-normal-03/:3065 checks, all nine HEAP cases, complete info_queue_poll evidence, ERROR/CORRUPTION0, exit0 |
| Heap GBV | PASS; M3/native-gbv-01/:same3065 checks with GBV enabled before device creation, complete teardown, errors0, exit0 |
| Independent heap oracle | Both PASS; each39120 exact values,74 simultaneous live allocation rows across3 heaps/classes, no overlap and full Trim0 |
| Upload Page regression | PASS; M3/upload-page-normal-01/:2669 checks,7 cases,384 exact compute words,2048 guarded+4096 concurrent logical slices, actual86<87<88 Fence order, reuse and shutdown weak expiration |
| Analyzer rejection checks | PASS; M3/analyzer-cpu-checks.json:9 CPU rejection cases, including corrupted actual, matching wrong exported expected, overlap, missing/duplicate pixels, teardown failure and incorrect GBV |
| Independent native RT control | PASS; M3/native-rt-control/:4 cases ×16 pixels, committed/placed comparison, fence4, complete poll after teardown,0 messages/errors/corruption |

The39120 values per heap run include initial and post-failure surviving buffer words, two texture payloads, every RT color/depth pixel, and old-guard/new-reused-range GPU readbacks.
The texture test writes both resources before reading either. The reuse test recopies the still-live guard after writing the reused sibling; metadata alone is not the oracle.
The QueueGate used-resource COM stays alive through completion. A separate never-submitted sibling is destroyed while an actual fence is blocked to test conservative retirement legally.
Concurrent allocation checks allow multiple compatible heaps, require unique IDs and non-overlap, and verify bounded default/full Trim after randomized release.
Injected submission failure/UINT64_MAX test fail-stop; no physical device removal is claimed. No performance, residency, Editor visual or production placed-resource acceptance is claimed.

## Rejected/diagnostic evidence

- Initial full build: Engine compile/link passed, RhiValidation LNK2019 on three non-exported concrete D3DContext methods. Fixture calls now use the existing GraphicsContext virtual facade.
- retry1 passed after that boundary correction; retry2 strengthened write-all/read-all texture coverage; retry3 changed the ambiguous clear input; retry4 fixed fixture retirement count/retained-pointer use and added diagnostic/shutdown guards. No unrelated source edits or repeated Release builds.
- M3/native-normal-01 is FAIL exit1, despite complete Debug error0: strict green128 expectation for clear0.5 read127.
  The [Microsoft FLOAT-to-UNORM conversion rule](https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm) (§3.2.3.6) permits0.6ULP on integer scale, making127/128 valid at127.5.
  Independent native control reproduced127 for both committed/placed. Input is now64/255,128/255,191/255,1; exact64,128,191,255 oracle and all thresholds are retained, and both native routes produce those bytes exactly.
- M3/native-normal-02 aborted exit3 before complete result/teardown due to fixture count3 where two live records remained, then a cleared wrapper pointer in guard code. Both were corrected; this cohort is excluded.
- A control-step command accidentally invoked the full project build in the isolated task build directory. The invocation was interrupted; completion unknown, no cmake/MSBuild remains.
  Its preserved non-control-engine-build-log-from-cwd-mistake.txt is excluded from acceptance. It did not use the original master checkout as source. Accepted runs occurred after the final controlled build and have matching stable pre/post binary hashes.

## Reproduction and limits

```powershell
cmake --build --preset build-debug --target RhiValidation FreeRangeAllocatorSmoke -- /m:2 /nr:false
# Use the private preset's task test directory; every native output directory must be fresh under F:/AiluEngine/TestArtifacts.
pwsh -NoProfile -File Test/RunRhiValidation.ps1 -Executable <TASK_TEST_DIR>/RhiValidation.exe -OutputDirectory <FRESH_DIR> -Case GPU-HEAP-NATIVE -Seed 17 -Iterations 1 -Warmup 0 -TimeoutSeconds 300
# Add -EnableGBV for the independent GBV process.
python Test/AnalyzeRhiGpuHeapValidation.py <FRESH_DIR> --output <ANALYSIS_JSON>
# Add --gbv for GBV evidence. Exact accepted CLI and binary hashes are in each command.txt/run-summary.json.
```

Production integration, activation preludes, native backing telemetry and same-version Debug A/B remain M4/M5.
Historical RTX5070 M0–M2 raw artifacts are absent on this host; their reports remain historical evidence. Current Tier1 native/GBV proof is fresh and resolves the prior lack of physical Tier1 hardware coverage.
