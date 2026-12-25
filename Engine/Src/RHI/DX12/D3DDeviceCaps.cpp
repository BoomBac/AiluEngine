#include "RHI/DX12/D3DDeviceCaps.h"
#include <iterator>

namespace Ailu::RHI::DX12
{
    HRESULT QueryD3D12DeviceCapabilities(ID3D12Device *device, DeviceCaps &capabilities)
    {
        capabilities = {};
        if (!device) return E_INVALIDARG;

        D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
        HRESULT result = device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options));
        if (FAILED(result)) return result;
        if (options.ResourceBindingTier < D3D12_RESOURCE_BINDING_TIER_1 || options.ResourceBindingTier > D3D12_RESOURCE_BINDING_TIER_3 ||
            options.ResourceHeapTier < D3D12_RESOURCE_HEAP_TIER_1 || options.ResourceHeapTier > D3D12_RESOURCE_HEAP_TIER_2) return E_FAIL;

        const D3D_FEATURE_LEVEL requested_levels[]{D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        D3D12_FEATURE_DATA_FEATURE_LEVELS levels{static_cast<UINT>(std::size(requested_levels)), requested_levels, D3D_FEATURE_LEVEL_11_0};
        result = device->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &levels, sizeof(levels));
        if (FAILED(result)) return result;

        D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5{};
        result = device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5, sizeof(options5));
        // Old runtimes reject unknown feature queries with E_INVALIDARG. Other query failures remain device errors.
        if (FAILED(result) && result != E_INVALIDARG) return result;

        DeviceCaps queried;
        queried._resource_binding_tier = static_cast<std::uint32_t>(options.ResourceBindingTier);
        queried._resource_heap_tier = static_cast<std::uint32_t>(options.ResourceHeapTier);
        // These are guaranteed DX12 heap limits, intentionally independent of the engine's smaller heap regions/cache.
        queried._max_shader_visible_resource_descriptors = D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1;
        queried._max_shader_visible_sampler_descriptors = D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE;
        // DX12 guarantees anisotropy, MirrorOnce and dynamic arbitrary border colors at all supported feature levels.
        queried._sampler = {};
        queried._sampler._max_anisotropy = D3D12_MAX_MAXANISOTROPY;
        // Match the existing sampler-cache contract: optional FL11_1 min/max filtering is conservatively not advertised.
        queried._sampler._min_max_filtering = levels.MaxSupportedFeatureLevel >= D3D_FEATURE_LEVEL_12_0;
        queried._supports_acceleration_structure = SUCCEEDED(result) && options5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_0;
        queried._supports_ray_tracing_pipeline = queried._supports_acceleration_structure;
        queried._supports_inline_ray_tracing = SUCCEEDED(result) && options5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1;
        // Older runtimes reject newer input enums; only E_INVALIDARG permits a lower probe.
        // D3D shader model enums are packed major/minor nibbles; no entries between 5.1 and 6.0.
        for (UINT request = D3D_HIGHEST_SHADER_MODEL; request >= D3D_SHADER_MODEL_5_1;
             request = request == D3D_SHADER_MODEL_6_0 ? D3D_SHADER_MODEL_5_1 : request - 1)
        {
            D3D12_FEATURE_DATA_SHADER_MODEL sm{static_cast<D3D_SHADER_MODEL>(request)};
            const HRESULT hr = device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof(sm));
            if (hr == E_INVALIDARG)
                continue;
            if (FAILED(hr))
                return hr;
            queried._shader_model_major = static_cast<std::uint8_t>(sm.HighestShaderModel >> 4);
            queried._shader_model_minor = static_cast<std::uint8_t>(sm.HighestShaderModel & 0xf);
            break;
        }
        capabilities = queried;
        return S_OK;
    }
}
