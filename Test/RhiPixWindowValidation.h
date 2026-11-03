#pragma once

#include "Framework/Common/Application.h"
#include "Framework/Common/Window.h"
#include "Framework/Events/WindowEvent.h"
#include "Framework/Common/EngineConfig.h"
#include "RHI/Queue.h"
#include "RHI/Swapchain.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DContext.h"
#include "Render/GraphicsServices.h"
#include "RhiBaselineValidation.h"
#include "Ext/pix/Include/WinPixEventRuntime/pix3.h"
#include <chrono>
#include <cstdint>
#include <fstream>
#include <thread>

namespace Ailu::Tests
{
    template<typename ApplicationType>
    inline void RunPixWindowValidation(ApplicationType &app, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        namespace dx = RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &swapchains = context.Swapchains();
        auto &queue = context.Queue();
        app.SetMultiThreadRendering(false);
        context.EndFrame();
        queue.WaitIdle();
        RequirePool(g_engine_config._enable_pix && swapchains.Count() == 1u, "PIX fixture requires enabled capture and one primary swapchain");
        RequirePool((PIXGetCaptureState() & PIX_CAPTURE_GPU) == 0u, "PIX fixture must not overlap another capture");

        auto second_window = WindowFactory::Create("M13 PIX second swapchain target", 80u, 60u, kWindow_Hidden);
        second_window->SetEventHandler([](Event &) {});
        swapchains.RegisterWindow(*second_window);
        struct WindowCleanup
        {
            ApplicationType &_app;
            RHI::RHISwapchain &_swapchains;
            Window *_second;
            ~WindowCleanup()
            {
                WindowFocusEvent focus;
                focus._window = _app.GetWindowPtr();
                _app.OnEvent(focus);
                _swapchains.UnregisterWindow(*_second);
            }
        } cleanup{app, swapchains, second_window.get()};
        WindowFocusEvent focus;
        focus._window = second_window.get();
        app.OnEvent(focus);
        RequirePool(swapchains.Count() == 2u && Application::FocusedWindow() == second_window.get(),
                    "PIX capture target must be the second registered window");
        std::ofstream observations(directory / "pix-windows.csv");
        observations << "frame,window_ordinal,hwnd,red,green,blue,alpha,prior_submitted\n";
        std::ofstream capture_states(directory / "pix-capture-states.csv");
        capture_states << "frame,capture_state\n";
        const u64 presents_before = context.GetPresentCount();
        context.Services().TakePixCapture(false);
        for (u32 frame = 0u; frame < 2u; ++frame)
        {
            auto *device = static_cast<dx::D3DContext &>(context).GetDevice();
            D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
            heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            heap_desc.NumDescriptors = 2u;
            Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
            RequirePool(SUCCEEDED(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap))), "PIX fixture RTV heap creation failed");
            auto recording = RHICommandBufferPool::Get("PIX clear both swapchain backbuffers");
            auto *native = static_cast<dx::D3DCommandBuffer *>(recording.get());
            u32 window_ordinal = 0u;
            for (Window *window : {app.GetWindowPtr(), second_window.get()})
            {
                auto texture = swapchains.Backbuffer(*window);
                RequirePool(texture != nullptr, "PIX fixture backbuffer import failed");
                native->RequireAccess(texture.get(), {RHI::EAccessType::kColorAttachmentWrite, RHI::EPipelineStage::kColorAttachment});
                auto rtv = heap->GetCPUDescriptorHandleForHeapStart();
                rtv.ptr += window_ordinal * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
                device->CreateRenderTargetView(texture->NativeResource().As<ID3D12Resource>(), nullptr, rtv);
                const float color[4]{window_ordinal == 0u ? 0.75f : 0.125f, window_ordinal == 0u ? 0.125f : 0.75f, 0.25f, 1.0f};
                native->NativeCmdList()->ClearRenderTargetView(rtv, color, 0u, nullptr);
                observations << frame << ',' << window_ordinal++ << ',' << reinterpret_cast<std::uintptr_t>(window->GetNativeWindowPtr())
                             << ',' << color[0] << ',' << color[1] << ',' << color[2] << ',' << color[3] << ',' << queue.SubmittedValue() << '\n';
            }
            context.ExecuteRHICommandBuffers({recording.get()});
            RHICommandBufferPool::Release(recording);
            swapchains.Present();
            queue.WaitIdle();
            // The PC runtime may report zero for a programmatic GPU capture. Actual Present events are checked by PIX replay.
            capture_states << frame << ',' << PIXGetCaptureState() << '\n';
        }
        RequirePool(context.GetPresentCount() == presents_before + 2u, "PIX fixture did not execute two Present frames");

        std::filesystem::path capture;
        std::uintmax_t last_size = 0u;
        u32 stable_polls = 0u;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (std::chrono::steady_clock::now() < deadline && stable_polls < 3u)
        {
            for (const auto &entry : std::filesystem::directory_iterator(directory))
                if (entry.is_regular_file() && entry.path().extension() == ".wpix")
                {
                    RequirePool(capture.empty() || capture == entry.path(), "PIX fixture produced multiple capture files");
                    capture = entry.path();
                }
            if (!capture.empty())
            {
                const auto size = std::filesystem::file_size(capture);
                if (size > 0u && size == last_size) ++stable_polls;
                else stable_polls = 0u;
                last_size = size;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        RequirePool(!capture.empty() && last_size > 0u && stable_polls >= 3u, "PIX capture file did not finish writing");
        std::ofstream(directory / "pix-multiwindow.json") << "{\"present_frames\":2,\"windows\":2,\"target_ordinal\":1,"
            "\"target_hwnd\":" << reinterpret_cast<std::uintptr_t>(second_window->GetNativeWindowPtr()) << ",\"capture_bytes\":" << last_size
            << ",\"capture_file\":\"" << capture.filename().string() << "\",\"event_replay_verified\":false}";
#else
        throw std::runtime_error("PIX multiwindow validation requires Debug");
#endif
    }
}
