#include "Render/ShaderBindingLayout.h"
#include "Render/ShaderNameRegistry.h"
#pragma once

#include "FrameResourceValidation.h"
#include "RhiBindingRasterValidation.h"
#include "MaterialCaptureValidation.h"
#include "BindingReplayValidation.h"
#include "Framework/Common/AssetSystem.h"
#include "AssetSystemTestAccess.h"
#include "RHI/Device.h"
#include "RHI/DX12/D3DShader.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include <array>

namespace Ailu::Tests
{
    inline void RunBusinessBridgeValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        namespace dx = RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<dx::D3DContext &>(context);
        std::ofstream observations(directory / "business-bridge.csv");
        observations << "check,result\n";
        u32 checks = 0;
        const auto check = [&](bool valid, const char *name)
        {
            observations << ++checks << ": " << name << ',' << (valid ? "PASS" : "FAIL") << '\n' << std::flush;
            RequirePool(valid, name);
        };
        const auto rejects = [&](auto &&operation, const char *name)
        {
            bool rejected = false;
            try { operation(); } catch (const std::invalid_argument &) { rejected = true; }
            check(rejected, name);
        };

        RHI::TextureDesc volume_desc;
        volume_desc._dimension = RHI::ETextureDimension::k3D;
        volume_desc._format = RHI::EPixelFormat::kRGBA32Float;
        volume_desc._extent = {2, 2, 2};
        volume_desc._usage = RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kStorage;
        auto volume = context.Device().CreateTexture(volume_desc, "M14 explicit physical volume");
        // This first check reproduces the old unsafe bridge without dereferencing its invalid Texture3D cast.
        check(!IsShaderResourceTypeCompatible(volume.get(), EBindResDescType::kTexture3D),
              "RG-08 physical volume is not a legacy Texture3D SRV binding");
        check(!IsShaderResourceTypeCompatible(volume.get(), EBindResDescType::kRWTexture3D),
              "RG-08 physical volume is not a legacy Texture3D UAV binding");

        const auto compute_path = directory / "BusinessVolume.hlsl";
        std::ofstream(compute_path) << R"(#pragma kernel Write
#pragma kernel Read
RWTexture3D<float4> _BridgeWrite : register(u0);
Texture3D<float4> _BridgeRead : register(t0);
RWStructuredBuffer<float4> _BridgeOutput : register(u1);
[numthreads(1,1,1)] void Write(uint3 id : SV_DispatchThreadID) { _BridgeWrite[id] = float4(.25,.5,.75,1); }
[numthreads(1,1,1)] void Read(uint3 id : SV_DispatchThreadID) { _BridgeOutput[0] = _BridgeRead.Load(int4(0,0,0,0)); }
)";
        auto compute = ComputeShader::Create(compute_path.wstring());
        check(compute && compute->Compile(EShaderCompilePolicy::kForceCompile), "RG-08 physical-volume production compute compiles");
        const auto write_kernel = compute->FindKernel("Write"), read_kernel = compute->FindKernel("Read");
        const auto property = ShaderPropertyRegistry::Get().Intern("_BridgeRead");
        rejects([&] { compute->SetTexture(property, volume.get()); }, "RG-08 all-kernel legacy volume setter rejects explicitly");
        rejects([&] { compute->SetTexture(read_kernel, property, volume.get()); }, "RG-08 kernel legacy volume setter rejects explicitly");
        rejects([&] { compute->SetTexture(property, volume.get(), ECubemapFace::kUnknown, 0); },
                "RG-08 explicit-subresource legacy volume setter rejects explicitly");
        rejects([&] { compute->SetTexture(read_kernel, property, volume.get(), ECubemapFace::kUnknown, 0); },
                "RG-08 kernel-subresource legacy volume setter rejects explicitly");
        rejects([&] { compute->SetTexture(static_cast<u8>(0), volume.get()); }, "RG-08 slot legacy volume setter rejects explicitly");

        BufferDesc output_desc;
        output_desc._size = 256;
        output_desc._element_size = 16;
        output_desc._element_num = 16;
        output_desc._target = EGPUBufferTarget::kStructured;
        auto output = GPUBuffer::CreateSync(output_desc, "M14 physical-volume output");
        auto output_view_desc = RHI::DefaultBufferViewDesc(output->GetResourceDesc(), RHI::EBufferViewType::kStorage,
                                                         RHI::EBufferViewMode::kStructured);
        output_view_desc._stride = 16;
        const auto output_view = output->GetOrCreateBufferView(output_view_desc);
        const auto sampled_view = context.Device().CreateView(*volume, RHI::DefaultTextureViewDesc(volume_desc));
        const auto storage_view = context.Device().CreateView(*volume, RHI::DefaultTextureViewDesc(volume_desc, RHI::EViewType::kStorage));
        check(volume->IsTextureViewValid(sampled_view) && volume->IsTextureViewValid(storage_view),
              "RG-08 exact generic volume owns valid typed SRV and UAV");
        const auto dispatch_typed = [&](ComputeShaderKernelId kernel)
        {
            const auto *layout = compute->GetBindingLayout(kernel, compute->ActiveVariant(kernel));
            RequirePool(layout != nullptr, "M14 typed compute layout missing");
            RHI::BindingSetDesc bindings;
            for (const auto &declaration : layout->ResourceLayout()._bindings)
            {
                RHI::BindingValue value;
                value._set = declaration._set;
                value._binding = declaration._binding;
                value._type = declaration._type;
                if (value._type == RHI::EBindingType::kStorageTexture) value._view = storage_view;
                else if (value._type == RHI::EBindingType::kSampledTexture) value._view = sampled_view;
                else if (value._type == RHI::EBindingType::kStorageBuffer) value._view = output_view;
                else throw std::runtime_error("Unexpected M14 volume Shader binding");
                bindings._bindings.push_back(value);
            }
            ComputeDispatchSnapshot snapshot;
            compute->CaptureDispatchState(kernel, snapshot);
            auto command = CommandBufferPool::Get("M14 generic texture typed dispatch");
            command->RecordNativeCallback([&, kernel, snapshot, bindings, layout](RHICommandBuffer *recording)
            {
                auto *native = static_cast<dx::D3DCommandBuffer *>(recording);
                compute->Bind(native, kernel, snapshot);
                native->BindBindingSet(*layout, bindings, true);
                native->NativeCmdList()->Dispatch(1, 1, 1);
            });
            context.ExecuteCommandBufferSync(command);
            CommandBufferPool::Release(command);
        };
        dispatch_typed(write_kernel);
        dispatch_typed(read_kernel);
        context.WaitForGpu();
        std::array<float, 64> actual{};
        context.ReadBack(output.get(), reinterpret_cast<u8 *>(actual.data()), sizeof(actual));
        const std::array<float, 4> expected{.25f, .5f, .75f, 1.f};
        std::ofstream samples(directory / "business-volume-samples.csv");
        samples << "channel,actual,expected\n";
        for (u32 channel = 0; channel < expected.size(); ++channel)
        {
            samples << channel << ',' << actual[channel] << ',' << expected[channel] << '\n';
            check(actual[channel] == expected[channel], "RG-08 typed generic volume UAV-write SRV-read GPU oracle");
        }

        TextureDesc legacy_desc;
        legacy_desc._width = legacy_desc._height = legacy_desc._depth = 2;
        legacy_desc._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
        legacy_desc._is_random_access = true;
        auto legacy_volume = Texture3D::Create(legacy_desc);
        context.CreateResourceSync(legacy_volume.get());
        context.WaitForGpu();
        check(legacy_volume->IsReady(), "RG-08 legacy volume upload fence completes before compatibility binding");
        check(IsShaderResourceTypeCompatible(legacy_volume.get(), EBindResDescType::kTexture3D) &&
              IsShaderResourceTypeCompatible(legacy_volume.get(), EBindResDescType::kRWTexture3D),
              "RG-08 actual legacy Texture3D retains SRV and UAV compatibility");
        compute->SetTexture(write_kernel, "_BridgeWrite", legacy_volume.get());
        compute->SetTexture(read_kernel, "_BridgeRead", legacy_volume.get());
        compute->SetBuffer(read_kernel, "_BridgeOutput", output.get());
        auto legacy_command = CommandBufferPool::Get("M14 legacy volume bridge");
        legacy_command->Dispatch(compute.get(), write_kernel, 1, 1, 1);
        legacy_command->Dispatch(compute.get(), read_kernel, 1, 1, 1);
        context.ExecuteCommandBufferSync(legacy_command);
        CommandBufferPool::Release(legacy_command);
        context.WaitForGpu();
        context.ReadBack(output.get(), reinterpret_cast<u8 *>(actual.data()), sizeof(actual));
        std::ofstream legacy_samples(directory / "business-legacy-volume-samples.csv");
        legacy_samples << "channel,actual,expected\n";
        for (u32 channel = 0; channel < expected.size(); ++channel)
        {
            legacy_samples << channel << ',' << actual[channel] << ',' << expected[channel] << '\n';
            check(actual[channel] == expected[channel], "RG-08 legacy volume UAV-write SRV-read GPU oracle remains exact");
        }

        // This isolated runner has not entered RenderPipeline::Render, which normally activates the frame allocator before material capture.
        Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
        check(FrameResourceManager::Get().GetActiveFrameAllocator() != nullptr, "RG-07 activate the existing frame allocator before material capture");
        RunMaterialCaptureValidation(directory);
        RunBindingReplayValidation(directory);
        const auto fullscreen = Mesh::s_fullscreen_triangle.lock();
        check(fullscreen && fullscreen->GetIndexBuffer(), "RG-07 real fullscreen mesh is present");
        if (!fullscreen->GetIndexBuffer()->IsReady()) context.CreateResourceSync(fullscreen->GetIndexBuffer().get());
        if (const auto vertex = fullscreen->GetVertexBuffer(); vertex && !vertex->IsReady()) context.CreateResourceSync(vertex.get());
        auto old_target = RenderTexture::Create(4, 4, "M14 old Shader output", ERenderTargetFormat::kRGBAFloat, false, true, true);
        auto new_target = RenderTexture::Create(4, 4, "M14 new Shader output", ERenderTargetFormat::kRGBAFloat, false, true, true);
        context.CreateResourceSync(old_target.get());
        context.CreateResourceSync(new_target.get());
        const auto make_shader = [&](const char *filename, const char *color)
        {
            const auto path = directory / filename;
            std::ofstream(path) << "//info begin\n//pass begin::\n//name: Bridge\n//vert: FullscreenVSMain\n//pixel: PSMain\n"
                "//Cull: Back\n//ZTest: Always\n//ZWrite: Off\n//pass end::\n//info end\n"
                "#include \"Engine/Res/Shaders/hlsl/fullscreen_quad.hlsli\"\n"
                "float4 PSMain(FullScreenPSInput input):SV_TARGET{return float4(" << color << ");}\n";
            auto shader = Shader::Create(path.wstring());
            RequirePool(shader && shader->Compile(EShaderCompilePolicy::kForceCompile), "M14 publication Shader compile failed");
            return shader;
        };
        auto old_shader = make_shader("BusinessOld.hlsl", "1,0,0,1");
        auto &registry = Ailu::AssetSystemTestAccess::Registry(AssetSystem::Get());
        const auto shader_guid = Guid::Generate();
        const auto shader_handle = registry.GetOrCreateHandle<Shader>(shader_guid);
        check(registry.Publish(shader_handle, old_shader, {}), "RG-07 old real Shader revision publishes");
        auto material = MakeRef<Material>(old_shader.get(), "M14 hot publication");
        material->SetShaderGuid(shader_guid);
        context.WaitForGpu();

        for (u32 iteration = 0; iteration < 2; ++iteration)
        {
            auto new_shader = iteration == 0 ? make_shader("BusinessNew.hlsl", "0,1,0,1") : make_shader("BusinessRestored.hlsl", "1,0,0,1");
            const std::array<float, 4> old_color = iteration == 0 ? std::array<float, 4>{1, 0, 0, 1} : std::array<float, 4>{0, 1, 0, 1};
            const std::array<float, 4> new_color = iteration == 0 ? std::array<float, 4>{0, 1, 0, 1} : std::array<float, 4>{1, 0, 0, 1};
            Microsoft::WRL::ComPtr<ID3D12Fence> gate;
            check(SUCCEEDED(native_context.GetDevice()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate))),
                  "RG-07 create independent GPU hold fence");
            struct GateRelease
            {
                ID3D12Fence *_fence;
                ~GateRelease() { _fence->Signal(1); }
            } gate_release{gate.Get()};
            check(SUCCEEDED(native_context.GetValidationQueue()->Wait(gate.Get(), 1)), "RG-07 hold actual submitted GPU work");
            auto old_command = CommandBufferPool::Get("M14 in-flight old Shader");
            old_command->SetRenderTarget(old_target.get());
            old_command->DrawFullScreenQuad(material.get());
            context.ExecuteCommandBufferSync(old_command);
            CommandBufferPool::Release(old_command);
            check(gate->GetCompletedValue() == 0, "RG-07 old draw remains behind incomplete GPU gate");
            check(registry.Publish(shader_handle, new_shader, {}), "RG-07 replacement Shader revision publishes while old draw is pending");
            material->RefreshAssetReferences();
            check(material->GetShader() == new_shader.get(), "RG-07 material refresh resolves replacement Shader");
            // Like MaterialShaderLifetimeSmoke, this fixture publishes directly without an Asset document/link.
            material->SetShaderGuid(shader_guid);
            old_shader.reset();
            check(gate->GetCompletedValue() == 0, "RG-07 old caller owner released before GPU gate completes");
            check(SUCCEEDED(gate->Signal(1)), "RG-07 release held GPU draw");
            context.WaitForGpu();
            check(ReadBindingRaster(old_target.get(), old_color, directory / ("business-old-inflight-pixels-" + std::to_string(iteration) + ".csv")),
                  "RG-07 in-flight draw retains old Shader native bytecode and pipeline");
            auto new_command = CommandBufferPool::Get("M14 refreshed Shader");
            new_command->SetRenderTarget(new_target.get());
            new_command->DrawFullScreenQuad(material.get());
            context.ExecuteCommandBufferSync(new_command);
            CommandBufferPool::Release(new_command);
            context.WaitForGpu();
            check(ReadBindingRaster(new_target.get(), new_color, directory / ("business-new-pixels-" + std::to_string(iteration) + ".csv")),
                  "RG-07 refreshed material draws new Shader without stale pipeline");
            old_shader = std::move(new_shader);
        }
        registry.Unregister(shader_guid);
        std::ofstream(directory / "business-bridge-summary.json") << "{\"checks\":" << checks
            << ",\"gpu_cases\":6,\"volume_words\":4,\"legacy_volume_words\":4,\"hot_publications\":2,\"inflight_replacements\":2,\"raster_pixels\":64,"
               "\"raster_channels\":256,\"failures\":[],\"passed\":true}\n";
#else
        throw std::runtime_error("Business bridge validation requires a Debug build");
#endif
    }
}
