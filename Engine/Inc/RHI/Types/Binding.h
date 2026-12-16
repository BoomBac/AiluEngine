#pragma once

#include "Framework/Platform/Api.h"
#include "ResourceView.h"
#include "Sampler.h"
#include <cstdint>
#include <limits>
#include <vector>

namespace Ailu::RHI
{
    enum class EShaderStage : std::uint32_t
    {
        kNone = 0, kVertex = 1u << 0, kPixel = 1u << 1, kCompute = 1u << 2, kGeometry = 1u << 3,
        kHull = 1u << 4, kDomain = 1u << 5, kMesh = 1u << 6, kAmplification = 1u << 7,
        kRayGen = 1u << 8, kHit = 1u << 9, kMiss = 1u << 10, kCallable = 1u << 11, kAll = (1u << 12) - 1
    };
    constexpr EShaderStage operator|(EShaderStage left, EShaderStage right)
    { return static_cast<EShaderStage>(static_cast<std::uint32_t>(left) | static_cast<std::uint32_t>(right)); }
    constexpr EShaderStage operator&(EShaderStage left, EShaderStage right)
    { return static_cast<EShaderStage>(static_cast<std::uint32_t>(left) & static_cast<std::uint32_t>(right)); }
    constexpr bool HasBindingStages(EShaderStage stages, EShaderStage required) { return (stages & required) == required; }

    enum class EBindingType : std::uint8_t
    {
        kConstantBuffer, kSampledTexture, kStorageTexture, kReadOnlyBuffer, kStorageBuffer, kSampler, kAccelerationStructure
    };
    enum class EBindingFlags : std::uint8_t { kNone = 0, kBindless = 1, kStaticSampler = 2 };
    constexpr EBindingFlags operator|(EBindingFlags left, EBindingFlags right)
    { return static_cast<EBindingFlags>(static_cast<std::uint8_t>(left) | static_cast<std::uint8_t>(right)); }
    constexpr bool HasBindingFlag(EBindingFlags flags, EBindingFlags flag)
    { return (static_cast<std::uint8_t>(flags) & static_cast<std::uint8_t>(flag)) != 0; }

    // Logical shader register namespaces. Native root parameter numbers belong to the backend mapping, never this key.
    constexpr std::uint32_t BindingRegisterNamespace(EBindingType type)
    {
        switch (type)
        {
        case EBindingType::kConstantBuffer: return 0;
        case EBindingType::kStorageTexture: case EBindingType::kStorageBuffer: return 2;
        case EBindingType::kSampler: return 3;
        default: return 1;
        }
    }
    struct BindingDesc
    {
        std::uint32_t _set = 0, _binding = 0;
        EBindingType _type = EBindingType::kSampledTexture;
        EShaderStage _stages = EShaderStage::kAll;
        std::uint32_t _count = 1;
        EBindingFlags _flags = EBindingFlags::kNone;
        bool operator==(const BindingDesc &) const = default;
    };
    struct PushConstantRange
    {
        std::uint32_t _set = 0, _binding = 0, _offset = 0, _size = 0;
        EShaderStage _stages = EShaderStage::kAll;
        bool operator==(const PushConstantRange &) const = default;
    };
    struct BindingLayoutDesc
    {
        std::vector<BindingDesc> _bindings;
        std::vector<PushConstantRange> _push_constants;
    };
    constexpr bool ValidBindingStages(EShaderStage stages)
    {
        return stages != EShaderStage::kNone &&
               (static_cast<std::uint32_t>(stages) & ~static_cast<std::uint32_t>(EShaderStage::kAll)) == 0;
    }
    AILU_API const char *ValidateBindingLayout(const BindingLayoutDesc &desc);
    AILU_API BindingLayoutDesc NormalizeBindingLayout(BindingLayoutDesc desc);
    AILU_API bool CanonicalBindingLayoutEqual(const BindingLayoutDesc &left, const BindingLayoutDesc &right);
    AILU_API std::uint64_t CanonicalBindingLayoutHash(const BindingLayoutDesc &desc);
    // A declared layout may expose unused entries, but must cover every reflected register, type, array and visible stage.
    AILU_API const char *ValidateBindingLayout(const BindingLayoutDesc &declared, const BindingLayoutDesc &reflection);

    // Borrowed immutable publication identity. Existing descriptor recording owners and queue fences own its lifetime.
    struct BindlessTableHandle
    {
        std::uint64_t _owner = 0;
        std::uint32_t _index = std::numeric_limits<std::uint32_t>::max();
        std::uint64_t _generation = 0;
        EBindingType _type = EBindingType::kSampledTexture;
        constexpr bool IsValid() const { return _owner != 0 && _generation != 0 && _index != std::numeric_limits<std::uint32_t>::max(); }
        constexpr bool operator==(const BindlessTableHandle &) const = default;
    };
    struct BindingValue
    {
        std::uint32_t _set = 0, _binding = 0, _array_element = 0;
        EBindingType _type = EBindingType::kSampledTexture;
        ViewHandle _view;
        SamplerHandle _sampler;
        BindlessTableHandle _bindless;
    };
    // Caller-owned immutable snapshot during recording. Native commands capture exact resources/descriptors, not this vector.
    struct BindingSetDesc { std::vector<BindingValue> _bindings; };
    AILU_API const char *ValidateBindingSet(const BindingLayoutDesc &layout, const BindingSetDesc &set);
}
