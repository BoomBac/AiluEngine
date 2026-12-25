# M4 beam contrast trial — 2026-12-22

## Fixture / scope
- CY017669 GTX 1050 DX12, original `SharedCloudTransmittance_Backlight.almap`, camera [3600,300,1600], forward [0,.173648,.984808], 768×432. Original map hash unchanged: `1A4C9579F808A8C12B3EB9DECA1328DC8EC029C02075090837B9232136492F81`.
- Medium sweep uses prior Debug Editor 17:24:33, exact same shader resource content as current master; six native GameView/SceneView arms. Resolution sweep uses newly built Debug Editor 18:01:25, including RenderingData isolation and viewport region pick. No cloud geometry, coverage, extinction density, camera or source scene edits. Scratch fixtures use shared physical atmospheric coefficients, M4 on, surface cloud shadow off, unified cloud sun scattering on, Rayleigh scale 1 and Mie scale-height 1.2km.
- `VolumetricClouds.cpp` opt-in `AILU_M4_TEST_ATLAS_RESOLUTION={128,256,512}` and `AILU_M4_TEST_PREFIX_RESOLUTION=192x108`; default footprint 32.768km, atlas 128², prefix 96×54×64 unchanged. Prefix dispatch uses actual texture sizes. Added direct missing `Render/RenderConstants.h` include in `ShadowSystem.h` after the previous RenderingData isolation. Full Debug Editor build succeeded on second incremental attempt.

## Medium independently varied (35° original sun)
- Scale 1 / 3 / 6 at SSA .47594; then 6/.9; then g .8→.7; then air cloud shadow off at 6/.9/.8. Original cloud shape/physical camera settings fixed. Increasing aerosols or widening phase changes overall halo/air brightness but not distinct shaft. At 6/.9 ON vs OFF display luma mean signed difference .013135, P95 .042020, max .096624; 24.93% of pixels differ by >.02. This is post-tonemap output, not absolute HDR scattering radiance. Second scene view outside weather has essentially no shadow effect, as expected.

## Resolution and geometry
Offscreen new editor, 64 valid hardware interval frames per arm after warmup. GPU DIRECT interval is not pure device busy; named pass timing is a rolling runtime statistic, collected when available. Baseline first-run interval 50.16ms, repeat 53.42ms. Capture frames differ due asynchronous warm-up; fixed scene and camera, no wind change, small residual temporal noise. Early high-resolution yaw capture had missing clouds and was discarded; retry frame 192 and baseline repeat frame 246 both show clouds.

| Case | DIRECT median ms | Atmosphere integrate ms | Solar atlas ms | Mean abs display luma vs matching baseline | P95 abs |
|---|---:|---:|---:|---:|---:|
| 35° 128² / 96×54 | 50.16 / 53.42 | 3.01 | 4.96 | — | — |
| 35° 256² / 96×54 | 54.39 | unavailable | unavailable | .00256 | .00841 |
| 35° 512² / 96×54 | 57.08 | 2.81 | 12.32 | .00253 | .00841 |
| 35° 128² / 192×108 | 59.08 | 11.55 | 4.98 | .00259 | .00841 |
| 10° 128² / 96×54 | 60.57 | 2.91 | 15.49 | — | — |
| 10° 256² / 96×54 | 66.34 | 2.86 | 21.74 | .000092 | 0 |
| 10° 128² / 192×108 | 69.20 | 11.13 | 15.58 | .00203 | .00728 |
| 10° air cloud shadow OFF | 61.36 | 2.91 | 15.98 | .04336 | .14644 |
| 10° azimuth +20°, standard | 59.53 | 2.92 | 14.48 | — | — |
| 10° azimuth +20°, 256²/192×108 | 77.52 | 11.21 | 24.18 | .00155 | .00644 |

## Decision
For this fixture, spatial resolution increases are not the primary limiting factor despite the coarse grids: visible shafts do not emerge even when both budgets increase. Changing sun azimuth restores a bright opening, but scattering remains broad. The low-sun air-shadow switch produces a large, broad suppression (P95 14.64% display luma), unlike the minuscule effect of higher spatial sampling. Keep production budgets. Investigate whether the underlying solar visibility is truly localized along the entire cloud gap: current atlas stores full column only, rejects points above the minimum shell base, returns unshadowed off atlas, and applies horizon fade. Next controlled experiment with fixed weather: light-space partial-depth transmittance, expose direct vs multiple scattering separately, compare the signed high-frequency occlusion term before adopting independent 2D integration; do not add a separate white overlay or blindly raise 3D prefix resolution. Artistically sharper shafts require a gap projecting through camera-visible participating media; the original 10° centered sun is heavily obscured.

Artifacts: `AiluM4BeamTrial_20261222/native_174919`, `resolution_180126`, `resolution_180521`, `resolution_180826`, metrics JSON and contact sheets. No commit or push; diagnostic variables default to off. Original scene hash unchanged.
