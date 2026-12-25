# M4 indirect scattering: ground normalization and cloud visibility (2026-12-22)

## Question
Why the correctly located direct beam in the 55° analytic aperture has weak final contrast. This round does not increase atlas (128²) or prefix (96×54×64) resolution, change cloud density, or modify production shaders.

## Source finding
`Engine/Res/Shaders/hlsl/Compute/atmosphere_lut_gen.hlsl`, getMulScattValues, ground contribution:
`lum += transmittance * _AtmosphereOzone.w * getValFromTLUT(...);`
For an irradiance-normalized directional source, Lambertian outgoing radiance must be rho * E_sun * T_sun * max(dot(N,L),0) / pi. The old term lacks both factors; ground reflection ignored cloud visibility. Bruneton's reference implementation applies ground albedo / pi to incident irradiance: https://ebruneton.github.io/precomputed_atmospheric_scattering/atmosphere/functions.glsl (scattering density ground contribution). Hillaire's MS transfer function likewise has sr^-1 units: https://sebh.github.io/publications/egsr2020.pdf.

## Independent numerical reference (not a full cloud path tracer)
Original analytic slab with a cylindrical aperture, same camera, sun 55°, medium scale6/SSA .9, exact finite slab and cylinder intersections. 36 beam-core and 36 neighboring shadow rays, 192 directions x64 incoming samples, 16 primary quadrature samples; 16 representative rays 384 directions x112 steps/24 primary. Independent direct visibility agrees with previous geometry oracle to 1.1e-14. Spherical atmosphere, per-channel transmittance, ground illumination evaluated with and without normalized BRDF; clear and absorbing cloud (no cloud emission, lower-bound approximation) compared. Geometric series for MS matching existing LUT and angularly weighted second-order crosscheck. 
- Core stock ground contribution median 90.35%; clear Lambert corrected MS/stock median .33233; black-slab corrected MS/stock median .02623. Separate second-order black/clear median .1171.
- Shade Lambert/stock median .33195; black cloud/stock .01515.
- Fine convergence median absolute ratio error .000143 Lambert, .000331 black. The black slab excludes cloud scattering, so its extreme darkness is not a production prediction. Offline ratios are not absolute GPU radiance.

## Real GPU DX12 scratch A/B
CY017669, existing Debug Editor SHA37671fb53b421f9bb1c8dcc3cb6c9bb7bb163080c5efac306c304a9f70b79314, 768x432. Raw RGBA32F M4 L/T alpha component diagnostics, RGB paths unchanged except the two candidate energy terms. Exact same camera and scene settings. Valid native data directories:
- baseline native_183933 (55° analytic and 35°/10° real)
- lambert_203040 (3 arms, ground BRDF normalization only)
- groundvis_203245 (2 arms: normalized BRDF plus ground indirect visibility)
- groundvis_fog_203429 (2 arms: existing alpha .00015/m local medium, surface cloud shadow off/on)
First lambert_202753 run invalid: Windows CRLF writing produced doubled CR and engine kernel parse failed (missing entry point). Discarded all 3, fixed byte-preserving replacement; no invalid arms used in conclusions.

| analytic beam core (130 prefix rays) | direct mean | indirect mean | median direct/indirect |
|---|---:|---:|---:|
| Original | .0036473 | .0631579 | 5.53% |
| Lambert | .0036048 | .0199633 | 17.55% |
| Lambert + cloud-ground visibility | .0035676 | .0062560 | 55.25% |

Real Backlight35° below-cloud MS median factor .2509 (Lambert), .1522 (plus cloud-ground visibility); 10° Lambert .1613. Direct mean unchanged within 1% for 35°; 10° direct difference ~4.7% across temporal captures; no intentional direct change.
Ground visibility prototype stores luminance fraction of ground term in LUT alpha and estimates received hemispheric ground visibility with 12 deterministic directions weighted by approximate air transmittance and actual solar atlas. Only applied to ground portion below receiving cloud shell. Not a full RGB/3D cloud-aware LUT; air indirect and cloud scattering emission remain approximate. No GPU timing claim from rolling timing samples across sessions; 12 taps per primary segment is a research variant, reduce/precompute before production.

## Real scene appearance
`ground_indirect_actual_35deg.jpg` A-F actual images. A old; B normalized ground; C cloud-aware ground indirect; D previous local aerosol only; E C + same aerosol (.00015/m); F E + surface cloud shadow. 
Fixed 35° below-cloud screen rectangle x=265..334,y=248..270; adjacent two rectangles x=165..234 and 385..454. Display core vs adjacent relative contrast: A 1.13%, B 4.70%, C 5.43%, D 3.01%, E 17.11%, F 17.06%. Raw HDR contrast A 4.39%, B 9.89%, C 11.04%, E 38.72%, F 38.98%. F links the broad shaft with visible surface light/shadow. This is actual broad directional shaft, not photographic-quality sharp rays; local aerosol and background contrast still matter. D is earlier matched view only; no HDR readback in D.

## Next design
Normalize the ground reflectance term first, then separate atmosphere-only/ground bounce RGB in the MS LUT (not arbitrary global MS multiplier), derive a low-frequency cloud-shadowed ground irradiance field from the shared solar atlas, evaluate lower-cost footprint-aware filtering, and account for cloud-mediated atmospheric light and white-cloud emission before claiming physical accuracy. Validate clear skies, varied sun altitudes, albedo endpoints, and both on/off surface shadow before production merge. Keep current cloud sampling budgets.

All four modified scratch shaders restored bytewise and match source; original Backlight map unchanged SHA256 68553239e8eeb3adb8077dcf5b1ba8a631773fe313f9fd6966db4f642ebd835a. No production shader changes, no C++ rebuild. Raw data and scripts in local scratch AiluM4Analytic_20261222.

