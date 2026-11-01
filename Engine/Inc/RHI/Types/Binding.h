#pragma once

#include "ResourceView.h"
#include "Sampler.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <tuple>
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
    inline const char *ValidateBindingLayout(const BindingLayoutDesc &desc)
    {
        for (std::size_t index = 0; index < desc._bindings.size(); ++index)
        {
            const auto &binding = desc._bindings[index];
            if (binding._type > EBindingType::kAccelerationStructure) return "Invalid binding type";
            if (!ValidBindingStages(binding._stages)) return "Invalid binding stage visibility";
            if (static_cast<std::uint8_t>(binding._flags) > 3) return "Invalid binding flags";
            if (binding._count == 0 || std::uint64_t(binding._binding) + binding._count > (std::uint64_t(1) << 32))
                return "Invalid binding count or register range overflow";
            if (HasBindingFlag(binding._flags, EBindingFlags::kStaticSampler) &&
                (binding._type != EBindingType::kSampler || binding._flags != EBindingFlags::kStaticSampler || binding._count != 1))
                return "Static sampler must be a single sampler binding";
            if (HasBindingFlag(binding._flags, EBindingFlags::kBindless) && binding._type == EBindingType::kConstantBuffer)
                return "Bindless constant buffers are unsupported";
            for (std::size_t previous = 0; previous < index; ++previous)
            {
                const auto &other = desc._bindings[previous];
                if (binding._set == other._set && BindingRegisterNamespace(binding._type) == BindingRegisterNamespace(other._type) &&
                    (binding._stages & other._stages) != EShaderStage::kNone &&
                    std::uint64_t(binding._binding) < std::uint64_t(other._binding) + other._count &&
                    std::uint64_t(other._binding) < std::uint64_t(binding._binding) + binding._count) return "Overlapping shader binding registers";
            }
        }
        for (std::size_t index = 0; index < desc._push_constants.size(); ++index)
        {
            const auto &range = desc._push_constants[index];
            if (!ValidBindingStages(range._stages) || range._size == 0 || range._size % 4 != 0 || range._offset % 4 != 0 ||
                std::uint64_t(range._offset) + range._size > std::numeric_limits<std::uint32_t>::max()) return "Invalid push constant range";
            for (const auto &binding : desc._bindings)
                if (binding._type == EBindingType::kConstantBuffer && binding._set == range._set &&
                    range._binding >= binding._binding && std::uint64_t(range._binding) < std::uint64_t(binding._binding) + binding._count &&
                    (binding._stages & range._stages) != EShaderStage::kNone) return "Push constants overlap a constant buffer register";
            for (std::size_t previous = 0; previous < index; ++previous)
            {
                const auto &other = desc._push_constants[previous];
                if (range._set == other._set && range._binding == other._binding && (range._stages & other._stages) != EShaderStage::kNone &&
                    range._offset < std::uint64_t(other._offset) + other._size && other._offset < std::uint64_t(range._offset) + range._size)
                    return "Overlapping push constant ranges";
            }
        }
        return nullptr;
    }
    inline BindingLayoutDesc NormalizeBindingLayout(BindingLayoutDesc desc)
    {
        std::sort(desc._bindings.begin(), desc._bindings.end(), [](const auto &left, const auto &right)
        {
            return std::tie(left._set, left._type, left._binding, left._count, left._flags, left._stages) <
                   std::tie(right._set, right._type, right._binding, right._count, right._flags, right._stages);
        });
        std::sort(desc._push_constants.begin(), desc._push_constants.end(), [](const auto &left, const auto &right)
        {
            return std::tie(left._set, left._binding, left._offset, left._size, left._stages) <
                   std::tie(right._set, right._binding, right._offset, right._size, right._stages);
        });
        return desc;
    }
    inline bool CanonicalBindingLayoutEqual(const BindingLayoutDesc &left, const BindingLayoutDesc &right)
    {
        const auto normalized_left = NormalizeBindingLayout(left), normalized_right = NormalizeBindingLayout(right);
        return normalized_left._bindings == normalized_right._bindings && normalized_left._push_constants == normalized_right._push_constants;
    }
    inline std::uint64_t CanonicalBindingLayoutHash(const BindingLayoutDesc &desc)
    {
        std::uint64_t hash = 14695981039346656037ull;
        const auto append = [&](std::uint64_t value)
        {
            for (unsigned byte = 0; byte < 8; ++byte) { hash ^= (value >> (byte * 8)) & 255; hash *= 1099511628211ull; }
        };
        const auto normalized = NormalizeBindingLayout(desc);
        append(1); // Schema version; no pointers, native descriptors or object padding enter layout identity.
        append(normalized._bindings.size());
        for (const auto &binding : normalized._bindings)
        {
            append(binding._set); append(binding._binding); append(static_cast<unsigned>(binding._type));
            append(static_cast<unsigned>(binding._stages)); append(binding._count); append(static_cast<unsigned>(binding._flags));
        }
        append(normalized._push_constants.size());
        for (const auto &range : normalized._push_constants)
        {
            append(range._set); append(range._binding); append(range._offset); append(range._size); append(static_cast<unsigned>(range._stages));
        }
        return hash;
    }
    // A declared layout may expose unused entries, but must cover every reflected register, type, array and visible stage.
    inline const char *ValidateBindingLayout(const BindingLayoutDesc &declared, const BindingLayoutDesc &reflection)
    {
        if (const auto *error = ValidateBindingLayout(declared)) return error;
        if (const auto *error = ValidateBindingLayout(reflection)) return error;
        for (const auto &required : reflection._bindings)
        {
            EShaderStage covered = EShaderStage::kNone;
            for (const auto &binding : declared._bindings)
                if (binding._set == required._set && binding._binding == required._binding && binding._type == required._type &&
                    binding._count == required._count && binding._flags == required._flags) covered = covered | binding._stages;
            if (!HasBindingStages(covered, required._stages)) return "Layout does not match reflected binding type, count or visibility";
        }
        for (const auto &required : reflection._push_constants)
        {
            EShaderStage covered = EShaderStage::kNone;
            for (const auto &range : declared._push_constants)
                if (range._set == required._set && range._binding == required._binding && range._offset <= required._offset &&
                    std::uint64_t(range._offset) + range._size >= std::uint64_t(required._offset) + required._size) covered = covered | range._stages;
            if (!HasBindingStages(covered, required._stages)) return "Layout does not cover reflected push constants";
        }
        return nullptr;
    }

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
    inline const char *ValidateBindingSet(const BindingLayoutDesc &layout, const BindingSetDesc &set)
    {
        if (const auto *error = ValidateBindingLayout(layout)) return error;
        for (std::size_t index = 0; index < set._bindings.size(); ++index)
        {
            const auto &value = set._bindings[index];
            const BindingDesc *declaration = nullptr;
            for (const auto &binding : layout._bindings)
                if (binding._set == value._set && binding._binding == value._binding && binding._type == value._type) { declaration = &binding; break; }
            if (!declaration) return "Binding set entry is absent from layout or has wrong type";
            if (HasBindingFlag(declaration->_flags, EBindingFlags::kStaticSampler)) return "Static samplers cannot be updated";
            if (value._array_element >= declaration->_count) return "Binding array element is out of range";
            if (HasBindingFlag(declaration->_flags, EBindingFlags::kBindless) && value._type != EBindingType::kSampler)
            {
                if (!value._bindless.IsValid() || value._bindless._type != value._type || value._view.IsValid() || value._sampler.IsValid())
                    return "Bindless binding requires exactly one typed publication handle";
            }
            else if (value._type == EBindingType::kSampler)
            {
                if (!value._sampler.IsValid() || value._view.IsValid() || value._bindless.IsValid()) return "Sampler binding requires exactly one sampler handle";
            }
            else if (!value._view.IsValid() || value._sampler.IsValid() || value._bindless.IsValid()) return "Resource binding requires exactly one view handle";
            for (std::size_t previous = 0; previous < index; ++previous)
            {
                const auto &other = set._bindings[previous];
                if (value._set == other._set && value._binding == other._binding && value._array_element == other._array_element &&
                    BindingRegisterNamespace(value._type) == BindingRegisterNamespace(other._type)) return "Duplicate binding set entry";
            }
        }
        for (const auto &binding : layout._bindings)
        {
            if (HasBindingFlag(binding._flags, EBindingFlags::kStaticSampler)) continue;
            std::uint64_t found = 0;
            for (const auto &value : set._bindings)
                if (value._set == binding._set && value._binding == binding._binding && value._type == binding._type) ++found;
            // A bindless value represents one immutable publication inside the existing shared table, not a copied array of all slots.
            const auto required = HasBindingFlag(binding._flags, EBindingFlags::kBindless) ? 1u : binding._count;
            if (found != required) return "Binding set is missing a required binding or array element";
        }
        return nullptr;
    }
}
