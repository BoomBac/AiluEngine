---
name: ailu-performance-profiling
description: Profile AiluEngine CPU, Editor/UI and GPU workloads, diagnose frame-time bottlenecks, and verify optimization gains with the benchmark runner. Use Visual Studio Profiler for deep CPU analysis.
---

# AiluEngine performance profiling

Use this project workflow to collect evidence for a specific performance question and decide whether a change improves the target workload.
CPU deep analysis uses **Visual Studio Performance Profiler**, not Tracy. Do not enable or require Tracy for this workflow.
A request for instructions or report analysis does not by itself require launching a capture or running the full benchmark matrix.

## Choose the smallest useful mode

- Frame-time baseline or before/after verification: use `Test/RunBenchmark.py` and `Test/CompareBenchmark.py`.
- Existing CPU/UI block and draw/upload counters: optionally use `Tools/Profiling/CaptureEditorProfileBlocks.ps1`.
- CPU hot functions, native stacks, thread-specific hot paths: use the verified VSDiagnostics **CPU Usage** collector and `Tools/Profiling/CaptureVsCpuProfile.ps1`; analyze with `Tools/DiagSessionProfiler/Analyze-DiagSession.ps1`.
- Exact elapsed time or thread wait chains: use a supported Instrumentation or ETW context-switch/ReadyThread workflow; sampled CPU alone cannot supply them.
- GPU passes, queue gaps and Present/Fence relationships: use a separate PIX capture.
- Rendering correctness or temporal image evidence: apply the available `ailu-render-frame-validation` skill when needed.

Read [Test/ProfilingUsage.md](../../../Test/ProfilingUsage.md) for the actual capture entry point, VS GUI/CLI procedure, build-symbol prerequisites and interpretation limits.
Read [Test/BenchmarkUsage.md](../../../Test/BenchmarkUsage.md) for runner commands and the next full-runner backfill list only when measuring or verifying gains.
For a specific subsystem change, follow repository architecture/source checks before editing production code.

## Prepare the target and collection

Resolve the actual checkout, executable, Engine DLL, project/scene, camera or interaction, resolution, VSync and threading modes.
Record source/build identity and relevant settings with the result. Use a fresh task directory under `F:/AiluEngine/TestArtifacts/` for captures, logs and caches.
Preserve existing dirty changes and Editor state; the Profile Block script uses normal Editor configuration/save paths rather than runner isolation.
Separate setup and shader/PSO warmup from the interval of interest unless startup cost is the question.

For native CPU profiling, use an optimized diagnostic build with matching PDBs for **both host executable and Engine DLL**. Use the opt-in `AILU_ENABLE_PROFILING_SYMBOLS` CMake option in an isolated Release build; it adds `/Zi` and `/DEBUG:FULL /OPT:REF /OPT:ICF` without changing optimization. Verify actual compiler/linker settings and symbol resolution; a PDB path alone does not prove it matches the captured binary. A project-module symbol percentage is not global symbol coverage, and `--no-system-symbols` leaves OS/third-party modules unresolved. A `develop` / RelWithDebInfo run uses this project’s configured Engine `/Od` and Editor `/O1`; label it as that build configuration and do not compare its throughput to Release as a same-optimization performance result.

```powershell
cmake --preset release -B F:/AiluEngine/build/profiling-release -DAILU_ENABLE_PROFILING_SYMBOLS=ON
cmake --build F:/AiluEngine/build/profiling-release --config Release --target Editor
```

The locally verified collector is `E:/VS2026/Team Tools/DiagnosticsHub/Collector/VSDiagnostics.exe` (VS Standard Collector 18.13.37829.3); its `AgentConfigs/CpuUsageLow.json` is 100 Hz / 10 ms. `CaptureVsCpuProfile.ps1` accepts an explicit `-Collector` and `-CpuConfig` to support other installations. Check the installed CLI help/config before using a different collector version.

## Analyze CPU evidence

Select the steady-state/slow interval and actual process/thread first. Inspect Total CPU versus Self CPU, Call Tree/Hot Path and caller/callee relationships.
Use matching native symbols to distinguish work in Engine/Editor from third-party/runtime modules.
CPU Usage samples active computation at its configured interval; use the interval recorded from the trace instead of assuming a fixed 1 ms per sample. Sampling weights and percentages are not exact call counts or elapsed-time measurements. Low sampled CPU does not explain a long wall interval by itself.
Use appropriate Instrumentation for scoped elapsed time or traces containing Context Switch / ReadyThread events for wait chains; record collection overhead. Instrumentation can perturb hot paths, so do not treat its durations as the final benchmark.
Do not import the CPU Usage “Collect call counts (.NET only)” option into the native C++ workflow.

Use the capture script with exactly one of `-ProcessId` (attach; the existing process stays open) or `-Executable` plus optional `-Arguments` (launch). Choose a task-owned F: output directory and a bounded warmup/sample duration. The script records a GUID session, starts it, stops only that session after successful start, and stores `capture.json`, `cpu.diagsession` and analysis outputs. `capture.json` also records the target process CPU time and core-equivalent share for the sampling window. For a launched target it closes only the owned process after capture, then terminates it only if its grace period expires. For script-launched UI sampling use `-Visible`; for attach, check the existing window visibility/foreground state. Validate that the intended scene is running.
Example: `pwsh Tools/Profiling/CaptureVsCpuProfile.ps1 -Executable <Editor.exe> -Arguments @('<project-file>') -Visible -WarmupSeconds 30 -DurationSeconds 60 -OutputDirectory F:/AiluEngine/TestArtifacts/<task> -SymbolPath <matching-PDB-roots>`.
For bare CMake Editor outputs, ensure runtime DLL search paths include the matching FBX configuration, Packages/dxc/bin/x64 and Ext/pix; Develop/RelWithDebInfo uses release FBX. Missing DLL startup 0xC0000135 is a failed run. See Test/ProfilingUsage.md for a temporary PATH example. A first successful IPC reply does not prove warm-up is complete: retry transient startup timeouts, verify the frame counter keeps advancing before and after capture, and reject abnormal exits.
CLI exit code 0 alone is not proof of a started session: verify `Running` before sampling or stopping. A failed `Created` session is not a running capture.
If collection or analysis fails, preserve the raw package/logs and the failure reason. A successful capture does not prove the target workload or symbols are ready.

## Close the diagnosis or verify a change

Explain the workload, dominant work/wait path, evidence and remaining uncertainty. Propose or implement optimization only within the user's requested scope.
Profiler block sums, worker work, nested spans and queue elapsed are not additive whole-frame cost; queue elapsed is not GPU busy.
The 2026-11-30 real Editor develop/release cohort (pref_test, 120s warmup, 30s CPU window, matching PDBs, normal exit) is recorded in [the validation report](../../../Doc/exec-plans/completed/vs-profiler-workflow/editor-cpu-comparison.md). Its separate DXC cold-start trace is not steady-state data or visual acceptance.
For an optimization claim, perform the relevant correctness check and a same-case Release comparison with heavy profiling/capture disabled.
Use the runner's complete independent repeats and actual noise rules; use A/B/A for unstable changes rather than selecting favorable runs.
A fixed small RHI fixture cannot establish a speedup in a different project scene: add a matching runner case/oracle when needed.

Dbghelp name hits can be export names plus large offsets (for example NVAPI_*), not resolved driver-internal functions. The parser currently associates adjacent xperf Stack rows without cross-checking their PID/TID; isolated cross-thread stack hits do not establish thread roles. Prefer self/module counts and dominant consistent stacks, and disclose material anomalies.
Keep capture success, actual sample interval, stack coverage, per-module symbol coverage, CPU diagnosis, image correctness and Release performance conclusions distinct in the report. Hotspot samples do not prove a whole-frame speedup.
On failure, preserve raw evidence and clean up only task-owned processes/sessions. Stop the cohort on device removal or abnormal exit; never count it as performance data.
The benchmark plan is user-released with missing integration data deferred to the next full runner; that decision does not waive future sample correctness or repair the recorded Player runtime fault.
