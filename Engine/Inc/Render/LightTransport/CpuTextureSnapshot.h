#pragma once

#include "Framework/Core/Containers/Vector.h"
#include "Framework/Math/Vector.hpp"
#include "Render/LightTransport/TransportMath.h"

#include <algorithm>
#include <limits>

namespace Ailu::Render::LightTransport
{
    using CpuTextureTexel = ::Ailu::Math::Vector4f;

    struct CpuTextureMip
    {
        uint _width = 0u;
        uint _height = 0u;
        Vector<CpuTextureTexel> _texels;
    };

    struct CpuTextureSnapshot
    {
        // Linear RGB, linear alpha. Decode the source view before filtering; no asset or GPU pointers survive extraction.
        Vector<CpuTextureMip> _mips;
        uint _sampled_channels = 4u;
        bool _alpha_only = false;
        bool _is_srgb = false;
    };

    enum class CpuTextureFilter : uint { kPoint, kBilinear, kTrilinear, kAnisotropic };
    enum class CpuTextureAddress : uint { kClamp, kRepeat, kMirror, kBorder };

    struct CpuTextureSampler
    {
        CpuTextureFilter _filter = CpuTextureFilter::kTrilinear;
        CpuTextureAddress _address_u = CpuTextureAddress::kRepeat;
        CpuTextureAddress _address_v = CpuTextureAddress::kRepeat;
        float _mip_bias = 0.0f;
        float _min_lod = 0.0f;
        float _max_lod = std::numeric_limits<float>::max();
        CpuTextureTexel _border_color = CpuTextureTexel::kZero;
    };

    inline bool ValidateCpuTexture(const CpuTextureSnapshot &texture)
    {
        if (texture._mips.empty() || texture._sampled_channels == 0u || texture._sampled_channels > 4u)
            return false;
        uint width = texture._mips.front()._width;
        uint height = texture._mips.front()._height;
        if (width == 0u || height == 0u || width > 65536u || height > 65536u)
            return false;
        for (size_t index = 0u; index < texture._mips.size(); ++index)
        {
            const auto &mip = texture._mips[index];
            if (mip._width != width || mip._height != height || mip._texels.size() != size_t(width) * height)
                return false;
            for (const auto &texel : mip._texels)
                if (!std::isfinite(texel.x) || !std::isfinite(texel.y) || !std::isfinite(texel.z) || !std::isfinite(texel.w))
                    return false;
            if (width == 1u && height == 1u && index + 1u != texture._mips.size())
                return false;
            width = std::max(1u, width >> 1u);
            height = std::max(1u, height >> 1u);
        }
        return true;
    }

    inline bool ValidateCpuTextureSampler(const CpuTextureSampler &sampler)
    {
        // Native anisotropic SampleLevel has not passed the parity gate; do not silently treat it as trilinear.
        return uint(sampler._filter) <= uint(CpuTextureFilter::kTrilinear) &&
               uint(sampler._address_u) <= uint(CpuTextureAddress::kBorder) && uint(sampler._address_v) <= uint(CpuTextureAddress::kBorder) &&
               std::isfinite(sampler._mip_bias) && std::isfinite(sampler._min_lod) && std::isfinite(sampler._max_lod) &&
               sampler._min_lod >= 0.0f && sampler._max_lod >= sampler._min_lod &&
               std::isfinite(sampler._border_color.x) && std::isfinite(sampler._border_color.y) &&
               std::isfinite(sampler._border_color.z) && std::isfinite(sampler._border_color.w);
    }

    inline int AddressCpuTextureTexel(int coordinate, int extent, CpuTextureAddress address)
    {
        if (address == CpuTextureAddress::kClamp)
            return std::clamp(coordinate, 0, extent - 1);
        if (address == CpuTextureAddress::kBorder)
            return coordinate < 0 || coordinate >= extent ? -1 : coordinate;
        const int period = address == CpuTextureAddress::kMirror ? extent * 2 : extent;
        int wrapped = coordinate % period;
        if (wrapped < 0)
            wrapped += period;
        return wrapped < extent ? wrapped : period - 1 - wrapped;
    }

    inline CpuTextureTexel SampleCpuTextureMip(const CpuTextureMip &mip, const CpuTextureSampler &sampler, float2 uv)
    {
        // Reduce large UVs before conversion to integer texel coordinates.
        const auto reduce = [](float value, CpuTextureAddress address)
        {
            if (address == CpuTextureAddress::kRepeat)
                return value - std::floor(value);
            if (address == CpuTextureAddress::kMirror)
                return value - std::floor(value * 0.5f) * 2.0f;
            return std::clamp(value, -1.0f, 2.0f);
        };
        const float u = reduce(uv.x, sampler._address_u) * float(mip._width);
        const float v = reduce(uv.y, sampler._address_v) * float(mip._height);
        const auto load = [&](int x, int y)
        {
            x = AddressCpuTextureTexel(x, int(mip._width), sampler._address_u);
            y = AddressCpuTextureTexel(y, int(mip._height), sampler._address_v);
            return x < 0 || y < 0 ? sampler._border_color : mip._texels[size_t(y) * mip._width + x];
        };
        if (sampler._filter == CpuTextureFilter::kPoint)
            return load(int(std::floor(u)), int(std::floor(v)));
        const float x = u - 0.5f;
        const float y = v - 0.5f;
        const int x0 = int(std::floor(x));
        const int y0 = int(std::floor(y));
        const float fx = x - std::floor(x);
        const float fy = y - std::floor(y);
        const auto top = load(x0, y0) * (1.0f - fx) + load(x0 + 1, y0) * fx;
        const auto bottom = load(x0, y0 + 1) * (1.0f - fx) + load(x0 + 1, y0 + 1) * fx;
        return top * (1.0f - fy) + bottom * fy;
    }

    // Call only with a validated immutable snapshot/sampler. Path materials use explicit LOD zero plus manual and native sampler bias.
    inline CpuTextureTexel SampleCpuTexture(const CpuTextureSnapshot &texture, const CpuTextureSampler &sampler, float2 uv, float lod = 0.0f)
    {
        CpuTextureSampler resolved = sampler;
        if (texture._alpha_only)
            resolved._border_color.x = resolved._border_color.y = resolved._border_color.z = 0.0f;
        else
        {
            if (texture._sampled_channels < 2u) resolved._border_color.y = 0.0f;
            if (texture._sampled_channels < 3u) resolved._border_color.z = 0.0f;
            if (texture._sampled_channels < 4u) resolved._border_color.w = 1.0f;
        }
        const float level = std::clamp(std::clamp(lod + sampler._mip_bias, sampler._min_lod, sampler._max_lod),
                                       0.0f, float(texture._mips.size() - 1u));
        if (sampler._filter == CpuTextureFilter::kPoint || sampler._filter == CpuTextureFilter::kBilinear)
            return SampleCpuTextureMip(texture._mips[size_t(std::floor(level + 0.5f))], resolved, uv);
        const size_t low = size_t(std::floor(level));
        const size_t high = std::min(low + 1u, texture._mips.size() - 1u);
        const float fraction = level - float(low);
        return SampleCpuTextureMip(texture._mips[low], resolved, uv) * (1.0f - fraction) +
               SampleCpuTextureMip(texture._mips[high], resolved, uv) * fraction;
    }
}
