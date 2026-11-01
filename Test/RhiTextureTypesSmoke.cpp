#include "RHI/Types/Texture.h"
#include <array>
#include <iostream>
#include <unordered_map>

#if defined(__dxgiformat_h__) || defined(__d3d12_h__) || defined(_WINDOWS_)
#error Public RHI texture headers must not import Windows graphics headers.
#endif

namespace
{
    using namespace Ailu::RHI;
    std::uint32_t s_checks = 0;
    std::uint32_t s_failures = 0;

    void Check(bool condition, const char *message)
    {
        ++s_checks;
        if (condition) return;
        ++s_failures;
        std::cerr << "FAIL: " << message << '\n';
    }

    FormatCapabilities FullCapabilities()
    {
        FormatCapabilities caps;
        caps._sampled = caps._shader_load = caps._storage_read = caps._storage_write = true;
        caps._color_attachment = caps._depth_attachment = caps._copy_src = caps._copy_dst = true;
        caps._texture_1d = caps._texture_2d = caps._texture_3d = caps._texture_cube = true;
        caps._msaa_sample_counts = 1 | 2 | 4 | 8;
        return caps;
    }

    void CheckExtentsAndMips()
    {
        const auto caps = FullCapabilities();
        for (const auto size : {1u, 3u, 4096u, 16384u, 16385u, 0xffffffffu})
        {
            TextureDesc desc;
            desc._extent = {size, size, 1};
            Check((ValidateTextureDesc(desc, caps) == nullptr) == (size <= 16384), "2D device extent boundary");
        }
        for (const auto extent : {Extent3D{1, 1, 1}, Extent3D{7, 5, 1}, Extent3D{4096, 2048, 1}, Extent3D{32, 8, 64}})
        {
            TextureDesc desc;
            desc._dimension = extent._depth > 1 ? ETextureDimension::k3D : ETextureDimension::k2D;
            desc._extent = extent;
            const auto full_mips = FullTextureMipCount(extent);
            for (std::uint32_t mip = 0; mip <= full_mips + 1; ++mip)
            {
                desc._mip_levels = mip;
                Check((ValidateTextureDesc(desc, caps) == nullptr) == (mip >= 1 && mip <= full_mips), "explicit mip count limits");
            }
            const auto normalized = NormalizeTextureDesc(desc);
            Check(normalized._mip_levels == desc._mip_levels, "normalization never clamps an invalid mip count");
        }
        Check(FullTextureMipCount({0, 1, 1}) == 0, "zero extent has no chain");
        Check(FullTextureMipCount({0xffffffffu, 1, 1}) == 32, "full chain computation does not overflow at uint32 maximum");
        for (const auto extent : {Extent3D{0, 1, 1}, Extent3D{1, 0, 1}, Extent3D{1, 1, 0}})
        {
            TextureDesc desc;
            desc._extent = extent;
            Check(ValidateTextureDesc(desc) != nullptr, "every zero extent axis is invalid");
        }
        TextureDesc one_d;
        one_d._dimension = ETextureDimension::k1D;
        one_d._extent._width = 17;
        one_d._array_layers = 3;
        Check(ValidateTextureDesc(one_d, caps) == nullptr, "1D array dimensions are explicit");
        one_d._extent._height = 2;
        Check(ValidateTextureDesc(one_d) != nullptr, "1D height must be one");
        one_d._extent = {17, 1, 2};
        Check(ValidateTextureDesc(one_d) != nullptr, "1D depth must be one");
        std::cout << "TEX-01/02 extent, explicit mip and overflow boundaries validated\n";
    }

    void CheckDimensionsAndArrays()
    {
        const auto caps = FullCapabilities();
        for (const auto layers : {0u, 1u, 6u, 12u, 2048u, 2049u, 0xffffffffu})
        {
            TextureDesc desc;
            desc._extent = {32, 32, 1};
            desc._array_layers = layers;
            Check((ValidateTextureDesc(desc, caps) == nullptr) == (layers >= 1 && layers <= 2048), "array layer boundaries");
            desc._cube_compatible = true;
            Check((ValidateTextureDesc(desc, caps) == nullptr) == (layers >= 1 && layers <= 2048 && layers % 6 == 0), "cube array has full faces");
        }
        TextureDesc desc;
        desc._dimension = ETextureDimension::k3D;
        desc._extent = {17, 9, 7};
        Check(ValidateTextureDesc(desc, caps) == nullptr, "volume depth is separate from array layers");
        desc._array_layers = 2;
        Check(ValidateTextureDesc(desc) != nullptr, "3D array textures rejected");
        desc._array_layers = 1;
        desc._extent._depth = 2049;
        Check(ValidateTextureDesc(desc, caps) != nullptr, "volume depth device limit");
        desc = {};
        desc._extent = {32, 16, 1};
        desc._array_layers = 6;
        desc._cube_compatible = true;
        Check(ValidateTextureDesc(desc) != nullptr, "cube faces must be square");
        desc._extent._height = 32;
        desc._dimension = ETextureDimension::kCube;
        Check(ValidateTextureDesc(desc) != nullptr, "cube is a view constraint rather than physical dimension");
        desc._dimension = static_cast<ETextureDimension>(255);
        Check(ValidateTextureDesc(desc) != nullptr, "invalid resource dimension rejected");
        std::cout << "TEX-03 dimensional, layer and cube constraints validated\n";
    }

    void CheckFormatUsageAndMsaa()
    {
        const auto caps = FullCapabilities();
        const std::array formats = {EPixelFormat::kRGBA8Unorm, EPixelFormat::kRGBA8UnormSrgb, EPixelFormat::kR32Uint,
                                    EPixelFormat::kD16Unorm, EPixelFormat::kD24UnormS8Uint, EPixelFormat::kD32Float,
                                    EPixelFormat::kD32FloatS8Uint, EPixelFormat::kBC1Unorm, EPixelFormat::kBC7UnormSrgb};
        for (const auto format : formats)
        {
            const auto &info = GetFormatInfo(format);
            const bool depth = HasAnyFlags(info._aspects, EFormatAspect::kDepth);
            TextureDesc desc;
            desc._format = format;
            desc._extent = {32, 32, 1};
            Check(ValidateTextureDesc(desc, caps) == nullptr, "typed sampled formats structurally valid");
            desc._usage |= ETextureUsage::kStorage;
            Check((ValidateTextureDesc(desc, caps) == nullptr) == (!depth && !info._is_srgb && !info._is_compressed), "strict storage format support");
            desc._usage = ETextureUsage::kSampled | ETextureUsage::kColorAttachment;
            Check((ValidateTextureDesc(desc, caps) == nullptr) == (!depth && !info._is_compressed), "sampled color attachment format support");
            desc._usage = ETextureUsage::kSampled | ETextureUsage::kDepthStencilAttachment;
            Check((ValidateTextureDesc(desc, caps) == nullptr) == depth, "sampled depth attachment format support");
            desc._usage = ETextureUsage::kSampled;
            desc._allow_view_reinterpretation = true;
            Check((ValidateTextureDesc(desc, caps) == nullptr) == (!depth && info._srgb_pair != EPixelFormat::kUnknown), "only explicit sRGB pairs mutable");
        }
        TextureDesc desc;
        desc._format = EPixelFormat::kR32Uint;
        auto load_caps = caps;
        load_caps._sampled = false;
        Check(ValidateTextureDesc(desc, load_caps) == nullptr, "integer SRV shader loads do not require filtering");
        load_caps._shader_load = false;
        Check(ValidateTextureDesc(desc, load_caps) != nullptr, "sampled usage requires sampling or shader loads");
        for (const auto samples : {0u, 1u, 2u, 3u, 4u, 8u, 16u, 32u, 64u, 0xffffffffu})
        {
            desc = {};
            desc._extent = {32, 32, 1};
            desc._sample_count = samples;
            Check((ValidateTextureDesc(desc, caps) == nullptr) == (samples == 1 || samples == 2 || samples == 4 || samples == 8), "device MSAA mask");
            desc._mip_levels = 2;
            Check((ValidateTextureDesc(desc, caps) == nullptr) == (samples == 1), "MSAA cannot have mip chains");
            desc._mip_levels = 1;
            desc._usage |= ETextureUsage::kStorage;
            Check((ValidateTextureDesc(desc, caps) == nullptr) == (samples == 1), "MSAA storage rejected");
        }
        for (const auto format : {EPixelFormat::kUnknown, EPixelFormat::kCount, static_cast<EPixelFormat>(65535)})
        {
            desc = {};
            desc._format = format;
            Check(ValidateTextureDesc(desc) != nullptr, "invalid pixel formats reject before native allocation");
        }
        for (const auto usage : {ETextureUsage::kNone, static_cast<ETextureUsage>(64), static_cast<ETextureUsage>(65535)})
        {
            desc = {};
            desc._usage = usage;
            Check(ValidateTextureDesc(desc) != nullptr, "empty and unknown usage bits rejected");
        }
        std::cout << "TEX-04/05/06 format, usage, mutable-view and MSAA validation passed\n";
    }

    void CheckCapabilitiesAndIdentity()
    {
        const auto full_caps = FullCapabilities();
        for (std::uint32_t field = 0; field < 12; ++field)
        {
            auto caps = full_caps;
            TextureDesc desc;
            if (field == 0) caps._texture_1d = false, desc._dimension = ETextureDimension::k1D;
            else if (field == 1) caps._texture_2d = false;
            else if (field == 2) caps._texture_3d = false, desc._dimension = ETextureDimension::k3D;
            else if (field == 3) caps._texture_cube = false, desc._cube_compatible = true, desc._array_layers = 6;
            else if (field == 4) caps._sampled = caps._shader_load = false;
            else if (field == 5) caps._storage_write = false, desc._usage = ETextureUsage::kStorage;
            else if (field == 6) caps._color_attachment = false, desc._usage = ETextureUsage::kColorAttachment;
            else if (field == 7) caps._depth_attachment = false, desc._format = EPixelFormat::kD32Float, desc._usage = ETextureUsage::kDepthStencilAttachment;
            else if (field == 8) caps._copy_src = false, desc._usage = ETextureUsage::kCopySource;
            else if (field == 9) caps._copy_dst = false, desc._usage = ETextureUsage::kCopyDestination;
            else if (field == 10) caps._msaa_sample_counts = 0;
            else caps = {};
            Check(ValidateTextureDesc(desc, caps) != nullptr, "missing exact device capability rejects creation");
        }
        struct ConstantHash
        {
            std::size_t operator()(const TextureDesc &) const noexcept { return 0; }
        };
        std::unordered_map<TextureDesc, std::uint32_t, ConstantHash, TextureDescEqual> pool;
        for (std::uint32_t index = 1; index <= 64; ++index)
        {
            TextureDesc desc;
            desc._extent = {index, 7, 1};
            pool.emplace(NormalizeTextureDesc(desc), index);
        }
        Check(pool.size() == 64, "forced hash collision keeps distinct physical resources");
        for (std::uint32_t index = 1; index <= 64; ++index)
        {
            TextureDesc desc;
            desc._extent = {index, 7, 1};
            Check(pool.at(desc) == index, "collision lookup compares full physical descriptor");
            Check(CanonicalTextureEqual(desc, NormalizeTextureDesc(desc)), "normalization is idempotent");
        }
        const TextureDesc baseline;
        for (std::uint32_t field = 0; field < 11; ++field)
        {
            auto desc = baseline;
            if (field == 0) desc._dimension = ETextureDimension::k1D;
            else if (field == 1) desc._format = EPixelFormat::kR32Uint;
            else if (field == 2) desc._extent._width = 2;
            else if (field == 3) desc._extent._height = 2;
            else if (field == 4) desc._extent._depth = 2;
            else if (field == 5) desc._array_layers = 2;
            else if (field == 6) desc._mip_levels = 2;
            else if (field == 7) desc._sample_count = 2;
            else if (field == 8) desc._usage |= ETextureUsage::kCopyDestination;
            else if (field == 9) desc._cube_compatible = true;
            else desc._allow_view_reinterpretation = true;
            Check(!CanonicalTextureEqual(desc, baseline), "each physical field participates in equality");
            Check(CanonicalTextureHash(desc) != CanonicalTextureHash(baseline), "each physical field participates in hash");
        }
        std::cout << "TEX-10 canonical key forced collisions and complete device capability gating validated\n";
    }

    void CheckLimitsAndIncompatibleShapes()
    {
        const auto caps = FullCapabilities();
        for (std::uint32_t field = 0; field < 4; ++field)
        {
            TextureLimits limits;
            if (field == 0) limits._max_1d = 0;
            else if (field == 1) limits._max_2d = 0;
            else if (field == 2) limits._max_3d = 0;
            else limits._max_array_layers = 0;
            Check(ValidateTextureDesc(TextureDesc{}, caps, limits) != nullptr, "invalid device limits rejected");
        }
        for (std::uint32_t field = 0; field < 9; ++field)
        {
            TextureDesc desc;
            desc._extent = {32, 32, 1};
            if (field == 0) desc._extent._depth = 2;
            else if (field == 1) desc._dimension = ETextureDimension::k1D, desc._extent._height = 1, desc._sample_count = 2;
            else if (field == 2) desc._dimension = ETextureDimension::k3D, desc._sample_count = 2;
            else if (field == 3) desc._cube_compatible = true, desc._array_layers = 6, desc._sample_count = 2;
            else if (field == 4) desc._format = EPixelFormat::kBC1Unorm, desc._sample_count = 2;
            else if (field == 5) desc._format = EPixelFormat::kD32Float, desc._dimension = ETextureDimension::k3D;
            else if (field == 6) desc._format = EPixelFormat::kBC1Unorm, desc._dimension = ETextureDimension::k3D;
            else if (field == 7) desc._format = EPixelFormat::kBC1Unorm, desc._dimension = ETextureDimension::k1D, desc._extent._height = 1;
            else desc._usage = ETextureUsage::kColorAttachment | ETextureUsage::kDepthStencilAttachment;
            Check(ValidateTextureDesc(desc, caps) != nullptr, "incompatible dimension/format/MSAA combinations reject");
        }
        TextureLimits limits;
        limits._max_1d = 32;
        limits._max_2d = 16;
        limits._max_3d = 8;
        limits._max_array_layers = 3;
        for (const auto dimension : {ETextureDimension::k1D, ETextureDimension::k2D, ETextureDimension::k3D})
        {
            TextureDesc desc;
            desc._dimension = dimension;
            const auto maximum = dimension == ETextureDimension::k1D ? 32u : dimension == ETextureDimension::k2D ? 16u : 8u;
            desc._extent._width = maximum;
            Check(ValidateTextureDesc(desc, caps, limits) == nullptr, "explicit backend extent limits respected at boundary");
            ++desc._extent._width;
            Check(ValidateTextureDesc(desc, caps, limits) != nullptr, "explicit backend extent limits reject boundary plus one");
        }
        TextureDesc desc;
        desc._array_layers = 4;
        Check(ValidateTextureDesc(desc, caps, limits) != nullptr, "explicit backend layer limit respected");
    }
}

int main()
{
    CheckExtentsAndMips();
    CheckDimensionsAndArrays();
    CheckFormatUsageAndMsaa();
    CheckCapabilitiesAndIdentity();
    CheckLimitsAndIncompatibleShapes();
    std::cout << "RhiTextureTypesSmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures == 0 ? 0 : 1;
}
