#pragma once

#ifdef __cplusplus
#include "Framework/Math/Vector.hpp"
namespace Ailu::LightTransport::Probe
{
    using ProbeVector = Ailu::Math::Vector3f;
#define LT_PROBE_INLINE inline
#else
typedef float3 ProbeVector;
#define LT_PROBE_INLINE
#endif

struct ProbeValue
{
    ProbeVector _value;
    float _scale;
    float _bias;
};

LT_PROBE_INLINE ProbeValue ScaleBias(ProbeValue input)
{
    input._value.x = input._value.x * input._scale + input._bias;
    input._value.y = input._value.y * input._scale + input._bias;
    input._value.z = input._value.z * input._scale + input._bias;
    return input;
}

#ifdef __cplusplus
}
#endif

#undef LT_PROBE_INLINE
