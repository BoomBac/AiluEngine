#pragma once
#include "Assets/AssetRef.h"
#ifndef __D3D_TEXTURE2D_H__
#define __D3D_TEXTURE2D_H__

#include "d3dx12.h"
#include <map>

#include "Framework/Math/ALMath.hpp"
#include "RHI/DX12/D3DResource.h"
#include "RHI/DX12/DescriptorManager.h"
#include "RHI/DX12/D3DTextureView.h"
#include "Render/Texture.h"
using Microsoft::WRL::ComPtr;

using namespace Ailu::Render;

namespace Ailu::Render
{
    class ComputeShader;
}
using Ailu::Render::ComputeShader;

namespace Ailu::RHI::DX12
{
    class D3DTexture2D : public Render::Texture2D
    {
        friend class DDSParser;

    public:
        D3DTexture2D(const Render::TextureDesc& initializer);
        ~D3DTexture2D();
        void Release() final;
        RHI::ViewHandle GetOrCreateTextureView(const RHI::TextureViewDesc &desc) final;
        bool BindTextureView(RHICommandBuffer *cmd, RHI::ViewHandle handle, u16 slot, bool compute) final;
        bool IsTextureViewValid(RHI::ViewHandle handle) const final;
        bool TryGetTextureViewDesc(RHI::ViewHandle handle, RHI::TextureViewDesc &desc) const final;
        RHI::TextureDesc GetPhysicalTextureDesc() const final { return _physical_desc; }
        Render::NativeHandle NativeResource() final { return {Render::RendererAPI::ERenderAPI::kDirectX12, _p_d3dres.Get()}; }
        void RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res = kTotalSubRes) final;
        //for texture2d(s)
        void CreateView(ETextureViewType view_type, u16 mipmap, u16 array_slice = 0) final;
        TextureHandle GetView(ETextureViewType view_type, u16 mipmap, u16 array_slice = 0) const final;
        void ReleaseView(ETextureViewType view_type, u16 mipmap, u16 array_slice = 0) final;
        void Name(const String &new_name) final;
        void UavBarrier(RHICommandBuffer* rhi_cmd) final;
        D3D12_GPU_DESCRIPTOR_HANDLE GetMainGPUSRVHandle() const { return _views.at(kMainSRVIndex)->_gpu_handle; };
        void GenerateMipmap() final;
        
        private:
        void UploadImpl(GraphicsContext* ctx,RHICommandBuffer* rhi_cmd,UploadParams* params) final;
        void BindImpl(RHICommandBuffer* rhi_cmd, const BindParams& params) final;
    private:
        D3DResource _p_d3dres;
        Map<u16, D3DTextureViewInfo *> _views;
        D3DTextureViewCache _view_cache;
        RHI::TextureDesc _physical_desc;
    };

    class D3DCubeMap : public Render::CubeMap
    {
    public:
        D3DCubeMap(u16 width, bool mipmap_chain = true, ETextureFormat format = ETextureFormat::kRGBA32, bool linear = false, bool random_access = false);
        ~D3DCubeMap();
        RHI::ViewHandle GetOrCreateTextureView(const RHI::TextureViewDesc &desc) final;
        bool BindTextureView(RHICommandBuffer *cmd, RHI::ViewHandle handle, u16 slot, bool compute) final;
        bool IsTextureViewValid(RHI::ViewHandle handle) const final;
        bool TryGetTextureViewDesc(RHI::ViewHandle handle, RHI::TextureViewDesc &desc) const final;
        RHI::TextureDesc GetPhysicalTextureDesc() const final { return _physical_desc; }
        Render::NativeHandle NativeResource() final { return {Render::RendererAPI::ERenderAPI::kDirectX12, _p_d3dres.Get()}; }
        void RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res = kTotalSubRes) final;
        void CreateView(ETextureViewType view_type, ECubemapFace face, u16 mipmap, u16 array_slice = 0) final;
        TextureHandle GetView(ETextureViewType view_type, ECubemapFace face, u16 mipmap, u16 array_slice = 0) const final;
        void ReleaseView(ETextureViewType view_type, ECubemapFace face, u16 mipmap, u16 array_slice = 0) final;
        void UavBarrier(RHICommandBuffer* rhi_cmd) final;
        const D3DResource &Resource() const { return _p_d3dres; }

        private:
        void UploadImpl(GraphicsContext* ctx,RHICommandBuffer* rhi_cmd,UploadParams* params) final;
        void BindImpl(RHICommandBuffer* rhi_cmd, const BindParams& params) final;
    private:
        D3DResource _p_d3dres;
        Map<u16, D3DTextureViewInfo *> _views;
        D3DTextureViewCache _view_cache;
        RHI::TextureDesc _physical_desc;
    };

    class D3DTexture3D : public Render::Texture3D
    {
    public:
        explicit D3DTexture3D(const Render::TextureDesc &initializer);
        ~D3DTexture3D() override;
        RHI::ViewHandle GetOrCreateTextureView(const RHI::TextureViewDesc &desc) final;
        bool BindTextureView(RHICommandBuffer *cmd, RHI::ViewHandle handle, u16 slot, bool compute) final;
        bool IsTextureViewValid(RHI::ViewHandle handle) const final;
        bool TryGetTextureViewDesc(RHI::ViewHandle handle, RHI::TextureViewDesc &desc) const final;
        RHI::TextureDesc GetPhysicalTextureDesc() const final { return _physical_desc; }
        Render::NativeHandle NativeResource() final { return {Render::RendererAPI::ERenderAPI::kDirectX12, _p_d3dres.Get()}; }
        void CreateView(ETextureViewType view_type, u16 mipmap, u16 dpeth_slice) final;
        [[nodiscard]] TextureHandle GetView(ETextureViewType view_type, u16 mipmap, u16 dpeth_slice) const final;
        void ReleaseView(ETextureViewType view_type, u16 mipmap, u16 dpeth_slice) final;
        void Name(const String &new_name) final;
        void GenerateMipmap() final;
        void RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res = kTotalSubRes) final;
        void UavBarrier(RHICommandBuffer* rhi_cmd) final;
        const D3DResource &Resource() const { return _p_d3dres; }
    private:
        void UploadImpl(GraphicsContext* ctx,RHICommandBuffer* rhi_cmd,UploadParams* params) final;
        void BindImpl(RHICommandBuffer* rhi_cmd, const BindParams& params) final;
    private:
        D3DResource _p_d3dres;
        Map<u16, D3DTextureViewInfo *> _views;
        D3DTextureViewCache _view_cache;
        RHI::TextureDesc _physical_desc;
        //gen mipmap for 1~4
        AssetRef<ComputeShader> _p_mipmapgen_cs0;
        //gen mipmap for 5~max
        AssetRef<ComputeShader> _p_mipmapgen_cs1;
        ComputeShaderKernelId _mipmap_gen_3d_kernel = kInvalidComputeShaderKernelId;
    };

    class D3DRenderTexture : public RenderTexture
    {
        inline const static Vector4f kClearColor = Colors::kBlack;

    public:
        D3DRenderTexture(const Render::TextureDesc &desc);
        ~D3DRenderTexture() final;
        RHI::ViewHandle GetOrCreateTextureView(const RHI::TextureViewDesc &desc) final;
        bool BindTextureView(RHICommandBuffer *cmd, RHI::ViewHandle handle, u16 slot, bool compute) final;
        bool IsTextureViewValid(RHI::ViewHandle handle) const final;
        bool TryGetTextureViewDesc(RHI::ViewHandle handle, RHI::TextureViewDesc &desc) const final;
        RHI::TextureDesc GetPhysicalTextureDesc() const final { return _physical_desc; }
        Render::NativeHandle NativeResource() final { return {Render::RendererAPI::ERenderAPI::kDirectX12, _p_d3dres.Get()}; }
        void RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res = kTotalSubRes) final;
        //for texture2d(s)
        void CreateView(ETextureViewType view_type, u16 mipmap, u16 array_slice = 0) final;
        TextureHandle GetView(ETextureViewType view_type, u16 mipmap, u16 array_slice = 0) const final;
        void ReleaseView(ETextureViewType view_type, u16 mipmap, u16 array_slice = 0) final;
        //for cube_map(s)
        void CreateView(ETextureViewType view_type, ECubemapFace face, u16 mipmap, u16 array_slice = 0) final;
        TextureHandle GetView(ETextureViewType view_type, ECubemapFace face, u16 mipmap, u16 array_slice = 0) const final;
        void ReleaseView(ETextureViewType view_type, ECubemapFace face, u16 mipmap, u16 array_slice = 0) final;
        void Name(const String &value) final;
        TextureHandle ColorTexture(u16 view_index = kMainSRVIndex) final;
        TextureHandle DepthTexture(u16 view_index = kMainSRVIndex) final;
        void GenerateMipmap() final;
        void GenerateMipmap(CommandBuffer *cmd) final;
        void GenerateMipmap(CommandBuffer *cmd, u16 source_mip, u16 output_mip_count) final;
        void UavBarrier(RHICommandBuffer* rhi_cmd) final;
        const D3DResource &Resource() const { return _p_d3dres; }
        void *ReadBack(u16 mipmap, u16 array_slice = 0, ECubemapFace face = ECubemapFace::kUnknown) final;
        void ReadBackAsync(std::function<void(void *)> callback, u16 mipmap, u16 array_slice = 0, ECubemapFace face = ECubemapFace::kUnknown) final;
        D3D12_CPU_DESCRIPTOR_HANDLE *TargetCPUHandle(RHICommandBuffer *cmd, u16 index);
        D3D12_CPU_DESCRIPTOR_HANDLE *TargetCPUHandle(RHICommandBuffer *cmd, RHI::ViewHandle handle);
        
    private:
        void UploadImpl(GraphicsContext* ctx,RHICommandBuffer* rhi_cmd,UploadParams* params) final;
        void BindImpl(RHICommandBuffer* rhi_cmd, const BindParams& params) final;
    private:
        D3D12_RESOURCE_DESC _tex_desc{};
        D3DResource _p_d3dres;
        Map<u16, D3DTextureViewInfo *> _views;
        D3DTextureViewCache _view_cache;
        RHI::TextureDesc _physical_desc;
    };
}// namespace Ailu


#endif// !D3D_TEXTURE2D_H__
