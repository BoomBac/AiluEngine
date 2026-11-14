//info begin
//pass begin::
//name: LensFlare
//vert: LensFlareVS
//pixel: LensFlarePS
//Cull: Off
//Fill: Solid
//ZTest: Off
//ZWrite: Off
//Queue: Transparent
//Blend: One,One
//pass end::
//info end

#include "../common.hlsli"


struct LensFlareElementData
{
    float4 position_type;
    float4 shape;
    float4 color_intensity;
    float4 optical_profile;
};
StructuredBuffer<LensFlareElementData> _LensFlareElements;
Texture2D<float> _SunVisibility;

PerMaterialCBufferBegin
    float _LensFlareIntensity;
    int _LensFlareElementCount;
    int _LensFlareApertureBladeCount;
    float _LensFlareApertureRotation;
    float4 _LensFlareViewport;
    float4 _SunScreenPos; // xy: normalized screen UV, z: projection valid, w: reserved
PerMaterialCBufferEnd


struct LensFlareVSOutput
{
    float4 position : SV_POSITION;
    float2 local_position : TEXCOORD0;
    nointerpolation uint element_index : TEXCOORD1;
    nointerpolation float2 optical_axis : TEXCOORD2;
    nointerpolation float off_axis : TEXCOORD3;
};

LensFlareVSOutput LensFlareVS(uint vertex_index : SV_VertexID, uint instance_index : SV_InstanceID)
{
    static const float2 kQuadVertices[6] = {
        float2(-1.0, -1.0), float2(-1.0, 1.0), float2(1.0, 1.0),
        float2(-1.0, -1.0), float2(1.0, 1.0), float2(1.0, -1.0)
    };

    LensFlareVSOutput output = (LensFlareVSOutput)0;
    output.element_index = instance_index;
    output.local_position = kQuadVertices[vertex_index];
    output.optical_axis = float2(1.0, 0.0);
    float2 viewport_size = _LensFlareViewport.xy;
    float aspeect_ratio = viewport_size.x / viewport_size.y;
    if (_SunScreenPos.z < 0.5 || instance_index >= _LensFlareElementCount)
    {
        output.position = float4(-1.0, -1.0, 0.0, 1.0);
    }
    else
    {
        float pos_factor = _LensFlareElements[instance_index].position_type.x;
        float radius = max(_LensFlareElements[instance_index].shape.x, 0.0);
        float2 sun_screen_pos = _SunScreenPos.xy;
        sun_screen_pos.y = 1.0 - sun_screen_pos.y; // flip y for screen space
        sun_screen_pos = sun_screen_pos * 2.0 - 1.0; // convert to clip space
        float2 ghost_center_ndc = (1.0 - pos_factor) * sun_screen_pos;
        float2 axis_metric = float2(ghost_center_ndc.x, ghost_center_ndc.y / max(aspeect_ratio, 1.0e-4));
        float axis_length = length(axis_metric);
        output.optical_axis = axis_length > 1.0e-5 ? axis_metric / axis_length : float2(1.0, 0.0);
        output.off_axis = saturate(length(ghost_center_ndc) * 0.70710678118);

        float quad_expansion = 1.0;
        const LensFlareElementData element = _LensFlareElements[instance_index];
        if (element.position_type.y < 0.5 && output.off_axis > 1.0e-5)
        {
            float ellipticity = clamp(element.optical_profile.x, -0.35, 0.35);
            float cat_eye_strength = saturate(element.optical_profile.y);
            if (abs(ellipticity) > 1.0e-5 || cat_eye_strength > 1.0e-5)
            {
                float stretch = clamp(1.0 + ellipticity * output.off_axis, 0.65, 1.35);
                float edge_width = clamp(abs(element.shape.z), 0.002, 1.0);
                float chromatic_offset = clamp(element.shape.w, 0.0, 0.25);
                float profile_extent = 1.0 + edge_width + chromatic_offset +
                                       cat_eye_strength * output.off_axis * 0.35;
                quad_expansion = clamp(max(stretch, rcp(stretch)) * profile_extent, 1.0, 3.5);
            }
        }

        output.local_position = kQuadVertices[vertex_index] * quad_expansion;
        float2 scale = float2(1.0, aspeect_ratio) * radius;
        float2 screen_pos = ghost_center_ndc + output.local_position * scale;
        output.position = float4(screen_pos, 0.0, 1.0);
    }
    return output;
}

float GetApertureRadius(float radius, float polar_angle)
{
    if (_LensFlareApertureBladeCount < 3)
        return radius;

    const float kPi = 3.14159265358979323846;
    const float blade_count = clamp((float)_LensFlareApertureBladeCount, 3.0, 12.0);
    const float sector_angle = 2.0 * kPi / blade_count;
    const float angle_to_edge = abs(frac((polar_angle + _LensFlareApertureRotation + 0.5 * sector_angle) /
                                          sector_angle) - 0.5) * sector_angle;
    return radius * cos(kPi / blade_count) / max(cos(angle_to_edge), 1.0e-4);
}

float EvaluateGhostBase(float distance, float profile_radius, float aperture_radius, float edge_width,
                        float gaussian_weight)
{
    float normalized_distance = distance / max(profile_radius, 0.002);
    float gaussian = exp(-2.0 * normalized_distance * normalized_distance);
    float aperture = 1.0 - smoothstep(aperture_radius, aperture_radius + edge_width, distance);
    return aperture * lerp(1.0, gaussian, saturate(gaussian_weight));
}

float EvaluateGhostProfile(float distance, float profile_radius, float aperture_radius, float edge_width,
                           float gaussian_weight, float profile_type, float rim_weight, float secondary_lobe_weight)
{
    float base_profile = EvaluateGhostBase(distance, profile_radius, aperture_radius, edge_width, gaussian_weight);
    if (profile_type < 0.5)
        return base_profile;

    float normalized_distance = distance / max(profile_radius, 0.002);
    float aperture = 1.0 - smoothstep(aperture_radius, aperture_radius + edge_width, distance);
    if (profile_type < 1.5)
    {
        float broad_rim = smoothstep(0.24, 0.52, normalized_distance) *
                          (1.0 - smoothstep(0.64, 1.0, normalized_distance));
        return base_profile + aperture * broad_rim * clamp(rim_weight, 0.0, 0.25);
    }

    float broad_lobe = exp(-0.5 * normalized_distance * normalized_distance);
    float central_lobe = exp(-2.0 * normalized_distance * normalized_distance);
    float multi_lobe = aperture * (0.72 * broad_lobe + 0.28 * central_lobe);
    return lerp(base_profile, multi_lobe, saturate(secondary_lobe_weight));
}

float EvaluateCatEyeMask(float2 local_position, float2 optical_axis, float off_axis, float radius,
                         float edge_width, float cat_eye_strength)
{
    if (cat_eye_strength <= 1.0e-5 || off_axis <= 1.0e-5)
        return 1.0;

    float shift = saturate(cat_eye_strength) * saturate(off_axis) * 0.35 * radius;
    float2 shifted_position = local_position - optical_axis * shift;
    float shifted_distance = length(shifted_position);
    float shifted_angle = atan2(shifted_position.y, shifted_position.x);
    float shifted_aperture = GetApertureRadius(radius, shifted_angle);
    return 1.0 - smoothstep(shifted_aperture, shifted_aperture + edge_width, shifted_distance);
}

float3 EvaluateLensFlareElement(float2 local_position, float2 optical_axis, float off_axis,
                               LensFlareElementData element)
{
    float distance = length(local_position);
    float polar_angle = atan2(local_position.y, local_position.x);
    float edge_width = max(abs(element.shape.z), 0.002);
    float profile_radius = clamp(element.shape.y, edge_width, 1.0);
    float chromatic_offset = clamp(element.shape.w, 0.0, 0.25);
    float radius_r = clamp(profile_radius - chromatic_offset, edge_width, 1.0);
    float radius_g = profile_radius;
    float radius_b = clamp(profile_radius + chromatic_offset, edge_width, 1.0);

    if (element.position_type.y < 0.5)
    {
        float ellipticity = clamp(element.optical_profile.x, -0.35, 0.35);
        float cat_eye_strength = saturate(element.optical_profile.y);
        if (abs(ellipticity) > 1.0e-5 && off_axis > 1.0e-5)
        {
            float2 tangent_axis = float2(-optical_axis.y, optical_axis.x);
            float radial_distance = dot(local_position, optical_axis);
            float tangential_distance = dot(local_position, tangent_axis);
            float stretch = clamp(1.0 + ellipticity * off_axis, 0.65, 1.35);
            local_position = optical_axis * (radial_distance * stretch) +
                             tangent_axis * (tangential_distance / stretch);
            distance = length(local_position);
            polar_angle = atan2(local_position.y, local_position.x);
        }

        float aperture_r = GetApertureRadius(radius_r, polar_angle);
        float aperture_g = GetApertureRadius(radius_g, polar_angle);
        float aperture_b = GetApertureRadius(radius_b, polar_angle);
        float gaussian_weight = saturate(element.position_type.z);
        float profile_type = clamp(round(element.position_type.w), 0.0, 2.0);
        float rim_weight = clamp(element.optical_profile.z, 0.0, 0.25);
        float secondary_lobe_weight = saturate(element.optical_profile.w);
        float ghost_r = EvaluateGhostProfile(distance, radius_r, aperture_r, edge_width,
            gaussian_weight, profile_type, rim_weight, secondary_lobe_weight);
        float ghost_g = EvaluateGhostProfile(distance, radius_g, aperture_g, edge_width,
            gaussian_weight, profile_type, rim_weight, secondary_lobe_weight);
        float ghost_b = EvaluateGhostProfile(distance, radius_b, aperture_b, edge_width,
            gaussian_weight, profile_type, rim_weight, secondary_lobe_weight);
        ghost_r *= EvaluateCatEyeMask(local_position, optical_axis, off_axis, radius_r, edge_width, cat_eye_strength);
        ghost_g *= EvaluateCatEyeMask(local_position, optical_axis, off_axis, radius_g, edge_width, cat_eye_strength);
        ghost_b *= EvaluateCatEyeMask(local_position, optical_axis, off_axis, radius_b, edge_width, cat_eye_strength);
        return float3(ghost_r, ghost_g, ghost_b);
    }

    float halo_r = exp(-0.5 * pow((distance - radius_r) / edge_width, 2.0));
    float halo_g = exp(-0.5 * pow((distance - radius_g) / edge_width, 2.0));
    float halo_b = exp(-0.5 * pow((distance - radius_b) / edge_width, 2.0));
    return float3(halo_r, halo_g, halo_b);
}

float4 LensFlarePS(LensFlareVSOutput input) : SV_TARGET
{
    const LensFlareElementData element = _LensFlareElements[input.element_index];
    const float visibility = _SunVisibility.Load(int3(0, 0, 0));
    float3 flare = EvaluateLensFlareElement(input.local_position, input.optical_axis, input.off_axis, element);
    flare *= element.color_intensity.rgb * element.color_intensity.a;
    return float4(flare * visibility * _LensFlareIntensity, 0.0);
}
