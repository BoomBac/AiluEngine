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

LT_TRANSPORT_STEP_INLINE Vec3 TransportNeeContribution(Vec3 incident_radiance, Vec3 bsdf, float cosine,
                                                       float light_pdf, float mis_weight)
{
    if (light_pdf <= 0.0f || cosine <= 0.0f)
        return Vec3(0.0f, 0.0f, 0.0f);
    return (incident_radiance * bsdf * cosine) * (mis_weight / light_pdf);
}

LT_TRANSPORT_STEP_INLINE Vec3 TransportTerminalContribution(Vec3 throughput, Vec3 terminal_radiance,
                                                            float mis_weight)
{
    return throughput * terminal_radiance * mis_weight;
}

LT_TRANSPORT_STEP_INLINE Vec3 TransportCosineIrradianceSample(Vec3 outgoing_radiance)
{
    return outgoing_radiance * kTransportPi;
}

#ifdef __cplusplus
}
#endif

#undef LT_TRANSPORT_STEP_INLINE
#endif // AILU_LIGHT_TRANSPORT_STEP_HLSLI
