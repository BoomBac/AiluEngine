#include "RHI/DX12/D3DFormat.h"
#include "Ext/imgui/backends/imgui_impl_dx12.h"
#include "Render/ImGuiRenderer.h"
#include "Render/RenderConstants.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/DescriptorManager.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DTexture.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Application.h"

namespace Ailu
{
    namespace Render
    {
        static RHI::DX12::D3DDescriptorMgr *g_descriptor_mgr = nullptr;
        static ImGuiRenderer *s_instance = nullptr;
        void ImGuiRenderer::Init()
        {
            if (s_instance != nullptr)
                return;
            s_instance = AL_NEW(ImGuiRenderer);
        }
        void ImGuiRenderer::Shutdown()
        {
            if (s_instance == nullptr)
                return;
            AL_DELETE(s_instance);
            s_instance = nullptr;
        }
        bool ImGuiRenderer::IsInitialized()
        {
            return s_instance != nullptr;
        }
        ImGuiRenderer &ImGuiRenderer::Get()
        {
            return *s_instance;
        }
        ImGuiRenderer::ImGuiRenderer()
        {
#if defined(DEAR_IMGUI)
            g_descriptor_mgr = &RHI::DX12::D3DDescriptorMgr::Get();
            auto bind_heap = g_descriptor_mgr->GetBindHeap();
            auto [cpu_handle, gpu_handle] = std::make_tuple(bind_heap->GetCPUDescriptorHandleForHeapStart(), bind_heap->GetGPUDescriptorHandleForHeapStart());
            auto &d3d_ctx = static_cast<RHI::DX12::D3DContext &>(GraphicsContext::Get());
            auto backbuffer_format = RenderConstants::kColorRange == EColorRange::kLDR ? ConvertToDXGIFormat(RenderConstants::kLDRFormat) : ConvertToDXGIFormat(RenderConstants::kHDRFormat);
            auto ret = ImGui_ImplDX12_Init(d3d_ctx.GetDevice(), RenderConstants::kFrameCount, backbuffer_format, bind_heap, cpu_handle, gpu_handle);
#endif
        }
        ImGuiRenderer::~ImGuiRenderer()
        {
            if (_descriptor_recording) g_descriptor_mgr->GpuAllocator().CancelRecording(_descriptor_recording);
        }

        void ImGuiRenderer::BeginFrame()
        {
            if (!Application::IsMainThread()) throw std::logic_error("ImGui frame preparation requires the main thread");
            if (_descriptor_recording) g_descriptor_mgr->GpuAllocator().CancelRecording(_descriptor_recording);
            _descriptor_recording.reset();
            _frame_open = true;
        }

        Ref<RHI::DX12::DescriptorRecording> ImGuiRenderer::DescriptorRecording()
        {
            if (!Application::IsMainThread()) throw std::logic_error("Legacy texture handle queries require the main thread");
            if (!_frame_open) throw std::logic_error("Legacy texture handle requested outside an ImGui frame; use an explicit command owner");
            if (!_descriptor_recording) _descriptor_recording = g_descriptor_mgr->GpuAllocator().BeginRecording();
            return _descriptor_recording;
        }

        void ImGuiRenderer::Render(RHICommandBuffer *cmd)
        {
#if !defined(DEAR_IMGUI)
            return;
#endif
            auto d3dcmd = static_cast<RHI::DX12::D3DCommandBuffer *>(cmd);
            auto dxcmd = d3dcmd->NativeCmdList();
            auto bind_heap = g_descriptor_mgr->GetBindHeap();
            if (_descriptor_recording)
            {
                auto &allocator = g_descriptor_mgr->GpuAllocator();
                for (const auto &resource : _descriptor_recording->_resources)
                    d3dcmd->RequireState(resource, EResourceState::kPixelShaderResource);
                allocator.AdoptRecording(_descriptor_recording, d3dcmd->GetDescriptorRecording(allocator));
            }
            d3dcmd->SetDescriptorHeap(bind_heap, 1024);

            ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), dxcmd);

            ImGuiIO &io = ImGui::GetIO();
            // Update and Render additional Platform Windows
            if ((io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) && !Application::Get()._is_multi_thread_rendering.load())
            {
                ImGui::UpdatePlatformWindows();
                const auto recording = d3dcmd->GetDescriptorRecording(g_descriptor_mgr->GpuAllocator());
                if (ImGui::GetPlatformIO().Viewports.Size > 1 && !recording->_resources.empty())
                {
                    // Present records into a fresh list after its input producers were submitted. The legacy backend
                    // executes platform windows on private queues before this primary list is submitted, so publish
                    // the captured input versions' read states first. Its public API exposes no queue-wait hook.
                    auto prepare = RHICommandBufferPool::Get("ImGui platform texture states");
                    auto *native_prepare = static_cast<RHI::DX12::D3DCommandBuffer *>(prepare.get());
                    for (const auto &resource : recording->_resources)
                        native_prepare->RequireState(resource, EResourceState::kPixelShaderResource);
                    auto &context = GraphicsContext::Get();
                    context.WaitForFence(context.ExecuteRHICommandBuffers({prepare.get()}));
                    RHICommandBufferPool::Release(prepare);
                }
                ImGui::RenderPlatformWindowsDefault(nullptr, (void *) dxcmd);
            }
            // The legacy secondary-window backend waits its own queue fence in SwapBuffers before returning.
            _descriptor_recording.reset();
            _frame_open = false;
            // The ImGui backend binds native pipeline, root, and IA state outside D3DCommandBuffer's cache.
            d3dcmd->ResetGraphicsStateCache();
        }
        void ImGuiRenderer::RecordImguiUsedTexture(RenderTexture *tex)
        {
#if !defined(DEAR_IMGUI)
            return;
#endif
            if (tex != nullptr)
            {
                const auto &resource = static_cast<RHI::DX12::D3DRenderTexture *>(tex)->Resource();
                auto recording = DescriptorRecording();
                if (resource && (recording->_resources.empty() || recording->_resources.back().Get() != resource.Get()))
                    recording->_resources.emplace_back(resource);
            }
        }
    }// namespace Render
}// namespace Ailu
