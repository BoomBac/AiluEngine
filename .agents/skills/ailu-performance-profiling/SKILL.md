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
- CPU hot functions, native stacks, thread-specific hot paths: use VS **CPU Usage** first.
- Exact native call counts or elapsed function time including waits: use VS **Instrumentation** for the relevant scope when supported.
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

For native CPU profiling, prefer an optimized build with matching PDBs for **both host executable and Engine DLL**.
Inspect generated project settings and VS symbol-loading results; a PDB path alone does not prove generation or a binary/PDB match.
If symbols are missing, report the limitation and use a separate diagnostic build if needed; preserve the daily presets and frozen benchmark artifacts.
Do not silently substitute an unoptimized Debug profile for production performance numbers.

Discover a full Visual Studio installation or compatible Remote Tools/collector before capture; Build Tools alone does not establish profiler availability.
Use `vswhere` or a user-provided installation path, confirm the collector/config/help for that installed version, and use the guide's documented GUI or CLI flow.
Do not install components or change system profiling settings merely to create this skill or answer a how-to question.

## Analyze CPU evidence

Select the steady-state/slow interval and actual process/thread first. Inspect Total CPU versus Self CPU, Call Tree/Hot Path and caller/callee relationships.
Use matching native symbols to distinguish work in Engine/Editor from third-party/runtime modules.
CPU Usage samples active computation; low sampled CPU does not explain a long wall interval by itself.
Use Instrumentation, or appropriate thread-scheduling evidence, when elapsed time and waits are the question; record tool availability and collection overhead.
Instrumentation can perturb hot paths; restrict the scope instead of treating instrumented durations as the final benchmark.
Do not import the CPU Usage “Collect call counts (.NET only)” option into the native C++ workflow.

With VSDiagnostics CLI, use a nonconflicting session ID, verify the owned PID/executable, bound collection, retain the actual command/config and stop only the session successfully created for this task.
If a session conflicts or access fails, preserve the error; do not stop another user's session, kill unrelated processes or silently change profilers.
Store the `.diagsession`, symbol/provenance information and useful exported stacks/tables. If reports cannot be read with available tools, state that capture and analysis are separate evidence levels.

## Close the diagnosis or verify a change

Explain the workload, dominant work/wait path, evidence and remaining uncertainty. Propose or implement optimization only within the user's requested scope.
Profiler block sums, worker work, nested spans and queue elapsed are not additive whole-frame cost; queue elapsed is not GPU busy.
For an optimization claim, perform the relevant correctness check and a same-case Release comparison with heavy profiling/capture disabled.
Use the runner's complete independent repeats and actual noise rules; use A/B/A for unstable changes rather than selecting favorable runs.
A fixed small RHI fixture cannot establish a speedup in a different project scene: add a matching runner case/oracle when needed.

Keep capture success, symbol resolution, CPU diagnosis, image correctness and Release performance conclusions distinct in the report.
On failure, preserve raw evidence and clean up only task-owned processes/sessions. Stop the cohort on device removal or abnormal exit; never count it as performance data.
The benchmark plan is user-released with missing integration data deferred to the next full runner; that decision does not waive future sample correctness or repair the recorded Player runtime fault.
