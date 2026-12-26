#ifndef _PUNCTUAL_LIGHTING_H_
#define _PUNCTUAL_LIGHTING_H_

float GetRangeAtt(float light_distance, float attenuation_radius)
{
    if (attenuation_radius <= 0.0f)
        return 1.0f;
    const float normalized_distance = light_distance / attenuation_radius;
    const float window = Pow2(saturate(1.0f - Pow4(normalized_distance)));
    return normalized_distance >= 1.0f ? 0.0f : window;
}

// Shared by surface and froxel lighting. Range window and cone match the Renderer GPU data.
float GetDistanceAtt(float light_distance, float attenuation_radius, float source_radius = 0.01f)
{
    const float distance_squared = max(Pow2(light_distance), Pow2(max(source_radius, 1e-4f)));
    return rcp(distance_squared) * GetRangeAtt(light_distance, attenuation_radius);
}

float GetAngleAtt(float3 light_travel_dir, float3 light_dir, float angle_scale, float angle_offset)
{
    const float attenuation = saturate(dot(light_dir, light_travel_dir) * angle_scale + angle_offset);
    return attenuation * attenuation;
}
// Type C photometric axis is authored local -Y, C0=+X, C90=+Z; phi periodic at 360.
float3 SamplePunctualIES(ShaderPunctualIESData profile, float3 travel)
{
    const float len2 = dot(travel, travel);
    if (len2 <= 1e-12f)
        return 0.f.xxx;
    travel *= rsqrt(len2);
    const float theta = acos(clamp(dot(profile._axis, travel), -1.f, 1.f));
    float phi = atan2(dot(profile._c90, travel), dot(profile._c0, travel));
    phi = phi < 0.f ? phi + 2.f * PI : phi;
    const float2 xy = float2(theta * (360.f / PI), phi * (360.f / PI));
    // First row is CPU metadata. Remaining rows contain absolute cd at .5 degrees.
    uint2 lo = min((uint2)floor(xy), uint2(360u,720u));
    uint2 hi = min(lo+1u, uint2(360u,720u));
    float2 f = frac(xy);
    uint idx = NonUniformResourceIndex(profile._texture_plus_one - 1u);
    float a = g_bindless_texture2d[idx].Load(int3(lo.x,lo.y+1u,0)).r;
    float b = g_bindless_texture2d[idx].Load(int3(hi.x,lo.y+1u,0)).r;
    float c = g_bindless_texture2d[idx].Load(int3(lo.x,hi.y+1u,0)).r;
    float d = g_bindless_texture2d[idx].Load(int3(hi.x,hi.y+1u,0)).r;
    return max(lerp(lerp(a,b,f.x),lerp(c,d,f.x),f.y),0.f) * profile._radiometric_color_per_cd;
}
float3 GetPointAngularRadiance(uint index, float3 travel, float3 legacy)
{
    [branch] if (_PointIES[index]._texture_plus_one != 0u)
        return SamplePunctualIES(_PointIES[index],travel);
    return legacy;
}
float3 GetSpotAngularRadiance(uint index, float3 travel, ShaderSpotlLightData light)
{
    [branch] if (_SpotIES[index]._texture_plus_one != 0u)
        return SamplePunctualIES(_SpotIES[index],travel);
    return light._LightColor * GetAngleAtt(travel,light._LightDir,light._LightAngleScale,light._LightAngleOffset);
}
#endif
