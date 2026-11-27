#include "LightTransportDielectricCases.hlsli"

RWStructuredBuffer<float4> _Output : register(u0);

#if defined(DIELECTRIC_PROBE_DXR)
[shader("raygeneration")]
void ProbeRayGen()
{
    const uint index = DispatchRaysIndex().x;
    if (index < kDielectricProbeCount)
        _Output[index] = EvaluateDielectricProbe(index);
}
#else
[numthreads(64, 1, 1)]
void Main(uint3 dispatch_id : SV_DispatchThreadID)
{
    if (dispatch_id.x < kDielectricProbeCount)
        _Output[dispatch_id.x] = EvaluateDielectricProbe(dispatch_id.x);
}
#endif
