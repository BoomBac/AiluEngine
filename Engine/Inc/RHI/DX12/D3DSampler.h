#pragma once

#include "RHI/Types/Sampler.h"
#include <d3d12.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace Ailu::RHI::DX12
{
    inline SamplerCapabilities QueryD3D12SamplerCapabilities(ID3D12Device *device)
    {
        if (!device) throw std::invalid_argument("Sampler cache requires a device");
        SamplerCapabilities caps;
        const D3D_FEATURE_LEVEL requested_levels[]{D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        D3D12_FEATURE_DATA_FEATURE_LEVELS levels{static_cast<UINT>(std::size(requested_levels)), requested_levels, D3D_FEATURE_LEVEL_11_0};
        if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &levels, sizeof(levels))))
            throw std::runtime_error("Failed to query sampler feature level");
        // FL12_0 guarantees min/max filters. The optional FL11_1 subset is conservatively unsupported.
        // https://learn.microsoft.com/en-us/windows/win32/direct3d12/hardware-feature-levels
        caps._min_max_filtering = levels.MaxSupportedFeatureLevel >= D3D_FEATURE_LEVEL_12_0;
        return caps;
    }

    inline D3D12_TEXTURE_ADDRESS_MODE ToD3D12SamplerAddress(EAddressMode mode)
    {
        switch (mode)
        {
            case EAddressMode::kRepeat: return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            case EAddressMode::kMirror: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
            case EAddressMode::kClamp: return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            case EAddressMode::kBorder: return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
            case EAddressMode::kMirrorOnce: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE;
        }
        throw std::invalid_argument("Invalid sampler address mode");
    }

    inline D3D12_COMPARISON_FUNC ToD3D12SamplerComparison(ECompareFunc func)
    {
        switch (func)
        {
            case ECompareFunc::kLess: return D3D12_COMPARISON_FUNC_LESS;
            case ECompareFunc::kLessEqual: return D3D12_COMPARISON_FUNC_LESS_EQUAL;
            case ECompareFunc::kGreater: return D3D12_COMPARISON_FUNC_GREATER;
            case ECompareFunc::kGreaterEqual: return D3D12_COMPARISON_FUNC_GREATER_EQUAL;
            case ECompareFunc::kEqual: return D3D12_COMPARISON_FUNC_EQUAL;
            case ECompareFunc::kNotEqual: return D3D12_COMPARISON_FUNC_NOT_EQUAL;
            case ECompareFunc::kNever: return D3D12_COMPARISON_FUNC_NEVER;
            case ECompareFunc::kAlways: return D3D12_COMPARISON_FUNC_ALWAYS;
        }
        throw std::invalid_argument("Invalid sampler comparison function");
    }

    inline D3D12_SAMPLER_DESC ToD3D12Sampler(const SamplerDesc &input, const SamplerCapabilities &caps = {})
    {
        if (const char *error = ValidateSamplerDesc(input, caps)) throw std::invalid_argument(error);
        if (UsesSamplerBorder(input))
            for (const float channel : input._border_color)
                if (channel < 0.0f || channel > 1.0f) throw std::invalid_argument("DX12 sampler border color must be in [0,1]");
        const auto desc = NormalizeSamplerDesc(input);
        D3D12_FILTER_REDUCTION_TYPE reduction = D3D12_FILTER_REDUCTION_TYPE_STANDARD;
        if (desc._compare_enabled) reduction = D3D12_FILTER_REDUCTION_TYPE_COMPARISON;
        else if (desc._reduction_mode == ESamplerReduction::kMinimum) reduction = D3D12_FILTER_REDUCTION_TYPE_MINIMUM;
        else if (desc._reduction_mode == ESamplerReduction::kMaximum) reduction = D3D12_FILTER_REDUCTION_TYPE_MAXIMUM;
        const auto min_filter = desc._min_filter == EFilter::kPoint ? D3D12_FILTER_TYPE_POINT : D3D12_FILTER_TYPE_LINEAR;
        const auto mag_filter = desc._mag_filter == EFilter::kPoint ? D3D12_FILTER_TYPE_POINT : D3D12_FILTER_TYPE_LINEAR;
        const auto mip_filter = desc._mip_filter == EMipmapFilter::kPoint ? D3D12_FILTER_TYPE_POINT : D3D12_FILTER_TYPE_LINEAR;
        D3D12_SAMPLER_DESC native{};
        native.Filter = desc._max_anisotropy > 1 ? D3D12_ENCODE_ANISOTROPIC_FILTER(reduction) :
                                                D3D12_ENCODE_BASIC_FILTER(min_filter, mag_filter, mip_filter, reduction);
        native.AddressU = ToD3D12SamplerAddress(desc._address_u);
        native.AddressV = ToD3D12SamplerAddress(desc._address_v);
        native.AddressW = ToD3D12SamplerAddress(desc._address_w);
        native.MipLODBias = desc._mip_lod_bias;
        native.MaxAnisotropy = desc._max_anisotropy;
        native.ComparisonFunc = ToD3D12SamplerComparison(desc._compare_func);
        std::copy(desc._border_color.begin(), desc._border_color.end(), native.BorderColor);
        native.MinLOD = desc._min_lod;
        native.MaxLOD = desc._max_lod;
        return native;
    }

    inline D3D12_STATIC_SAMPLER_DESC ToD3D12StaticSampler(const SamplerDesc &desc, UINT shader_register, UINT register_space = 0,
                                                       D3D12_SHADER_VISIBILITY visibility = D3D12_SHADER_VISIBILITY_ALL,
                                                       SamplerCapabilities caps = {})
    {
        caps._arbitrary_border_color = false;
        const auto dynamic = ToD3D12Sampler(desc, caps);
        D3D12_STATIC_SAMPLER_DESC native{};
        native.Filter = dynamic.Filter;
        native.AddressU = dynamic.AddressU;
        native.AddressV = dynamic.AddressV;
        native.AddressW = dynamic.AddressW;
        native.MipLODBias = dynamic.MipLODBias;
        native.MaxAnisotropy = dynamic.MaxAnisotropy;
        native.ComparisonFunc = dynamic.ComparisonFunc;
        native.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
        if (dynamic.BorderColor[3] == 1.0f)
            native.BorderColor = dynamic.BorderColor[0] == 1.0f ? D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE : D3D12_STATIC_BORDER_COLOR_OPAQUE_BLACK;
        native.MinLOD = dynamic.MinLOD;
        native.MaxLOD = dynamic.MaxLOD;
        native.ShaderRegister = shader_register;
        native.RegisterSpace = register_space;
        native.ShaderVisibility = visibility;
        return native;
    }

    // Dedicated immutable sampler heap, owned by D3DDescriptorMgr. Consumers neither release nor evict entries.
    // The owner must wait for GPU idle before destruction, just as for the existing descriptor-manager heap.
    class D3DSamplerCache
    {
    public:
        static constexpr std::uint32_t kSamplerCapacity = 2048;
        using SamplerHashFunction = std::size_t (*)(const SamplerDesc &);

        explicit D3DSamplerCache(ID3D12Device *device, SamplerHashFunction hash_function = CanonicalSamplerHash)
            : _device(device), _caps(QueryD3D12SamplerCapabilities(device)), _samplers(0, CacheHash{hash_function})
        {
            if (!hash_function) throw std::invalid_argument("Sampler hash function is null");
            static std::atomic<std::uint64_t> s_next_owner{1};
            _owner = s_next_owner.fetch_add(1, std::memory_order_relaxed);
            if (_owner == 0) throw std::overflow_error("Sampler owner identity exhausted");
            D3D12_DESCRIPTOR_HEAP_DESC desc{};
            desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
            desc.NumDescriptors = kSamplerCapacity;
            desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            if (FAILED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&_heap)))) throw std::runtime_error("Failed to create sampler heap");
            _descriptor_size = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
            _samplers.reserve(kSamplerCapacity);
            _native_descriptors.reserve(kSamplerCapacity);
        }

        SamplerHandle GetOrCreateSampler(const SamplerDesc &input)
        {
            // Validation includes dormant input fields and precedes normalization/cache lookup.
            const auto native = ToD3D12Sampler(input, _caps);
            const auto desc = NormalizeSamplerDesc(input);
            std::lock_guard lock(_mutex);
            if (const auto it = _samplers.find(desc); it != _samplers.end()) return SamplerHandle(_owner, it->second);
            if (_samplers.size() >= kSamplerCapacity) throw std::runtime_error("Immutable sampler cache exhausted (2048 states)");
            const auto index = static_cast<std::uint32_t>(_native_descriptors.size());
            _samplers.emplace(desc, index);
            auto cpu = _heap->GetCPUDescriptorHandleForHeapStart();
            cpu.ptr += static_cast<SIZE_T>(index) * _descriptor_size;
            _device->CreateSampler(&native, cpu);
            _native_descriptors.push_back(native);
            return SamplerHandle(_owner, index);
        }

        std::uint32_t ResolveSamplerIndex(SamplerHandle handle) const
        {
            std::lock_guard lock(_mutex);
            return ResolveSamplerIndexLocked(handle);
        }

        D3D12_SAMPLER_DESC GetNativeSamplerDesc(SamplerHandle handle) const
        {
            std::lock_guard lock(_mutex);
            return _native_descriptors[ResolveSamplerIndexLocked(handle)];
        }

        std::uint32_t GetSamplerCount() const
        {
            std::lock_guard lock(_mutex);
            return static_cast<std::uint32_t>(_native_descriptors.size());
        }

        ID3D12DescriptorHeap *GetSamplerHeap() const { return _heap.Get(); }
        const SamplerCapabilities &GetSamplerCapabilities() const { return _caps; }

    private:
        struct CacheHash
        {
            SamplerHashFunction _function;
            std::size_t operator()(const SamplerDesc &desc) const { return _function(desc); }
        };

        std::uint32_t ResolveSamplerIndexLocked(SamplerHandle handle) const
        {
            if (handle._owner != _owner || handle._index >= _native_descriptors.size())
                throw std::invalid_argument("Sampler handle does not belong to this live cache");
            return handle._index;
        }

        Microsoft::WRL::ComPtr<ID3D12Device> _device;
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> _heap;
        SamplerCapabilities _caps;
        std::uint64_t _owner = 0;
        UINT _descriptor_size = 0;
        std::unordered_map<SamplerDesc, std::uint32_t, CacheHash, SamplerDescEqual> _samplers;
        std::vector<D3D12_SAMPLER_DESC> _native_descriptors;
        mutable std::mutex _mutex;
    };
}// namespace Ailu::RHI::DX12
