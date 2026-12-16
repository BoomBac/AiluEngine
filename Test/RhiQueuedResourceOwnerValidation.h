#include "Render/GpuResourceRegistry.h"
#pragma once
#include "RhiFrameTicketValidation.h"
#include "Render/Shader.h"
#include "Framework/Common/EngineConfig.h"
#include <cstring>
#include <memory>

namespace Ailu::Tests
{
    inline void RunQueuedResourceOwnerValidation(Application &app, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        StopRenderWorkerForValidation(app, context);
        context.WaitForGpu();
        auto &native_context = static_cast<D3DContext &>(context);
        auto *device = native_context.GetDevice();
        auto texture = RenderTexture::Create(4u, 4u, "M3 queued owner target", ERenderTargetFormat::kRGBAFloat, false, true, true);
        context.CreateResourceSync(texture.get());
        auto shader = ComputeShader::Create((std::filesystem::path(Application::GetWorkingPath()) / "RhiValidation.hlsl").wstring());
        RequirePool(shader && shader->Compile(EShaderCompilePolicy::kForceCompile), "Queued owner fixture shader compilation failed");
        const auto fill = shader->FindKernel("Fill");
        RequirePool(shader->IsKernelValid(fill), "Queued owner fixture Fill kernel missing");
        context.FlushPendingCommands();
        context.WaitForGpu();
        auto *source = texture->NativeResource().As<ID3D12Resource>();
        const auto source_desc = source->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT rows = 0u;
        UINT64 row_bytes = 0u, total_bytes = 0u;
        device->GetCopyableFootprints(&source_desc, 0u, 1u, 0u, &footprint, &rows, &row_bytes, &total_bytes);
        const auto readback_desc = CD3DX12_RESOURCE_DESC::Buffer(total_bytes);
        const auto readback_heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
        Microsoft::WRL::ComPtr<ID3D12Resource> readback;
        RequirePool(SUCCEEDED(device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &readback_desc,
                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))), "Queued owner native readback allocation failed");
        struct RecordingGate
        {
            std::mutex _mutex;
            std::condition_variable _condition;
            bool _entered = false;
            bool _released = false;
            void Block()
            {
                std::unique_lock lock(_mutex);
                _entered = true;
                _condition.notify_all();
                if (!_condition.wait_for(lock, std::chrono::seconds(8), [this] { return _released; }))
                    throw std::runtime_error("Queued owner recording gate timed out");
            }
            void Open()
            {
                std::lock_guard lock(_mutex);
                _released = true;
                _condition.notify_all();
            }
        };
        auto gate = MakeRef<RecordingGate>();
        struct Cleanup
        {
            Application &_app;
            GraphicsContext &_context;
            Ref<RecordingGate> _gate;
            bool _jobs;
            ~Cleanup()
            {
                _gate->Open();
                StopRenderWorkerForValidation(_app, _context);
                g_engine_config.enable_graphics_job = _jobs;
            }
        } cleanup{app, context, gate, g_engine_config.enable_graphics_job};
        g_engine_config.enable_graphics_job = false;
        app.SetMultiThreadRendering(true);
        const auto ticket = BeginTicketFrameForValidation();
        auto command = CommandBufferPool::Get("M3 last caller ref drop before enqueue");
        command->RecordNativeCallback([gate](RHICommandBuffer *) { gate->Block(); });
        command->SetRenderTarget(texture.get());
        command->DestroyGpuResource(nullptr);
        bool explicit_destroy_rejected = false;
        try { command->DestroyGpuResource(texture.get()); }
        catch (const std::logic_error &) { explicit_destroy_rejected = true; }
        RequirePool(explicit_destroy_rejected, "Unsafe queued explicit destruction was accepted");
        command->ClearRenderTarget(Color(0.0f, 0.0f, 0.0f, 0.0f));
        shader->SetInt("_Width", 4);
        shader->SetInt("_Height", 4);
        shader->SetInt("_Seed", 17);
        shader->SetInt("_Iteration", 3);
        shader->SetTexture(fill, "_Output", texture.get());
        command->Dispatch(shader.get(), fill, 1u, 1u, 1u);
        command->RequireState(texture.get(), EResourceState::kCopySource);
        command->RecordNativeCallback([source, readback, footprint](RHICommandBuffer *recording)
        {
            auto *native = static_cast<D3DCommandBuffer *>(recording);
            native->RetainResource(source);
            native->RetainResource(readback.Get());
            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = readback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = footprint;
            D3D12_TEXTURE_COPY_LOCATION input{};
            input.pResource = source;
            input.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            native->NativeCmdList()->CopyTextureRegion(&destination, 0u, 0u, 0u, &input, nullptr);
        });
        const auto texture_handle = texture->Handle();
        const auto shader_handle = shader->Handle();
        Weak<RenderTexture> weak_texture = texture;
        Weak<ComputeShader> weak_shader = shader;
        texture.reset();
        shader.reset();
        RequirePool(!weak_texture.expired() && !weak_shader.expired(), "Recorded commands failed to pin resources before enqueue");
        auto &registry = GpuResourceRegistry::Get();
        auto releases = registry.TakePendingReleases();
        bool queued_release = false;
        for (const auto handle : releases)
        {
            queued_release |= handle == texture_handle || handle == shader_handle;
            registry.Release(handle);
        }
        RequirePool(!queued_release, "Last caller Ref queued a release while recorded commands still needed its handle generation");
        context.ExecuteCommandBuffer(command);
        command->Clear();
        CommandBufferPool::Release(command);
        {
            std::unique_lock lock(gate->_mutex);
            RequirePool(gate->_condition.wait_for(lock, std::chrono::seconds(8), [&] { return gate->_entered; }),
                        "Queued owner consumer did not enter its controlled recording gate");
        }
        RequirePool(!weak_texture.expired() && !weak_shader.expired(), "CommandGroup lost exact resource owners before its CPU consumer");
        RequirePool(!registry.TryRetireAndCollect(context.GetFenceValueGPU()), "Normal collection ignored the gated recording ReadScope");
        {
            GpuResourceRegistry::ReadScope borrow(registry);
            RequirePool(registry.Resolve(texture_handle) != nullptr && registry.Resolve(shader_handle) != nullptr,
                        "Queued resource generation invalidated before recording completion");
        }
        gate->Open();
        const auto finished = FinishTicketFrameForValidation(ticket);
        context.WaitForFence(finished._submitted_fence);
        const D3D12_RANGE read_range{0u, static_cast<SIZE_T>(total_bytes)}, no_write{0u, 0u};
        u8 *mapped = nullptr;
        RequirePool(SUCCEEDED(readback->Map(0u, &read_range, reinterpret_cast<void **>(&mapped))), "Queued owner native result map failed");
        bool correct = rows == 4u && row_bytes == 64u;
        for (u32 y = 0u; y < 4u; ++y)
        {
            for (u32 x = 0u; x < 4u; ++x)
            {
                std::array<float, 4u> actual{};
                std::memcpy(actual.data(), mapped + footprint.Offset + y * footprint.Footprint.RowPitch + x * 16u, 16u);
                const std::array<float, 4u> expected{float(x + 1u) / 256.0f, float(y + 1u) / 256.0f, 20.0f / 256.0f, 1.0f};
                correct &= actual == expected;
            }
        }
        readback->Unmap(0u, &no_write);
        RequirePool(correct, "Queued owners did not preserve independent GPU Fill output after all caller Refs were dropped");
        std::ofstream(directory / "queued-resource-owners.json")
            << "{\"passed\":true,\"caller_refs_dropped_before_enqueue\":true,\"delayed_cpu_consumer\":true,"
               "\"no_early_release_or_generation_change\":true,\"gpu_fill_words_checked\":64,\"actual_submission_fence\":"
            << finished._submitted_fence << "}\n";
#endif
    }
}
