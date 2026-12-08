# M5 — Matched performance outcome

Status: PASSED within the measurement scopes below. Feature default remains **false**.
ART: `F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01`.

## Baseline / method

Same optimized Release06 Engine `c99aeb84ef363be98d0a8bd8722d6cdb5367c9afe114f3796afdcc11757af7b7` and
EditorTestHarness `3e471a69de065c393ef4387f2c22f08b31671964988078061bdad17fe7fb2a4f`; profiler/Tracy/debug layer/PIX off.
Each main series uses180 warmup frames,1000 exact measured sources, three alternating cap1/cap2 pairs, Graphics Jobs on and unchanged4k-draw fixture/camera.
Normal target768x384; GPU pressure4096x2048 with the same aspect. Offscreen has no Present/HWND; VSync uses actual owned foreground windows.
One additional trace-on pair is diagnostic only:26 accepted processes total,26000 measured frames. Optional optimized Jobs-off series is NOT_RUN;
Debug Jobs-off1000-frame correctness and overlap passed separately.

| Formal series | cap2/cap1 CPU-completion throughput change, three pairs | Mean |
| --- | --- | ---: |
| CPU-present | +2.0723%, -0.9446%, +7.5827% | +2.9034% |
| CPU-offscreen | +4.8055%, -3.6727%, +10.6965% | +3.9431% |
| GPU pressure | -0.4908%, -0.9944%, +0.3947% | -0.3635% |
| Foreground VSync | +4.2031%, +7.1176%, +4.4928% | +5.2712% |

These are finite paired CPU-completion observations, not physical presentation FPS or a robust general acceleration claim. CPU series cross zero;
no best-run selection or significance claim is made. All per-run mean/p50/p95/p99, waits, record/submit, special-drain differences and raw references
are in [the full report](F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01/M5-PERFORMANCE-FINAL-02.md) and its JSON sibling.

## Overlap / cost / memory

- Release trace cap2 has635/999 positive different-TID explicit frontend-work/prior nonterminal backend intersections; cap1 has0. Overlap p50 is
  0.0005ms, mean0.038993ms, max1.3118ms. Recorded waits are subtracted; remaining wall scopes can include uninstrumented blocking or descheduling.
  This proves scoped native intersections, not sampled CPU utilization. Earlier Debug work intersections were larger and are not Release speedup evidence.
- GPU-pressure DIRECT intervals track approximately11.8ms CPU intervals, with slot-GPU waits approximately3.8–4.9ms; all GPU external wait counts are0.
  At nearly flat throughput, cap2 increases the logic-to-terminal CPU-return proxy p50 by4.0284–4.7305ms and p95 by3.3456–5.0134ms.
  CPU-completion p95 rises from12.51–13.30ms to15.37–16.37ms. The DIRECT interval includes queue holes and is not GPU busy.
- All26 runs have17 sparse Main memory observations:546 pool time series have constant capacity throughout, identical first/last and last-three values.
  DXGI-local first-to-last changes are0..+3MiB; private commit changes are-12.59..+4.55MiB. Logical pools, backing, DXGI and process memory are separate
  overlapping domains and are never summed. This finite warmed window and the native1000-frame allocator/upload plateau do not certify long-term leak freedom.
- All observed cap1 CPU-occupied peaks are1, cap2 peaks2; three GPU slots, ordered actual fences, source/slot/epoch/GPU correspondence and ordered Worker
  consumption pass. No silent dropped samples/overflow/pending tail. Physical input-to-photon latency is unmeasured; foreground is observed at1Hz.

## Provenance / preserved failures

[Final JSON](F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01/M5-PERFORMANCE-FINAL-02.json) binds299 consumed evidence files.
Only VSync09 uses the exact audited foreground-only Python update:fd10632b…→f11de288…;22 offline contracts and normalized full-module AST prove
nonforeground behavior unchanged. All Engine/Host/C++/shader/fixture and bundled SDK bytes remain matched. Actual global NVIDIA OTA plugins logged
version2.14.16/path134672 consistently; historical OTA DLL bytes were not captured per run. Current three DLL/mapping pre/post hashes match, which does
not manufacture historical byte proof. See `m5-performance-sdk-runtime-log-audit.json` and `m5-ota-shared-state-{preflight-01,post-vsync09}.json`.

Original VSync05 no-foreground,06 SDK empty shared OTA mapping,07 disk and08 CPUidle preflight failures remain unchanged and excluded. No native ran
for07/08. The first offline final report FAILED on an overstrict diff-hunk parser; corrected fresh02 passes without changing raw performance data.
Final VSync09 restores8GiB reserve, increases cache budget to128MiB/process and retains strict disk/CPU/process/window/SDK/error gates.
Historical393-copy deduplication was explicitly authorized; hashes/paths and metadata audit are preserved. No further historical cleanup was performed.

## Decision / known follow-ups

Keep `_enable_inter_frame_streaming=false`. Opt-in capacity2 is correct within [the validation index](m5-validation.md), but general benefit is inconsistent,
GPU-bound latency costs are measurable, and physical latency/global long-term memory/full SDK quality remain unverified. Future optimization or default-on
requires a separate decision; this task adds no thread, GPU queue, slot or deeper CPU queue. No main-workspace updates, merge or push were performed.
