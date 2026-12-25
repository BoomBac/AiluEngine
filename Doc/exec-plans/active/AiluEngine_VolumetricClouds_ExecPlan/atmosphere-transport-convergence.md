# Atmosphere Transport convergence (2026-12-22)

## Contract and implementation
- The existing M4 environment checkbox selects an independent camera render feature, not the cloud feature. Feature preflight checks a procedural physical sky, camera view, LUT and shader/resource readiness; custom background and orthographic views retain legacy.
- CloudMain retains the original density, economy/high step counts, noise, and cloud solar integration budgets. In the physical view it publishes only cloud radiance, transmittance and opacity-weighted distance; its direct sunlight uses the same atmospheric TLUT.
- Physical atmosphere is integrated from camera to the atmosphere/planet intersection, with fixed radial prefix coordinates; the legacy fog render distance no longer changes atmospheric coefficients, starts or sampling coordinates. A local fog volume still has an explicit resolved froxel coverage distance.
- In physical mode the old global height-fog medium is replaced by the atmospheric medium. Local fog components are retained as raw Froxel source-function/extinction fields. The combined integrator samples the local field at merged froxel boundaries and sums local and atmospheric scattering and extinction before Beer-Lambert integration. It does not first composite the two media separately. No local volume -> no near-fog injection/integration pass.
- The compose reads the original un-fogged opaque HDR, scene depth, optional cloud layer and atmosphere L/T. It performs one depth-aware RGB composition. A publish copy preserves the existing camera-attachment identity without feedback.
- Deferred PBR, the cloud direct sunlight and local fog illumination use the same atmospheric TLUT; cloud shadow atlas is shared, resolution remains 128². Forward/sprite/water/gizmo declare the new per-view prefix as an RG read; common fog helpers use RGB transmittance. Existing direct scalar fog query is still available for custom shaders, which approximates RGB T by luma.
- M4 settings and their serialized defaults are preserved. Legacy OFF has unchanged medium/shading and compose path. To isolate the transport algorithm from the M4 Mie change, set Mie scale 1 and SSA 3.996/(3.996+4.4)=0.47594 in the enabled branch. M4's prior x6/.9 parameters remain the artist preset.
- The old SkyView LUT/IBL and sky draw are preserved as compatibility resources; the new sky pixel is reconstructed from the complete air prefix and solar disk, not from an already atmospheric color.
- No source assets or user scenes are written during native testing. No commit or push.

## Verification
- Debug Engine + Editor built successfully on CY017669; AHT reflection parser conflict resolved by moving AtmosphereTransport declarations out of reflection-bearing header. DXC 10/10 checked entries.
- Deterministic homogeneous integration oracle: 32 cases using 4 ray angles, 4 fog distances, with/without local medium; max error 6.77e-15. Single-layer composition oracle 5 cases PASS.
- Backlight / GTX 1050 / DX12 / 768x432: two native 8-frame runs at fog distance 50m and 6400m, four warm-frame averages RGB MAE 0.3495/255, below typical temporal deviations 0.482 and 0.494. Same scene GUID, camera transform, sun, Mie, cloud quality.
- No-cloud case: nonblack fraction 100%, AtmosphereTransport Integrate/Compose/Publish observed; no CloudMain/solar atlas or fog passes.
- Legacy OFF before the per-view cache repair: warm-frame mean differs 0.3222/255 from pre-refactor capture, comparable to temporal noise. After fixing resource ownership and final history guard, legacy OFF was re-run: no AtmosphereTransport passes, all pixels nonblack, MAE 4.647/255 vs the earlier OFF capture. The legacy algorithm stays enabled; the difference is consistent with restored fog on both view sizes. Do not treat the pre-cache missing-fog image as final reference.
- Stock-Mie vs M4 preset (both unified) RGB MAE 11.274/255; this illustrates why the legacy toggle is not a one-variable optical test.
- Native timing receipts are rolling averages across editor views (not calibrated per-view GPU intervals); old pass keys can remain from warm-up. Do not sum or interpret them as matched GPU budgets.

## Remaining acceptance
### Additional native local-fog and view-isolation acceptance
- The strong uniform-volume fixture (100km box, sigma=0.005/m, albedo=0.08) yielded native half-float injected extinction 0.004997253/m. AtmosphereT at radial 100m was 0.60695 (center, close to the analytic Beer-Lambert value), and far T≈1e-7. Native Compose and Publish HDR had matching mean RGB (0.01905,0.02561,0.03771); confirmed the transfer contract.
- Found a separate pre-existing critical issue: VolumetricFog::UpdateFroxelResolution used one shared viewport size and cleared every view history whenever the viewport size changed. At normal resolution SceneView rendered the dense volume, but GameView did not; forced capture resize also lost local fog.
- After cache repair, resource ownership is by view ID and froxel extent; at most two extents per view, evicted after 120 unused frames. Legacy temporal history is invalidated on a resize or transition through the physical local-only path, not used to seed a different medium.
- Rebuilt Debug. Repeated forced-resolution capture in both views: clear→uniform local fog RGB mean GameView 170.099→72.199, SceneView 164.736→34.795. A 1000m local box containing only the game camera produced GameView 68.779, SceneView 164.697 (MAE 0.716/255 vs clear SceneView). This proves successful local transport and view isolation. Newly allocated dimensions can have one warmup frame.
- Final main-line Backlight physical no-local retest after resource-cache repair: RGB MAE 0.274/255 vs pre-cache physical capture; rolling GPU markers Integrate 1.283ms, Compose 0.318ms, Publish 0.023ms, CloudMain 7.55ms and SolarAtlas 1.083ms; these are not calibrated per-view measurements.
- Final incremental Debug build and legacy OFF run passed; shader validation remained unchanged.
- Actual user Backlight .almap SHA-256 unchanged: 1A4C9579F808A8C12B3EB9DECA1328DC8EC029C02075090837B9232136492F81.

### Remaining coverage
- Actual glass/water/particle rendering, local punctual light stress, hot toggle, camera rotation/cuts, quality at high resolution, no-sun and custom backgrounds need visual regression fixtures. The old sky draw is still present for compatibility; its output is replaced on proper sky pixels. Scalar compatibility for custom water/dust shaders remains approximation.
- No new cloud-shape, cloud shadow atlas, temporal or ray sharpness changes. Light-space cloud-shadow resolution remains the primary limitation for sharp shafts.

### ForwardLit root binding startup regression (16:27)
- DXC stage-local allocation assigned _AtmosphereT to t17 in the pixel stage, which aliases vertex-stage g_instance_primitive_indices at t17. DX12 native root binding validator correctly rejected the all-stage-visible overlap at line 352.
- Dedicated ordinary SRV register space13: _VolumetricFogAccum=t0, _AtmosphereL=t1, _AtmosphereT=t2. No DX12 native root limit or validator changes.
- Verified 55 VS/PS resource-binding pairs (32 ForwardLit combinations across Od/O3, 8 ShadowCaster pairs, 15 other consumer base entries): zero overlaps, maximum 29 root parameters. Actual Debug Editor startup + eight GameView and one SceneView capture passed on the Backlight fixture; four warm-frame mean RGB MAE 0.365/255 against pre-fix output. No C++ rebuild needed.
