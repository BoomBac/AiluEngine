#pragma once

#include "Framework/Core/Types.h"
#include "Framework/Platform/Api.h"
#include "Framework/Core/ReflectionMacros.h"
#include "Framework/Math/Vector.hpp"
#include "generated/SamplerTypes.gen.h"

namespace Ailu
{
    namespace Render
    {
        using Math::Vector4f;

        AENUM()
        enum class EFilterMode
        {
            kPoint,
            kBilinear,
            kTrilinear,
            kAnisotropic
        };

        AENUM()
        enum class EWrapMode
        {
            kClamp,
            kRepeat,
            kMirror,
            kBorder
        };

        ASTRUCT()
        struct AILU_API SamplerDesc
        {
            GENERATED_BODY()
            APROPERTY()
            EFilterMode _filter = EFilterMode::kTrilinear;
            APROPERTY()
            EWrapMode _address_u = EWrapMode::kRepeat;
            APROPERTY()
            EWrapMode _address_v = EWrapMode::kRepeat;
            APROPERTY()
            EWrapMode _address_w = EWrapMode::kRepeat;
            APROPERTY()
            u32 _max_anisotropy = 16u;
            APROPERTY()
            f32 _mip_bias = 0.0f;
            APROPERTY()
            f32 _min_lod = 0.0f;
            APROPERTY()
            f32 _max_lod = 3.402823466e+38F;
            APROPERTY()
            Vector4f _border_color = Vector4f::kZero;
        };

        ASTRUCT()
        struct AILU_API TextureSamplingSettings
        {
            GENERATED_BODY()
            APROPERTY()
            bool _override_sampler = false;
            APROPERTY()
            SamplerDesc _sampler_desc;
            APROPERTY()
            bool _apply_view_mip_bias = true;
        };

    }// namespace Render
}// namespace Ailu
