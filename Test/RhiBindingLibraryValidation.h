#pragma once

#include <fstream>
#include "RhiFramePoolValidation.h"
#include "RHI/DX12/D3DShaderReflectionUtils.h"
#include "Packages/dxc/inc/dxcapi.h"
#include <array>
#include <cstring>

namespace Ailu::Tests
{
    inline void RunBindingLibraryValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        namespace dx = RHI::DX12;
        using Microsoft::WRL::ComPtr;
        std::ofstream observations(directory / "binding-library.csv");
        observations << "case,check,result\n";
        u32 checks = 0;
        const auto check = [&](bool valid, const char *name)
        {
            observations << name << ',' << ++checks << ',' << (valid ? "PASS" : "FAIL") << '\n' << std::flush;
            RequirePool(valid, name);
        };
        auto *module = GetModuleHandleW(L"dxcompiler.dll");
        const auto create_instance = module ? reinterpret_cast<DxcCreateInstanceProc>(GetProcAddress(module, "DxcCreateInstance")) : nullptr;
        check(create_instance != nullptr, "BIND library uses the already loaded production DXC module");
        ComPtr<IDxcUtils> utils;
        ComPtr<IDxcCompiler3> compiler;
        check(SUCCEEDED(create_instance(CLSID_DxcUtils, IID_PPV_ARGS(&utils))) &&
              SUCCEEDED(create_instance(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler))), "BIND library creates actual DXC compiler and reflection utilities");
        const auto compile = [&](const char *source, const char *name)
        {
            std::ofstream(directory / (std::string(name) + ".hlsl")) << source;
            DxcBuffer buffer{source, std::strlen(source), DXC_CP_UTF8};
            std::array<const wchar_t *, 7> arguments{L"-T", L"lib_6_3", L"-HV", L"2021", L"-Zi", L"-Od", L"-Qembed_debug"};
            ComPtr<IDxcResult> result;
            check(SUCCEEDED(compiler->Compile(&buffer, arguments.data(), static_cast<UINT32>(arguments.size()), nullptr, IID_PPV_ARGS(&result))),
                  "BIND library actual lib_6_3 compiler invocation succeeds");
            HRESULT status = E_FAIL;
            result->GetStatus(&status);
            ComPtr<IDxcBlobUtf8> diagnostics;
            result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&diagnostics), nullptr);
            if (diagnostics && diagnostics->GetStringLength())
                std::ofstream(directory / (std::string(name) + "-compiler.log")) << diagnostics->GetStringPointer();
            check(SUCCEEDED(status), "BIND library HLSL compiles successfully");
            ComPtr<IDxcBlob> reflection_blob;
            check(SUCCEEDED(result->GetOutput(DXC_OUT_REFLECTION, IID_PPV_ARGS(&reflection_blob), nullptr)) && reflection_blob,
                  "BIND library compiler returns actual serialized library reflection");
            DxcBuffer reflection_buffer{reflection_blob->GetBufferPointer(), reflection_blob->GetBufferSize(), 0};
            ComPtr<ID3D12LibraryReflection> reflection;
            check(SUCCEEDED(utils->CreateReflection(&reflection_buffer, IID_PPV_ARGS(&reflection))), "BIND library actual reflection blob decodes");
            return reflection;
        };
        constexpr const char *kMixedLibrary = R"(struct M10RayConstants { uint4 _Value; };
ConstantBuffer<M10RayConstants> _M10RayConstants : register(b1, space3);
RWByteAddressBuffer _M10RayOutput : register(u0, space2);
RWTexture2D<float4> _M10ComputeOnly;
[numthreads(1,1,1)] void ComputeOnly(uint3 id : SV_DispatchThreadID)
{
    _M10ComputeOnly[id.xy] = float4(1,2,3,4);
}
[shader("raygeneration")] void RayEntry()
{
    _M10RayOutput.Store(0, _M10RayConstants._Value.x);
}
)";
        const auto library = compile(kMixedLibrary, "BindingMixedLibrary");
        D3D12_LIBRARY_DESC library_desc{};
        check(SUCCEEDED(library->GetDesc(&library_desc)), "BIND library function inventory is readable");
        std::ofstream functions(directory / "binding-library-functions.csv");
        functions << "name,version,shader_type,parameter_count,resource,register,space,count\n";
        bool compute_entry = false, compute_resource = false, compute_unregistered = false, ray_entry = false;
        for (UINT index = 0; index < library_desc.FunctionCount; ++index)
        {
            auto *function = library->GetFunctionByIndex(index);
            D3D12_FUNCTION_DESC desc{};
            check(function && SUCCEEDED(function->GetDesc(&desc)), "BIND library reads native function owner metadata");
            const auto shader_type = D3D12_SHVER_GET_TYPE(desc.Version);
            compute_entry |= shader_type == D3D12_SHVER_COMPUTE_SHADER;
            ray_entry |= shader_type == D3D12_SHVER_RAY_GENERATION_SHADER;
            for (UINT resource = 0; resource < desc.BoundResources; ++resource)
            {
                D3D12_SHADER_INPUT_BIND_DESC binding{};
                check(SUCCEEDED(function->GetResourceBindingDesc(resource, &binding)), "BIND library reads native per-function resource mapping");
                functions << '"' << desc.Name << "\"," << desc.Version << ',' << shader_type << ',' << desc.FunctionParameterCount << ','
                    << binding.Name << ',' << binding.BindPoint << ',' << binding.Space << ',' << binding.BindCount << '\n' << std::flush;
                if (shader_type == D3D12_SHVER_COMPUTE_SHADER && std::strcmp(binding.Name, "_M10ComputeOnly") == 0)
                {
                    compute_resource = true;
                    compute_unregistered |= binding.BindPoint == UINT_MAX || binding.Space == UINT_MAX;
                }
            }
        }
        check(compute_entry && ray_entry && compute_resource, "BIND library actual reflection contains both ray and independent compute owners");
        check(compute_unregistered, "BIND library reproduces independent compute entry unassigned native register sentinel");
        dx::ShaderReflectionUtils::ShaderBindResourceMap bindings;
        dx::ShaderReflectionUtils::AppendLibraryResources(library.Get(), bindings);
        check(!bindings.contains("_M10ComputeOnly"), "BIND library excludes independent compute-only resource from DXR layout");
        check(bindings.contains("_M10RayConstants") && bindings.contains("_M10RayOutput") && bindings.size() == 2,
              "BIND library retains real ray CBV UAV roots without exposing whole-buffer struct proxy as a member");
        check(bindings.at("_M10RayConstants")._res_type == EBindResDescType::kConstBuffer &&
              bindings.at("_M10RayConstants")._register_space == 3 && bindings.at("_M10RayConstants")._res_slot == 1 &&
              bindings.at("_M10RayConstants")._cbuf_size == 16, "BIND library real ray constant buffer register space size and type are preserved");
        check(bindings.at("_M10RayOutput")._res_type == EBindResDescType::kRWBuffer &&
              bindings.at("_M10RayOutput")._register_space == 2 && bindings.at("_M10RayOutput")._res_slot == 0,
              "BIND library real ray output UAV register space and type are preserved");
        constexpr auto kRayStages = RHI::EShaderStage::kRayGen | RHI::EShaderStage::kHit | RHI::EShaderStage::kMiss | RHI::EShaderStage::kCallable;
        RHI::BindingLayoutDesc expected{{{3, 1, RHI::EBindingType::kConstantBuffer, kRayStages, 1, RHI::EBindingFlags::kNone},
                                        {2, 0, RHI::EBindingType::kStorageBuffer, kRayStages, 1, RHI::EBindingFlags::kNone}}, {}};
        const auto layout = BuildResourceBindingLayout(bindings);
        check(!RHI::ValidateBindingLayout(layout) && RHI::CanonicalBindingLayoutEqual(layout, expected),
              "BIND library portable register mapping matches independent ray-only schema");
        check(RHI::CanonicalBindingLayoutHash(layout) == RHI::CanonicalBindingLayoutHash(expected),
              "BIND library canonical hash excludes unrelated compute entry resources");
        dx::ShaderReflectionUtils::ValidateRootBindings(bindings);
        check(true, "BIND library retained ray resources pass strict backend root validation");

        constexpr const char *kUnregisteredRay = R"(RWByteAddressBuffer _M10UnregisteredRay;
[shader("raygeneration")] void RayInvalid() { _M10UnregisteredRay.Store(0, 1); }
)";
        const auto invalid_library = compile(kUnregisteredRay, "BindingUnregisteredRayLibrary");
        D3D12_LIBRARY_DESC invalid_desc{};
        check(SUCCEEDED(invalid_library->GetDesc(&invalid_desc)), "BIND library negative ray reflection inventory is readable");
        bool unregistered_ray = false;
        for (UINT index = 0; index < invalid_desc.FunctionCount; ++index)
        {
            auto *function = invalid_library->GetFunctionByIndex(index);
            D3D12_FUNCTION_DESC desc{};
            RequirePool(SUCCEEDED(function->GetDesc(&desc)), "Cannot inspect negative ray fixture function");
            if (D3D12_SHVER_GET_TYPE(desc.Version) != D3D12_SHVER_RAY_GENERATION_SHADER) continue;
            for (UINT resource = 0; resource < desc.BoundResources; ++resource)
            {
                D3D12_SHADER_INPUT_BIND_DESC binding{};
                RequirePool(SUCCEEDED(function->GetResourceBindingDesc(resource, &binding)), "Cannot inspect negative ray fixture binding");
                unregistered_ray |= binding.BindPoint == UINT_MAX || binding.Space == UINT_MAX;
                functions << '"' << desc.Name << "\"," << desc.Version << ',' << D3D12_SHVER_GET_TYPE(desc.Version) << ','
                    << desc.FunctionParameterCount << ',' << binding.Name << ',' << binding.BindPoint << ',' << binding.Space << ','
                    << binding.BindCount << '\n' << std::flush;
            }
        }
        bool rejected = false;
        dx::ShaderReflectionUtils::ShaderBindResourceMap invalid_bindings;
        try { dx::ShaderReflectionUtils::AppendLibraryResources(invalid_library.Get(), invalid_bindings); }
        catch (const std::invalid_argument &) { rejected = true; }
        check(unregistered_ray ? rejected : !rejected && !invalid_bindings.empty(),
              "BIND library genuine ray invalid register remains rejected while a real SDK assigned register stays valid");
        D3D12_SHADER_INPUT_BIND_DESC invalid_register{};
        invalid_register.Name = "_M10InvalidRayRegister";
        invalid_register.Type = D3D_SIT_UAV_RWBYTEADDRESS;
        invalid_register.BindPoint = UINT_MAX;
        invalid_register.Space = UINT_MAX;
        invalid_register.BindCount = 1;
        rejected = false;
        try { (void)dx::ShaderReflectionUtils::ParseBindResource(invalid_register); } catch (const std::invalid_argument &) { rejected = true; }
        check(rejected, "BIND library strict resource parser never accepts a genuine ray/helper invalid register sentinel");
        std::ofstream(directory / "binding-library.json") << "{\"status\":\"PASS\",\"checks\":" << checks
            << ",\"native_functions\":" << library_desc.FunctionCount << ",\"compute_entry_reflected\":true,\"compute_resource_unregistered\":true,"
            << "\"compute_resource_excluded\":true,\"ray_roots\":2,\"ray_layout_hash\":" << RHI::CanonicalBindingLayoutHash(layout)
            << ",\"unregistered_ray_observed\":" << (unregistered_ray ? "true" : "false") << ",\"ray_sentinel_rejected\":true,\"gpu_dispatches\":0}\n";
#else
        throw std::runtime_error("Library reflection binding validation requires Debug");
#endif
    }
}
