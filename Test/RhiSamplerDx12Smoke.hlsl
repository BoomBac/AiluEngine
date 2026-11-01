Texture2D<float4> color_input : register(t0);
Texture2D<float> depth_input : register(t1);
RWStructuredBuffer<float4> output_values : register(u0);
SamplerState dynamic_sampler : register(s0, space1);
SamplerComparisonState dynamic_compare : register(s0, space2);
SamplerState static_linear_wrap : register(s0);
SamplerState static_linear_clamp : register(s1);
SamplerState static_linear_border : register(s2);
SamplerState static_point_wrap : register(s3);
SamplerState static_point_clamp : register(s4);
SamplerState static_point_border : register(s5);
SamplerComparisonState static_compare : register(s6);
SamplerState static_anisotropic : register(s7);
cbuffer QueryConstants : register(b0)
{
    uint query_mode;
    uint static_slot;
    uint output_index;
    float coordinate_u;
    float coordinate_v;
    float explicit_lod;
    float gradient_x;
    float gradient_y;
    float compare_value;
};

[numthreads(1, 1, 1)]
void Main()
{
    const float2 coordinate = float2(coordinate_u, coordinate_v);
    float4 value;
    if (query_mode == 0) value = color_input.SampleLevel(dynamic_sampler, coordinate, explicit_lod);
    else if (query_mode == 1) value = color_input.SampleGrad(dynamic_sampler, coordinate, float2(gradient_x, 0), float2(0, gradient_y));
    else if (query_mode == 2) value = depth_input.SampleCmpLevelZero(dynamic_compare, coordinate, compare_value).xxxx;
    else if (query_mode == 3)
    {
        switch (static_slot)
        {
            case 0: value = color_input.SampleLevel(static_linear_wrap, coordinate, explicit_lod); break;
            case 1: value = color_input.SampleLevel(static_linear_clamp, coordinate, explicit_lod); break;
            case 2: value = color_input.SampleLevel(static_linear_border, coordinate, explicit_lod); break;
            case 3: value = color_input.SampleLevel(static_point_wrap, coordinate, explicit_lod); break;
            case 4: value = color_input.SampleLevel(static_point_clamp, coordinate, explicit_lod); break;
            case 5: value = color_input.SampleLevel(static_point_border, coordinate, explicit_lod); break;
            case 6: value = depth_input.SampleCmpLevelZero(static_compare, coordinate, compare_value).xxxx; break;
            default: value = color_input.SampleLevel(static_anisotropic, coordinate, explicit_lod); break;
        }
    }
    else value = 0;
    output_values[output_index] = value;
}
