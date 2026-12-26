# Native GPU snowfall / precipitation exposure — 2026-12-26

BoomBac RTX 5070, DX12 Debug, 1280x720 native isolated GameCamera fixture. Same late-cache-fix Engine/Editor binary for all final captures. Source scene SHA256 a4c6d2e9540f0ab0547b5dd709ecdc5d2a9a5bbe13c363cf95223b071deacf32 unchanged. No accumulated snow, no edits to user map, no GPU path when effective snowfall is zero.

| Case / weather | Candidates (median) | GPU scene generate(ms) | GPU view draw(ms) | CPU signature(ms) | Active logical bytes |
|---|---:|---:|---:|---:|---:|
| Courtyard LightSnow | 15,536 | .00643 | .00933 | .02010 | 2,187,284 |
| Courtyard ReverseWind | 15,504 | .00615 | .00926 | .02015 | 2,187,284 |
| Courtyard Blizzard | 15,472 | .00591 | .00949 | .02040 | 2,187,284 |
| Roof LightSnow | 15,424 | .00757 | .00920 | .00960 | 2,187,284 |
| Roof Blizzard | 15,584 | .00735 | .00940 | .01020 | 2,187,284 |
| Two camera fixture Blizzard (sequential) | 15,568 | .00939 | .00909 | .01995 | 2,187,284 |

Eight observations per stage; GPU RPC timing is a rolling sampled pass statistic, not a separate release benchmark. Candidate count is lattice capacity for a frame, not visible particle count; stable hash scales visible density. Timings do not establish high-coverage full-screen overdraw cost. Active logical allocation is not resident VRAM; domain owners can retain capacity on stop. Clear/Stop have zero generation, draw, candidates, rebuild and active logical bytes; retained rolling GPU names are not execution proof.

First raster replay reported .07411ms courtyard, .12147ms small roof and .06026ms two-camera fixture; these are single rolling timing observations, not percentile benchmarks. All 72 steady enabled samples across three scenes/three snow or wind states had zero cache rebuilds. Initial every-frame rebuild traced to per-frame transform revision; the repaired signature visits 26 actual courtyard submeshes (5 roof diagnostic): exact world transform and geometry identity/revision with domain overlap. Small camera +0.5m stays cached. +8.5m crosses the 8m anchor, shared atlas region valid mask exactly matches, max height error 2.3841858e-7m. Moving diagnostic roof upward 1m alters exactly 256 roof-top texels by 1m, unrelated geometry unchanged. Actual R32F atlas and GPU readback validate mask; final warm native smoke 14,592 slots, 12,839 visible, 0 maximum expected-vs-actual alpha error. 0 D3D errors/unclassified warnings (44 classified warnings). DX12 normal and reversed-Z source/DXC compile, Debug build and CPU regressions; no claim for Vulkan/GTX1050 or physical resident memory. Two sequential explicit camera views completed, but simultaneous two-view draw was not directly sampled. Editor process ended deliberately after RPC completion, graceful teardown not tested.

Data: F:/AiluEngine/TestArtifacts/SnowfallExposure_20261226/Delivery/Snowfall_NativeMetrics.csv + JSON, native map/frames, same-task warm smoke logs. Original map SHA rechecked after all tests.
