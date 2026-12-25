# Shared procedural atmosphere medium and horizon reconstruction (2026-12-22)

Scope: local master on CY017669; Backlight scene and project assets remain untouched. Separate legacy and M4 rendering entry points still exist, but share authored atmosphere coefficients, primary directional-light selection and visible solar disc/world ray. Legacy SkyView LUT retains the 200 m reference for IBL and low-cost sky, with a camera-horizon remap; M4 integrates real observer altitude and local fog. The legacy global height fog and M4 cloud-shadowed surface option remain distinct. Do not infer pixel-equivalence of the two approximations.

## Physical controls

`EnvironmentComponent::_clouds` remains the serialized owner for compatibility. `ResolveAtmosphereMedium` returns three float4 groups; all LUT kernels and both cloud-aerial prefix kernels consume the same settings. No separate M4 coefficients. Defaults preserve the old physical coefficients; if an older file already stored the former M4 values 6/0.9, those authored values now apply to both modes. Reset to 1/0.475940924 for stock Earth air. No migration silently overwrites explicitly stored values. Existing shader-variant choice for cloud solar attenuation remains independent from M4.

| Parameter | Default | Range | Meaning |
| --- | ---: | ---: | --- |
| Mie Scale | 1 | 0–12 | Relative aerosol scattering |
| Mie SSA | 0.475940924 | 0.01–0.99 | aerosol single scattering albedo |
| Rayleigh Scale | 1 | 0–4 | Relative molecular scattering |
| Rayleigh Height | 8 km | 0.1–20 km | Exponential scale height |
| Mie Height | 1.2 km | 0.05–10 km | Aerosol scale height |
| Mie Anisotropy | 0.8 | -0.95–0.95 | Phase asymmetry |
| Ozone Scale | 1 | 0–4 | Relative ozone absorption |
| Ozone Center | 25 km | 0–80 km | Triangular profile centre |
| Ozone Half Width | 15 km | 0.1–50 km | Triangular profile half width |
| Ground Albedo | 0.3 | 0–1 | Multiple-scatter ground and cloud fill albedo |

The medium revision dirties all three LUTs and the IBL cubemap. Explicit spectrum bases and planetary radii remain constants. Procedural sky uses the physical sun orientation; environment rotation remains effective for texture environments, not the procedural light direction. Solar disk coverage and optional old artistic aureole use the same ray and the final supported directional light. Cubemap bake uses its own mesh direction and the fixed observer, not the SceneView ray. Ground intersections use stable local sphere arithmetic; cameras below the physical ground are clamped to a virtual atmospheric observer above sea level, while actual camera geometry/depth/local fog positions are unchanged.

## Horizon

The 96×54×64 prefix textures are unchanged. Sky samples near the horizon or hitting the theoretical planet reconstruct from four rays evaluated at the same radial distance, with weights attenuating prematurely terminated paths. If a radial interpolation interval crosses the planet, use the clipped interval endpoint, not a falsely long plateau. The quadrature uses a stable segment integral for small/zero optical depth, including zero Rayleigh/Mie/Ozone controls.

## Verification

- DXC 26 entry/profile checks (debug/optimized), 12 additional cloud quality/keyword combinations; 10 graphics-stage binding pairs, no conflicts.
- Single Debug Editor + WindFieldSmoke build succeeded; generated reflection includes all 8 new physical fields. WindFieldSmoke passed with 25 non-default parameter roundtrips, stock coefficients, and no coefficient change caused by the M4 toggle.
- Homogeneous synthetic 54-ray, 464-pixel angular reconstruction across horizon: original MAE .0275176, matched-endpoint MAE .000182219, max .491873 -> .00242218 (20m observer, fixed radial grid). Seven altitudes (.25, 2, 20, 200, 300, 2000, 5000m) improved MAE. This is a numerical isolation test, not an engine frame comparison.
- Real Backlight isolated native capture stock medium OFF/ON, fixed SceneView 29800,20,0 looking south: upper clear-sky ROI RGB MAE 5.84/255; theoretical planet/ground strip remains darker on M4, due physical angular path and legacy near fog/fixed reference LUT differences. No claim of identical sky brightness.

Remaining: a true per-view SkyView LUT or a common physical solver for both quality modes would remove the remaining fixed-reference approximation, but must preserve legacy near-fog semantics and budget. Validate all transparent/custom-background/backends separately. The Inspector's saved field mapping is tested by reflection, not a live SaveScene transaction; the earlier scene-save issue remains separate.
- Native high-aerosol OFF/ON (Mie Scale 6, SSA .9, Rayleigh Scale 1.2, Mie Height 1.5km), same fixed SceneView camera 29800,20,0 looking north: brightest sun pixel both (388,160); 5×5 luminance-excess centroid (388.2743,160.3393) vs (388.2827,160.3479), displacement 0.0121 px. Three captures per view per arm, final stable 768×432 frame compared. Main camera upper-right clear-sky MAE stock→haze: OFF 14.16/255; ON 17.79/255. Both respond to the shared parameter group.
- Rolling dual-view panel timings (GTX1050), not isolated single-view timestamps: M4 Integrate/Compose/Publish stock 2.677/.415/.023 ms = 3.114 ms; haze 2.832/.411/.0235 = 3.267 ms. Surface-shadow option was deliberately disabled for M4 capture, so ground differences are not a controlled surface-shadow comparison. Native fixture was restored and actual user scene SHA256 remained 1A4C9579F808A8C12B3EB9DECA1328DC8EC029C02075090837B9232136492F81.

## Compile dependency audit (read-only native subagent)

Actual this-round rebuild Engine 82 TU + Editor 45 TU + WindFieldSmoke 1; 4 handwritten cpp files directly changed. All 127 Engine/Editor TUs read EnvironmentComponents.h and its generated header. RenderingData.h 90, SceneDocuments.h 36, intersection 5. Rendering-only 85, document-only 31, remaining direct 6, overlap 5. PCHs not rebuilt; AHT regenerated one EnvironmentComponents pair in 1.329 s; 8 other gen.cpp compiled due transitive headers. Recommended first move EnvironmentRuntimeData to a dedicated narrow header and forward declare in RenderingData; make Renderer own EnvironmentSystem out of line, retain immutable per-view snapshot. Then separate stable ECS/document profile handle and owned inline override payload from mutable atmospheric/CloudRegion layout with narrow codec for backward compatibility, rather than expanding PCH or sharing mutable cross-frame references. The 85 rendering-only TUs are a theoretical exposure bound, not promised savings. Verify with independent build-insights/binlog/tlog field-change tests and old scene, prefab, undo and Play roundtrip.
