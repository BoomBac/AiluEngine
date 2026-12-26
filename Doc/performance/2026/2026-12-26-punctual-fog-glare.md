# Punctual fog transport and Screen HDR Glare (2026-12-26)

## Scope

Physically correct base-height-medium light-to-sample attenuation in local fog; no generic per-volume/aerosol/atmosphere light march. Applied before source integration, after range/cone/geometry visibility, once. See rendering architecture for exact legacy/hybrid/spherical/M4 scope. Optional glare retains Bloom and solar lens-flare defaults, no automatic activation.

## Evidence

- Debug full build exit0, 16/16 independent DXC. New official Editor standard artifact startup cold resource shader loads 292039ms, subsequent warm 8904ms.
- Mainline RTX5070 Debug 1280x720 uniform Spot/Point physical source P95 .0842%/.0782%, against independent continuous CPU ray integral P95 1.187%/.1093%; inject .0768/.0849ms absolute. Prior isolated same-model A/B established missing base-light attenuation, original was overbright vs physical.
- Legacy authored density .0045 x .01 (native sigma 4.494e-5), source P95 .0818%; Earth spherical native sigma zero outside shell or .049988 inside, source P95 .0833%, no source where medium zero. CPU planar/legacy 606 each vs quadrature max relative 4.17e-10, bounded radial Earth/800km/10km maximum T absolute error 4.3e-6/2.37e-5/4.55e-4 for sampled segments.
- Glare disabled/legacy, all component strengths zero, ordinary Clear: no ScreenGlare region. All 21 named regions, paired GPU sum p50 .11850ms / p95 .12241ms, actual composed HDR finite. Not hardware-counter or Release profiling. With live automation set_property adapter accepts and restore reads back; profiler rolling cache alone does not prove absence of newly scheduled passes after live toggle. Static zero proves no-pass gate. No direct UI click or continuous dynamic motion validation in this merge.
- F:/AiluEngine/TestArtifacts/PunctualFogGlareMainline_20261226 contains native captures, raw summaries, DXC/build and CPU smoke logs. No user scene changes; no Git commit/push.

- Fresh targeted ToneMappingSmoke exit0: 56 captures, D3D12 debug layer no errors, EV pre-exposure and tone mapping + new Screen HDR Glare default/authored/prefab serialization assertions PASS. VolumetricFogSmoke, WeatherSystemSmoke, SceneInvalidationSmoke, RenderPathContractSmoke all passed.
