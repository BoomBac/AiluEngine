# Weather Snowfall + Precipitation Exposure

Status: implementation and applicable native DX12 gates complete; visual review and remaining platform/coverage tests pending. 2026-12-26.

## Scope
Continue the completed Weather M1–M3 controller and GPU VFX M3 world-cell prototype. Implement falling snow and vertical precipitation exposure only. No accumulation, ground material blending, melt, footprints, trajectory collision, or new independent weather component.

## Contract
- WeatherRuntimeSnapshot effective precipitation × snow fraction controls stable hash density. Zero precipitation and absent Weather create no new snow resources or GPU passes; stopping disables generation/draw.
- World-space lattice 3 m cells, stable seed and 64 bit signed cell IDs; fixed-step scene-local falling phase and existing WindFieldSnapshot accumulated advection. Per scene preparation, nearby camera/capture views share a domain; widely separated views are partitioned into at most four domains in one scene graph, not advanced per camera. Each draw imports retained state/visibility/indirect buffers and uses view-distance fade/soft particle. One shader family and indirect world-cell ABI, no sorting or separate persistent particle simulation.
- Exposure is 256² R32F world height plus native depth, stable XZ anchor quantized 8 m, 64 m XZ extent; clear sentinel -1e20. Actual static enabled opaque submeshes raster top down; alpha-tested opaque represented solid, transparent ignored. Read point height for position XZ, invalid texel/outside open, fade in 0.04m contact zone. Vertical precipitation masking, not physically accurate inclined trajectory/overhang entry, multilayer or animated mesh collision.
- Cache key includes exact world transforms, mesh identity/geometry revision for intersecting opaque submeshes, and stable anchor. Wind and unrelated edit revision do not invalidate atlas. Snow domain retains existing buffer owners at capacity, uploads cell headers once per domain; no per-camera reseed/upload. The maximum 4 prepared domains is explicit.
- Existing Weather panel controls density via Precipitation & Snow Fraction and wind via its existing state. No new long-lived global Weather state. Explicit read-only diagnostics and runtime weather preset automation use the same controller as the panel without authored scene edits.
- Snowflake texture is independent linear alpha soft authored resource, premultiplied billboard, no additive emission pass. Lighting uses existing VFX tinted medium/soft blending, not physically solved ice scattering.

## Validation gates
1. Source/DXC: world cell CS, VS; exposure normal/reversed-Z VS/PS. Preserve public ABI; no startup shader permutations.
2. Debug build; WeatherSystemSmoke, VfxGpuAbiSmoke, VfxGpuPlannerSmoke, CPU regressions; VfxGpuWorldCellSmoke exact native GPU atlas & particle readback with roof / ground / transparent / outside and cache reuse.
3. Actual isolated copy of user Siheyuan_SnowValidation.almap. Native offscreen Clear → LightSnow → reverse wind → Blizzard → Stop; no scene save. Roof/open diagnostic, two views, per-scene and view diagnostics, actual GameCamera PNG and continuous motion; capture native height map and pass timing. Confirm old no-snow path.
4. Report performance vs coverage and logical bytes, test scope and nonphysical/unsupported cases; update architecture. User to review actual visuals; do not assert Vulkan or GTX 1050 until separately tested.

Artifacts: F:/AiluEngine/TestArtifacts/SnowfallExposure_20261226.

## Validation result (2026-12-26)
- Debug build and fresh WeatherSystemSmoke, VfxGpuAbiSmoke, VfxGpuPlannerSmoke, VfxCodecSmoke (807 checks), VfxSimulationSmoke, VfxRenderDataSmoke passed. Final VfxGpuWorldCellSmoke isolated warm rerun passed (exit 0; 44 classified warnings, 0 validation errors/unclassified warnings). Native height/particle alpha error 0, 14,592 slots: above roof 294, below roof 413, empty 6,555, outside 4,352, ground-below 1,339 and contact 38. Original scalar PS startup output generated warning 974; float4 corrected the pipeline default attachment compatibility before final run.
- Three native offscreen Editor RPC runs completed (courtyard, diagnostic roof, two explicit sequential GameCamera viewpoints), all 5 weather states; each driver rc0, Editor process deliberately terminated after capture, so graceful exit was not assessed. Fixed 16 consecutive native motion frames; user source scene SHA256 a4c6d2e9540f0ab0547b5dd709ecdc5d2a9a5bbe13c363cf95223b071deacf32 unchanged. Same-frame simultaneous views not observed by this capture protocol.
- First exposure cache invalidated every frame because transform revision was changing on unchanged geometry. Stable intersecting mesh/world-matrix signature fixes it: all 72 enabled steady diagnostics (3 scenes x 3 states x 8) report zero rebuilds. 0.5m camera motion retains cache; 8.5m cross anchor native shared extent matches valid mask 100%, max Y delta 2.38e-7m. Diagnostic roof +1m changes 256 roof texels exactly, unrelated surfaces unchanged. Wind reversal does not rebuild. One-time courtyard raster GPU ~0.074ms; steady generation and draw ~0.015–0.016ms combined; CPU signature ~0.020ms for 26 submeshes.
- Decision: retain scene-level world-cell architecture and approximate vertical top-down visibility; no physical wind trajectory/accumulation. No pixel/temporal equivalence claims for high-coverage Blizzard, Xbox/Vulkan/GTX1050, dynamic skinning, or simultaneous multi-view. User visual review remains separate. See Doc/performance/2026/2026-12-26-snowfall-exposure.md.
