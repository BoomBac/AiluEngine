#include "pch.h"
#include "Framework/Common/Log.h"
#include "RHI/DX12/D3DShaderReflectionUtils.h"
#include "RHI/DX12/DescriptorManager.h"

namespace Ailu::RHI::DX12::ShaderReflectionUtils
{
    namespace
    {
        constexpr u32 kMaxRootParameterCount = 32u;

        template<typename TGetBindDescFn>
        void AppendBoundResources(UINT bound_resource_count,
                                  TGetBindDescFn &&get_bind_desc,
                                  ShaderBindResourceMap &bind_res_infos, EShaderStage stages)
        {
            for (UINT index = 0; index < bound_resource_count; ++index)
            {
                D3D12_SHADER_INPUT_BIND_DESC bind_desc{};
                const auto result = get_bind_desc(index, &bind_desc);
                if (FAILED(result))
                {
                    LOG_ERROR("Shader reflection failed at resource {} (HRESULT {:#x})", index, static_cast<u32>(result));
                    throw std::invalid_argument("Shader resource reflection failed");
                }

                if (bind_desc.BindPoint == UINT_MAX || bind_desc.Space == UINT_MAX)
                {
                    throw std::invalid_argument("Shader resource reflection has an invalid register binding");
                }

                std::pair<String, Render::ShaderBindResourceInfo> parsed;
                try
                {
                    parsed = ParseBindResource(bind_desc);
                }
                catch (const std::exception &error)
                {
                    LOG_ERROR("Shader reflection rejected '{}' type={} register={} space={} count={} flags={:#x}: {}",
                              bind_desc.Name ? bind_desc.Name : "<unnamed>", static_cast<u32>(bind_desc.Type), bind_desc.BindPoint,
                              bind_desc.Space, bind_desc.BindCount, bind_desc.uFlags, error.what());
                    throw;
                }
                auto &[name, info] = parsed;
                info._stage_flags = stages;
                auto [entry, inserted] = bind_res_infos.emplace(name, info);
                if (!inserted)
                {
                    auto &previous = entry->second;
                    if (previous._res_type != info._res_type || previous._res_slot != info._res_slot ||
                        previous._register_space != info._register_space || previous._descriptor_count != info._descriptor_count)
                        throw std::invalid_argument("Incompatible shader binding across stages/functions: " + name);
                    previous._stage_flags = static_cast<EShaderStage>(static_cast<u32>(previous._stage_flags) | static_cast<u32>(stages));
                }
            }
        }

        template<typename TGetConstantBufferFn>
        void AppendConstantBuffers(UINT constant_buffer_count,
                                   TGetConstantBufferFn &&get_constant_buffer,
                                   ShaderBindResourceMap &bind_res_infos,
                                   bool apply_cbuffer_bind_flags)
        {
            for (UINT cbuffer_index = 0; cbuffer_index < constant_buffer_count; ++cbuffer_index)
            {
                auto *cbuf = get_constant_buffer(cbuffer_index);
                if (cbuf == nullptr)
                    continue;

                D3D12_SHADER_BUFFER_DESC cbuf_desc{};
                cbuf->GetDesc(&cbuf_desc);
                if (cbuf_desc.Type != D3D_CT_CBUFFER)
                {
                    // 忽略非 cbuffer（比如 RESOURCE_BIND_INFO）
                    continue;
                }
                auto root_cbuf_it = bind_res_infos.find(cbuf_desc.Name);
                if (root_cbuf_it == bind_res_infos.end())
                    continue;

                if (apply_cbuffer_bind_flags)
                    root_cbuf_it->second._bind_flag = Render::ShaderBindResourceInfo::GetBindResourceFlag(cbuf_desc.Name);
                if (cbuf_desc.Size > UINT16_MAX)
                    throw std::invalid_argument("Shader constant buffer exceeds legacy size range");
                if (root_cbuf_it->second._cbuf_size != 0u && root_cbuf_it->second._cbuf_size != cbuf_desc.Size)
                    throw std::invalid_argument(String("Incompatible constant buffer size across shader stages: ") + cbuf_desc.Name);
                root_cbuf_it->second._cbuf_size = static_cast<u16>(cbuf_desc.Size);

                for (UINT variable_index = 0; variable_index < cbuf_desc.Variables; ++variable_index)
                {
                    auto *variable = cbuf->GetVariableByIndex(variable_index);
                    D3D12_SHADER_VARIABLE_DESC variable_desc{};
                    variable->GetDesc(&variable_desc);

                    // ConstantBuffer<T> exposes T as one struct proxy named after the buffer. Its property is the existing root CBV, not a member.
                    if (cbuf_desc.Variables == 1u && variable_desc.StartOffset == 0u && variable_desc.Size <= cbuf_desc.Size &&
                        String(variable_desc.Name) == cbuf_desc.Name)
                    {
                        D3D12_SHADER_TYPE_DESC type_desc{};
                        auto *type = variable->GetType();
                        if (type != nullptr && SUCCEEDED(type->GetDesc(&type_desc)) && type_desc.Class == D3D_SVC_STRUCT)
                            continue;
                    }

                    auto info = ParseBindVariable(variable_desc);
                    info._bind_flag = root_cbuf_it->second._bind_flag;
                    info._p_root_cbuf = &root_cbuf_it->second;
                    const auto [entry, inserted] = bind_res_infos.emplace(variable_desc.Name, info);
                    if (!inserted && !Render::ShaderBindResourceInfo::s_reversed_res_name.contains(variable_desc.Name) &&
                        (entry->second._cbuf_member_offset != info._cbuf_member_offset ||
                        entry->second._p_root_cbuf == nullptr || entry->second._p_root_cbuf->_name != cbuf_desc.Name))
                        throw std::invalid_argument(String("Incompatible shader constant variable: ") + variable_desc.Name);
                }
            }
        }
    }

    std::pair<String, Render::ShaderBindResourceInfo> ParseBindResource(const D3D12_SHADER_INPUT_BIND_DESC &bind_desc)
    {
        if (bind_desc.Name == nullptr || bind_desc.BindPoint == UINT_MAX || bind_desc.Space > UINT16_MAX)
            throw std::invalid_argument("Shader binding name/register/space exceeds legacy adapter range");
        std::pair<String, Render::ShaderBindResourceInfo> ret;
        const auto res_type = bind_desc.Type;
        if (res_type == D3D_SHADER_INPUT_TYPE::D3D_SIT_CBUFFER)
        {
            ret = std::make_pair(bind_desc.Name, Render::ShaderBindResourceInfo{Render::EBindResDescType::kConstBuffer, static_cast<uint16_t>(bind_desc.BindPoint), 255u, bind_desc.Name});
        }
        else if (res_type == D3D_SHADER_INPUT_TYPE::D3D_SIT_TEXTURE)
        {
            const auto texture_type = bind_desc.Dimension == D3D_SRV_DIMENSION_BUFFER || bind_desc.Dimension == D3D_SRV_DIMENSION_BUFFEREX
                ? Render::EBindResDescType::kBuffer : bind_desc.Dimension == D3D_SRV_DIMENSION_TEXTURE3D
                ? Render::EBindResDescType::kTexture3D : bind_desc.Dimension == D3D_SRV_DIMENSION_TEXTURECUBE
                  || bind_desc.Dimension == D3D_SRV_DIMENSION_TEXTURECUBEARRAY
                ? Render::EBindResDescType::kCubeMap
                : Render::EBindResDescType::kTexture2D;
            auto info = Render::ShaderBindResourceInfo{
                texture_type, static_cast<uint16_t>(bind_desc.BindPoint), 255u, bind_desc.Name};
            info._register_space = static_cast<u16>(bind_desc.Space);
            ret = std::make_pair(bind_desc.Name, info);
        }
        else if (res_type == D3D_SHADER_INPUT_TYPE::D3D_SIT_SAMPLER)
        {
            const bool comparison = (bind_desc.uFlags & D3D_SIF_COMPARISON_SAMPLER) != 0u;
            const bool material_samplers = String(bind_desc.Name) == "g_material_samplers";
            if ((material_samplers && comparison) || (!material_samplers && bind_desc.Space == 0u && bind_desc.BindPoint < 8u &&
                                                    comparison != (bind_desc.BindPoint == 6u)))
                throw std::invalid_argument(String("Shader sampler comparison mode conflicts with the fixed sampler ABI: ") + bind_desc.Name);
            ret = std::make_pair(bind_desc.Name, Render::ShaderBindResourceInfo{Render::EBindResDescType::kSampler, static_cast<uint16_t>(bind_desc.BindPoint), 255u, bind_desc.Name});
            ret.second._register_space = static_cast<u16>(bind_desc.Space);
        }
        else if (res_type == D3D_SHADER_INPUT_TYPE::D3D_SIT_STRUCTURED || res_type == D3D_SHADER_INPUT_TYPE::D3D_SIT_BYTEADDRESS)
        {
            auto info = Render::ShaderBindResourceInfo{Render::EBindResDescType::kBuffer, static_cast<uint16_t>(bind_desc.BindPoint), 255u, bind_desc.Name};
            info._register_space = static_cast<u16>(bind_desc.Space);
            ret = std::make_pair(bind_desc.Name, info);
        }
        else if (res_type == D3D_SHADER_INPUT_TYPE::D3D_SIT_UAV_RWSTRUCTURED || res_type == D3D_SHADER_INPUT_TYPE::D3D_SIT_UAV_APPEND_STRUCTURED || res_type == D3D_SHADER_INPUT_TYPE::D3D_SIT_UAV_CONSUME_STRUCTURED || res_type == D3D_SHADER_INPUT_TYPE::D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER || res_type == D3D_SHADER_INPUT_TYPE::D3D_SIT_UAV_RWBYTEADDRESS)
        {
            auto info = Render::ShaderBindResourceInfo{Render::EBindResDescType::kRWBuffer, static_cast<uint16_t>(bind_desc.BindPoint), 255u, bind_desc.Name};
            info._register_space = static_cast<u16>(bind_desc.Space);
            ret = std::make_pair(bind_desc.Name, info);
        }
        else if (res_type == D3D_SHADER_INPUT_TYPE::D3D_SIT_UAV_RWTYPED)
        {
            const auto type = bind_desc.Dimension == D3D_SRV_DIMENSION_BUFFER ? Render::EBindResDescType::kRWBuffer :
                              bind_desc.Dimension == D3D_SRV_DIMENSION_TEXTURE3D ? Render::EBindResDescType::kRWTexture3D :
                                                                                 Render::EBindResDescType::kUAVTexture2D;
            ret = std::make_pair(bind_desc.Name, Render::ShaderBindResourceInfo{type, bind_desc.BindPoint, 255u, bind_desc.Name});
        }
        else if (res_type == D3D_SHADER_INPUT_TYPE::D3D_SIT_RTACCELERATIONSTRUCTURE)
        {
            ret = std::make_pair(bind_desc.Name, Render::ShaderBindResourceInfo{Render::EBindResDescType::kAccelerationStructure, static_cast<uint16_t>(bind_desc.BindPoint), 255u, bind_desc.Name});
        }
        else
        {
            throw std::invalid_argument(String("Unsupported shader input type: ") + bind_desc.Name);
        }
        ret.second._res_slot = bind_desc.BindPoint;
        ret.second._register_space = static_cast<u16>(bind_desc.Space);
        ret.second._descriptor_count = bind_desc.BindCount;
        const String name = bind_desc.Name;
        if (name == "g_material_samplers") ret.second._descriptor_count = D3DDescriptorMgr::kSamplerCapacity;
        else if (name == "g_bindless_texture2d" || name == "g_bindless_buffer")
            ret.second._descriptor_count = GPUVisibleDescriptorAllocator::kBindlessSRVCapacity;
        else if (name == "g_bindless_rw_texture2d" || name == "g_bindless_rw_buffer")
            ret.second._descriptor_count = GPUVisibleDescriptorAllocator::kBindlessUAVCapacity;
        else if (bind_desc.BindCount != 1u)
            throw std::invalid_argument("Ordinary shader descriptor arrays are unsupported by the legacy binding adapter: " + name);
        if (bind_desc.BindCount != 0u && bind_desc.BindCount != UINT_MAX && bind_desc.BindCount != ret.second._descriptor_count)
            throw std::invalid_argument("Shader bindless array count conflicts with the fixed table capacity: " + name);
        return ret;
    }

    Render::ShaderBindResourceInfo ParseBindVariable(const D3D12_SHADER_VARIABLE_DESC &desc)
    {
        if (desc.StartOffset > UINT16_MAX || desc.Size > UINT16_MAX)
            throw std::invalid_argument("Shader variable exceeds legacy constant offset/size range");
        const auto offset = static_cast<u16>(desc.StartOffset);
        const auto size = static_cast<u16>(desc.Size);
        u32 variable_info = 0u;
        variable_info |= offset;
        variable_info <<= 16;
        variable_info |= size;

        auto value_type = Render::EBindResDescType::kCBufferAttribute;
        if (size == 4)
            value_type = static_cast<Render::EBindResDescType>(Render::EBindResDescType::kCBufferFloat | value_type);
        else if (size == 16 || size == 12 || size == 8)
            value_type = static_cast<Render::EBindResDescType>(Render::EBindResDescType::kCBufferFloats | value_type);
        else if (size == 64)
            value_type = static_cast<Render::EBindResDescType>(Render::EBindResDescType::kCBufferMatrix | value_type);

        return Render::ShaderBindResourceInfo{value_type, variable_info, 255u, desc.Name};
    }

    void AppendShaderResources(ID3D12ShaderReflection *reflection,
                               ShaderBindResourceMap &bind_res_infos,
                               bool apply_cbuffer_bind_flags, EShaderStage stages)
    {
        if (reflection == nullptr)
            return;

        D3D12_SHADER_DESC desc{};
        reflection->GetDesc(&desc);
        AppendBoundResources(desc.BoundResources,
                             [reflection](UINT index, D3D12_SHADER_INPUT_BIND_DESC *bind_desc)
                             {
                                 return reflection->GetResourceBindingDesc(index, bind_desc);
                             },
                             bind_res_infos, stages);
        AppendConstantBuffers(desc.ConstantBuffers,
                              [reflection](UINT index)
                              {
                                  return reflection->GetConstantBufferByIndex(index);
                              },
                              bind_res_infos,
                              apply_cbuffer_bind_flags);
    }

    void AppendFunctionResources(ID3D12FunctionReflection *reflection,
                                 ShaderBindResourceMap &bind_res_infos,
                                 bool apply_cbuffer_bind_flags)
    {
        if (reflection == nullptr)
            return;

        D3D12_FUNCTION_DESC desc{};
        reflection->GetDesc(&desc);
        AppendBoundResources(desc.BoundResources,
                             [reflection](UINT index, D3D12_SHADER_INPUT_BIND_DESC *bind_desc)
                             {
                                 return reflection->GetResourceBindingDesc(index, bind_desc);
                             },
                             bind_res_infos, static_cast<EShaderStage>(static_cast<u32>(EShaderStage::kRayGen) |
                                 static_cast<u32>(EShaderStage::kHit) | static_cast<u32>(EShaderStage::kMiss) | static_cast<u32>(EShaderStage::kCallable)));
        for (auto& res : bind_res_infos)
        {
            if (res.second._register_space == 1)
                res.second._bind_flag |= Render::ShaderBindResourceInfo::kBindFlagLocal;
        }
        AppendConstantBuffers(desc.ConstantBuffers,
                              [reflection](UINT index)
                              {
                                  return reflection->GetConstantBufferByIndex(index);
                              },
                              bind_res_infos,
                              apply_cbuffer_bind_flags);
    }

    void AppendLibraryResources(ID3D12LibraryReflection *reflection,
                                ShaderBindResourceMap &bind_res_infos,
                                bool apply_cbuffer_bind_flags)
    {
        if (reflection == nullptr)
            return;

        D3D12_LIBRARY_DESC desc{};
        reflection->GetDesc(&desc);
        for (UINT function_index = 0; function_index < desc.FunctionCount; ++function_index)
        {
            auto *function = reflection->GetFunctionByIndex(function_index);
            D3D12_FUNCTION_DESC function_desc{};
            if (function == nullptr || FAILED(function->GetDesc(&function_desc)))
                throw std::invalid_argument("Cannot inspect a DXR library function binding owner");
            const auto shader_type = D3D12_SHVER_GET_TYPE(function_desc.Version);
            // Shared includes may contain separate Compute/Graphics entry points. Their bindings do not belong to this DXR pipeline.
            if (shader_type != D3D12_SHVER_LIBRARY &&
                (shader_type < D3D12_SHVER_RAY_GENERATION_SHADER || shader_type > D3D12_SHVER_CALLABLE_SHADER))
                continue;
            AppendFunctionResources(function, bind_res_infos, apply_cbuffer_bind_flags);
        }
    }

    void ValidateRootBindings(const ShaderBindResourceMap &bind_res_infos, bool graphics)
    {
        const auto layout = Render::BuildResourceBindingLayout(bind_res_infos);
        u32 root_count = static_cast<u32>(layout._push_constants.size());
        for (const auto &[name, info] : bind_res_infos)
        {
            if (info._res_type & Render::EBindResDescType::kCBufferAttribute)
                continue;
            if (info._descriptor_count == 0u || info._stage_flags == EShaderStage::kNone)
                throw std::invalid_argument("Shader binding has an empty count/stage mask: " + name);
            if (info._res_type == Render::EBindResDescType::kSampler && name != "g_material_samplers")
            {
                if (info._register_space != 0u || info._res_slot >= 8u || info._descriptor_count != 1u)
                    throw std::invalid_argument("Unsupported static sampler binding: " + name);
                continue;
            }
            const bool bindless = name == "g_material_samplers" || name == "g_bindless_texture2d" || name == "g_bindless_buffer" ||
                                  name == "g_bindless_rw_texture2d" || name == "g_bindless_rw_buffer";
            if (bindless)
            {
                const bool sampler = name == "g_material_samplers";
                const bool buffer = name == "g_bindless_buffer" || name == "g_bindless_rw_buffer";
                const bool writable = name == "g_bindless_rw_texture2d" || name == "g_bindless_rw_buffer";
                const auto expected_type = sampler ? Render::EBindResDescType::kSampler :
                    buffer ? (writable ? Render::EBindResDescType::kRWBuffer : Render::EBindResDescType::kBuffer) :
                             (writable ? Render::EBindResDescType::kUAVTexture2D : Render::EBindResDescType::kTexture2D);
                const u32 expected_space = sampler ? 11u : buffer ? 9u : 8u;
                const u32 expected_count = sampler ? D3DDescriptorMgr::kSamplerCapacity : writable ?
                    GPUVisibleDescriptorAllocator::kBindlessUAVCapacity : GPUVisibleDescriptorAllocator::kBindlessSRVCapacity;
                if (info._res_type != expected_type || info._res_slot != 0u || info._register_space != expected_space ||
                    info._descriptor_count != expected_count)
                    throw std::invalid_argument("Shader bindless declaration conflicts with the fixed shader ABI: " + name);
            }
            else if (info._descriptor_count != 1u)
                throw std::invalid_argument("Ordinary shader descriptor arrays are unsupported: " + name);
            if (graphics && info._res_type == Render::EBindResDescType::kConstBuffer)
            {
                u32 expected_register = UINT_MAX;
                if (name == Render::RenderConstants::kCBufNamePrimitiveDraw || name == Render::RenderConstants::kCBufNamePerObject) expected_register = 0u;
                else if (name == Render::RenderConstants::kCBufNamePerMaterial) expected_register = 1u;
                else if (name == Render::RenderConstants::kCBufNamePerScene) expected_register = 2u;
                else if (name == Render::RenderConstants::kCBufNamePerCamera) expected_register = 3u;
                if (expected_register == UINT_MAX || info._res_slot != expected_register || info._register_space != 0u)
                    throw std::invalid_argument("Graphics constant buffer conflicts with the fixed shader ABI: " + name);
            }
            if (info._push_constant_size != 0u &&
                (name != Render::RenderConstants::kCBufNamePrimitiveDraw || info._push_constant_size != 16u))
                throw std::invalid_argument("Unsupported legacy root constant binding: " + name);
            if (info._push_constant_size == 0u)
                ++root_count;
        }
        if (root_count > kMaxRootParameterCount)
            throw std::invalid_argument("Shader binding exceeds the 32 root parameter adapter limit");
        // Existing signatures expose all stages. Stage-disjoint aliases need distinct native visibility before they can be supported.
        auto native_layout = layout;
        for (auto &binding : native_layout._bindings) binding._stages = EShaderStage::kAll;
        for (auto &range : native_layout._push_constants) range._stages = EShaderStage::kAll;
        if (const char *error = ValidateBindingLayout(native_layout))
            throw std::invalid_argument(String("Unsupported native root binding overlap: ") + error);
    }

    void ValidateNativeBindingLayout(const Vector<u8> &serialized_signature, const ShaderBindResourceMap &bind_res_infos,
                                     const Vector<CD3DX12_STATIC_SAMPLER_DESC> &static_samplers, D3D12_ROOT_SIGNATURE_FLAGS expected_flags)
    {
        ValidateRootBindings(bind_res_infos);
        ComPtr<ID3D12VersionedRootSignatureDeserializer> deserializer;
        if (serialized_signature.empty() || FAILED(D3D12CreateVersionedRootSignatureDeserializer(serialized_signature.data(),
            serialized_signature.size(), IID_PPV_ARGS(deserializer.GetAddressOf()))))
            throw std::invalid_argument("Shader binding layout has an invalid native root signature blob");
        const D3D12_VERSIONED_ROOT_SIGNATURE_DESC *converted = nullptr;
        if (FAILED(deserializer->GetRootSignatureDescAtVersion(D3D_ROOT_SIGNATURE_VERSION_1_1, &converted)) || converted == nullptr)
            throw std::invalid_argument("Cannot decode native root signature binding layout");
        const auto &native = converted->Desc_1_1;
        if (native.Flags != expected_flags)
            throw std::invalid_argument("Native root signature flags conflict with the pipeline binding ABI");
        const bool version_1_1 = deserializer->GetUnconvertedRootSignatureDesc()->Version == D3D_ROOT_SIGNATURE_VERSION_1_1;
        Vector<bool> used_parameters(native.NumParameters, false);
        for (const auto &[name, info] : bind_res_infos)
        {
            if (info._res_type & Render::EBindResDescType::kCBufferAttribute)
                continue;
            const auto denied = [&](EShaderStage stage, D3D12_ROOT_SIGNATURE_FLAGS flag)
            { return (info._stage_flags & stage) != EShaderStage::kNone && (native.Flags & flag) != 0; };
            if (denied(EShaderStage::kVertex, D3D12_ROOT_SIGNATURE_FLAG_DENY_VERTEX_SHADER_ROOT_ACCESS) ||
                denied(EShaderStage::kPixel, D3D12_ROOT_SIGNATURE_FLAG_DENY_PIXEL_SHADER_ROOT_ACCESS) ||
                denied(EShaderStage::kGeometry, D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS) ||
                denied(EShaderStage::kHull, D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS) ||
                denied(EShaderStage::kDomain, D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS) ||
                denied(EShaderStage::kMesh, D3D12_ROOT_SIGNATURE_FLAG_DENY_MESH_SHADER_ROOT_ACCESS) ||
                denied(EShaderStage::kAmplification, D3D12_ROOT_SIGNATURE_FLAG_DENY_AMPLIFICATION_SHADER_ROOT_ACCESS))
                throw std::invalid_argument("Native root signature denies a reflected shader stage: " + name);
            if (info._res_type == Render::EBindResDescType::kSampler && name != "g_material_samplers")
            {
                const auto sampler = std::find_if(static_samplers.begin(), static_samplers.end(), [&](const auto &entry)
                { return entry.ShaderRegister == info._res_slot && entry.RegisterSpace == info._register_space; });
                if (sampler == static_samplers.end())
                    throw std::invalid_argument("Reflected static sampler is absent from the native palette: " + name);
                continue;
            }
            const auto reject = [&]() { throw std::invalid_argument("Reflection does not match native root parameter: " + name); };
            if (info._bind_slot >= native.NumParameters || used_parameters[info._bind_slot]) reject();
            used_parameters[info._bind_slot] = true;
            const auto &parameter = native.pParameters[info._bind_slot];
            if (parameter.ShaderVisibility != D3D12_SHADER_VISIBILITY_ALL) reject();
            if (info._push_constant_size != 0u)
            {
                if (parameter.ParameterType != D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS ||
                    parameter.Constants.ShaderRegister != info._res_slot || parameter.Constants.RegisterSpace != info._register_space ||
                    parameter.Constants.Num32BitValues != info._push_constant_size / 4u) reject();
                continue;
            }
            if (info._res_type == Render::EBindResDescType::kConstBuffer)
            {
                if (parameter.ParameterType != D3D12_ROOT_PARAMETER_TYPE_CBV || parameter.Descriptor.ShaderRegister != info._res_slot ||
                    parameter.Descriptor.RegisterSpace != info._register_space ||
                    (version_1_1 && parameter.Descriptor.Flags != D3D12_ROOT_DESCRIPTOR_FLAG_NONE)) reject();
                continue;
            }
            if (parameter.ParameterType != D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE || parameter.DescriptorTable.NumDescriptorRanges != 1u)
                reject();
            const auto &range = parameter.DescriptorTable.pDescriptorRanges[0];
            const auto range_type = info._res_type == Render::EBindResDescType::kSampler ? D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER :
                info._res_type == Render::EBindResDescType::kRWBuffer || info._res_type == Render::EBindResDescType::kUAVTexture2D ||
                info._res_type == Render::EBindResDescType::kRWTexture3D ? D3D12_DESCRIPTOR_RANGE_TYPE_UAV : D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            const bool bindless = name == "g_material_samplers" || name == "g_bindless_texture2d" || name == "g_bindless_buffer" ||
                                  name == "g_bindless_rw_texture2d" || name == "g_bindless_rw_buffer";
            const auto range_flags = range_type == D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER ? D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE :
                bindless ? D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE :
                           D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;
            if (range.RangeType != range_type || range.BaseShaderRegister != info._res_slot || range.RegisterSpace != info._register_space ||
                range.NumDescriptors != info._descriptor_count || (version_1_1 && range.Flags != range_flags) ||
                (range.OffsetInDescriptorsFromTableStart != 0u && range.OffsetInDescriptorsFromTableStart != D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND)) reject();
        }
        if (std::find(used_parameters.begin(), used_parameters.end(), false) != used_parameters.end())
            throw std::invalid_argument("Native root signature contains a parameter absent from reflection");
        if (native.NumStaticSamplers != static_samplers.size())
            throw std::invalid_argument("Native root signature has a different static sampler count");
        for (u32 index = 0u; index < native.NumStaticSamplers; ++index)
        {
            const auto &actual = native.pStaticSamplers[index];
            const auto &expected = static_samplers[index];
            if (actual.Filter != expected.Filter || actual.AddressU != expected.AddressU || actual.AddressV != expected.AddressV ||
                actual.AddressW != expected.AddressW || actual.MipLODBias != expected.MipLODBias || actual.MaxAnisotropy != expected.MaxAnisotropy ||
                actual.ComparisonFunc != expected.ComparisonFunc || actual.BorderColor != expected.BorderColor || actual.MinLOD != expected.MinLOD ||
                actual.MaxLOD != expected.MaxLOD || actual.ShaderRegister != expected.ShaderRegister || actual.RegisterSpace != expected.RegisterSpace ||
                actual.ShaderVisibility != expected.ShaderVisibility)
                throw std::invalid_argument("Native root signature conflicts with its static sampler palette");
        }
    }

    void AppendBindlessTables(ShaderBindResourceMap &bind_res_infos, CD3DX12_DESCRIPTOR_RANGE1 *ranges,
                              CD3DX12_ROOT_PARAMETER1 *root_parameters, u32 &root_param_index)
    {
        const auto append_bindless_table = [&](const char* resource_name, D3D12_DESCRIPTOR_RANGE_TYPE range_type, u32 capacity)
        {
            auto bindless_it = std::find_if(bind_res_infos.begin(), bind_res_infos.end(), [resource_name](auto it) -> bool
            {
                return it.second._name == resource_name;
            });
            if (bindless_it == bind_res_infos.end())
                return;

            if (root_param_index >= kMaxRootParameterCount) throw std::invalid_argument("Too many root parameters");
            ranges[root_param_index].Init(range_type,
                                          capacity,
                                          bindless_it->second._res_slot,
                                          bindless_it->second._register_space,
                                          range_type == D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER ? D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE :
                                          D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);
            root_parameters[root_param_index].InitAsDescriptorTable(1, &ranges[root_param_index]);
            bindless_it->second._bind_slot = root_param_index++;
        };

        append_bindless_table("g_material_samplers", D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, D3DDescriptorMgr::kSamplerCapacity);
        append_bindless_table("g_bindless_texture2d", D3D12_DESCRIPTOR_RANGE_TYPE_SRV, GPUVisibleDescriptorAllocator::kBindlessSRVCapacity);
        append_bindless_table("g_bindless_buffer", D3D12_DESCRIPTOR_RANGE_TYPE_SRV, GPUVisibleDescriptorAllocator::kBindlessSRVCapacity);
        append_bindless_table("g_bindless_rw_texture2d", D3D12_DESCRIPTOR_RANGE_TYPE_UAV, GPUVisibleDescriptorAllocator::kBindlessUAVCapacity);
        append_bindless_table("g_bindless_rw_buffer", D3D12_DESCRIPTOR_RANGE_TYPE_UAV, GPUVisibleDescriptorAllocator::kBindlessUAVCapacity);
    }

    void GenerateRootSignature(ID3D12Device *device, ShaderBindResourceMap& bind_res_infos, ComPtr<ID3D12RootSignature> *root_signature, bool is_local_root_signature,Vector<CD3DX12_STATIC_SAMPLER_DESC> static_samplers)
    {
        ValidateRootBindings(bind_res_infos);
            auto create_root_signature = [&bind_res_infos](ID3D12Device *device, bool is_local, u32 root_parameter_count, const CD3DX12_ROOT_PARAMETER1 *root_parameters, ComPtr<ID3D12RootSignature> *rootSig,
            u32 static_sampler_count = 0, const CD3DX12_STATIC_SAMPLER_DESC* static_samplers = nullptr){
            CD3DX12_VERSIONED_ROOT_SIGNATURE_DESC rootSignatureDesc;
            rootSignatureDesc.Init_1_1(root_parameter_count, root_parameters, static_sampler_count, static_samplers, D3D12_ROOT_SIGNATURE_FLAG_NONE);
            rootSignatureDesc.Desc_1_1.Flags = is_local ? D3D12_ROOT_SIGNATURE_FLAG_LOCAL_ROOT_SIGNATURE : D3D12_ROOT_SIGNATURE_FLAG_NONE;
            ComPtr<ID3DBlob> signature;
            ComPtr<ID3DBlob> error;

            HRESULT hr = D3DX12SerializeVersionedRootSignature(&rootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &error);
            if (FAILED(hr))
            {
                LOG_ERROR("Failed to serialize root signature: {}", error ? static_cast<const char *>(error->GetBufferPointer()) : "Unknown error");
                throw std::runtime_error("Failed to serialize root signature");
            }

            const auto *begin = static_cast<const u8 *>(signature->GetBufferPointer());
            Vector<CD3DX12_STATIC_SAMPLER_DESC> expected_samplers;
            if (static_sampler_count != 0u) expected_samplers.assign(static_samplers, static_samplers + static_sampler_count);
            ValidateNativeBindingLayout(Vector<u8>(begin, begin + signature->GetBufferSize()), bind_res_infos, expected_samplers,
                is_local ? D3D12_ROOT_SIGNATURE_FLAG_LOCAL_ROOT_SIGNATURE : D3D12_ROOT_SIGNATURE_FLAG_NONE);
            hr = device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(), IID_PPV_ARGS(rootSig->GetAddressOf()));
            if (FAILED(hr))
            {
                LOG_ERROR("Failed to create root signature, hr = 0x{:08X}", static_cast<u32>(hr));
                throw std::runtime_error("Failed to create root signature");
            }

        };

        CD3DX12_DESCRIPTOR_RANGE1 ranges[kMaxRootParameterCount]{};
        CD3DX12_ROOT_PARAMETER1 rootParameters[kMaxRootParameterCount]{};
        u32 root_param_index = 0;
        auto assert_capacity = [](u32 index)
        {
            AL_ASSERT_MSG(index < kMaxRootParameterCount, "GenerateRootSignature root parameter count exceeds 32");
        };

        AppendBindlessTables(bind_res_infos, ranges, rootParameters, root_param_index);
        for (auto it = bind_res_infos.begin(); it != bind_res_infos.end(); it++)
        {
            auto &desc = it->second;
            if (desc._name == "g_material_samplers" || desc._name == "g_bindless_texture2d" || desc._name == "g_bindless_buffer" || desc._name == "g_bindless_rw_texture2d" || desc._name == "g_bindless_rw_buffer")
                continue;
            switch (desc._res_type)
            {
                case Render::EBindResDescType::kTexture2D:
                case Render::EBindResDescType::kCubeMap:
                case Render::EBindResDescType::kTexture3D:
                case Render::EBindResDescType::kBuffer:
                case Render::EBindResDescType::kAccelerationStructure:
                {
                    assert_capacity(root_param_index);
                    ranges[root_param_index].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, desc._res_slot, desc._register_space, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);
                    rootParameters[root_param_index].InitAsDescriptorTable(1, &ranges[root_param_index]);
                    desc._bind_slot = root_param_index++;
                }
                break;
                case Render::EBindResDescType::kUAVTexture2D:
                case Render::EBindResDescType::kRWTexture3D:
                case Render::EBindResDescType::kRWBuffer:
                {
                    assert_capacity(root_param_index);
                    ranges[root_param_index].Init(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, desc._res_slot, desc._register_space, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);
                    rootParameters[root_param_index].InitAsDescriptorTable(1, &ranges[root_param_index]);
                    desc._bind_slot = root_param_index++;
                }
                break;
                case Render::EBindResDescType::kConstBuffer:
                {
                    assert_capacity(root_param_index);
                    rootParameters[root_param_index].InitAsConstantBufferView(desc._res_slot, desc._register_space);
                    desc._bind_slot = root_param_index++;
                }
            default:
                break;
            }
        }
        
        if (static_samplers.size())
            create_root_signature(device, is_local_root_signature, root_param_index, rootParameters, root_signature, static_cast<u32>(static_samplers.size()), static_samplers.data());
        else
            create_root_signature(device, is_local_root_signature, root_param_index, rootParameters, root_signature);
    }
}
