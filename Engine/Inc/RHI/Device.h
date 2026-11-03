#pragma once

#include "Framework/Platform/Api.h"
#include "RHI/Types/DeviceCaps.h"
#include "RHI/Types/BufferView.h"
#include "RHI/Types/TextureView.h"
#include <memory>
#include <string_view>

namespace Ailu::Render
{
    class Texture;
    class GPUBuffer;
    class GraphicsPipelineStateObject;
    struct GraphicsPsoRequest;
}
namespace Ailu::RHI::DX12 { class D3DContext; }

namespace Ailu::RHI
{
    // Context-owned, borrowed service. Existing registry resources and immutable PSO requests remain the owners during migration.
    // No Material, Scene, RenderGraph or shader compilation belongs to this boundary.
    // Creation is synchronous and follows the existing owner-thread contract. Registry publication still occurs at its safe frame boundary.
    class AILU_API RHIDevice final
    {
    public:
        RHIDevice(const RHIDevice &) = delete;
        RHIDevice &operator=(const RHIDevice &) = delete;
        const DeviceCaps &Capabilities() const;
        EFormatStatus QueryFormat(EPixelFormat format, ETextureDimension dimension, EFormatAspect aspect, FormatCapabilities &caps) const;
        std::shared_ptr<Render::Texture> CreateTexture(const TextureDesc &desc, std::string_view name = {});
        std::shared_ptr<Render::GPUBuffer> CreateBuffer(const BufferDesc &desc, std::string_view name = {});
        SamplerHandle CreateSampler(const SamplerDesc &desc);
        ViewHandle CreateView(Render::Texture &texture, const TextureViewDesc &desc);
        ViewHandle CreateView(Render::GPUBuffer &buffer, const BufferViewDesc &desc, Render::GPUBuffer *counter = nullptr);
        std::shared_ptr<Render::GraphicsPipelineStateObject> CreatePipeline(const std::shared_ptr<const Render::GraphicsPsoRequest> &request);

    private:
        friend class DX12::D3DContext;
        explicit RHIDevice(DX12::D3DContext &context) : _context(context) {}
        DX12::D3DContext &_context;
    };
}
