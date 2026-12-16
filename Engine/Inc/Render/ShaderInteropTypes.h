#ifndef AILU_SHADER_INTEROP_TYPES_H
#define AILU_SHADER_INTEROP_TYPES_H

#ifdef __cplusplus
#include "Framework/Math/Matrix.hpp"

namespace Ailu::Render
{
    using float2 = ::Ailu::Math::Vector2f;
    using float3 = ::Ailu::Math::Vector3f;
    using float4 = ::Ailu::Math::Vector4f;
    using float4x4 = ::Ailu::Math::Matrix4x4f;
    using int4 = ::Ailu::Math::Vector4Int;
    using uint = ::Ailu::u32;
}
#endif

#endif
