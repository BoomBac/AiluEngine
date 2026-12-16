#pragma once
#include "Render/SamplerTypes.h"
#include "RHI/Types/Sampler.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace Ailu::Render
{
    // Authoring/serialization compatibility only. New RHI callers use strict validation instead of this historical clamp policy.
    inline RHI::SamplerDesc ToRhiSamplerDesc(const SamplerDesc &desc)
    {
        RHI::SamplerDesc result;
        switch (desc._filter)
        {
            case EFilterMode::kPoint:
                result._min_filter = result._mag_filter = RHI::EFilter::kPoint;
                result._mip_filter = RHI::EMipmapFilter::kPoint;
                break;
            case EFilterMode::kBilinear: result._mip_filter = RHI::EMipmapFilter::kPoint; break;
            case EFilterMode::kTrilinear: break;
            case EFilterMode::kAnisotropic: result._max_anisotropy = std::clamp(desc._max_anisotropy, 1u, 16u); break;
            default: throw std::invalid_argument("Invalid legacy sampler filter");
        }
        const auto address = [](EWrapMode mode)
        {
            switch (mode)
            {
                case EWrapMode::kClamp: return RHI::EAddressMode::kClamp;
                case EWrapMode::kRepeat: return RHI::EAddressMode::kRepeat;
                case EWrapMode::kMirror: return RHI::EAddressMode::kMirror;
                case EWrapMode::kBorder: return RHI::EAddressMode::kBorder;
                default: throw std::invalid_argument("Invalid legacy sampler address mode");
            }
        };
        const auto finite = [](float value, float fallback) { return std::isfinite(value) ? value : fallback; };
        result._address_u = address(desc._address_u);
        result._address_v = address(desc._address_v);
        result._address_w = address(desc._address_w);
        result._mip_lod_bias = std::clamp(finite(desc._mip_bias, 0.0f), -16.0f, 15.99f);
        result._min_lod = std::max(0.0f, finite(desc._min_lod, 0.0f));
        result._max_lod = std::max(result._min_lod, finite(desc._max_lod, std::numeric_limits<float>::max()));
        result._border_color = {finite(desc._border_color.x, 0.0f), finite(desc._border_color.y, 0.0f),
                                finite(desc._border_color.z, 0.0f), finite(desc._border_color.w, 0.0f)};
        return result;
    }
}
