#pragma once
#ifndef __D3DSHADER_H__
#define __D3DSHADER_H__
#include <../Ext/d3dx12.h>
#include <d3d12shader.h>
#include <map>
#include <unordered_map>

#include "Render/RenderConstants.h"
#include "Render/PipelineState.h"
#include "Render/Shader.h"
#include "Render/PsoCompiler.h"
#include "Render/ShaderArtifact.h"
#include "RHI/DX12/D3DNullBuffer.h"



namespace Ailu::RHI::DX12
{
    using Microsoft::WRL::ComPtr;
    struct D3DGraphicsShaderSnapshot
    {
        Render::GraphicsShaderContentIdentity _content;
        String _asset_uri;
        u64 _revision = 0;
        u64 _runtime_id = 0;
        ComPtr<ID3DBlob> _vertex_shader;
        ComPtr<ID3DBlob> _pixel_shader;
        ComPtr<ID3DBlob> _geometry_shader;
        ComPtr<ID3D12RootSignature> _root_signature;
        Vector<D3D12_INPUT_ELEMENT_DESC> _input_layout;
        Render::VertexInputLayout _vertex_layout;
        Render::BlendState _blend_state;
        Render::RasterizerState _raster_state;
        Render::DepthStencilState _depth_stencil_state;
        Render::ETopology _topology = Render::ETopology::kTriangle;
        Render::ShaderReflectionResourceMap _bindings;
        std::unordered_map<String, ENullBufferType> _null_buffer_types;
        std::set<String> _keywords;
        String _pass_name;
    };

    class D3DShader : public Render::Shader
    {
        struct D3DShaderElement
        {
            struct D3DVariantElement
            {
                Vector<D3D_SHADER_MACRO> _keyword_defines;
                ComPtr<ID3D12RootSignature> _p_sig;
                ComPtr<ID3DBlob> _p_vblob = nullptr;
                ComPtr<ID3DBlob> _p_pblob = nullptr;
                ComPtr<ID3DBlob> _p_gblob = nullptr;
                D3D12_INPUT_ELEMENT_DESC _vertex_input_layout[Render::RenderConstants::kMaxVertexAttrNum]{};
            };
            Map<Render::ShaderVariantHash, D3DVariantElement> _variants;
            D3D12_PRIMITIVE_TOPOLOGY _topology = D3D12_PRIMITIVE_TOPOLOGY::D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        };

    public:
        D3DShader(const WString &sys_path, Vector<Render::CookedShaderVariant> *cooked = nullptr,
                  const Vector<WString> &include_search_paths = {}, String asset_uri = {});
        ~D3DShader();
        CpuPayloadUsage GetCpuPayloadUsage() const final;
        bool PreProcessShader() final;
        AILU_API Ref<const D3DGraphicsShaderSnapshot> CaptureGraphicsSnapshot(
            u16 pass_index, Render::ShaderVariantHash variant_hash) const;
        void *GetByteCode(Render::EShaderType type, u16 pass_index, Render::ShaderVariantHash variant_hash) final;

    private:
        bool RHICompileImpl(u16 pass_index, Render::ShaderVariantHash variant_hash, Render::EShaderCompilePolicy policy) final;
        bool CompileGraphicsVariant(u16 pass_index, Render::ShaderVariantHash variant_hash,
                                    Render::EShaderCompilePolicy policy);
        void PublishGraphicsSnapshot(u16 pass_index, Render::ShaderVariantHash variant_hash,
                                     const Render::GraphicsShaderVariantArtifact &artifact);
        bool HydrateGraphicsVariant(u16 pass_index, Render::ShaderVariantHash variant_hash,
                                    const Render::GraphicsShaderVariantArtifact &artifact);
        void BuildGraphicsArtifact(u16 pass_index, Render::ShaderVariantHash variant_hash,
                                   const Vector<D3D_SHADER_MACRO> &keyword_defines,
                                   const Render::ShaderArtifactKey &key,
                                   Render::GraphicsShaderVariantArtifact &artifact) const;
        void Reset();
        void LoadShaderReflection(u16 pass_index, Render::ShaderVariantHash variant_hash, ID3D12ShaderReflection *ref_vs, ID3D12ShaderReflection *ref_ps,
                                  ID3D12ShaderReflection *ref_gs = nullptr);
        void GenerateInternalPSO(u16 pass_index, Render::ShaderVariantHash variant_hash, Vector<u8> *serialized_signature = nullptr);
    private:
        Vector<Render::CookedShaderVariant> *_cooked = nullptr;
        Vector<WString> _include_search_paths;
        const String _asset_uri;
        Vector<D3DShaderElement> _pass_elements;
        mutable std::shared_mutex _snapshot_mutex;
        Map<std::pair<u16, Render::ShaderVariantHash>, Ref<const D3DGraphicsShaderSnapshot>> _graphics_snapshots;
        u64 _snapshot_revision = 0;
    };

    class D3DComputeShader : public Render::ComputeShader
    {
        struct D3DVariantElement
        {
            Vector<D3D_SHADER_MACRO> _keyword_defines;
            ComPtr<ID3DBlob> _p_blob = nullptr;
            ComPtr<ID3D12RootSignature> _p_sig = nullptr;
            Render::PsoCompileFuture<ComPtr<ID3D12PipelineState>> _pso_future;
            std::function<void()> _capture_recipe;
            std::shared_ptr<std::once_flag> _recipe_once = std::make_shared<std::once_flag>();
            Vector<u8> _root_signature_blob;
            Render::PsoKey _artifact_fingerprint{};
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
        struct D3DKernelElement
        {
            HashMap<Render::ShaderVariantHash,D3DVariantElement> _variants;
        };
    public:
        D3DComputeShader(const WString &sys_path, Vector<Render::CookedShaderVariant> *cooked = nullptr,
                         bool defer_compile = false, const Vector<WString> &include_search_paths = {}, String asset_uri = {});
        CpuPayloadUsage GetCpuPayloadUsage() const final;
        /// @brief 设置根签名，管线状态，绑定资源纹理/缓冲区等
        /// @param cmd 
        /// @param kernel 0~xx
        /// @param thread_group_x 
        /// @param thread_group_y 
        /// @param thread_group_z 
        void Bind(Render::RHICommandBuffer *cmd, Render::ComputeShaderKernelId kernel,
                  const Render::ComputeDispatchSnapshot &snapshot) final;
        Render::EShaderVariantState GetKernelVariantCompilationState(Render::ComputeShaderKernelId kernel,
                                                                     Render::ShaderVariantHash variant_hash) const final;
        bool GetKernelVariantArtifactFingerprint(Render::ComputeShaderKernelId kernel,
                                                 Render::ShaderVariantHash variant_hash,
                                                 Render::PsoKey &fingerprint) const final;
    private:
        bool RHICompileImpl(u16 kernel_index, Render::ShaderVariantHash variant_hash, Render::EShaderCompilePolicy policy) final;
        bool HydrateComputeVariant(u16 kernel_index, Render::ShaderVariantHash variant_hash,
                                   const Render::ComputeShaderVariantArtifact &artifact);
        void BuildComputeArtifact(u16 kernel_index, Render::ShaderVariantHash variant_hash,
                                  const Render::ShaderArtifactKey &key,
                                  Render::ComputeShaderVariantArtifact &artifact) const;
        void GenerateInternalPSO(u16 kernel_index,Render::ShaderVariantHash variant_hash, Vector<u8> *serialized_signature = nullptr);
        void LoadReflectionInfo(ID3D12ShaderReflection *p_reflect, u16 kernel_index,Render::ShaderVariantHash variant_hash);

    private:
        Vector<Render::CookedShaderVariant> *_cooked = nullptr;
        Vector<WString> _include_search_paths;
        const String _asset_uri;
        Vector<D3DKernelElement> _elements;
        mutable std::mutex _ele_lock;
    };
}// namespace Ailu


#endif// !__D3DSHADER_H__
