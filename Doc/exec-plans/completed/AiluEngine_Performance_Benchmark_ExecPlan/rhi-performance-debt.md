# M0 RHI performance debt — 2026-11-05

Owning history is now `Doc/exec-plans/completed/AiluEngine_RHI_Rebuild_ExecPlan/` (README, progress, m0-baseline-tests).
The active path in the original benchmark plan is stale. No historical file/result/threshold was changed.

## Provenance and classifications

| Record | Date / implementation | Classification | Evidence and outstanding reason |
| --- | --- | --- | --- |
| Original M0, four groups x (3 ON + OFF), 1920 measured frames | 2026-10-31; 9b614a91 | BASELINE_PASS (documented; raw NOT_REPRODUCED locally) | progress T0.4; F:/AiluEngine/TestArtifacts/RHI_Rebuild/M0/2026-10-31/remaining/performance-summary.json and .csv; directory absent on this host |
| M1 final / intermediate comparisons | 2026-10-31; d872917e/1253e555/e7daecd3; closure e8c5d266 | HISTORICAL_REGRESSION | final 2 Editor descriptor + 9 memory failures; intermediate compute descriptor 0.05795 > 0.0513 ms; D027 accepted deferral, not repair |
| M2 | 2026-11-01; 5d5353ab | HISTORICAL_REGRESSION | 12 failures: 2 descriptor + 10 memory; D031; Resize GPU queue p95 49.04505 ms vs M1 44.16409, worst 62.02269; root cause unknown |
| M3 | 2026-11-01; 507ec1b1/418fbeb9, validation 4c370dc3 | HISTORICAL_REGRESSION | 11: 2 descriptor + 9 memory; Submit/Resolve improvement does not close full frozen comparison |
| M4 | 2026-11-01; 1acbeba3 | HISTORICAL_REGRESSION | 12: 2 descriptor + 10 memory; cold first-frame CPU/native ~72/60 s, unresolved attribution |
| M5 | 2026-11-01; f79a8a95/ab0e45ab | HISTORICAL_REGRESSION | 12; Empty/3D descriptor 0.12815/0.13625 > 0.08825/0.09000 ms; cold CPU/native up to 74.952/62.955 s |
| M6 | 2026-11-01; 32ad7fd9/25fefea7 | HISTORICAL_REGRESSION | 13 including 3D RG record small excess plus prior descriptor/memory; formal-abi comparison; cold 71.581/59.433 s |
| M7 | 2026-11-01; 32cf7973/dab927ab/8ad14a75 | HISTORICAL_REGRESSION | 13; descriptor 0.12720/0.14065 > 0.08825/0.09000; 3D RG 1.438549995 > 1.43824995 ms; 10 memory; cold 74.732/62.191 s |
| M8/M9/M10 | 2026-11-01..02; b4c540ff/33ae30b9/1be19854 | NOT_REPRODUCED | key correctness only; no full four-group performance matrix; retain previous failures |
| M11/M12 | 2026-11-02; D084/D090 user release | NOT_REPRODUCED | user release and functional scope do not provide new performance acceptance |
| M13/M14/M15 key correctness | 2026-11-02..03; D102/D106/D114 | NOT_REPRODUCED | FINAL-07 deferred; overlapping correctness tests are not isolated benchmark samples |
| Latest final-M15 full performance matrix | 2026-11-03; binary hashes below, exact source commit UNKNOWN in report | HISTORICAL_REGRESSION | 113 PASS / 25 FAIL, 16 valid runs, 1920 sample/3120 total rows; report has all 25 below |
| Original JSON thresholds / all raw reanalysis on this host | 2026-11-05 | BLOCKED | M0 and Performance/final-m15-01 paths absent; cannot reconstruct exact byte thresholds or golden digests from rounded prose |

All final historical matrices use Debug serialized recording, Engine profiler ON (per later rule), graphics jobs OFF, runtime debug layer requested, GBV/PIX capture OFF.
Original M0 was Windows 11/RTX5070; latest report Ryzen7950X/RTX5070 driver32.0.16.1742/Windows10.0.26220.
M0 temporary profiler configuration and later ON-default decision are retained in history; per-run binaries/configuration, not plan assumptions, decide comparability.
Editor 120 warmup/120 sample; Compute/Resize 30 warmup/120 sample. Exact frozen count/memory scopes require original JSON.
Native golden identical within groups and against M0, Compute CPU all-pixel oracle exact, Fence completed>=submitted, foreground screenshot in Editor warmup.
Three ON run scope medians compare to max(M0 runs)+range(M0 runs), never a new arbitrary tolerance.

D027 and D031 deferred M1/M2; D036 (2026-11-01, progress line 563) extends performance deferral throughout that RHI plan while preserving all FAILs/thresholds.
D036 does not waive correctness or automatically mark this benchmark M0 passed. Increasing RSS/private commit alone does not prove a leak.
Unity background activity, nonrandom run order, startup/caches/temperature and incomplete per-frame load prevent single-change causal attribution.

## Exact timing upper bounds available in progress T0.4

| Group | CPU p50 upper ms | GPU queue p50 upper ms | Descriptor p50 upper ms |
| --- | ---: | ---: | ---: |
| empty_editor | 17.39625 | 17.818368 | 0.08825 |
| raster_3d | 18.74125 | 18.979888 | 0.09000 |
| compute_65_pass | 28.27210 | 28.386256 | 0.05130 |
| resize_churn_65_pass | 43.33035 | 43.891216 | 0.05320 |

CPU/GPU values are queue/probe timings, not normal frame FPS or busy sum. All other exact bounds not present in prose are UNKNOWN pending raw JSON.
The next table is transcribed verbatim from `performance_report.md`; GiB values are rounded report values, **not exact byte thresholds**.

## Latest 25 unresolved frozen failures (source report)

以下为实测失败，包括计数差异；不因时序改善、PSO预热后稳定或D036而忽略。单位沿用字段名；bytes列已转GiB。

|场景|指标(scope)|当前|M0|上限|超上限|
|---|---|---:|---:|---:|---:|
|空Editor|descriptor_cpu_ms (p50)|0.128500|0.078400|0.088250|45.61%|
|空Editor|private_commit_bytes (maximum)|5.667984|4.700020|5.075695|11.67%|
|空Editor|touches (median)|120.000000|108.000000|108.000000|11.11%|
|空Editor|transition_barriers (median)|75.000000|74.000000|74.000000|1.35%|
|空Editor|queue_entries (median)|193.000000|190.000000|192.000000|0.52%|
|空Editor|queue_peak (median)|198.000000|190.000000|192.000000|3.12%|
|空Editor|pso_compiles_total (median)|256.000000|255.000000|255.000000|0.39%|
|空Editor|native_library_misses_total (median)|248.000000|247.000000|247.000000|0.40%|
|9 Cube|native_record_cpu_ms (p50)|4.101650|3.929350|4.064950|0.90%|
|9 Cube|descriptor_cpu_ms (p50)|0.135950|0.086350|0.090000|51.06%|
|9 Cube|private_commit_bytes (maximum)|5.587986|4.707287|5.027851|11.14%|
|9 Cube|touches (median)|143.000000|128.000000|128.000000|11.72%|
|9 Cube|transition_barriers (median)|87.000000|86.000000|86.000000|1.16%|
|9 Cube|pso_compiles_total (median)|258.000000|257.000000|257.000000|0.39%|
|9 Cube|native_library_misses_total (median)|250.000000|249.000000|249.000000|0.40%|
|65-pass Compute|private_commit_bytes (maximum)|1.007664|0.937031|0.974216|3.43%|
|65-pass Compute|gpu_usage_bytes (maximum)|0.053970|0.048420|0.048420|11.46%|
|65-pass Compute|queue_entries (median)|68.000000|57.000000|57.000000|19.30%|
|65-pass Compute|queue_peak (median)|68.000000|57.000000|57.000000|19.30%|
|65-pass Compute|pso_compiles_total (median)|143.000000|141.000000|142.000000|0.70%|
|65-pass Compute|native_library_misses_total (median)|141.000000|139.000000|140.000000|0.71%|
|Resize/Churn|private_commit_bytes (maximum)|1.009987|0.939369|0.946964|6.66%|
|Resize/Churn|gpu_usage_bytes (maximum)|0.055679|0.050129|0.050129|11.07%|
|Resize/Churn|pso_compiles_total (median)|143.000000|141.000000|141.000000|1.42%|
|Resize/Churn|native_library_misses_total (median)|141.000000|139.000000|139.000000|1.44%|

冻结指标及Profiler比较共138项：113 PASS / 25 FAIL。比较脚本exit=1，FAIL保留原JSON/CSV及所有原始失败文本。

## Evidence paths and version boundaries

- Historical M1..M7 raw comparison subdirectories: M1/2026-10-31/formal-v2, M2/2026-10-31/formal,
  M3/2026-11-01/formal, M4/2026-11-01/formal, M5/2026-11-01/formal-final,
  M6/2026-11-01/formal-abi, M7/2026-11-01/formal-presented (all under F:/AiluEngine/TestArtifacts/RHI_Rebuild).
  Exact paths/source context remain in the unmodified owning progress; these are lookup hints, not local-availability assertions.
- Latest root: F:/AiluEngine/TestArtifacts/RHI_Rebuild/Performance/2026-11-03/final-m15-01.
  Frozen JSON: m0-frozen-performance-summary.json; raw comparison: performance-comparison.json/.csv, independent-audit.json.
- Latest Engine SHA256 A0EEAFD34C54A23D2414CEA6CB050ECA468F9AF384E4DC3EFA30BBE0F11E9054;
  Editor 8F09E761E467F2C7B8B7945B99CACB8FD46DA1551F62D885D6CCE40B5F8BEEF2;
  RhiValidation 1EB585E8E4C90CD147339A27A64F3A6EA196DD1CC5D40C286B6555CD3A943836.
- Failed attempts retained in source report: two 3D foreground refusals; first Compute exclusive-capture conflict before sampling.
  PERF probes establish only per-frame message scope, not full-process complete_message_evidence. No failures are discarded by speed.
- Complete line-numbered extraction of historical performance/FAIL references: artifact inventory/rhi-progress-extract.md.
  This preserves intermediate failures as well as final debt without pretending every absent raw report has been reproduced.
- Current GTX1050/Win10 host is INCOMPARABLE with RTX5070/Win11 timings; the old comparator must not be invoked to claim closure.
  Local replay serves tool/correctness/contract auditing and creates a separate Debug observation set.
