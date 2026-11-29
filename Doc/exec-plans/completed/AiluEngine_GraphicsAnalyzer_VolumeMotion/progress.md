# Progress

## Current Milestone / Progress

M1 complete and accepted on 2026-11-29. User-confirmed right-pane orbit flicker and gray/black Volume visibility repaired and verified.

## Decision Log

- Do not clear the published image or cancel every in-flight camera pose within the same source/layout. Preserve actual frame provenance, not a fabricated ready flag.
- Engine density gain defaults1; the explicit UI debug gain defaults100 and supports1/10/100/1000. Raw source/captured values stay unchanged.
- Native input validation must sample during continuous motion; waiting for Ready after the drag hid the prior regression.

## Surprises & Discoveries

- Camera setter resets drawer/target and invalidates every event, so continuous motion can both expose null and starve publication.
- Fog stores source RGB/extinction A; low opacity in a unit box is not evidence of a wrong source. Gain is a labeled debug transfer setting.
- Source audit found normal per-command depth clear and orbit pitch below the helper's up-vector switch; neither is established as this flicker cause.

## Validation / Blockers

Baseline native motion FAIL reproduced: held drag 12 samples / 22 before-after publication gaps / 7 uniform-ROI samples; wheel 16 samples / 2 gaps.
Geometry stayed constant. Baseline captured real PNGs during motion, not only after release. Evidence baseline-orbit-01 retains all failures.
Main/private build-debug PASS. Native VOLUME-PREVIEW PASS: 34 graph cases, 13 projection cases, 16 soft updates, hard invalidation, scale100 exponential
oracle and 2 raw volumes / 16 voxel checks unchanged; D3D errors0. Original Volume audit28 cases also PASS.
Fixed native eight-series motion PASS: 118 active samples, 0 publication gaps, 0 uniform ROI, advancing source frames and stable geometry.
Captured XYZ / Freeze / four density settings / 12-control Light/Dark geometry PASS. 2D color/uint pixel-pick regression PASS.
Primary inspected actual baseline blank and fixed moving Orbit/Volume PNGs plus both final themes. Motion sampling was 6.5–7.56 samples/s after fix;
source-frame gaps are retained (these are not consecutive GPU frames or a performance benchmark).
Prior accepted private binaries, PDBs and affected source files preserved under this task's baseline directory. No blocker established.
Final modified-source parity10/10. Eight unrelated hashes match the preceding task checkpoint; the shared dock layout was updated before this task's
baseline timestamp and is retained, rather than restored to that stale checkpoint. main_widget.json and parallel source/doc changes remain untouched.
Both owned Editors exited normally (code0), Desktop leases released and owned processes alive0. final-validation.json records all gates.

## Next Step / Outcomes

Accepted and ready for archive. Runtime contracts updated in render-graph and editor-runtime-boundary. No commit or push.
