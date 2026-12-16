#pragma once
#include <d3dx12.h>

#include "RHI/DX12/D3DShaderReflectionUtils.h"
#include "RhiFramePoolValidation.h"
#include <array>

namespace Ailu::Tests
{
    template<typename Check, typename Reject>
    void ValidateBindingNativeSchema(const Check &check, const Reject &rejects)
    {
        using namespace Render;
        namespace dx = RHI::DX12;
        using Microsoft::WRL::ComPtr;
        const auto serialize = [](const D3D12_VERSIONED_ROOT_SIGNATURE_DESC &desc)
        {
            ComPtr<ID3DBlob> blob, errors;
            const auto result = D3D12SerializeVersionedRootSignature(&desc, &blob, &errors);
            if (FAILED(result))
                throw std::runtime_error(errors ? static_cast<const char *>(errors->GetBufferPointer()) : "Schema fixture serialization failed");
            const auto *begin = static_cast<const u8 *>(blob->GetBufferPointer());
            return Vector<u8>(begin, begin + blob->GetBufferSize());
        };
        ShaderReflectionResourceMap reflection;
        reflection.emplace("_TextureA", ShaderBindResourceInfo{EBindResDescType::kTexture2D, 0, 0, "_TextureA"});
        reflection.emplace("_TextureB", ShaderBindResourceInfo{EBindResDescType::kTexture2D, 1, 1, "_TextureB"});
        std::array<D3D12_DESCRIPTOR_RANGE1, 3> ranges;
        std::array<D3D12_ROOT_PARAMETER1, 3> parameters{};
        for (unsigned index = 0; index < ranges.size(); ++index)
        {
            ranges[index] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, index, 0, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE, 0};
            parameters[index].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            parameters[index].DescriptorTable = {1, &ranges[index]};
        }
        D3D12_VERSIONED_ROOT_SIGNATURE_DESC desc{};
        desc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
        desc.Desc_1_1.NumParameters = 2;
        desc.Desc_1_1.pParameters = parameters.data();
        auto blob = serialize(desc);
        dx::ShaderReflectionUtils::ValidateNativeBindingLayout(blob, reflection, {});
        check(true, "BIND-01 native root blob matches exact reflection root slots and descriptor schema");
        desc.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        const auto changed_flags = serialize(desc);
        rejects([&] { dx::ShaderReflectionUtils::ValidateNativeBindingLayout(changed_flags, reflection, {}); },
                "BIND-02 native pipeline flags tampering rejects");
        reflection.at("_TextureA")._stage_flags = RHI::EShaderStage::kPixel;
        desc.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_DENY_PIXEL_SHADER_ROOT_ACCESS;
        const auto denied_stage = serialize(desc);
        rejects([&] { dx::ShaderReflectionUtils::ValidateNativeBindingLayout(denied_stage, reflection, {}, desc.Desc_1_1.Flags); },
                "BIND-02 native deny flag cannot remove reflected active pixel visibility");
        reflection.at("_TextureA")._stage_flags = RHI::EShaderStage::kAll;
        desc.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;
        auto swapped = reflection;
        swapped.at("_TextureA")._bind_slot = 1;
        swapped.at("_TextureB")._bind_slot = 0;
        rejects([&] { dx::ShaderReflectionUtils::ValidateNativeBindingLayout(blob, swapped, {}); },
                "BIND-02 native same-type root slot swap rejects despite valid abstract layout");
        for (unsigned mutation = 0; mutation < 6; ++mutation)
        {
            const auto original_range = ranges[1];
            const auto original_parameter = parameters[1];
            if (mutation == 0) ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
            if (mutation == 1) ranges[1].NumDescriptors = 2;
            if (mutation == 2) ranges[1].RegisterSpace = 3;
            if (mutation == 3) ranges[1].BaseShaderRegister = 7;
            if (mutation == 4) ranges[1].Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE;
            if (mutation == 5)
            {
                parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
                parameters[1].Descriptor = {1, 0, D3D12_ROOT_DESCRIPTOR_FLAG_NONE};
            }
            const auto changed = serialize(desc);
            rejects([&] { dx::ShaderReflectionUtils::ValidateNativeBindingLayout(changed, reflection, {}); },
                    "BIND-02 native range type count space register flags or root-kind tampering rejects");
            ranges[1] = original_range;
            parameters[1] = original_parameter;
        }
        for (const auto count : {1u, 3u})
        {
            desc.Desc_1_1.NumParameters = count;
            const auto changed = serialize(desc);
            rejects([&] { dx::ShaderReflectionUtils::ValidateNativeBindingLayout(changed, reflection, {}); },
                    "BIND-02 native extra or missing root parameter rejects");
        }
        desc.Desc_1_1.NumParameters = 2;
        CD3DX12_STATIC_SAMPLER_DESC palette(0);
        desc.Desc_1_1.NumStaticSamplers = 1;
        desc.Desc_1_1.pStaticSamplers = &palette;
        const Vector<CD3DX12_STATIC_SAMPLER_DESC> expected_palette{palette};
        dx::ShaderReflectionUtils::ValidateNativeBindingLayout(serialize(desc), reflection, expected_palette);
        check(true, "BIND-01 native static sampler palette matches exact expected state");
        palette.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        const auto changed_palette = serialize(desc);
        rejects([&] { dx::ShaderReflectionUtils::ValidateNativeBindingLayout(changed_palette, reflection, expected_palette); },
                "BIND-02 native static sampler palette address tampering rejects");
        desc.Desc_1_1.NumStaticSamplers = 0;
        desc.Desc_1_1.pStaticSamplers = nullptr;
        reflection.clear();
        const auto &name = RenderConstants::kCBufNamePrimitiveDraw;
        ShaderBindResourceInfo root_constants{EBindResDescType::kConstBuffer, 0, 0, name};
        root_constants._push_constant_size = 16;
        reflection.emplace(name, root_constants);
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[0].Constants = {0, 0, 4};
        desc.Desc_1_1.NumParameters = 1;
        dx::ShaderReflectionUtils::ValidateNativeBindingLayout(serialize(desc), reflection, {});
        check(true, "BIND-01 native push constant byte count matches reflected root DWORDs");
        parameters[0].Constants.Num32BitValues = 3;
        const auto changed_constants = serialize(desc);
        rejects([&] { dx::ShaderReflectionUtils::ValidateNativeBindingLayout(changed_constants, reflection, {}); },
                "BIND-02 native push constant DWORD mismatch rejects");
        rejects([&] { dx::ShaderReflectionUtils::ValidateNativeBindingLayout({}, reflection, {}); }, "BIND-02 empty native root blob rejects");
    }
}
