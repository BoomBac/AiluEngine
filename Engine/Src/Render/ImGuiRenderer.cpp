#include "Ext/imgui/backends/imgui_impl_dx12.h"
#include "Render/ImGuiRenderer.h"
#include "Render/RenderConstants.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/DescriptorManager.h"
#include "RHI/DX12/D3DCommandBuffer.h"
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
            AL_ASSERT(s_instance == nullptr);
            s_instance = AL_NEW(ImGuiRenderer);
        }
        void ImGuiRenderer::Shutdown()
        {
            AL_DELETE(s_instance);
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
            if (_descriptor_recording) g_descriptor_mgr->GpuAllocator().CancelRecording(_descriptor_recording);
            _descriptor_recording.reset();
            _imgui_used_rt.clear();
            _frame_open = true;
        }

        Ref<RHI::DX12::DescriptorRecording> ImGuiRenderer::DescriptorRecording()
        {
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
                allocator.AdoptRecording(_descriptor_recording, d3dcmd->GetDescriptorRecording(allocator));
            }
            d3dcmd->SetDescriptorHeap(bind_heap, 1024);
            for (auto &it: _imgui_used_rt)
                it->RequireState(cmd, EResourceState::kPixelShaderResource, kTotalSubRes);
            _imgui_used_rt.clear();

            ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), dxcmd);

            ImGuiIO &io = ImGui::GetIO();
            // Update and Render additional Platform Windows
            if ((io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) && !Application::Get()._is_multi_thread_rendering.load())
            {
                ImGui::UpdatePlatformWindows();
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
            if (tex && std::find(_imgui_used_rt.begin(), _imgui_used_rt.end(), tex) == _imgui_used_rt.end())
            {
                _imgui_used_rt.insert(tex);
            }
        }
    }// namespace Render
}// namespace Ailu
