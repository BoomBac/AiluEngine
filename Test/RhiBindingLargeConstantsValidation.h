#include "Render/ShaderBindingLayout.h"
#include "Render/ShaderNameRegistry.h"
#pragma once

#include "RhiFramePoolValidation.h"
#include "Render/Shader.h"
#include <array>
#include <cstring>

namespace Ailu::Tests
{
    template<typename Check, typename Reject>
    void ValidateBindingLargeConstants(const std::filesystem::path &directory, Render::GPUBuffer *output, const Check &check, const Reject &rejects)
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        const auto source = directory / "BindingLargeConstants.hlsl";
        std::ofstream(source) << R"(#pragma kernel Main
cbuffer ComputeCB : register(b0)
{
    float4 _M10Padding[64];
    float _M10TailFloat;
    uint _M10TailInt;
    float4 _M10TailVector;
};
RWStructuredBuffer<float4> _M10Output : register(u0);
[numthreads(1,1,1)] void Main(uint3 id : SV_DispatchThreadID)
{
    _M10Output[0] = float4(_M10Padding[0].x + _M10TailVector.x, _M10Padding[63].w, _M10TailFloat, float(_M10TailInt));
}
)";
        auto shader = ComputeShader::Create(source.wstring());
        check(shader && shader->Compile(EShaderCompilePolicy::kForceCompile),
              "BIND-04 large external constant buffer shader compiles without CPU shadow restriction");
        const auto kernel = shader->FindKernel("Main");
        const auto *layout = shader->GetBindingLayout(kernel, shader->ActiveVariant(kernel));
        const auto tail_float = ShaderPropertyRegistry::Get().Intern("_M10TailFloat");
        const auto *tail = layout->Find(tail_float);
        check(tail && tail->_buffer_offset == 1024 && tail->_buffer_size == 4, "BIND-02 large constant fixture has reflected tail beyond CPU shadow");
        rejects([&] { shader->SetFloat("_M10TailFloat", .75f); }, "BIND-02 scalar float setter rejects external tail beyond CPU shadow");
        rejects([&] { shader->SetInt("_M10TailInt", 17); }, "BIND-02 integer setter rejects external tail beyond CPU shadow");
        rejects([&] { shader->SetVector("_M10TailVector", Vector4f(.125f)); }, "BIND-02 vector setter rejects external tail beyond CPU shadow");
        rejects([&] { shader->SetFloats("_M10TailFloat", {1.f, 2.f}); }, "BIND-02 float array setter rejects external tail beyond CPU shadow");
        rejects([&] { shader->SetInts("_M10TailInt", {1, 2}); }, "BIND-02 integer array setter rejects external tail beyond CPU shadow");
        rejects([&] { shader->SetVectorArray("_M10TailVector", Vector<Vector4f>{Vector4f(.125f)}); },
                "BIND-02 vector array setter rejects external tail beyond CPU shadow");
        rejects([&] { shader->SetMatrix("_M10TailVector", Matrix4x4f{}); }, "BIND-02 matrix setter bounds check precedes shadow writes");
        shader->SetBuffer("_M10Output", output);
        ComputeDispatchSnapshot snapshot;
        rejects([&] { shader->CaptureDispatchState(kernel, snapshot); }, "BIND-02 large default internal constant buffer rejects truncated snapshot");
        const auto *root = layout->Find(ShaderPropertyRegistry::Get().Intern("ComputeCB"));
        check(root && root->_constant_buffer_size > 1024, "BIND-04 root binding retains complete reflected constant-buffer byte size");
        auto *external = ConstBufferPool::Acquire(root->_constant_buffer_size);
        std::memset(external->GetData(), 0, root->_constant_buffer_size);
        const auto write_value = [&](const char *name, const void *value, u32 size)
        {
            const auto *field = layout->Find(ShaderPropertyRegistry::Get().Intern(name));
            RequirePool(field && size <= field->_buffer_size, "External constant fixture field missing");
            std::memcpy(external->GetData() + field->_buffer_offset, value, size);
        };
        const float padding_first = .25f, padding_last = .5f, tail_value = .75f, vector_value = .125f;
        const u32 integer_value = 17;
        write_value("_M10Padding", &padding_first, 4);
        std::memcpy(external->GetData() + 1020, &padding_last, 4);
        write_value("_M10TailFloat", &tail_value, 4);
        write_value("_M10TailInt", &integer_value, 4);
        write_value("_M10TailVector", &vector_value, 4);
        shader->SetBuffer("ComputeCB", external);
        shader->CaptureDispatchState(kernel, snapshot);
        bool external_captured = false;
        for (unsigned index = 0; index < snapshot._entry_count; ++index)
            external_captured |= snapshot._entries[index]._resource == external->Handle() && !snapshot._entries[index]._is_internal_cbuf;
        check(external_captured && snapshot._is_ready, "BIND-04 explicit full-size external CBV replaces internal CPU-shadow fallback");
        auto command = CommandBufferPool::Get("M10 external large constant buffer");
        command->Dispatch(shader.get(), kernel, 1, 1, 1);
        context.ExecuteCommandBufferSync(command);
        CommandBufferPool::Release(command);
        context.WaitForGpu();
        std::array<float, 4> actual{};
        context.ReadBack(output, reinterpret_cast<u8 *>(actual.data()), sizeof(actual));
        const std::array<float, 4> expected{.375f, .5f, .75f, 17.f};
        std::ofstream samples(directory / "binding-large-constants.csv");
        samples << "channel,actual,expected\n";
        for (unsigned channel = 0; channel < actual.size(); ++channel)
            samples << channel << ',' << actual[channel] << ',' << expected[channel] << '\n' << std::flush;
        for (unsigned channel = 0; channel < actual.size(); ++channel)
            check(actual[channel] == expected[channel], "BIND-04 independent GPU oracle reads full external constant buffer including post-1024 tail");
        ShaderBindingLayout synthetic;
        ShaderPropertyBinding field;
        field._property_id = tail_float;
        field._resource_type = static_cast<EBindResDescType>(EBindResDescType::kCBufferAttribute | EBindResDescType::kCBufferFloat);
        field._buffer_offset = UINT32_MAX;
        field._buffer_size = 4;
        synthetic.Add(field);
        rejects([&] { (void)synthetic.FindConstant(tail_float, UINT32_MAX); }, "BIND-02 constant range arithmetic rejects 32-bit offset addition overflow");
    }
}
