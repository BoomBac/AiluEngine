# M2 — Analyzer integration (gated on M1)

## Implementation

Reuse the corrected renderer for Live orbit slices/volume at the selected exact Before/After boundary. Match request generation and existing preview arbitration;
do not use the legacy global AddOutputPass wrapper or resolve transient textures from UI. Provide XYZ planar typed views, mip and voxel indices in the right pane.
Retain complete 3D mip CPU images through the existing readback fence; budget volume, one extracted plane and its retained RGBA32F upload backing,
with exact integer sidecars. The legacy Texture2D upload backing remains owned after upload, so it is included rather than treated as transient.
Historical preview exposes XYZ planes and source XYZ picks; it does not pretend a projection or integral identifies one voxel. Keep array_slice=0 for 3D.
Planar presentation is opaque: data alpha remains available to alpha-channel display and raw picking but is not reused as UI coverage for density textures.
Remove Texture3DView and Show3DTexture after integration; migrate old serialized layout leaves before reflection construction, preserving unrelated layout.
Reuse a ResourceMgr-owned `blit_volume` shader asset for the three typed planes, with private material instances per observer. Keep the original Blit byte-identical
to the accepted integer/BC implementation and leave the packed shader/pass hash ABI intact. Skip observer lookup work when there are no observers.
The right-pane default orbit camera frames the unit cube from (-1.25,0.845,1.87); Reset uses the same camera. Projection guidance is visible before hover.

## Acceptance Criteria / Tests

CPU known-pattern 3D strides/XYZ/mips/thumbnail/budgets/int32 checks; native GPU exact boundary and projection/slice correctness plus existing integer/BC regressions.
Native controls exercise orbit/reset, plane/mip/index selection, capture/pick, navigation and Light/Dark screenshots in a fully private Editor source/resource host.
Legacy layout migration handles standalone/tab/split/duplicates idempotently without missing-type placeholders or global resets. Normal codegen removes old type.
Verify parallel baseline hashes and close only owned processes. Archive this plan only after both milestones pass.

## Validation / Outcomes

Accepted 2026-11-28. Evidence root: `F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261128-volume-fix-migrate-01`.

| Gate | Result | Evidence under that root |
| --- | --- | --- |
| Main/private Debug build | PASS; final Engine/Rhi build05, Editor framing build06 | `m2-main-build-05-result.json`, `m2-main-build-06-result.json`, `m2-private-build-06-result.json` |
| CPU volume/stride/XYZ/int32/budget | PASS, 2059 checks | `m2-CapturedTextureImageSmoke-01.log` |
| Serialized layout compatibility | PASS, 75 checks | `m2-GraphicsAnalyzerLayoutSmoke-01.log` |
| Existing model/canvas | PASS, 168 / 4495 checks | `m2-cpu-results-01.json` |
| Live/captured 3D numerical gate | PASS, 34 graph cases, 68 Live + 68 Captured, 1020 exact voxel picks | `m2-volume-native-05/native/volume-live.json` |
| Projection/semantic/freeze/lifetime | PASS, 10 cases; real fence gate, later physical overwrite and immutable CPU values | `m2-volume-native-05/native/volume-projection-cases.csv`, `m2-volume-native-05/native/volume-live.json` |
| M1 rendering regression | PASS, 28 cases, 252 RGB + 84 alpha comparisons | `m2-m1-regression-01/native/volume-preview-audit.json` |
| 2D formats / arrays / cube faces | PASS, 56 images, 2336 texels | `m2-format-regression-01/native/format-preview.json` |
| Integer / BC regression | PASS, 21 integer + 14 BC formats; 40 cases, 2944 exact integer components | `m2-integer-bc-regression-01/native/integer-bc.json` |
| Capture lifecycle regression | PASS, 344 checks / 43 images, before/after/cancel/pool reuse | `m2-capture-regression-02/native/captured-texture.json` |
| Real Fog controls / captured voxel UI | PASS, actual XYZ limits, orbit/wheel/reset/freeze, raw/T admission and 11-control paired themes | `m2-volume-ui-02/result.json` |
| Real Volume Alpha display | PASS, native channel change and RGBA restoration | `m2-volume-alpha-ui-03/result.json` |
| 3D to 2D pixel-pick regression | PASS, real ToneMappedColor and R32Uint surface identity; hover/lock/jitter/navigation/channels/paired themes | `m2-2d-pick-ui-01/result.json` |
| Legacy startup and cleanup | PASS, Analyzer id34 retained, 14 unrelated relative layouts preserved; both private Editors exited normally | `m2-native-layout-relative-check.json`, `final-native-layout-control-and-cleanup.json` |
| Final provenance and preservation | PASS, product parity 74/74, unrelated/configuration hashes 9/9, owned Editors alive 0 | `final-validation.json`, `final-visual-review.json` |

All native GPU gates recorded zero D3D errors using callback capture; GPU-based validation was disabled. Real Fog textures have one mip, so UI multi-mip
interaction is explicitly N/A there; independent GPU cases verify the noncubic 8x4x2 source and mip0/mip1/1x1x1 tail in serial and worker recording modes.

Primary inspected actual final orbit, Volume Alpha and Light/Dark presented PNGs, including the captured XYZ and final 2D integer workbench. The default
camera was pulled closer after the first visual review. The real Fog fixture's low integrated opacity can make its 0EV RGBA projection nearly match the
background; Alpha reveals the volume geometry/opacity. This observation does not replace the known-source numerical oracle or certify nonuniform convergence.

The initial strict persisted-layout comparison is retained: OS automatic window placement and normal startup's Scene/Game leaf-ID recreation differ from
serialized input. A second normal startup with no legacy leaf independently reproduced those effects, while Analyzer id34, parentage and relative geometry
stayed unchanged. Pure serialized migration tests check exact identity/geometry preservation without those runtime lifecycle effects.

Historical failures are retained in progress.md and the earlier audit. Current scope excludes MSAA/3D BC/depth preview, historical GPU volume integration,
physical world-space reconstruction of fog and a convergence claim for the fixed 32-step nonuniform-density approximation. No commit or push.
