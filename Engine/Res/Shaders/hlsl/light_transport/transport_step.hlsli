#ifndef AILU_LIGHT_TRANSPORT_STEP_HLSLI
#define AILU_LIGHT_TRANSPORT_STEP_HLSLI

#include "shared_math.hlsli"

#ifdef __cplusplus
namespace Ailu::Render::LightTransport
{
#define LT_TRANSPORT_STEP_INLINE inline
#else
#define LT_TRANSPORT_STEP_INLINE
#endif

LT_TRANSPORT_STEP_INLINE float3 TransportNeeContribution(float3 incident_radiance, float3 bsdf, float cosine,
                                                       float light_pdf, float mis_weight)
{
    if (light_pdf <= 0.0f || cosine <= 0.0f)
        return float3(0.0f, 0.0f, 0.0f);
    return (incident_radiance * bsdf * cosine) * (mis_weight / light_pdf);
}

LT_TRANSPORT_STEP_INLINE float3 TransportTerminalContribution(float3 throughput, float3 terminal_radiance,
                                                            float mis_weight)
{
    return throughput * terminal_radiance * mis_weight;
}

LT_TRANSPORT_STEP_INLINE float3 TransportCosineIrradianceSample(float3 outgoing_radiance)
{
    return outgoing_radiance * kTransportPi;
}

#ifdef __cplusplus
}
#endif

#undef LT_TRANSPORT_STEP_INLINE
#endif // AILU_LIGHT_TRANSPORT_STEP_HLSLI
