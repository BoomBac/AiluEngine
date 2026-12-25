#ifndef AILU_CLOUD_FOG_TRIAL_HLSLI
#define AILU_CLOUD_FOG_TRIAL_HLSLI

// Opt-in stratocumulus trial. Adapted from the offline unified-weather layer:
// two shape scales, height-varying top/bottom surfaces and eroded edges.
// Runtime shares the actual medium between view, solar lighting and fog atlas;
// it does not import the offline scene's hand-placed aperture geometry or LUTs.
static const float kTrialCloudCoefficientToPerMeter = 0.07 / (6000.0 / 128.0);
static const float3 kTrialCloudLuminance = float3(0.2126, 0.7152, 0.0722);

bool TrialCloudSettingsValid()
{
    return all(isfinite(float4(_height, _thickness, _Threshold, _DensityMultply))) &&
           all(isfinite(_Params)) && all(isfinite(_Absorption)) && all(isfinite(_Scattering)) &&
           _height >= 0.0 && _thickness > 0.0;
}

bool TrialCloudSun(out float3 toward_sun)
{
    const float l2 = dot(_MainlightWorldPosition, _MainlightWorldPosition);
    toward_sun = float3(0, 1, 0);
    if (_ActiveLightCount.x < 1.0 || !isfinite(l2) || l2 < 1e-8)
        return false;
    // Scene stores light-travel direction, not the direction from a sample to the sun.
    toward_sun = -_MainlightWorldPosition * rsqrt(l2);
    return true;
}

float3 TrialCloudExtinction()
{
    return (max(_Absorption, 0.0) + max(_Scattering, 0.0)) * kTrialCloudCoefficientToPerMeter;
}

#include "../cloud_shell.hlsli"
#include "../cloud_aerial_prefix.hlsli"

float4 CloudRegionBounds(uint index)
{
    return index == 0 ? _CloudRegionBounds0 : index == 1 ? _CloudRegionBounds1 :
           index == 2 ? _CloudRegionBounds2 : _CloudRegionBounds3;
}

float4 CloudRegionShape(uint index)
{
    return index == 0 ? _CloudRegionShape0 : index == 1 ? _CloudRegionShape1 :
           index == 2 ? _CloudRegionShape2 : _CloudRegionShape3;
}

bool ClipCloudRegionAxis(float origin, float direction, float center, float extent, inout float2 interval)
{
    if (abs(direction) < 1e-6)
        return abs(origin - center) < extent;
    const float t0 = (center - extent - origin) / direction;
    const float t1 = (center + extent - origin) / direction;
    interval = float2(max(interval.x, min(t0, t1)), min(interval.y, max(t0, t1)));
    return interval.y > interval.x;
}

bool TrialCloudShellInterval(float3 origin, float3 direction, out float2 interval)
{
    if (_CloudRegionCount < 0.5)
        return FindCloudShellInterval(origin, direction, _height, _height + _thickness, interval);

    // Conservative union of the intervals of the authored regions; density
    // remains exactly zero in gaps and outside the soft-edged XZ footprints.
    interval = float2(1e20, 0);
    [loop]
    for (uint i = 0; i < (uint)_CloudRegionCount; ++i)
    {
        const float4 bounds = CloudRegionBounds(i);
        const float4 shape = CloudRegionShape(i);
        float2 hit;
        if (_CloudRegionDensity[i] <= 0.0 || shape.z <= 0.0 ||
            !FindCloudShellInterval(origin, direction, shape.x, shape.x + shape.y, hit))
            continue;
        if (ClipCloudRegionAxis(origin.x, direction.x, bounds.x, bounds.z, hit) &&
            ClipCloudRegionAxis(origin.z, direction.z, bounds.y, bounds.w, hit))
            interval = float2(min(interval.x, hit.x), max(interval.y, hit.y));
    }
    return interval.y > interval.x;
}

float3 HeroCloudUvw(float3 p, float w)
{
    const float4 v = float4(p, w);
    return float3(dot(_HeroCloudRow0, v), dot(_HeroCloudRow1, v), dot(_HeroCloudRow2, v));
}

bool ClipHeroCloudAxis(float o, float d, inout float2 hit)
{
    if (abs(d) < 1.0e-10)
        return o >= 0.0 && o <= 1.0;
    const float lo = -o / d, hi = (1.0 - o) / d;
    hit = float2(max(hit.x, min(lo, hi)), min(hit.y, max(lo, hi)));
    return hit.y > hit.x;
}

bool HeroCloudInterval(float3 origin, float3 direction, out float2 hit)
{
    hit = float2(0.0, 1.0e20);
    if (_HeroCloudOptions.x <= 0.0)
        return false;
    const float3 o = HeroCloudUvw(origin, 1.0);
    const float3 d = HeroCloudUvw(direction, 0.0); // t remains world metres.
    return ClipHeroCloudAxis(o.x, d.x, hit) && ClipHeroCloudAxis(o.y, d.y, hit) && ClipHeroCloudAxis(o.z, d.z, hit);
}

// At most two weather-only spans around a hero span. Never consume sample
// budget in intervening empty air, or march the same optical depth twice.
uint TrialCloudIntervals(float3 origin, float3 direction, out float2 intervals[3], out int hero_index)
{
    intervals[0] = intervals[1] = intervals[2] = 0.0.xx;
    hero_index = -1;
    float2 weather = 0.0.xx, hero;
    const bool has_weather = (_Params.x > 0.5 || _CloudRegionCount > 0.5) &&
                             TrialCloudShellInterval(origin, direction, weather);
    if (!HeroCloudInterval(origin, direction, hero))
    {
        intervals[0] = weather;
        return has_weather ? 1u : 0u;
    }
    uint count = 0u;
    if (has_weather && min(weather.y, hero.x) > weather.x)
        intervals[count++] = float2(weather.x, min(weather.y, hero.x));
    hero_index = int(count);
    intervals[count++] = hero;
    if (has_weather && weather.y > max(weather.x, hero.y))
        intervals[count++] = float2(max(weather.x, hero.y), weather.y);
    return count;
}

float EvalHeroCloudDensity(float3 p, float footprint_m)
{
    const float3 uvw = HeroCloudUvw(p, 1.0);
    if (any(uvw < 0.0) || any(uvw > 1.0))
        return 0.0;
    const float lod = log2(max(footprint_m / _HeroCloudOptions.y, 1.0));
    // Dilate the zero border by no more than one texel. Imported densities are
    // linear; this only tapers a crop with nonzero boundary texels.
    uint w, h, d, levels;
    _HeroCloudDensity.GetDimensions(0u, w, h, d, levels);
    const float3 distance_to_edge = min(uvw, 1.0 - uvw) * float3(w, h, d);
    const float edge = saturate(min(distance_to_edge.x, min(distance_to_edge.y, distance_to_edge.z)));
    return max(_HeroCloudDensity.SampleLevel(g_LinearClampSampler, uvw, min(lod, float(max(levels, 1u) - 1u))).r, 0.0)
           * edge * _HeroCloudOptions.x;
}

float TrialCloudHeight(float3 p)
{
    const float radius = length(AtmosphereCentreRelative(p));
    return CloudSphereTerm(p, _height) / max(radius + AtmosphereGroundRadius() + _height,1.);
}

// Scene wind is integrated in world metres. The cloud layer stays at its authored altitude.
float3 TrialCloudAdvectedPosition(float3 world_position)
{
    const float2 offset = _CloudWindAdvection.xz;
    return world_position - float3(offset.x, 0.0, offset.y);
}

#include "cloud_coverage_advection.hlsli"
#include "cloud_congestus_reference_density.hlsli"

// _CloudWindAdvection.w: 0 legacy, positive erosion code, or
// -(1 + erosion code) for a published flow atlas. Its right tile packs two
// signed normalized distances as high/low bytes; decode after interpolation.
float2 SampleLocalCloudDisplacement(float3 world_position)
{
    const float2 uv = (world_position.xz - _CloudCoverageWorld.xy) * _CloudCoverageWorld.zw;
    if (any(uv < 0.0) || any(uv > 1.0) || any(_CloudCoverageWorld.zw <= 0.0))
        return 0.0;
    const float4 packed = _WeatherMap.SampleLevel(g_LinearClampSampler, CloudWeatherAtlasTileUv(uv, 1.0), 0.0);
    return ((packed.rb * 65280.0 + packed.ga * 255.0 - 32768.0) / 32767.0) / _CloudCoverageWorld.zw;
}

float EvalAuthoredCloudDensity(float3 world_position, float altitude, float footprint_m)
{
    float max_density = 0.0;
    float3 p = TrialCloudAdvectedPosition(world_position);
    const bool flow_atlas = _CloudWindAdvection.w < 0.0;
    const float erosion_code = flow_atlas ? -_CloudWindAdvection.w - 1.0 : _CloudWindAdvection.w;
    if (flow_atlas && _CloudCoverageAdvected > 0.5)
        p.xz -= SampleLocalCloudDisplacement(world_position);
    const float shape_mip = log2(max(footprint_m * .00025 * 128.0, 1.0));
    float map_coverage = 0.0;
    float2 type_affine = float2(0.0, 1.0);
    if (_CloudCoverageAdvected > 0.5)
    {
        // The active base coverage moves with wind and feathers to synthetic weather
        // outside the observed crop. Painted overrides stay anchored at fixed world XZ.
        const float moving_coverage = EvalAdvectedCloudCoverage(_WeatherMap, g_LinearClampSampler, p.xz, _CloudCoverageWorld, flow_atlas);
        const float2 fixed_uv = (world_position.xz - _CloudCoverageWorld.xy) * _CloudCoverageWorld.zw;
        float4 paint = float4(1.0, 0.0, 0.0, 1.0);
        if (all(fixed_uv >= 0.0) && all(fixed_uv <= 1.0))
            paint = _CloudCoveragePaint.SampleLevel(g_LinearClampSampler, fixed_uv, 0.0);
        map_coverage = ApplyAnchoredCloudPaint(moving_coverage, paint.rg);
        type_affine = paint.ba;
    }
    else
    {
        // Legacy path: coverage and painted holes are world-anchored; wind moves only cloud detail.
        const float2 uv = (world_position.xz - _CloudCoverageWorld.xy) * _CloudCoverageWorld.zw;
        if (any(uv < 0.0) || any(uv > 1.0))
            return 0.0;
        const float4 sample = _WeatherMap.SampleLevel(g_LinearClampSampler, flow_atlas ? CloudWeatherAtlasTileUv(uv, 0.0) : uv, 0.0);
        map_coverage = saturate(sample.r);
        type_affine = sample.ba;
    }
    if (map_coverage <= 1.0 / 255.0)
        return 0.0;
    if (flow_atlas && _CloudCoverageAdvected <= 0.5)
        p.xz -= SampleLocalCloudDisplacement(world_position);
    [loop]
    for (uint i = 0; i < (uint)_CloudRegionCount; ++i)
    {
        const float4 bounds = CloudRegionBounds(i);
        const float4 shape = CloudRegionShape(i);
        // Elliptical support inside the conservative XZ rectangle. Softening
        // density alone outlines the bounds at high optical depth, so erode
        // coverage progressively toward the edge as well.
        const float2 region_uv = (world_position.xz - bounds.xy) / bounds.zw;
        const float edge = 1.0 - dot(region_uv, region_uv);
        const float height_m = altitude - shape.x;
        if (edge <= 0.0 || height_m <= 0.0 || height_m >= shape.y || shape.z <= 0.0 || _CloudRegionDensity[i] <= 0.0)
            continue;

        const float4 broad = _ShapeNoise.SampleLevel(g_LinearWrapSampler, p * float3(.00012, .00022, .00012), max(shape_mip - 1.0, 0.0));
        const float4 billow = _ShapeNoise.SampleLevel(g_LinearWrapSampler, p * .00035 + float3(.19, .53, .37), shape_mip + .5);
        // Match the default 1800 m region's envelope in world meters. Only very thin
        // layers compress the transitions, so the base and cap still have room to meet.
        const float envelope_scale_m = min(1800.0, 3.0 * shape.y);
        const float fade_m = .16 * envelope_scale_m;
        // The authored shape producer packs the original R/B channels into R/G.
        const float base_m = (.08 + .10 * (broad.y - .5)) * envelope_scale_m;
        // Thickness moves the type-dependent cap, not the base or the relief amplitude.
        const float top_relief_m = (.16 * (broad.x - .5) + .09 * (billow.x - .5)) * envelope_scale_m;
        const float top_m = min(shape.y, lerp(.37, .97, shape.w) * shape.y + top_relief_m);
        float vertical = smoothstep(base_m, base_m + fade_m, height_m) *
                         (1.0 - smoothstep(top_m - fade_m, top_m, height_m));
        [branch]
        if (((uint)_CloudStructureMask & (1u << i)) != 0u)
        {
            float3 uvw = float3(region_uv.x * 0.5 + 0.5, height_m / shape.y, region_uv.y * 0.5 + 0.5);
            if (_CloudStructureSliceCount > 1.0)
            {
                // Clamp Z at the edge texel centers of the selected 64-voxel slab.
                const float kHalfTexel = 0.5 / 64.0;
                uvw.z = (float(i) + clamp(uvw.z, kHalfTexel, 1.0 - kHalfTexel)) / _CloudStructureSliceCount;
            }
            vertical = saturate(_CloudStructure.SampleLevel(g_LinearClampSampler, uvw, 0).r);
        }
        else if (type_affine.y < 1.0)
        {
            // A painted, spatial cloud-type field selects continuous analytic slab,
            // billowing cumulus and towering cumulus profiles. Existing structure
            // curves remain authoritative; untouched texels retain the native path.
            const float weight = saturate(1.0 - type_affine.y);
            const float kind = saturate(type_affine.x / max(weight, 1.0 / 255.0));
            const float slab_to_cumulus = smoothstep(0.0, 0.5, kind);
            const float cumulus_to_tower = smoothstep(0.5, 1.0, kind);
            const float cap = lerp(.31, .65, slab_to_cumulus);
            const float painted_top = min(shape.y, lerp(cap, .97, cumulus_to_tower) * shape.y + top_relief_m);
            const float profile_base = max(0.0, base_m * lerp(.65, 1.0, slab_to_cumulus));
            const float base_fade = envelope_scale_m * lerp(.075, .16, slab_to_cumulus);
            const float cap_fade = envelope_scale_m * lerp(.10, .21, slab_to_cumulus);
            const float profile = smoothstep(profile_base, profile_base + base_fade, height_m) *
                                  (1.0 - smoothstep(painted_top - cap_fade, painted_top, height_m));
            vertical = lerp(vertical, profile, weight);
        }
        const float field = dot(float2(broad.x, billow.x), float2(.61, .39));
        const float center_cutoff = lerp(.97, .18, map_coverage * saturate(shape.z * 1.6));
        const float cutoff = lerp(center_cutoff, 1.0, 1.0 - smoothstep(0.0, .65, edge));
        const float macro = saturate((field - cutoff) * 4.0);
        float body = macro * vertical;
        if (body > 0.0)
        {
            const float detail_mip = log2(max(footprint_m * .001 * 32.0, 1.0));
            const float detail = _DetailNoise.SampleLevel(g_LinearWrapSampler, p * .001, detail_mip).r;
            // Legacy erosion remains byte-for-byte in the default setting.
            // Authored boundary erosion preserves fully supported internal density.
            const float boundary = 1.0 - min(macro, vertical);
            const float erosion = erosion_code > 0.0 ? ((erosion_code - 1.0) / 254.0) * boundary : .17;
            body = saturate(body - erosion * (1.0 - detail));
        }
        max_density = max(max_density, body * smoothstep(0.0, .20, edge) * _CloudRegionDensity[i]);
    }
    return max_density;
}

float EvalTrialWeatherDensity(float3 world_position, float height_m, float footprint_m)
{
    if (_CloudRegionCount > 0.5)
        return EvalAuthoredCloudDensity(world_position, _height + height_m, footprint_m);
    if (_Params.x <= 0.5 || height_m <= 0.0 || height_m >= _thickness || _Threshold >= 1.0)
        return 0.0;

    if (_Params.x > 3.5)
    {
        // The original A/B used a single weather-map mip, independently of noise LOD.
        const float shape_mip = log2(max(footprint_m * CLOUD_SHAPE_FREQ * 128.0, 1.0));
        const float detail_mip = log2(max(footprint_m * CLOUD_DETAIL_FREQ * 0.48 * 32.0, 1.0));
        return EvalCongestusReferenceDensity(TrialCloudAdvectedPosition(world_position), height_m / _thickness, shape_mip, detail_mip, true);
    }
    const float3 p = TrialCloudAdvectedPosition(world_position);
    const float2 uv = 1.0 - abs(frac((p.xz + float2(4800, -3900)) * (0.5 * CLOUD_BASE_FREQ)) * 2.0 - 1.0);
    const float shape_mip = log2(max(footprint_m * 0.000165 * 128.0, 1.0));
    const float3 weather = _WeatherMap.SampleLevel(g_LinearClampSampler, uv, shape_mip).rgb;
    // Engine weather data has a wider coverage range than the offline texture.
    // One world-anchored field is remapped for fair / broken / overcast.
    const float weather_r = saturate((weather.r - 0.20) / 0.67);
    const float cover = _Params.x < 1.5 ? lerp(0.045, 0.32, weather_r) :
                        _Params.x < 2.5 ? lerp(0.14, 0.46, weather_r) : lerp(0.255, 0.55, weather_r);
    const float4 broad = _ShapeNoise.SampleLevel(g_LinearWrapSampler,
        p * float3(.000085, .00013, .000085) + float3(.37, .12, .63), max(shape_mip - .96, 0.0));
    const float4 billow = _ShapeNoise.SampleLevel(g_LinearWrapSampler,
        p * float3(.00028, .00040, .00028) + float3(.12, .29, .41), shape_mip + .76);
    const float bottom = 200.0 + 380.0 * (broad.z - .65) + 260.0 * (billow.w - .65);
    const float top = 700.0 + 450.0 * (broad.x - .5) + 260.0 * (billow.x - .5) +
                      90.0 * clamp(weather.b - .5 + TYPE_OFFSET, -.5, .5);
    const float edge = cover - .31 + .30 * (broad.y - .65) + .17 * (billow.z - .65);
    float sdf = min(min(height_m - bottom, top - height_m), edge * 1400.0);
    if (sdf > -150.0 && sdf < 220.0)
    {
        const float detail_mip = log2(max(footprint_m * .00085 * 32.0, 1.0));
        const float3 fine = _DetailNoise.SampleLevel(g_LinearWrapSampler, p * .00085, max(detail_mip - .1, 0.0)).rgb;
        sdf -= (1.0 - dot(fine, float3(.55, .30, .15))) * 90.0;
    }
    const float body = smoothstep(-70.0, 140.0, sdf) * smoothstep(0.0, 80.0, height_m) *
                       smoothstep(0.0, 80.0, _thickness - height_m);
    const float interior = .42 + .28 * broad.x + .20 * billow.y;
    return saturate((body * interior - _Threshold) / max(1.0 - _Threshold, 1e-5)) * max(_DensityMultply, 0.0);
}

float EvalTrialDensity(float3 p, float height_m, float footprint_m, bool sample_hero)
{
    const float weather = EvalTrialWeatherDensity(p, height_m, footprint_m);
    [branch]
    if (!sample_hero)
        return weather;
    return max(weather, EvalHeroCloudDensity(p, footprint_m));
}

#if defined(_LOW_SUN_CLOUD_SELF_SHADOW)
// Intersect the already shell-clipped solar ray with conservative authored
// support. Region bounds are fixed; only the optional coverage advection drops
// the fixed map-domain cap while retaining this geometric clip.
void ClipLowSunCloudSupport(float3 origin, float3 direction, inout float2 interval)
{
    const float4 bounds = _CloudRegionBounds0;
    const float2 inv_extent = _CloudCoverageWorld.zw;
    if (!all(isfinite(bounds)) || !all(isfinite(_CloudCoverageWorld)) ||
        any(bounds.zw <= 0.0) || any(inv_extent <= 0.0))
        return;

    const float margin_m = 1.0;
    const float2 extent = bounds.zw + margin_m;
    const float2 p = (origin.xz - bounds.xy) / extent;
    const float2 d = direction.xz / extent;
    const float a = dot(d, d);
    const float b = dot(p, d);
    const float c = dot(p, p) - 1.0;
    float2 hit = interval;
    if (a > 1e-16)
    {
        const float discriminant = b * b - a * c;
        // A failed or unstable solve is deliberately a no-op.
        if (discriminant < 0.0)
            return;
        const float root = sqrt(discriminant);
        hit = float2(max(hit.x, (-b - root) / a - margin_m),
                     min(hit.y, (-b + root) / a + margin_m));
    }
    // With advected coverage the fixed map-domain cap no longer bounds the medium.
    // Keep the conservative geometric region clip above and skip only this old cap.
    if (_CloudCoverageAdvected <= 0.5)
    {
        const float2 weather_extent = rcp(inv_extent);
        const float2 weather_center = _CloudCoverageWorld.xy + 0.5 * weather_extent;
        const float2 weather_half = 0.5 * weather_extent + margin_m;
        // Keep the original interval if roundoff/invalid bounds yield no hit.
        if (ClipCloudRegionAxis(origin.x, direction.x, weather_center.x, weather_half.x, hit) &&
            ClipCloudRegionAxis(origin.z, direction.z, weather_center.y, weather_half.y, hit) &&
            hit.y > hit.x)
            interval = hit;
        return;
    }
    if (hit.y > hit.x)
        interval = hit;
}
#endif

float IntegrateTrialCloudSolarDensity(float3 origin, float3 toward_sun, uint steps, bool near_biased,
                                     float target_step_m = 0.0)
{
    float2 intervals[3];
    int hero_index;
    const uint count = TrialCloudIntervals(origin, toward_sun, intervals, hero_index);
    if (count == 0u)
        return 0.0;
    // Uniform partition for the planar atlas; near-biased partition for local
    // self-shadow. Both integrate the actual forward shell without a path cap.
    const bool reference_light = _Params.x > 3.5 && near_biased;
#if defined(_LOW_SUN_CLOUD_SELF_SHADOW)
    float linear_mix = .1;
    // The atlas passes near_biased=false. Global/reference and multi-region
    // weather keep their established sampling and lighting.
    if (near_biased && !reference_light && _CloudRegionCount == 1.0 && hero_index < 0)
    {
        const float weight = 1.0 - smoothstep(.16,.29,toward_sun.y);
        if (weight > 0.0)
        {
            float2 supported = intervals[0];
            ClipLowSunCloudSupport(origin, toward_sun, supported);
            intervals[0] = lerp(intervals[0], supported, weight);
            linear_mix = lerp(.1,.6,weight);
        }
    }
#else
    const float linear_mix = .1;
#endif
    float density_length = 0.0;
    [loop]
    for (uint span = 0u; span < count; ++span)
    {
        const float2 interval = intervals[span];
        const bool hero_span = int(span) == hero_index;
        const float length_m = reference_light ? min(interval.y - interval.x, 4.0 * _thickness)
                                               : interval.y - interval.x;
        uint span_steps = steps;
        if (target_step_m > 0.0)
            span_steps = (uint)clamp(ceil(length_m / target_step_m), 1.0, 512.0);
        if (hero_span)
        {
            const float step_m = max(1.0, _HeroCloudOptions.y * (near_biased ? 3.0 : 1.5));
            const uint hero_steps = (uint)clamp(ceil(length_m / step_m), 4.0, near_biased ? 16.0 : 128.0);
            span_steps = near_biased ? hero_steps : max(span_steps, hero_steps);
        }
        [loop]
        for (uint i = 0; i < span_steps; ++i)
        {
            const float u0 = (float)i / span_steps, u1 = (float)(i + 1) / span_steps;
            const float t0 = length_m * (near_biased ? lerp(u0 * u0, u0, linear_mix) : u0);
            const float t1 = length_m * (near_biased ? lerp(u1 * u1, u1, linear_mix) : u1);
            const float ds = t1 - t0;
            const float3 p = origin + toward_sun * (interval.x + .5 * (t0 + t1));
            density_length += EvalTrialDensity(p, TrialCloudHeight(p), .5 * ds, hero_span) * ds;
        }
    }
    return density_length;
}

#if defined(_CLOUD_HIGH_ORDER_TRANSPORT)
// The packed numerator and mass are linearly filtered together. Preserve the
// existing closure outside the snapshot, or if an empty cache cell is sampled.
bool SampleHighOrderCloudField(float3 position, float3 ray_direction, out float source)
{
    source=0;
    float3 uv=(position-_HOFieldShift.xyz-_HOFieldLo.xyz)/max(_HOFieldExtent.xyz,1e-6);
    if(any(uv<0)||any(uv>1)) return false;
    float4 a=_HOFieldA.SampleLevel(g_LinearClampSampler,uv,0);
    float4 b=_HOFieldB.SampleLevel(g_LinearClampSampler,uv,0);
    float4 c=_HOFieldC.SampleLevel(g_LinearClampSampler,uv,0);
    float4 d=_HOFieldD.SampleLevel(g_LinearClampSampler,uv,0);
    if(d.y<=0 || !isfinite(d.y)) return false;
    const float g=.45*.9+.2395*.51-.1705*.19+.14*.94;
    const float g2=.45*.81+.2395*.2601+.1705*.0361+.14*.8836;
    float3 v=ray_direction;
    float early=a.x+3*g*dot(a.yzw,v)+7.5*g2*(b.x*(v.x*v.x-v.z*v.z)+b.y*(v.y*v.y-v.z*v.z)
               +2*(b.z*v.x*v.y+b.w*v.x*v.z+c.x*v.y*v.z));
    float late=c.y-3*g*dot(float3(c.zw,d.x),v);
    source=(max(0,early)+max(0,late))/(4*PI*d.y);
    return isfinite(source);
}
#endif

#if defined(_QUALITY_ECONOMY) && !defined(_LOW_SUN_CLOUD_SELF_SHADOW) && !defined(_CLOUD_HIGH_ORDER_TRANSPORT)
// Economy-only bounded approximation: four quadratic solar samples over 15 km.
// Validated for a single authored region. Keep the interval-clipped march for
// Hero, probe, multi-region, reference and explicitly higher-quality paths.
float IntegrateSingleRegionSolarDensityFast(float3 p, float3 d, uint steps)
{
    float sum = 0.0;
    [loop] for (uint i=0u; i<steps; ++i)
    {
        const float a=float(i)/steps, b=float(i+1u)/steps;
        const float t0=15000.0*a*a, t1=15000.0*b*b;
        const float3 q=p+d*(0.5*(t0+t1));
        const float h=TrialCloudHeight(q);
        if (h<=0.0 || h>=_thickness) break;
        sum += EvalTrialDensity(q,h,0.5*(t1-t0),false)*(t1-t0);
    }
    return sum;
}
#endif

// Probe mode is specialized to a compile-time constant by the two entry points.
float4 IntegrateTrialCloudRay(float2 uv, bool probe, float3 probe_origin, float3 probe_ray,
    float probe_end, float probe_footprint, out float ray_distance_m, out float3 spectral_T)
{
    ray_distance_m = 0.0;
    spectral_T = 1.0.xxx;
    const float4 empty = float4(0, 0, 0, 1);
    if (!TrialCloudSettingsValid() || (!probe && !isfinite(_Exposure)))
        return empty;
    const float3 origin = probe ? probe_origin : _CameraPos.xyz;
    const float3 unnormalized = probe ? probe_ray : CloudAirRayVector(uv);
    const float ray_length = length(unnormalized);
    if (!isfinite(ray_length) || ray_length < 1e-5)
        return empty;
    const float3 ray_direction = unnormalized / ray_length;
    float2 intervals[3];
    int hero_index;
    const uint count = TrialCloudIntervals(origin, ray_direction, intervals, hero_index);
    if (count == 0u)
        return empty;
    float surface_distance = probe_end;
    if (!probe)
    {
        const float device_depth = _CameraDepthTexture.SampleLevel(g_PointClampSampler, uv, 0).r;
        if (!isfinite(device_depth))
            return empty;
#if defined(_REVERSED_Z)
        const bool has_surface = device_depth > 0.0;
#else
        const bool has_surface = device_depth < 1.0;
#endif
        surface_distance = 1e20;
        if (has_surface)
        {
            surface_distance = LinearEyeDepth(device_depth,_ProjectionParams.y,_ProjectionParams.z) /
                               max(mul(_MatrixV,float4(ray_direction,0)).z,1e-5);
            if (!isfinite(surface_distance))
                return empty;
        }
    }

    const bool reference_congestus = _Params.x > 3.5;
#if defined(_QUALITY_ECONOMY)
    const float weather_step_m = 96.0;
    const uint min_view_steps = 24u, max_view_steps = 128u, hero_max_steps = 96u;
    const uint light_steps = 4u;
#else
    const float weather_step_m = 64.0;
    const uint min_view_steps = 32u, hero_max_steps = 192u;
    const uint max_view_steps = reference_congestus ? 512u : (_CloudRegionCount > 0.5 ? 256u : (uint)MAX_STEP_COUNT);
    const uint light_steps = reference_congestus ? 24u : MAX_STEPS_LIGHTS;
#endif
    const float random_offset = probe ? 0.5 : frac(_NoiseTex.SampleLevel(g_LinearWrapSampler, uv, 0).r +
                                     (float)((uint)_Time.w % 1023u) / GOLDEN_RATIO);
    const float3 dx = CloudAirRayVector(uv+float2(_CloudTex_TexelSize.x,0))-unnormalized;
    const float3 dy = CloudAirRayVector(uv+float2(0,_CloudTex_TexelSize.y))-unnormalized;
    const float pixel_angle = probe ? probe_footprint : max(length(dx), length(dy)) / ray_length;
    const float3 extinction = TrialCloudExtinction();
    const float3 albedo = max(_Scattering, 0.0) * kTrialCloudCoefficientToPerMeter / max(extinction, 1e-20);

    float3 toward_sun;
    const bool has_sun = TrialCloudSun(toward_sun) && toward_sun.y > 0.0 &&
                         all(isfinite(_MainlightColor)) && any(_MainlightColor > 0.0);
    const float3 sun_irradiance = has_sun ? max(_MainlightColor, 0.0) : 0.0.xxx;
    const float mu = clamp(dot(ray_direction, toward_sun), -1.0, 1.0);
    const float phase = 0.45 * Phase(.90, mu) + .2395 * Phase(.51, mu) +
                        .1705 * Phase(-.19, mu) + .14 * Phase(.94, mu);
    const float forward_phase = Phase(.75, mu);
    const float isotropic_phase = 1.0 / (4.0 * PI);
    const bool solar_disc = has_sun && mu > 0.99985;
    const float3 sky_direction = abs(toward_sun.y) > .9999 ?
        normalize(float3(.02, toward_sun.y, 0)) : toward_sun;
    const float3 sky_sum = getValFromSkyLUT(float3( .8660254, .5, 0), sky_direction) +
                           getValFromSkyLUT(float3(-.8660254, .5, 0), sky_direction) +
                           getValFromSkyLUT(float3(0, .5,  .8660254), sky_direction) +
                           getValFromSkyLUT(float3(0, .5, -.8660254), sky_direction);
    const float3 diffuse_sky = max(sky_sum, 0.0) * (.81596395 * PI / 6.0) * (probe ? 1.0 : max(g_EnvironmentIntensity, 0.0));
    const float3 ground_bounce = reference_congestus && has_sun ?
        1.32920473 * _CloudGroundAlbedo * getValFromTLUT(tLUTRes, float3(0, groundRadiusMM, 0), toward_sun)
            * sun_irradiance * (0.5 * toward_sun.y / PI) : 0.0.xxx;
    // Trial: only the bottom of backlit, optically shaded, authored clouds.
    // The reflected source is Lambert ground at the existing mean .3 albedo.
    // The source follows atmospheric solar color but does not change direct Sun.
    const float solar_elevation_gate = 1.0 - smoothstep(.208, .391, toward_sun.y);
    const float3 center_dir = probe ? ray_direction : CloudAirRay(.5.xx);
    const float view_back_gate = smoothstep(.45, .75, dot(center_dir, toward_sun)) * smoothstep(.40, .65, mu);
    const float source_gate = solar_elevation_gate * view_back_gate;
    float3 lower_cloud_fill = 0.0.xxx;
    if (!probe && has_sun && !reference_congestus && _CloudRegionCount > .5 && _CloudUndersideFill > 0.0 && source_gate > .001)
    {
        uint tlut_w, tlut_h;
        _TexTransmittanceLUT.GetDimensions(tlut_w, tlut_h);
        // On non-physical skies or missing LUT, the engine binds 1x1 white: no lift.
        if ((tlut_w == 256u && tlut_h == 64u) || IsPackedAtmosphereTransmittanceLUT(uint2(tlut_w,tlut_h)))
        {
            const float3 reflected = sun_irradiance * _CloudGroundAlbedo *
                getValFromTLUT(tLUTRes, float3(0, groundRadiusMM, 0), toward_sun)
                * (0.5 * toward_sun.y / PI);
            lower_cloud_fill = reflected * (source_gate * saturate(_CloudUndersideFill));
        }
    }
    float weighted_cloud_distance = 0.0, opacity_sum = 0.0;
    float3 radiance = 0.0.xxx, transmittance = 1.0.xxx;
    bool exhausted = false;
    [loop]
    for (uint span = 0u; span < count && !exhausted; ++span)
    {
      const float2 interval = float2(intervals[span].x, min(intervals[span].y, surface_distance));
      const bool hero_span = int(span) == hero_index;
      const float length_m = hero_span || _CloudRegionCount > 0.5 ? interval.y - interval.x :
                             min(interval.y - interval.x, max(4.0 * _thickness, 26000.0));
      if (length_m <= 0.0)
          continue;
      const uint steps = hero_span
          ? (uint)clamp(ceil(length_m / max(1.0, _HeroCloudOptions.y)), 12.0, float(hero_max_steps))
          : clamp((uint)ceil(length_m / weather_step_m), min_view_steps, max_view_steps);
      const float segment = length_m / steps;
      [loop]
      for (uint i = 0; i < steps; ++i)
      {
        const float distance_m = interval.x + ((float)i + random_offset) * segment;
        const float3 p = origin + ray_direction * distance_m;
        const float height_m = TrialCloudHeight(p);
        const float density = EvalTrialDensity(p, height_m, max(.25 * segment, pixel_angle * distance_m), hero_span);
        if (density <= 0.0)
            continue;
        const float3 local_extinction = extinction * density;
        const float3 tau = local_extinction * segment;
        const float3 step_t = exp(-tau);
        // Preserve bright thin edges when 1 - exp(-tau) loses precision.
        const float3 thin_weight = tau * (1.0 - .5 * tau + tau * tau / 6.0);
        const float3 segment_weight = float3(tau.x < .001 ? thin_weight.x : 1.0 - step_t.x,
                                             tau.y < .001 ? thin_weight.y : 1.0 - step_t.y,
                                             tau.z < .001 ? thin_weight.z : 1.0 - step_t.z);
        const float3 scatter_weight = transmittance * segment_weight;
        const float max_t = max(transmittance.x, max(transmittance.y, transmittance.z));
        if (max_t >= .001)
        {
            const float height_fraction = saturate(height_m / _thickness);
            const float sky_gain = lerp(saturate(_Params.y), 1.0, smoothstep(.18, .72, height_fraction));
            const float reference_height = saturate(height_m / 2300.0);
            float3 incident = reference_congestus
                ? diffuse_sky * lerp(.75, 1.0, reference_height) + ground_bounce * lerp(1.0, .45, reference_height)
                : diffuse_sky * lerp(.75, 1.0, reference_height) * sky_gain;
            if (has_sun)
            {
#if defined(_QUALITY_ECONOMY) && !defined(_LOW_SUN_CLOUD_SELF_SHADOW) && !defined(_CLOUD_HIGH_ORDER_TRANSPORT)
                const bool fast_single_region = !probe && !hero_span && !reference_congestus &&
                                                _CloudRegionCount == 1.0 && _HeroCloudOptions.x <= 0.0;
                const float density_length = fast_single_region
                    ? IntegrateSingleRegionSolarDensityFast(p, toward_sun, light_steps)
                    : IntegrateTrialCloudSolarDensity(p, toward_sun, light_steps, true);
#else
                const float density_length = IntegrateTrialCloudSolarDensity(p, toward_sun, light_steps, true);
#endif
                const float3 sun_tau = extinction * density_length;
                const float3 direct = phase * exp(-sun_tau);
                const float3 order_1 = .46229775 * forward_phase * albedo *
                    (1.0 - exp(-local_extinction * 300.0)) * exp(-sun_tau * .25);
                float3 order_2 = 1.79482106 * isotropic_phase * albedo * albedo *
                    (1.0 - exp(-local_extinction * 100.0)) * exp(-sun_tau * .035);
#if defined(_CLOUD_HIGH_ORDER_TRANSPORT)
                float high_order_source;
                if (!probe && !hero_span && !reference_congestus && SampleHighOrderCloudField(p,ray_direction,high_order_source))
                    order_2=high_order_source.xxx;
#endif
                float3 sunlight = sun_irradiance;
                if (reference_congestus)
                {
                    sunlight *= AtmosphereIncidentSunTransmission(p,toward_sun);
                }
#if defined(_UNIFIED_CLOUD_SUN_SCATTERING)
                if (!reference_congestus)
                    sunlight *= AtmosphereIncidentSunTransmission(p,toward_sun);
#endif
                incident += sunlight * (direct + order_1 + order_2);
                // Estimate dark cloud only from the already-integrated solar
                // column. A lit rim has small tau and receives no added term.
                if (any(lower_cloud_fill > 0.0))
                {
                    const float lower_gate = 1.0 - smoothstep(.22, .62, height_fraction);
                    const float shade_gate = smoothstep(1.2, 4.0, dot(sun_tau, kTrialCloudLuminance));
                    incident += lower_cloud_fill * (lower_gate * shade_gate);
                }
            }
            radiance += scatter_weight * albedo * incident;
        }
        // Loss in accumulated transmittance at this step, not raw density.
        const float step_opacity = dot(scatter_weight, kTrialCloudLuminance);
        weighted_cloud_distance += distance_m * step_opacity;
        opacity_sum += step_opacity;
        transmittance *= step_t;
        if (max(transmittance.x, max(transmittance.y, transmittance.z)) < (solar_disc ? 1e-8 : .001))
        {
            exhausted = true;
            break;
        }
      }
    }
    spectral_T = saturate(transmittance);
    const float cloud_t = saturate(dot(transmittance, kTrialCloudLuminance));
    if (opacity_sum > 1e-5 && cloud_t < 1.0 && isfinite(weighted_cloud_distance))
        ray_distance_m = weighted_cloud_distance / opacity_sum;
    // Foreground view air is applied once in the compositor. Local sunlight
    // attenuation and diffuse incident sky above are not foreground transport.
    // This is a linear cloud radiance gain, independent of the camera pre-exposure
    // applied by the blit. Never change transmittance when adjusting exposure.
    return float4(max(radiance, 0.0) * (probe ? 1.0 : max(_Exposure, 0.0)), cloud_t);
}

float4 RenderTrialCloud(float2 uv, out float ray_distance_m)
{
    float3 unused_T;
    return IntegrateTrialCloudRay(uv, false, 0.0.xxx, 0.0.xxx, 1e20, 0.0, ray_distance_m, unused_T);
}
#endif
