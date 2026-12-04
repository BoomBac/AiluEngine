# Benchmark core v1

Streaming Render Submission 的当前 M1 异步 CPU 诊断基线使用 `Test/RunStreamingSubmissionBaseline.py`，支持 `--configuration Debug|Develop`。
它通过独立的 `--submission-profile-capture` 入口采集稳定的完成帧快照，保留 async render 与 Graphics Jobs；不使用下述强制串行的 E2E 时间戳采样器。
默认每场景 180 帧预热、300 帧采样、3 个独立进程，包含 EmptyEditor、16K preparation 与关闭 CPU state batching 的 4K mixed DrawCall 压力。
所有输入、副本配置、程序、源码快照和 CPU CSV 保存到新建的 `F:/AiluEngine/TestArtifacts/<task>`；原始输出可由同脚本的 `Analyze` 函数重算。
Develop 及后续 A/B 必须传 `--fixtures-root <首次Debug基线目录>/fixtures`，复用同一份带资产 GUID 的冻结场景；不能仅依赖相同 seed 重新生成。
使用 `Test/AnalyzeStreamingSubmissionBaseline.py <Debug目录> <Develop目录> --output <新汇总目录>` 独立重算，并校验跨配置的原生源码、场景与实际配置哈希。
主线程边界间隔包含等待和 Present，native recording sum 可重叠，均不表示 GPU busy；Develop 也不是 Release 性能数据。
M3 启用同帧 streaming 前必须将此入口的观察点迁移到同步 CPU-complete 发布接口。当前协议见
`Doc/exec-plans/active/AiluEngine_Streaming_Render_Submission_ExecPlan/baseline-cpu.md`。

统一导航：[性能测试与分析入口](PerformanceTesting.md)（适用场景、工具选择与文档索引）。

M3 GPU adapters passed the 2026-11-05 local validation; the active plan's progress.md records the milestone gate and limitations. Native timestamp identity validation is independent:

```powershell
cmake --build --preset build-debug --target GpuTimestampValidation GpuWorkloadBenchmark
python -B Test/RunGpuQueryValidation.py --executable <test-dir>/GpuTimestampValidation.exe --output-root <M3-artifacts>/query --repeats 3 --gbv
python -B Test/GpuBenchmarkTests.py --artifact-root <M3-artifacts>/units -v
```

`gpu.debug.draw/pso/material/instanced/pixel/compute/high/graph/fanin4` select Debug correctness variants; use `-EnableGBV` and a manifest scale.
`gpu.draw.same/pso/material/instanced`, `gpu.pixel`, `gpu.compute.low/high`, `gpu.graph.chain/fanin4` select optimized Release data.
Draw scales are 1K/5K/10K at 16x16; pixel/compute widths are 1280/1920/2560 at 16:9; graphs are 10/50/100/200 passes at 64x64.
The offscreen app uses production CommandBuffer/Material/RenderGraph/GraphicsContext and the production DIRECT queue; it does not Present.
Timestamp and per-frame pixel readbacks use a three-slot bounded ring, collecting only after the actual submission Fence completes.
`frame_id` identifies the workload iteration; `engine_frame_id` and `gpu_frame_id` use the actual GraphicsContext frame counter.
`submit_id` is the actual DIRECT submission Fence value, separate from the iteration ordinal. The Application main loop is not running here.
Single-pass queries are in the same native list as work;
Graph timing brackets the queue interval, including possible CPU submission gaps, and leaves per-pass GPU time unavailable.
Every frame checks the output token, actual Draw/Dispatch/PSO-skip counts. Samples with a post-warmup PSO cache miss are rejected.
The final full RGBA32F output is saved after sampling for an independent pixel oracle.
Production `VertexNum` counts base vertices and omits the instance multiplier; its raw column is `base_vertices`.
`geometry-oracle.json` uses a separate GPU pipeline-statistics query after sampling with the same draw-packet generator to verify actual IA vertices/primitives.
This checks instanced geometry without adding pipeline-statistics queries to sampled frames. The old triangle counter remains a legacy diagnostic.
Debug/GBV captures all native messages through finalization. Release disables heavy build flags and checks Engine/target MaxSpeed(/O2).
Timing OFF disables collector clocks and timestamp Query calls during sampling;
production counters, asynchronous pixel oracles and aggregate sample-loop pacing remain, so ON/OFF wall deltas include noise and are not pure Query cost.
Immediate Draw/Compute replay uses two tool callbacks to measure native recording wall time; the existing production recording counter does not cover that path.
Graph reports construct, cold build, full compile, explicit full recompile and Execute separately. Full recompile is not incremental compilation.
Graph variants include chain/fanin4, two physical resources with multiple versions, precreated imported resources and parallel graphics-job recording.
Worker replay sum/span, RunSync join wall/help and the full join/submit drain wall have separate scopes; parallel sums are not frame durations.
Native timestamp identity validation deliberately gates a private queue and changes queue depths/CPU delays; its elapsed times are correctness evidence only.

```powershell
python -B Test/RunBenchmark.py --case gpu.debug.draw --size 10 --gbv --executable <debug-test-dir>/GpuWorkloadBenchmark.exe `
  --build-directory <debug-build-dir> --output-root <M3-artifacts>/smoke --warmup-frames 2 --sample-frames 3 --repeats 1
python -B Test/RunBenchmark.py --case gpu.suite --executable <optimized-test-dir>/GpuWorkloadBenchmark.exe `
  --build-directory <benchmark-root>/build --output-root <M3-artifacts>/optimized --warmup-frames 120 --sample-frames 120 --repeats 3
```

The suite preserves all evidence and retries only CPU-idle-blocked incomplete cohorts, with at most three fresh whole-cohort attempts.
Other failures stop the suite. A completed suite alone does not declare M3 passed;
the old strict RHI golden/Fence regression, Debug/GBV correctness and final independent audit remain separate required gates.

Run on Windows with Python 3 (standard library only) and PowerShell 7. Start with the existing Debug build:

```powershell
cmake --build --preset build-debug
cmake --build --preset build-debug --target RhiValidation
pwsh -NoProfile -File Test/RunBenchmark.ps1 -Case rhi.compute65 -Executable <debug-test-dir>/RhiValidation.exe `
  -BuildDirectory <debug-build-dir> -OutputRoot <absolute-artifact-root> -WarmupFrames 120 -SampleFrames 120 -Repeats 3
pwsh -NoProfile -File Test/RunBenchmark.ps1 -Case editor.empty -Executable <debug-editor-dir>/Editor.exe `
  -BuildDirectory <debug-build-dir> -OutputRoot <absolute-artifact-root> -SceneFixtureRoot <CREATE-SCENES-fixture> `
  -WarmupFrames 120 -SampleFrames 120 -Repeats 3
```

The fixture is the output of existing `RunRhiValidation.ps1 -Case CREATE-SCENES -Iterations 1`; use a fresh directory and the explicit executable.
`-ArtifactRoot` on native wrappers permits the same configured artifact root. Repository validation still stores actual test evidence under
`F:/AiluEngine/TestArtifacts/<task>/`; the runner and build preset do not hardcode that location.
Old wrapper defaults and raw golden/CSV semantics are retained. Windows PowerShell 5.1 now fails clearly for the Editor wrapper because it emits BOM JSON.

Defaults: seed17, warmup120, samples120, repeats3, native timeout300 seconds. GPU cases run sequentially under a per-checkout Windows mutex.
No user process is terminated or suspended. Avoid concurrent builds/PIX/other GPU tests. Existing user background applications remain untouched.
Debug Editor samples are limited to300 (existing profiler cache). Optimized wall samples are bounded to10000, preallocated once; increase timeout for long runs.
`-NoStatistics` creates an independent control run; it does not disable profiler/Tracy or the legacy timestamp/readback probe.

## Isolated optimized collection

`develop` is unsuitable: its Engine currently uses /Od and Tracy. The opt-in benchmark preset uses **Release /O2** with Tracy, built-in profiler,
D3D debug layer and PIX markers OFF. Its environment root is mandatory, preserving all daily cache/options/output locations.
This explicit optimized build fulfills the benchmark task; default repository build validation remains build-debug.

```powershell
$env:AILU_BENCHMARK_ROOT = '<absolute-isolated-build-and-artifact-root>'
cmake --preset benchmark
cmake --build --preset build-benchmark
pwsh -NoProfile -File Test/RunBenchmark.ps1 -Case editor.empty.wall -Executable <benchmark-root>/artifacts/out/editor/bin/x64/release/EditorTestHarness.exe `
  -BuildDirectory <benchmark-root>/build -OutputRoot <absolute-artifact-root> -SceneFixtureRoot <same-fixture> `
  -GoldenReference <successful-editor.empty-repeat>/summary.json -WarmupFrames 120 -SampleFrames 120 -Repeats 3
```

The wall case invokes `--benchmark-frame-capture`, which records monotonic intervals between consecutive before-update boundaries on the serialized
main thread. Each row retains the actual preceding engine frame ID; it includes Present, waits and the surrounding frame-loop work between boundaries.
It is not an exclusive CPU work sum or GPU busy time. The bounded vector performs no per-frame file IO, JSON, screenshot or GPU readback.
After sampling and the normal frame loop stop, it exports CSV and reuses the existing native image capture service before Editor finalization.
The correctness reference must come from the Debug EmptyEditor adapter with matching scene and shader hashes, and native payload/format/dimensions must match.
Wall case version2 snaps to the configured camera pose and sets camera interpolation speed to0 for this process only. Version1 could accumulate tiny
dt-dependent position drift even at rest; its rejected golden remains invalid. This does not relax the exact native payload comparison.
GPU elapsed, per-pass time and memory measurements are unavailable in this adapter, with explicit null/reasons.
Foreground activation is observed, but no desktop screenshot is taken during this low-disturbance path; native PNG/DDS capture occurs after sampling.
Foreground/clock/load are not continuously observed, so these endpoint observations do not establish a fully controlled production experiment.

## Output and schema

Layout: `<OutputRoot>/<unique-run-id>/<case-id>/<repeat-id>/`.

- `run.json`: schema_version1, git SHA/dirty, case/version/seed/asset/Shader/config hashes, exact commands/PIDs/times/exit codes, compiler/SDK/build cache flags,
  executable/Engine hashes, hardware/driver/actual adapter LUID, power and clock endpoints, thread/presentation/size, scopes and warnings.
- `source/`: exact snapshots of the13 measurement/build/adapter files listed in run.json source_hashes, including the legacy analyzers.
  A source change during a repeat invalidates it. Compiler metadata follows the active CMake cache version, avoiding stale CMakeFiles entries.
- `native/`: untouched legacy logs/CSV/golden, run-summary and workspace integrity; `native.process.json` holds the exact child's PID, creation ticks and image path.
- `frames.csv`: complete normalized columns, including failed/invalid rows, source identity/stage/validity/reasons and each metric's availability/reason.
  Blank means null/unavailable, never measured0. Frame/submit/Fence IDs must be parsed as integers, not binary64 floating point.
  Legacy frame IDs identify the explicit serialized validation probe; engine_frame_id remains null. GPU association is that probe's waited end Fence/direct queue.
  Wall rows use real engine IDs and leave GPU frame/query identity unavailable.
- `summary.json`: each metric's unit/scope/source, valid count, invalid/unavailable/missing counts, mean/min/max/P50/P95/P99.
  Quantiles use sorted linear interpolation at `(n-1)*q`, P50 median. Warmup never enters sample statistics; invalid rows remain in frames.csv/native data.
  Count denominator is explicit: valid + invalid + unavailable + missing. No slow-frame removal or implicit outlier filtering.
- `validation.json`: PASS/FAIL/INVALID/BLOCKED/SKIPPED, reasons/counts. PASS means completeness and required scoped correctness, not faster performance.
- `stdout.log`, `stderr.log`, `process.json`, `legacy-analysis/`: process/cleanup evidence.
- Case root `repeats.json` / `summary.json`: independent run order and P50 distribution, identical workload/golden check; no M5 regression threshold.
  Preflight exceptions write a case-root BLOCKED validation plus invocation.json; an invalid CLI fails before launching anything.

Formal JSON definitions are in `BenchmarkSchema.json`; CSV uses its logical frame types with empty values for null.
Every unavailable metric still has its column and null summary values. GPU busy sum is never inferred from queue elapsed.
RHI and legacy Editor are perturbed Debug diagnostics, retaining the old analyzer's exact correctness/golden rules.
The RHI fixture declares its initial empty database creation: only the exact task-local AssetDatabase path and three known load-error signatures
are retained as documented startup diagnostics when the resulting database is exactly {"assets":[]}. Other errors/asserts remain invalid.
The Editor wrapper explicitly stages the matching Debug/Release FBX SDK DLL plus DXC dependencies into its isolated runtime and records the FBX hash.
PERF's whole-process message coverage remains incomplete outside its per-frame probe; no whole-engine or leak-free acceptance is implied.

Exit codes: 0 PASS, 1 FAIL (native nonzero/timeout/restore failure), 2 INVALID (corrupt/missing/unassociated data), 3 BLOCKED (environment/preflight), 4 SKIPPED.
SKIPPED requires a recorded source reason; this initial required-case manifest does not silently auto-skip failed cases.
The outer process guard allows native timeout plus120 seconds for isolated staging/cleanup; emergency child termination requires matching creation ticks and executable
against a live handle. Both wrapper and outer guard restore exact protected bytes after success, failure and timeout.

## Recompute and test

```powershell
python -B Test/AnalyzeBenchmark.py <repeat-directory>
python -B Test/BenchmarkCoreTests.py --artifact-root <fresh-task-artifact-directory> -v
```

Recompute reads the original native evidence and replaces only normalized frames/summary/validation. Raw evidence and old comparison thresholds remain unchanged.
Pure-data/process tests use synthetic fixtures; they are not GPU benchmark observations. They cover statistics, invalid/missing/duplicate frames,
exact64-bit Fences, unavailable fields, missing golden, legacy frozen PASS/FAIL, timeout/nonzero/missing executable, protected bytes and unrelated process survival.
No dependency on the old RTX5070 frozen baseline is introduced. Missing historical identity/data must remain UNKNOWN/INCOMPARABLE for future comparison.

## CPU workloads (M2)

The CPU executable uses production Register/TransformSystem, JobSystem and RenderGraph build/Compile. It never initializes a GPU device,
records GPU commands or submits work. TransformSystem/Transform are not DLL exports, so the target compiles their unchanged production sources directly.
The optimized target and its Engine use Release /O2 and the same isolated benchmark preset with all four heavy switches OFF.

```powershell
$env:AILU_BENCHMARK_ROOT = '<M2-task-root>/optimized'
cmake --preset benchmark
cmake --build --preset build-benchmark --target CpuWorkloadBenchmark
pwsh -NoProfile -File Test/RunBenchmark.ps1 -Case cpu.suite -Executable <benchmark-root>/artifacts/out/test/bin/x64/release/CpuWorkloadBenchmark.exe `
  -BuildDirectory <benchmark-root>/build -OutputRoot <M2-task-root>/runs -WarmupFrames 120 -SampleFrames 120 -Repeats 3 -Workers 4
```

`cpu.suite` runs all declared scales, each statistics ON then OFF, three independent native processes per cohort:162 processes in total.
Use the same command with `-Case cpu.transform.flat -Size 1000` for one cohort. Other case IDs/scales are declared in BenchmarkCases.json.
Individual `-NoStatistics` creates a genuine timing-disabled control. Defaults remain seed17,120 warmup/120 samples and300-second per-process timeout.
CPU and GPU adapters share the experiment mutex. The runner never changes system affinity/power settings or terminates user processes.
Native logs are written only after changing the native working directory to its own output path. Pre-existing raw CSV cannot be overwritten.

- Transform:1K/10K/100K; flat100% dirty, or depth2 forests of one parent+nine children with exactly10% parents dirty.
  Input edits and initial order/matrices are outside the timed Update. Every iteration checks all16 matrix elements, positions and world versions.
  This is a translation-only oracle, not a rotation/scale or arbitrary-depth correctness test. `dirty` counts edited parents; `completed` counts all updated entities.
- Jobs:100/1K/10K;16/256 rounds of deterministic unsigned64-bit arithmetic; serial versus4 workers plus a caller that may help during Wait.
  All tasks run once, with per-index visits, atomic total completion and output verification. Fixed256-task batches respect the production4096-job pool.
  `schedule_ms`/`wait_ms` are sums over batches, not disjoint CPU-worker work; workers can run while dispatch continues.
- Graph:10/100/1000 passes; sparse chain versus bounded fan-in8 (not all-to-all). A cold graph per iteration,64-byte logical buffer per pass,
  one written version and the declared producer-consumer edges; checks pass/resource/version/usage/edge counts and absence of physical resources.
  `construct_ms`, `build_ms`, `compile_ms` are separate. Graph work wall encloses these phases and timing gaps; oracle/EndFrame/destruction are outside it.
  GPU record/execute remain unavailable. Names/input arrays are prepared before timing. Setup and logical resource declarations are explicitly separate scopes.
- Empty control:the same loop/timer/storage harness without subsystem work. A0 clock-resolution floor is retained as a measured0 for this control only.

`source_frame_kind=cpu_micro_iteration` identifies native iteration IDs, not engine frames. GPU and engine frame fields remain null.
The analyzer keeps all legacy metric columns unavailable with reasons, adds scoped CPU metrics and reports setup/memory/affinity/cache information.
Independent Python endpoint checksums complement every-iteration native assertions. The suite compares every iteration checksum across repeats,
sampling ON/OFF and serial/parallel jobs. No warmup or slow sample is silently removed.

Statistics OFF disables all per-iteration work/phase clocks. It still verifies and retains output/checksum/count evidence, and brackets each entire
warmup/sample loop once. Its `cpu_work_wall_ms` and P50/P95 are null. `sample_loop_mean_runs` includes preparation/oracle/correctness storage;
compare this same aggregate scope on both sides to estimate signed timing overhead plus noise. It is not a work-only duration or an exact storage-only overhead.
The suite reports P50/P95 for every sampled workload, marginal cost/time and size ratios, throughput, and signed control deltas in report.json/report.md.
The empty clock floor is the only fixed-cost estimate; no linear fit is asserted from three noisy scales. No M5 performance threshold is applied.
CPU power plan/affinity/cache and clock endpoints are recorded. Frequency/temperature/background load are not continuously controlled, so these results
establish workload/scaling measurement capability, not a production performance budget or statistically significant regression.

The user-approved M2 policy (2026-11-05) does not require a frequency lock. Before **every native repeat**, the CPU runner uses Windows GetSystemTimes
deltas to require three consecutive0.5-second intervals with system busy time<=10%. It waits at most40 intervals (20 seconds); a busy host produces
BLOCKED without launching the native workload. Every observation is retained in `cpu-idle-preflight.json` and run.json, outside the timed workload.
Kernel time includes idle, so total is kernel+user and busy is (total-idle)/total. Cumulative Get-Process CPU seconds are diagnostic only.
An idle preflight does not assert continuously idle background load or fixed CPU clocks throughout the run. No user process or power policy is changed.

```powershell
python -B Test/CpuBenchmarkTests.py --artifact-root <fresh-M2-unit-directory> -v
python -B Test/AnalyzeBenchmark.py <CPU-repeat-directory>
```

## Editor/Player scenarios (M4)

`editor.idle`, `editor.scene_dynamic` and `player.raster` are real presented-window cases, declared in
`E2eBenchmarkCases.json`. They require at least 120 warmup frames, 300 samples and three independent Release runs.
Use `editor.debug.idle`, `editor.debug.scene_dynamic` and `player.debug.raster` first to produce separate Debug correctness goldens;
Debug results are not formal performance observations. Both hosts must be built from this checkout. Optimized Editor E2E cases use the explicit `EditorTestHarness` target; production Release `Editor.exe` excludes acceptance drivers. Debug `Editor.exe` retains the test CLI by default.

```powershell
$env:AILU_BENCHMARK_ROOT = 'F:/AiluEngine/TestArtifacts/<M4-task>/optimized'
cmake --preset benchmark -DAILU_BUILD_PLAYER=ON "-DAILU_PLAYER_ARTIFACT_ROOT=$env:AILU_BENCHMARK_ROOT/artifacts/player"
cmake --build --preset build-benchmark --target EditorTestHarness Player
pwsh -NoProfile -File Test/RunBenchmark.ps1 -Case editor.idle `
  -Executable "$env:AILU_BENCHMARK_ROOT/artifacts/out/editor/bin/x64/release/EditorTestHarness.exe" `
  -BuildDirectory "$env:AILU_BENCHMARK_ROOT/build" -SceneFixtureRoot <RHI-fixture-root> `
  -OutputRoot 'F:/AiluEngine/TestArtifacts/<M4-task>/runs' -WarmupFrames 120 -SampleFrames 300 -Repeats 3 `
  -GoldenReference <matching-Debug-repeat>/summary.json
```

Select `editor.scene_dynamic` for the same Editor host, or `player.raster` with
`<benchmark-root>/artifacts/player/out/player/bin/x64/release/Player.exe`. The Player uses an isolated `manifest_v1` package
and `userDataRoot`. The matching build's `AiluRuntimeSuite document-manifest` stages and validates document-v1 assets and support-file hashes.
These development fixtures allow source shader compilation; they do not validate cooked release assets or strict shader artifacts.
Building Player also builds the manifest tool. No user project is used as scratch space.
The existing Baseline3D fixture contains only ten meshes and a camera; it is not representative of a complex production scene.

The main window announces its final HWND after initialization. The runner verifies PID ownership and activates that window before
warmup. Keep it in front until it closes automatically. Any background sample invalidates the run; no frame is removed to recover a PASS.
Every Release launch uses the M2 CPU-idle gate. The experiment mutex excludes other benchmark cases. Builds/captures must not overlap sampling.

Scene targets are 704x384; the fixed Editor window is 1280x720 with an isolated copied Dock layout. VSync/graphics jobs/async PSO are OFF.
The render submission/recording path is serialized, while production UI may still dispatch JobSystem jobs.
The dynamic camera uses `x=sin(2*pi*(frame_index%120)/120), y=3, z=-10`, with fixed rotation; its period is 120 logical frames.
Native positions, serialized entity count plus the runtime SceneRoot, actual scene draws and compiled graph passes are checked.
Sample PSO misses/skips, native errors, incomplete debug reports, unfinished queries and mismatching goldens are rejected.

`cpu_frame_wall_ms` excludes message pumping and trailing sample bookkeeping; `frame_interval_ms` includes them.
Logic span, native recorder sum, UI paint/upload/record counters, frontend-through-Present wall and the single-window frame-fence wait
are distinct, overlapping scopes. Their definitions are in summary.json; do not sum them or treat them as CPU utilization.
The private DIRECT timestamp ring retains actual GPU/context frame IDs, queue identity, private marker submit/Fence IDs, production Fence,
frequency and raw uint64 ticks. It maps a slot only after its private Fence completes. Queue elapsed includes CPU/measurement-induced gaps.
Production per-pass and GPU busy time remain unavailable with reasons; the old rolling timer is not a substitute.

After sampling stops, the native process drains final queries and writes native.csv, scene DDS/PNG and a composed-window PNG.
Capture manifest frame IDs must be later than every sampled GPU frame. Small input files are preserved under `inputs/` before native shutdown saves
its isolated state. `stage.json` retains asset/config/DLL hashes; run.json records source/build/hardware and launch/restore evidence.
Only normalized frames.csv/summary.json/validation.json are replaced by `python -B Test/AnalyzeBenchmark.py <repeat-directory>`.
Editor and Player have different UI/gizmo/projection paths; whole-frame times cannot be subtracted to infer Editor overhead.

## Renderer CPU scenarios (M1)

`render.cpu.*` runs deterministic scenes through the normal Editor Renderer, Scene Preparation, per-View Culling, RenderGraph and Draw Submission paths. The Editor still creates a real DX12 device and submits work; GPU timings are retained only as query/fence evidence and are excluded from CPU conclusions.

Fixture cases live in `E2eBenchmarkCases.json`. The suite includes preparation at 1K/4K/16K/64K, 16K Transform dirty ratios, culling scales and visibility ratios, submission state distributions, and one/two Views. All 31 cases have Debug correctness entries. The 20 Release formal cases cover the four preparation scales, dirty 0/10/100%, culling at 50% across 4K/16K/64K and at 10%/100% for 16K, same-state submission at 1K/4K/8K plus the three 4K state variants, and one/two Views. Material variants and other culling percentages remain Debug smoke cases.

Generate each fixture into a new directory under the task artifact root. The generated scene and its adjacent `.scene-fixture.json` manifest carry stable Entity, Primitive, Material, Geometry, visibility, View, camera and output-size parameters.

```powershell
$task = 'F:/AiluEngine/TestArtifacts/CpuRendering_20261127'
pwsh -NoProfile -File Test/RunRhiValidation.ps1 `
  -Case CREATE-SCENES -RenderCpuCase render.cpu.prepare.1k `
  -Executable <debug-build>/out/test/bin/x64/debug/RhiValidation.exe `
  -OutputDirectory "$task/fixtures/render.cpu.prepare.1k"
```

Run Debug first to verify scene counts and rendering correctness. Debug timings are correctness diagnostics only.

```powershell
python -B Test/RunBenchmark.py `
  --case render.cpu.debug.prepare.1k `
  --executable <debug-build>/out/editor/bin/x64/debug/Editor.exe `
  --build-directory <debug-build> --fixture-root "$task/fixtures/render.cpu.prepare.1k" `
  --output-root "$task/runs" --warmup-frames 120 --sample-frames 300 --repeats 1
```

Release needs a passed Debug reference from the same scene and Shader sources, plus 120 warmup frames, 300 samples and three independent processes. Add `--background` to use a hidden compatibility window for every run in that cohort, including its matching Debug reference; the runner never raises or restores foreground focus in this mode. Foreground and background runs have distinct window-mode metadata and are not pooled together.

```powershell
python -B Test/RunBenchmark.py `
  --case render.cpu.prepare.1k `
  --executable <benchmark-build>/out/editor/bin/x64/release/EditorTestHarness.exe `
  --build-directory <benchmark-build> --fixture-root "$task/fixtures/render.cpu.prepare.1k" `
  --output-root "$task/runs" --golden-reference <matching-debug-repeat>/summary.json `
  --warmup-frames 120 --sample-frames 300 --repeats 3 --background
```

The per-repeat `native.csv` is preserved. `frames.csv`, `summary.json` and `validation.json` can be independently regenerated with `Test/AnalyzeBenchmark.py`. The analyzer checks actual View and CullResult counts, Scene Primitive count, one Scene Preparation per frame, per-View visibility, Graph executions, submission work and the actual JobSystem/window configuration. Metrics declare units, scopes and unavailable reasons. Multi-View per-Graph compile counts, Release sort-comparison counters, and GPU busy time remain unavailable when the production capture cannot identify them safely.

Renderer CPU cases use the `render_cpu_workload` correctness policy. DDS/PNG structure, dimensions, format, finite pixels, later capture-frame identity, and nonblank output when visible geometry is expected remain checked; pixel hashes and changed-pixel counts are retained as diagnostics. Each Release sample must also stay within the matching Debug run's real SceneDraw, Dispatch, Draw Item, Bucket, Batch, instancing and single-View Graph workload ranges. Legacy E2E cases retain exact or authorized one-ULP image comparison.

Build a report from the E2E `report.json` files. The tool writes `report.json`, `curves.csv` and `report.md` with repeat P50/P95/P99, comparable control-variable curves, unit-work costs, adjacent-scale deltas, fixture and build provenance, and explicit `NOT_RUN` cases. If both window modes are present, the report keeps their curves separate; use `--window-mode` to write one mode only.

```powershell
python -B Test/RenderCpuBenchmarkReport.py "$task/runs" --output "$task/report.json"
```

## Next full runner backfill

2026-11-06 / user decision D044: the benchmark plan is USER_RELEASED with missing integration data deferred to the next full runner session.
This closes the current delivery by user acceptance; it does not turn historical INVALID/BLOCKED runs into PASS or resolve the Player crash.

- Run `editor.scene_dynamic` case version2 under the current one-ULP golden policy: a fresh independent Debug reference where provenance changed,
  then a complete Release cohort of at least three processes, each with120 warmup and300 samples.
- Run `player.raster` version2 with the same acceptance rules, then explicit baseline freeze/import and the comparison workflow.
  The latest normal Release attempt passed CPU idle but exited0xC0000409 with contemporaneous NVIDIA driver recovery/LiveKernelEvent141.
  Diagnose/recheck stability if this recurs; retain the failed cohort, do not fill missing rows or substitute a DRED-enabled diagnostic.
- Keep the same preparation method throughout a cohort; incomplete earlier groups are not pooled. Missing data remains unavailable until valid evidence exists.
- Save all new results to a fresh F:/AiluEngine/TestArtifacts task directory and append a backfill record to the archived plan;
  leave its historical USER_RELEASED decision, old frozen baselines and raw failures unchanged.

Latest runtime-failure evidence: F:/AiluEngine/TestArtifacts/p5r-1106-153321/validation.json and player-crash-report/.
CPU/Editor profiling and the diagnostic-to-Release workflow: [ProfilingUsage.md](ProfilingUsage.md).
Freeze/compare guide: [archived HOWTO](../Doc/exec-plans/completed/AiluEngine_Performance_Benchmark_ExecPlan/HOWTO.md).
