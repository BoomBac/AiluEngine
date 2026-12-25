//info begin
//pass begin::
//name: vfx_gpu_candidate_b_alpha
//vert: VfxGpuParticleVS
//pixel: VfxGpuNoSoftStraightPS
//Cull: Off
//Queue: Transparent
//Blend: Src,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_candidate_b_additive
//vert: VfxGpuParticleVS
//pixel: VfxGpuNoSoftStraightPS
//Cull: Off
//Queue: Transparent
//Blend: Src,One,One,One
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_candidate_b_premul
//vert: VfxGpuParticleVS
//pixel: VfxGpuNoSoftPremulPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_candidate_c_alpha
//vert: VfxGpuExposureVS
//pixel: VfxGpuExposureStraightPS
//Cull: Off
//Queue: Transparent
//Blend: Src,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_candidate_c_additive
//vert: VfxGpuExposureVS
//pixel: VfxGpuExposureStraightPS
//Cull: Off
//Queue: Transparent
//Blend: Src,One,One,One
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_candidate_c_premul
//vert: VfxGpuExposureVS
//pixel: VfxGpuExposurePremulPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//Properties
//{
//  _MainTex("MainTex",Texture2D) = white
//}
//info end

#include "vfx_gpu_particle.hlsl"

// M4 candidate B: only selected when the caller proves plain no-soft billboard
// semantics. Same texture sample, alpha saturation, RGB operation order and
// hardware depth/blend state as the original entry; no discard or cutoff.
float4 VfxGpuNoSoftStraightPS(VfxGpuVSOutput input) : SV_TARGET
{
    const float4 texel = SAMPLE_TEXTURE2D_LOD(_MainTex, g_LinearClampSampler, input._uv, 0.0f);
    const float alpha = saturate(texel.a * input._color.a);
    const float3 rgb = texel.rgb * input._color.rgb * GetPreExposure();
    return float4(rgb, alpha);
}

float4 VfxGpuNoSoftPremulPS(VfxGpuVSOutput input) : SV_TARGET
{
    const float4 texel = SAMPLE_TEXTURE2D_LOD(_MainTex, g_LinearClampSampler, input._uv, 0.0f);
    const float alpha = saturate(texel.a * input._color.a);
    const float3 rgb = texel.rgb * input._color.rgb * GetPreExposure();
    return float4(rgb * alpha, alpha);
}

// M4 candidate C: the per-camera exposure scalar (including the optional real
// 1x1 EV texture) is invariant across a draw. Move precisely that scalar query
// to the vertex stage, leaving texture * color * exposure order in the pixel stage.
// Its cost can grow with particle vertices; acceptance therefore needs both low
// and high overdraw measurements before any automatic routing is considered.
struct VfxGpuExposureVSOutput
{
    float4 _position : SV_POSITION;
    float2 _uv : TEXCOORD0;
    float4 _color : COLOR0;
    nointerpolation float _pre_exposure : TEXCOORD1;
};

VfxGpuExposureVSOutput VfxGpuExposureVS(uint vertex_index : SV_VertexID, uint instance_index : SV_InstanceID)
{
    const VfxGpuVSOutput base = VfxGpuParticleVS(vertex_index, instance_index);
    VfxGpuExposureVSOutput output;
    output._position = base._position;
    output._uv = base._uv;
    output._color = base._color;
    output._pre_exposure = GetPreExposure();
    return output;
}

float4 VfxGpuExposureStraightPS(VfxGpuExposureVSOutput input) : SV_TARGET
{
    const float4 texel = SAMPLE_TEXTURE2D_LOD(_MainTex, g_LinearClampSampler, input._uv, 0.0f);
    const float alpha = saturate(texel.a * input._color.a);
    const float3 rgb = texel.rgb * input._color.rgb * input._pre_exposure;
    return float4(rgb, alpha);
}

float4 VfxGpuExposurePremulPS(VfxGpuExposureVSOutput input) : SV_TARGET
{
    const float4 texel = SAMPLE_TEXTURE2D_LOD(_MainTex, g_LinearClampSampler, input._uv, 0.0f);
    const float alpha = saturate(texel.a * input._color.a);
    const float3 rgb = texel.rgb * input._color.rgb * input._pre_exposure;
    return float4(rgb * alpha, alpha);
}

