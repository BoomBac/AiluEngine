#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

namespace Ailu::RHI
{
    namespace DX12
    {
        class D3DDescriptorMgr;
        class D3DSamplerCache;
    }

    enum class EFilter : std::uint8_t
    {
        kPoint,
        kLinear
    };

    enum class EMipmapFilter : std::uint8_t
    {
        kNone,
        kPoint,
        kLinear
    };

    enum class EAddressMode : std::uint8_t
    {
        kRepeat,
        kMirror,
        kClamp,
        kBorder,
        kMirrorOnce
    };

    // Preserve the existing Render comparison values used by pipeline states and their persisted keys.
    enum class ECompareFunc : std::uint8_t
    {
        kLess = 0,
        kLessEqual,
        kGreater,
        kGreaterEqual,
        kEqual,
        kNotEqual,
        kNever,
        kAlways
    };

    enum class ESamplerReduction : std::uint8_t
    {
        kStandard,
        kMinimum,
        kMaximum
    };

    struct SamplerDesc
    {
        EFilter _min_filter = EFilter::kLinear;
        EFilter _mag_filter = EFilter::kLinear;
        EMipmapFilter _mip_filter = EMipmapFilter::kLinear;
        EAddressMode _address_u = EAddressMode::kRepeat;
        EAddressMode _address_v = EAddressMode::kRepeat;
        EAddressMode _address_w = EAddressMode::kRepeat;
        std::uint32_t _max_anisotropy = 1;
        bool _compare_enabled = false;
        ECompareFunc _compare_func = ECompareFunc::kAlways;
        ESamplerReduction _reduction_mode = ESamplerReduction::kStandard;
        float _mip_lod_bias = 0.0f;
        float _min_lod = 0.0f;
        float _max_lod = std::numeric_limits<float>::max();
        std::array<float, 4> _border_color{};
    };

    struct SamplerCapabilities
    {
        std::uint32_t _max_anisotropy = 16;
        bool _mirror_once = true;
        bool _min_max_filtering = false;
        bool _arbitrary_border_color = true;
        float _mip_lod_bias_min = -16.0f;
        float _mip_lod_bias_max = 15.99f;
    };

    inline bool UsesSamplerBorder(const SamplerDesc &desc) noexcept
    {
        return desc._address_u == EAddressMode::kBorder || desc._address_v == EAddressMode::kBorder || desc._address_w == EAddressMode::kBorder;
    }

    // Validate the original input before normalization: dormant fields must not hide invalid enums or NaNs.
    // Returns nullptr on success; all failures have a stable, explicit diagnostic. No request is silently clamped.
    inline const char *ValidateSamplerDesc(const SamplerDesc &desc, const SamplerCapabilities &caps = {}) noexcept
    {
        if (caps._max_anisotropy < 1 || caps._max_anisotropy > 16 || !std::isfinite(caps._mip_lod_bias_min) ||
            !std::isfinite(caps._mip_lod_bias_max) || caps._mip_lod_bias_min > caps._mip_lod_bias_max) return "Invalid sampler capabilities";
        if (static_cast<std::uint8_t>(desc._min_filter) > static_cast<std::uint8_t>(EFilter::kLinear) ||
            static_cast<std::uint8_t>(desc._mag_filter) > static_cast<std::uint8_t>(EFilter::kLinear)) return "Invalid sampler min/mag filter";
        if (static_cast<std::uint8_t>(desc._mip_filter) > static_cast<std::uint8_t>(EMipmapFilter::kLinear)) return "Invalid sampler mip filter";
        if (desc._mip_filter == EMipmapFilter::kNone) return "MipmapFilter::None is unsupported; use an explicit LOD interval";
        if (static_cast<std::uint8_t>(desc._address_u) > static_cast<std::uint8_t>(EAddressMode::kMirrorOnce) ||
            static_cast<std::uint8_t>(desc._address_v) > static_cast<std::uint8_t>(EAddressMode::kMirrorOnce) ||
            static_cast<std::uint8_t>(desc._address_w) > static_cast<std::uint8_t>(EAddressMode::kMirrorOnce)) return "Invalid sampler address mode";
        if (!caps._mirror_once && (desc._address_u == EAddressMode::kMirrorOnce || desc._address_v == EAddressMode::kMirrorOnce ||
                                  desc._address_w == EAddressMode::kMirrorOnce)) return "MirrorOnce sampler addressing is unsupported";
        if (static_cast<std::uint8_t>(desc._compare_func) > static_cast<std::uint8_t>(ECompareFunc::kAlways)) return "Invalid sampler comparison function";
        if (static_cast<std::uint8_t>(desc._reduction_mode) > static_cast<std::uint8_t>(ESamplerReduction::kMaximum)) return "Invalid sampler reduction mode";
        if (desc._compare_enabled && desc._reduction_mode != ESamplerReduction::kStandard) return "Comparison and minimum/maximum reduction cannot be combined";
        if (desc._reduction_mode != ESamplerReduction::kStandard && !caps._min_max_filtering) return "Minimum/maximum sampler filtering is unsupported";
        if (desc._max_anisotropy < 1 || desc._max_anisotropy > 16 || desc._max_anisotropy > caps._max_anisotropy)
            return "Sampler anisotropy exceeds the supported range";
        if (desc._max_anisotropy > 1 && (desc._min_filter != EFilter::kLinear || desc._mag_filter != EFilter::kLinear ||
                                        desc._mip_filter != EMipmapFilter::kLinear)) return "Anisotropy requires linear min/mag/mip filtering";
        if (!std::isfinite(desc._mip_lod_bias) || !std::isfinite(desc._min_lod) || !std::isfinite(desc._max_lod)) return "Sampler LOD values must be finite";
        if (desc._mip_lod_bias < caps._mip_lod_bias_min || desc._mip_lod_bias > caps._mip_lod_bias_max)
            return "Sampler mip LOD bias is outside the supported range";
        if (desc._min_lod > desc._max_lod) return "Sampler minimum LOD exceeds maximum LOD";
        for (const float channel : desc._border_color)
            if (!std::isfinite(channel)) return "Sampler border color must be finite";
        if (UsesSamplerBorder(desc) && !caps._arbitrary_border_color)
        {
            const auto &color = desc._border_color;
            const bool transparent_black = color == std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f};
            const bool opaque_black = color == std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f};
            const bool opaque_white = color == std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f};
            if (!transparent_black && !opaque_black && !opaque_white) return "Sampler border color is unsupported by this sampler kind";
        }
        return nullptr;
    }

    inline SamplerDesc NormalizeSamplerDesc(SamplerDesc desc) noexcept
    {
        const auto positive_zero = [](float value) { return value == 0.0f ? 0.0f : value; };
        desc._mip_lod_bias = positive_zero(desc._mip_lod_bias);
        desc._min_lod = positive_zero(desc._min_lod);
        desc._max_lod = positive_zero(desc._max_lod);
        if (!desc._compare_enabled) desc._compare_func = ECompareFunc::kAlways;
        if (!UsesSamplerBorder(desc)) desc._border_color = {};
        for (float &channel : desc._border_color) channel = positive_zero(channel);
        return desc;
    }

    inline bool CanonicalSamplerEqual(const SamplerDesc &left, const SamplerDesc &right) noexcept
    {
        const auto a = NormalizeSamplerDesc(left);
        const auto b = NormalizeSamplerDesc(right);
        return a._min_filter == b._min_filter && a._mag_filter == b._mag_filter && a._mip_filter == b._mip_filter &&
               a._address_u == b._address_u && a._address_v == b._address_v && a._address_w == b._address_w &&
               a._max_anisotropy == b._max_anisotropy && a._compare_enabled == b._compare_enabled && a._compare_func == b._compare_func &&
               a._reduction_mode == b._reduction_mode && a._mip_lod_bias == b._mip_lod_bias && a._min_lod == b._min_lod &&
               a._max_lod == b._max_lod && a._border_color == b._border_color;
    }

    inline std::size_t CanonicalSamplerHash(const SamplerDesc &input) noexcept
    {
        const auto desc = NormalizeSamplerDesc(input);
        std::uint64_t hash = 14695981039346656037ull;
        const auto combine = [&hash](std::uint32_t value)
        {
            for (std::uint32_t byte_index = 0; byte_index < 4; ++byte_index)
            {
                hash ^= (value >> (byte_index * 8)) & 255u;
                hash *= 1099511628211ull;
            }
        };
        const auto combine_float = [&combine](float value)
        {
            std::uint32_t bits;
            static_assert(sizeof(bits) == sizeof(value));
            std::memcpy(&bits, &value, sizeof(bits));
            combine(bits);
        };
        combine(static_cast<std::uint32_t>(desc._min_filter));
        combine(static_cast<std::uint32_t>(desc._mag_filter));
        combine(static_cast<std::uint32_t>(desc._mip_filter));
        combine(static_cast<std::uint32_t>(desc._address_u));
        combine(static_cast<std::uint32_t>(desc._address_v));
        combine(static_cast<std::uint32_t>(desc._address_w));
        combine(desc._max_anisotropy);
        combine(desc._compare_enabled ? 1u : 0u);
        combine(static_cast<std::uint32_t>(desc._compare_func));
        combine(static_cast<std::uint32_t>(desc._reduction_mode));
        combine_float(desc._mip_lod_bias);
        combine_float(desc._min_lod);
        combine_float(desc._max_lod);
        for (const float channel : desc._border_color) combine_float(channel);
        return static_cast<std::size_t>(hash);
    }

    struct SamplerDescHash
    {
        std::size_t operator()(const SamplerDesc &desc) const noexcept { return CanonicalSamplerHash(desc); }
    };

    struct SamplerDescEqual
    {
        bool operator()(const SamplerDesc &left, const SamplerDesc &right) const noexcept { return CanonicalSamplerEqual(left, right); }
    };

    // Cache-owned identity, valid only for the creating device/context lifetime. It is neither persisted nor freed by consumers.
    class SamplerHandle
    {
    public:
        constexpr SamplerHandle() noexcept = default;
        constexpr bool IsValid() const noexcept { return _owner != 0 && _index != std::numeric_limits<std::uint32_t>::max(); }
        constexpr bool operator==(const SamplerHandle &other) const noexcept { return _owner == other._owner && _index == other._index; }
        constexpr bool operator!=(const SamplerHandle &other) const noexcept { return !(*this == other); }

    private:
        friend class DX12::D3DDescriptorMgr;
        friend class DX12::D3DSamplerCache;
        constexpr SamplerHandle(std::uint64_t owner, std::uint32_t index) noexcept : _owner(owner), _index(index) {}
        std::uint64_t _owner = 0;
        std::uint32_t _index = std::numeric_limits<std::uint32_t>::max();
    };
}// namespace Ailu::RHI
