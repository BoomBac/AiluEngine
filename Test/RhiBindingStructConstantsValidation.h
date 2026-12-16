#include "Render/ShaderBindingLayout.h"
#include "Render/ShaderNameRegistry.h"
#pragma once

#include "RhiFramePoolValidation.h"
#include "Render/Shader.h"
#include <array>
#include <cstring>

namespace Ailu::Tests
{
    template<typename Check>
    void ValidateBindingStructConstants(const std::filesystem::path &directory, Render::GPUBuffer *output, const Check &check)
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        const auto source = directory / "BindingStructConstants.hlsl";
        std::ofstream(source) << R"(#pragma kernel Main
struct M10ProxyData
{
    float4 _Float;
    uint4 _Uint;
};
ConstantBuffer<M10ProxyData> _M10Proxy : register(b1, space3);
RWStructuredBuffer<float4> _M10Output : register(u0);
[numthreads(1,1,1)] void Main(uint3 id : SV_DispatchThreadID)
{
    _M10Output[1] = _M10Proxy._Float + float4(_M10Proxy._Uint);
}
)";
        auto shader = ComputeShader::Create(source.wstring());
        check(shader && shader->Compile(EShaderCompilePolicy::kForceCompile),
              "BIND-01 legitimate ConstantBuffer struct proxy compiles through production reflection");
        const auto kernel = shader->FindKernel("Main");
        const auto *layout = shader->GetBindingLayout(kernel, shader->ActiveVariant(kernel));
        check(layout != nullptr, "BIND-01 struct constant buffer publishes shader layout");
        const auto property = ShaderPropertyRegistry::Get().Intern("_M10Proxy");
        const auto *root = layout->Find(property);
        check(root && root->_resource_type == EBindResDescType::kConstBuffer && root->_constant_buffer_size == 32 && root->_register_space == 3,
              "BIND-01 same-name struct proxy never overwrites the actual 32-byte constant-buffer root");
        bool resource_layout_matches = false;
        for (const auto &binding : layout->ResourceLayout()._bindings)
            resource_layout_matches |= binding._type == RHI::EBindingType::kConstantBuffer && binding._set == 3 && binding._binding == 1 &&
                                       binding._count == 1 && binding._stages == RHI::EShaderStage::kCompute;
        check(resource_layout_matches, "BIND-01 struct proxy retains CBV register space stage and descriptor count");
        const std::array<float, 4> float_data{.125f, .25f, .5f, .75f};
        const std::array<u32, 4> uint_data{1, 2, 3, 4};
        auto *external = ConstBufferPool::Acquire(32);
        std::memcpy(external->GetData(), float_data.data(), sizeof(float_data));
        std::memcpy(external->GetData() + sizeof(float_data), uint_data.data(), sizeof(uint_data));
        shader->SetBuffer("_M10Proxy", external);
        shader->SetBuffer("_M10Output", output);
        ComputeDispatchSnapshot snapshot;
        shader->CaptureDispatchState(kernel, snapshot);
        bool captured = false;
        for (unsigned index = 0; index < snapshot._entry_count; ++index)
            captured |= snapshot._entries[index]._resource == external->Handle() &&
                        snapshot._entries[index]._resource_type == EBindResDescType::kConstBuffer && !snapshot._entries[index]._is_internal_cbuf;
        check(captured && snapshot._is_ready, "BIND-04 external typed struct data is captured as a constant buffer rather than a member value");
        auto command = CommandBufferPool::Get("M10 struct-proxy external constant buffer");
        command->Dispatch(shader.get(), kernel, 1, 1, 1);
        context.ExecuteCommandBufferSync(command);
        CommandBufferPool::Release(command);
        context.WaitForGpu();
        std::array<float, 8> actual{};
        context.ReadBack(output, reinterpret_cast<u8 *>(actual.data()), sizeof(actual));
        const std::array<float, 4> expected{1.125f, 2.25f, 3.5f, 4.75f};
        std::ofstream samples(directory / "binding-struct-proxy.csv");
        samples << "channel,actual,expected\n";
        for (unsigned channel = 0; channel < expected.size(); ++channel)
            samples << channel << ',' << actual[4 + channel] << ',' << expected[channel] << '\n' << std::flush;
        for (unsigned channel = 0; channel < expected.size(); ++channel)
            check(actual[4 + channel] == expected[channel], "BIND-04 independent GPU oracle reads float4 and uint4 from the external struct CBV");
        std::ofstream(directory / "binding-struct-proxy.json") << "{\"status\":\"PASS\",\"gpu_cases\":1,\"constant_buffer_bytes\":32,"
            << "\"binding\":1,\"space\":3,\"root_preserved\":true}\n";
    }
}
