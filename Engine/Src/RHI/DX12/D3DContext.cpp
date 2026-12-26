#include <thread>
#include <optional>
#include <algorithm>
#include "Framework/Common/StringConversion.h"
#include "Render/GpuResourceRegistry.h"
#include "Render/GfxCommand.h"
#include "Render/ShaderNameRegistry.h"
#include "Render/RenderTexturePool.h"
#include "RHI/DX12/D3DFormat.h"
#include "RHI/DX12/D3DDeviceCaps.h"
#include "RHI/DX12/D3DContext.h"
#include <d3dx12.h>
#include "RHI/DX12/D3DGpuMemoryAllocator.h"
#include "RHI/DX12/DescriptorManager.h"
#include "RHI/DX12/D3DPipelineCache.h"
#include "Render/PsoCompiler.h"
#include "Render/GpuCommandWorker.h"
#include "Render/FrameResource.h"
#include "Platform/WinWindow.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Common/Container.hpp"
#include "RHI/DX12/UploadBuffer.h"
#include "Render/Shader.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/MemoryDebugService.h"
//#include "Ext/imgui/backends/imgui_impl_dx12.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Assert.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/RenderDebugConfig.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/StreamlineDx12Bridge.h"
#include "RHI/DX12/D3DRootSignaturePool.h"
#include "RHI/DX12/D3DGPUTimer.h"
#include "RHI/DX12/D3DSwapchain.h"
#include "RHI/DX12/GPUResourceManager.h"
#include "RHI/DX12/dxhelper.h"
#include "Render/Buffer.h"
#include "Render/Gizmo.h"
#include "Render/GpuResource.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/Texture.h"
#include "Render/Material.h"
#include "Render/RenderingData.h"
#include "Render/RenderingStates.h"
#include "Render/ShaderArtifactCache.h"
#if AILU_ENABLE_FRAME_DEBUGGER
#include "Render/FrameDebugger/FrameCaptureService.h"
#include "Render/FrameDebugger/FrameCaptureSession.h"
#include "Render/FrameDebugger/FrameCaptureWriter.h"
#include "Render/FrameDebugger/FrameCaptureTypes.h"
#include "Render/RenderGraph/RenderGraph.h"
#endif
#include "pch.h"
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <dxgidebug.h>
#include <limits>
#include <memory>
#include <stack>
#include <stdexcept>

#include "RHI/DX12/D3DBuffer.h"
#include "RHI/DX12/D3DGraphicsPipelineState.h"
#include <RHI/DX12/D3DShader.h>
#include <RHI/DX12/D3DTexture.h>
#include <d3d11.h>
#include <d3d12sdklayers.h>

#include "RHI/DX12/RayTracing/D3DRayTracingGeometry.h"
#include "RHI/DX12/RayTracing/D3DRayTracingScene.h"
#include "RHI/DX12/RayTracing/D3DRayTracingShader.h"
#include "Render/RayTracing/RayTracingShader.h"

#include "Framework/Common/EngineConfig.h"

#include "Ext/pix/Include/WinPixEventRuntime/pix3.h"
#include "Ext/renderdoc_app.h"//1.35
#ifdef DEAR_IMGUI
#include <Render/ImGuiRenderer.h>
#include "Ext/imgui/imgui.h"
#endif
#include <chrono>
#include <atomic>

//#define D3D_DEBUG_LAYER 1

using namespace Ailu::Render;

namespace Ailu::RHI::DX12
{
    u64 AllocateBindlessOwnerIdentity()
    {
        static std::atomic<u64> s_next_owner{1u};
        auto owner = s_next_owner.load(std::memory_order_relaxed);
        for (;;)
        {
            if (owner == UINT64_MAX) throw std::overflow_error("Bindless owner identity exhausted");
            if (s_next_owner.compare_exchange_weak(owner, owner + 1u, std::memory_order_relaxed)) return owner;
        }
    }
    namespace
    {
        void ValidateBufferReadback(ID3D12Resource *resource, u64 size)
        {
            if (resource == nullptr || size == 0u || resource->GetDesc().Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ||
                size > resource->GetDesc().Width || size > std::numeric_limits<SIZE_T>::max())
                throw std::invalid_argument("Buffer readback requires a nonempty in-bounds byte range");
            D3D12_HEAP_PROPERTIES heap{};
            ThrowIfFailed(resource->GetHeapProperties(&heap, nullptr));
            if (heap.Type == D3D12_HEAP_TYPE_READBACK)
                throw std::invalid_argument("CPU readback memory cannot be a GPU copy source");
        }

        Ref<FrameSubmissionCompletion> PrepareFrameCompletion(GraphicsContext &context)
        {
            auto *manager = FrameResourceManager::TryGet();
            const auto ticket = manager != nullptr ? manager->TryCaptureActiveProducingTicket() : FrameTicket{};
            auto completion = MakeRef<FrameSubmissionCompletion>(ticket);
            if (ticket.IsValid())
            {
                if (context.HasProducingFrame() && context.GetProducingFrameId() != ticket._frame_id)
                    throw std::logic_error("Terminal frame identity differs from the acquired slot");
                manager->CloseFrontendUploadPhase();
                if (!context.IsSubmissionFrameAdmitted(ticket._frame_id))
                    manager->SealFrameResources(ticket);
            }
            if (g_pRenderTexturePool != nullptr)
                completion->_standalone_rts = g_pRenderTexturePool->SealStandaloneRTs();
            return completion;
        }

        void ValidateBufferReadbackSource(GpuResource *resource, u64 size)
        {
            auto *buffer = dynamic_cast<GPUBuffer *>(resource);
            if (buffer == nullptr || ValidateBufferRange(buffer->GetResourceDesc(), 0u, size) != nullptr ||
                !HasAnyFlags(buffer->GetResourceDesc()._usage, EBufferUsage::kCopySource))
                throw std::invalid_argument("Buffer readback requires copy source usage and a range within requested bytes");
        }

        inline D3DGPUBuffer *AsD3DBuffer(GpuResource *res)
        {
            if (res == nullptr)
                return nullptr;
            const EGpuResType type = res->GetResourceType();
            if ((type == EGpuResType::kBuffer || type == EGpuResType::kRWBuffer) && res->CurrentBufferDataVersion() != nullptr)
                return static_cast<D3DGPUBuffer *>(res);
            return nullptr;
        }

        void ValidateIndirectBuffer(D3DGPUBuffer *buffer, u64 offset, u64 argument_size)
        {
            if (buffer == nullptr || offset % sizeof(u32) != 0u ||
                !HasAnyFlags(buffer->GetResourceDesc()._usage, EBufferUsage::kIndirect) ||
                ValidateBufferRange(buffer->GetResourceDesc(), offset, argument_size) != nullptr)
                throw std::invalid_argument("Indirect execution requires indirect usage and an aligned in-bounds argument range");
        }

        void ReadMappedBuffer(ID3D12Resource *resource, u64 size, const std::function<void(u8 *)> &callback)
        {
            const D3D12_RANGE range{0u, static_cast<SIZE_T>(size)}, no_write{0u, 0u};
            u8 *data = nullptr;
            ThrowIfFailed(resource->Map(0u, &range, reinterpret_cast<void **>(&data)));
            try { callback(data); }
            catch (...)
            {
                resource->Unmap(0u, &no_write);
                throw;
            }
            resource->Unmap(0u, &no_write);
        }

        void QueueBufferReadback(D3DCommandBuffer *command, ComPtr<ID3D12Fence> fence, ReadbackBufferPool::Lease destination,
                                 ComPtr<ID3D12Resource> source, u64 size, std::function<void(u8 *)> callback)
        {
            command->AddPostSubmitCallback([fence, destination, source, size, callback = std::move(callback)](u64 fence_value)
            {
                try
                {
                    const auto completion = JobSystem::Get().Dispatch([fence, destination, source, size, fence_value, callback]
                    {
                        while (fence->GetCompletedValue() < fence_value) std::this_thread::yield();
                        ReadMappedBuffer(destination.Get(), size, callback);
                    });
                    // Pool/queue exhaustion can return an already-failed future rather than throw from Dispatch.
                    if (completion.IsReady()) completion.Get();
                }
                catch (...)
                {
                    // A failed job allocation must not return this lease while its submitted copy is still executing.
                    while (fence->GetCompletedValue() < fence_value) std::this_thread::yield();
                    throw;
                }
            });
        }

        // The D3D12 debug layer message store is drained once per frame from Present().  Every bound below
        // exists so a broken frame cannot make the diagnostic itself the bottleneck: the InfoQueue query is
        // cheap, but a single bad resource can emit thousands of identical messages per frame while writing one
        // log line costs orders of magnitude more than reading one message.
        constexpr UINT64 kMaxDebugMessagesPerDrain = 64u;
        constexpr u32 kMaxDebugMessageKinds = 16u;
        // Accumulated counts are flushed on a frame interval instead of every frame, so a persistent problem
        // costs a bounded number of lines per second rather than per frame.
        constexpr u32 kDebugMessageLogIntervalFrames = 60u;

        struct DebugMessageKind
        {
            D3D12_MESSAGE_SEVERITY _severity = D3D12_MESSAGE_SEVERITY_WARNING;
            D3D12_MESSAGE_ID _id = D3D12_MESSAGE_ID_UNKNOWN;
            u64 _count = 0u;
            String _sample;
        };

        // Set in Init() while the debug layer is enabled, cleared in the destructor.  Null means the debug layer
        // is off and the per-frame drain collapses to a single branch.
        ComPtr<ID3D12InfoQueue> s_debug_message_queue;
        Array<DebugMessageKind, kMaxDebugMessageKinds> s_debug_message_kinds;
        u32 s_debug_message_kind_count = 0u;
        u32 s_debug_message_frames_since_log = 0u;
        u64 s_debug_message_unlisted_count = 0u;

        const char *AutoBreadcrumbOpName(D3D12_AUTO_BREADCRUMB_OP operation)
        {
            switch (operation)
            {
            case D3D12_AUTO_BREADCRUMB_OP_BEGINEVENT: return "BeginEvent";
            case D3D12_AUTO_BREADCRUMB_OP_ENDEVENT: return "EndEvent";
            case D3D12_AUTO_BREADCRUMB_OP_DRAWINSTANCED: return "DrawInstanced";
            case D3D12_AUTO_BREADCRUMB_OP_DRAWINDEXEDINSTANCED: return "DrawIndexedInstanced";
            case D3D12_AUTO_BREADCRUMB_OP_EXECUTEINDIRECT: return "ExecuteIndirect";
            case D3D12_AUTO_BREADCRUMB_OP_DISPATCH: return "Dispatch";
            case D3D12_AUTO_BREADCRUMB_OP_COPYBUFFERREGION: return "CopyBufferRegion";
            case D3D12_AUTO_BREADCRUMB_OP_COPYTEXTUREREGION: return "CopyTextureRegion";
            case D3D12_AUTO_BREADCRUMB_OP_CLEARRENDERTARGETVIEW: return "ClearRenderTargetView";
            case D3D12_AUTO_BREADCRUMB_OP_CLEARDEPTHSTENCILVIEW: return "ClearDepthStencilView";
            case D3D12_AUTO_BREADCRUMB_OP_RESOURCEBARRIER: return "ResourceBarrier";
            case D3D12_AUTO_BREADCRUMB_OP_PRESENT: return "Present";
            case D3D12_AUTO_BREADCRUMB_OP_BUILDRAYTRACINGACCELERATIONSTRUCTURE: return "BuildRayTracingAS";
            case D3D12_AUTO_BREADCRUMB_OP_DISPATCHRAYS: return "DispatchRays";
            default: return "Unknown";
            }
        }

        void DrainD3DDebugLayerMessages()
        {
            const u32 frames_since_log = ++s_debug_message_frames_since_log;
            if (s_debug_message_queue != nullptr)
            {
                const UINT64 stored_count = s_debug_message_queue->GetNumStoredMessages();
                if (stored_count != 0u)
                {
                    const UINT64 read_count = std::min<UINT64>(stored_count, kMaxDebugMessagesPerDrain);
                    thread_local Vector<u8> message_storage;
                    for (UINT64 index = 0u; index < read_count; ++index)
                    {
                        SIZE_T message_size = 0u;
                        if (FAILED(s_debug_message_queue->GetMessage(index, nullptr, &message_size)) || message_size == 0u)
                            continue;
                        if (message_storage.size() < message_size)
                            message_storage.resize(message_size);
                        auto *message = reinterpret_cast<D3D12_MESSAGE *>(message_storage.data());
                        if (FAILED(s_debug_message_queue->GetMessage(index, message, &message_size)))
                            continue;

                        // Collapse repeats of the same (severity, id); the sample text is kept once.
                        u32 kind_index = s_debug_message_kind_count;
                        for (u32 i = 0u; i < s_debug_message_kind_count; ++i)
                        {
                            if (s_debug_message_kinds[i]._severity == message->Severity &&
                                s_debug_message_kinds[i]._id == message->ID)
                            {
                                kind_index = i;
                                break;
                            }
                        }
                        if (kind_index == s_debug_message_kind_count)
                        {
                            if (s_debug_message_kind_count >= kMaxDebugMessageKinds)
                            {
                                ++s_debug_message_unlisted_count;
                                continue;
                            }
                            auto &kind = s_debug_message_kinds[s_debug_message_kind_count++];
                            kind._severity = message->Severity;
                            kind._id = message->ID;
                            kind._sample.assign(message->pDescription,
                                                message->DescriptionByteLength > 0u
                                                    ? static_cast<size_t>(message->DescriptionByteLength - 1u)
                                                    : 0u);
                        }
                        ++s_debug_message_kinds[kind_index]._count;
                        // ERROR/CORRUPTION 立刻落盘：批量刷新有帧间隔，若首个错误会触发中断，
                        // 攒在计数里的那条就永远看不到。
                        // D3D12 severity values are ordered from most to least severe, so WARNING (2)
                        // must not enter the immediate error path.
                        if (message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR)
                        {
                            LOG_ERROR("D3D12 debug layer immediate: severity={}, id={}, desc={}",
                                      static_cast<u32>(message->Severity), static_cast<u32>(message->ID),
                                      message->pDescription != nullptr ? message->pDescription : "");
                        }
                    }
                    // Anything past the read cap, plus whatever the store itself had to discard at its own
                    // message-count limit, is counted but not described.
                    s_debug_message_unlisted_count +=
                        (stored_count - read_count) +
                        s_debug_message_queue->GetNumMessagesDiscardedByMessageCountLimit();

                    // ID3D12InfoQueue only exposes a whole-store clear, so messages appended between the count
                    // above and this call are dropped.  That window is a few microseconds wide, the store is
                    // capped anyway, and the debug layer still streams every message to OutputDebugString, so
                    // the Visual Studio output window stays complete and a persistent problem reappears on the
                    // next frame.
                    s_debug_message_queue->ClearStoredMessages();
                }
            }

            if (frames_since_log < kDebugMessageLogIntervalFrames)
                return;
            s_debug_message_frames_since_log = 0u;
            if (s_debug_message_kind_count == 0u && s_debug_message_unlisted_count == 0u)
                return;

            for (u32 i = 0u; i < s_debug_message_kind_count; ++i)
            {
                const auto &kind = s_debug_message_kinds[i];
                LOG_WARNING("D3D12 debug layer: severity={}, id={}, count={}, sample={}",
                            static_cast<u32>(kind._severity), static_cast<u32>(kind._id), kind._count, kind._sample);
            }
            if (s_debug_message_unlisted_count > 0u)
                LOG_WARNING("D3D12 debug layer: {} further messages of other kinds suppressed",
                            s_debug_message_unlisted_count);

            s_debug_message_kinds = {};
            s_debug_message_kind_count = 0u;
            s_debug_message_unlisted_count = 0u;
        }
    }// namespace

    namespace
    {
#if AILU_ENABLE_FRAME_DEBUGGER
        Render::FrameDebugger::ECaptureObjectType CaptureObjectTypeForResource(GpuResource *res)
        {
            if (res != nullptr && dynamic_cast<Texture *>(res) != nullptr)
                return Render::FrameDebugger::ECaptureObjectType::kTexture;
            return Render::FrameDebugger::ECaptureObjectType::kBuffer;
        }
#endif

        class D3DSubmissionPayload final : public Render::IBackendSubmissionPayload
        {
        public:
            explicit D3DSubmissionPayload(Ref<DescriptorRecording> descriptor_preparation)
                : _descriptor_preparation(std::move(descriptor_preparation)) {}
            ~D3DSubmissionPayload() override
            {
                if (_descriptor_preparation)
                    D3DDescriptorMgr::Get().GpuAllocator().CancelRecording(_descriptor_preparation);
            }
            Ref<DescriptorRecording> TakeDescriptorPreparation()
            {
                return std::exchange(_descriptor_preparation, nullptr);
            }
        private:
            Ref<DescriptorRecording> _descriptor_preparation;
        };

        struct ImmediateRecordingGuard
        {
            Ref<RHICommandBuffer> &_command;
            int _uncaught_exceptions = std::uncaught_exceptions();
            ~ImmediateRecordingGuard()
            {
#if AILU_ENABLE_FRAME_DEBUGGER
                const bool failed = std::uncaught_exceptions() > _uncaught_exceptions;
                if (failed && _command)
                    _command->SetCaptureWriter(nullptr);
#endif
                if (_command)
                    RHICommandBufferPool::Release(_command);
#if AILU_ENABLE_FRAME_DEBUGGER
                if (failed && (Render::FrameDebugger::FrameCaptureService::ActiveSession() != nullptr ||
                    Render::FrameDebugger::FrameCaptureService::State() == Render::FrameDebugger::EFrameCaptureState::kArmed))
                    Render::FrameDebugger::FrameCaptureService::CancelCaptureAfterRecorderRetirement();
#endif
            }
        };
    }

#pragma region DX Helper
    static void GetHardwareAdapter(IDXGIFactory6 *pFactory, IDXGIAdapter4 **ppAdapter,
                                   DXGI_QUERY_VIDEO_MEMORY_INFO *p_local_video_memory_info,
                                   DXGI_QUERY_VIDEO_MEMORY_INFO *p_non_local_video_memory_info)
    {
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIAdapter4> adapter4;
        *ppAdapter = nullptr;
        for (UINT adapter_index = 0;; ++adapter_index)
        {
            const HRESULT enum_result = pFactory->EnumAdapters(adapter_index, adapter.ReleaseAndGetAddressOf());
            if (enum_result == DXGI_ERROR_NOT_FOUND)
                break;
            ThrowIfFailed(enum_result);
            adapter4.Reset();
            if (FAILED(adapter.As(&adapter4)))
                continue;
            DXGI_ADAPTER_DESC3 desc{};
            LOG_MODULE_DEBUG(ELogModule::kRHI, "Info(Adapter index: {})------------------------------------------------------------------------------",
                     adapter_index);
            ThrowIfFailed(adapter4->GetDesc3(&desc));
            LOG_MODULE_DEBUG(ELogModule::kRHI, L"Description: {}", desc.Description);
            LOG_MODULE_DEBUG(ELogModule::kRHI, "DedicatedSystemMemory: {} mb", desc.DedicatedSystemMemory / 1024 / 1024);
            LOG_MODULE_DEBUG(ELogModule::kRHI, "SharedSystemMemory: {} mb", desc.SharedSystemMemory / 1024 / 1024);
            //
            // Obtain the default video memory information for the local and non-local segment groups.
            //
            if (FAILED(adapter4->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, p_local_video_memory_info)))
            {
                LOG_ERROR("Failed to query initial video memory info for local segment group");
            }
            else
            {
                //When querying video memory budget for GPU upload heaps, MemorySegmentGroup needs to be DXGI_MEMORY_SEGMENT_GROUP_LOCAL.
                LOG_INFO("LocalSegmentGroup");
                LOG_INFO("AvailableForReservation: {} mb", p_local_video_memory_info->AvailableForReservation / 1024 / 1024);
                LOG_INFO("Budget: {} mb", p_local_video_memory_info->Budget / 1024 / 1024);
                LOG_INFO("CurrentReservation: {} mb", p_local_video_memory_info->CurrentReservation / 1024 / 1024);
                //实时获取这个值
                LOG_INFO("CurrentUsage: {} mb", p_local_video_memory_info->CurrentUsage / 1024 / 1024);
            }

            if (FAILED(adapter4->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, p_non_local_video_memory_info)))
            {
                LOG_ERROR("Failed to query initial video memory info for non-local segment group");
            }
            else
            {
                LOG_INFO("NonLocalSegmentGroup");
                LOG_INFO("AvailableForReservation: {} mb", p_non_local_video_memory_info->AvailableForReservation / 1024 / 1024);
                LOG_INFO("Budget: {} mb", p_non_local_video_memory_info->Budget / 1024 / 1024);
                LOG_INFO("CurrentReservation: {} mb", p_non_local_video_memory_info->CurrentReservation / 1024 / 1024);
                LOG_MODULE_DEBUG(ELogModule::kRHI, "CurrentUsage: {} mb", p_non_local_video_memory_info->CurrentUsage / 1024 / 1024);
            }

            LOG_MODULE_DEBUG(ELogModule::kRHI, "-----------------------------------------------------------------------------------------------------");
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
            {
                // Don't select the Basic Render Driver adapter.
                continue;
            }
            // Check to see if the adapter supports Direct3D 12, but don't create the
            // actual device yet.
            if (SUCCEEDED(D3D12CreateDevice(adapter4.Get(), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr)))
            {
                *ppAdapter = adapter4.Detach();
                return;
            }
        }
        ThrowIfFailed(DXGI_ERROR_NOT_FOUND);
    }
    static RENDERDOC_API_1_1_2 *s_rdc_api = nullptr;
    static HMODULE s_rdc_module = nullptr;

    static inline D3D12_RAYTRACING_TIER GetDirectXRaytracingTier(IDXGIAdapter4 *adapter)
    {
        ComPtr<ID3D12Device> testDevice;
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 featureSupportData = {};

        if (FAILED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&testDevice))) ||
            FAILED(testDevice->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &featureSupportData, sizeof(featureSupportData))))
        {
            return D3D12_RAYTRACING_TIER_NOT_SUPPORTED;
        }
        return featureSupportData.RaytracingTier;
    }

    static bool RdcLoadLatestRdcGpuCapturerLibrary()
    {
        if (s_rdc_module != nullptr && s_rdc_api != nullptr)
            return true;

        HMODULE module = GetModuleHandleW(L"renderdoc.dll");
        if (module == nullptr)
        {
            HKEY h_key = HKEY_LOCAL_MACHINE;
            LPCWSTR sub_key = L"SOFTWARE\\Classes\\CLSID\\{5D6BF029-A6BA-417A-8523-120492B1DCE3}\\InprocServer32\\";
            wchar_t value[256] = {};
            DWORD buffer_size = sizeof(value);
            LONG result = RegGetValue(h_key, sub_key, nullptr, RRF_RT_REG_SZ, nullptr, value, &buffer_size);
            if (result != ERROR_SUCCESS)
                return false;
            module = LoadLibraryW(value);
        }

        if (module == nullptr)
            return false;

        auto get_api = reinterpret_cast<pRENDERDOC_GetAPI>(GetProcAddress(module, "RENDERDOC_GetAPI"));
        if (get_api == nullptr)
        {
            LOG_ERROR("RenderDoc API entry point was not found. Error: {}", GetLastError());
            return false;
        }

        int ret = get_api(eRENDERDOC_API_Version_1_1_2, reinterpret_cast<void **>(&s_rdc_api));
        if (ret != 1 || s_rdc_api == nullptr)
        {
            LOG_ERROR("RenderDoc API initialization failed.");
            s_rdc_api = nullptr;
            return false;
        }

        s_rdc_module = module;
        s_rdc_api->SetCaptureFilePathTemplate("RenderDocCapture/Capture");
        s_rdc_api->MaskOverlayBits(RENDERDOC_OverlayBits::eRENDERDOC_Overlay_None,
                                    RENDERDOC_OverlayBits::eRENDERDOC_Overlay_None);
        LOG_INFO("RenderDoc API loaded.");
        if (s_rdc_api->SetCaptureOptionU32(eRENDERDOC_Option_DebugOutputMute, 0u) != 1)
        {
            LOG_WARNING("Failed to disable RenderDoc debug output mute.");
        }
        return true;
    };

    static void EnableShaderBasedValidation()
    {
        ComPtr<ID3D12Debug> spDebugController0;
        ComPtr<ID3D12Debug1> spDebugController1;
        ThrowIfFailed(D3D12GetDebugInterface(IID_PPV_ARGS(&spDebugController0)));
        ThrowIfFailed(spDebugController0->QueryInterface(IID_PPV_ARGS(&spDebugController1)));
        spDebugController1->SetEnableGPUBasedValidation(true);
    }
    namespace D3DConvertUtils
    {
        Rect ClampViewportToTarget(Rect viewport, u32 target_width, u32 target_height)
        {
            if (target_width == 0u || target_height == 0u)
                return Rect();

            const u32 left = std::min<u32>(viewport.left, target_width - 1u);
            const u32 top = std::min<u32>(viewport.top, target_height - 1u);
            viewport.left = static_cast<u16>(left);
            viewport.top = static_cast<u16>(top);
            viewport.width = static_cast<u16>(std::min<u32>(viewport.width, target_width - left));
            viewport.height = static_cast<u16>(std::min<u32>(viewport.height, target_height - top));
            return viewport;
        }

        D3D12_VIEWPORT ToD3DViewport(const Rect &viewport)
        {
            D3D12_VIEWPORT ret;
            ret.TopLeftX = (f32) viewport.left;
            ret.TopLeftY = (f32) viewport.top;
            ret.Width = (f32) viewport.width;
            ret.Height = (f32) viewport.height;
            ret.MinDepth = 0.0f;
            ret.MaxDepth = 1.0f;
            return ret;
        }
        D3D12_RECT ToD3DRect(const Rect &rect)
        {
            D3D12_RECT ret;
            ret.left = rect.left;
            ret.top = rect.top;
            ret.right = rect.width;
            ret.bottom = rect.height;
            return ret;
        }
    }// namespace D3DConvertUtils
#pragma endregion

#pragma region SignatureHelper
    // 创建命令签名的实用函数
    HRESULT CreateCommandSignature(ID3D12Device *device, ID3D12RootSignature *rootSignature,
                                   const std::vector<D3D12_INDIRECT_ARGUMENT_DESC> &arguments, UINT byteStride,
                                   ID3D12CommandSignature **ppCommandSignature)
    {
        D3D12_COMMAND_SIGNATURE_DESC desc = {};
        desc.ByteStride = byteStride;
        desc.NumArgumentDescs = static_cast<UINT>(arguments.size());
        desc.pArgumentDescs = arguments.data();
        desc.NodeMask = 0;

        return device->CreateCommandSignature(&desc, rootSignature, IID_PPV_ARGS(ppCommandSignature));
    }

    namespace CommandSignatureHelper
    {
        // 1. 创建用于间接调度的命令签名
        HRESULT CreateDispatchCommandSignature(ID3D12Device *device, ID3D12RootSignature *rootSignature,
                                               ID3D12CommandSignature **ppCommandSignature)
        {
            D3D12_INDIRECT_ARGUMENT_DESC argDesc = {};
            argDesc.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;

            return CreateCommandSignature(device, rootSignature, {argDesc}, sizeof(D3D12_DISPATCH_ARGUMENTS), ppCommandSignature);
        }

        // 2. 创建用于间接绘制的命令签名
        HRESULT CreateDrawCommandSignature(ID3D12Device *device, ID3D12RootSignature *rootSignature,
                                           ID3D12CommandSignature **ppCommandSignature)
        {
            D3D12_INDIRECT_ARGUMENT_DESC argDesc = {};
            argDesc.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;

            return CreateCommandSignature(device, rootSignature, {argDesc}, sizeof(D3D12_DRAW_ARGUMENTS), ppCommandSignature);
        }

        // 3. 创建用于间接索引绘制的命令签名
        HRESULT CreateDrawIndexedCommandSignature(ID3D12Device *device, ID3D12RootSignature *rootSignature,
                                                  ID3D12CommandSignature **ppCommandSignature)
        {
            D3D12_INDIRECT_ARGUMENT_DESC argDesc = {};
            argDesc.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;

            return CreateCommandSignature(device, rootSignature, {argDesc}, sizeof(D3D12_DRAW_INDEXED_ARGUMENTS), ppCommandSignature);
        }

        // 4. 创建带顶点缓冲区视图的间接绘制命令签名
        HRESULT CreateDrawCommandSignatureWithVBV(ID3D12Device *device, ID3D12RootSignature *rootSignature, UINT slot,
                                                  ID3D12CommandSignature **ppCommandSignature)
        {
            std::vector<D3D12_INDIRECT_ARGUMENT_DESC> args;

            // 顶点缓冲区视图
            D3D12_INDIRECT_ARGUMENT_DESC vbvArg = {};
            vbvArg.Type = D3D12_INDIRECT_ARGUMENT_TYPE_VERTEX_BUFFER_VIEW;
            vbvArg.VertexBuffer.Slot = slot;
            args.push_back(vbvArg);

            // 绘制命令
            D3D12_INDIRECT_ARGUMENT_DESC drawArg = {};
            drawArg.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
            args.push_back(drawArg);

            return CreateCommandSignature(device, rootSignature, args, sizeof(D3D12_VERTEX_BUFFER_VIEW) + sizeof(D3D12_DRAW_ARGUMENTS),
                                          ppCommandSignature);
        }

        // 5. 创建带常量的间接调度命令签名
        HRESULT CreateDispatchCommandSignatureWithConstants(ID3D12Device *device, ID3D12RootSignature *rootSignature,
                                                            UINT rootParameterIndex, ID3D12CommandSignature **ppCommandSignature)
        {
            std::vector<D3D12_INDIRECT_ARGUMENT_DESC> args;

            // 常量数据
            D3D12_INDIRECT_ARGUMENT_DESC constantArg = {};
            constantArg.Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT;
            constantArg.Constant.RootParameterIndex = rootParameterIndex;
            constantArg.Constant.DestOffsetIn32BitValues = 0;
            constantArg.Constant.Num32BitValuesToSet = 1;// 设置1个32位值
            args.push_back(constantArg);

            // 调度命令
            D3D12_INDIRECT_ARGUMENT_DESC dispatchArg = {};
            dispatchArg.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
            args.push_back(dispatchArg);

            return CreateCommandSignature(device, rootSignature, args,
                                          sizeof(UINT) + sizeof(D3D12_DISPATCH_ARGUMENTS),// 常量+调度参数
                                          ppCommandSignature);
        }
    };// namespace CommandSignatureHelper
#pragma endregion

#pragma region D3DContext

    struct D3DContext::RenderWindowCtx
    {
        CPUVisibleDescriptorAllocation _rtv_allocation;
        Window *_window;
        Ref<D3DSwapchainTexture> _swapchain;
        DXGI_FORMAT _swapchain_format;
        u32 _width, _height;
        std::atomic<u32> _new_backbuffer_size{0u};

        u8 _frame_index = 0u;
        u64 _cur_fence_value = 0;
        HANDLE _fence_event = nullptr;
        ComPtr<ID3D12Fence> _fence;
        u64 _fence_value[Render::RenderConstants::kFrameCount] = {};

        mutable std::mutex _mtx;// 新增：保护 fence/帧索引

        ~RenderWindowCtx()
        {
            if (_rtv_allocation.DescriptorNum() != 0u) D3DDescriptorMgr::Get().Free(std::move(_rtv_allocation));
            if (_fence_event != nullptr) CloseHandle(_fence_event);
        }

        void MoveToNextFrame(ID3D12CommandQueue *queue)
        {
            std::lock_guard lock(_mtx);

            const UINT64 currentFenceValue = _fence_value[_frame_index];
            _frame_index = _swapchain->GetCurrentBackBufferIndex();

            // 如果该buffer上一次绘制还未结束，等待
            u64 gpu_fence_value = _fence->GetCompletedValue();
            if (gpu_fence_value < _fence_value[_frame_index])
            {
                PROFILE_BLOCK_CPU("WaitForGPU")
                ThrowIfFailed(_fence->SetEventOnCompletion(_fence_value[_frame_index], _fence_event));
                WaitForSingleObjectEx(_fence_event, INFINITE, FALSE);
            }

            // Set the fence value for the next frame.
            _fence_value[_frame_index] = currentFenceValue + 1;
            ThrowIfFailed(queue->Signal(_fence.Get(), _fence_value[_frame_index]));
        }

        void WaitForGpu(ID3D12CommandQueue *queue)
        {
            std::lock_guard lock(_mtx);
            u64 fence_value = _fence_value[_frame_index];
            FlushCommandQueue(queue, _fence.Get(), fence_value);
            _fence_value[_frame_index] = fence_value;
        }

        void WaitForFence(ID3D12CommandQueue *queue, u64 fence_value)
        {
            std::lock_guard lock(_mtx);
            FlushCommandQueue(queue, _fence.Get(), fence_value);
        }

        void FlushCommandQueue(ID3D12CommandQueue *cmd_queue, ID3D12Fence *fence, u64 &fence_value)
        {
            // 注意：这里 fence_value 是局部副本，必须在锁下修改
            if (fence_value < fence->GetCompletedValue()) return;

            ++fence_value;
            ThrowIfFailed(cmd_queue->Signal(fence, fence_value));
            if (fence->GetCompletedValue() < fence_value)
            {
                ThrowIfFailed(fence->SetEventOnCompletion(fence_value, _fence_event));
                WaitForSingleObjectEx(_fence_event, INFINITE, FALSE);
            }
        }
    };

    struct D3DContext::NativeValidation
    {
        std::ofstream _messages;
        std::string _report_path;
        std::mutex _mutex;
        u64 _errors = 0u, _warnings = 0u, _message_count = 0u;
        bool _gbv = false;
        Scope<D3DDebugMessageCapture> _capture;

        NativeValidation(ID3D12Device *device, D3DDebugMessagePreservation preservation, const char *report_path, bool gbv)
            : _messages(std::string(report_path) + ".messages.log"), _report_path(report_path), _gbv(gbv)
        {
            if (!_messages) throw std::runtime_error("Cannot open native validation message log");
            _capture = MakeScope<D3DDebugMessageCapture>(device, std::move(preservation), Message, this);
        }

        static void CALLBACK Message(D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID id,
                                     LPCSTR description, void *owner)
        {
            auto &session = *static_cast<NativeValidation *>(owner);
            std::lock_guard lock(session._mutex);
            ++session._message_count;
            if (severity <= D3D12_MESSAGE_SEVERITY_ERROR) ++session._errors;
            if (severity == D3D12_MESSAGE_SEVERITY_WARNING) ++session._warnings;
            session._messages << "severity=" << severity << " id=" << id << " " << description << std::endl;
        }

        void Finish(u64 frame_count)
        {
            _capture->Finish();
            _messages.flush();
            std::ofstream report(_report_path);
            report << "{\"completed\":true,\"transport\":\"" << _capture->Transport() << "\",\"gbv\":"
                   << (_gbv ? "true" : "false") << ",\"frames\":" << frame_count << ",\"errors\":" << _errors
                   << ",\"warnings\":" << _warnings << ",\"messages\":" << _message_count << "}\n";
            if (!report) throw std::runtime_error("Cannot write native validation report");
        }
    };

    D3DContext::D3DContext()
    {
        if (g_engine_config._enable_pix)
            PIXLoadLatestWinPixGpuCapturerLibrary();
        if (g_engine_config._enable_rdc)
            RdcLoadLatestRdcGpuCapturerLibrary();
    }

    D3DContext::~D3DContext()
    {
        s_debug_message_queue.Reset();
        Destroy();
        LOG_INFO("D3DContext Destroy");
    }

    void D3DContext::Init()
    {
        TimeMgr initialize_stage_timer;
        initialize_stage_timer.MarkLocal();
        auto log_initialize_stage = [&](const char *stage)
        {
            LOG_INFO("[StartupTiming] D3DContext stage={} ms={}", stage,
                     initialize_stage_timer.GetElapsedSinceLastLocalMark());
            initialize_stage_timer.MarkLocal();
        };
        g_pGfxContext = this;
        _fence_value = 0u;
        _streamline_hooks_ready = false;
        _streamline_runtime.Init();
        log_initialize_stage("streamline");
        LoadPipeline();
        const char *memory_mode = std::getenv("AILU_GPU_MEMORY_MODE");
        if (memory_mode != nullptr && memory_mode[0] != '\0' && std::strcmp(memory_mode, "committed-only") != 0 &&
            std::strcmp(memory_mode, "placed-enabled") != 0)
            throw std::invalid_argument("AILU_GPU_MEMORY_MODE must be committed-only or placed-enabled");
        _gpu_memory_placed_enabled = memory_mode == nullptr || std::strcmp(memory_mode, "committed-only") != 0;
        _gpu_memory_allocator = MakeScope<D3DGpuMemoryAllocator>(m_device.Get());
        LOG_INFO("[GpuMemory] startup mode={}", _gpu_memory_placed_enabled ? "placed-enabled" : "committed-only");
        _format_capabilities.Reset(m_device.Get());
        log_initialize_stage("load_pipeline");
        _pipeline_cache = MakeScope<D3DPipelineCache>();
        _pso_compiler = MakeScope<Render::PsoCompiler>(g_engine_config.MaxConcurrentPrewarm);
        _pso_compiler->SetAsynchronous(g_engine_config._enable_async_pso_compilation);
        _pipeline_cache->Initialize(m_device.Get(), _p_adapter.Get(), Application::GetAppCachePath(),
                                    !g_engine_config._enable_d3d12_debug_layer);
        log_initialize_stage("pipeline_cache");
        _fsr_runtime.Init(m_device.Get());
        log_initialize_stage("fsr");
        LoadAssets();
        ThrowIfFailed(QueryD3D12DeviceCapabilities(m_device.Get(), _device_capabilities));
        log_initialize_stage("assets");
        _readback_pool = MakeScope<ReadbackBufferPool>(m_device.Get());
        _p_gpu_timer = MakeScope<D3DGPUTimer>(m_device.Get(), m_commandQueue.Get(), RenderConstants::kFrameCount);
        log_initialize_stage("readback_and_gpu_timer");
        if (IsWorkerMultiThreadRendering()) { StartCommandWorker(); }
        log_initialize_stage("command_worker");
    }



    void D3DContext::TrackResource(ComPtr<ID3D12Resource> resource)
    { _global_tracked_resource.insert(std::make_pair(GetFrameCount(), resource)); }

    const u32 D3DContext::CurBackbufIndex() const
    {
        std::lock_guard<std::mutex> lock(_render_windows_mtx);
        if (_render_windows.empty())
            return static_cast<u32>(_frame_count % RenderConstants::kFrameCount);
        return _render_windows[0]->_frame_index;
    }

    u32 D3DContext::GetSwapchainCount() const
    {
        std::lock_guard<std::mutex> lock(_render_windows_mtx);
        return static_cast<u32>(_render_windows.size());
    }

    u32 D3DContext::GetSamplerIndex(const Render::SamplerDesc &desc)
    {
        return D3DDescriptorMgr::Get().GetSamplerIndex(desc);
    }

    SamplerHandle D3DContext::GetOrCreateSampler(const RHI::SamplerDesc &desc)
    {
        return D3DDescriptorMgr::Get().GetOrCreateSampler(desc);
    }

    const SamplerCapabilities &D3DContext::GetSamplerCapabilities() const
    {
        return D3DDescriptorMgr::Get().GetSamplerCapabilities();
    }

    u32 D3DContext::GetSamplerIndex(SamplerHandle handle) const
    {
        return D3DDescriptorMgr::Get().ResolveSamplerIndex(handle);
    }

    void D3DContext::CollectRetiredResourceStates()
    {
        std::lock_guard lock(_command_submit_mtx);
        const u64 completed_fence = _p_cmd_buffer_fence->GetCompletedValue();
        if (completed_fence == UINT64_MAX)
        {
            _submission_failed = true;
            if (_gpu_memory_allocator) _gpu_memory_allocator->MarkSubmissionFailed();
            throw std::runtime_error("GPU device removal is not allocation completion");
        }
        if (_submission_failed) return;
        _queue_state_tracker.CollectRetiredStates(completed_fence, _fence_value);
        if (_gpu_memory_allocator) _gpu_memory_allocator->Collect(completed_fence, _fence_value);
    }

#if defined(_DEBUG)
    void D3DContext::EnableGpuActivationTrace(bool enabled)
    {
        std::lock_guard lock(_command_submit_mtx);
        _gpu_activation_trace_enabled = enabled;
        _gpu_activation_trace.clear();
    }

    Vector<D3DContext::GpuActivationTraceEntry> D3DContext::ReadGpuActivationTrace()
    {
        std::lock_guard lock(_command_submit_mtx);
        return _gpu_activation_trace;
    }

    GPUVisibleDescriptorAllocator *D3DContext::ValidationDescriptorAllocator()
    {
        return D3DDescriptorMgr::Get()._gpu_alloc;
    }

    D3DContext::ValidationStatistics D3DContext::ReadValidationStatistics()
    {
        std::lock_guard lock(_command_submit_mtx);
        auto snapshot = _validation_statistics;
        snapshot._state_entries = _queue_state_tracker.States().size();
        snapshot._retired_state_count = _queue_state_tracker.RetiredStateCount();
        snapshot._pending_retire_count = _queue_state_tracker.PendingRetireCount();
        return snapshot;
    }
#endif

    void D3DContext::SyncGpuResourcesForImmediateRecording()
    {
        AL_ASSERT(Application::IsMainThread());
        // 资产预览/初始化使用即时录制，也可能带有尚未发布的临时 RT。
        FlushPendingCommands();
        if (!HasOutstandingSubmissionFrames())
            CollectDeferredGpuResources();
    }

    void D3DContext::ExecuteCommandBufferSync(Ref<CommandBuffer> &cmd)
    {
        auto pause = PauseSubmission(9u);
        SyncGpuResourcesForImmediateRecording();
        GpuResourceRegistry::ReadScope readers(GpuResourceRegistry::Get());
        auto rhi_cmd = RHICommandBufferPool::Get(cmd->Name());
        ImmediateRecordingGuard recording_guard{rhi_cmd};
        auto released_temp_rts = cmd->TakeReleasedTempRTs();
        static_cast<D3DCommandBuffer *>(rhi_cmd.get())->AdoptTempRTLeases(released_temp_rts);
        rhi_cmd->RecordingContext().AccumulateRenderingStatesData(cmd->TakeRenderingStatesData());
        cmd->ProcessCommandsForImmediateRecording(*this, rhi_cmd.get());
        ExecuteRHICommandBuffer(rhi_cmd.get());
    }

    void D3DContext::ExecuteRHICommandBuffer(RHICommandBuffer *cmd)
    {
        Vector<RHICommandBuffer *> cmds{cmd};
        ExecuteRHICommandBuffers(cmds);
    }

    void D3DContext::RegisterExternalGpuLifetime(std::function<void()> stop, std::function<bool()> retired)
    {
        std::lock_guard lock(_external_gpu_lifetime_mutex);
        _external_gpu_lifetimes.push_back({std::move(stop), std::move(retired)});
    }
    void D3DContext::CollectExternalGpuLifetimes(bool drain)
    {
        _fsr_runtime.Collect(GetFenceValueGPU(), GetFrameCount());
        std::lock_guard lock(_external_gpu_lifetime_mutex);
        if (drain)
            for (auto &lifetime : _external_gpu_lifetimes) lifetime._stop();
        std::erase_if(_external_gpu_lifetimes, [drain](auto &lifetime)
        {
            if (!drain) return lifetime._retired();
            while (!lifetime._retired()) Sleep(1);
            return true;
        });
    }
    void D3DContext::Destroy()
    {
        ShutdownCommandWorker();
        D3DDescriptorMgr::Get().GpuAllocator().CancelRecording(_descriptor_preparation);
        _descriptor_preparation.reset();
        if (_pso_compiler != nullptr)
        {
            _pso_compiler->Shutdown();
            const auto stats = _pso_compiler->GetStats();
            LOG_INFO("[PsoCompile] graphics={} compute={} raytracing={} completed={} failed={} canceled={} max_running={}",
                     stats._submitted[0], stats._submitted[1], stats._submitted[2], stats._completed,
                     stats._failed, stats._canceled, stats._max_running);
            _pso_compiler.reset();
        }

        // Ensure that the GPU is no longer referencing resources that are about to be
        // cleaned up by the destructor.
        WaitForGpu();
        CollectExternalGpuLifetimes(true);
        if (_pipeline_cache != nullptr)
        {
            _pipeline_cache->Shutdown();
            _pipeline_cache.reset();
        }
        _fsr_runtime.Shutdown();
        GpuResourceRegistry::Get().Sync(_p_cmd_buffer_fence->GetCompletedValue());
        GpuResourceRegistry::Get().Clear();
        _render_windows.clear();
        _submission_gpu_timing_enabled.store(false, std::memory_order_release);
        _p_gpu_timer.reset();
        D3DRootSignaturePool::Get().Clear();
        m_commandQueue.Reset();
        _streamline_device_proxy.Reset();
        _streamline_runtime.Shutdown();
        _streamline_hooks_ready = false;

        // #if defined(TRACY_ENABLE)
        //         if (_tracy_d3d12_ctx)
        //         {
        //             TracyD3D12Destroy(_tracy_d3d12_ctx);
        //             _tracy_d3d12_ctx = nullptr;
        //         }
        // #endif
        if (_p_cmd_buffer_fence_event != nullptr)
        {
            CloseHandle(_p_cmd_buffer_fence_event);
            _p_cmd_buffer_fence_event = nullptr;
        }
        //_p_gpu_timer->ReleaseDevice();
        //在这里析构分配器应该会有问题，纹理实际在在这之后还需要归还之前的分配
        D3DDescriptorMgr::Shutdown();
        if (_gpu_memory_allocator)
        {
            // Recording/command/frame pools and all descriptor owners are already drained; callbacks only publish inbox events.
            std::lock_guard submit_lock(_command_submit_mtx);
            const u64 completed_fence = _p_cmd_buffer_fence->GetCompletedValue();
            if (!_submission_failed && completed_fence != UINT64_MAX)
                _gpu_memory_allocator->Collect(completed_fence, _fence_value);
            else
                _gpu_memory_allocator->MarkSubmissionFailed();
            _gpu_memory_allocator->ShutdownAfterQueueStopped();
            _gpu_memory_allocator.reset();
        }
        _format_capabilities.Reset(nullptr);
        if (_native_validation)
        {
            _native_validation->Finish(GetFrameCount());
            _native_validation.reset();
        }
    }

    void D3DContext::ReportLiveObjects()
    {
        ComPtr<IDXGIDebug1> debug;
        ComPtr<IDXGIInfoQueue> messages;
        if (FAILED(DXGIGetDebugInterface1(0, IID_PPV_ARGS(&debug))) ||
            FAILED(DXGIGetDebugInterface1(0, IID_PPV_ARGS(&messages))))
        {
            LOG_INFO("DXGI live-object report unavailable after graphics teardown.");
            return;
        }
        // DXGI_DEBUG_ALL also covers the D3D12 store retained by a validation capture through teardown.
        const UINT64 first_message = messages->GetNumStoredMessages(DXGI_DEBUG_ALL);
        const auto flags = static_cast<DXGI_DEBUG_RLO_FLAGS>(
                DXGI_DEBUG_RLO_SUMMARY | DXGI_DEBUG_RLO_DETAIL | DXGI_DEBUG_RLO_IGNORE_INTERNAL);
        const HRESULT result = debug->ReportLiveObjects(DXGI_DEBUG_ALL, flags);
        const UINT64 count = messages->GetNumStoredMessages(DXGI_DEBUG_ALL);
        LOG_INFO("DXGI live-object report after graphics teardown: hr=0x{:08X}, messages={}",
                 static_cast<u32>(result), count - first_message);
        for (UINT64 index = first_message; index < count; ++index)
        {
            SIZE_T message_size = 0;
            if (FAILED(messages->GetMessage(DXGI_DEBUG_ALL, index, nullptr, &message_size)))
                continue;
            Vector<u8> storage(message_size);
            auto* message = reinterpret_cast<DXGI_INFO_QUEUE_MESSAGE*>(storage.data());
            if (SUCCEEDED(messages->GetMessage(DXGI_DEBUG_ALL, index, message, &message_size)))
                LOG_INFO("DXGI live-object report: {}", message->pDescription);
        }
    }

    bool D3DContext::IsHardwareRayTracingSupported() const { return _is_hardware_ray_tracing_supported; }
    bool D3DContext::IsInlineRayTracingSupported() const { return _is_inline_ray_tracing_supported; }

    DxgiVideoMemoryStats D3DContext::QueryDxgiVideoMemoryStats() const
    {
        DxgiVideoMemoryStats stats;
        if (_p_adapter == nullptr)
        {
            stats._unavailable_reason = "DXGI adapter is not initialized";
            return stats;
        }
        DXGI_ADAPTER_DESC3 desc{};
        if (FAILED(_p_adapter->GetDesc3(&desc)))
        {
            stats._unavailable_reason = "IDXGIAdapter4::GetDesc3 failed";
            return stats;
        }
        DXGI_QUERY_VIDEO_MEMORY_INFO local_info{};
        DXGI_QUERY_VIDEO_MEMORY_INFO non_local_info{};
        if (FAILED(_p_adapter->QueryVideoMemoryInfo(0u, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local_info)))
        {
            stats._unavailable_reason = "IDXGIAdapter4::QueryVideoMemoryInfo(LOCAL) failed";
            return stats;
        }
        if (FAILED(_p_adapter->QueryVideoMemoryInfo(0u, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &non_local_info)))
        {
            stats._unavailable_reason = "IDXGIAdapter4::QueryVideoMemoryInfo(NON_LOCAL) failed";
            return stats;
        }
        stats._available = true;
        stats._adapter_name = ToChar(desc.Description);
        stats._adapter_luid_low = static_cast<u64>(desc.AdapterLuid.LowPart);
        stats._adapter_luid_high = static_cast<i32>(desc.AdapterLuid.HighPart);
        stats._node_index = 0u;
        stats._local_budget_bytes = local_info.Budget;
        stats._local_current_usage_bytes = local_info.CurrentUsage;
        stats._local_available_for_reservation_bytes = local_info.AvailableForReservation;
        stats._local_current_reservation_bytes = local_info.CurrentReservation;
        stats._non_local_budget_bytes = non_local_info.Budget;
        stats._non_local_current_usage_bytes = non_local_info.CurrentUsage;
        stats._non_local_available_for_reservation_bytes = non_local_info.AvailableForReservation;
        stats._non_local_current_reservation_bytes = non_local_info.CurrentReservation;
        return stats;
    }

    GpuMemorySnapshot D3DContext::QueryGpuMemorySnapshot(bool include_details) const
    {
        return _gpu_memory_allocator ? _gpu_memory_allocator->CaptureSnapshot(include_details) : GpuMemorySnapshot{};
    }

    void D3DContext::QueryBackendPoolStats(Vector<MemoryPoolStats> &out) const
    {
        if (_gpu_memory_allocator)
        {
            const auto snapshot = _gpu_memory_allocator->CaptureSnapshot(false);
            static constexpr const char *kClassNames[] = {"Buffer", "Texture", "RTDS"};
            for (size_t i = 0u; i < snapshot._classes.size(); ++i)
            {
                const auto &c = snapshot._classes[i];
                MemoryPoolStats pool;
                pool._name = String("GpuHeap.") + kClassNames[i];
                pool._shares_backing = true;
                pool._backing_group = "gpu_physical_ledger";
                pool._domain = EMemoryPoolDomain::kGpuPhysicalHeap;
                pool._total_count = c._heap_count;
                pool._cached_count = c._empty_heap_count;
                pool._in_use_count = c._heap_count - c._empty_heap_count;
                pool._used_bytes = c._live_bytes;
                pool._retired_bytes = c._retiring_bytes;
                pool._capacity_bytes = c._reserved_bytes;
                pool._notes = "Physical heap capacity; held/live includes creating reservations. Logical pools may share this backing. See gpu_memory ledger.";
                out.push_back(std::move(pool));
                MemoryPoolStats committed;
                committed._name = String("GpuCommitted.") + kClassNames[i];
                committed._domain = EMemoryPoolDomain::kGpuPhysicalHeap;
                committed._shares_backing = true;
                committed._backing_group = "gpu_physical_ledger";
                committed._total_count = committed._in_use_count = c._dedicated_allocation_count;
                committed._used_bytes = committed._capacity_bytes = c._dedicated_bytes;
                committed._notes = "Managed committed native requirements, including uncollected records; not residency. Shares the physical ledger/inventory domain.";
                out.push_back(std::move(committed));
            }
        }
        if (_readback_pool != nullptr)
        {
            const auto rb = _readback_pool->CaptureStats();
            MemoryPoolStats pool;
            pool._name = "ReadbackBufferPool";
            pool._domain = EMemoryPoolDomain::kGpuReadback;
            pool._total_count = rb._total_count;
            pool._in_use_count = rb._in_use_count;
            pool._cached_count = rb._cached_count;
            pool._used_bytes = rb._used_bytes;
            pool._capacity_bytes = rb._capacity_bytes;
            out.push_back(std::move(pool));
        }
        if (g_pRenderTexturePool != nullptr)
        {
            MemoryPoolStats rt_pool;
            g_pRenderTexturePool->CapturePoolStats(rt_pool);
            out.push_back(std::move(rt_pool));
        }
        {
            MemoryPoolStats cb_pool;
            ConstBufferPool::CapturePoolStats(cb_pool);
            out.push_back(std::move(cb_pool));
        }
    }

    void D3DContext::QueryNativeResourceBackingInfo(const void *native_resource, std::optional<u64> &out_allocation_bytes,
                                                    u64 &out_backing_id, bool &out_is_dedicated, GpuNativeAllocationInfo *out_info) const
    {
        if (out_info) *out_info = {};
        out_allocation_bytes.reset();
        out_backing_id = 0u;
        out_is_dedicated = true;
        if (m_device == nullptr || native_resource == nullptr)
            return;
        ComPtr<ID3D12Resource> resource;
        if (FAILED(static_cast<IUnknown *>(const_cast<void *>(native_resource))->QueryInterface(IID_PPV_ARGS(&resource))) ||
            resource == nullptr)
        {
            return;
        }
        GpuAllocationInfo allocation;
        if (_gpu_memory_allocator && _gpu_memory_allocator->TryGetAllocationInfo(resource.Get(), allocation))
        {
            out_allocation_bytes = allocation._size;
            out_backing_id = allocation._heap_id;
            out_is_dedicated = allocation._kind == EGpuAllocationKind::kCommitted;
            if (out_info)
            {
                static constexpr const char *kClassNames[] = {"buffer", "texture", "rtds"};
                static constexpr const char *kReasons[] = {"none", "large", "budget", "unsupported", "disabled", "rtds", "msaa",
                    "acceleration_structure", "non_default_heap", "upload", "readback", "external"};
                out_info->_allocation_id = allocation._allocation_id;
                out_info->_resource_object_id = allocation._resource_object_id;
                out_info->_owner_object_id = allocation._owner_object_id;
                out_info->_heap_id = allocation._heap_id;
                out_info->_heap_offset = allocation._offset;
                out_info->_allocation_size = allocation._size;
                out_info->_heap_capacity = allocation._heap_capacity;
                out_info->_alignment = allocation._alignment;
                out_info->_placed = !out_is_dedicated;
                out_info->_managed = allocation._managed;
                out_info->_activated = allocation._activated;
                out_info->_heap_class = kClassNames[static_cast<size_t>(allocation._heap_class)];
                out_info->_fallback_reason = kReasons[static_cast<size_t>(allocation._fallback_reason)];
            }
            return;
        }
        const D3D12_RESOURCE_DESC desc = resource->GetDesc();
        const D3D12_RESOURCE_ALLOCATION_INFO alloc_info = m_device->GetResourceAllocationInfo(0u, 1u, &desc);
        if (alloc_info.SizeInBytes != UINT64_MAX && alloc_info.SizeInBytes > 0u)
            out_allocation_bytes = static_cast<u64>(alloc_info.SizeInBytes);
        out_backing_id = reinterpret_cast<u64>(resource.Get());
        D3D12_HEAP_PROPERTIES heap_props{};
        D3D12_HEAP_FLAGS heap_flags = D3D12_HEAP_FLAG_NONE;
        if (FAILED(resource->GetHeapProperties(&heap_props, &heap_flags)))
        {
            out_is_dedicated = false;
        }
        else if ((heap_flags & (D3D12_HEAP_FLAG_SHARED | D3D12_HEAP_FLAG_SHARED_CROSS_ADAPTER)) != 0u)
        {
            out_is_dedicated = false;
        }
    }

    void D3DContext::ReportDeviceRemoved(HRESULT operation_hr, const char *operation)
    {
        if (m_device == nullptr)
            return;
        const HRESULT removed_reason = m_device->GetDeviceRemovedReason();
        if (SUCCEEDED(operation_hr) && SUCCEEDED(removed_reason))
            return;

        bool expected = false;
        if (!_has_reported_device_removed.compare_exchange_strong(expected, true))
            return;

        const String operation_hr_text = std::format("0x{:08X}", static_cast<u32>(operation_hr));
        const String removed_reason_text = std::format("0x{:08X}", static_cast<u32>(removed_reason));
        LOG_ERROR("D3D12 device removal detected after {}: operation_hr={}, reason={}", operation, operation_hr_text,
                  removed_reason_text);
        ComPtr<ID3D12DeviceRemovedExtendedData> dred;
        if (FAILED(m_device.As(&dred)))
        {
            LOG_ERROR("D3D12 DRED interface is unavailable.");
            return;
        }

        if (g_engine_config._enable_dred_breadcrumbs)
        {
            ComPtr<ID3D12DeviceRemovedExtendedData1> dred1;
            if (SUCCEEDED(m_device.As(&dred1)))
            {
                D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT1 breadcrumbs{};
                if (FAILED(dred1->GetAutoBreadcrumbsOutput1(&breadcrumbs)))
                {
                    LOG_ERROR("D3D12 DRED auto-breadcrumb context data is unavailable.");
                }
                else
                {
                    u32 node_index = 0u;
                    for (const auto *node = breadcrumbs.pHeadAutoBreadcrumbNode; node != nullptr; node = node->pNext)
                    {
                        const String command_list_name = node->pCommandListDebugNameA != nullptr
                                                             ? node->pCommandListDebugNameA : ToChar(node->pCommandListDebugNameW);
                        const String command_queue_name = node->pCommandQueueDebugNameA != nullptr
                                                              ? node->pCommandQueueDebugNameA : ToChar(node->pCommandQueueDebugNameW);
                        const u32 completed_count = node->pLastBreadcrumbValue != nullptr ? *node->pLastBreadcrumbValue : 0u;
                        const u32 operation_index = node->BreadcrumbCount == 0u
                                                        ? 0u : std::min(completed_count, node->BreadcrumbCount - 1u);
                        const auto breadcrumb_op = node->pCommandHistory != nullptr && node->BreadcrumbCount != 0u
                                                       ? node->pCommandHistory[operation_index] : D3D12_AUTO_BREADCRUMB_OP_SETMARKER;
                        LOG_ERROR("DRED breadcrumb[{}]: command_list={}, queue={}, completed={}/{}, operation[{}]={}({})",
                                  node_index, command_list_name.empty() ? "<unnamed>" : command_list_name,
                                  command_queue_name.empty() ? "<unnamed>" : command_queue_name, completed_count,
                                  node->BreadcrumbCount, operation_index, AutoBreadcrumbOpName(breadcrumb_op),
                                  static_cast<u32>(breadcrumb_op));
                        for (u32 context_index = 0u; context_index < node->BreadcrumbContextsCount; ++context_index)
                        {
                            const auto &context = node->pBreadcrumbContexts[context_index];
                            LOG_ERROR("DRED breadcrumb[{}] context: index={}, name={}", node_index, context.BreadcrumbIndex,
                                      ToChar(context.pContextString));
                        }
                        ++node_index;
                    }
                }
            }
            else
            {
                D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT breadcrumbs{};
                if (SUCCEEDED(dred->GetAutoBreadcrumbsOutput(&breadcrumbs)))
                {
                    u32 node_index = 0u;
                    for (const auto *node = breadcrumbs.pHeadAutoBreadcrumbNode; node != nullptr; node = node->pNext)
                    {
                        const String command_list_name = node->pCommandListDebugNameA != nullptr
                                                             ? node->pCommandListDebugNameA : ToChar(node->pCommandListDebugNameW);
                        const u32 completed_count = node->pLastBreadcrumbValue != nullptr ? *node->pLastBreadcrumbValue : 0u;
                        LOG_ERROR("DRED breadcrumb[{}]: command_list={}, completed={}/{}", node_index++,
                                  command_list_name.empty() ? "<unnamed>" : command_list_name, completed_count,
                                  node->BreadcrumbCount);
                    }
                }
                else
                {
                    LOG_ERROR("D3D12 DRED auto-breadcrumb data is unavailable.");
                }
            }
        }

        if (g_engine_config._enable_dred_page_fault)
        {
            D3D12_DRED_PAGE_FAULT_OUTPUT page_fault{};
            if (SUCCEEDED(dred->GetPageFaultAllocationOutput(&page_fault)))
            {
                LOG_ERROR("DRED page fault virtual address: 0x{:X}", page_fault.PageFaultVA);
                const auto log_allocations = [](const char *list_name, const D3D12_DRED_ALLOCATION_NODE *node)
                {
                    for (u32 index = 0u; node != nullptr; node = node->pNext, ++index)
                    {
                        const String object_name = node->ObjectNameA != nullptr ? node->ObjectNameA
                                                                                  : ToChar(node->ObjectNameW);
                        LOG_ERROR("DRED {} allocation[{}]: type={}, name={}", list_name, index,
                                  static_cast<u32>(node->AllocationType), object_name.empty() ? "<unnamed>" : object_name);
                    }
                };
                log_allocations("existing", page_fault.pHeadExistingAllocationNode);
                log_allocations("recently_freed", page_fault.pHeadRecentFreedAllocationNode);
            }
            else
            {
                LOG_ERROR("D3D12 DRED page-fault data is unavailable.");
            }
        }
    }

    void D3DContext::LoadPipeline()
    {
        UINT dxgiFactoryFlags = 0;
        ComPtr<ID3D12DeviceRemovedExtendedDataSettings> dred_settings;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dred_settings))))
        {
            const auto breadcrumbs_enablement = g_engine_config._enable_dred_breadcrumbs
                                                     ? D3D12_DRED_ENABLEMENT_FORCED_ON
                                                     : D3D12_DRED_ENABLEMENT_FORCED_OFF;
            const auto page_fault_enablement = g_engine_config._enable_dred_page_fault
                                                   ? D3D12_DRED_ENABLEMENT_FORCED_ON
                                                   : D3D12_DRED_ENABLEMENT_FORCED_OFF;
            dred_settings->SetAutoBreadcrumbsEnablement(breadcrumbs_enablement);
            dred_settings->SetPageFaultEnablement(page_fault_enablement);
            ComPtr<ID3D12DeviceRemovedExtendedDataSettings1> dred_context_settings;
            if (SUCCEEDED(dred_settings.As(&dred_context_settings)))
                dred_context_settings->SetBreadcrumbContextEnablement(breadcrumbs_enablement);
        }
        else if (g_engine_config._enable_dred_breadcrumbs || g_engine_config._enable_dred_page_fault)
        {
            LOG_WARNING("DRED settings are unavailable on this system.");
        }
        if (g_engine_config._enable_d3d12_debug_layer)
        {
            // Enable the debug layer (requires the Graphics Tools "optional feature").
            // NOTE: Enabling the debug layer after device creation will invalidate the active device.
            {
                ComPtr<ID3D12Debug> debugController;
                if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController))))
                {
                    debugController->EnableDebugLayer();

                    // Enable additional debug layers.
                    dxgiFactoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
                }
            }
            //https://learn.microsoft.com/zh-cn/windows/win32/direct3d12/using-d3d12-debug-layer-gpu-based-validation
#if defined(_DEBUG)
            const char *gbv_value = std::getenv("AILU_D3D12_GBV");
            if (gbv_value != nullptr && std::strcmp(gbv_value, "1") == 0)
            {
                if (g_engine_config._enable_rdc || g_engine_config._enable_pix)
                    throw std::runtime_error("Native GBV acceptance requires capture backends disabled");
                EnableShaderBasedValidation();
                LOG_INFO("D3D12 native GPU-based validation enabled before device creation.");
            }
#endif
#if defined(CLSID_D3D12DeviceConfiguration)
            ComPtr<ID3D12DeviceConfiguration> config;
            if (SUCCEEDED(D3D12GetInterface(CLSID_D3D12DeviceConfiguration, IID_PPV_ARGS(&config))) && config)
            {
                config->SetEnabledExperimentalFeatures(1, &D3D12ExperimentalShaderModels, nullptr, nullptr);
            }
#endif
        }

        ComPtr<IDXGIFactory6> factory;
        ThrowIfFailed(CreateDXGIFactory2(dxgiFactoryFlags, IID_PPV_ARGS(&factory)));
        GetHardwareAdapter(factory.Get(), _p_adapter.GetAddressOf(), &_local_video_memory_info, &_non_local_video_memory_info);
        ThrowIfFailed(D3D12CreateDevice(_p_adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)));
        ComPtr<ID3D12Device> native_device;
        ThrowIfFailed(m_device.As(&native_device));
        DXGI_ADAPTER_DESC3 adapter_desc{};
        ThrowIfFailed(_p_adapter->GetDesc3(&adapter_desc));
        LOG_INFO("DX12 adapter: {} (vendor=0x{:04X}, device=0x{:04X}).", ToChar(adapter_desc.Description),
                 adapter_desc.VendorId, adapter_desc.DeviceId);
        const bool streamline_device_attached = _streamline_runtime.AttachD3D12Device(
                native_device.Get(), &adapter_desc.AdapterLuid, sizeof(adapter_desc.AdapterLuid));
        LOG_INFO("DRED diagnostics: breadcrumbs={}, page_fault={}",
                 g_engine_config._enable_dred_breadcrumbs, g_engine_config._enable_dred_page_fault);
        const auto raytracing_tier = GetDirectXRaytracingTier(_p_adapter.Get());
        _is_hardware_ray_tracing_supported = raytracing_tier != D3D12_RAYTRACING_TIER_NOT_SUPPORTED;
        _is_inline_ray_tracing_supported = raytracing_tier >= D3D12_RAYTRACING_TIER_1_1;
        LOG_INFO(" DirectX Raytracing Supported: {}, Inline Ray Query Supported: {}",
                 _is_hardware_ray_tracing_supported ? "Yes" : "No",
                 _is_inline_ray_tracing_supported ? "Yes" : "No");

        ComPtr<ID3D12InfoQueue> infoQueue;
        if (SUCCEEDED(m_device->QueryInterface(IID_PPV_ARGS(&infoQueue))))
        {
            // Kept alive for the per-frame drain in Present(); null when the debug layer is disabled.
            s_debug_message_queue = infoQueue;
            // 中断条件（BREAK）设置
            infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, TRUE);// 严重错误
            infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, TRUE);     // 普通错误，如你遇到的 Reset 错误
            infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_WARNING, FALSE);  // 可选：不在警告时中断

            // （可选）过滤无关紧要的消息
            D3D12_MESSAGE_ID denyIds[] = {
                    D3D12_MESSAGE_ID_MAP_INVALID_NULLRANGE,
                    D3D12_MESSAGE_ID_UNMAP_INVALID_NULLRANGE,
                    // 你可以把 COMMAND_ALLOCATOR_SYNC 留下，不屏蔽它
            };

            D3D12_INFO_QUEUE_FILTER filter = {};
            filter.DenyList.NumIDs = _countof(denyIds);
            filter.DenyList.pIDList = denyIds;
            infoQueue->AddStorageFilterEntries(&filter);
        }

#if defined(_DEBUG)
        if (const char *report_path = std::getenv("AILU_D3D12_VALIDATION_REPORT"); report_path != nullptr && report_path[0] != '\0')
        {
            if (!g_engine_config._enable_d3d12_debug_layer || g_engine_config._enable_rdc || g_engine_config._enable_pix)
                throw std::runtime_error("Native validation requires the debug layer and no capture backend");
            const char *gbv_value = std::getenv("AILU_D3D12_GBV");
            _native_validation = MakeScope<NativeValidation>(native_device.Get(), _debug_message_preservation,
                                                            report_path, gbv_value != nullptr && std::strcmp(gbv_value, "1") == 0);
            infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, FALSE);
            infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, FALSE);
        }
#endif
        D3DDescriptorMgr::Init();
        _descriptor_preparation = D3DDescriptorMgr::Get().GpuAllocator().BeginRecording();
        // Describe and create the command queue.
        D3D12_COMMAND_QUEUE_DESC queueDesc = {};
        queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
        queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        _streamline_device_proxy.Reset();
        if (streamline_device_attached &&
            StreamlineDx12Bridge::UpgradeDevice(_streamline_runtime, native_device.Get(),
                                                _streamline_device_proxy.GetAddressOf()))
        {
            const HRESULT queue_hr = _streamline_device_proxy->CreateCommandQueue(
                    &queueDesc, IID_PPV_ARGS(&m_commandQueue));
            if (SUCCEEDED(queue_hr))
            {
                _streamline_hooks_ready = true;
                LOG_INFO("Streamline: hooked ID3D12Device::CreateCommandQueue.");
            }
            else
            {
                LOG_WARNING("Streamline: proxy CreateCommandQueue failed (hr=0x{:08X}); using native DX12.",
                            static_cast<u32>(queue_hr));
                _streamline_device_proxy.Reset();
                ThrowIfFailed(m_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_commandQueue)));
            }
        }
        else
            ThrowIfFailed(m_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_commandQueue)));

        // #if defined(TRACY_ENABLE)
        //     _tracy_d3d12_ctx = TracyD3D12Context(m_device.Get(), m_commandQueue.Get());
        //     if (_tracy_d3d12_ctx)
        //     {
        //         static const char kQueueName[] = "D3D12 Graphics Queue";
        //         TracyD3D12ContextName(_tracy_d3d12_ctx, kQueueName, (uint16_t) (sizeof(kQueueName) - 1));
        //     }
        // #endif

        //m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
        //m_frameIndex = _swapchain->GetCurrentBackBufferIndex();

        // Create a RTV for each frame.
        //for (UINT n = 0; n < RenderConstants::kFrameCount; n++)
        //{
        //    _fence_value[n] = 0;
        //}

        {
            ThrowIfFailed(
                    CommandSignatureHelper::CreateDispatchCommandSignature(m_device.Get(), nullptr, _dispatch_cmd_sig.GetAddressOf()));
            ThrowIfFailed(CommandSignatureHelper::CreateDrawCommandSignature(m_device.Get(), nullptr, _draw_cmd_sig.GetAddressOf()));
            ThrowIfFailed(CommandSignatureHelper::CreateDrawIndexedCommandSignature(m_device.Get(), nullptr,
                                                                                    _draw_indexed_cmd_sig.GetAddressOf()));
        }
#ifdef _DIRECT_WRITE
        InitDirectWriteContext();
        // Query the desktop's dpi settings, which will be used to create
        // D2D's render targets.
        float dpiX;
        float dpiY;
#pragma warning(push)
#pragma warning(disable : 4996)// GetDesktopDpi is deprecated.
        m_d2dFactory->GetDesktopDpi(&dpiX, &dpiY);
#pragma warning(pop)
        D2D1_BITMAP_PROPERTIES1 bitmapProperties =
                D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                        D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_PREMULTIPLIED), dpiX, dpiY);
        for (UINT n = 0; n < RenderConstants::kFrameCount; n++)
        {
            // Create a wrapped 11On12 resource of this back buffer. Since we are
            // rendering all D3D12 content first and then all D2D content, we specify
            // the In resource state as RENDER_TARGET - because D3D12 will have last
            // used it in this state - and the Out resource state as PRESENT. When
            // ReleaseWrappedResources() is called on the 11On12 device, the resource
            // will be transitioned to the PRESENT state.
            D3D11_RESOURCE_FLAGS d3d11Flags = {D3D11_BIND_RENDER_TARGET};
            ThrowIfFailed(m_d3d11On12Device->CreateWrappedResource(_color_buffer[n].Get(), &d3d11Flags, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                                                   D3D12_RESOURCE_STATE_PRESENT, IID_PPV_ARGS(&m_wrappedBackBuffers[n])));

            // Create a render target for D2D to draw directly to this back buffer.
            ComPtr<IDXGISurface> surface;
            ThrowIfFailed(m_wrappedBackBuffers[n].As(&surface));
            ThrowIfFailed(m_d2dDeviceContext->CreateBitmapFromDxgiSurface(surface.Get(), &bitmapProperties, &m_d2dRenderTargets[n]));
        }
#endif
    }


    void D3DContext::LoadAssets()
    {
#ifdef _DIRECT_WRITE
        // Create D2D/DWrite objects for rendering text.
        {
            ThrowIfFailed(m_d2dDeviceContext->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), &m_textBrush));
            ThrowIfFailed(m_dWriteFactory->CreateTextFormat(L"Verdana", NULL, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                                            DWRITE_FONT_STRETCH_NORMAL, 50, L"en-us", &m_textFormat));
            ThrowIfFailed(m_textFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER));
            ThrowIfFailed(m_textFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER));
        }
#endif

        // Create synchronization objects.
        {
            ThrowIfFailed(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(_p_cmd_buffer_fence.GetAddressOf())));
            _p_cmd_buffer_fence->SetName(L"ALD3DFence");
            _p_cmd_buffer_fence_event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
            if (_p_cmd_buffer_fence_event == nullptr) { ThrowIfFailed(HRESULT_FROM_WIN32(GetLastError())); }
            //WaitForGpu();
        }
    }

    bool D3DContext::IsAsyncPsoCompilationEnabled()
    {
        // Reflection/UI owns EngineConfig on the main thread. Native producers only read this atomic snapshot.
        if (Application::IsMainThread()) _pso_compiler->SetAsynchronous(g_engine_config._enable_async_pso_compilation);
        return _pso_compiler->IsAsynchronous();
    }

    void D3DContext::PresentFrameImpl()
    {
        ProcessPendingShaderUpdates();
        IsAsyncPsoCompilationEnabled();
        ++_present_count;
        CollectExternalGpuLifetimes();
        auto completion = PrepareFrameCompletion(*this);
        auto *terminal = CommandPool::Get().Alloc<CommandPresent>();
#ifdef DEAR_IMGUI
        if (ImGuiRenderer::IsInitialized())
            terminal->_imgui_payload = ImGuiRenderer::Get().TakeFramePayload();
#endif
        terminal->_frame_completion = std::move(completion);
        auto releases = GpuResourceRegistry::Get().TakePendingReleases();
        if (!releases.empty())
            terminal->_resource_releases = MakeRef<PendingResourceReleases>(std::move(releases));
        Vector<GfxCommand *> cmds{terminal};
        Render::SubmitParams params{"Present", true};
#ifdef DEAR_IMGUI
        params._requires_owner_thread = ImGuiRenderer::FrameInfo(terminal->_imgui_payload)._requires_owner_thread;
#endif
        params._frame_completion = terminal->_frame_completion;
        params._backend_payload = MakeScope<D3DSubmissionPayload>(
            std::exchange(_descriptor_preparation, D3DDescriptorMgr::Get().GpuAllocator().BeginRecording()));
        FrameResourceManager::Get().CloseFrontendUploadPhase();
        SubmitWorkerCommands(std::move(cmds), std::move(params));
        RunWorkerSyncIfSingleThread();
        // Frameboundary drain: the debug layer store is drained here so a state error cannot hide until exit,
        // and so an undrained store cannot grow without bound across the session.
        if (!_debug_message_preservation->load()) DrainD3DDebugLayerMessages();
    }

    void D3DContext::EndFrame()
    {
        ProcessPendingShaderUpdates();
        IsAsyncPsoCompilationEnabled();
        CollectExternalGpuLifetimes();
        CollectRetiredResourceStates();
        GpuResourceRegistry::TakeResolveStats();
        ImageCaptureService::Tick();
        auto completion = PrepareFrameCompletion(*this);
        auto *terminal = CommandPool::Get().Alloc<CommandEndFrame>();
#ifdef DEAR_IMGUI
        if (ImGuiRenderer::IsInitialized())
            (void) ImGuiRenderer::Get().TakeFramePayload();
#endif
        terminal->_frame_completion = std::move(completion);
        auto releases = GpuResourceRegistry::Get().TakePendingReleases();
        if (!releases.empty())
            terminal->_resource_releases = MakeRef<PendingResourceReleases>(std::move(releases));
        Vector<GfxCommand *> cmds{terminal};
        Render::SubmitParams params{"EndFrame", true};
        params._frame_completion = terminal->_frame_completion;
        params._backend_payload = MakeScope<D3DSubmissionPayload>(
            std::exchange(_descriptor_preparation, D3DDescriptorMgr::Get().GpuAllocator().BeginRecording()));
        FrameResourceManager::Get().CloseFrontendUploadPhase();
        SubmitWorkerCommands(std::move(cmds), std::move(params));
        RunWorkerSyncIfSingleThread();
        if (!IsWorkerMultiThreadRendering() && !HasOutstandingSubmissionFrames())
            CollectDeferredGpuResources();
        if (!_debug_message_preservation->load()) DrainD3DDebugLayerMessages();
    }

    void D3DContext::EndFrameImpl(D3DCommandBuffer *cmd)
    {
        static TimeMgr s_timer;
        PROFILE_BLOCK_CPU("OffscreenEndFrame")
        ExecuteRHICommandBuffer(cmd);
        ImageCaptureService::Tick();
        EndNativeCaptureFrame();

        if (_frame_count % kResourceCleanupIntervalTick == 0u)
        {
            if (!_global_tracked_resource.empty())
            {
                u64 origin_res_num = _global_tracked_resource.size();
                auto it = _global_tracked_resource.lower_bound(_frame_count);
                if (it != _global_tracked_resource.end())
                    _global_tracked_resource.erase(_global_tracked_resource.begin(), it);
                else
                    _global_tracked_resource.clear();
                origin_res_num -= _global_tracked_resource.size();
            LOG_MODULE_DEBUG(ELogModule::kRHI, "D3DContext::EndFrame: Resource cleanup, {} resources released.", origin_res_num);
            }
            if (u64 release_size = GpuResourceManager::Get()->ReleaseSpace(); release_size > 0u)
            LOG_MODULE_DEBUG(ELogModule::kRHI, "D3DContext::EndFrame: Resource cleanup, {} byte released.", release_size);
            if (RenderTexture::TotalGPUMemerySize() > kMaxRenderTextureMemorySize)
            {
                g_pRenderTexturePool->TryCleanUp();
                D3DDescriptorMgr::Get().ReleaseSpace();
            }
        }
        _readback_pool->Tick(_frame_count);
        ImageCaptureService::Tick();
        ++_frame_count;
        _p_gpu_timer->EndFrame();
        Profiler::Get().CollectGPUTimeData();
        auto &render_data = Render::RenderingStates::RenderData();
        render_data.FrameTime = s_timer.GetElapsedSinceLastLocalMark();
        render_data.FrameRate = render_data.FrameTime > 0.0f ? 1000.0f / render_data.FrameTime : 0.0f;
        s_timer.MarkLocal();
        if (!_debug_message_preservation->load()) DrainD3DDebugLayerMessages();
    }

    void D3DContext::SetSubmissionGpuTimingEnabled(bool enabled)
    {
        if (!IsFrontendOwnerThread() || HasProducingFrame())
            throw std::logic_error("GPU submission timing changes require Main outside frontend production");
        DrainSubmissionFrames();
        auto *timer = static_cast<D3DGPUTimer *>(_p_gpu_timer.get());
        if (timer == nullptr)
        {
            if (enabled)
                throw std::logic_error("GPU timer is not initialized");
            return;
        }
        if (timer->SubmissionTimingEnabled())
            CollectSubmissionGpuTimings(true);
        // Bootstrap/standalone borrowers are outside DrainSubmissionFrames; retire their fixed prefix before publishing timing state.
        auto pause = PauseSubmission(10u);
        timer->SetSubmissionTimingEnabled(enabled, m_device.Get(), m_commandQueue.Get());
        _submission_gpu_timing_enabled.store(enabled, std::memory_order_release);
    }
    void D3DContext::CollectSubmissionGpuTimings(bool wait_for_pending)
    {
        if (!_submission_gpu_timing_enabled.load(std::memory_order_acquire))
            return;
        auto *timer = static_cast<D3DGPUTimer *>(_p_gpu_timer.get());
        if (timer == nullptr || !timer->SubmissionTimingEnabled())
            return;
        if (wait_for_pending)
        {
            if (!IsFrontendOwnerThread() || HasProducingFrame())
                throw std::logic_error("GPU timing tail collection requires Main outside frontend production");
            DrainSubmissionFrames();
            const u64 fence = timer->PendingSubmissionTimingFence();
            const u64 completed = GetFenceValueGPU();
            if (fence != 0u && completed != ~u64(0) && completed < fence)
                WaitForFence(fence);
        }
        timer->CollectSubmissionTimings(GetFenceValueGPU(), wait_for_pending);
    }

    void D3DContext::BeginCommandGroupRecording(Render::RHICommandBuffer *cmd_buffer, Render::SubmitParams &params, u64 submission_index)
    {
        auto *d3dcmd = static_cast<D3DCommandBuffer *>(cmd_buffer);
        if (_submission_gpu_timing_enabled.load(std::memory_order_acquire) && params._is_explicit_frame)
        {
            auto ticket = params._frame_ticket;
            if (!ticket.IsValid())
                ticket._frame_id = params._frame_id; // Keep the source ID when missing slot metadata makes this timing sample invalid.
            d3dcmd->SetSubmissionGpuFrame(ticket, params._is_end_frame);
        }
        if (auto *payload = dynamic_cast<D3DSubmissionPayload *>(params._backend_payload.get()))
        {
            if (auto prep = payload->TakeDescriptorPreparation())
            {
                auto &allocator = D3DDescriptorMgr::Get().GpuAllocator();
                allocator.AdoptRecording(prep, d3dcmd->GetDescriptorRecording(allocator));
            }
            params._backend_payload.reset();
        }
        d3dcmd->BeginRecordingGroup(params._name, params._frame_submission_index);
        if (g_engine_config._enable_dred_breadcrumbs)
        {
            const WString command_list_name = ToWChar(std::format("GpuCommandWorker[{}-{}] {}", d3dcmd->FirstGroupSubmissionIndex(),
                d3dcmd->LastGroupSubmissionIndex(), d3dcmd->RecordingGroupName()));
            d3dcmd->NativeCmdList()->SetName(command_list_name.c_str());
        }
        d3dcmd->AdoptTempRTLeases(params._released_temp_rts);
        if ((g_engine_config._enable_pix || g_engine_config._enable_dred_breadcrumbs) &&
            !params._is_end_frame && !params._is_render_graph_pass && !params._name.empty())
        {
            PIXBeginEvent(d3dcmd->NativeCmdList(), 0u, params._name.c_str());
        }
    }

    void D3DContext::EndCommandGroupRecording(Render::RHICommandBuffer *cmd_buffer, const Render::SubmitParams &params)
    {
        auto *d3dcmd = static_cast<D3DCommandBuffer *>(cmd_buffer);
        if ((g_engine_config._enable_pix || g_engine_config._enable_dred_breadcrumbs) &&
            !params._is_end_frame && !params._is_render_graph_pass && !params._name.empty())
        {
            PIXEndEvent(d3dcmd->NativeCmdList());
        }
    }

    void D3DContext::OnWorkerEndFrame(bool is_sync_mode)
    {
        D3DDescriptorMgr::Get().GpuAllocator().CollectCompleted();
        GraphicsContext::OnWorkerEndFrame(is_sync_mode);
        if (auto *app = Application::Instance(); app != nullptr && app->IsBatchMode())
        {
            const auto &stats = Render::RenderingStates::RenderData();
            const auto runtime_stats = Render::GraphicsPipelineStateMgr::Get().GetRuntimeStats();
            const auto recipe_stats = Render::GraphicsPipelineStateMgr::Get().GetPrewarmStats();
            auto *native_cache = GetPipelineCache();
            const auto native_stats = native_cache != nullptr ? native_cache->GetStats() : D3DPipelineCache::Stats{};
            LOG_INFO("[PsoValidation] Frame draws={} dispatches={} lookups={} ready_hits={} misses={} pso_draw_skipped={} dirty={} "
                     "runtime_new={} runtime_ready_total={} runtime_failed_total={} runtime_ready_hits={} runtime_pending_hits={} "
                     "runtime_failed_hits={} runtime_create_total={} native_library_hits={} native_create_attempts={} "
                     "recipe_seen={} recipe_queued={} recipe_ready={} recipe_stale={} recipe_failed={}",
                     stats.DrawCall, stats.DispatchCall, stats.PsoLookupCount, stats.PsoCacheHitCount,
                     stats.PsoCacheMissCount, stats.PsoDrawSkippedCount, stats.GfxPsoDirtyCount,
                     runtime_stats._new_request_count, runtime_stats._ready_count, runtime_stats._failed_count,
                     runtime_stats._ready_hit_count, runtime_stats._pending_hit_count, runtime_stats._failed_hit_count,
                     runtime_stats._native_create_count, native_stats._load_hit, native_stats._load_miss,
                     recipe_stats._seen_count, recipe_stats._queued_count,
                     recipe_stats._ready_count, recipe_stats._stale_count, recipe_stats._failed_count);
        }
    }

    void D3DContext::OnWorkerAbortFrame(bool is_async_error, const char *reason)
    {
        // Failure unwinds and joins recording jobs first; Stop invokes this hook only after its consumer joined.
        CancelNativeCaptureAfterRecorderRetirement();
        if (_submission_gpu_timing_enabled.load(std::memory_order_acquire))
            static_cast<D3DGPUTimer *>(_p_gpu_timer.get())->AbortIncompleteSubmissionTimings();
        if (is_async_error)
            ReportDeviceRemoved(S_OK, reason);
        GraphicsContext::OnWorkerAbortFrame(is_async_error, reason);
    }

    void D3DContext::ReportDeviceRemoval(const char *operation)
    {
        ReportDeviceRemoved(S_OK, operation);
    }

    u64 D3DContext::GetFenceValueGPU()
    {
        return _p_cmd_buffer_fence->GetCompletedValue();
    }

    u64 D3DContext::GetFenceValueCPU() const { return _fence_value.load(std::memory_order_acquire); }

    Ref<Render::Texture> D3DContext::BackbufferImpl(Window &window) const
    {
        std::lock_guard lock(_render_windows_mtx);
        for (const auto &ctx : _render_windows)
            if (ctx->_window == &window) return ctx->_swapchain;
        return {};
    }

    void D3DContext::RegisterWindowImpl(Window *window)
    {
        if (!TryWaitForDestructiveRenderBoundary("register window"))
            throw std::logic_error("Window registration must occur before frontend frame production");
        std::lock_guard<std::mutex> lock(_render_windows_mtx);
        if (window == nullptr) throw std::invalid_argument("Cannot register a null window");
        for (const auto &existing : _render_windows)
            if (existing->_window == window) throw std::invalid_argument("Window already has a swapchain");
        UINT dxgiFactoryFlags = 0;

        ComPtr<IDXGIFactory6> factory;
        ThrowIfFailed(CreateDXGIFactory2(dxgiFactoryFlags, IID_PPV_ARGS(&factory)));
        ComPtr<IDXGIFactory6> proxy_factory;
        ComPtr<IDXGIFactory> native_base_factory;
        ThrowIfFailed(factory.As(&native_base_factory));
        if (_streamline_hooks_ready &&
            !StreamlineDx12Bridge::UpgradeFactory(_streamline_runtime, native_base_factory.Get(),
                                                  proxy_factory.GetAddressOf()))
        {
            _streamline_hooks_ready = false;
            LOG_WARNING("Streamline: factory proxy unavailable; this window will use native DXGI.");
        }

        auto ctx = MakeScope<RenderWindowCtx>();
        ctx->_window = window;
        ctx->_rtv_allocation = D3DDescriptorMgr::Get().AllocCPU(RenderConstants::kFrameCount, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        ctx->_width = window->GetWidth();
        ctx->_height = window->GetHeight();
        // Describe and create the swap chain.
        DXGI_SWAP_CHAIN_DESC1 swapChainDesc = {};
        swapChainDesc.BufferCount = RenderConstants::kFrameCount;
        swapChainDesc.Width = window->GetWidth();
        swapChainDesc.Height = window->GetHeight();
        swapChainDesc.Format = RenderConstants::kColorRange == EColorRange::kLDR ? ConvertToDXGIFormat(RenderConstants::kLDRFormat)
                                                                                 : ConvertToDXGIFormat(RenderConstants::kHDRFormat);
        swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        swapChainDesc.SampleDesc.Count = 1;
        swapChainDesc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
        auto hwnd = static_cast<HWND>(ctx->_window->GetNativeWindowPtr());
        {
            D3DSwapchainInitializer initializer;
            initializer._command_queue = m_commandQueue.Get();
            initializer._device = m_device.Get();
            initializer._factory = factory.Get();
            initializer._proxy_factory = proxy_factory.Get();
            initializer._streamline_runtime = _streamline_hooks_ready ? &_streamline_runtime : nullptr;
            initializer._format =
                    RenderConstants::kColorRange == EColorRange::kLDR ? RenderConstants::kLDRFormat : RenderConstants::kHDRFormat;
            initializer._is_fullscreen = false;
            Vector<D3D12_CPU_DESCRIPTOR_HANDLE> rtvs(RenderConstants::kFrameCount);
            for (u16 i = 0; i < RenderConstants::kFrameCount; i++) rtvs[i] = ctx->_rtv_allocation.At(i);
            initializer._rtvs = rtvs;
            initializer._swapchain_desc = swapChainDesc;
            initializer._window = window;
            ctx->_swapchain = PublishGpuResource(AdoptGpuResource(new D3DSwapchainTexture(initializer)));
            ctx->_swapchain_format = ConvertToDXGIFormat(initializer._format);
        }
        if (g_engine_config._enable_pix)
        {
            PIXSetTargetWindow(hwnd);
            PIXSetHUDOptions(PIXHUDOptions::PIX_HUD_SHOW_ON_NO_WINDOWS);
        }
        ctx->_frame_index = ctx->_swapchain->GetCurrentBackBufferIndex();
        ThrowIfFailed(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(ctx->_fence.GetAddressOf())));
        ctx->_fence->SetName(std::format(L"{}_fence", ToWChar(ctx->_window->GetTitle())).c_str());
        ctx->_fence_event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
        if (ctx->_fence_event == nullptr) ThrowIfFailed(HRESULT_FROM_WIN32(GetLastError()));
        //ctx->_swapchain->Name(ToChar(ctx->_window->GetTitle()));
        _render_windows.emplace_back(std::move(ctx));
    }

    void D3DContext::UnregisterWindowImpl(Window *window)
    {
        {
            std::lock_guard<std::mutex> lock(_render_windows_mtx);
            const bool registered = std::any_of(_render_windows.begin(), _render_windows.end(),
                [&](const auto &ctx) { return ctx->_window == window; });
            if (!registered)
                return;
        }
        // Never join a CPU consumer while holding the window list lock needed by Present.
        if (!TryWaitForDestructiveRenderBoundary("unregister window"))
            throw std::logic_error("Window destruction must occur after frontend frame Seal");
        std::lock_guard<std::mutex> lock(_render_windows_mtx);
        // The frontend must already be quiescent. Drain submitted owners before returning the window's RTV allocation.
        WaitForGpuImpl();
        RHICommandBufferPool::ReleaseCompletedTrackedResources();
        for (const auto &ctx : _render_windows)
            if (ctx->_window == window)
                RenderTexture::UnregisterWindowBackBuffer(window, ctx->_swapchain.get());
        // Remove discovery before retiring the resource; its deferred destructor may run several frames later.
        std::erase_if(_render_windows, [&](Scope<RenderWindowCtx> &ctx) -> bool { return ctx->_window == window; });
    }

    void D3DContext::RequestCaptureImpl()
    {
        TakePixCapture();
    }

    bool D3DContext::RequiresSerializedSubmission() const
    {
        return _capture_serialization_required.load(std::memory_order_acquire);
    }
    void D3DContext::NotifySubmissionSerializationReady()
    {
        if (_capture_serialization_required.load(std::memory_order_acquire))
            _capture_serialization_ready.store(true, std::memory_order_release);
    }
    void D3DContext::PrepareCaptureSerialization()
    {
        if (SubmissionFrameCapacity() == 1u)
            NotifySubmissionSerializationReady();
        else if (!HasProducingFrame())
            ApplyRequestedSubmissionCapacity();
        // A request during an inter-frame producer remains pending. The next Reserve drains it before publishing ready.
    }
    void D3DContext::FinishCaptureSerialization()
    {
        _capture_serialization_ready.store(false, std::memory_order_release);
        _capture_window.store(nullptr, std::memory_order_release);
        _capture_serialization_required.store(false, std::memory_order_release);
    }
    void D3DContext::OnWorkerBeginFrame(bool is_sync_mode, u64 frame_id)
    {
        GraphicsContext::OnWorkerBeginFrame(is_sync_mode, frame_id);
        TryBeginBackendCapture();
    }
    void D3DContext::RequestPixCaptureImpl(bool open_ui)
    {
        if (!IsFrontendOwnerThread())
            throw std::logic_error("PIX capture requests require the Main owner");
        if (!g_engine_config._enable_pix)
        {
            LOG_WARNING("PIX capture is disabled.");
            return;
        }
        if (_capture_serialization_required.load(std::memory_order_acquire))
        {
            LOG_WARNING("A native capture is already active or pending.");
            return;
        }
        auto *window = Application::FocusedWindow();
        if (auto *app = Application::Instance(); window == nullptr && app != nullptr)
            window = app->GetWindowPtr();
        if (window == nullptr || window->GetNativeWindowPtr() == nullptr)
        {
            LOG_WARNING("PIX capture requires an available application window.");
            return;
        }
        _capture_serialization_ready.store(false, std::memory_order_relaxed);
        _capture_window.store(window->GetNativeWindowPtr(), std::memory_order_relaxed);
        _pix_capture_open_ui.store(open_ui, std::memory_order_relaxed);
        _is_pix_capture_pending.store(true, std::memory_order_relaxed);
        _capture_serialization_required.store(true, std::memory_order_release);
        try
        {
            PrepareCaptureSerialization();
        }
        catch (...)
        {
            _is_pix_capture_pending.store(false, std::memory_order_release);
            FinishCaptureSerialization();
            throw;
        }
    }
    void D3DContext::RequestRenderDocCaptureImpl()
    {
        if (!IsFrontendOwnerThread())
            throw std::logic_error("RenderDoc capture requests require the Main owner");
        if (_capture_serialization_required.load(std::memory_order_acquire))
        {
            LOG_WARNING("A native capture is already active or pending.");
            return;
        }
        if (s_rdc_api == nullptr && !RdcLoadLatestRdcGpuCapturerLibrary())
        {
            LOG_WARNING("RenderDoc is not available. Launch the Editor through RenderDoc or install RenderDoc first.");
            return;
        }
        auto *window = Application::FocusedWindow();
        if (auto *app = Application::Instance(); window == nullptr && app != nullptr)
            window = app->GetWindowPtr();
        if (window == nullptr || window->GetNativeWindowPtr() == nullptr)
        {
            LOG_WARNING("RenderDoc capture requires an available application window.");
            return;
        }
        _capture_serialization_ready.store(false, std::memory_order_relaxed);
        _capture_window.store(window->GetNativeWindowPtr(), std::memory_order_relaxed);
        _renderdoc_capture_triggered.store(false, std::memory_order_relaxed);
        _is_renderdoc_frame_capturing.store(false, std::memory_order_relaxed);
        _is_renderdoc_capture_pending.store(true, std::memory_order_relaxed);
        _capture_serialization_required.store(true, std::memory_order_release);
        try
        {
            PrepareCaptureSerialization();
        }
        catch (...)
        {
            _is_renderdoc_capture_pending.store(false, std::memory_order_release);
            FinishCaptureSerialization();
            throw;
        }
        LOG_INFO("RenderDoc capture requested; waiting for serialized native submission.");
    }
    void D3DContext::TryBeginBackendCapture()
    {
        if (!_capture_serialization_required.load(std::memory_order_acquire) ||
            !_capture_serialization_ready.load(std::memory_order_acquire))
            return;
        if (_is_pix_capture_pending.exchange(false, std::memory_order_acq_rel))
        {
            const bool started = BeginPixCapture();
            _is_pix_frame_capturing.store(started, std::memory_order_release);
            if (!started)
                FinishCaptureSerialization();
        }
        if (_is_renderdoc_capture_pending.load(std::memory_order_acquire) &&
            !_renderdoc_capture_triggered.load(std::memory_order_acquire))
        {
            void *window = _capture_window.load(std::memory_order_acquire);
            if (s_rdc_api == nullptr || window == nullptr)
            {
                _is_renderdoc_capture_pending.store(false, std::memory_order_release);
                FinishCaptureSerialization();
                return;
            }
            // Only the ordered native consumer touches the SDK's mutable capture state.
            s_rdc_api->SetActiveWindow(reinterpret_cast<RENDERDOC_DevicePointer>(m_device.Get()),
                                      reinterpret_cast<RENDERDOC_WindowHandle>(window));
            _renderdoc_capture_count_before.store(s_rdc_api->GetNumCaptures(), std::memory_order_release);
            if (s_rdc_api->IsFrameCapturing() != 0u)
            {
                LOG_ERROR("RenderDoc capture could not start: another SDK capture is already active.");
                _is_renderdoc_capture_pending.store(false, std::memory_order_release);
                FinishCaptureSerialization();
                return;
            }
            // Explicit start/end avoids an SDK-owned next-frame trigger that cannot be cancelled before it starts.
            s_rdc_api->StartFrameCapture(reinterpret_cast<RENDERDOC_DevicePointer>(m_device.Get()),
                                         reinterpret_cast<RENDERDOC_WindowHandle>(window));
            if (s_rdc_api->IsFrameCapturing() == 0u)
            {
                LOG_ERROR("RenderDoc StartFrameCapture did not establish an active SDK capture.");
                _is_renderdoc_capture_pending.store(false, std::memory_order_release);
                FinishCaptureSerialization();
                return;
            }
            _is_renderdoc_frame_capturing.store(true, std::memory_order_release);
            _renderdoc_capture_triggered.store(true, std::memory_order_release);
        }
    }

    void D3DContext::RequestResizeImpl(void *window_handle, const u32 width, const u32 height)
    {
        if (width == 0u || height == 0u) return;
        if (width > 16384u || height > 16384u) throw std::invalid_argument("Swapchain resize exceeds supported extent");
        std::lock_guard<std::mutex> lock(_render_windows_mtx);
        auto it = std::find_if(_render_windows.begin(), _render_windows.end(),
                               [&](Scope<RenderWindowCtx> &ctx) -> bool { return ctx->_window->GetNativeWindowPtr() == window_handle; });
        if (it != _render_windows.end())
        {
            // Coalesce back to the current extent without creating a destructive no-op boundary.
            const u32 new_size = ((*it)->_width == width && (*it)->_height == height)
                ? 0u : (static_cast<u32>(width) << 16) | static_cast<u32>(height & 0xFFFF);
            (*it)->_new_backbuffer_size.store(new_size);
        }
    }


    void D3DContext::ApplyPendingResizesImpl()
    {
        {
            std::lock_guard<std::mutex> lock(_render_windows_mtx);
            if (std::none_of(_render_windows.begin(), _render_windows.end(),
                             [](const auto &ctx) { return ctx->_new_backbuffer_size.load() != 0u; }))
                return;
        }
        // Leave pending sizes intact during frontend production; a later legal boundary applies them.
        if (!TryWaitForDestructiveRenderBoundary("swapchain resize"))
            return;
        // 必须在帧边界（上一帧命令缓冲全部归还到池中、且当前没有任何命令缓冲在录制）执行：
        // ResizeBuffers 要求后台缓冲不再被任何对象引用。命令缓冲的状态跟踪器会持有
        // 后台缓冲的强引用直至 GPU 完成；等待队列并回收完成命令后才能 ResizeBuffers。
        std::lock_guard<std::mutex> lock(_render_windows_mtx);
        for (auto &ctx: _render_windows)
        {
            const u32 new_pack_size = ctx->_new_backbuffer_size.exchange(0u);
            if (new_pack_size == 0u)
                continue;
            // 先清空，避免 resize 期间窗口再次触发事件时把新尺寸覆盖掉
            const u32 new_width = (new_pack_size >> 16) & 0xFFFF;
            const u32 new_height = new_pack_size & 0xFFFF;
            ctx->WaitForGpu(m_commandQueue.Get());
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            ctx->_swapchain->Resize((u16) new_width, (u16) new_height);
            ctx->_width = new_width;
            ctx->_height = new_height;
            ctx->WaitForGpu(m_commandQueue.Get());
            MemoryDebugService::Get().RecordLifecycleMarker("resize", std::format("{}x{}", new_width, new_height));
        }
    }

    void D3DContext::PresentImpl(D3DCommandBuffer *cmd, const Ref<Render::ImGuiFramePayload> &payload)
    {
        static TimeMgr s_timer;
        PROFILE_BLOCK_CPU("Reslove")
        {
            std::lock_guard<std::mutex> lock(_render_windows_mtx);
#ifdef DEAR_IMGUI
            if (!_render_windows.empty() && payload)
            {
                auto rtv_handle = *_render_windows[0]->_swapchain->TargetCPUHandle(cmd);
                cmd->SetRenderTargets(1u, &rtv_handle, nullptr);
                ImGuiRenderer::Get().Render(cmd, payload);
            }
#endif// DEAR_IMGUI
            // Present the frame.
            for (auto &ctx: _render_windows)
            {
#ifndef _DIRECT_WRITE
                ctx->_swapchain->PreparePresent(cmd);
#endif// !_DIRECT_WRITE
            }
            ExecuteRHICommandBuffer(cmd);
            for (auto &ctx: _render_windows)
            {
                {
                    PROFILE_BLOCK_CPU("Present")
                    ctx->_swapchain->Present();
                }
                {
                    s_timer.MarkLocal();
                    //WaitForGpu();
                    ctx->MoveToNextFrame(m_commandQueue.Get());
                    //if (Application::Get().GetFrameCount() % 60 == 0)
                    Render::RenderingStates::RenderData().GpuLatency = s_timer.GetElapsedSinceLastLocalMark();
                }
            }
            EndNativeCaptureFrame();
        }

#ifdef _DIRECT_WRITE
        //RenderUI
        {
            D2D1_SIZE_F rtSize = m_d2dRenderTargets[m_frameIndex]->GetSize();
            D2D1_RECT_F textRect = D2D1::RectF(0, 0, rtSize.width, rtSize.height);
            static const WCHAR text[] = L"11On12";

            // Acquire our wrapped render target resource for the current back buffer.
            m_d3d11On12Device->AcquireWrappedResources(m_wrappedBackBuffers[m_frameIndex].GetAddressOf(), 1);

            // Render text directly to the back buffer.
            m_d2dDeviceContext->SetTarget(m_d2dRenderTargets[m_frameIndex].Get());
            m_d2dDeviceContext->BeginDraw();
            m_d2dDeviceContext->SetTransform(D2D1::Matrix3x2F::Identity());
            m_d2dDeviceContext->DrawText(text, _countof(text) - 1, m_textFormat.Get(), &textRect, m_textBrush.Get());
            ThrowIfFailed(m_d2dDeviceContext->EndDraw());

            // Release our wrapped render target resource. Releasing
            // transitions the back buffer resource to the state specified
            // as the OutState when the wrapped resource was created.
            m_d3d11On12Device->ReleaseWrappedResources(m_wrappedBackBuffers[m_frameIndex].GetAddressOf(), 1);

            // Flush to submit the 11 command list to the shared command queue.
            m_d3d11DeviceContext->Flush();
        }
#endif//  _DIRECT_WRITE

        if (_frame_count % kResourceCleanupIntervalTick == 0)
        {
            if (_global_tracked_resource.size() > 0)
            {
                u64 origin_res_num = _global_tracked_resource.size();
                auto it = _global_tracked_resource.lower_bound(_frame_count);
                if (it != _global_tracked_resource.end()) { _global_tracked_resource.erase(_global_tracked_resource.begin(), it); }
                else
                    _global_tracked_resource.clear();
                origin_res_num -= _global_tracked_resource.size();
                LOG_MODULE_DEBUG(ELogModule::kRHI, "D3DContext::Present: Resource cleanup, {} resources released.", origin_res_num);
            }
            if (u64 release_size = GpuResourceManager::Get()->ReleaseSpace(); release_size > 0)
            {
                LOG_MODULE_DEBUG(ELogModule::kRHI, "D3DContext::Present: Resource cleanup, {} byte released.", release_size);
            }
            if (RenderTexture::TotalGPUMemerySize() > kMaxRenderTextureMemorySize)
            {
                g_pRenderTexturePool->TryCleanUp();
                D3DDescriptorMgr::Get().ReleaseSpace();
            }
        }
        _readback_pool->Tick(_frame_count);
        ++_frame_count;
        _p_gpu_timer->EndFrame();
        Profiler::Get().CollectGPUTimeData();

        // #if defined(TRACY_ENABLE)
        //         if (_tracy_d3d12_ctx)
        //         {
        //             TracyD3D12NewFrame(_tracy_d3d12_ctx);
        //             TracyD3D12Collect(_tracy_d3d12_ctx);
        //         }
        // #endif
        //CommandBufferPool::ReleaseAll();
        TryOpenRenderDocCapture();
        //if (Application::Get().GetFrameCount() % 60 == 0)
        {
            auto& rd = Render::RenderingStates::RenderData();
            rd.FrameTime = s_timer.GetElapsedSinceLastLocalMark();
            rd.FrameRate = 1000.0f / rd.FrameTime;
        }
        s_timer.MarkLocal();
    }
    bool D3DContext::BeginPixCapture()
    {
        if (!g_engine_config._enable_pix)
        {
            LOG_WARNING("PIX capture is disabled.");
            return false;
        }

        LOG_WARNING("Begin PIX capture...");
        static PIXCaptureParameters s_params{};
        void *window = _capture_window.load(std::memory_order_acquire);
        if (window == nullptr)
        {
            LOG_WARNING("PIX capture requires its captured application window.");
            return false;
        }
        PIXSetTargetWindow(static_cast<HWND>(window));
        _pix_capture_name = std::format(L"{}_{}{}", L"NewCapture", ToWChar(TimeMgr::CurrentTime("%Y-%m-%d_%H%M%S")), L".wpix");
        s_params.GpuCaptureParameters.FileName = _pix_capture_name.data();
        HRESULT result = PIXBeginCapture(PIX_CAPTURE_GPU, &s_params);
        if (FAILED(result))
        {
            LOG_ERROR("PIXBeginCapture failed: {}", result);
            return false;
        }
        return true;
    }

    void D3DContext::EndPixCapture(bool allow_ui)
    {
        if (!_is_pix_frame_capturing.exchange(false, std::memory_order_acq_rel))
            return;
        const bool open_ui = allow_ui && _pix_capture_open_ui.load(std::memory_order_acquire);
        const HRESULT result = PIXEndCapture(false);
        FinishCaptureSerialization();
        if (FAILED(result) && result != E_PENDING)
        {
            LOG_ERROR("PIXEndCapture failed: {}", result);
            return;
        }
        LOG_INFO("PIX capture ended: {} (result={})", ToChar(_pix_capture_name), result);
        if (open_ui)
            PIXOpenCaptureInUI(_pix_capture_name.data());
    }

    void D3DContext::EndNativeCaptureFrame()
    {
        if (_is_pix_frame_capturing.load(std::memory_order_acquire))
            EndPixCapture();
        if (_is_renderdoc_frame_capturing.exchange(false, std::memory_order_acq_rel))
        {
            void *window = _capture_window.load(std::memory_order_acquire);
            const bool ended = s_rdc_api != nullptr && s_rdc_api->IsFrameCapturing() != 0u &&
                s_rdc_api->EndFrameCapture(reinterpret_cast<RENDERDOC_DevicePointer>(m_device.Get()),
                                           reinterpret_cast<RENDERDOC_WindowHandle>(window)) != 0u;
            if (!ended)
            {
                LOG_ERROR("RenderDoc EndFrameCapture failed; no successful native capture is claimed.");
                _is_renderdoc_capture_pending.store(false, std::memory_order_release);
                _renderdoc_capture_triggered.store(false, std::memory_order_release);
                FinishCaptureSerialization();
            }
        }
        TryOpenRenderDocCapture();
    }
    void D3DContext::CancelNativeCaptureAfterRecorderRetirement() noexcept
    {
        // The ordered consumer owns SDK state. Atomic claims make a later Stop hook harmless after failure cleanup.
        _capture_serialization_ready.store(false, std::memory_order_release);
        const bool pix_active = _is_pix_frame_capturing.exchange(false, std::memory_order_acq_rel);
        const bool renderdoc_active = _is_renderdoc_frame_capturing.exchange(false, std::memory_order_acq_rel);
        _is_pix_capture_pending.store(false, std::memory_order_release);
        _is_renderdoc_capture_pending.store(false, std::memory_order_release);
        _renderdoc_capture_triggered.store(false, std::memory_order_release);
        _pix_capture_open_ui.store(false, std::memory_order_release);
        void *window = _capture_window.load(std::memory_order_acquire);
        if (pix_active)
        {
            const HRESULT result = PIXEndCapture(false);
            if (FAILED(result) && result != E_PENDING)
            {
                LOG_ERROR("PIX abort cleanup failed (result={}); local capture admission is reset.", result);
            }
            else
            {
                LOG_INFO("PIX capture ended during abort; Replay UI was not opened (result={}).", result);
            }
        }
        if (renderdoc_active && s_rdc_api != nullptr)
        {
            if (s_rdc_api->IsFrameCapturing() != 0u)
            {
                int major = 0, minor = 0, patch = 0;
                s_rdc_api->GetAPIVersion(&major, &minor, &patch);
                const bool can_discard = (major > 1 || (major == 1 && minor >= 4)) && s_rdc_api->DiscardFrameCapture != nullptr;
                const auto device = reinterpret_cast<RENDERDOC_DevicePointer>(m_device.Get());
                const auto native_window = reinterpret_cast<RENDERDOC_WindowHandle>(window);
                const u32 result = can_discard ? s_rdc_api->DiscardFrameCapture(device, native_window)
                                               : s_rdc_api->EndFrameCapture(device, native_window);
                if (result == 0u)
                {
                    LOG_ERROR("RenderDoc abort cleanup failed (API {}.{}.{}, discard={}); SDK cancellation is not established.",
                              major, minor, patch, can_discard);
                }
                else
                {
                    LOG_INFO("RenderDoc abort cleanup completed (API {}.{}.{}, discard={}); Replay UI was not opened.",
                             major, minor, patch, can_discard);
                }
            }
            else
                LOG_WARNING("RenderDoc abort observed no active SDK capture; no SDK cancellation is claimed.");
        }
        FinishCaptureSerialization();
    }
    void D3DContext::TryOpenRenderDocCapture()
    {
        if (!_is_renderdoc_capture_pending.load(std::memory_order_acquire) ||
            !_renderdoc_capture_triggered.load(std::memory_order_acquire) || s_rdc_api == nullptr)
            return;

        const u32 capture_count = s_rdc_api->GetNumCaptures();
        if (capture_count <= _renderdoc_capture_count_before)
            return;

        const u32 capture_index = capture_count - 1u;
        u32 path_length = 0u;
        if (s_rdc_api->GetCapture(capture_index, nullptr, &path_length, nullptr) == 0u || path_length == 0u)
        {
            LOG_ERROR("RenderDoc capture completed, but its file path could not be queried.");
            _is_renderdoc_capture_pending.store(false, std::memory_order_release);
            _renderdoc_capture_triggered.store(false, std::memory_order_release);
            FinishCaptureSerialization();
            return;
        }

        Vector<char> capture_path(path_length, '\0');
        if (s_rdc_api->GetCapture(capture_index, capture_path.data(), &path_length, nullptr) == 0u)
        {
            LOG_ERROR("RenderDoc capture completed, but its file path could not be read.");
            _is_renderdoc_capture_pending.store(false, std::memory_order_release);
            _renderdoc_capture_triggered.store(false, std::memory_order_release);
            FinishCaptureSerialization();
            return;
        }

        if (s_rdc_api->IsTargetControlConnected())
        {
            s_rdc_api->ShowReplayUI();
        }
        else
        {
            const u32 replay_pid = s_rdc_api->LaunchReplayUI(1u, capture_path.data());
            if (replay_pid == 0u)
                LOG_WARNING("RenderDoc capture saved, but its Replay UI could not be launched.");
        }
        _is_renderdoc_capture_pending.store(false, std::memory_order_release);
        _renderdoc_capture_triggered.store(false, std::memory_order_release);
        FinishCaptureSerialization();
    }

    void D3DContext::ResizeSwapChainImpl(const u32 width, const u32 height)
    {
        if (width == _render_windows[_cur_ctx_index]->_width && height == _render_windows[_cur_ctx_index]->_height) return;
        //m_frameIndex = _swapchain->GetCurrentBackBufferIndex();
#ifdef _DIRECT_WRITE
        m_d2dDeviceContext->SetTarget(nullptr);
#endif
        //m_d3d11On12Device->ReleaseWrappedResources(m_wrappedBackBuffers[m_frameIndex].GetAddressOf(), 1);
        WaitForGpu();
        // Release the resources holding references to the swap chain (requirement of
        // IDXGISwapChain::ResizeBuffers) and reset the frame fence values to the
        // current fence value.
        for (UINT n = 0; n < RenderConstants::kFrameCount; n++)
        {
#ifdef _DIRECT_WRITE
            m_wrappedBackBuffers[n].Reset();
            m_d2dRenderTargets[n].Reset();
#endif
        }
#ifdef _DIRECT_WRITE
        m_d3d11DeviceContext->Flush();
#endif
        // Resize the swap chain to the desired dimensions.
        //DXGI_SWAP_CHAIN_DESC desc = {};
        //m_swapChain->GetDesc(&desc);
        //ThrowIfFailed(m_swapChain->ResizeBuffers(RenderConstants::kFrameCount, width, height, desc.BufferDesc.Format, desc.Flags));
        //BOOL fullscreenState;
        //ThrowIfFailed(m_swapChain->GetFullscreenState(&fullscreenState, nullptr));
        //m_windowedMode = !fullscreenState;
        //m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
        WaitForGpu();
        _render_windows[_cur_ctx_index]->_width = width;
        _render_windows[_cur_ctx_index]->_height = height;
#ifdef _DIRECT_WRITE
        // Query the desktop's dpi settings, which will be used to create
        // D2D's render targets.
        float dpiX;
        float dpiY;
#pragma warning(push)
#pragma warning(disable : 4996)// GetDesktopDpi is deprecated.
        m_d2dFactory->GetDesktopDpi(&dpiX, &dpiY);
#pragma warning(pop)
        D2D1_BITMAP_PROPERTIES1 bitmapProperties =
                D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                        D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_PREMULTIPLIED), dpiX, dpiY);

        for (UINT n = 0; n < RenderConstants::kFrameCount; n++)
        {
            ThrowIfFailed(m_swapChain->GetBuffer(n, IID_PPV_ARGS(&_color_buffer[n])));
            _color_buffer[n]->SetName(L"back_buffer");
            m_device->CreateRenderTargetView(_color_buffer[n].Get(), nullptr, _rtv_allocation.At(n));
            // Create a wrapped 11On12 resource of this back buffer. Since we are
            // rendering all D3D12 content first and then all D2D content, we specify
            // the In resource state as RENDER_TARGET - because D3D12 will have last
            // used it in this state - and the Out resource state as PRESENT. When
            // ReleaseWrappedResources() is called on the 11On12 device, the resource
            // will be transitioned to the PRESENT state.
            D3D11_RESOURCE_FLAGS d3d11Flags = {D3D11_BIND_RENDER_TARGET};
            ThrowIfFailed(m_d3d11On12Device->CreateWrappedResource(_color_buffer[n].Get(), &d3d11Flags, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                                                   D3D12_RESOURCE_STATE_PRESENT, IID_PPV_ARGS(&m_wrappedBackBuffers[n])));
            // Create a render target for D2D to draw directly to this back buffer.
            ComPtr<IDXGISurface> surface;
            ThrowIfFailed(m_wrappedBackBuffers[n].As(&surface));
            ThrowIfFailed(m_d2dDeviceContext->CreateBitmapFromDxgiSurface(surface.Get(), &bitmapProperties, &m_d2dRenderTargets[n]));
            //rtvHandle.Offset(1, _rtv_desc_size);
            //ThrowIfFailed(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_commandAllocators[n])));
        }
#else

#endif//_DIRECT_WRITE
    }

#ifdef _DIRECT_WRITE
    void D3DContext::InitDirectWriteContext()
    {
        //ThrowIfFailed(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown **>(&_dw_factory)));
        ComPtr<ID3D11Device> d3d11_dev = nullptr;
        UINT d3d11DeviceFlags = 0U;
        D2D1_FACTORY_OPTIONS d2dFactoryOptions = {};
#ifdef _DEBUG
        d3d11DeviceFlags = D3D11_CREATE_DEVICE_DEBUG | D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        d2dFactoryOptions.debugLevel = D2D1_DEBUG_LEVEL_INFORMATION;
#else
        d3d11DeviceFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#endif
        ComPtr<ID3D11Device> d3d11Device;
        ThrowIfFailed(D3D11On12CreateDevice(m_device.Get(), d3d11DeviceFlags, nullptr, 0U,
                                            reinterpret_cast<IUnknown **>(m_commandQueue.GetAddressOf()), 1U, 0U, &d3d11Device,
                                            &m_d3d11DeviceContext, nullptr));
        ThrowIfFailed(d3d11Device.As(&m_d3d11On12Device));
        // Create D2D/DWrite components.
        {
            D2D1_DEVICE_CONTEXT_OPTIONS deviceOptions = D2D1_DEVICE_CONTEXT_OPTIONS_NONE;
            ThrowIfFailed(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory3), &d2dFactoryOptions, &m_d2dFactory));
            ComPtr<IDXGIDevice> dxgiDevice;
            ThrowIfFailed(m_d3d11On12Device.As(&dxgiDevice));
            ThrowIfFailed(m_d2dFactory->CreateDevice(dxgiDevice.Get(), &m_d2dDevice));
            ThrowIfFailed(m_d2dDevice->CreateDeviceContext(deviceOptions, &m_d2dDeviceContext));
            ThrowIfFailed(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &m_dWriteFactory));
        }
    }
#endif
    void D3DContext::ReadBack(GpuResource *res, u8 *data, u32 size)
    {
        if (res == nullptr || res->GetResourceType() != EGpuResType::kBuffer || data == nullptr)
            throw std::invalid_argument("Buffer readback requires a valid resource, destination and byte range");
        auto pause = PauseSubmission(11u);
        SyncGpuResourcesForImmediateRecording();
        GpuResourceRegistry::ReadScope readers(GpuResourceRegistry::Get());
        const auto version = res->CurrentBufferDataVersion() != nullptr ? *res->CurrentBufferDataVersion() : BufferDataVersion{};
        const auto upload_owner = version.PinUploadOwner();
        ValidateBufferReadbackSource(res, size);
        ComPtr<ID3D12Resource> source = res->NativeResource().As<ID3D12Resource>();
        ValidateBufferReadback(source.Get(), size);
        auto copy_dst = _readback_pool->Acquire(size, _frame_count);
        auto command = RHICommandBufferPool::Get("Buffer readback");
        try
        {
            auto *native_command = static_cast<D3DCommandBuffer *>(command.get());
            if (auto *buffer = dynamic_cast<D3DGPUBuffer *>(res))
                native_command->EnsureBufferVersion(buffer, version);
            res->RequireState(command.get(), EResourceState::kCopySource);
            if (auto *buffer = dynamic_cast<D3DGPUBuffer *>(res)) source = native_command->ResolveBufferResource(buffer)._resource;
            else source = res->NativeResource().As<ID3D12Resource>();
            native_command->NativeCmdList()->CopyBufferRegion(copy_dst.Get(), 0u, source.Get(), 0u, size);
            ExecuteRHICommandBuffer(command.get());
            while (_p_cmd_buffer_fence->GetCompletedValue() < native_command->_fence_value) std::this_thread::yield();
            ReadMappedBuffer(copy_dst.Get(), size, [data, size](u8 *mapped) { std::memcpy(data, mapped, size); });
        }
        catch (...)
        {
            RHICommandBufferPool::Release(command);
            throw;
        }
        RHICommandBufferPool::Release(command);
    }

    void D3DContext::ReadBack(const D3DResource &resource, u8 *data, u32 size)
    {
        if (data == nullptr) throw std::invalid_argument("Buffer readback destination must be nonnull");
        ValidateBufferReadback(resource.Get(), size);
        auto copy_dst = _readback_pool->Acquire(size, _frame_count);
        auto command = RHICommandBufferPool::Get("Native buffer readback");
        try
        {
            auto *native_command = static_cast<D3DCommandBuffer *>(command.get());
            D3D12_HEAP_PROPERTIES heap{};
            ThrowIfFailed(resource->GetHeapProperties(&heap, nullptr));
            if (heap.Type != D3D12_HEAP_TYPE_UPLOAD)
                native_command->RequireAccess(resource, {EAccessType::kCopyRead, EPipelineStage::kCopy});
            native_command->NativeCmdList()->CopyBufferRegion(copy_dst.Get(), 0u, resource.Get(), 0u, size);
            ExecuteRHICommandBuffer(command.get());
            while (_p_cmd_buffer_fence->GetCompletedValue() < native_command->_fence_value) std::this_thread::yield();
            ReadMappedBuffer(copy_dst.Get(), size, [data, size](u8 *mapped) { std::memcpy(data, mapped, size); });
        }
        catch (...)
        {
            RHICommandBufferPool::Release(command);
            throw;
        }
        RHICommandBufferPool::Release(command);
    }

    void D3DContext::ReadBackAsync(const D3DResource &resource, u32 size, std::function<void(const u8 *)> callback)
    {
        if (!callback) throw std::invalid_argument("Buffer readback callback must be nonempty");
        ValidateBufferReadback(resource.Get(), size);
        auto copy_dst = _readback_pool->Acquire(size, _frame_count);
        auto command = RHICommandBufferPool::Get("Native buffer async readback");
        try
        {
            auto *native_command = static_cast<D3DCommandBuffer *>(command.get());
            D3D12_HEAP_PROPERTIES heap{};
            ThrowIfFailed(resource->GetHeapProperties(&heap, nullptr));
            if (heap.Type != D3D12_HEAP_TYPE_UPLOAD)
                native_command->RequireAccess(resource, {EAccessType::kCopyRead, EPipelineStage::kCopy});
            native_command->NativeCmdList()->CopyBufferRegion(copy_dst.Get(), 0u, resource.Get(), 0u, size);
            QueueBufferReadback(native_command, _p_cmd_buffer_fence, copy_dst, resource._resource, size,
                                [callback = std::move(callback)](u8 *mapped) { callback(mapped); });
            ExecuteRHICommandBuffer(command.get());
        }
        catch (...)
        {
            RHICommandBufferPool::Release(command);
            throw;
        }
        RHICommandBufferPool::Release(command);
    }

    void D3DContext::ReadBackAsync(GpuResource *res, std::function<void(u8 *)> callback)
    {
        auto *buffer = dynamic_cast<GPUBuffer *>(res);
        if (buffer == nullptr) throw std::invalid_argument("Whole-buffer asynchronous readback requires a buffer");
        ReadBackAsync(res, buffer->GetRequestedSize(), std::move(callback));
    }

    void D3DContext::ReadBackAsync(GpuResource *res, u64 size, std::function<void(u8 *)> callback)
    {
        if (res == nullptr || res->GetResourceType() != EGpuResType::kBuffer || !callback)
            throw std::invalid_argument("Buffer readback requires a valid resource and callback");
        auto pause = PauseSubmission(12u);
        SyncGpuResourcesForImmediateRecording();
        GpuResourceRegistry::ReadScope readers(GpuResourceRegistry::Get());
        const auto version = res->CurrentBufferDataVersion() != nullptr ? *res->CurrentBufferDataVersion() : BufferDataVersion{};
        const auto upload_owner = version.PinUploadOwner();
        ValidateBufferReadbackSource(res, size);
        ComPtr<ID3D12Resource> source = res->NativeResource().As<ID3D12Resource>();
        ValidateBufferReadback(source.Get(), size);
        auto copy_dst = _readback_pool->Acquire(size, _frame_count);
        auto command = RHICommandBufferPool::Get("Buffer async readback");
        try
        {
            auto *native_command = static_cast<D3DCommandBuffer *>(command.get());
            if (auto *buffer = dynamic_cast<D3DGPUBuffer *>(res))
                native_command->EnsureBufferVersion(buffer, version);
            res->RequireState(command.get(), EResourceState::kCopySource);
            if (auto *buffer = dynamic_cast<D3DGPUBuffer *>(res)) source = native_command->ResolveBufferResource(buffer)._resource;
            else source = res->NativeResource().As<ID3D12Resource>();
            native_command->NativeCmdList()->CopyBufferRegion(copy_dst.Get(), 0u, source.Get(), 0u, size);
            QueueBufferReadback(native_command, _p_cmd_buffer_fence, copy_dst, source, size, std::move(callback));
            ExecuteRHICommandBuffer(command.get());
        }
        catch (...)
        {
            RHICommandBufferPool::Release(command);
            throw;
        }
        RHICommandBufferPool::Release(command);
    }

    void D3DContext::CreateResource(GpuResource *res) { CreateResource(res, nullptr); }

    void D3DContext::CreateResourceSync(GpuResource *res) { CreateResourceSync(res, nullptr); }

    void D3DContext::CreateResource(GpuResource *res, UploadParams *params)
    {
        const auto delete_params = [](UploadParams *value) { AL_DELETE(value); };
        std::unique_ptr<UploadParams, decltype(delete_params)> params_owner(params, delete_params);
        if (res == nullptr)
            throw std::invalid_argument("Resource creation requires a resource");
        const u64 revision = res->BeginCreation();
        if (res->GetResourceType() == EGpuResType::kGraphicsPSO || res->GetResourceType() == EGpuResType::kRenderTexture)
        {
            res->Upload(this, nullptr, params);
            res->CompleteCreation(revision, 0u);
            if (res->Handle().IsValid() && !GpuResourceRegistry::Get().Publish(res->Handle()))
                throw std::logic_error("Native-created resource publication failed");
        }
        else
        {
            auto owner = std::dynamic_pointer_cast<GpuResource>(res->SharedFromThis());
            if (!owner || owner.get() != res)
                throw std::logic_error("Queued resource creation requires its exact adopted owner");
            auto cmd = CommandPool::Get().Alloc<CommandGpuResourceUpload>();
            cmd->_res = res != nullptr ? res->Handle() : GpuResourceHandle{};
            cmd->_params = params_owner.release();
            cmd->_creation_revision = revision;
            if (!GpuResourceRegistry::Get().Publish(res->Handle()))
            {
                CommandPool::Get().DeAlloc(cmd);
                throw std::logic_error("Resource must be adopted and initialized before asynchronous creation");
            }
            Vector<GfxCommand *> cmds = {cmd};
            Render::SubmitParams submit{"ResourceCreate: " + res->NameSnapshot()};
            submit._resource_owners.push_back(std::move(owner));
            SubmitWorkerCommands(std::move(cmds), std::move(submit));
        }
    }

    void D3DContext::CreateResourceSync(GpuResource *res, UploadParams *params)
    {
        const auto delete_params = [](UploadParams *value) { AL_DELETE(value); };
        std::unique_ptr<UploadParams, decltype(delete_params)> params_owner(params, delete_params);
        if (res == nullptr)
            throw std::invalid_argument("Resource creation requires a resource");
        const u64 revision = res->BeginCreation();
        if (res->GetResourceType() == EGpuResType::kGraphicsPSO || res->GetResourceType() == EGpuResType::kRenderTexture)
        {
            res->Upload(this, nullptr, params);
            res->CompleteCreation(revision, 0u);
            if (res->Handle().IsValid() && !GpuResourceRegistry::Get().Publish(res->Handle()))
                throw std::logic_error("Native-created resource publication failed");
            return;
        }

        auto pause = PauseSubmission(13u);
        SyncGpuResourcesForImmediateRecording();
        auto rhi_cmd = RHICommandBufferPool::Get("SyncTask");
        ImmediateRecordingGuard recording_guard{rhi_cmd};
        GpuResourceRegistry::ReadScope readers(GpuResourceRegistry::Get());
        auto *native_command = static_cast<D3DCommandBuffer *>(rhi_cmd.get());
        native_command->BeginResourceUpload();
        res->Upload(this, rhi_cmd.get(), params);
        if (!native_command->ResourceUploadHasGpuWork())
        {
            res->CompleteCreation(revision, 0u);
        }
        else
        {
            native_command->AddPostSubmitCallback([res, revision](u64 fence)
            {
                res->CompleteCreation(revision, fence);
            });
            ExecuteRHICommandBuffer(rhi_cmd.get());
        }
        if (res->Handle().IsValid() && !GpuResourceRegistry::Get().Publish(res->Handle()))
            throw std::logic_error("Synchronous resource publication failed");
    }

    void D3DContext::ProcessGpuCommand(GfxCommand *cmd, RHICommandBuffer *cmd_buffer)
    {
        D3DCommandBuffer *d3dcmd = static_cast<D3DCommandBuffer *>(cmd_buffer);
        auto dxcmd = d3dcmd->NativeCmdList();
        if (cmd->GetCmdType() == EGpuCommandType::kAllocConstBuffer)
        {
            auto alloc_cmd = static_cast<CommandAllocConstBuffer *>(cmd);
            // 数据已在录制阶段上传到帧上传缓冲区，这里只需登记GPU句柄供compute dispatch路径使用
            UploadBuffer::Allocation alloc;
            alloc.GPU = alloc_cmd->_gpu_handle;
            alloc._size = alloc_cmd->_size;
            d3dcmd->_allocations[alloc_cmd->_name] = alloc;
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kClearTarget)
        {
            auto clear_cmd = static_cast<CommandClearTarget *>(cmd);
            if (clear_cmd->_flag & EClearFlag::kColor)
            {
                u16 color_num = std::min<u16>(clear_cmd->_color_target_num, d3dcmd->_color_count);
                for (u16 i = 0; i < color_num; ++i)
                {
                    dxcmd->ClearRenderTargetView(*d3dcmd->_colors[i], clear_cmd->_colors[i].Data(), 0, nullptr);
                }
            }
            if (clear_cmd->_flag & EClearFlag::kDepth)
            {
                D3D12_CLEAR_FLAGS depth_flag = D3D12_CLEAR_FLAG_DEPTH;
                if (clear_cmd->_flag & EClearFlag::kStencil) depth_flag |= D3D12_CLEAR_FLAG_STENCIL;
                dxcmd->ClearDepthStencilView(*d3dcmd->_depth, depth_flag, clear_cmd->_depth, clear_cmd->_stencil, 0, nullptr);
            }
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kSetTarget)
        {
            auto set_cmd = static_cast<CommandSetTarget *>(cmd);
            auto *depth_target = static_cast<RenderTexture *>(GpuResourceRegistry::Get().Resolve(set_cmd->_depth_target));
            d3dcmd->ResetRenderTarget();
            if (set_cmd->_color_target_num == 0)
            {
                if (depth_target != nullptr)
                {
                    cmd_buffer->RecordingContext().SetRenderTargetState(EALGFormat::kALGFormatUNKOWN,
                                                                        depth_target->PixelFormat(), 0);
                    auto drt = static_cast<D3DRenderTexture *>(depth_target);
                    d3dcmd->SetActiveRenderTarget(depth_target);
                    d3dcmd->_color_count = 0u;
                    d3dcmd->_depth = set_cmd->_read_only_depth_stencil ? drt->ReadOnlyDepthCPUHandle(d3dcmd) :
                        drt->TargetCPUHandle(d3dcmd, set_cmd->_depth_index);
                    const Rect viewport = D3DConvertUtils::ClampViewportToTarget(
                            set_cmd->_viewports[0], depth_target->Width(), depth_target->Height());
                    d3dcmd->_scissors[0] = D3DConvertUtils::ToD3DRect(viewport);
                    d3dcmd->_viewports[0] = D3DConvertUtils::ToD3DViewport(viewport);
                    d3dcmd->SetRenderTargets(0u, nullptr, d3dcmd->_depth);
                    d3dcmd->SetScissors(1u, d3dcmd->_scissors.data());
                    d3dcmd->SetViewports(1u, d3dcmd->_viewports.data());
                }
                else
                {
                    // A zero-target SetRenderTarget is used to detach an RTV before a texture readback.
                    d3dcmd->SetRenderTargets(0u, nullptr, nullptr);
                }
            }
            else
            {
                d3dcmd->_color_count = set_cmd->_color_target_num;
                bool is_depth_valid = depth_target != nullptr;
                d3dcmd->_depth =
                        is_depth_valid
                                ? (set_cmd->_read_only_depth_stencil ? static_cast<D3DRenderTexture *>(depth_target)->ReadOnlyDepthCPUHandle(d3dcmd) :
                                   static_cast<D3DRenderTexture *>(depth_target)->TargetCPUHandle(d3dcmd, set_cmd->_depth_index))
                                : nullptr;
                u32 target_width = is_depth_valid ? depth_target->Width() : UINT32_MAX;
                u32 target_height = is_depth_valid ? depth_target->Height() : UINT32_MAX;
                for (u16 i = 0; i < set_cmd->_color_target_num; ++i)
                {
                    auto *color_target = static_cast<RenderTexture *>(GpuResourceRegistry::Get().Resolve(set_cmd->_color_target[i]));
                    if (color_target == nullptr)
                    {
                        d3dcmd->_color_count = 0u;
                        return;
                    }
                    target_width = std::min<u32>(target_width, color_target->Width());
                    target_height = std::min<u32>(target_height, color_target->Height());
                }
                D3D12_CPU_DESCRIPTOR_HANDLE handles[RenderConstants::kMaxMRTNum]{};
                for (u16 i = 0; i < d3dcmd->_color_count; ++i)
                {
                    auto *color_target = static_cast<RenderTexture *>(GpuResourceRegistry::Get().Resolve(set_cmd->_color_target[i]));
                    if (color_target == nullptr)
                        return;
                    d3dcmd->SetActiveRenderTarget(color_target);
                    const Rect viewport = D3DConvertUtils::ClampViewportToTarget(
                            set_cmd->_viewports[i], target_width, target_height);
                    d3dcmd->_scissors[i] = D3DConvertUtils::ToD3DRect(viewport);
                    d3dcmd->_viewports[i] = D3DConvertUtils::ToD3DViewport(viewport);
                    EALGFormat color_format = color_target->PixelFormat();
                    cmd_buffer->RecordingContext().SetRenderTargetState(
                            color_format, is_depth_valid ? depth_target->PixelFormat() : EALGFormat::kALGFormatUNKOWN,
                            (u8) i);
                    D3D12_CPU_DESCRIPTOR_HANDLE *rtv;
                    if (color_target->IsSwapChain())
                    {
                        auto rt = static_cast<D3DSwapchainTexture *>(color_target);
                        rtv = rt->TargetCPUHandle(d3dcmd);
                    }
                    else
                    {
                        auto rt = static_cast<D3DRenderTexture *>(color_target);
                        rtv = rt->TargetCPUHandle(d3dcmd, set_cmd->_color_indices[i]);
                    }
                    d3dcmd->_colors[i] = rtv;
                    handles[i] = *d3dcmd->_colors[i];
                }
                d3dcmd->SetScissors(set_cmd->_color_target_num, d3dcmd->_scissors.data());
                d3dcmd->SetViewports(set_cmd->_color_target_num, d3dcmd->_viewports.data());
                d3dcmd->SetRenderTargets(d3dcmd->_color_count, handles, d3dcmd->_depth);
            }
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kCustom)
        {
            auto custom_cmd = static_cast<CommandCustom *>(cmd);
            custom_cmd->_func(cmd_buffer);
            d3dcmd->ResetGraphicsStateCache();
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kScissorRect)
        {
            auto scissor_cmd = static_cast<CommandScissor *>(cmd);
            D3D12_RECT d3d_rects[RenderConstants::kMaxMRTNum]{};
            for (u32 i = 0; i < scissor_cmd->_num; ++i) { d3d_rects[i] = D3DConvertUtils::ToD3DRect(scissor_cmd->_rects[i]); }
            d3dcmd->SetScissors(scissor_cmd->_num, d3d_rects);
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kResourceUpload)
        {
            auto upload_cmd = static_cast<CommandGpuResourceUpload *>(cmd);
            if (auto *res = GpuResourceRegistry::Get().Resolve(upload_cmd->_res); res != nullptr)
            {
                d3dcmd->BeginResourceUpload();
                res->Upload(this, cmd_buffer, upload_cmd->_params);
                const u64 revision = upload_cmd->_creation_revision;
                if (!d3dcmd->ResourceUploadHasGpuWork())
                {
                    res->CompleteCreation(revision, 0u);
                }
                else
                {
                    d3dcmd->AddPostSubmitCallback([res, revision](u64 fence)
                    {
                        res->CompleteCreation(revision, fence);
                    });
                }
            }
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kRequireResourceState)
        {
            auto state_cmd = static_cast<CommandRequireResourceState *>(cmd);
            if (auto *res = GpuResourceRegistry::Get().Resolve(state_cmd->_res); res != nullptr)
            {
                if (auto *buffer = AsD3DBuffer(res))
                    d3dcmd->EnsureBufferVersion(buffer, state_cmd->_buffer_version);
                if (state_cmd->_uses_access) static_cast<D3DCommandBuffer *>(cmd_buffer)->RequireAccess(res, state_cmd->_access);
                else res->RequireState(cmd_buffer, state_cmd->_state, state_cmd->_sub_res);
            }
            else if (state_cmd->_uses_access) throw std::invalid_argument("Resource access packet refers to a retired resource");
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kUavBarrier)
        {
            auto barrier_cmd = static_cast<CommandUavBarrier *>(cmd);
            if (auto *res = GpuResourceRegistry::Get().Resolve(barrier_cmd->_res); res != nullptr)
                res->UavBarrier(cmd_buffer);
            else
                cmd_buffer->UavBarrier();
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kDraw)
        {
            ++d3dcmd->Statistics()._draw_command_count;
            auto draw_cmd = static_cast<CommandDraw *>(cmd);
            const auto &material_state = draw_cmd->_material_draw_state;
            auto *shader = static_cast<Shader *>(GpuResourceRegistry::Get().Resolve(material_state._shader));
            auto *vb = static_cast<VertexBuffer *>(GpuResourceRegistry::Get().Resolve(draw_cmd->_vb));
            auto *ib = static_cast<IndexBuffer *>(GpuResourceRegistry::Get().Resolve(draw_cmd->_ib));
            auto *arg_buffer = static_cast<GPUBuffer *>(GpuResourceRegistry::Get().Resolve(draw_cmd->_arg_buffer));
            const auto &vertex_bindings = draw_cmd->_vertex_bindings;
            if (vb != nullptr && !vertex_bindings)
                throw std::logic_error("Recorded draw is missing its vertex binding snapshot");
            const u32 captured_vertex_count = vertex_bindings ? vertex_bindings->_vertex_count : 0u;
            const auto &index_bindings = draw_cmd->_index_bindings;
            if (ib != nullptr && !index_bindings)
                throw std::logic_error("Recorded draw is missing its index binding snapshot");
            const u32 captured_index_count = index_bindings ? index_bindings->_index_count : 0u;
            AL_ASSERT(shader != nullptr);
            if (draw_cmd->_vb.IsValid() && vb == nullptr)
                LOG_ERROR("[DX12] Draw skipped: vertex buffer handle unresolved ({}, {})", draw_cmd->_vb._index, draw_cmd->_vb._generation);
            if (draw_cmd->_ib.IsValid() && ib == nullptr)
                LOG_ERROR("[DX12] Draw skipped: index buffer handle unresolved ({}, {})", draw_cmd->_ib._index, draw_cmd->_ib._generation);

#if AILU_ENABLE_FRAME_DEBUGGER
            auto *capture_writer = cmd_buffer->CaptureWriter();
            u32 draw_event_id = 0u;
            Render::FrameDebugger::DrawEventCapture draw_cap;
            if (capture_writer)
            {
                draw_cap._pass_index = draw_cmd->_pass_index;
                draw_cap._sub_mesh = draw_cmd->_sub_mesh;
                draw_cap._variant_hash = material_state._variant_hash;
                draw_cap._vertex_count = draw_cmd->_vertex_count;
                draw_cap._index_count = draw_cmd->_index_num;
                draw_cap._index_start = draw_cmd->_index_start;
                draw_cap._instance_count = draw_cmd->_instance_count;
                draw_cap._start_instance = draw_cmd->_start_instance;
                draw_cap._argument_offset = draw_cmd->_arg_offset;
                draw_cap._is_indexed = (ib != nullptr);
                draw_cap._is_indirect = (arg_buffer != nullptr);
                draw_cap._is_procedural = (vb == nullptr);
                draw_cap._material_binding_invalid_reasons = material_state._material_binding_invalid_reasons;
                draw_cap._material_binding_result = material_state._material_binding_result;
            }
#endif

            // Uploads preceding this draw have submitted their native allocations. GPU completion remains the public IsReady contract.
            if (!material_state._is_ready || (vb != nullptr && vb->UploadRevision() == 0u) || (ib != nullptr && ib->UploadRevision() == 0u) ||
                (arg_buffer != nullptr && !arg_buffer->IsReady()))
            {
                LOG_WARNING("[DX12] Draw skipped: shader or resources not ready material={} shader={} vb_handle=({}, {}) ib_handle=({}, {})",
                            draw_cmd->_material_id, shader != nullptr ? shader->Name() : String("null"),
                            draw_cmd->_vb._index, draw_cmd->_vb._generation,
                            draw_cmd->_ib._index, draw_cmd->_ib._generation);
#if AILU_ENABLE_FRAME_DEBUGGER
                if (capture_writer)
                {
                    auto mat_id = static_cast<Render::FrameDebugger::CaptureObjectId>(draw_cmd->_material_id);
                    auto shader_id = capture_writer->RegisterObject(shader, Render::FrameDebugger::ECaptureObjectType::kShader, 0u);
                    draw_event_id = capture_writer->RecordDrawEvent(draw_cap, mat_id, shader_id);
                    capture_writer->SetEventResult(draw_event_id, Render::FrameDebugger::EFrameEventExecutionResult::kSkippedShaderNotReady);
                }
#endif
                return;
            }
            shader->Bind(cmd_buffer, material_state._pass_index, material_state._variant_hash);
            cmd_buffer->RecordingContext().ConfigureRasterizerState(material_state._raster_state_hash);
            cmd_buffer->RecordingContext().ConfigureStencilReference(material_state._stencil_ref);
            const auto &binding_snapshot = material_state._bindings;
            for (u16 i = 0u; i < binding_snapshot._entry_count; ++i)
            {
                const auto &binding = binding_snapshot._entries[i];
                if (binding._resource_type == EBindResDescType::kConstBufferRaw && binding._data_version._persistent_upload)
                {
                    if (!binding._data_version.IsValid())
                        throw std::logic_error("Standalone constant snapshot is missing its native upload page");
                    d3dcmd->RetainResource(binding._data_version._upload._native_page.As<ID3D12Resource>());
                }
                auto *binding_resource = GpuResourceRegistry::Get().Resolve(binding._resource);
                const bool null_buffer = !binding._resource.IsValid() &&
                    (binding._resource_type == EBindResDescType::kBuffer || binding._resource_type == EBindResDescType::kRWBuffer);
                if (binding_resource == nullptr && !null_buffer && binding._resource_type != EBindResDescType::kConstBufferRaw)
                    throw std::invalid_argument(std::format(
                        "Graphics binding snapshot contains a stale resource handle: shader={} material={} slot={} type={} handle=({}, {})",
                        shader->Name(), draw_cmd->_material_id, binding._slot, static_cast<u32>(binding._resource_type),
                        binding._resource._index, binding._resource._generation));
                if (binding_resource != nullptr && !IsShaderResourceTypeCompatible(binding_resource, binding._resource_type))
                    throw std::invalid_argument("Graphics binding snapshot resource type does not match reflection");
                if (auto *buffer = AsD3DBuffer(binding_resource))
                {
                    d3dcmd->EnsureBufferVersion(buffer, binding._data_version);
                }
                cmd_buffer->RecordingContext().SubmitBindResource(
                    {binding_resource, binding._resource_type, binding._slot, binding._priority, binding._addi_info});
            }
#if AILU_ENABLE_FRAME_DEBUGGER
            const auto hits_before = cmd_buffer->RecordingContext().RenderingStatesData().PsoCacheHitCount;
#endif
            auto pso = cmd_buffer->RecordingContext().FindMatchPSO();
            if (pso == nullptr)
            {
                ++cmd_buffer->RecordingContext().RenderingStatesData().PsoDrawSkippedCount;
                LOG_WARNING("[DX12] Draw skipped: PSO unavailable material={} vb_handle=({}, {}) ib_handle=({}, {})",
                            draw_cmd->_material_id, draw_cmd->_vb._index, draw_cmd->_vb._generation,
                            draw_cmd->_ib._index, draw_cmd->_ib._generation);
            }
#if AILU_ENABLE_FRAME_DEBUGGER
            if (capture_writer)
            {
                draw_cap._pso_dirty_reasons = (u32)cmd_buffer->RecordingContext().TakePsoDirtyReasons();
                const bool was_hit =
                    cmd_buffer->RecordingContext().RenderingStatesData().PsoCacheHitCount > hits_before;
                const auto lookup_result = pso == nullptr ? Render::FrameDebugger::EPsoLookupResult::kNotReady :
                    was_hit ? Render::FrameDebugger::EPsoLookupResult::kCacheHit :
                              Render::FrameDebugger::EPsoLookupResult::kCacheMiss;
                draw_cap._pso_lookup_result = static_cast<u8>(lookup_result);
                draw_cap._pso_bind_reason = pso == nullptr ? (u8)Render::FrameDebugger::EPsoBindReason::kCacheHit :
                    (d3dcmd->IsGraphicsPSOActive(pso) ? (u8)Render::FrameDebugger::EPsoBindReason::kCacheHit :
                                                          (u8)Render::FrameDebugger::EPsoBindReason::kPsoObjectChanged);
                Render::FrameDebugger::PsoLookupCapture pso_lookup;
                pso_lookup._dirty_reasons = draw_cap._pso_dirty_reasons;
                pso_lookup._pso_lookup_result = draw_cap._pso_lookup_result;
                pso_lookup._pso_bind_reason = draw_cap._pso_bind_reason;
                capture_writer->RecordPsoLookup(pso_lookup);

                Render::FrameDebugger::MaterialBindingCapture material_binding;
                material_binding._result = material_state._material_binding_result;
                material_binding._invalid_reasons = material_state._material_binding_invalid_reasons;
                material_binding._material_resource_version = material_state._material_version;
                material_binding._layout_version = material_state._binding_layout_version;
                material_binding._variant_hash = material_state._variant_hash;
                material_binding._global_layout_version = material_state._global_layout_version;
                material_binding._global_binding_version = material_state._global_binding_version;
                capture_writer->RecordMaterialBinding(material_binding);
            }
#endif
            if (pso != nullptr)
            {
#if AILU_ENABLE_FRAME_DEBUGGER
                if (capture_writer)
                {
                    auto mat_id = static_cast<Render::FrameDebugger::CaptureObjectId>(draw_cmd->_material_id);
                    auto shader_id = capture_writer->RegisterObject(shader, Render::FrameDebugger::ECaptureObjectType::kShader,
                                                                     capture_writer->InternString(shader->Name()));
                    auto pso_id = capture_writer->RegisterObject(pso, Render::FrameDebugger::ECaptureObjectType::kGraphicsPso, 0u);
                    draw_cap._pso_id = pso_id;
                    // CommandDraw uses zero as "use the complete bound buffer". Capture the same resolved values
                    // used by the actual draw path; indexed draws still have a meaningful vertex-buffer count.
                    if (draw_cap._vertex_count == 0u && vb)
                        draw_cap._vertex_count = captured_vertex_count;
                    if (draw_cap._is_indexed && draw_cap._index_count == 0u)
                        draw_cap._index_count = captured_index_count;
                    if (vb)
                    {
                        auto vb_id = capture_writer->RegisterObject(vb, Render::FrameDebugger::ECaptureObjectType::kVertexBuffer, 0u);
                        draw_cap._vertex_buffer_id = vb_id;
                    }
                    if (ib)
                    {
                        auto ib_id = capture_writer->RegisterObject(ib, Render::FrameDebugger::ECaptureObjectType::kIndexBuffer, 0u);
                        draw_cap._index_buffer_id = ib_id;
                    }
                    draw_event_id = capture_writer->RecordDrawEvent(draw_cap, mat_id, shader_id);
                    capture_writer->SetCurrentDrawEventId(draw_event_id);
                }
#endif
                AL_ASSERT(pso->Hash() == cmd_buffer->RecordingContext()._current_key);
                bool is_indexed_draw = ib != nullptr;
                bool is_instance_draw = draw_cmd->_instance_count > 1;
                BindParams params;
                params._params._vb_binder._layout = &pso->StateDescriptor()._input_layout;
                pso->Bind(cmd_buffer, params);
                if (draw_cmd->_is_scene_primitive_draw)
                    dxcmd->SetGraphicsRoot32BitConstants(0u, 4u, &draw_cmd->_primitive_draw_data, 0u);
                bool is_produced = vb == nullptr;
                const void *layout = params._params._vb_binder._layout;
                const u64 vb_view_version = vertex_bindings ? vertex_bindings->_revision : 0u;
                if (!is_produced && d3dcmd->IsVertexBufferActive(vb, layout, vb_view_version))
                {
                    // IA view identity does not imply resource state: a compute/RG pass may have used these streams as SRVs.
                    vb->RequireStateSnapshot(d3dcmd, EResourceState::kVertexAndConstantBuffer, *vertex_bindings);
                    ++d3dcmd->Statistics()._vb_bind_cache_hit_count;
#if AILU_ENABLE_FRAME_DEBUGGER
                    if (capture_writer)
                    {
                        Render::FrameDebugger::GeometryBindingCapture geo;
                        geo._vertex_buffer_bound = true;
                        geo._vertex_buffer_reasons = 0u;
                        geo._vertex_buffer_view_version = vb_view_version;
                        geo._input_layout_id = (u64)layout;
                        capture_writer->RecordGeometryBinding(geo);
                    }
#endif
                }
                else if (!is_produced)
                {
                    ++d3dcmd->Statistics()._vb_bind_cache_miss_count;
                    const void *previous_vb = d3dcmd->_active_vb;
                    const void *previous_vb_layout = d3dcmd->_active_vb_layout;
                    const u64 previous_vb_view_version = d3dcmd->_active_vb_view_version;
                    vb->BindSnapshot(d3dcmd, params, *vertex_bindings);
#if AILU_ENABLE_FRAME_DEBUGGER
                    if (capture_writer)
                    {
                        u32 vb_reasons = 0u;
                        if (previous_vb == nullptr)
                            vb_reasons |= (u32) Render::FrameDebugger::EGeometryBindingInvalidReason::kFirstBind;
                        else
                        {
                            if (previous_vb != vb)
                                vb_reasons |= (u32) Render::FrameDebugger::EGeometryBindingInvalidReason::kBufferChanged;
                            if (previous_vb_layout != layout)
                                vb_reasons |= (u32) Render::FrameDebugger::EGeometryBindingInvalidReason::kInputLayoutChanged;
                            if (previous_vb_view_version != vb_view_version)
                                vb_reasons |= (u32) Render::FrameDebugger::EGeometryBindingInvalidReason::kViewVersionChanged;
                        }
                        Render::FrameDebugger::GeometryBindingCapture geo;
                        geo._vertex_buffer_bound = true;
                        geo._vertex_buffer_reasons = vb_reasons;
                        geo._vertex_buffer_view_version = vb_view_version;
                        geo._input_layout_id = (u64) layout;
                        capture_writer->RecordGeometryBinding(geo);
                    }
#endif
                    d3dcmd->SetVertexBufferActive(vb, layout, vb_view_version);
                }
                const u64 ib_view_version = index_bindings ? index_bindings->_view_revision : 0u;
                const bool index_buffer_cached = is_indexed_draw && d3dcmd->IsIndexBufferActive(ib, ib_view_version);
                if (index_buffer_cached)
                    ib->RequireStateSnapshot(d3dcmd, EResourceState::kIndexBuffer, *index_bindings);
                if (is_indexed_draw && !index_buffer_cached)
                {
                    const void *previous_ib = d3dcmd->_active_ib;
                    const u64 previous_ib_view_version = d3dcmd->_active_ib_view_version;
                    ib->BindSnapshot(d3dcmd, params, *index_bindings);
#if AILU_ENABLE_FRAME_DEBUGGER
                    if (capture_writer)
                    {
                        u32 ib_reasons = 0u;
                        if (previous_ib == nullptr)
                            ib_reasons |= (u32) Render::FrameDebugger::EGeometryBindingInvalidReason::kFirstBind;
                        else
                        {
                            if (previous_ib != ib)
                                ib_reasons |= (u32) Render::FrameDebugger::EGeometryBindingInvalidReason::kBufferChanged;
                            if (previous_ib_view_version != ib_view_version)
                                ib_reasons |= (u32) Render::FrameDebugger::EGeometryBindingInvalidReason::kViewVersionChanged;
                        }
                        Render::FrameDebugger::GeometryBindingCapture geo;
                        geo._index_buffer_bound = true;
                        geo._index_buffer_reasons = ib_reasons;
                        geo._index_buffer_view_version = ib_view_version;
                        capture_writer->RecordGeometryBinding(geo);
                    }
#endif
                    d3dcmd->SetIndexBufferActive(ib, ib_view_version);
                }
                ++d3dcmd->Statistics()._draw_call;
                if (arg_buffer == nullptr)
                {
                    u32 vertex_count = is_produced ? 3u : captured_vertex_count * draw_cmd->_instance_count;//目前只有程序化矩形
                    vertex_count = draw_cmd->_vertex_count > 0 ? draw_cmd->_vertex_count : vertex_count;
                    u32 triangle_count = is_indexed_draw ? captured_index_count / 3
                                         : vb ? captured_vertex_count / 3
                                              : 0u;
                    triangle_count *= draw_cmd->_instance_count;
                    d3dcmd->Statistics()._triangle_num += triangle_count;
                    d3dcmd->Statistics()._vertex_num += vertex_count;
                }
                if (arg_buffer)
                {
                    auto *d3d_buf = AsD3DBuffer(arg_buffer);
                    const u32 stride = draw_cmd->_indirect_command_stride != 0u
                        ? draw_cmd->_indirect_command_stride
                        : (is_indexed_draw ? static_cast<u32>(sizeof(D3D12_DRAW_INDEXED_ARGUMENTS))
                                           : static_cast<u32>(sizeof(D3D12_DRAW_ARGUMENTS)));
                    const u32 max_command_count = std::max(1u, draw_cmd->_indirect_max_command_count);
                    const u64 argument_bytes = static_cast<u64>(stride) * max_command_count;
                    ValidateIndirectBuffer(d3d_buf, draw_cmd->_arg_offset, argument_bytes);
                    d3dcmd->EnsureBufferVersion(d3d_buf, draw_cmd->_argument_version);
                    ResourceAccessDesc access{EAccessType::kIndirectRead, EPipelineStage::kDrawIndirect};
                    access._buffer_range = {draw_cmd->_arg_offset, argument_bytes};
                    d3dcmd->RequireAccess(d3d_buf, access);
                    ID3D12Resource *count_native = nullptr;
                    UINT count_offset = 0u;
                    if (draw_cmd->_indirect_count_buffer.IsValid())
                    {
                        auto *count_buffer = AsD3DBuffer(GpuResourceRegistry::Get().Resolve(draw_cmd->_indirect_count_buffer));
                        ValidateIndirectBuffer(count_buffer, draw_cmd->_indirect_count_offset, sizeof(u32));
                        d3dcmd->EnsureBufferVersion(count_buffer, draw_cmd->_indirect_count_version);
                        ResourceAccessDesc count_access{EAccessType::kIndirectRead, EPipelineStage::kDrawIndirect};
                        count_access._buffer_range = {draw_cmd->_indirect_count_offset, sizeof(u32)};
                        d3dcmd->RequireAccess(count_buffer, count_access);
                        count_native = d3dcmd->ResolveBufferResource(count_buffer).Get();
                        count_offset = draw_cmd->_indirect_count_offset;
                    }
                    else if (!is_indexed_draw)
                    {
                        // Legacy DrawProceduralIndirect consumers rely on the buffer-owned counter resource.
                        count_native = d3d_buf->GetCounterBuffer();
                    }
                    dxcmd->ExecuteIndirect(is_indexed_draw ? _draw_indexed_cmd_sig.Get() : _draw_cmd_sig.Get(), max_command_count,
                                           d3dcmd->ResolveBufferResource(d3d_buf).Get(), draw_cmd->_arg_offset,
                                           count_native, count_offset);
                }
                else
                {
                    if (is_indexed_draw)
                    {
                        const u32 index_count = draw_cmd->_index_num == 0u ? captured_index_count : draw_cmd->_index_num;
                        dxcmd->DrawIndexedInstanced(index_count, draw_cmd->_instance_count, draw_cmd->_index_start, 0,
                                                   draw_cmd->_start_instance);
                    }
                    else
                        dxcmd->DrawInstanced(vb ? captured_vertex_count : draw_cmd->_vertex_count,
                                             draw_cmd->_instance_count, 0, 0);
                }
#if AILU_ENABLE_FRAME_DEBUGGER
                if (capture_writer)
                {
                    capture_writer->FinalizeLastDrawBindingRange();
                    capture_writer->SetEventResult(draw_event_id, Render::FrameDebugger::EFrameEventExecutionResult::kExecuted);
                    capture_writer->SetCurrentDrawEventId(Render::FrameDebugger::kInvalidFrameEventId);
                }
#endif
            }
#if AILU_ENABLE_FRAME_DEBUGGER
            else if (capture_writer)
            {
                auto mat_id = static_cast<Render::FrameDebugger::CaptureObjectId>(draw_cmd->_material_id);
                auto shader_id = capture_writer->RegisterObject(shader, Render::FrameDebugger::ECaptureObjectType::kShader, 0u);
                draw_event_id = capture_writer->RecordDrawEvent(draw_cap, mat_id, shader_id);
                capture_writer->SetEventResult(draw_event_id, Render::FrameDebugger::EFrameEventExecutionResult::kSkippedPsoNotReady);
            }
#endif
            cmd_buffer->RecordingContext().ClearResolvedBindResources();
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kCopyCounter)
        {
            auto cmd_cpc = static_cast<CommandCopyCounter *>(cmd);
            auto *src_d3d_buf = dynamic_cast<D3DGPUBuffer *>(GpuResourceRegistry::Get().Resolve(cmd_cpc->_src));
            auto *dst_d3d_buf = dynamic_cast<D3DGPUBuffer *>(GpuResourceRegistry::Get().Resolve(cmd_cpc->_dst));
            if (src_d3d_buf == nullptr || dst_d3d_buf == nullptr)
                return;
            if (!src_d3d_buf->CounterResource() || cmd_cpc->_dst_offset % sizeof(u32) != 0u ||
                !HasAnyFlags(dst_d3d_buf->GetResourceDesc()._usage, EBufferUsage::kCopyDestination) ||
                ValidateBufferRange(dst_d3d_buf->GetResourceDesc(), cmd_cpc->_dst_offset, sizeof(u32)) != nullptr)
                throw std::invalid_argument("Counter copy requires a counter resource and an aligned writable destination range");
            d3dcmd->RequireAccess(src_d3d_buf->CounterResource(), {EAccessType::kCopyRead, EPipelineStage::kCopy});
            d3dcmd->EnsureBufferVersion(dst_d3d_buf, cmd_cpc->_destination_version);
            dst_d3d_buf->RequireState(cmd_buffer, EResourceState::kCopyDest);
            dxcmd->CopyBufferRegion(d3dcmd->ResolveBufferResource(dst_d3d_buf).Get(), cmd_cpc->_dst_offset,
                                    src_d3d_buf->CounterResource().Get(), 0u, sizeof(u32));
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kDispatch)
        {
            auto cmd_disp = static_cast<CommandDispatch *>(cmd);
            auto *compute_shader = static_cast<ComputeShader *>(GpuResourceRegistry::Get().Resolve(cmd_disp->_cs));
            auto *dispatch_arg_buffer = static_cast<GPUBuffer *>(GpuResourceRegistry::Get().Resolve(cmd_disp->_arg_buffer));
#if AILU_ENABLE_FRAME_DEBUGGER
            auto *capture_writer = cmd_buffer->CaptureWriter();
            const auto record_dispatch = [&](Render::FrameDebugger::EFrameEventExecutionResult result)
            {
                Render::FrameDebugger::DispatchEventCapture disp_cap;
                if (compute_shader != nullptr)
                {
                    disp_cap._compute_shader_id = capture_writer->RegisterObject(compute_shader,
                                                                                 Render::FrameDebugger::ECaptureObjectType::kComputeShader,
                                                                                 capture_writer->InternString(compute_shader->Name()));
                    disp_cap._kernel_name = capture_writer->InternString(ComputeShaderKernelRegistry::Get().GetName(cmd_disp->_kernel));
                }
                disp_cap._group_num_x = cmd_disp->_group_num_x;
                disp_cap._group_num_y = cmd_disp->_group_num_y;
                disp_cap._group_num_z = cmd_disp->_group_num_z;
                disp_cap._is_indirect = dispatch_arg_buffer != nullptr;
                disp_cap._argument_offset = cmd_disp->_arg_offset;
                if (result == Render::FrameDebugger::EFrameEventExecutionResult::kExecuted)
                {
                    disp_cap._binding_range_begin = capture_writer->BindingDataIndex();
                    u16 binding_count = 0u;
                    for (u16 i = 0u; i < cmd_disp->_bindings._entry_count && i < 32u; ++i)
                    {
                        const auto &entry = cmd_disp->_bindings._entries[i];
                        auto *resource = GpuResourceRegistry::Get().Resolve(entry._resource);
                        if (resource == nullptr && entry._resource_type != EBindResDescType::kConstBufferRaw)
                            continue;
                        Render::FrameDebugger::PipelineBindingCapture binding_cap;
                        binding_cap._slot = entry._slot;
                        binding_cap._source = (u8)Render::FrameDebugger::EBindingSource::kShader;
                        if (entry._priority == PipelineResource::kPriorityGlobal)
                            binding_cap._source = (u8)Render::FrameDebugger::EBindingSource::kGlobal;
                        else if (entry._priority == PipelineResource::kPriorityCmd)
                            binding_cap._source = (u8)Render::FrameDebugger::EBindingSource::kCommand;
                        binding_cap._cache_result = (u8)Render::FrameDebugger::EBindingCacheResult::kBound;
                        binding_cap._shader_resource_type = (u32) entry._resource_type;
                        binding_cap._slot_name = capture_writer->InternString(compute_shader->SlotToName(cmd_disp->_kernel, entry._slot));
                        binding_cap._key._resource_id = resource == nullptr ? 0u : capture_writer->RegisterObject(resource, CaptureObjectTypeForResource(resource),
                                                                                       capture_writer->InternString(resource->Name()));
                        binding_cap._key._resource_type = (u32) entry._resource_type;
                        binding_cap._key._gpu_handle = entry._addi_info._gpu_handle;
                        binding_cap._key._native_resource = (u64) entry._addi_info._native_res_ptr;
                        binding_cap._key._view_index = entry._addi_info._view_index;
                        binding_cap._key._sub_resource = entry._addi_info._sub_res;
                        binding_cap._key._slot = entry._slot;
                        capture_writer->RecordBinding(binding_cap);
                        ++binding_count;
                    }
                    disp_cap._binding_count = binding_count;
                }
                u32 event_id = capture_writer->RecordDispatchEvent(disp_cap);
                capture_writer->SetEventResult(event_id, result);
            };
#endif
            if (compute_shader == nullptr || !compute_shader->IsKernelValid(cmd_disp->_kernel))
            {
                LOG_WARNING("D3DContext skipped invalid compute dispatch");
#if AILU_ENABLE_FRAME_DEBUGGER
                if (capture_writer)
                    record_dispatch(Render::FrameDebugger::EFrameEventExecutionResult::kSkippedInvalidDispatch);
#endif
                return;
            }
            bool is_indirect = dispatch_arg_buffer != nullptr;
            if (!cmd_disp->_bindings._is_ready)
            {
                LOG_WARNING("D3DContext skipped compute dispatch with unavailable snapshot: shader({}) kernel({})",
                            compute_shader->Name(), ComputeShaderKernelRegistry::Get().GetName(cmd_disp->_kernel));
#if AILU_ENABLE_FRAME_DEBUGGER
                if (capture_writer)
                    record_dispatch(Render::FrameDebugger::EFrameEventExecutionResult::kSkippedInvalidResource);
#endif
                return;
            }
            for (u16 i = 0u; i < cmd_disp->_bindings._entry_count; ++i)
            {
                const auto &binding = cmd_disp->_bindings._entries[i];
                if (binding._resource_type == EBindResDescType::kConstBufferRaw && binding._data_version._persistent_upload)
                {
                    if (!binding._data_version.IsValid())
                        throw std::logic_error("Standalone compute constants are missing their native upload page");
                    d3dcmd->RetainResource(binding._data_version._upload._native_page.As<ID3D12Resource>());
                }
                auto *buffer = AsD3DBuffer(GpuResourceRegistry::Get().Resolve(binding._resource));
                if (buffer != nullptr)
                    d3dcmd->EnsureBufferVersion(buffer, binding._data_version);
            }
            compute_shader->Bind(d3dcmd, cmd_disp->_kernel, cmd_disp->_bindings);
            if (is_indirect)
            {
                auto *d3d_buf = AsD3DBuffer(dispatch_arg_buffer);
                ValidateIndirectBuffer(d3d_buf, cmd_disp->_arg_offset, sizeof(D3D12_DISPATCH_ARGUMENTS));
                d3dcmd->EnsureBufferVersion(d3d_buf, cmd_disp->_argument_version);
                ResourceAccessDesc access{EAccessType::kIndirectRead, EPipelineStage::kDrawIndirect};
                access._buffer_range = {cmd_disp->_arg_offset, sizeof(D3D12_DISPATCH_ARGUMENTS)};
                d3dcmd->RequireAccess(d3d_buf, access);
                dxcmd->ExecuteIndirect(_dispatch_cmd_sig.Get(), 1u, d3dcmd->ResolveBufferResource(d3d_buf).Get(), cmd_disp->_arg_offset,
                                       d3d_buf->GetCounterBuffer(), 0u);
            }
            else
            {
                constexpr u64 kMaxDispatchThreadGroupCount = 4194303u;
                const u64 total_thread_group_count = static_cast<u64>(cmd_disp->_group_num_x) * cmd_disp->_group_num_y * cmd_disp->_group_num_z;
                if (total_thread_group_count > kMaxDispatchThreadGroupCount)
                {
                    LOG_WARNING("D3DContext skipped oversized dispatch shader({}) kernel({}) group({}, {}, {})", compute_shader->Name(),
                                ComputeShaderKernelRegistry::Get().GetName(cmd_disp->_kernel), cmd_disp->_group_num_x, cmd_disp->_group_num_y,
                                cmd_disp->_group_num_z);
#if AILU_ENABLE_FRAME_DEBUGGER
                    if (capture_writer)
                        record_dispatch(Render::FrameDebugger::EFrameEventExecutionResult::kSkippedInvalidDispatch);
#endif
                    return;
                }
                dxcmd->Dispatch(cmd_disp->_group_num_x, cmd_disp->_group_num_y, cmd_disp->_group_num_z);
            }
            ++d3dcmd->Statistics()._dispatch_call;
#if AILU_ENABLE_FRAME_DEBUGGER
            if (capture_writer)
                record_dispatch(Render::FrameDebugger::EFrameEventExecutionResult::kExecuted);
#endif
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kCommandProfiler)
        {
            auto cmd_profiler = static_cast<CommandProfiler *>(cmd);

            // #if defined(TRACY_ENABLE)
            //             static std::stack<std::unique_ptr<tracy::D3D12ZoneScope>> s_tracy_gpu_zone_stack{};
            //             const bool tracy_active = _tracy_d3d12_ctx != nullptr;
            // #endif

            if (cmd_profiler->_is_start)
            {
                if (g_engine_config._enable_pix || g_engine_config._enable_dred_breadcrumbs)
                    PIXBeginEvent(dxcmd, 0u, cmd_profiler->_name.c_str());
#if AILU_ENABLE_ENGINE_PROFILER
                cmd_profiler->_gpu_index = Profiler::Get().StartGpuProfile(cmd_buffer, cmd_profiler->_name);
                Profiler::Get().AddGPUProfilerHierarchy(true, (u32) cmd_profiler->_gpu_index);
                cmd_profiler->_cpu_index = Profiler::Get().StartCPUProfile(cmd_profiler->_name + "_Submit");
                Profiler::Get().AddCPUProfilerHierarchy(true, (u32) cmd_profiler->_cpu_index);
                d3dcmd->PushProfiler(cmd_profiler);
#endif

                // #if defined(TRACY_ENABLE)
                //                 if (tracy_active)
                //                 {
                //                     // Dynamic-name GPU zone bound to the currently recording command list.
                //                     // This zone spans from BeginProfiler() to EndProfiler() in the command stream.
                //                     const char* file = __FILE__;
                //                     const char* function = __FUNCTION__;
                //                     auto zone = std::make_unique<tracy::D3D12ZoneScope>(
                //                         _tracy_d3d12_ctx,
                //                         (uint32_t)__LINE__,
                //                         file, std::strlen(file),
                //                         function, std::strlen(function),
                //                         cmd_profiler->_name.c_str(), cmd_profiler->_name.size(),
                //                         dxcmd,
                //                         true);
                //                     s_tracy_gpu_zone_stack.push(std::move(zone));
                //                 }
                // #endif
            }
            else
            {
#if AILU_ENABLE_ENGINE_PROFILER
                CommandProfiler *begin_profiler = d3dcmd->TopProfiler();
                AL_ASSERT(begin_profiler != nullptr);
                Profiler::Get().EndGpuProfile(cmd_buffer, begin_profiler->_gpu_index);
                Profiler::Get().AddGPUProfilerHierarchy(false, (u32) begin_profiler->_gpu_index);
                Profiler::Get().EndCPUProfile(begin_profiler->_cpu_index);
                Profiler::Get().AddCPUProfilerHierarchy(false, (u32) begin_profiler->_cpu_index);
                d3dcmd->PopProfiler();
#endif
                if (g_engine_config._enable_pix || g_engine_config._enable_dred_breadcrumbs)
                    PIXEndEvent(dxcmd);

                // #if defined(TRACY_ENABLE)
                //                 if (tracy_active && !s_tracy_gpu_zone_stack.empty())
                //                 {
                //                     // Destroying the scope writes end timestamp and resolves query data.
                //                     s_tracy_gpu_zone_stack.pop();
                //                 }
                // #endif
            }
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kReadBack)
        {
            auto cmd_rb = static_cast<CommandReadBack *>(cmd);
            auto *readback_resource = GpuResourceRegistry::Get().Resolve(cmd_rb->_res);
            if (readback_resource == nullptr)
            {
                LOG_WARNING("D3DContext::ProcessGpuCommand: Readback resource is nullptr!");
                return;
            }
            const u32 size = cmd_rb->_is_counter_value ? sizeof(u32) : cmd_rb->_size;
            auto *d3dbuffer = dynamic_cast<D3DGPUBuffer *>(readback_resource);
            if (d3dbuffer == nullptr || !cmd_rb->_callback)
                throw std::invalid_argument("Buffer readback command requires a valid buffer, callback and byte range");
            if (!cmd_rb->_is_counter_value) ValidateBufferReadbackSource(readback_resource, size);
            if (cmd_rb->_is_counter_value)
                d3dcmd->RequireAccess(d3dbuffer->CounterResource(), {EAccessType::kCopyRead, EPipelineStage::kCopy});
            else
            {
                d3dcmd->EnsureBufferVersion(d3dbuffer, cmd_rb->_buffer_version);
                readback_resource->RequireState(cmd_buffer, EResourceState::kCopySource);
            }
            const auto &copy_src = cmd_rb->_is_counter_value ? d3dbuffer->CounterResource() : d3dcmd->ResolveBufferResource(d3dbuffer);
            ValidateBufferReadback(copy_src.Get(), size);
            auto copy_dst = _readback_pool->Acquire(size, _frame_count);
            dxcmd->CopyBufferRegion(copy_dst.Get(), 0u, copy_src.Get(), 0u, size);
            ReadbackCallback callback = std::move(cmd_rb->_callback);
            QueueBufferReadback(d3dcmd, _p_cmd_buffer_fence, copy_dst, copy_src._resource, size,
                                [callback = std::move(callback), size](u8 *mapped) { callback(mapped, size); });
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kReadBackTexture)
        {
            auto texture_cmd = static_cast<CommandReadBackTexture *>(cmd);
            auto *readback_resource = GpuResourceRegistry::Get().Resolve(texture_cmd->_res);
            auto *texture = dynamic_cast<Texture *>(readback_resource);
            ID3D12Resource *source_resource = readback_resource != nullptr ?
                readback_resource->NativeResource().As<ID3D12Resource>() : nullptr;
            if (texture == nullptr || source_resource == nullptr)
            {
                ImageCaptureService::FailReadback(texture_cmd->_session_id, texture_cmd->_readback_id,
                                                  "invalid texture readback resource");
                return;
            }

            const D3D12_RESOURCE_DESC source_desc = source_resource->GetDesc();
            if (source_desc.SampleDesc.Count > 1u)
            {
                ImageCaptureService::FailReadback(texture_cmd->_session_id, texture_cmd->_readback_id,
                                                  "unsupported MSAA texture capture");
                return;
            }
            if (source_desc.Format == DXGI_FORMAT_D24_UNORM_S8_UINT ||
                source_desc.Format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT)
            {
                ImageCaptureService::FailReadback(texture_cmd->_session_id, texture_cmd->_readback_id,
                                                  "unsupported depth-stencil texture capture");
                return;
            }
            if (source_desc.MipLevels == 0u || source_desc.Width == 0u || source_desc.Height == 0u)
            {
                ImageCaptureService::FailReadback(texture_cmd->_session_id, texture_cmd->_readback_id,
                                                  "invalid texture descriptor");
                return;
            }

            const bool is_3d = source_desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D;
            const u32 mip_levels = source_desc.MipLevels;
            const u32 physical_slice_count = is_3d ? 1u : source_desc.DepthOrArraySize;
            Vector<TextureReadbackSubresource> subresources;
            if (texture_cmd->_all_sub_resources)
            {
                subresources.reserve(static_cast<size_t>(mip_levels) * physical_slice_count);
                for (u32 array_slice = 0u; array_slice < physical_slice_count; ++array_slice)
                {
                    for (u32 mip_level = 0u; mip_level < mip_levels; ++mip_level)
                    {
                        subresources.push_back({mip_level, array_slice,
                                                is_3d ? mip_level : array_slice * mip_levels + mip_level});
                    }
                }
            }
            else
            {
                const u32 mip_count = std::max<u32>(1u, texture_cmd->_mip_count);
                const u32 array_slice_count = is_3d ? 1u : std::max<u32>(1u, texture_cmd->_array_slice_count);
                if (texture_cmd->_mip_level >= mip_levels || texture_cmd->_mip_level + mip_count > mip_levels ||
                    texture_cmd->_array_slice >= physical_slice_count ||
                    texture_cmd->_array_slice + array_slice_count > physical_slice_count)
                {
                    ImageCaptureService::FailReadback(texture_cmd->_session_id, texture_cmd->_readback_id,
                                                      "invalid subresource range");
                    return;
                }
                subresources.reserve(static_cast<size_t>(mip_count) * array_slice_count);
                for (u32 array_slice = 0u; array_slice < array_slice_count; ++array_slice)
                {
                    for (u32 mip_offset = 0u; mip_offset < mip_count; ++mip_offset)
                    {
                        const u32 mip_level = texture_cmd->_mip_level + mip_offset;
                        const u32 physical_slice = texture_cmd->_array_slice + array_slice;
                        subresources.push_back({mip_level, physical_slice,
                                                is_3d ? mip_level : physical_slice * mip_levels + mip_level});
                    }
                }
            }
            if (subresources.empty())
            {
                ImageCaptureService::FailReadback(texture_cmd->_session_id, texture_cmd->_readback_id,
                                                  "empty texture subresource range");
                return;
            }

            struct TextureReadbackLayout
            {
                TextureReadbackSubresource _subresource;
                D3D12_PLACED_SUBRESOURCE_FOOTPRINT _footprint{};
                u64 _row_size = 0u;
                u32 _row_count = 0u;
            };
            Vector<TextureReadbackLayout> layouts;
            layouts.reserve(subresources.size());
            u64 total_bytes = 0u;
            for (const auto &subresource: subresources)
            {
                TextureReadbackLayout &layout = layouts.emplace_back();
                layout._subresource = subresource;
                UINT64 required_size = 0u;
                // Required size is relative to this query's placement base. Pack independent subresources explicitly.
                m_device->GetCopyableFootprints(&source_desc, subresource._subresource, 1u, 0u,
                                                &layout._footprint, &layout._row_count, &layout._row_size,
                                                &required_size);
                if (required_size == 0u || required_size == std::numeric_limits<u64>::max() || layout._row_size == 0u ||
                    layout._row_size > std::numeric_limits<u32>::max() ||
                    layout._footprint.Footprint.RowPitch > std::numeric_limits<u32>::max() ||
                    total_bytes > std::numeric_limits<u64>::max() - (D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1u))
                {
                    ImageCaptureService::FailReadback(texture_cmd->_session_id, texture_cmd->_readback_id,
                                                      "GetCopyableFootprints failed");
                    return;
                }
                const u64 aligned_offset = (total_bytes + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1u) &
                    ~static_cast<u64>(D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1u);
                if (required_size > std::numeric_limits<u64>::max() - aligned_offset)
                {
                    ImageCaptureService::FailReadback(texture_cmd->_session_id, texture_cmd->_readback_id,
                                                      "texture readback size overflow");
                    return;
                }
                layout._footprint.Offset = aligned_offset;
                total_bytes = aligned_offset + required_size;
            }
            if (!ImageCaptureService::PrepareReadback(texture_cmd->_session_id, texture_cmd->_readback_id, total_bytes))
                return;

            const auto source_handle = readback_resource->Handle();
            LOG_INFO("[ImageCapture] Readback source session={} id={} texture={} name={} native={} handle=({}, {}) "
                     "size={}x{} format={} subresources={} bytes={} restore_state={}",
                     texture_cmd->_session_id, texture_cmd->_readback_id, static_cast<void *>(readback_resource),
                     texture->Name(), static_cast<void *>(source_resource), source_handle._index,
                     source_handle._generation, source_desc.Width, source_desc.Height,
                     static_cast<u32>(source_desc.Format), layouts.size(), total_bytes,
                     static_cast<u32>(texture_cmd->_has_explicit_restore_state ? texture_cmd->_restore_state
                                                                               : EResourceState::kCommon));

            CD3DX12_HEAP_PROPERTIES heap_properties(D3D12_HEAP_TYPE_READBACK);
            const auto readback_desc = CD3DX12_RESOURCE_DESC::Buffer(total_bytes);
            ComPtr<ID3D12Resource> readback_buffer;
            const HRESULT allocation_result = m_device->CreateCommittedResource(
                &heap_properties, D3D12_HEAP_FLAG_NONE, &readback_desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(readback_buffer.GetAddressOf()));
            if (FAILED(allocation_result))
            {
                ImageCaptureService::FailReadback(texture_cmd->_session_id, texture_cmd->_readback_id,
                                                  "readback allocation failed");
                return;
            }

            for (const auto &layout: layouts)
            {
                readback_resource->RequireState(d3dcmd, EResourceState::kCopySource, layout._subresource._subresource);
                const CD3DX12_TEXTURE_COPY_LOCATION copy_destination(readback_buffer.Get(), layout._footprint);
                const CD3DX12_TEXTURE_COPY_LOCATION copy_source(source_resource, layout._subresource._subresource);
                dxcmd->CopyTextureRegion(&copy_destination, 0u, 0u, 0u, &copy_source, nullptr);
            }
            const EResourceState restore_state = texture_cmd->_has_explicit_restore_state ?
                texture_cmd->_restore_state : EResourceState::kCommon;
            for (const auto &layout: layouts)
                readback_resource->RequireState(d3dcmd, restore_state, layout._subresource._subresource);

            const auto fence = _p_cmd_buffer_fence;
            const auto source_signature = ImageCaptureSourceSignature{
                texture->PixelFormat(),
                texture->Dimension(),
                static_cast<u32>(source_desc.Width),
                static_cast<u32>(source_desc.Height),
                is_3d ? static_cast<u32>(source_desc.DepthOrArraySize) : 1u,
                mip_levels,
                texture->Dimension() == Render::ETextureDimension::kCube ||
                        texture->Dimension() == Render::ETextureDimension::kCubeArray ?
                    std::max<u32>(1u, physical_slice_count / 6u) : physical_slice_count};
            const u32 captured_mip_count = texture_cmd->_all_sub_resources ?
                mip_levels : std::max<u32>(1u, texture_cmd->_mip_count);
            const u32 captured_array_size = is_3d ? 1u :
                (texture->Dimension() == Render::ETextureDimension::kCube ||
                 texture->Dimension() == Render::ETextureDimension::kCubeArray ?
                     std::max<u32>(1u, static_cast<u32>(layouts.size()) / captured_mip_count / 6u) :
                     (texture_cmd->_all_sub_resources ? physical_slice_count :
                      std::max<u32>(1u, texture_cmd->_array_slice_count)));
            const auto callback = std::move(texture_cmd->_callback);
            d3dcmd->AddPostSubmitCallback(
                [fence, readback_buffer, layouts = std::move(layouts), total_bytes, source_signature,
                 captured_mip_count, captured_array_size, callback = std::move(callback),
                 session_id = texture_cmd->_session_id, readback_id = texture_cmd->_readback_id,
                 capture_index = texture_cmd->_capture_index,
                 engine_frame_index = texture_cmd->_engine_frame_index](u64 fence_value) mutable
                {
                    JobSystem::Get().Dispatch(
                        [fence, readback_buffer, layouts = std::move(layouts), total_bytes, source_signature,
                         captured_mip_count, captured_array_size, callback = std::move(callback), session_id,
                         readback_id, capture_index, engine_frame_index, fence_value]() mutable
                        {
                            while (fence->GetCompletedValue() < fence_value)
                                std::this_thread::yield();
                            ImageCaptureReadbackData data;
                            data._session_id = session_id;
                            data._readback_id = readback_id;
                            data._capture_index = capture_index;
                            data._engine_frame_index = engine_frame_index;
                            data._source = source_signature;
                            data._captured_mip_count = captured_mip_count;
                            data._captured_array_size = captured_array_size;
                            data._data.resize(static_cast<size_t>(total_bytes));
                            D3D12_RANGE range{0u, total_bytes};
                            u8 *mapped_data = nullptr;
                            const HRESULT map_result = readback_buffer->Map(0u, &range,
                                                                              reinterpret_cast<void **>(&mapped_data));
                            if (FAILED(map_result) || mapped_data == nullptr)
                            {
                                data._success = false;
                                data._error = "readback map failed";
                            }
                            else
                            {
                                memcpy(data._data.data(), mapped_data, static_cast<size_t>(total_bytes));
                                LOG_INFO("[ImageCapture] Readback mapped session={} id={} frame={} bytes={}",
                                         session_id, readback_id, engine_frame_index, data._data.size());
                                D3D12_RANGE empty_range{0u, 0u};
                                readback_buffer->Unmap(0u, &empty_range);
                                data._sub_resources.reserve(layouts.size());
                                for (const auto &layout: layouts)
                                {
                                    const auto &footprint = layout._footprint.Footprint;
                                    if (footprint.RowPitch > std::numeric_limits<u32>::max() ||
                                        static_cast<u64>(footprint.RowPitch) * layout._row_count >
                                            std::numeric_limits<u32>::max())
                                    {
                                        data._success = false;
                                        data._error = "readback footprint is too large";
                                        break;
                                    }
                                    data._sub_resources.push_back({
                                        layout._footprint.Offset,
                                        layout._row_size,
                                        footprint.RowPitch,
                                        layout._row_count,
                                        footprint.RowPitch * layout._row_count,
                                        // Copy footprints may round BC dimensions up to a whole block. Preserve the logical mip extent for consumers/picking.
                                        std::max(1u, source_signature._width >> layout._subresource._mip_level),
                                        std::max(1u, source_signature._height >> layout._subresource._mip_level),
                                        footprint.Depth,
                                        layout._subresource._mip_level,
                                        layout._subresource._array_slice});
                                }
                            }
                            if (callback)
                                callback(std::move(data));
                        });
                });
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kPresent)
        {
            const auto completion = static_cast<CommandPresent *>(cmd)->_frame_completion;
            if (completion)
            {
                d3dcmd->AddPostSubmitCallback([completion](u64 fence)
                {
                    completion->PublishSubmittedFence(fence);
                });
            }
            const auto releases = static_cast<CommandPresent *>(cmd)->_resource_releases;
            if (releases)
            {
                d3dcmd->AddPostSubmitCallback([releases](u64 fence)
                {
                    releases->Retire(fence);
                });
            }
            PresentImpl(d3dcmd, static_cast<CommandPresent *>(cmd)->_imgui_payload);
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kEndFrame)
        {
            const auto completion = static_cast<CommandEndFrame *>(cmd)->_frame_completion;
            if (completion)
            {
                d3dcmd->AddPostSubmitCallback([completion](u64 fence)
                {
                    completion->PublishSubmittedFence(fence);
                });
            }
            const auto releases = static_cast<CommandEndFrame *>(cmd)->_resource_releases;
            if (releases)
            {
                d3dcmd->AddPostSubmitCallback([releases](u64 fence)
                {
                    releases->Retire(fence);
                });
            }
            EndFrameImpl(d3dcmd);
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kDestroyGpuResource)
        {
            // A direct retirement packet cannot prove that a later queued group does not retain this generation.
            // Normal resource ownership releases retire through PendingResourceReleases at an actual terminal fence.
            throw std::logic_error("Explicit GPU destruction requires a drained owner transaction");
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kBuildAS)
        {
            auto cmd_bas = static_cast<CommandBuildAS *>(cmd);
            if (cmd_bas->_is_blas)
            {
                auto blas = static_cast<D3DRayTracingGeometry *>(GpuResourceRegistry::Get().Resolve(cmd_bas->_dst));
                if (blas == nullptr)
                    return;
                AL_ASSERT_MSG(!cmd_bas->_is_update || blas->IsDynamic(), "Only dynamic BLAS can be updated");
                if (cmd_bas->_is_update)
                {
                    AL_ASSERT_MSG(blas->_inputs.Flags &
                                      D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE,
                                  "Dynamic BLAS was not created with ALLOW_UPDATE");
                }

                auto scratch_res = blas->_scratch_resource.Get();
                auto blas_res = blas->_blas_resource.Get();
                AL_ASSERT(scratch_res != nullptr && blas_res != nullptr);
                auto selected_geometry_descs = blas->_geometry_descs;
                if (cmd_bas->_vertex_owner != nullptr && cmd_bas->_vertex_bindings != nullptr)
                {
                    const auto &bindings = *cmd_bas->_vertex_bindings;
                    if (bindings._streams.empty())
                        throw std::invalid_argument("BLAS build requires a captured position stream");
                    for (const auto &geometry : selected_geometry_descs)
                    {
                        if (geometry.Triangles.VertexCount > bindings._vertex_count ||
                            geometry.Triangles.VertexBuffer.StrideInBytes != bindings._streams[0]._stride ||
                            static_cast<u64>(geometry.Triangles.VertexCount) * bindings._streams[0]._stride > bindings._streams[0]._size)
                            throw std::invalid_argument("BLAS position topology changed; recreate the geometry before building");
                    }
                    cmd_bas->_vertex_owner->RequireStateSnapshot(cmd_buffer, EResourceState::kNonPixelShaderResource, bindings);
                    if (auto *position_buffer = bindings._streams.empty() ? nullptr : bindings._streams[0]._gpu_buffer.get();
                        auto *d3d_position_buffer = dynamic_cast<D3DGPUBuffer *>(position_buffer))
                    {
                        d3dcmd->EnsureBufferVersion(d3d_position_buffer, bindings._streams[0]._data_version);
                        d3dcmd->RequireAccess(d3dcmd->ResolveBufferResource(d3d_position_buffer),
                            {EAccessType::kAccelerationStructureBuildRead, EPipelineStage::kAccelerationStructureBuild});
                        const auto selected_address = d3dcmd->ResolveBufferResource(d3d_position_buffer)->GetGPUVirtualAddress();
                        for (auto &geometry : selected_geometry_descs)
                            geometry.Triangles.VertexBuffer.StartAddress = selected_address;
                    }
                    else
                    {
                        auto *native = bindings._native_bindings->NativeResource(0u).As<ID3D12Resource>();
                        if (native == nullptr)
                            throw std::logic_error("BLAS vertex snapshot has no native resource");
                        for (auto &geometry : selected_geometry_descs)
                            geometry.Triangles.VertexBuffer.StartAddress = native->GetGPUVirtualAddress();
                    }
                }
                for (u32 index = 0u; index < cmd_bas->_index_owners.size(); ++index)
                {
                    if (cmd_bas->_index_owners[index] == nullptr || cmd_bas->_index_bindings[index] == nullptr)
                        continue;
                    const auto &bindings = *cmd_bas->_index_bindings[index];
                    cmd_bas->_index_owners[index]->RequireStateSnapshot(cmd_buffer, EResourceState::kNonPixelShaderResource, bindings);
                    auto *native = bindings._native_bindings->NativeResource().As<ID3D12Resource>();
                    if (native == nullptr || index >= selected_geometry_descs.size())
                        throw std::logic_error("BLAS index snapshot does not match its geometry");
                    if (selected_geometry_descs[index].Triangles.IndexCount != bindings._index_count)
                        throw std::invalid_argument("BLAS index topology changed; recreate the geometry before building");
                    selected_geometry_descs[index].Triangles.IndexBuffer = native->GetGPUVirtualAddress();
                }
                d3dcmd->RequireAccess(blas->_scratch_resource, {EAccessType::kStorageWrite, EPipelineStage::kAccelerationStructureBuild});
                d3dcmd->RequireAccess(blas->_blas_resource, {EAccessType::kAccelerationStructureWrite, EPipelineStage::kAccelerationStructureBuild});
                D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bottomLevelBuildDesc = {};
                bottomLevelBuildDesc.Inputs = blas->_inputs;
                if (!selected_geometry_descs.empty()) bottomLevelBuildDesc.Inputs.pGeometryDescs = selected_geometry_descs.data();
                bottomLevelBuildDesc.ScratchAccelerationStructureData = scratch_res->GetGPUVirtualAddress();
                bottomLevelBuildDesc.DestAccelerationStructureData = blas_res->GetGPUVirtualAddress();
                if (cmd_bas->_is_update)
                {
                    bottomLevelBuildDesc.Inputs.Flags |=
                        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
                    bottomLevelBuildDesc.SourceAccelerationStructureData = blas_res->GetGPUVirtualAddress();
                }
                auto dxcmd = d3dcmd->NativeCmdList();
                dxcmd->BuildRaytracingAccelerationStructure(&bottomLevelBuildDesc, 0, nullptr);
                d3dcmd->UavBarrier(blas->_blas_resource);
            }
            else
            {
                const auto snapshot = std::dynamic_pointer_cast<const D3DRayTracingSceneBuildSnapshot>(cmd_bas->_tlas._build_snapshot);
                if (!snapshot)
                    throw std::logic_error("TLAS build packet is missing its immutable native snapshot");
                d3dcmd->RequireAccess(snapshot->_scratch_resource, {EAccessType::kStorageWrite, EPipelineStage::kAccelerationStructureBuild});
                d3dcmd->RequireAccess(snapshot->_tlas_resource, {EAccessType::kAccelerationStructureWrite, EPipelineStage::kAccelerationStructureBuild});
                d3dcmd->RetainResource(snapshot->_instance_descs_resource.Get());
                for (const auto &geometry : snapshot->_blas_resources)
                    d3dcmd->RetainResource(geometry.Get());
                const auto build_desc = snapshot->_build_desc;
                d3dcmd->NativeCmdList()->BuildRaytracingAccelerationStructure(&build_desc, 0, nullptr);
                d3dcmd->UavBarrier(snapshot->_tlas_resource);
            }
        }
        else if (cmd->GetCmdType() == EGpuCommandType::kDispatchRays)
        {
            auto cmd_dr = static_cast<CommandDispatchRays *>(cmd);
            if (cmd_dr->_scene != cmd_dr->_bindings._scene)
                throw std::logic_error("DXR scene and binding snapshots belong to different dispatches");
            auto *shader = static_cast<RayTracingShader *>(GpuResourceRegistry::Get().Resolve(cmd_dr->_shader));
            auto *scene = static_cast<RayTracingScene *>(GpuResourceRegistry::Get().Resolve(cmd_dr->_scene));
            if (shader == nullptr)
                return;
            shader->DispatchRays(d3dcmd, cmd_dr->_w, cmd_dr->_h, cmd_dr->_depth, cmd_dr->_bindings);
        }
        else
        {
        };
    }
    void D3DContext::SubmitGpuCommandSync(GfxCommand *cmd)
    {
        auto pause = PauseSubmission(14u);
        SyncGpuResourcesForImmediateRecording();
        GpuResourceRegistry::ReadScope readers(GpuResourceRegistry::Get());
        auto rhi_cmd = RHICommandBufferPool::Get("SyncTask");
        ImmediateRecordingGuard recording_guard{rhi_cmd};
        ProcessGpuCommand(cmd, rhi_cmd.get());
        ExecuteRHICommandBuffer(rhi_cmd.get());
    }
#pragma endregion
}// namespace Ailu::RHI::DX12
