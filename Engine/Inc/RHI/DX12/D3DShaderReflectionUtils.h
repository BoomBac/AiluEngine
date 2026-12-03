#pragma once

#include <d3d12shader.h>
#include <unordered_map>
#include <d3dx12.h>
#include <wrl/client.h>

#include "Render/CoreType.h"

namespace Ailu::RHI::DX12::ShaderReflectionUtils
{
    using Microsoft::WRL::ComPtr;

    using ShaderBindResourceMap = std::unordered_map<String, Render::ShaderBindResourceInfo>;

    AILU_API std::pair<String, Render::ShaderBindResourceInfo> ParseBindResource(const D3D12_SHADER_INPUT_BIND_DESC &bind_desc);
    Render::ShaderBindResourceInfo ParseBindVariable(const D3D12_SHADER_VARIABLE_DESC &desc);

    void AppendShaderResources(ID3D12ShaderReflection *reflection,
                               ShaderBindResourceMap &bind_res_infos,
                               bool apply_cbuffer_bind_flags = true, EShaderStage stages = EShaderStage::kAll);

    // Validates the legacy binding adapter before writing fixed-size native root parameter arrays.
    AILU_API void ValidateRootBindings(const ShaderBindResourceMap &bind_res_infos, bool graphics = false);
    AILU_API void ValidateNativeBindingLayout(const Vector<u8> &serialized_signature, const ShaderBindResourceMap &bind_res_infos,
                                             const Vector<CD3DX12_STATIC_SAMPLER_DESC> &static_samplers,
                                             D3D12_ROOT_SIGNATURE_FLAGS expected_flags = D3D12_ROOT_SIGNATURE_FLAG_NONE);

    void AppendFunctionResources(ID3D12FunctionReflection *reflection,
                                 ShaderBindResourceMap &bind_res_infos,
                                 bool apply_cbuffer_bind_flags = true);

    AILU_API void AppendLibraryResources(ID3D12LibraryReflection *reflection,ShaderBindResourceMap &bind_res_infos,bool apply_cbuffer_bind_flags = true);
    
    // Caller owns storage for 32 entries and validates the complete binding map before appending.
    AILU_API void AppendBindlessTables(ShaderBindResourceMap &bindings, CD3DX12_DESCRIPTOR_RANGE1 *ranges,
                                      CD3DX12_ROOT_PARAMETER1 *parameters, u32 &parameter_index);

    //根据bind_res_infos创建根签名，并填充根参数的绑定槽位（_bind_slot）
    void GenerateRootSignature(ID3D12Device *device, ShaderBindResourceMap& bind_res_infos, ComPtr<ID3D12RootSignature> *root_signature, bool is_local_root_signature,Vector<CD3DX12_STATIC_SAMPLER_DESC> static_samplers = {});
}
