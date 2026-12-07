#pragma once
#include "Framework/Core/CoreMinimal.h"
namespace Ailu::RHI::DX12 { struct DescriptorRecording; class D3DDescriptorMgr; }

namespace Ailu::Render
{
    class RHICommandBuffer;
    class RenderTexture;
    struct ImGuiFramePayload;
    struct ImGuiBackendOwner;
    struct ImGuiFrameInfo
    {
        u64 _frame_id = ~u64(0);
        u64 _payload_id = 0u;
        u32 _draw_lists = 0u;
        u32 _vertices = 0u;
        u32 _indices = 0u;
        bool _requires_owner_thread = false;
    };
    class AILU_API ImGuiRenderer
    {
    public:
        static void Init();
        static void Shutdown();
        static bool IsInitialized();
        static ImGuiRenderer &Get();
        ImGuiRenderer();
        ~ImGuiRenderer();
        // Main-only immediate compatibility; backend terminals must use an explicit sealed payload.
        void Render(RHICommandBuffer *cmd);
        void Render(RHICommandBuffer *cmd, const Ref<ImGuiFramePayload> &payload);
        void BeginFrame();
        void SealFrame();
        Ref<ImGuiFramePayload> TakeFramePayload();
        static ImGuiFrameInfo FrameInfo(const Ref<ImGuiFramePayload> &payload);
        void RecordImguiUsedTexture(RenderTexture *tex);
    private:
        friend class RHI::DX12::D3DDescriptorMgr;
        friend AILU_API Ref<ImGuiBackendOwner> CurrentImGuiBackendOwner();
        Ref<RHI::DX12::DescriptorRecording> DescriptorRecording();
        Ref<RHI::DX12::DescriptorRecording> _descriptor_recording;
        Ref<ImGuiFramePayload> _pending_payload;
        Ref<ImGuiBackendOwner> _backend_owner;
        u64 _next_payload_id = 1u;
        bool _frame_open = false;
    };
}
