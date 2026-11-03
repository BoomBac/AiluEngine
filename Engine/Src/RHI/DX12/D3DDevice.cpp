#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/D3DBuffer.h"
#include "RHI/DX12/D3DDeviceTexture.h"
#include "RHI/DX12/D3DGraphicsPipelineState.h"
#include <stdexcept>

namespace Ailu::RHI::DX12
{
    void D3DContext::RequireActiveDevice() const
    {
        if (Render::g_pGfxContext != this || m_device == nullptr)
            throw std::logic_error("RHI services require their initialized, active context");
    }
}

namespace Ailu::RHI
{
    const DeviceCaps &RHIDevice::Capabilities() const
    {
        _context.RequireActiveDevice();
        return _context._device_capabilities;
    }

    EFormatStatus RHIDevice::QueryFormat(EPixelFormat format, ETextureDimension dimension, EFormatAspect aspect, FormatCapabilities &caps) const
    {
        _context.RequireActiveDevice();
        return _context._format_capabilities.Query(format, dimension, aspect, caps);
    }

    std::shared_ptr<Render::Texture> RHIDevice::CreateTexture(const TextureDesc &desc, std::string_view name)
    {
        _context.RequireActiveDevice();
        if (const auto *error = ValidateTextureDesc(desc)) throw std::invalid_argument(error);
        auto texture = Render::AdoptGpuResource(new DX12::D3DDeviceTexture(NormalizeTextureDesc(desc)));
        texture->Name(String(name));
        _context.CreateResourceSync(texture.get());
        return texture;
    }

    std::shared_ptr<Render::GPUBuffer> RHIDevice::CreateBuffer(const BufferDesc &desc, std::string_view name)
    {
        _context.RequireActiveDevice();
        BufferLimits limits;
        limits._supports_acceleration_structure = Capabilities()._supports_acceleration_structure;
        if (const auto *error = ValidateBufferDesc(desc, limits)) throw std::invalid_argument(error);
        auto buffer = Render::AdoptGpuResource(new DX12::D3DGPUBuffer(NormalizeBufferDesc(desc)));
        buffer->Name(String(name));
        _context.CreateResourceSync(buffer.get());
        return buffer;
    }

    SamplerHandle RHIDevice::CreateSampler(const SamplerDesc &desc)
    {
        _context.RequireActiveDevice();
        return DX12::D3DDescriptorMgr::Get().GetOrCreateSampler(desc);
    }

    ViewHandle RHIDevice::CreateView(Render::Texture &texture, const TextureViewDesc &desc)
    {
        _context.RequireActiveDevice();
        return texture.GetOrCreateTextureView(desc);
    }

    ViewHandle RHIDevice::CreateView(Render::GPUBuffer &buffer, const BufferViewDesc &desc, Render::GPUBuffer *counter)
    {
        _context.RequireActiveDevice();
        return buffer.GetOrCreateBufferView(desc, counter);
    }

    std::shared_ptr<Render::GraphicsPipelineStateObject> RHIDevice::CreatePipeline(const std::shared_ptr<const Render::GraphicsPsoRequest> &request)
    {
        _context.RequireActiveDevice();
        const auto *native_request = dynamic_cast<const DX12::D3DGraphicsPsoRequest *>(request.get());
        if (native_request == nullptr || native_request->_vertex == nullptr || native_request->_pixel == nullptr ||
            native_request->_native.pRootSignature == nullptr || native_request->_native.VS.pShaderBytecode == nullptr ||
            native_request->_native.VS.BytecodeLength == 0u)
            throw std::invalid_argument("Pipeline creation requires an owned DX12 shader snapshot request");
        auto pipeline = Render::AdoptGpuResource(new DX12::D3DGraphicsPipelineState(request));
        _context.CreateResourceSync(pipeline.get());
        return pipeline;
    }
}
