//info begin
//pass begin::
//name: ui_viewport_glass
//vert: VSMain
//pixel: PSMain
//Cull: Off
//Queue: Transparent
//Blend: Src,OneMinusSrc,One,OneMinusSrc
//ZTest: Always
//ZWrite: Off
//pass end::
//info end

#include "common.hlsli"

struct VSInput
{
    float3 position : POSITION;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
    float4 rect : TEXCOORD1;
    float4 corner_radius : TEXCOORD2;
    float4 glass_params : TEXCOORD3; // spread, lens offset px, lens band px, lens mode
};
struct PSInput
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
    float4 tint : TEXCOORD1;
    float2 rect_size : TEXCOORD2;
    float4 corner_radius : TEXCOORD3;
    float4 glass_params : TEXCOORD4;
    float2 local_uv : TEXCOORD5;
};

PerMaterialCBufferBegin
    float4 _Color;
PerMaterialCBufferEnd
TEXTURE2D(_MainTex)
TEXTURE2D(_LensSourceTex)

PSInput VSMain(VSInput v)
{
    PSInput o;
    o.position = TransformToClipSpace(v.position);
    o.uv = v.uv;
    o.tint = v.color * _Color;
    o.rect_size = v.rect.zw;
    o.corner_radius = v.corner_radius;
    o.glass_params = v.glass_params;
    o.local_uv = (v.position.xy - v.rect.xy) / max(v.rect.zw, float2(0.0001f, 0.0001f));
    return o;
}

float RoundedRectSDF(float2 p, float2 size, float4 radii)
{
    float2 half_size = size * .5f;
    float2 centered = p - half_size;
    float radius = centered.x < 0.f ? (centered.y < 0.f ? radii.x : radii.w)
                                   : (centered.y < 0.f ? radii.y : radii.z);
    radius = clamp(radius, 0.f, min(half_size.x, half_size.y));
    float2 q = abs(centered) - half_size + radius;
    return length(max(q, 0.f)) + min(max(q.x, q.y), 0.f) - radius;
}

float LuminanceGlass(float3 rgb)
{
    return dot(rgb, float3(.2126f, .7152f, .0722f));
}

float4 PSMain(PSInput input) : SV_TARGET
{
    const float spread = input.glass_params.x;
    const float2 shape_size = max(input.rect_size - spread * 2.f, 1.f);
    const float2 p = input.local_uv * input.rect_size - spread;
    const float dist = RoundedRectSDF(p, shape_size, input.corner_radius);
    const float aa = max(fwidth(dist), .5f);
    const float coverage = 1.f - smoothstep(-aa, aa, dist);
    const float inside = max(-dist, 0.f);
    const float2 duvdx = ddx(input.uv), duvdy = ddy(input.uv);
    const float2 grad = float2(ddx(dist), ddy(dist));
    const float2 normal = grad * rsqrt(max(dot(grad,grad), 1e-6f));

    // The source is the existing shared half-resolution backdrop.
    // Outside the rounded shape only the inexpensive soft shadow is needed.
    const bool light_theme = LuminanceGlass(input.tint.rgb) > .5f;
    const float shadow_strength = light_theme ? .19f : .26f;
    const float shadow_a = spread > 0.f ? shadow_strength *
        (1.f - smoothstep(0.f, max(spread, .01f), max(dist, 0.f))) : 0.f;
    if (coverage <= 0.f)
        return float4(0.f, 0.f, 0.f, shadow_a);

    // Lens refraction is strictly confined to the inner edge, measured in
    // screen pixels. The centre and any foreground content are unchanged.
    const float derivative_scale = max(length(grad), 1e-3f);
    const float inside_px = inside / derivative_scale;
    // Cap the stronger band to less than half the short dimension. Even narrow
    // toolbars retain a flat, stable centre behind their foreground controls.
    const bool enhanced_lens = input.glass_params.w > .5f && input.glass_params.y > 1.51f;
    const float pixel_scale = max(max(length(ddx(p)), length(ddy(p))), 1e-3f);
    const float band = enhanced_lens
        ? min(input.glass_params.z, .40f * min(shape_size.x, shape_size.y) / pixel_scale)
        : input.glass_params.z;
    const float bevel_inside_px = enhanced_lens ? inside / pixel_scale : inside_px;
    const float lens_weight = input.glass_params.w * (1.f - smoothstep(.2f, max(band, .21f), bevel_inside_px));
    float2 lens_normal = normal;
    [branch] if (enhanced_lens && lens_weight > .001f)
    {
        // The exact rounded-box distance has a medial-axis derivative jump at
        // interior corners. Smoothly combine the two bevel sides instead of
        // flipping their normals across the diagonal. Use the SDF itself for
        // coverage and the actual rim, so the rounded outline is unchanged.
        const float2 centered = p - shape_size * .5f;
        const float2 side_dist_px = max(shape_size * .5f - abs(centered), 0.f) / pixel_scale;
        const float2 side_weight = 1.f - smoothstep(0.f, max(band, .21f), side_dist_px);
        const float2 smooth_normal = sign(centered) * side_weight;
        const float normal_len = length(smooth_normal);
        if (normal_len > 1e-4f)
            lens_normal = smooth_normal / normal_len;
    }
    const float2 offset = (duvdx * lens_normal.x + duvdy * lens_normal.y) * (input.glass_params.y * lens_weight);
    float3 backdrop = saturate(SAMPLE_TEXTURE2D_LOD(_MainTex, g_LinearClampSampler, input.uv + offset, 0).rgb);

    // The two-pass half-resolution blur removes fine screen features, so moving
    // it by a few pixels barely reads as refraction. Only the stronger lens's
    // inner rim blends in the original viewport, through the same displaced UV.
    // Explicit LOD and a coherent branch avoid a second fetch in the centre/A.
    const float enhanced_weight = enhanced_lens ? lens_weight : 0.f;
    [branch] if (enhanced_weight > .001f)
    {
        const float3 sharp = saturate(SAMPLE_TEXTURE2D_LOD(_LensSourceTex, g_LinearClampSampler, input.uv + offset, 0).rgb);
        backdrop = lerp(backdrop, sharp, .85f * enhanced_weight);
    }

    // Only increase tint when a locally extreme backdrop would compromise
    // contrast. Normal pixels retain exactly the theme's chosen glass alpha.
    const float backdrop_y = LuminanceGlass(backdrop);
    const float tint_y = LuminanceGlass(input.tint.rgb);
    // Preserve the original tint and readability guard in the centre, including
    // the entire A panel. The bevel itself is thinner and allows more backdrop.
    float alpha_tint = input.tint.a * (1.f - .48f * enhanced_weight);
    const float light_floor = lerp(.48f, .39f, enhanced_weight);
    const float dark_cap = lerp(.20f, .32f, enhanced_weight);
    if (light_theme && backdrop_y < light_floor)
        alpha_tint = max(alpha_tint, saturate((light_floor - backdrop_y) / max(tint_y - backdrop_y, 1e-4f)));
    if (!light_theme && backdrop_y > dark_cap)
        alpha_tint = max(alpha_tint, saturate((backdrop_y - dark_cap) / max(backdrop_y - tint_y, 1e-4f)));
    float3 glass = lerp(backdrop, input.tint.rgb, alpha_tint);

    // Gentle top/left rim and low-frequency bottom/right inner shadow. All
    // widths use the same pixel-distance SDF; no extra geometry/blur passes.
    const float2 light_dir = normalize(float2(-.65f, -1.f));
    const float lit = saturate(dot(normal, light_dir));
    const float shade = saturate(dot(normal, -light_dir));
    const float rim = 1.f - smoothstep(.15f, 1.0f, inside_px);
    const float soft_inner = 1.f - smoothstep(.4f, 3.0f, inside_px);
    const float rim_strength = light_theme ? .28f : .13f;
    glass = lerp(glass, 1.f.xxx, rim * (.22f + .78f * lit) * rim_strength);
    glass *= 1.f - shade * soft_inner * (light_theme ? .07f : .10f);

    // Straight-alpha composition for a colored body over its black outer shadow.
    const float alpha = coverage + shadow_a * (1.f - coverage);
    return float4(glass * (coverage / max(alpha, 1e-5f)), alpha);
}
