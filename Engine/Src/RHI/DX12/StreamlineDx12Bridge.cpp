#include "pch.h"

#include "RHI/DX12/StreamlineDx12Bridge.h"
#include "RHI/DX12/StreamlineRuntime.h"
#include "Framework/Common/Log.h"
#include "Render/GraphicsContext.h"
#include "Render/GpuResource.h"



using namespace Ailu::Render;

namespace Ailu::RHI::DX12
{
    bool StreamlineDx12Bridge::GetNativeResource(Render::GpuResource* resource, ID3D12Resource** native_resource)
    {
        if (native_resource == nullptr)
            return false;
        *native_resource = nullptr;
        if (resource == nullptr)
            return false;

        const auto handle = resource->NativeResource();
        if (!handle || handle._type != Render::RendererAPI::ERenderAPI::kDirectX12)
            return false;

        auto* d3d_resource = handle.As<ID3D12Resource>();
        d3d_resource->AddRef();
        *native_resource = d3d_resource;
        return true;
    }

    bool StreamlineDx12Bridge::UpgradeDevice(StreamlineRuntime& runtime, ID3D12Device* native_device,
                                              ID3D12Device** proxy_device)
    {
        if (proxy_device == nullptr)
            return false;
        *proxy_device = nullptr;
        if (native_device == nullptr)
            return false;
        ID3D12Device* upgraded_device = native_device;
        const bool upgrade_result = runtime.UpgradeInterface(reinterpret_cast<void**>(&upgraded_device));
        if (!upgrade_result || upgraded_device == nullptr || upgraded_device == native_device)
        {
            if (upgraded_device != nullptr && upgraded_device != native_device)
                upgraded_device->Release();
            return false;
        }
        *proxy_device = upgraded_device;
        return true;
    }

    bool StreamlineDx12Bridge::UpgradeFactory(StreamlineRuntime& runtime, IDXGIFactory* native_factory,
                                               IDXGIFactory6** proxy_factory)
    {
        if (proxy_factory == nullptr)
            return false;
        *proxy_factory = nullptr;
        if (native_factory == nullptr)
            return false;
        IDXGIFactory* proxy_base = native_factory;
        const bool upgrade_result = runtime.UpgradeInterface(reinterpret_cast<void**>(&proxy_base));
        if (!upgrade_result || proxy_base == nullptr || proxy_base == native_factory)
        {
            if (proxy_base != nullptr && proxy_base != native_factory)
                proxy_base->Release();
            return false;
        }

        IDXGIFactory6* upgraded_factory = nullptr;
        const HRESULT query_hr = proxy_base->QueryInterface(IID_PPV_ARGS(&upgraded_factory));
        proxy_base->Release();
        if (FAILED(query_hr))
        {
            LOG_WARNING("Streamline: upgraded IDXGIFactory does not expose IDXGIFactory6 (hr=0x{:08X}).",
                        static_cast<std::uint32_t>(query_hr));
        }
        else
            *proxy_factory = upgraded_factory;
        return SUCCEEDED(query_hr);
    }

    bool StreamlineDx12Bridge::UpgradeSwapchain(StreamlineRuntime& runtime, IDXGISwapChain1* proxy_swapchain,
                                                 IDXGISwapChain1** native_swapchain)
    {
        if (native_swapchain == nullptr)
            return false;
        *native_swapchain = nullptr;
        if (proxy_swapchain == nullptr)
            return false;
        return runtime.GetNativeInterface(proxy_swapchain, reinterpret_cast<void**>(native_swapchain));
    }
}
