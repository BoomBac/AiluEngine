#include "LightTransportLightingCases.hlsli"

RWStructuredBuffer<float4> _Output : register(u0);
TextureCube<float4> _Sky : register(t0);
SamplerState _LinearClamp : register(s0);

#if defined(LIGHTING_PROBE_DXR)
[shader("raygeneration")]
void ProbeRayGen()
{
    const uint index = DispatchRaysIndex().x;
    if (index < kLightingProbeCount)
        _Output[index] = EvaluateLightingProbe(index);
}
#else
[numthreads(64, 1, 1)]
void Main(uint3 dispatch_id : SV_DispatchThreadID)
{
    if (dispatch_id.x < kLightingProbeCount)
        _Output[dispatch_id.x] = EvaluateLightingProbe(dispatch_id.x);
}

[numthreads(64, 1, 1)]
void CubeMain(uint3 dispatch_id : SV_DispatchThreadID)
{
    const uint index = dispatch_id.x;
    if (index >= kLightingCubeProbeCount)
        return;
    const float3 direction = LightingCubeProbeDirection(index);
    _Output[index * 2u] = _Sky.SampleLevel(_LinearClamp, direction, 0.0f);
    _Output[index * 2u + 1u] = float4(_Sky.SampleLevel(_LinearClamp, RotateEnvironmentDirection(direction, 0.37f), 0.0f).rgb * 2.5f, 1.0f);
}

[numthreads(1, 1, 1)]
void CubeCdfMain(uint3 dispatch_id : SV_DispatchThreadID)
{
    if (any(dispatch_id != 0u))
        return;
    const uint count = 6u * kLightingCubeResolution * kLightingCubeResolution;
    float weights[6u * kLightingCubeResolution * kLightingCubeResolution];
    float total = 0.0f;
    for (uint index = 0u; index < count; ++index)
    {
        const uint face = index / (kLightingCubeResolution * kLightingCubeResolution);
        const uint x = index % kLightingCubeResolution;
        const uint y = (index / kLightingCubeResolution) % kLightingCubeResolution;
        const float2 uv = EnvironmentFaceUv(x, y, kLightingCubeResolution, float2(0.5f, 0.5f));
        const float3 radiance = DecodeDistributionRadiance(_Sky.SampleLevel(_LinearClamp, CubeFaceDirection(face, uv), 0.0f).rgb);
        const float weight = EnvironmentLuminance(radiance) * CubeTexelSolidAngle(x, y, kLightingCubeResolution);
        weights[index] = weight;
        total += weight;
    }
    const bool fallback = EnvironmentUsesSolidAngleFallback(total);
    if (fallback)
        total = 4.0f * kTransportPi;
    float cumulative = 0.0f;
    for (uint index = 0u; index < count; ++index)
    {
        const uint x = index % kLightingCubeResolution;
        const uint y = (index / kLightingCubeResolution) % kLightingCubeResolution;
        const float solid_angle = CubeTexelSolidAngle(x, y, kLightingCubeResolution);
        cumulative += fallback ? solid_angle : weights[index];
        _Output[index] = float4(index + 1u == count ? 1.0f : EnvironmentCdfValue(cumulative, total), weights[index],
                                solid_angle, float(index / (kLightingCubeResolution * kLightingCubeResolution)));
    }
}
#endif
