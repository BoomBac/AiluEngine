#include "RHI/Types/Sampler.h"
#include <iostream>
#include <unordered_map>
#include <unordered_set>

#if defined(__dxgiformat_h__) || defined(__d3d12_h__) || defined(_WINDOWS_)
#error Public RHI sampler headers must not import Windows graphics headers.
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

    void CheckFilterAndIdentity()
    {
        std::unordered_set<SamplerDesc, SamplerDescHash, SamplerDescEqual> samplers;
        for (const auto min_filter : {EFilter::kPoint, EFilter::kLinear})
            for (const auto mag_filter : {EFilter::kPoint, EFilter::kLinear})
                for (const auto mip_filter : {EMipmapFilter::kPoint, EMipmapFilter::kLinear})
                {
                    SamplerDesc desc;
                    desc._min_filter = min_filter;
                    desc._mag_filter = mag_filter;
                    desc._mip_filter = mip_filter;
                    Check(ValidateSamplerDesc(desc) == nullptr, "all independent min/mag/mip combinations are valid");
                    samplers.insert(desc);
                    Check(samplers.contains(desc), "canonical sampler hash lookup");
                }
        Check(samplers.size() == 8, "independent filters preserve eight distinct identities");
        for (const auto anisotropy : {1u, 4u, 16u})
        {
            SamplerDesc desc;
            desc._max_anisotropy = anisotropy;
            Check(ValidateSamplerDesc(desc) == nullptr, "anisotropy 1/4/16 accepted");
            SamplerCapabilities caps;
            caps._max_anisotropy = 4;
            Check((ValidateSamplerDesc(desc, caps) == nullptr) == (anisotropy <= 4), "device anisotropy limit is explicit");
        }
        SamplerDesc desc;
        desc._max_anisotropy = 4;
        desc._mip_filter = EMipmapFilter::kPoint;
        Check(ValidateSamplerDesc(desc) != nullptr, "anisotropy with point mip filter rejected");
        desc = {};
        desc._mip_filter = EMipmapFilter::kNone;
        Check(ValidateSamplerDesc(desc) != nullptr, "mip none is explicitly unsupported");
        for (const auto anisotropy : {0u, 17u, 0xffffffffu})
        {
            desc = {};
            desc._max_anisotropy = anisotropy;
            Check(ValidateSamplerDesc(desc) != nullptr, "out-of-range anisotropy rejected without clamping");
        }
        std::cout << "SMP-01/02 independent filters and anisotropy validated\n";
    }

    void CheckComparisonAndCapabilities()
    {
        std::unordered_set<SamplerDesc, SamplerDescHash, SamplerDescEqual> samplers;
        for (std::uint8_t ordinal = 0; ordinal < 8; ++ordinal)
        {
            SamplerDesc desc;
            desc._compare_enabled = true;
            desc._compare_func = static_cast<ECompareFunc>(ordinal);
            Check(ValidateSamplerDesc(desc) == nullptr, "comparison function accepted");
            samplers.insert(desc);
        }
        Check(samplers.size() == 8, "comparison functions have distinct identities");
        SamplerDesc desc;
        desc._compare_func = ECompareFunc::kGreater;
        Check(CanonicalSamplerEqual(desc, SamplerDesc{}), "disabled comparison canonicalizes to Always");
        Check(CanonicalSamplerHash(desc) == CanonicalSamplerHash(SamplerDesc{}), "disabled comparison hash matches equality");
        for (const auto reduction : {ESamplerReduction::kMinimum, ESamplerReduction::kMaximum})
        {
            desc = {};
            desc._reduction_mode = reduction;
            Check(ValidateSamplerDesc(desc) != nullptr, "unsupported minimum/maximum capability rejected");
            SamplerCapabilities caps;
            caps._min_max_filtering = true;
            Check(ValidateSamplerDesc(desc, caps) == nullptr, "minimum/maximum accepted with capability");
            desc._compare_enabled = true;
            Check(ValidateSamplerDesc(desc, caps) != nullptr, "comparison plus reduction rejected even with capability");
        }
        for (const auto address : {EAddressMode::kRepeat, EAddressMode::kMirror, EAddressMode::kClamp, EAddressMode::kBorder, EAddressMode::kMirrorOnce})
        {
            desc = {};
            desc._address_u = desc._address_v = desc._address_w = address;
            Check(ValidateSamplerDesc(desc) == nullptr, "all five address modes accepted by default capability");
            SamplerCapabilities caps;
            caps._mirror_once = false;
            Check((ValidateSamplerDesc(desc, caps) == nullptr) == (address != EAddressMode::kMirrorOnce), "MirrorOnce capability gated");
        }
        desc = {};
        desc._address_u = EAddressMode::kBorder;
        SamplerCapabilities static_caps;
        static_caps._arbitrary_border_color = false;
        for (const auto color : {std::array<float, 4>{0, 0, 0, 0}, std::array<float, 4>{0, 0, 0, 1}, std::array<float, 4>{1, 1, 1, 1}})
        {
            desc._border_color = color;
            Check(ValidateSamplerDesc(desc, static_caps) == nullptr, "three fixed static sampler border colors accepted");
        }
        desc._border_color = {0.25f, 0.5f, 0.75f, 1.0f};
        Check(ValidateSamplerDesc(desc) == nullptr, "arbitrary finite border color accepted dynamically");
        Check(ValidateSamplerDesc(desc, static_caps) != nullptr, "arbitrary static border color rejected explicitly");
        desc._address_u = EAddressMode::kRepeat;
        Check(ValidateSamplerDesc(desc, static_caps) == nullptr, "unused border does not require arbitrary border capability");
        Check(CanonicalSamplerEqual(desc, SamplerDesc{}), "unused border does not allocate another state");
        std::cout << "SMP-03/04 comparison, reduction, addressing and border capabilities validated\n";
    }

    void CheckInvalidAndNormalization()
    {
        const auto rejects = [](const SamplerDesc &desc) { Check(ValidateSamplerDesc(desc) != nullptr, "invalid original input rejected"); };
        SamplerDesc desc;
        desc._mip_lod_bias = -16.0f;
        Check(ValidateSamplerDesc(desc) == nullptr, "minimum bias accepted");
        desc._mip_lod_bias = 15.99f;
        Check(ValidateSamplerDesc(desc) == nullptr, "maximum bias accepted");
        desc._mip_lod_bias = 16.0f;
        rejects(desc);
        desc._mip_lod_bias = -16.01f;
        rejects(desc);
        desc = {};
        desc._min_lod = 2;
        desc._max_lod = 1;
        rejects(desc);
        desc._max_lod = 2;
        Check(ValidateSamplerDesc(desc) == nullptr, "single LOD interval accepted");
        for (std::size_t field = 0; field < 5; ++field)
        {
            SamplerCapabilities caps;
            if (field == 0) caps._max_anisotropy = 0;
            else if (field == 1) caps._max_anisotropy = 17;
            else if (field == 2) caps._mip_lod_bias_min = std::numeric_limits<float>::quiet_NaN();
            else if (field == 3) caps._mip_lod_bias_max = std::numeric_limits<float>::infinity();
            else caps._mip_lod_bias_min = caps._mip_lod_bias_max + 1.0f;
            Check(ValidateSamplerDesc(SamplerDesc{}, caps) != nullptr, "invalid capabilities rejected");
        }
        for (const float invalid : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                                    -std::numeric_limits<float>::infinity()})
        {
            for (std::size_t field = 0; field < 7; ++field)
            {
                desc = {};
                if (field == 0) desc._mip_lod_bias = invalid;
                else if (field == 1) desc._min_lod = invalid;
                else if (field == 2) desc._max_lod = invalid;
                else desc._border_color[field - 3] = invalid;
                rejects(desc);
            }
        }
        for (std::size_t field = 0; field < 8; ++field)
        {
            desc = {};
            if (field == 0) desc._min_filter = static_cast<EFilter>(255);
            else if (field == 1) desc._mag_filter = static_cast<EFilter>(255);
            else if (field == 2) desc._mip_filter = static_cast<EMipmapFilter>(255);
            else if (field == 3) desc._address_u = static_cast<EAddressMode>(255);
            else if (field == 4) desc._address_v = static_cast<EAddressMode>(255);
            else if (field == 5) desc._address_w = static_cast<EAddressMode>(255);
            else if (field == 6) desc._compare_func = static_cast<ECompareFunc>(255);
            else desc._reduction_mode = static_cast<ESamplerReduction>(255);
            rejects(desc);
        }
        desc = {};
        desc._mip_lod_bias = desc._min_lod = -0.0f;
        desc._border_color = {-0.0f, -0.0f, -0.0f, -0.0f};
        const auto normalized = NormalizeSamplerDesc(desc);
        Check(!std::signbit(normalized._mip_lod_bias) && !std::signbit(normalized._min_lod), "LOD negative zero becomes positive zero");
        Check(!std::signbit(normalized._border_color[0]), "border negative zero becomes positive zero");
        Check(CanonicalSamplerEqual(desc, SamplerDesc{}) && CanonicalSamplerHash(desc) == CanonicalSamplerHash(SamplerDesc{}),
              "negative zero preserves equal/hash equivalence");
        Check(CanonicalSamplerEqual(normalized, NormalizeSamplerDesc(normalized)), "normalization is idempotent");
        std::cout << "SMP-05 finite LOD/border, invalid enums and normalization validated\n";
    }

    void CheckCollisionEquality()
    {
        struct ConstantHash
        {
            std::size_t operator()(const SamplerDesc &) const noexcept { return 0; }
        };
        std::unordered_map<SamplerDesc, std::uint32_t, ConstantHash, SamplerDescEqual> samplers;
        for (std::uint32_t index = 0; index < 64; ++index)
        {
            SamplerDesc desc;
            desc._mip_lod_bias = static_cast<float>(index) * 0.125f;
            samplers.emplace(NormalizeSamplerDesc(desc), index);
        }
        Check(samplers.size() == 64, "forced hash collisions retain all distinct sampler descriptions");
        for (std::uint32_t index = 0; index < 64; ++index)
        {
            SamplerDesc desc;
            desc._mip_lod_bias = static_cast<float>(index) * 0.125f;
            desc._compare_func = ECompareFunc::kLess;
            Check(samplers.at(desc) == index, "collision lookup compares complete canonical identity");
        }
        SamplerDesc border_a;
        border_a._address_w = EAddressMode::kBorder;
        auto border_b = border_a;
        border_b._border_color[3] = 1.0f;
        Check(!CanonicalSamplerEqual(border_a, border_b), "used border alpha is identity");
        SamplerDesc minimum;
        minimum._reduction_mode = ESamplerReduction::kMinimum;
        auto maximum = minimum;
        maximum._reduction_mode = ESamplerReduction::kMaximum;
        Check(!CanonicalSamplerEqual(minimum, maximum), "reduction mode is identity");
        const SamplerDesc baseline;
        for (std::size_t field = 0; field < 12; ++field)
        {
            auto changed = baseline;
            if (field == 0) changed._min_filter = EFilter::kPoint;
            else if (field == 1) changed._mag_filter = EFilter::kPoint;
            else if (field == 2) changed._mip_filter = EMipmapFilter::kPoint;
            else if (field == 3) changed._address_u = EAddressMode::kClamp;
            else if (field == 4) changed._address_v = EAddressMode::kClamp;
            else if (field == 5) changed._address_w = EAddressMode::kClamp;
            else if (field == 6) changed._max_anisotropy = 4;
            else if (field == 7) changed._compare_enabled = true;
            else if (field == 8) changed._reduction_mode = ESamplerReduction::kMinimum;
            else if (field == 9) changed._mip_lod_bias = 1.0f;
            else if (field == 10) changed._min_lod = 1.0f;
            else changed._max_lod = 4.0f;
            Check(!CanonicalSamplerEqual(baseline, changed), "each effective sampler field changes equality");
            Check(CanonicalSamplerHash(baseline) != CanonicalSamplerHash(changed), "each effective sampler field participates in hash");
        }
        for (std::size_t channel = 0; channel < 4; ++channel)
        {
            auto changed = border_a;
            changed._border_color[channel] = 1.0f;
            Check(!CanonicalSamplerEqual(border_a, changed), "each border channel participates in equality");
            Check(CanonicalSamplerHash(border_a) != CanonicalSamplerHash(changed), "each border channel participates in hash");
        }
        Check(!SamplerHandle{}.IsValid() && SamplerHandle{} == SamplerHandle{}, "default opaque handles are invalid");
        std::cout << "SMP-07 forced hash collisions and canonical equality validated\n";
    }
}

int main()
{
    static_assert(static_cast<std::uint8_t>(Ailu::RHI::ECompareFunc::kLess) == 0);
    static_assert(static_cast<std::uint8_t>(Ailu::RHI::ECompareFunc::kAlways) == 7);
    CheckFilterAndIdentity();
    CheckComparisonAndCapabilities();
    CheckInvalidAndNormalization();
    CheckCollisionEquality();
    std::cout << "RhiSamplerTypesSmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures == 0 ? 0 : 1;
}
