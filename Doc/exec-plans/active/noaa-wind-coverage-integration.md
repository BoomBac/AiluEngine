# NOAA wind coverage advection mainline integration

## Purpose

Port `D:\Downloads\NOAA_Wind_Prototype` into the current AiluEngine mainline so authored cloud regions can move coverage with the existing global wind, with fixed painted overrides and a default-off option protecting existing scenes.

## Version check

- The prototype's `prepare_noaa_trial.py --check` hook matches the current mainline `Engine/Res/Shaders/hlsl/Compute/cloud_fog_trial.hlsli` exactly (include insertion point and base coverage sample block). `check_preparation.py` and `check_coverage.py` also PASS.
- The surrounding mainline shader has since grown multi-region density, per-region density/type, underside fill, unified sun scattering and low-sun self-shadow sampling. The isolated prototype only covered one region, no paint and disabled low-sun shadow, so the mainline port keeps those capabilities.

## Scope

- Add `Engine/Res/Shaders/hlsl/Compute/cloud_coverage_advection.hlsli` (world-metre value noise, non-wrapping edge feather to synthetic fallback, fixed affine paint helper).
- Author an opt-in `EnvironmentCloudSettings::_cloud_coverage_wind_advection` (default off) exposed in the Environment inspector.
- Separate runtime base coverage from fixed paint for the advected path. Base is a 128×128 map sampled at the advected world XZ; paint is a fixed-world 64×64 RGBA8 affine `(retain, add)` map. Legacy path remains untouched when the option is off.
- Pass the flag and paint map to both `CloudMain` and `CloudSolarAtlasBake`; keep low-sun self-shadow geometry clipping but skip the old fixed map-domain cap when coverage advects.
- Update tests/docs and validate compilation/CPU checks.

## Non-goals

- No new cloud pass, noise change, exposure change or default behavior change.
- No new procedural weather download in Editor.
- No Editor/GPU visual acceptance claim in this task beyond executable build and CPU/shader checks.

## Progress

- [x] M1 shader + params: `cloud_coverage_advection.hlsli` added; `EvalAuthoredCloudDensity` uses advected base + fixed affine paint when `_CloudCoverageAdvected`; paint map and flag wired through `CloudsShaderParams`, `CloudMain`, `CloudSolarAtlasBake`, and low-sun support clip.
- [x] M2 bake + option: `_cloud_coverage_wind_advection` defaults off and appears in Environment inspector as "Advect Coverage With Wind"; runtime bakes base-only 128² and fixed paint 64² RGBA8 when enabled, keeps combined legacy map when disabled, and invalidates caches/history on flag/paint changes.
- [x] M3 validation:
  - DXC DXIL compile PASS for `CloudMain`, `CloudSolarAtlasBake`, `CloudReprojection`, `CloudAerialPrefix`, plus `CloudMain` with `_QUALITY_HIGH`, `_QUALITY_LOW`, `_TILE_RENDER`, `_UNIFIED_CLOUD_SUN_SCATTERING`, `_LOW_SUN_CLOUD_SELF_SHADOW`.
  - `CloudCoveragePaintSmoke` PASS (including new affine `(retain, add)` equivalence and 8-bit quantization bound).
  - `WindFieldSmoke` PASS (including default-off, JSON round-trip and clone of `_cloud_coverage_wind_advection`).
  - `cmake --build --preset build-debug` PASS; generated reflection updated by AiluHeadTool.
  - Prototype CPU checks before port: `prepare_noaa_trial.py --check` PASS, `check_preparation.py` PASS, `check_coverage.py` PASS.
- [ ] Native Editor GPU visual acceptance (authored NOAA base, fixed painted hole, wind on/off, cross-boundary feather, low-sun shadow) is not run in this task; run in an isolated project scene and capture GameView/CloudTex/SolarAtlas.

## Decision Log

- Keep legacy combined-map shader path byte-for-byte when option off, so existing scenes are protected.
- Store affine paint as 64² RGBA8 `(retain, add)` and sample at fixed world UV; this matches prior bilinear `Resolve(grid, base)` to within 8-bit quantization and avoids moving painted holes.
- Reuse the prototype shader math unchanged (renamed only comments/brace style) so CPU-verified numbers remain authoritative.

## Validation status

- Source/CPU/shader compiler/Debug build: PASS.
- Native GPU visual/timing: not measured; no performance claim.

