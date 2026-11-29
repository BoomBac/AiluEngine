# M1 — stable motion publication and useful volume density display

## Implementation

Reuse the current same-layout drawer/RTs. Camera/XYZ/gain updates change desired values without invalidating the source generation; callbacks snapshot view
constants by value and publish their actual frame. Hard source/access/mip/mode/extent changes retain cancellation guards and never show old pixels as a new source.
Add density gain only at the integration extinction calculation. Keep source RGB, slice display, raw CPU images and exact integer sidecars intact.
Expose the gain in a native right-pane row, with freeze/captured mode restrictions and matching Light/Dark geometry.

## Acceptance Criteria / Tests

- Known uniform native scale100 integral matches an independent exponential oracle; gain1 retains old M1/Volume results and raw captured alpha is unchanged.
- Continuous soft camera updates keep the ready target pointer/frame until replacement; hard mode/source changes invalidate correctly and Freeze still holds.
- Actual native held drag and wheel sequences sample readiness/frame/ROI during motion, report sample rate and engine-frame gaps, and save real presented frames.
  No wait-until-stationary-only proxy and no screenshot helper that moves the pointer during a held drag.
- Real Fog Volume at explicit gain100 becomes visible; exercise gain selection/reset, exact raw picks, both themes and 2D regression as needed.
- Main/private source parity, parallel baseline hashes, normal owned-process exit and retained failed runs are required before completion.

## Validation / Outcomes

Accepted 2026-11-29. Artifact root: F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261129-volume-motion-01.

| Gate | Result / evidence |
| --- | --- |
| Before-motion reproduction | FAIL as expected: drag12 samples /22 pre-post publication gaps /7 uniform ROI; wheel16 /2 gaps /5 uniform ROI. `baseline-orbit-01`. |
| Main/private Debug | PASS, consolidated Editor/RhiValidation and private Editor builds; `main-build-01-result.json`, `private-build-01-result.json`. |
| Native known-source GPU | PASS: 34 graph cases; 13 projection cases; density100 exponential reference, 16 soft camera/coordinate/gain updates and hard invalidation; `volume-native-02/native/volume-live.json`. |
| Raw values / fence / history | PASS: 68 original retained volumes, plus 2 gain-test volumes /16 exact voxels; no raw-value changes, later overwrite and real fence checks retained. |
| Original volume regression | PASS: all28 cases, 252 RGB +84 alpha comparisons, D3D errors0; `volume-regression-01/native/volume-preview-audit.json`. |
| After continuous input | PASS: eight 2-second Orbit/Volume ×RGBA/Alpha ×drag/wheel series, 118 active samples, 0 publication gaps, 0 uniform ROI, advancing frames and stable geometry; `fixed-motion-01`. |
| Gain / captured / themes | PASS: 1x/10x/100x/1000x real PNGs after source-frame advancement; Freeze locks gain, Captured raw picks unchanged; 12 controls share Light/Dark geometry; `fixed-controls-01`. |
| 2D regression | PASS: ToneMappedColor/R32Uint hover/lock/navigation/channel/theme paths after 3D; `2d-regression-ui-01`. |
| Provenance / cleanup | PASS: affected-source parity10/10; previous unrelated changes preserved; both owned Editors normal exit0, leases released; `final-validation.json`. |

Primary inspected actual blank baseline and fixed held-motion Orbit/Volume PNGs, gain100 visible Volume and final paired themes. Offline analysis retains
adjacent ROI RMS/P99/worst pairs and source-frame gaps in `temporal-and-gain-analysis.json`; expected camera motion contributes to RMS and is not itself flicker.
Post-fix capture sampled6.5–7.56 times/s. Input requested8ms mouse movement but actual event rates were lower due native processing; timestamps/event counts
are preserved, including events during grabs. The sequence is sampled presented-window evidence, not an every-GPU-frame video or a frame-time benchmark.

The first attempted GPU run was not executed while another parallel GPU process held the resource; the next fresh run passed. No parallel process was stopped.
The copied parallel-baseline file belongs to the preceding milestone: the user's newer shared dock layout predates this task baseline and was preserved;
it was not reset to force9/9 equality. All evidence, including the failed baseline and prior host binaries/PDBs/source, remains available.

Remaining limits: normalized unit-box debug integration, fixed32-step nonuniform approximation and finite sampling coverage. Density gain is an explicit display
transfer and never a scene/fog parameter or a claim of world-space physical calibration. No commit/push or shared Editor launch.
