#pragma once
#include "Assets/AssetRef.h"
#ifndef __D3D_TEXTURE2D_H__
#define __D3D_TEXTURE2D_H__

#include "d3dx12.h"
#include <map>

#include "Framework/Math/ALMath.hpp"
#include "RHI/DX12/D3DResource.h"
#include "RHI/DX12/DescriptorManager.h"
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
    struct D3DTextureViewInfo
    {
    public:
        D3DTextureViewInfo() = default;
        D3DTextureViewInfo(Texture::ETextureViewType type, bool is_cpu_view, u16 index = 0)
            : _view_type(type), _alloc_index(index), _is_cpu_view(is_cpu_view) {}
        D3DTextureViewInfo &operator=(D3DTextureViewInfo &&other) noexcept
        {
            if (this == &other) return *this;
            ReleaseAllocation();
            _alloc_index = other._alloc_index;
            _cpu_alloc = std::move(other._cpu_alloc);
            _gpu_alloc = std::move(other._gpu_alloc);
            _cpu_handle = other._cpu_handle;
            _gpu_handle = other._gpu_handle;
            _view_type = other._view_type;
            _is_cpu_view = other._is_cpu_view;
            other._cpu_handle = {};
            other._gpu_handle = {};
            return *this;
        }
        ~D3DTextureViewInfo() { ReleaseAllocation(); }
        void ReleaseAllocation()
        {
            if (_cpu_alloc.DescriptorNum() != 0u) D3DDescriptorMgr::Get().Free(std::move(_cpu_alloc));
            if (_gpu_alloc.Page() != nullptr) D3DDescriptorMgr::Get().Free(std::move(_gpu_alloc));
        }
        CPUVisibleDescriptorAllocation _cpu_alloc;
        GPUVisibleDescriptorAllocation _gpu_alloc;
        D3D12_CPU_DESCRIPTOR_HANDLE _cpu_handle{};
        D3D12_GPU_DESCRIPTOR_HANDLE _gpu_handle{};
        u16 _alloc_index = 0u;
        bool _is_cpu_view = false;
        Texture::ETextureViewType _view_type = Texture::ETextureViewType::kSRV;
    };

    class D3DTexture2D : public Render::Texture2D
    {
        friend class DDSParser;

    public:
        D3DTexture2D(const Render::TextureDesc& initializer);
        ~D3DTexture2D();
        void Release() final;
        Render::NativeHandle NativeResource() final { return {Render::RendererAPI::ERenderAPI::kDirectX12, _p_d3dres.Get()}; }
        void RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res = kTotalSubRes) final;
        //for texture2d(s)
        void CreateView(ETextureViewType view_type, u16 mipmap, u16 array_slice = 0) final;
        TextureHandle GetView(ETextureViewType view_type, u16 mipmap, u16 array_slice = 0) const final;
        void ReleaseView(ETextureViewType view_type, u16 mipmap, u16 array_slice = 0) final;
        void Name(const String &new_name) final;
        void UavBarrier(RHICommandBuffer* rhi_cmd) final;
        D3D12_GPU_DESCRIPTOR_HANDLE GetMainGPUSRVHandle() const { return _views.at(0)._gpu_handle; };
        void GenerateMipmap() final;
        
        private:
        void UploadImpl(GraphicsContext* ctx,RHICommandBuffer* rhi_cmd,UploadParams* params) final;
        void BindImpl(RHICommandBuffer* rhi_cmd, const BindParams& params) final;
    private:
        D3DResource _p_d3dres;
        Map<u16, D3DTextureViewInfo> _views;
    };

    class D3DCubeMap : public Render::CubeMap
    {
    public:
        D3DCubeMap(u16 width, bool mipmap_chain = true, ETextureFormat format = ETextureFormat::kRGBA32, bool linear = false, bool random_access = false);
        ~D3DCubeMap();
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
        Map<u16, D3DTextureViewInfo> _views;
    };

    class D3DTexture3D : public Render::Texture3D
    {
    public:
        explicit D3DTexture3D(const Render::TextureDesc &initializer);
        ~D3DTexture3D() override;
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
        Map<u16, D3DTextureViewInfo> _views;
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
        
    private:
        void UploadImpl(GraphicsContext* ctx,RHICommandBuffer* rhi_cmd,UploadParams* params) final;
        void BindImpl(RHICommandBuffer* rhi_cmd, const BindParams& params) final;
    private:
        D3D12_RESOURCE_DESC _tex_desc{};
        D3DResource _p_d3dres;
        Map<u16, D3DTextureViewInfo> _views;
    };
}// namespace Ailu


#endif// !D3D_TEXTURE2D_H__
