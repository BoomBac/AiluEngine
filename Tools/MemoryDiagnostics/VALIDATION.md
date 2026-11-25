# AiluEngine Memory Diagnostics — Validation & Delivery Report

- **Delivery Date**: 2026-11-25
- **Plan**: `AiluEngine_MemoryDiagnostics_ExecPlan` (M0–M7)
- **Primary Entry**: [README.md](README.md) · [docs/agent-playbook.md](docs/agent-playbook.md) · [docs/analysis_rules.md](docs/analysis_rules.md)

## 1. Capability & Support Matrix

| Capability | Status (System) | Host Status (Current M7 Machine) | Requirements & Notes |
|---|---|---|---|
| L0 Process counters (`status`, `capture --level 0`) | **PASS** | **PASS** | Windows PSAPI (`GetProcessMemoryInfo`). Verified on live self PID & Editor. |
| L1 VMMap (`capture --level 1`, `import`) | **PASS** | **PASS (import)** / **BLOCKED (live VMMap)** | Live requires `vmmap64.exe` / `vmmap.exe` (user EULA). Offline CSV import & exact reconciliation pass. |
| L2 Heap (`run --level 2`, `--freeze --authorize-freeze`, `import`) | **PASS** | **PASS (import/unit)** / **SKIPPED (live CDB/UMDH)** | Live requires `cdb.exe`, `umdh.exe`, `llvm-symbolizer.exe`, `llvm-pdbutil.exe`. Non-UST attach exits `3`. |
| L3 Virtual Memory / WDDM (`capture --level 3`, `run --level 3`) | **PASS** | **PASS (`snapshot_only`)** / **SKIPPED (CDB trace)** | Read-only `VirtualQueryEx` + `QueryWorkingSetEx` works without debugger; CDB/VAD trace requires `cdb.exe` + VS BuildTools + Debuggers SDK. |
| Engine Telemetry & Automation (`memory.stats`, `memory.status`, `memory.snapshot`, `memory.inventory`) | **PASS** | **PASS** | Read-only main-thread safe point; bounded snapshot cache (`capacity=8`, `ttl=120s`); path-restricted `.json` export. |
| Offline Analysis (`reconcile`, `diff`, `growth`, `top`, `report`) | **PASS** | **PASS** | Pure offline artifact replay; rejects cross-sample equating and tracks coverage drift. |
| Benchmark Integration (`Test/RunBenchmark.py`, `adapter="memory"`) | **PASS (M6)** | **NOT_RUN (M7)** | Reuses `Test/RunBenchmark.py`; 7 Editor cases verified in M6 (no benchmark changes in M7). |
| Non-Windows OS (Linux/macOS) | **UNSUPPORTED** | **UNSUPPORTED** | Explicitly out of scope for v1 (Windows/DX12 only). |
| Complex Memory Profiler UI / Auto-Fix | **OUT_OF_SCOPE** | **OUT_OF_SCOPE** | Only minimal read-only overview added in `AllocatorDebugPanel`; never auto-edits business code. |

## 2. M0–M7 Milestone Acceptance Index

| Milestone | Scope | Status | Artifact / Evidence |
|---|---|---|---|
| M0 | Preserve historical evidence & offline replay | **PASS** | `M0_20261125/validation.json` (53 hashed artifacts, 18 preserved scripts, 4 replays, 3 fixture tests) |
| M1 | CLI, Schema v1, L0/L1 capture & import | **PASS** | `M1_20261125/validation.json` (13 unit & live tests) |
| M2 | Heap attribution, accounting, PDB GUID+Age symbolizer | **PASS** | `M2_20261125/validation.json` (19 tests + native `heap_probe`) |
| M3 | VirtualAlloc / VAD / WDDM origin attribution | **PASS** | `M3_20261125/validation.json` (25 tests + DX12 probe on GTX 1050) |
| M4 | Engine/RHI read-only telemetry & Automation IPC | **PASS** | `M4_20261125/validation.json` (Debug+Release smoke, `RhiValidation`, `Editor.exe`, 28 unit tests) |
| M5 | Exact reconcile, comparability-gated diff, growth & rules | **PASS** | `M5_20261125/validation.json` (37 unit tests, 0 B residuals) |
| M6 | Fault injection (F01–F10) & `RunBenchmark.py` integration | **PASS** | `M6_20261125/validation.json` (43 unit tests + 7 real Editor benchmark cases) |
| M7 | Agent docs, Automation hardening, thin UI & cold handoff | **PASS** | `F:\AiluEngine\TestArtifacts\MemoryDiagnostics\M7_20261125\validation.json` |

## 3. M7 Verification Commands & Observed Results (2026-11-25)

1. `python -B Test/CheckRhiPublicHeaders.py` → Exit `0` (`roots=16 headers=18 native_seams=26 errors=0`)
2. `cmake --build --preset build-debug --target MemoryTelemetrySmoke MemoryDiagnosticFixture Editor` → Exit `0`
3. `MemoryTelemetrySmoke.exe --out F:\AiluEngine\TestArtifacts\MemoryDiagnostics\M7_20261125\smoke` → Exit `0` (`checks=22 failures=0`, including bounded snapshot cache capacity=8 and TTL expiration)
4. `Editor.exe <staged_empty.ailuproject> --batch --graphics none --engine-res-root Engine\Res --run-tests Memory.AutomationTelemetry --report ...\batch_memory_telemetry.json` → Exit `0` (`passed=1 failed=0`, 3 ms)
5. `Editor.exe <staged_empty.ailuproject> --batch --graphics hidden-compat --engine-res-root Engine\Res --run-tests Automation.* --report ...\batch_automation_hidden.json` → Exit `0` (`passed=3 failed=0`, 467 ms)
6. `python -B Test/E2eBenchmarkTests.py --artifact-root ...\e2e` → Exit `0` (`29/29 OK`, 0.097 s)
7. `python -B -m unittest discover -s Tools/MemoryDiagnostics/tests -v` → Exit `0` (`Ran 45 tests in 16.562s`, `37 OK`, `8 skipped` for absent host `cdb`/`umdh`/`llvm-*`/M1–M3 archive)
8. Cold-agent E2E runs (`F:\AiluEngine\TestArtifacts\MemoryDiagnostics\M7_20261125\cold_agent_e2e\`):
   - Case 1 (M0 VMMap import + `report`): `HEAP_LIVE_GROWTH` (945.7 MiB WS, P1) & `WC_UNEXPLAINED` (861.0 MiB commit / 227.1 MiB WS, P2), residual `0 B`.
   - Case 2 (`MemoryDiagnosticFixture` `f05` pool diff + `f06` cycles growth + live L3 `VirtualQueryEx` `top`): `POOL_HIGH_WATER` (`FrameUploadBuffer.Slot0.PagePool` capacity +2 MiB, used Δ 0), `linear_growth` (+4.000 MiB/step, R^2=1.000, `SCENE_RELOAD_RETAINED`), and live L3 snapshot `38.086 MiB` committed (`snapshot_only`).

## 4. Overhead, Limits, Config & Symbol Caveats

- **Overhead**: L0/L1 and Automation `memory.stats`/`memory.status`/`memory.snapshot` perform bounded O(1)/bounded-registry reads on the main thread without enabling `_track_leaks` or calling `WaitForGpu()`. In M6 `memory.overhead` (`Baseline3D` Debug), baseline jitter was `2.4799 ms` vs L0 delta `+0.317 ms`, correctly classified as `uncertain_noise_exceeds_target`.
- **Release vs Debug**: Non-Debug builds disable per-allocation `Allocator` tracking (`detailed_tracking_available=false` with explicit reason) and omit D3D12 Debug Layer overhead.
- **Symbols**: PDB matching strictly verifies CodeView `GUID + Age` via `llvm-pdbutil.exe` and defaults to `--offline` (never fabricates source lines on mismatch).
- **Failure Recovery**: Exit codes `0` (usable `success`/`partial`), `2` (invalid args/input), `3` (blocked tool/auth/UST/permissions), `4` (capture/timeout failure). Always preserves `manifest.json`, `validation.json`, and `logs/`, stops only verified owned child PIDs, and never alters global registry/ETW settings.

## 5. Independent Follow-Up Optimization Candidates (Not Implemented Here)

1. Investigate `Surfel/02_RedFloor_WhiteWall` baseline `Primitive/GI` fixed capacity (`132.8 MiB` WriteCombine) and `ShadowSystem` preallocation (`192.0 MiB`).
2. Audit Debug tooling memory overhead (`dbghelp.dll` 104.1 MiB, `WinPixGpuCapturer.dll` 101.5 MiB, `d3dcompiler_47.dll` 70.0 MiB) in separate profiling tasks.
3. Further attribute remaining `232.4 MiB` commit / `4.1 MiB` WS `private_data_other` regions if required by future scenes.
