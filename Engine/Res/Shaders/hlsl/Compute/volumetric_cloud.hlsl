#include "cs_common.hlsli"
#include "../geometry.hlsli"
#include "../atmosphere_common.hlsli"
#pragma kernel CloudMain
#pragma multi_compile CloudMain _QUALITY_LOW _QUALITY_HIGH
#pragma multi_compile CloudMain _ _TILE_RENDER
#pragma kernel CloudReprojection

#define THREAD_NUM 8

CBUFFER_START(CloudInfo)
    float4 _CloudTex_TexelSize;
    float3 _BaseWorldPos;
    float _height;
    float4 _Params;
    float3 _Absorption;
    float _Exposure;
    float3 _Scattering;
    float _DensityMultply;
    float _Threshold;
    float _thickness;
    uint2 _pixel_offset;
    float2 _JitterPrev;
    float2 _JitterCur;
CBUFFER_END

TEXTURE3D(_ShapeNoise)
TEXTURE3D(_DetailNoise)
TEXTURE2D(_NoiseTex)
TEXTURE2D(_CameraDepthTexture)
TEXTURE2D(_WeatherMap)

RWTEXTURE2D(_CloudTex,float4)

#define TYPE_OFFSET _Params.w
#define _Speed     _Params.z
#define _CloudZone float2(_height,_height + _thickness)


#if defined(_QUALITY_HIGH)
    #define MAX_STEP_COUNT 128
    #define MAX_STEPS_LIGHTS 8
#else
    #define MAX_STEP_COUNT 32
    #define MAX_STEPS_LIGHTS 8
#endif

#define BLOCK_WIDTH 4
#define LIGHT_RAY_STEP_SIZE 200
#define CLOUD_BASE_FREQ .00003
#define CLOUD_DETAIL_FREQ .0019
#define EARTH_RADIUS 6371000
#define G -0.3f
#define DENSITY_THRESHOLD 0.0
#define GOLDEN_RATIO 1.61803398875
#define PYHCICS_CLOUD 0
#define SUN_LIGHT_POWER 300
#define MAX_CLOUD_DIST 20000

// UI coefficients remain unchanged. Convert the old optical length (0.07 per step)
// at the default 6000 m / 128-step reference to inverse metres. Both scattering
// and extinction use this scale so albedo is preserved; quality only changes sampling.
static const float kCloudCoefficientToPerMeter = 0.07 / (6000.0 / 128.0);
static const float kCloudMinTransmittance = 1.0e-3;
static const float3 kCloudLuminanceWeights = float3(0.2126, 0.7152, 0.0722);

/* Ref
https://www.shadertoy.com/view/ttcSD8
https://www.shadertoy.com/view/3sffzj single_cloud
*/

 // Utility function that maps a value from one range to another.
 //GPU Pro7 2.4
float Remap( float original_value, float original_min,float original_max, float new_min, float new_max)
{
    return new_min + (((original_value - original_min) /
        ( original_max - original_min)) * (new_max - new_min));
}

float HeightDensityCurve(float h,float offset,float min0,float max0,float min1,float max1,float multiply,float pow_multiply)
{
    float a = smoothstep(min0,max0,h + offset);
    float b = smoothstep(min1,max1,1-h+ offset);
    return saturate(pow(a*b*multiply,pow_multiply));
}

float GetDensityHeightGradientForPoint(float height_frac,float3 weather)
{
    float type = saturate(weather.z + TYPE_OFFSET);
    //层云
    float stratus = HeightDensityCurve(height_frac,0.0,0.022,0.413,0.869,0.909,12.6,2);
    //积云
    float cumulus = HeightDensityCurve(height_frac,0.097,0.039,0.942,0.516,1,6.6,1.6);
    //积雨云
    float cumulonimbus = HeightDensityCurve(height_frac,0.026,0.025,0.321,0,0.572,2.5,1.2);
    float t1 = smoothstep(0.0, 0.5, type);
    float t2 = smoothstep(0.5, 1.0, type);
    float final_density = lerp(stratus,cumulus,t1);
    final_density = lerp(cumulus,cumulonimbus,t2);
    return final_density;
}

// Cloud geometry uses world metres with the planet centre at (0, -R, 0).
// Expand |p - centre|^2 - (R + altitude)^2 without subtracting two ~R^2 values.
// In particular, a centimetre-scale camera height is not rounded away by p.y += R.
float CloudSphereDistanceSquared(float3 p, float altitude)
{
    return dot(p.xz, p.xz) + (p.y - altitude) * (p.y + altitude + 2.0 * EARTH_RADIUS);
}

bool CloudSphereInterval(float3 origin, float3 direction, float altitude, out float2 interval)
{
    interval = 0.0.xx;
    float a = dot(direction, direction);
    float b = dot(origin, direction) + EARTH_RADIUS * direction.y;
    float c = CloudSphereDistanceSquared(origin, altitude);
    float discriminant = b * b - a * c;
    if (a <= 0.0 || discriminant < 0.0)
        return false;

    // Stable quadratic roots: c/q avoids cancellation for the nearby intersection.
    float root = sqrt(discriminant);
    float q = -b - (b >= 0.0 ? root : -root);
    if (q == 0.0)
        interval = (-b / a).xx;
    else
    {
        float t0 = q / a;
        float t1 = c / q;
        interval = float2(min(t0, t1), max(t0, t1));
    }
    return true;
}

bool CloudPlanetHit(float3 origin, float3 direction, out float distance_to_planet)
{
    distance_to_planet = 0.0;
    if (CloudSphereDistanceSquared(origin, 0.0) < 0.0)
        return true;
    float2 interval;
    if (CloudSphereInterval(origin, direction, 0.0, interval) && interval.y > max(interval.x, 0.0))
    {
        distance_to_planet = max(interval.x, 0.0);
        return true;
    }
    return false;
}

bool CloudShellInterval(float3 origin, float3 direction, out float2 interval)
{
    interval = 0.0.xx;
    if (_height < 0.0 || _thickness <= 0.0)
        return false;
    float2 outer;
    // The outer altitude is height + thickness, not 2 * height + thickness.
    if (!CloudSphereInterval(origin, direction, _height + _thickness, outer))
        return false;
    float first = max(outer.x, 0.0);
    float last = outer.y;
    float planet_distance;
    if (CloudPlanetHit(origin, direction, planet_distance))
        last = min(last, planet_distance);
    if (last <= first)
        return false;

    float2 inner;
    if (CloudSphereInterval(origin, direction, _height, inner) && inner.y > first && inner.x < last)
    {
        // Subtract the inner sphere and keep only the nearest forward shell segment.
        // This handles below/inside/above views, including exact shell boundaries.
        if (inner.x > first)
            last = min(last, inner.x);
        else
            first = max(first, inner.y);
    }
    interval = float2(first, last);
    return last > first;
}

float GetHeightFrac(float3 p, float2 cloud_zone)
{
    float radius = length(p + float3(0.0, EARTH_RADIUS, 0.0));
    // Rationalized radial height uses the same spheres as CloudShellInterval.
    float height_above_base = CloudSphereDistanceSquared(p, cloud_zone.x) / (radius + EARTH_RADIUS + cloud_zone.x);
    return height_above_base / max(cloud_zone.y - cloud_zone.x, 1.0e-6);
}

float EvalDensity(float3 pos, float height_frac, float mip_map, bool is_detail)
{
    float3 wind_dir = float3(1.0,0.0,0.0);
    float cloud_top_offset = 1300.0;
    if (height_frac <= 0.0 || height_frac >= 1.0 || _thickness <= 0.0 || _Threshold >= 1.0)
        return 0.0;
    // Preserve the existing noise phase; only intersection/height math is surface-relative.
    pos.y += EARTH_RADIUS;
    float3 weather_data = SAMPLE_TEXTURE2D_LOD(_WeatherMap,g_LinearWrapSampler,pos.xz* CLOUD_BASE_FREQ,mip_map).rgb;
    float density_height_gradient = GetDensityHeightGradientForPoint(height_frac,weather_data);
    pos += height_frac * wind_dir * cloud_top_offset;
    pos += (wind_dir + float3(0.0,0.2,0.0)) * _Time.y * _Speed * 100;
    float4 noise = SAMPLE_TEXTURE3D_LOD(_ShapeNoise,g_LinearWrapSampler,pos * CLOUD_BASE_FREQ,mip_map);
    //noise = pow(noise,0.45);
    float wfbm = noise.y * 0.625 + noise.z * 0.25 + noise.w * 0.125;
    float base_cloud = Remap(noise.x, wfbm-1.0, 1.0,0.0,1.0);
    base_cloud = Remap(base_cloud,0.85,1.0,0.0,1.0);
    base_cloud *= density_height_gradient;
    float cloud_coverage = 1.0;
    float base_cloud_coverage = Remap(base_cloud,1 - cloud_coverage ,1.0,0.0,1.0);
    base_cloud_coverage *= cloud_coverage;
    float final_cloud = base_cloud_coverage;
    if (is_detail)
    {
        float3 detail_uvw = pos * CLOUD_DETAIL_FREQ;
        detail_uvw.z +=_Time.y * -1.5 * 0.4;
        detail_uvw.y -=_Time.y *  2.3 * 0.4;
        float3 high_freq_noise = SAMPLE_TEXTURE3D_LOD(_DetailNoise,g_LinearWrapSampler,detail_uvw,mip_map).rgb;
        float high_freq_fbm = high_freq_noise.r * 0.625 + high_freq_noise.g * 0.25 + high_freq_noise.b * 0.125;
        float high_freq_noise_modifier = lerp(high_freq_fbm,1.0 - high_freq_fbm,saturate(height_frac * 10.0));
        final_cloud = Remap(base_cloud_coverage,high_freq_noise_modifier*0.2,1.0,0.0,1.0);
    }
    return max(0.0, Remap(final_cloud,_Threshold,1,0,max(_DensityMultply, 0.0)));
}
float3 BeerLambert(float3 sigma_a,float d)
{
    return exp(-sigma_a * d);
}
float Phase(float g,float vl)
{
    float g2 = g * g;
    float denom = 1 + g2 - 2 * g * vl;
    return 1 / (4 * PI) * (1 - g2) / pow(denom, 1.5);
    // float denom = 1 + g * g - 2 * g * vl;
    // return 1 / (4 * PI) * (1 - g * g) / (denom * sqrt(vl));
}

// https://twitter.com/FewesW/status/1364629939568451587/photo/1
float3 MultipleOctaves(float density_integral, float mu, float3 sigma_t)
{
    float3 luminance = float3(0,0,0);
    const float octaves = 4.0;
    
    // Attenuation
    float a = 1.0;
    // Contribution
    float b = 1.0;
    // Phase attenuation
    float c = 1.0;
    
    float phase;
    for(float i = 0.0; i < octaves; i++)
    {
        // Two-lobed HG
        phase = lerp(Phase(-0.1 * c, mu), Phase(0.3 * c, mu), 0.7);
        luminance += b * phase * BeerLambert(sigma_t * a, density_integral);
        // Lower is brighter
        a *= 0.2;
        // Higher is brighter
        b *= 0.5;
        c *= 0.5;
    }
    return luminance;
}

float3 AdjustSaturation(float3 color, float saturation)
{
    float gray = dot(color, float3(0.3, 0.59, 0.11));
    return lerp(float3(gray, gray, gray), color, saturation);
}

float3 LightMarch(float3 p, float mu, float3 toward_sun, float3 sigma_t)
{
    float planet_distance;
    if (CloudPlanetHit(p, toward_sun, planet_distance))
        return 0.0.xxx;
    float2 interval;
    if (!CloudShellInterval(p, toward_sun, interval))
        return MultipleOctaves(0.0, mu, sigma_t);

    // Retain the existing 1600 m shadow budget, but clip it to this cloud segment.
    // Accumulate density * metres, not average density. The same per-metre medium
    // is used by view and light rays; this deliberately strengthens old self-shadowing.
    float ray_length = min(interval.y - interval.x, LIGHT_RAY_STEP_SIZE * MAX_STEPS_LIGHTS);
    float segment_length = ray_length / MAX_STEPS_LIGHTS;
    float density_integral = 0.0;
    [loop]
    for (uint light_step = 0; light_step < MAX_STEPS_LIGHTS; light_step++)
    {
        float3 sample_light_pos = p + toward_sun * (interval.x + (light_step + 0.5) * segment_length);
        density_integral += EvalDensity(sample_light_pos, GetHeightFrac(sample_light_pos, _CloudZone), light_step * 0.5, false) * segment_length;
    }
    float3 transmittance = MultipleOctaves(density_integral, mu, sigma_t);
    // Empirical powder/multi-scattering model retained. HG uses raw cosine; only
    // this interpolation weight maps [-1, 1] to [0, 1].
    float powder_weight = saturate(0.5 + 0.5 * mu);
    return lerp(transmittance * 2.0 * (1.0 - BeerLambert(2.0 * sigma_t, density_integral)),
                transmittance, powder_weight);
}

float3 CloudOneMinusTransmittance(float3 optical_depth, float3 transmittance)
{
    // Avoid cancellation in 1-exp(-tau) for optically thin segments.
    float3 thin = optical_depth * (1.0 - 0.5 * optical_depth + optical_depth * optical_depth / 6.0);
    return float3(optical_depth.x < 1.0e-3 ? thin.x : 1.0 - transmittance.x,
                  optical_depth.y < 1.0e-3 ? thin.y : 1.0 - transmittance.y,
                  optical_depth.z < 1.0e-3 ? thin.z : 1.0 - transmittance.z);
}

[shader("compute")]
[numthreads(THREAD_NUM,THREAD_NUM,1)]
void CloudMain(CSInput input)
{
#if defined(_TILE_RENDER)
    //4x4 block,update 1 pixels at one frame,so we need 16 frame to update all pixels
    uint2 pixel_index = input.DispatchThreadID.xy * BLOCK_WIDTH + _pixel_offset;
#else
    uint2 pixel_index = input.DispatchThreadID.xy;
#endif
    if (pixel_index.x >= _CloudTex_TexelSize.z || pixel_index.y >= _CloudTex_TexelSize.w)
        return;
    float2 uv = (pixel_index + 0.5.xx) * _CloudTex_TexelSize.xy;
    float depth = SAMPLE_TEXTURE2D_DEPTH_LOD(_CameraDepthTexture,g_LinearClampSampler,uv,0);
    if (depth < 0.99)
    {
        _CloudTex[pixel_index] = float4(0,0,0,1);
        return;
    }
    float3 cam_dir = lerp(_LT,_RT,uv.x);
    cam_dir = lerp(cam_dir,lerp(_LB,_RB,uv.x),uv.y);
    cam_dir = normalize(cam_dir - _CameraPos.xyz);
    float3 cam_pos = _CameraPos.xyz;
    float2 cloud_interval;
    if (!CloudShellInterval(cam_pos, cam_dir, cloud_interval))
    {
        _CloudTex[pixel_index] = float4(0,0,0,1);
        return;
    }
    // Preserve the old below-cloud 4*thickness budget for all viewpoints. Jitter
    // changes the sample within each segment, never its optical length or coverage.
    float ray_length = min(cloud_interval.y - cloud_interval.x, 4.0 * _thickness);
    float segment_length = ray_length / MAX_STEP_COUNT;
    float3 total_transmittance = float3(1,1,1);
    float3 accumulated_color = float3(0,0,0);
    float3 sigma_s = max(_Scattering, 0.0) * kCloudCoefficientToPerMeter;
    float3 sigma_t = max(_Absorption, 0.0) * kCloudCoefficientToPerMeter + sigma_s;
    float3 single_scattering_albedo = sigma_s / max(sigma_t, 1.0e-20);
    float light_length_squared = dot(_MainlightWorldPosition.xyz, _MainlightWorldPosition.xyz);
    bool has_directional_light = light_length_squared > 1.0e-12;
    float3 light_dir = has_directional_light ? _MainlightWorldPosition.xyz * rsqrt(max(light_length_squared, 1.0e-12)) : float3(0,-1,0);
    float3 toward_sun = -light_dir;
    float sun_atten = dot(float3(0,1,0),-light_dir) * 0.5 + 0.5;
    //sun_atten = smoothstep(-1,1.0,sun_atten);
    float3 light_color = _DirectionalLights[0]._LightColor * SUN_LIGHT_POWER;
    float noise = SAMPLE_TEXTURE2D_LOD(_NoiseTex,g_LinearWrapSampler,uv,0).r;
    uint uFrame = uint(_Time.w);
    float offset = frac(noise + float(uFrame % 1023) / GOLDEN_RATIO);
    float mu = clamp(dot(cam_dir, toward_sun), -1.0, 1.0);
    float phase = lerp(Phase(G, mu),Phase(-G, mu),0.7);
    // SkyView stores radiance divided by PI (see sky_atmosphere.hlsl).
    // Two upper-hemisphere taps approximate diffuse sky in-scattering outside the march.
    // The half-sphere solid-angle fraction supplies the 0.5 factor.
    float3 sky_lookup_sun = abs(toward_sun.y) > 0.9999 ?
        normalize(float3(0.02, toward_sun.y, 0.0)) : toward_sun;
    float3 sky_a = getValFromSkyLUT(float3(0.6, 0.8, 0.0), sky_lookup_sun);
    float3 sky_b = getValFromSkyLUT(float3(-0.6, 0.8, 0.0), sky_lookup_sun);
    float3 sky_ambient = max(0.5 * (sky_a + sky_b), 0.0) * (0.5 * PI * max(g_EnvironmentIntensity, 0.0));
    float mip_map = 0.0;
    [loop]
    for (uint step = 0; step < MAX_STEP_COUNT; step++)
    {
        float sample_distance = cloud_interval.x + (step + offset) * segment_length;
        float3 sample_pos = cam_pos + cam_dir * sample_distance;
        float height_frac = GetHeightFrac(sample_pos, _CloudZone);
        float density = EvalDensity(sample_pos, height_frac, mip_map, true);
        if (density > DENSITY_THRESHOLD)
        {
            // Cheap height-based visibility for diffuse skylight: less sky is
            // visible from the cloud base than the exposed top. Not multiple-scattering transport.
            float sky_visibility = lerp(0.45, 1.0, saturate(height_frac));
            float3 incident_radiance = sky_ambient * sky_visibility;
            if (has_directional_light)
            {
                // Keep the existing SkyView lookup and artistic lighting scale in this fix.
                float3 planet_pos = sample_pos + float3(0.0, EARTH_RADIUS, 0.0);
                float3 end_p = normalize(planet_pos + light_dir * 600000);
                end_p.y = max(0,end_p.y);
                end_p.y = lerp(0,0.005,end_p.y);
                light_color = getValFromSkyLUT(normalize(end_p),light_dir) * SUN_LIGHT_POWER * _DirectionalLights[0]._LightColor * sun_atten;
                light_color = AdjustSaturation(light_color,1-sun_atten);
                float3 in_scattering = LightMarch(sample_pos,mu,toward_sun,sigma_t);
                incident_radiance += light_color * phase * in_scattering;
            }
            float3 sample_sigma_t = density * sigma_t;
            float3 optical_depth = sample_sigma_t * segment_length;
            float3 cur_transmittance = BeerLambert(sample_sigma_t,segment_length);
            // Analytic constant-segment integration: T * Li * (sigma_s/sigma_t) * (1-exp(-tau)).
            // The albedo form is defined for vacuum channels and avoids 0/0 at zero density.
            accumulated_color += total_transmittance * incident_radiance * single_scattering_albedo *
                                 CloudOneMinusTransmittance(optical_depth, cur_transmittance);
            total_transmittance *= cur_transmittance;
            if (max(total_transmittance.x, max(total_transmittance.y, total_transmittance.z)) < kCloudMinTransmittance)
                break; // Retain residual T instead of forcing an opaque discontinuity.
        }
    }
    // CloudBlit uses L_cloud + alpha * L_scene, not opacity. This is exact for
    // neutral extinction (T.r == T.g == T.b). Existing coloured coefficients keep
    // RGB transport internally, but one alpha can only approximate their background
    // attenuation; luminance(T) is explicit until a separate RGB-T format is designed.
    float alpha = saturate(dot(total_transmittance, kCloudLuminanceWeights));
    //accumulated_color.r = Remap(accumulated_color.r,0,1,0,_Exposure);
    //accumulated_color.g = Remap(accumulated_color.g,0,1,0,_Exposure);
    //accumulated_color.b = Remap(accumulated_color.b,0,1,0,_Exposure);
    accumulated_color = pow(accumulated_color,_Exposure);
    _CloudTex[pixel_index] = float4(accumulated_color, alpha);
}

TEXTURE2D(_CloudHistoryTex)
TEXTURE2D(_MotionVectorTexture)
[shader("compute")]
[numthreads(THREAD_NUM,THREAD_NUM,1)]
void CloudReprojection(CSInput input)
{
    uint2 pixel_index = input.DispatchThreadID.xy;
    if (pixel_index.x >= _CloudTex_TexelSize.z || pixel_index.y >= _CloudTex_TexelSize.w)
        return;
    if (pixel_index.x % BLOCK_WIDTH == _pixel_offset.x && pixel_index.y % BLOCK_WIDTH == _pixel_offset.y)
        return;
    float2 uv = (pixel_index + 0.5.xx) * _CloudTex_TexelSize.xy;
    float2 mv = _MotionVectorTexture[pixel_index].xy;
    float2 prev_uv = uv - mv + (_JitterPrev - _JitterCur);
    if (any(prev_uv != saturate(prev_uv)))
    {
        _CloudTex[input.DispatchThreadID.xy] = float4(0,0,0,1);
        return;
    }
    _CloudTex[input.DispatchThreadID.xy] = SAMPLE_TEXTURE2D_LOD(_CloudHistoryTex,g_LinearClampSampler,prev_uv,0);
}
