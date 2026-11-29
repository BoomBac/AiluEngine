# M1 — rendering correctness

## Implementation

Correct premultiplied-over color/alpha, draw one exit face independent of winding order, match actual mesh bounds and texture coordinates, use explicit mip,
retain HDR/negative RGB in a production float target, and use bounded fixed-step midpoint integration without the 0.95 early cutoff.
Tint alpha scales both premultiplied color and opacity. Slice geometry/UVW use one positive XYZ convention. Cumulative transmittance input has a raw-slice
capability gate; the old fog shortcut uses the raw source-function/extinction field and checks the feature/source pointers.

## Acceptance Criteria / Tests

Preserve the independent uniform-volume analytic oracle and previous failed runs. Test both camera signs, all axes and an interior camera; native source upload
and shaders must be ready before draws. Correct final target alpha is one over an opaque background. Exercise explicit mip, actual production HDR/negative RGB,
high density and slice-coordinate ramps. Density-zero and slice baselines remain positive controls. Setup/readback failures are INCOMPLETE.
Run focused checks then cmake --build --preset build-debug; pass native VOLUME-PREVIEW-AUDIT with zero D3D errors before migration.

## Validation / Outcome

Accepted 2026-11-28. Consolidated Debug Editor/RhiValidation build passed. Native02 passed all 28 independent cases,
252 RGB and 84 alpha comparisons, with zero setup failures and zero D3D debug errors. The first native run is retained (27/28):
two nearest-neighbor probes on an ideal texel boundary were corrected by moving only the test cameras off that boundary;
the strict ray/plane and floor-coordinate oracle and tolerances were unchanged. Nonuniform density remains a fixed-32-step debug approximation.
Evidence: F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261128-volume-fix-migrate-01/m1-native-02/native/volume-preview-audit.json.
