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


namespace Ailu::Render
{
    class ComputeShader;
}

namespace Ailu::RHI::DX12
{
    using Microsoft::WRL::ComPtr;
    class D3DTexture2D : public Render::Texture2D
    {

    public:
        D3DTexture2D(const Render::TextureDesc& initializer);
        explicit D3DTexture2D(const Render::TextureCreateDesc &initializer);
        ~D3DTexture2D();
        void ReCreate(const Render::TextureDesc &initializer) final;
        void ReCreate(const Render::TextureCreateDesc &initializer) final;
        void Release() final;
        RHI::ViewHandle GetOrCreateTextureView(const RHI::TextureViewDesc &desc) final;
        bool BindTextureView(Render::RHICommandBuffer *cmd, RHI::ViewHandle handle, u16 slot, bool compute) final;
        bool IsTextureViewValid(RHI::ViewHandle handle) const final;
        bool TryGetTextureViewDesc(RHI::ViewHandle handle, RHI::TextureViewDesc &desc) const final;
        RHI::TextureDesc GetPhysicalTextureDesc() const final { return _pool_key._resource; }
        Render::NativeHandle NativeResource() final { return {Render::RendererAPI::ERenderAPI::kDirectX12, _p_d3dres.Get()}; }
        void RequireState(Render::RHICommandBuffer *rhi_cmd, Render::EResourceState state, u32 sub_res = Render::kTotalSubRes) final;
        //for texture2d(s)
        void CreateView(ETextureViewType view_type, u16 mipmap, u16 array_slice = 0) final;
        Render::TextureHandle GetView(ETextureViewType view_type, u16 mipmap, u16 array_slice = 0) const final;
        void ReleaseView(ETextureViewType view_type, u16 mipmap, u16 array_slice = 0) final;
        void Name(const String &new_name) final;
        void UavBarrier(Render::RHICommandBuffer* rhi_cmd) final;
        void GenerateMipmap() final;
        
        private:
        void UploadImpl(Render::GraphicsContext* ctx,Render::RHICommandBuffer* rhi_cmd,Render::UploadParams* params) final;
        void BindImpl(Render::RHICommandBuffer* rhi_cmd, const Render::BindParams& params) final;
        void ReleaseNativeData();
    private:
        D3DResource _p_d3dres;
        Map<u16, D3DTextureViewInfo *> _views;
        D3DTextureViewCache _view_cache;
    };

    class D3DCubeMap : public Render::CubeMap
    {
    public:
        D3DCubeMap(u16 width, bool mipmap_chain = true, Render::ETextureFormat format = Render::ETextureFormat::kRGBA32, bool linear = false, bool random_access = false);
        ~D3DCubeMap();
        RHI::ViewHandle GetOrCreateTextureView(const RHI::TextureViewDesc &desc) final;
        bool BindTextureView(Render::RHICommandBuffer *cmd, RHI::ViewHandle handle, u16 slot, bool compute) final;
        bool IsTextureViewValid(RHI::ViewHandle handle) const final;
        bool TryGetTextureViewDesc(RHI::ViewHandle handle, RHI::TextureViewDesc &desc) const final;
        RHI::TextureDesc GetPhysicalTextureDesc() const final { return _pool_key._resource; }
        Render::NativeHandle NativeResource() final { return {Render::RendererAPI::ERenderAPI::kDirectX12, _p_d3dres.Get()}; }
        void RequireState(Render::RHICommandBuffer *rhi_cmd, Render::EResourceState state, u32 sub_res = Render::kTotalSubRes) final;
        void CreateView(ETextureViewType view_type, Render::ECubemapFace face, u16 mipmap, u16 array_slice = 0) final;
        Render::TextureHandle GetView(ETextureViewType view_type, Render::ECubemapFace face, u16 mipmap, u16 array_slice = 0) const final;
        void ReleaseView(ETextureViewType view_type, Render::ECubemapFace face, u16 mipmap, u16 array_slice = 0) final;
        void UavBarrier(Render::RHICommandBuffer* rhi_cmd) final;
        const D3DResource &Resource() const { return _p_d3dres; }

        private:
        void UploadImpl(Render::GraphicsContext* ctx,Render::RHICommandBuffer* rhi_cmd,Render::UploadParams* params) final;
        void BindImpl(Render::RHICommandBuffer* rhi_cmd, const Render::BindParams& params) final;
    private:
        D3DResource _p_d3dres;
        Map<u16, D3DTextureViewInfo *> _views;
        D3DTextureViewCache _view_cache;
    };

    class D3DTexture3D : public Render::Texture3D
    {
    public:
        explicit D3DTexture3D(const Render::TextureDesc &initializer);
        explicit D3DTexture3D(const Render::TextureCreateDesc &initializer);
        ~D3DTexture3D() override;
        RHI::ViewHandle GetOrCreateTextureView(const RHI::TextureViewDesc &desc) final;
        bool BindTextureView(Render::RHICommandBuffer *cmd, RHI::ViewHandle handle, u16 slot, bool compute) final;
        bool IsTextureViewValid(RHI::ViewHandle handle) const final;
        bool TryGetTextureViewDesc(RHI::ViewHandle handle, RHI::TextureViewDesc &desc) const final;
        RHI::TextureDesc GetPhysicalTextureDesc() const final { return _pool_key._resource; }
        Render::NativeHandle NativeResource() final { return {Render::RendererAPI::ERenderAPI::kDirectX12, _p_d3dres.Get()}; }
        void CreateView(ETextureViewType view_type, u16 mipmap, u16 dpeth_slice) final;
        [[nodiscard]] Render::TextureHandle GetView(ETextureViewType view_type, u16 mipmap, u16 dpeth_slice) const final;
        void ReleaseView(ETextureViewType view_type, u16 mipmap, u16 dpeth_slice) final;
        void Name(const String &new_name) final;
        void GenerateMipmap() final;
        void GenerateMipmap(Render::CommandBuffer *cmd) final;
        void RequireState(Render::RHICommandBuffer *rhi_cmd, Render::EResourceState state, u32 sub_res = Render::kTotalSubRes) final;
        void UavBarrier(Render::RHICommandBuffer* rhi_cmd) final;
        const D3DResource &Resource() const { return _p_d3dres; }
    private:
        void InitializeMipmapShader();
        void UploadImpl(Render::GraphicsContext* ctx,Render::RHICommandBuffer* rhi_cmd,Render::UploadParams* params) final;
        void BindImpl(Render::RHICommandBuffer* rhi_cmd, const Render::BindParams& params) final;
    private:
        D3DResource _p_d3dres;
        Map<u16, D3DTextureViewInfo *> _views;
        D3DTextureViewCache _view_cache;
        //gen mipmap for 1~4
        AssetRef<Render::ComputeShader> _p_mipmapgen_cs0;
        //gen mipmap for 5~max
        AssetRef<Render::ComputeShader> _p_mipmapgen_cs1;
        Render::ComputeShaderKernelId _mipmap_gen_3d_kernel = Render::kInvalidComputeShaderKernelId;
    };

    class D3DRenderTexture : public Render::RenderTexture
    {
        inline const static Vector4f kClearColor = Colors::kBlack;

    public:
        D3DRenderTexture(const Render::TextureDesc &desc);
        explicit D3DRenderTexture(const Render::TextureCreateDesc &desc);
        ~D3DRenderTexture() final;
        RHI::ViewHandle GetOrCreateTextureView(const RHI::TextureViewDesc &desc) final;
        bool BindTextureView(Render::RHICommandBuffer *cmd, RHI::ViewHandle handle, u16 slot, bool compute) final;
        bool IsTextureViewValid(RHI::ViewHandle handle) const final;
        bool TryGetTextureViewDesc(RHI::ViewHandle handle, RHI::TextureViewDesc &desc) const final;
        RHI::TextureDesc GetPhysicalTextureDesc() const final { return _pool_key._resource; }
        Render::NativeHandle NativeResource() final { return {Render::RendererAPI::ERenderAPI::kDirectX12, _p_d3dres.Get()}; }
        void RequireState(Render::RHICommandBuffer *rhi_cmd, Render::EResourceState state, u32 sub_res = Render::kTotalSubRes) final;
        //for texture2d(s)
        void CreateView(ETextureViewType view_type, u16 mipmap, u16 array_slice = 0) final;
        Render::TextureHandle GetView(ETextureViewType view_type, u16 mipmap, u16 array_slice = 0) const final;
        void ReleaseView(ETextureViewType view_type, u16 mipmap, u16 array_slice = 0) final;
        //for cube_map(s)
        void CreateView(ETextureViewType view_type, Render::ECubemapFace face, u16 mipmap, u16 array_slice = 0) final;
        Render::TextureHandle GetView(ETextureViewType view_type, Render::ECubemapFace face, u16 mipmap, u16 array_slice = 0) const final;
        void ReleaseView(ETextureViewType view_type, Render::ECubemapFace face, u16 mipmap, u16 array_slice = 0) final;
        void Name(const String &value) final;
        Render::TextureHandle ColorTexture(u16 view_index = kMainSRVIndex) final;
        void GenerateMipmap() final;
        void GenerateMipmap(Render::CommandBuffer *cmd) final;
        void GenerateMipmap(Render::CommandBuffer *cmd, u16 source_mip, u16 output_mip_count) final;
        void UavBarrier(Render::RHICommandBuffer* rhi_cmd) final;
        const D3DResource &Resource() const { return _p_d3dres; }
        void *ReadBack(u16 mipmap, u16 array_slice = 0, Render::ECubemapFace face = Render::ECubemapFace::kUnknown) final;
        void ReadBackAsync(std::function<void(void *)> callback, u16 mipmap, u16 array_slice = 0, Render::ECubemapFace face = Render::ECubemapFace::kUnknown) final;
        D3D12_CPU_DESCRIPTOR_HANDLE *TargetCPUHandle(Render::RHICommandBuffer *cmd, u16 index);
        D3D12_CPU_DESCRIPTOR_HANDLE *TargetCPUHandle(Render::RHICommandBuffer *cmd, RHI::ViewHandle handle);
        D3D12_CPU_DESCRIPTOR_HANDLE *ReadOnlyDepthCPUHandle(Render::RHICommandBuffer *cmd);
        
    private:
        void UploadImpl(Render::GraphicsContext* ctx,Render::RHICommandBuffer* rhi_cmd,Render::UploadParams* params) final;
        void BindImpl(Render::RHICommandBuffer* rhi_cmd, const Render::BindParams& params) final;
    private:
        D3D12_RESOURCE_DESC _tex_desc{};
        D3DResource _p_d3dres;
        Map<u16, D3DTextureViewInfo *> _views;
        D3DTextureViewCache _view_cache;
    };
}// namespace Ailu


#endif// !D3D_TEXTURE2D_H__
