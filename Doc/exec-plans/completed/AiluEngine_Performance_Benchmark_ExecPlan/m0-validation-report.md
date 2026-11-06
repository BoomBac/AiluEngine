# M0 validation report — 2026-11-05

**M0 PASSED — audit, measurement contract and selected same-host Debug replay gates. M1 was not executed.**
This is not formal optimized performance acceptance, closure of historical RHI regressions, or a whole-engine correctness certificate.
T0.2 explicitly permits unavailable historical raw data to be marked UNKNOWN; this audit uses that rule without reconstructing missing thresholds.

## Source and environment

- master `49e7139483ac46ed33c111154eeb537bf0cff502`, initially only the supplied plan directory untracked.
- Windows10 Enterprise 10.0.19045; i7-8700 6C/12T; GTX1050 driver31.0.15.5161, actual run LUID `0x000000000000CC02` confirmed in all eight logs.
- CMake4.2.0, MSVC19.50.35727.0/v145, SDK10.0.26100.0. Debug/EngineProfiler ON/Tracy ON+ON_DEMAND;
  runtime DebugLayer ON, GBV/PIX/RenderDoc OFF, serialized render/graphics jobs OFF. Balanced power, clocks/temperature/background load uncontrolled.
- Editor VSync ON, 1280×720 window / 704×384 native SceneView. Compute 320×180, 65 passes/dispatches, seed17, hidden window; no normal Present loop.
- Builds: `cmake --build --preset build-debug` and same preset `--target RhiValidation`, both exit0.
- Engine DLL SHA256 `F8999BF34C798430E32B7AA0928878115A53A8BDC4BB96B8823DD6D4CC359DC7` in both binary output directories and all replay copies.
  Editor `CF18288C8C7B90E6ED05EEE183A78EEB15B66F06B0461753EC4B553213EFEF43`;
  RhiValidation `34A702E4DB62CDE3A0ACC4207315F66CF7B0AAAE263527D4FCB1A33D897851E8`.

## Gate results

| Gate | Result | Evidence / boundary |
| --- | --- | --- |
| M0-01 | PASS | inventory/environment.json, commands.md, initial status/diff/backups, binary/source/workload hashes; actual hardware and shell recorded |
| M0-02 | PASS (audit; UNKNOWN inputs retained) | four-group inventory, schema/quantile/error audit, rhi-performance-debt.md, complete relevant progress extract; 25 latest failures preserved; absent raw M0 JSON and final RTX5070 matrix explicitly UNKNOWN locally |
| M0-03 | PASS | measurement-contract.md + five final GPU-free contract tests, real legacy parser positive/negative fixtures, conversion and identity rejection; final test exit0 |
| M0-04 | PASS (selected Debug replay) | Compute and EmptyEditor each 3 ON + 1 OFF, all runtime/analyzer exit0; 120 warmup + 120 sample per run; 960 measured / 1920 total rows; raw commands/CSV/Fence/golden/foreground evidence |
| M0-05 | PASS within tested scope | 8 runtime/legacy analyses + offline audit, no validation/assert markers, correct dispatches/pixels/Fences; 9/9 protected files byte-identical, no remaining task Editor/RHI process; git diff --check exit0 |

No frozen historical comparator was run: RTX5070/Win11 data is INCOMPARABLE with this GTX1050/Win10 machine, and exact raw frozen JSON is absent.
This absence is a known input gap allowed by T0.2, **not** evidence that historical thresholds/regressions passed. M1 must carry UNKNOWN/INCOMPARABLE forward.

## Debug observations

Values are median of three ON run P50s. OFF is one independent control, both modes still run profiler/Tracy/timestamp/Fence probe.

| Case | CPU probe ms | GPU queue elapsed ms | CPU OFF P50 ms | ON/OFF - 1 |
| --- | ---: | ---: | ---: | ---: |
| compute_65_pass | 33.11375 | 33.335328 | 33.07095 | +0.129% |
| empty_editor | 23.53275 | 23.790432 | 24.76330 | -4.969% |

These are serialized Debug probe intervals, not production frame wall, FPS, GPU busy, optimization gains or significant overhead estimates.
In particular Editor OFF was slower here; no claim that statistics improve performance follows. Existing user/background applications were not closed.
Both groups have identical native golden payloads across all four repeats/modes. Compute exact CPU pixel oracle passed; Editor packed-float pixels finite,
foreground capture verified before+after during warmup, first image inspected as the expected camera-only empty scene with native grid.
Foreground/load were not continuously observed during samples; there is no new user visual acceptance or optimized-build result.
Raw min/mean/max/P50/P95/P99 with interpolation definition and all 120 sample values are retained; no slow frames were deleted.

## Failures and limitations retained

- Original `perf-empty-01`: Windows PowerShell5.1 wrote EF BB BF with Set-Content -Encoding utf8; JsonArchive rejected the generated project.
  Editor exited -1073741819 before any sampled frame, crashing in initialization-failure SaveEditorConfig (EditorApp.cpp:460). Command, crash, logs and 9-file restoration remain untouched.
  Same existing wrapper on installed PowerShell7.6.4 writes no BOM; fresh `perf-empty-pwsh-01/02/03/off` runs succeeded with the same EXE/DLL.
  No script, project loader or lifecycle production fix was made; cleanup crash is a separate follow-up.
- Parser red import failure and first green floating equality failure retained; corrected test uses approximate equality, final five tests pass.
  Existing analyzer file ResourceWarning retained. Synthetic fixture numbers are never benchmark observations.
- Each of eight runs reports 22 Type allocator warnings / 9680 bytes. These warnings were not suppressed or interpreted as leak-free operation.
  Long-duration allocation/leak investigation was not part of M0; historical Type/Material debt remains recorded.
- PERF result complete_message_evidence=false: exact pixel/Fence/per-frame probe zero-error evidence does not certify initialization/Shader-preparation/shutdown message coverage.
- D3DGPUTimer result/frame/Fence/slot weaknesses are documented diagnostic-only; no timer/performance algorithm was changed.
- Historical M0/Performance raw directories from the RTX5070 host are absent; exact memory/count bounds unavailable from rounded reports remain UNKNOWN.
  Historical 113 PASS / 25 FAIL and earlier D027/D031/D036 debt are not changed.

## Minimal changes and reproduction

Production change: compute Automation recording microseconds once and publish accurate `cpu_render_recording_us` alongside unchanged legacy `_ms` value/type.
GPU-free helpers/tests cover normalization/alias conflict, numeric validity, frame/warmup/Fence order, percentile definition and incomparable build/driver/missing metadata.
Architecture unit contract synchronized in Doc/architecture/editor-runtime-boundary.md. No optimization or M1 runner was implemented.

Evidence root: `F:/AiluEngine/TestArtifacts/performance-benchmark-m0-20261105-001/`.
Use fresh paths if reproducing; run commands are in each command.txt and both replay ledgers. Root scripts are task-local audit orchestration, not repository Runner APIs.

- `python -B Test/BenchmarkMeasurementContractTests.py --artifact-root <fresh F:/AiluEngine/TestArtifacts directory> -v`
- `pwsh -NoProfile -File Test/RunRhiValidation.ps1 -Executable F:/AiluEngine/artifacts/out/test/bin/x64/debug/RhiValidation.exe -OutputDirectory <fresh F: run> -Case PERF-COMPUTE -Iterations 120 -Warmup 120 -Seed 17 -TimeoutSeconds 300`
- `pwsh -NoProfile -File Test/RunRhiEditorBaseline.ps1 -EditorExecutable F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe -SceneFixtureRoot <M0 root>/fixture -OutputDirectory <fresh F: run> -Scene EmptyEditor -Warmup 120 -Samples 120`
- Add `-NoStatistics` for control. Run each script serially; Editor timeout is fixed600s. Then `python -B Test/AnalyzeRhiPerformance.py <run>`.
- Offline recomputation: `python -B F:/AiluEngine/TestArtifacts/performance-benchmark-m0-20261105-001/summarize-m0.py` (exit0).

Inspect replay-summary.json, runtime-observations.json, workspace-integrity-final.json, validation.json and source snapshots for exact values and provenance.
This turn stops after M0. Start M1 only under a new instruction and read its milestone then.
