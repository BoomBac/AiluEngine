# M0 existing benchmark inventory — 2026-11-05

Source: local master `49e7139483ac46ed33c111154eeb537bf0cff502`, initially only this plan directory untracked.
Evidence root: `F:/AiluEngine/TestArtifacts/performance-benchmark-m0-20261105-001/`.
This inventory describes existing tools; measurement acceptance is recorded in progress.md.

## T0.1 environment and entry points

- Windows 10 Enterprise 10.0.19045, i7-8700 (6 cores/12 threads), GTX 1050 driver 31.0.15.5161; Intel UHD630 and virtual display adapters also present.
- Actual eight-run device logs confirm LUID `0x000000000000CC02`, vendor `0x10DE`, device `0x1C81`; Windows registry and active GPU counters agree.
- Active power plan Balanced; no clock lock or thermal control. Desktop 1920×1080/60 Hz. Background Unity and other user applications remain running.
  Process CPU in environment.json is cumulative CPU time, **not** concurrent load percentage or proof of GPU idleness.
- CMake 4.2.0, Python 3.14.3, VS18/2026 v145, MSVC 19.50.35727.0, Windows SDK 10.0.26100.0.
- Actual debug cache: `F:/AiluEngine/build/debug/CMakeCache.txt`, `CMAKE_HOME_DIRECTORY` matches this checkout.
  Engine profiler ON, Tracy ON, D3D debug layer preset OFF, PIX markers OFF; RHI fixtures explicitly request the debug layer at runtime.
- Only permitted build: `cmake --build --preset build-debug`; explicit RhiValidation target uses the same preset with `--target RhiValidation`.
  It is excluded from ALL. No develop/release build is performed. Existing release preset is not a certified low-disturbance benchmark configuration.
- Available binaries: `F:/AiluEngine/artifacts/out/test/bin/x64/debug/RhiValidation.exe` and
  `F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe`. Before rebuilding these were dated Nov 3 and Nov 4 respectively;
  their existence alone does not establish current-source provenance. Post-build hashes are required.
- Protected source settings/material/layout/log files are backed up and hashed in `inventory/`; no developer default is changed.
  Each native wrapper additionally records workspace-integrity.json. Only task-owned processes/output directories may be modified.
- Inventory discovery exited 0 except the obsolete active RHI path (not found) and initial sandbox CIM queries (access denied).
  Hardware query succeeded with the authorized artifact operation. Actual commands/exit codes: `inventory/commands.md` and run command.txt files.

## Existing four groups

| Group | Entry | Workload / configuration | Raw output / correctness | Classification |
| --- | --- | --- | --- | --- |
| empty_editor | Test/RunRhiEditorBaseline.ps1 -Scene EmptyEditor | Camera-only fixture, 1280×720 requested window; actual SceneView dimensions come from golden; serialized main/render | profile.rhi.csv, profile.csv; foreground screenshot during warmup, packed-float finite pixels, native golden | GPU + Editor; Debug diagnostic |
| raster_3d | same, -Scene Baseline3D | Nine cube mesh entities + directional light + fixed camera; actual pass/draw counts must be read | Same plus scene_draws > 0; historical golden exact digest | GPU + Editor; Debug diagnostic |
| compute_65_pass | Test/RunRhiValidation.ps1 -Case PERF-COMPUTE | Fill + 64 Consume passes, 320×180 RGBA32F, seed 17, hidden compatibility window, no normal presented Editor loop | frame-metrics.csv, performance-settings.json, result.json; 65 dispatches and exact CPU pixel oracle | GPU/RG; Debug diagnostic |
| resize_churn_65_pass | same, -Case PERF-RESIZE | Above plus alternating 320×180 / 257×137 swapchain/target size | Same; final size depends on frame parity | GPU/RG; Debug diagnostic |

CREATE-SCENES creates an isolated `RhiValidation.ailuproject` and `Assets/Scenes/{EmptyEditor,Baseline3D}.almap`.
RHI wrapper parameters: mandatory Executable/OutputDirectory, Case, Seed, Iterations, Warmup, TimeoutSeconds, EnableGBV, NoStatistics.
Editor wrapper: mandatory EditorExecutable/SceneFixtureRoot/OutputDirectory, Scene, Warmup, Samples, NoStatistics; timeout fixed at 600 s.
Native wrapper default timeout is 180 s (set explicitly to 300 s for the audit). Both reject an existing output directory.
Use installed PowerShell 7.6.4 for the Editor wrapper: Windows PowerShell 5.1 writes BOM-prefixed JSON for `-Encoding utf8`,
which this JsonArchive rejects. The first zero-sample startup failure and subsequent fresh-directory PowerShell 7 retries are retained in the validation report.
Editor wrapper copies runtime DLLs, shader cache seed, project and runtime config, activates its own window and restores prior foreground/settings.
Snapshots/copies happen outside sampled frames. Screenshot is restricted to warmup. No concurrent build, GPU test, PIX or capture is authorized for these runs.

Historical counts: each group three ON + one OFF; 120 samples, Editor warmup 120, Compute/Resize warmup 30.
New M0 replay uses 120 warmup + 120 samples for both, retaining the old configuration as historical rather than silently changing it.
Editor config currently requests VSync ON; swapchain Present uses interval 1 unless uncapped + tearing supported.
Compute has no normal Present loop, so its timestamps must not be interpreted as VSync-limited FPS.

## Reuse and gaps for M1

- Reuse both launch scripts, D3DValidationFrame, existing golden/oracle and analyzer; preserve old schema and frozen comparison tool verbatim.
- `AnalyzeRhiPerformance.py`: P50 median; P95 linear interpolation at `(n-1)*.95`; no outlier removal. Warmup checked on every row and excluded from statistics.
  Invalid measured rows still enter summary calculations, but status FAIL rejects the report; M1 must retain them with explicit per-row validity rather than accept its numbers.
  Checks include count/order/mode/Fence, finite positive core times/memory, D3D/PSO errors, disabled counters empty, bounded ring/state/packet counts, golden completion/shape/pixels.
  It is not a complete schema validator: missing/non-numeric fields may raise, secondary time metrics are not all checked, and legacy golden parsing assumes valid DDS headers.
- `CompareRhiPerformance.py`: exact four directory prefixes × 01/02/03/off, 120 samples, matching frozen warmup, exact native payload digest, stable PSO completed count,
  workspace integrity and log checks; compare median of three per-run frozen scopes to unchanged upper_limit. Profiled render bound uses max + range.
  OFF is a control observation, not a statistically powered overhead estimate. The tool does not itself enforce hardware/build/driver identity; it is not a general Release comparator.
- `CaptureEditorProfileBlocks.ps1`: useful inclusive CPU block/UI diagnostic export, nearest-rank P50/P95 (different from RHI analyzer P95).
  It launches from checkout, so prefer isolated RHI Editor wrapper for this milestone. It is not an end-to-end performance correctness oracle.
- M1 inputs: command/timeout/ownership adapter; run identity + source/binary/config/asset/shader hashes; metric metadata/availability; raw warmup/sample validity;
  explicit INVALID vs INCOMPARABLE; deterministic quantile definition; recomputable summaries and exit codes; preserve original reports rather than overwrite.
- Remaining gaps: certified optimized build, low-disturbance collection, actual adapter LUID in every run, reliable per-pass GPU frame/queue/submit association,
  production frame wall/main/wait boundaries, continuous load/foreground observations. These are not implemented by M0.
