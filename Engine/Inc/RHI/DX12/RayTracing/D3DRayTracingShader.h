#pragma once
#ifndef __D3D_RAY_TRACING_SHADER_H__
#define __D3D_RAY_TRACING_SHADER_H__
#include <d3dx12.h>
#include "Render/PsoCompiler.h"
#include <dxgi1_6.h>
#include <d3d12shader.h>
#include "Render/RayTracing/RayTracingShader.h"

namespace Ailu::RHI::DX12
{
    using Microsoft::WRL::ComPtr;

    class D3DRayTracingShader : public Render::RayTracingShader
    {
    public:
        D3DRayTracingShader(const WString &sys_path, const Vector<WString> &include_search_paths = {});
        ~D3DRayTracingShader();
        CpuPayloadUsage GetCpuPayloadUsage() const override;
        const D3D12_DISPATCH_RAYS_DESC& GetDispatchDesc(u32 w,u32 h, u32 depth);
    private:
        void DispatchRays(Render::RHICommandBuffer *cmd, u32 w, u32 h, u32 depth,
                          const Render::DispatchBindingSnapshot &snapshot) final;
        bool RHICompileImpl(Render::ShaderVariantHash variant_hash, Render::EShaderCompilePolicy policy) final;
        struct DxrPipeline
        {
            ComPtr<ID3D12StateObject> _state_object;
            ComPtr<ID3D12Resource> _ray_gen_stb;
            ComPtr<ID3D12Resource> _miss_stb;
            ComPtr<ID3D12Resource> _hit_group_stb;
            D3D12_DISPATCH_RAYS_DESC _dispatch_desc{};
        };
        static void BuildShaderTables(ID3D12Device *device, DxrPipeline &pipeline);
        void LoadReflectionInfo(ID3D12LibraryReflection *reflection);
        void GenerateRootSignature();
        struct DxrVariant
        {
            ComPtr<ID3DBlob> _byte_code;
            Render::PsoCompileFuture<DxrPipeline> _pipeline;
            ComPtr<ID3D12RootSignature> _global_root_signature;
            bool _has_bindless_texture2d = false;
            bool _has_bindless_buffer = false;
            bool _has_bindless_rw_texture2d = false;
            bool _has_bindless_rw_buffer = false;
            u16 _bindless_texture_slot = static_cast<u16>(-1);
            u16 _bindless_buffer_slot = static_cast<u16>(-1);
            u16 _bindless_rw_texture_slot = static_cast<u16>(-1);
            u16 _bindless_rw_buffer_slot = static_cast<u16>(-1);
        u16 _material_sampler_slot = static_cast<u16>(-1);
        };
        bool BindResources(Render::RHICommandBuffer *cmd, const Render::DispatchBindingSnapshot &snapshot,
                           const DxrVariant &variant);
    private:
        Vector<WString> _include_search_paths;
        HashMap<Render::ShaderVariantHash, DxrVariant> _dxr_variants;
        ComPtr<ID3DBlob> _byte_code;
        // Native compile publication updates this; memory queries never traverse a concurrently mutating variant map.
        std::atomic<u64> _retained_bytecode_bytes{0u};
        // Root signatures
        ComPtr<ID3D12RootSignature> _global_root_signature;
        ID3D12Device5* _dev = nullptr;
        D3D12_DISPATCH_RAYS_DESC _dispatch_desc{};
        bool _has_bindless_texture2d = false;
        bool _has_bindless_buffer = false;
        bool _has_bindless_rw_texture2d = false;
        bool _has_bindless_rw_buffer = false;
        u16 _bindless_texture_slot = static_cast<u16>(-1);
        u16 _bindless_buffer_slot = static_cast<u16>(-1);
        u16 _bindless_rw_texture_slot = static_cast<u16>(-1);
        u16 _bindless_rw_buffer_slot = static_cast<u16>(-1);
        u16 _material_sampler_slot = static_cast<u16>(-1);
    };
}

#endif // !__D3D_RAY_TRACING_SHADER_H__
