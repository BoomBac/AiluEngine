#include "RHI/DX12/D3DFormat.h"
#include "Ext/imgui/backends/imgui_impl_dx12.h"
#include "Render/ImGuiRenderer.h"
#include "Framework/ImGui/ImGuiBackendBridge.h"
#include "Render/RenderConstants.h"
#include "Render/RenderingStates.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/DescriptorManager.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DTexture.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Application.h"
#include <atomic>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace Ailu::Render
{
    struct ImGuiFramePayload
    {
        ImGuiFrameInfo _info;
#if defined(DEAR_IMGUI)
        struct OwnedDrawList
        {
            std::vector<ImDrawCmd> _commands;
            std::vector<ImDrawIdx> _indices;
            std::vector<ImDrawVert> _vertices;
            std::unique_ptr<ImDrawList> _header;

            explicit OwnedDrawList(const ImDrawList &source) : _header(std::make_unique<ImDrawList>(source._Data))
            {
                if (!source.CmdBuffer.empty())
                    _commands.assign(source.CmdBuffer.begin(), source.CmdBuffer.end());
                if (!source.IdxBuffer.empty())
                    _indices.assign(source.IdxBuffer.begin(), source.IdxBuffer.end());
                if (!source.VtxBuffer.empty())
                    _vertices.assign(source.VtxBuffer.begin(), source.VtxBuffer.end());
                // Bind only after all potentially throwing copies: an incomplete header must never free standard-owned storage.
                _header->CmdBuffer.Data = _commands.data();
                _header->CmdBuffer.Size = _header->CmdBuffer.Capacity = source.CmdBuffer.Size;
                _header->IdxBuffer.Data = _indices.data();
                _header->IdxBuffer.Size = _header->IdxBuffer.Capacity = source.IdxBuffer.Size;
                _header->VtxBuffer.Data = _vertices.data();
                _header->VtxBuffer.Size = _header->VtxBuffer.Capacity = source.VtxBuffer.Size;
                _header->Flags = source.Flags;
            }
            OwnedDrawList(OwnedDrawList &&) noexcept = default;
            OwnedDrawList &operator=(OwnedDrawList &&) = delete;
            OwnedDrawList(const OwnedDrawList &) = delete;
            OwnedDrawList &operator=(const OwnedDrawList &) = delete;
            ~OwnedDrawList()
            {
                if (_header == nullptr)
                    return;
                // ImDrawList destruction may run on Worker. Its ImVectors only borrow our standard-owned immutable bytes.
                _header->CmdBuffer.Data = nullptr;
                _header->CmdBuffer.Size = _header->CmdBuffer.Capacity = 0;
                _header->IdxBuffer.Data = nullptr;
                _header->IdxBuffer.Size = _header->IdxBuffer.Capacity = 0;
                _header->VtxBuffer.Data = nullptr;
                _header->VtxBuffer.Size = _header->VtxBuffer.Capacity = 0;
            }
        };
        std::vector<OwnedDrawList> _draw_lists;
        std::vector<ImDrawList *> _draw_list_headers;
        ImDrawData _draw_data;
        ImGuiViewport _viewport;
        Ref<ImGuiBackendSnapshot> _backend;
        Ref<RHI::DX12::DescriptorRecording> _descriptor_recording;
        bool _allow_platform_windows = false;
        std::atomic<bool> _consumed{false};
        ~ImGuiFramePayload()
        {
            if (_descriptor_recording)
                RHI::DX12::D3DDescriptorMgr::Get().GpuAllocator().CancelRecording(_descriptor_recording);
            _draw_data.CmdLists.Data = nullptr;
            _draw_data.CmdLists.Size = _draw_data.CmdLists.Capacity = 0;
            // This viewport borrows renderer identity; it never owns platform/backend window state.
            _viewport.RendererUserData = nullptr;
            _viewport.PlatformUserData = nullptr;
            _viewport.DrawData = nullptr;
        }
#endif
    };

    static ImGuiRenderer *s_instance = nullptr;
    Ref<ImGuiBackendOwner> CurrentImGuiBackendOwner()
    {
        if (!Application::IsMainThread())
            throw std::logic_error("ImGui backend owner access requires Main");
        return s_instance != nullptr ? s_instance->_backend_owner : Ref<ImGuiBackendOwner>{};
    }
    void ImGuiRenderer::Init()
    {
        if (s_instance == nullptr)
            s_instance = AL_NEW(ImGuiRenderer);
    }
    void ImGuiRenderer::Shutdown()
    {
        if (s_instance != nullptr)
            AL_DELETE(s_instance);
        s_instance = nullptr;
    }
    bool ImGuiRenderer::IsInitialized() { return s_instance != nullptr; }
    ImGuiRenderer &ImGuiRenderer::Get() { return *s_instance; }

    ImGuiRenderer::ImGuiRenderer()
    {
#if defined(DEAR_IMGUI)
        auto &manager = RHI::DX12::D3DDescriptorMgr::Get();
        auto *heap = manager.GetBindHeap();
        auto &context = static_cast<RHI::DX12::D3DContext &>(GraphicsContext::Get());
        const auto format = RenderConstants::kColorRange == EColorRange::kLDR
            ? ConvertToDXGIFormat(RenderConstants::kLDRFormat) : ConvertToDXGIFormat(RenderConstants::kHDRFormat);
        if (!ImGui_ImplDX12_Init(context.GetDevice(), RenderConstants::kFrameCount, format, heap,
                                heap->GetCPUDescriptorHandleForHeapStart(), heap->GetGPUDescriptorHandleForHeapStart()))
            throw std::runtime_error("ImGui native backend initialization failed");
        _backend_owner = CreateImGuiBackendOwner();
#endif
    }
    ImGuiRenderer::~ImGuiRenderer()
    {
        _pending_payload.reset();
        if (_descriptor_recording)
            RHI::DX12::D3DDescriptorMgr::Get().GpuAllocator().CancelRecording(_descriptor_recording);
    }

    void ImGuiRenderer::BeginFrame()
    {
        if (!Application::IsMainThread())
            throw std::logic_error("ImGui frame preparation requires the main thread");
        // Only our untransferred preparation can be canceled. Older terminal payloads own their own tokens and lists.
        _pending_payload.reset();
        if (_descriptor_recording)
            RHI::DX12::D3DDescriptorMgr::Get().GpuAllocator().CancelRecording(_descriptor_recording);
        _descriptor_recording.reset();
        _frame_open = true;
    }

    Ref<RHI::DX12::DescriptorRecording> ImGuiRenderer::DescriptorRecording()
    {
        if (!Application::IsMainThread() || !_frame_open)
            throw std::logic_error("Legacy texture handles require an open Main ImGui preparation");
        if (!_descriptor_recording)
            _descriptor_recording = RHI::DX12::D3DDescriptorMgr::Get().GpuAllocator().BeginRecording();
        return _descriptor_recording;
    }

    void ImGuiRenderer::SealFrame()
    {
#if defined(DEAR_IMGUI)
        if (!Application::IsMainThread() || !_frame_open)
            throw std::logic_error("ImGui data must be sealed once by its frontend owner");
        const auto *source = ImGui::GetDrawData();
        if (source == nullptr)
            throw std::logic_error("ImGui::Render must finish before sealing draw data");
        if (_next_payload_id == ~u64(0))
            throw std::overflow_error("ImGui payload identity exhausted");
        auto payload = MakeRef<ImGuiFramePayload>();
        auto &context = GraphicsContext::Get();
        payload->_info._frame_id = context.HasProducingFrame() ? context.GetProducingFrameId() : ~u64(0);
        payload->_info._payload_id = _next_payload_id++;
        payload->_info._draw_lists = static_cast<u32>(source->CmdListsCount);
        payload->_info._vertices = static_cast<u32>(source->TotalVtxCount);
        payload->_info._indices = static_cast<u32>(source->TotalIdxCount);
        auto &data = payload->_draw_data;
        data.Valid = source->Valid;
        data.CmdListsCount = source->CmdListsCount;
        data.TotalIdxCount = source->TotalIdxCount;
        data.TotalVtxCount = source->TotalVtxCount;
        data.DisplayPos = source->DisplayPos;
        data.DisplaySize = source->DisplaySize;
        data.FramebufferScale = source->FramebufferScale;
        payload->_draw_lists.reserve(source->CmdListsCount);
        payload->_draw_list_headers.reserve(source->CmdListsCount);
        for (const auto *list : source->CmdLists)
        {
            auto &clone = payload->_draw_lists.emplace_back(*list);
            payload->_draw_list_headers.push_back(clone._header.get());
            for (const auto &command : clone._commands)
            {
                if (command.UserCallback != nullptr && command.UserCallback != ImDrawCallback_ResetRenderState)
                    payload->_info._requires_owner_thread = true;
            }
        }
        data.CmdLists.Data = payload->_draw_list_headers.data();
        data.CmdLists.Size = data.CmdLists.Capacity = static_cast<int>(payload->_draw_list_headers.size());
        if (source->OwnerViewport != nullptr)
        {
            payload->_viewport.ID = source->OwnerViewport->ID;
            payload->_viewport.Pos = source->OwnerViewport->Pos;
            payload->_viewport.Size = source->OwnerViewport->Size;
            payload->_viewport.RendererUserData = source->OwnerViewport->RendererUserData;
        }
        payload->_viewport.DrawData = &data;
        data.OwnerViewport = &payload->_viewport;
        payload->_backend = CaptureImGuiBackendSnapshot(_backend_owner);
        payload->_descriptor_recording = std::exchange(_descriptor_recording, {});
        payload->_allow_platform_windows = (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0u &&
                                          !Application::Get()._is_multi_thread_rendering.load();
        _pending_payload = std::move(payload);
        _frame_open = false;
#endif
    }

    Ref<ImGuiFramePayload> ImGuiRenderer::TakeFramePayload()
    {
        if (!Application::IsMainThread())
            throw std::logic_error("ImGui terminal handoff requires the frontend owner");
        if (_frame_open)
            throw std::logic_error("ImGui terminal handoff requires sealed draw data");
        return std::exchange(_pending_payload, {});
    }
    ImGuiFrameInfo ImGuiRenderer::FrameInfo(const Ref<ImGuiFramePayload> &payload)
    {
        return payload ? payload->_info : ImGuiFrameInfo{};
    }

    void ImGuiRenderer::Render(RHICommandBuffer *cmd)
    {
        if (!Application::IsMainThread())
            throw std::logic_error("Backend ImGui rendering requires an explicit sealed frame payload");
        if (_frame_open)
            SealFrame();
        Render(cmd, TakeFramePayload());
    }
    void ImGuiRenderer::Render(RHICommandBuffer *cmd, const Ref<ImGuiFramePayload> &payload)
    {
#if defined(DEAR_IMGUI)
        if (!payload)
            return;
        if (payload->_info._requires_owner_thread && !GraphicsContext::Get().IsFrontendOwnerThread())
            throw std::logic_error("ImGui user callbacks require the owner terminal compatibility path");
        bool expected = false;
        if (!payload->_consumed.compare_exchange_strong(expected, true))
            throw std::logic_error("ImGui payload was already consumed");
        if (payload->_info._frame_id != ~u64(0) && payload->_info._frame_id != RenderingStates::RenderData()._frame_id)
            throw std::logic_error("ImGui payload does not belong to the consuming render frame");
        auto *native = static_cast<RHI::DX12::D3DCommandBuffer *>(cmd);
        auto &allocator = RHI::DX12::D3DDescriptorMgr::Get().GpuAllocator();
        if (payload->_descriptor_recording)
        {
            for (const auto &resource : payload->_descriptor_recording->_resources)
                native->RequireState(resource, EResourceState::kPixelShaderResource);
            allocator.AdoptRecording(payload->_descriptor_recording, native->GetDescriptorRecording(allocator));
            payload->_descriptor_recording.reset();
        }
        RenderImGuiBackendSnapshot(cmd, &payload->_draw_data, payload->_backend);
        if (payload->_allow_platform_windows)
        {
            if (!GraphicsContext::Get().IsFrontendOwnerThread())
                throw std::logic_error("Secondary ImGui windows require single-thread owner rendering");
            ImGui::UpdatePlatformWindows();
            const auto recording = native->GetDescriptorRecording(allocator);
            if (ImGui::GetPlatformIO().Viewports.Size > 1 && !recording->_resources.empty())
            {
                auto prepare = RHICommandBufferPool::Get("ImGui platform texture states");
                auto *states = static_cast<RHI::DX12::D3DCommandBuffer *>(prepare.get());
                for (const auto &resource : recording->_resources)
                    states->RequireState(resource, EResourceState::kPixelShaderResource);
                auto &context = GraphicsContext::Get();
                context.WaitForFence(context.ExecuteRHICommandBuffers({prepare.get()}));
                RHICommandBufferPool::Release(prepare);
            }
            ImGui::RenderPlatformWindowsDefault(nullptr, native->NativeCmdList());
        }
        native->ResetGraphicsStateCache();
#endif
    }

    void ImGuiRenderer::RecordImguiUsedTexture(RenderTexture *texture)
    {
#if defined(DEAR_IMGUI)
        if (texture != nullptr)
        {
            const auto &resource = static_cast<RHI::DX12::D3DRenderTexture *>(texture)->Resource();
            auto recording = DescriptorRecording();
            if (resource && (recording->_resources.empty() || recording->_resources.back().Get() != resource.Get()))
                recording->_resources.emplace_back(resource);
        }
#endif
    }
}
