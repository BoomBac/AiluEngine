#include "Framework/ImGui/ImGuiBackendBridge.h"
#include "Framework/Common/Application.h"
#include "Render/GraphicsContext.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "Ext/imgui/imgui.h"
#include "Ext/imgui/backends/imgui_impl_dx12.h"
#include <atomic>
#include <cstring>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include <vector>

// Only the vendor TU sees this namespace substitution. The engine and ImGui core retain their real context APIs.
namespace CapturedImGui
{
    using namespace ::ImGui;
    namespace
    {
        thread_local ImGuiIO *s_io = nullptr;
        thread_local ImGuiContext *s_context = nullptr;
    }
    ImGuiIO &GetIO() { return s_io != nullptr ? *s_io : ::ImGui::GetIO(); }
    ImGuiContext *GetCurrentContext() { return s_io != nullptr ? s_context : ::ImGui::GetCurrentContext(); }
}

// Keep the renderer body in the vendor source; public device mutation APIs below supply the owner boundary.
void ImGui_ImplDX12_InvalidateDeviceObjectsUnchecked();
bool ImGui_ImplDX12_CreateDeviceObjectsUnchecked();
void ImGui_ImplDX12_NewFrameUnchecked();
#define ImGui CapturedImGui
#define ImGui_ImplDX12_InvalidateDeviceObjects ImGui_ImplDX12_InvalidateDeviceObjectsUnchecked
#define ImGui_ImplDX12_CreateDeviceObjects ImGui_ImplDX12_CreateDeviceObjectsUnchecked
#define ImGui_ImplDX12_NewFrame ImGui_ImplDX12_NewFrameUnchecked
#include "Ext/imgui/backends/imgui_impl_dx12.cpp"
#undef ImGui_ImplDX12_NewFrame
#undef ImGui_ImplDX12_CreateDeviceObjects
#undef ImGui_ImplDX12_InvalidateDeviceObjects
#undef ImGui

namespace Ailu::Render
{
    struct ImGuiBackendOwner
    {
    public:
        struct RingSlot
        {
            u64 _fence = 0u;
            const void *_pending_use = nullptr;
        };
        ImGuiContext *_context = nullptr;
        ImGui_ImplDX12_Data *_backend_data = nullptr;
        ImGui_ImplDX12_ViewportData *_viewport_data = nullptr;
        std::mutex _mutex;
        std::vector<RingSlot> _slots;
        bool _rendering = false;
        bool _device_objects_initialized = false; // Main-only device mutation history; invalidation does not reset it.
        std::atomic<u64> _outstanding_snapshots{0u};
    };

    struct ImGuiBackendSnapshot
    {
    public:
        Ref<ImGuiBackendOwner> _owner;
        ImGui_ImplDX12_Data _data;
        Microsoft::WRL::ComPtr<ID3D12Device> _device;
        Microsoft::WRL::ComPtr<ID3D12RootSignature> _root_signature;
        Microsoft::WRL::ComPtr<ID3D12PipelineState> _pipeline_state;
        Microsoft::WRL::ComPtr<ID3D12Resource> _font_texture;
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> _descriptor_heap;
        std::atomic<bool> _counted{false};
        std::atomic<bool> _recording_started{false};
        ~ImGuiBackendSnapshot() { ReleaseOutstanding(); }
        void ReleaseOutstanding()
        {
            if (_counted.exchange(false, std::memory_order_acq_rel))
                _owner->_outstanding_snapshots.fetch_sub(1u, std::memory_order_release);
        }
    };

    namespace
    {
        void RequireMainBackendOwner()
        {
            if (!Application::IsMainThread() || CapturedImGui::s_io != nullptr)
                throw std::logic_error("ImGui backend maintenance/capture requires the Main owner outside native rendering");
        }

        Ref<ImGuiBackendOwner> PrepareDeviceMutation()
        {
            RequireMainBackendOwner();
            auto *data = ImGui_ImplDX12_GetBackendData();
            if (data == nullptr)
                throw std::logic_error("ImGui device mutation requires an initialized renderer backend");
            auto owner = CurrentImGuiBackendOwner();
            if (owner != nullptr && (owner->_context != ImGui::GetCurrentContext() || owner->_backend_data != data))
                throw std::logic_error("ImGui device mutation does not match the live primary backend owner");
            const bool initial_creation = owner != nullptr ? !owner->_device_objects_initialized :
                data->pPipelineState == nullptr && data->pRootSignature == nullptr && data->pFontTextureResource == nullptr;
            if (owner == nullptr && !initial_creation)
                throw std::logic_error("ImGui device rebuilding requires the existing primary backend owner");
            auto &context = GraphicsContext::Get();
            if (!initial_creation && !context.TryWaitForDestructiveRenderBoundary("ImGui device object mutation"))
                throw std::logic_error("ImGui device rebuilding requires a sealed, drained rendering boundary");
            return owner;
        }

        void RequireNoOutstandingSnapshots(const Ref<ImGuiBackendOwner> &owner)
        {
            // GPU idle alone cannot cover CPU payloads or manually recorded lists that have not reached actual submit.
            if (owner != nullptr && owner->_outstanding_snapshots.load(std::memory_order_acquire) != 0u)
                throw std::logic_error("ImGui fixed font descriptor cannot change while captured snapshots are unsubmitted");
        }

        class CapturedBackendScope
        {
        public:
            explicit CapturedBackendScope(ImGuiBackendSnapshot &snapshot)
                : _previous_io(CapturedImGui::s_io), _previous_context(CapturedImGui::s_context)
            {
                _io.BackendRendererUserData = &snapshot._data;
                CapturedImGui::s_io = &_io;
                CapturedImGui::s_context = snapshot._owner->_context;
            }
            ~CapturedBackendScope()
            {
                CapturedImGui::s_io = _previous_io;
                CapturedImGui::s_context = _previous_context;
            }
        private:
            ImGuiIO _io;
            ImGuiIO *_previous_io;
            ImGuiContext *_previous_context;
        };

        class BackendRenderScope
        {
        public:
            explicit BackendRenderScope(ImGuiBackendOwner &owner) : _owner(owner)
            {
                std::lock_guard lock(_owner._mutex);
                if (_owner._rendering)
                    throw std::logic_error("Primary ImGui native rendering must remain ordered on its consuming owner");
                _owner._rendering = true;
            }
            ~BackendRenderScope()
            {
                std::lock_guard lock(_owner._mutex);
                _owner._rendering = false;
            }
        private:
            ImGuiBackendOwner &_owner;
        };

        struct RingUse
        {
            Ref<ImGuiBackendOwner> _owner;
            Ref<ImGuiBackendSnapshot> _snapshot;
            u32 _index = 0u;
            bool _active = false;
            bool _submitted = false;
            bool _uncertain = false;
            ~RingUse()
            {
                // D3D tracked owners release only for unsubmitted cancellation or true completion, never an unfenced started submission.
                if (!_active || _submitted || _uncertain)
                    return;
                std::lock_guard lock(_owner->_mutex);
                auto &slot = _owner->_slots[_index];
                if (slot._pending_use == this)
                    slot._pending_use = nullptr;
                _snapshot->ReleaseOutstanding();
            }
            void Submitted(u64 fence)
            {
                if (fence == 0u || fence == std::numeric_limits<u64>::max())
                {
                    _uncertain = true;
                    throw std::runtime_error("ImGui ring upload has no valid actual submission fence");
                }
                std::lock_guard lock(_owner->_mutex);
                auto &slot = _owner->_slots[_index];
                if (!_active || slot._pending_use != this)
                    throw std::logic_error("ImGui ring submission lost its pending upload owner");
                slot._fence = fence;
                slot._pending_use = nullptr;
                _submitted = true;
                _snapshot->ReleaseOutstanding();
            }
        };
    }

    void EnsureImGuiBackendDeviceObjects()
    {
        RequireMainBackendOwner();
        auto *data = ImGui_ImplDX12_GetBackendData();
        if (data == nullptr)
            throw std::logic_error("ImGui DX12 backend is not initialized");
        if (data->pPipelineState != nullptr)
            return;
        auto owner = PrepareDeviceMutation();
        auto &context = GraphicsContext::Get();
        auto pause = context.PauseSubmission();
        context.WaitForGpu();
        RequireNoOutstandingSnapshots(owner);
        ImGui_ImplDX12_NewFrameUnchecked();
        if (data->pPipelineState == nullptr)
            throw std::runtime_error("ImGui DX12 device object creation failed");
        if (owner != nullptr)
            owner->_device_objects_initialized = true;
    }

    u64 ImGuiBackendOutstandingSnapshotCount(const Ref<ImGuiBackendOwner> &owner)
    {
        return owner != nullptr ? owner->_outstanding_snapshots.load(std::memory_order_acquire) : 0u;
    }

    Ref<ImGuiBackendOwner> CreateImGuiBackendOwner()
    {
        RequireMainBackendOwner();
        auto *data = ImGui_ImplDX12_GetBackendData();
        if (data == nullptr)
            throw std::logic_error("ImGui backend owner requires prior renderer initialization");
        auto *viewport = ImGui::GetMainViewport();
        auto *native_viewport = static_cast<ImGui_ImplDX12_ViewportData *>(viewport->RendererUserData);
        if (native_viewport == nullptr || data->numFramesInFlight == 0u || native_viewport->NumFramesInFlight != data->numFramesInFlight)
            throw std::logic_error("ImGui primary viewport upload ring is not initialized");
        if (native_viewport->FrameIndex != std::numeric_limits<UINT>::max())
            throw std::logic_error("ImGui backend upload ownership must be captured before its first native render");
        auto owner = MakeRef<ImGuiBackendOwner>();
        owner->_context = ImGui::GetCurrentContext();
        owner->_backend_data = data;
        owner->_viewport_data = native_viewport;
        owner->_device_objects_initialized = data->pPipelineState != nullptr || data->pFontTextureResource != nullptr;
        owner->_slots.resize(data->numFramesInFlight);
        return owner;
    }

    Ref<ImGuiBackendSnapshot> CaptureImGuiBackendSnapshot(const Ref<ImGuiBackendOwner> &owner)
    {
        EnsureImGuiBackendDeviceObjects();
        auto *data = ImGui_ImplDX12_GetBackendData();
        if (owner == nullptr || owner != CurrentImGuiBackendOwner() || owner->_context != ImGui::GetCurrentContext() || owner->_backend_data != data ||
            owner->_viewport_data != ImGui::GetMainViewport()->RendererUserData || owner->_slots.size() != data->numFramesInFlight)
            throw std::logic_error("ImGui capture owner does not match the live initialized primary backend");
        static_assert(std::is_trivially_copyable_v<ImGui_ImplDX12_Data>);
        auto snapshot = MakeRef<ImGuiBackendSnapshot>();
        snapshot->_owner = owner;
        snapshot->_data = *data;
        snapshot->_device = data->pd3dDevice;
        snapshot->_root_signature = data->pRootSignature;
        snapshot->_pipeline_state = data->pPipelineState;
        snapshot->_font_texture = data->pFontTextureResource;
        snapshot->_descriptor_heap = data->pd3dSrvDescHeap;
        owner->_outstanding_snapshots.fetch_add(1u, std::memory_order_acq_rel);
        snapshot->_counted.store(true, std::memory_order_release);
        return snapshot;
    }

    void RenderImGuiBackendSnapshot(RHICommandBuffer *cmd, ImDrawData *draw_data, const Ref<ImGuiBackendSnapshot> &snapshot)
    {
        if (cmd == nullptr || draw_data == nullptr || snapshot == nullptr || snapshot->_owner == nullptr)
            throw std::invalid_argument("ImGui native rendering requires a command list, captured draw data and backend snapshot");
        auto &owner = *snapshot->_owner;
        if (draw_data->OwnerViewport == nullptr || draw_data->OwnerViewport->RendererUserData != owner._viewport_data)
            throw std::logic_error("ImGui draw payload does not name its captured primary renderer viewport");
        if (snapshot->_recording_started.exchange(true, std::memory_order_acq_rel))
            throw std::logic_error("An ImGui backend snapshot may be consumed only once");
        if (draw_data->DisplaySize.x <= 0.0f || draw_data->DisplaySize.y <= 0.0f)
        {
            snapshot->ReleaseOutstanding();
            return;
        }
        for (int list_index = 0; list_index < draw_data->CmdListsCount; ++list_index)
        {
            const auto *list = draw_data->CmdLists[list_index];
            for (const auto &draw : list->CmdBuffer)
            {
                if (draw.UserCallback != nullptr && draw.UserCallback != ImDrawCallback_ResetRenderState && !Application::IsMainThread())
                    throw std::logic_error("ImGui custom callbacks require the explicit Main compatibility boundary");
            }
        }
        auto *native_cmd = static_cast<RHI::DX12::D3DCommandBuffer *>(cmd);
        BackendRenderScope recording(owner);
        const u32 next_index = (owner._viewport_data->FrameIndex + 1u) % snapshot->_data.numFramesInFlight;
        u64 previous_fence = 0u;
        {
            std::lock_guard lock(owner._mutex);
            const auto &slot = owner._slots[next_index];
            if (slot._pending_use != nullptr)
                throw std::logic_error("ImGui upload ring reuse reached a recording without an actual submission fence");
            previous_fence = slot._fence;
        }
        if (previous_fence != 0u)
            GraphicsContext::Get().WaitForFence(previous_fence);
        auto use = MakeRef<RingUse>();
        use->_owner = snapshot->_owner;
        use->_snapshot = snapshot;
        use->_index = next_index;
        // Register every allocating sidecar before vendor recording; a failed registration cannot leave an unowned pending ring use.
        native_cmd->RetainSubmissionOwner(snapshot);
        native_cmd->RetainSubmissionOwner(use);
        native_cmd->AddPostSubmitCallback([use](u64 fence) { use->Submitted(fence); });
        {
            std::lock_guard lock(owner._mutex);
            owner._slots[next_index]._pending_use = use.get();
            use->_active = true;
        }
        CapturedBackendScope captured(*snapshot);
        native_cmd->SetDescriptorHeap(snapshot->_data.pd3dSrvDescHeap, 1024);
        ImGui_ImplDX12_RenderDrawData(draw_data, native_cmd->NativeCmdList());
        const auto &buffers = owner._viewport_data->FrameRenderBuffers[next_index];
        native_cmd->RetainResource(buffers.IndexBuffer);
        native_cmd->RetainResource(buffers.VertexBuffer);
        native_cmd->ResetGraphicsStateCache();
    }
}

void ImGui_ImplDX12_NewFrame()
{
    Ailu::Render::EnsureImGuiBackendDeviceObjects();
}

bool ImGui_ImplDX12_CreateDeviceObjects()
{
    auto owner = Ailu::Render::PrepareDeviceMutation();
    auto &context = Ailu::Render::GraphicsContext::Get();
    auto pause = context.PauseSubmission();
    context.WaitForGpu();
    Ailu::Render::RequireNoOutstandingSnapshots(owner);
    const bool created = ImGui_ImplDX12_CreateDeviceObjectsUnchecked();
    if (owner != nullptr && created)
        owner->_device_objects_initialized = true;
    return created;
}

void ImGui_ImplDX12_InvalidateDeviceObjects()
{
    auto owner = Ailu::Render::PrepareDeviceMutation();
    auto &context = Ailu::Render::GraphicsContext::Get();
    auto pause = context.PauseSubmission();
    context.WaitForGpu();
    Ailu::Render::RequireNoOutstandingSnapshots(owner);
    ImGui_ImplDX12_InvalidateDeviceObjectsUnchecked();
}
