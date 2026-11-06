# M0 measurement contract — 2026-11-05

Audit source SHA `49e7139483ac46ed33c111154eeb537bf0cff502`; source/binary deltas and acceptance live in progress.md.
Contract helpers in `Test/BenchmarkMeasurementContract.py` implement only legacy unit normalization and identity rejection; they are not an M1 runner.

## Field definitions

| Metric / existing source | Unit | Scope / collection | Frame/fence identity | Availability / interpretation |
| --- | --- | --- | --- | --- |
| cpu_frame_wall_ms (target) | ms | monotonic frame boundary to next boundary, including designated Present and waits; no sum of thread zones | real engine frame, boundary definition/version required | unavailable as an accepted production metric in M0 |
| cpu_frame_ms / D3DValidationFrame | ms | Begin steady_clock after first timestamp submit/snapshots to End entry; excludes trailing timestamp submit, readback wait, snapshots and golden IO | explicit probe frame, not automatically engine frame | raw serialized Debug probe; Editor brackets Tick via before/after callbacks, Compute brackets begin/record/submit/end; not total application frame wall |
| cpu_main_work_ms / cpu_render_work_ms (target) | ms | thread ID + named inclusive/exclusive scope required; profiler zones include nested scopes/waits | engine frame + thread ID; parallel overlaps retained | only diagnostic inclusive CPU profile events exist; cannot add Main+Render+GPU |
| Application::Render / profile.csv | ms | inclusive CPU scope on serialized main thread in old Editor baseline | profiler frame_index, separate from probe frame counter | diagnostic; analyzer groups available blocks; does not prove GPU busy or exclusive render work |
| cpu_wait_ms (target) | ms | distinguish render join, GPU fence, main wait, Present by scope/thread | actual frame + wait kind | unified field unavailable; existing wait zones diagnostic |
| record_wait_ms / submission_stats | ms | worker join wall time; help time may execute jobs; remaining time includes scheduling/search/yield | last published RenderingStates snapshot, no wire frame ID | diagnostic; record_wait_help_ms overlaps it |
| cpu_rg_record_ms / CpuRenderRecordingTimeMs | ms | steady_clock across RenderGraph Execute frontend command pass loop; graph-summed for published frame, inclusive profile/capture overhead | RenderingStates snapshot; probe row may consume the last Reset snapshot, not independently tagged current graph | raw frontend diagnostic; compile and later native replay are different scopes |
| cpu_render_recording_us / Automation | us (wire), normalized ms | same snapshot, `u64(ms * 1000.f)` truncation | no engine frame ID in current response | accurate unit alias; integer truncation plus original f32 multiplication precision |
| cpu_render_recording_ms / Automation | us despite name | identical legacy integer preserved byte-for-value; normalize by /1000 | same as alias | legacy_ambiguous, deprecated name; never read as literal ms |
| native_record_cpu_ms / CommandRecordingTimeMs | ms | native command recording statistics; may sum multiple recordings and contain PSO wait | RenderingStates snapshot | diagnostic work sum, not parallel critical path |
| gpu_queue_frame_ms / D3DValidationFrame | ms | timestamp 0 submit before frame and timestamp 1/Resolve after; queue interval can include idle/Present/CPU feeding gaps | validation queue, explicit probe frame, ending submission Fence awaited before Map; completed >= submitted | accepted raw serialized queue elapsed if correctness PASS; not GPU busy sum; queue ID/LUID not serialized in old CSV |
| gpu_pass_elapsed_ms (target) | ms | named pass start/end timestamp from same queue | engine+GPU frame, queue/pass/submit, query completion required | unavailable as accepted benchmark evidence in M0 |
| render.gpu_timings / D3DGPUTimer | ms | GetAverageMS exponential smoothing: 0.95 previous + 0.05 latest | timer ID + backbuffer slot; no explicit per-result frame/Fence association | diagnostic_only; never formal raw sample |
| draws / dispatches / PSO binds etc. | count | command-local accumulation then existing RenderingStates aggregation; Reset copies render to display then zeros live prefix | snapshot from last Reset, no attached frame token | serialized fixture only for trustworthy alignment; do not assume arbitrary worker shared writes safe |
| submits / submit_cpu_ms / queue_resolve_cpu_ms | count / ms | native validation counter deltas, before/after excludes probe end submit | probe frame / serialized queue | empty when statistics OFF; null+reason in future normalized data |
| ring/descriptor/state counters | count / ms | deltas or cumulative/gauge according to old field; descriptor CPU includes inside-lock lookup/copy/reserve, excludes outer lock wait | serial probe; cumulative counters retain lifetime scope | OFF means unavailable; queue_entries != active resource count |
| working_set_bytes / process_peak_working_set_bytes | bytes | GetProcessMemoryInfo WorkingSetSize / process lifetime PeakWorkingSetSize | probe End, snapshot after Fence; peak can include startup | process physical RSS versus process historical peak; not frame allocation cost |
| private_commit_bytes | bytes | PROCESS_MEMORY_COUNTERS_EX PrivateUsage | same snapshot | private commit, not physical RSS; increase alone is not leak proof |
| gpu_usage_bytes / gpu_budget_bytes | bytes | adapter QueryVideoMemoryInfo LOCAL CurrentUsage / Budget | selected device adapter at probe End | process local-segment usage versus OS budget; not total physical VRAM capacity or pass allocations |

`us` appears only for the explicit compatibility wire field. Normalized timing is always ms; missing data is null plus reason, never fabricated zero.
Genuine zero-duration optional work may be valid; old analyzer requires core frame/queue/memory fields strictly positive.
TimeMgr::s_delta_time is a seconds-valued tick-to-tick clock interval; its smoothed/scaled alternatives and Application's fixed simulation delta
must not be substituted for a declared monotonic frame-wall measurement.

## Timer and instrumentation audit

D3DGPUTimer::Stop resolves two queries into `CurBackbufIndex` offset. EndFrame maps a range for that slot but memcpy uses the mapped base pointer
without applying readBackBaseOffset (Map read ranges are not pointer offsets). It neither validates query generation nor waits a result-specific Fence.
Timer IDs must not be reused within a frame by documented API intent, but the class has no generation/validity enforcement. EndFrame updates all slots,
including unused/stale pairs; reversed subtraction can underflow before averaging, while GetElapsedMS instead returns zero on reversed values.
Therefore even GetElapsedMS is diagnostic_only. M0 documents these defects; a timer rewrite is outside scope. M3 must use explicit result identity and completion.

D3DValidationFrame is a separate Debug-only tooling owner. It checks serialized rendering, submits begin/end queries on the validation queue, waits for the
actual end submission before mapping, and rejects reversed timestamps. It writes/flushed CSV and waits every frame, so it perturbs the following frame.
Native whole-process message capture hands off exclusivity to this probe for PERF cases; result complete_message_evidence=false is not a zero-error proof
for initialization/Shader preparation/shutdown. Correctness claims must distinguish exact pixel/Fence/probe scope and overall unavailable message coverage.

CPUProfileBlock may emit both Tracy zones and built-in events. Built-in Begin/End/hierarchy collection locks shared mutexes, looks up/recycles/grows slots,
and record mode keeps queues/history. Tracy still constructs scopes/name data even when recording state changes. Profiling can alter CPU load and scheduling.
Runtime NoStatistics disables only added RHI/descriptor counters: it does **not** turn off profiler, Tracy, timestamp probes or readback synchronization.
Future overhead study requires same optimized workload in four separately fingerprinted configurations (both, built-in only, Tracy only, neither), plus capture
ON/OFF and unchanged correctness/work counts. No compile-flag/default toggles or overhead causality claims are made by M0.

## Validity, statistics and comparability

- Correctness first: invalid numeric/count/order/warmup/Fence/golden/Shader/validation data => INVALID measurement, preserving raw row and reason.
  Tool launch/timeout/device loss/unavailable device => FAIL/BLOCKED with actual exit and stage. SKIPPED requires explicit unsupported reason.
- Existing analyzer FAIL is preserved verbatim; new consumer must never publish its aggregate metrics as accepted performance PASS.
  Legacy analyzer does not drop anomalies; its sample denominator is all structurally readable rows at indexes >= warmup. Malformed rows are skipped with FAIL.
- New target quantiles: sorted linear interpolation `(n-1)*q`, median P50, P95/P99, min/max/mean, sample/invalid counts and fixed warmup.
  RHI existing P95 matches this; profile helper uses nearest-rank and must retain its method label. No silent conversion of old summaries.
- Three independent ON runs plus OFF control, fixed counts/order/exclusion rules; retain all failed attempts. OFF single-run difference is descriptive only.
- Identity gate before numeric comparison: case/workload/Shader version; build/compiler; CPU/OS/GPU name+LUID/driver; power/clock policy;
  size/VSync/frame limit/thread/window mode; statistics/profiler/Tracy/debug/GBV/PIX. Missing fields, UNKNOWN or mismatch => INCOMPARABLE with field reasons.
  Git SHA is recorded but may differ for intentional candidates; source/binary/config hashes must identify each side. A new LUID missing from both does not match.
- Fixed camera/seed/assets/scene/version and completed draw/pass/entity counts are required workload evidence. Actual foreground/size/clock/load uncertainty
  remains a limitation even if launch identity matches. Historic RTX5070/Win11 measurements are INCOMPARABLE with this GTX1050/Win10 host.
- Old CompareRhiPerformance remains a narrow frozen Debug comparator, unchanged; require an external identity gate before interpreting it on new captures.

## Minimal compatible change and tests

AutomationCaptureService computes microseconds once and emits both names from the same AutomationValue; no old value/type/rounding changes.
Caller scan found only historical documentation using the old name, already dividing by 1000; no repository executable client requires migration.
`BenchmarkMeasurementContractTests.py` tests alias conversion/conflict, real legacy analyzer positive control, NaN/Inf/negative/zero rejection,
frame/warmup/Fence rejection, linear quantiles and identity mismatches/missing metadata. Fixtures are synthetic parser inputs, never real benchmark evidence.
Red/green logs and actual command exits are under the M0 artifact root. M1 must add broader schema validation rather than treating these helpers as a runner.
