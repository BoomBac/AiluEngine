#pragma once

#include <cmath>
#include <cstdint>
#include <limits>

namespace Ailu::Render::RDG
{
    struct RelativeExtentDesc
    {
        float _scale_w = 1.0f;
        float _scale_h = 1.0f;
    };

    // Resolve at graph declaration using the current viewport. Physical descriptors never store relative dimensions.
    inline const char *ResolveRelativeExtent(const RelativeExtentDesc &desc, std::uint32_t viewport_width, std::uint32_t viewport_height,
                                            std::uint32_t &width, std::uint32_t &height)
    {
        width = height = 0;
        if (!std::isfinite(desc._scale_w) || !std::isfinite(desc._scale_h) || desc._scale_w <= 0 || desc._scale_h <= 0 ||
            viewport_width == 0 || viewport_height == 0) return "Relative texture extent requires finite positive scales and a nonzero viewport";
        const auto scaled_width = std::ceil(static_cast<double>(viewport_width) * desc._scale_w);
        const auto scaled_height = std::ceil(static_cast<double>(viewport_height) * desc._scale_h);
        if (scaled_width > (std::numeric_limits<std::uint32_t>::max)() || scaled_height > (std::numeric_limits<std::uint32_t>::max)())
            return "Relative texture extent overflows physical dimensions";
        width = static_cast<std::uint32_t>(scaled_width);
        height = static_cast<std::uint32_t>(scaled_height);
        return nullptr;
    }
}
