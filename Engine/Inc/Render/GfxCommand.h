#ifndef __GPU_COMMAND__H_
#define __GPU_COMMAND__H_

#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Container.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Array.h"
#include "CoreType.h"
#include "RHI/Types/CommandTypes.h"
#include "GpuResource.h"
#include "ImageCapture/ImageCaptureTypes.h"
#include "MaterialDrawState.h"
#include "RenderConstants.h"
#include "RenderFrameCompletion.h"
#include "Render/ShaderInterop.h"
#include <atomic>
#include <span>
#include <cstddef>
#include <functional>
#include <mutex>
#include <new>
#include "Framework/Common/Allocator.hpp"
#include <type_traits>
#include <vector>

namespace Ailu::Render
{
    class RenderTexture;
    class RHICommandBuffer;
    class VertexBuffer;
    class IndexBuffer;
    struct VertexBufferBindingSnapshot;
    struct IndexBufferBindingSnapshot;
    class GraphicsPipelineStateObject;
    class ComputeShader;
    class Material;
    class ConstantBuffer;
    class GPUBuffer;
    struct RayTracingGeometryDesc;
    class RayTracingScene;
    struct RayTracingSceneBuildSnapshot;
    class RayTracingShader;
    enum class EGpuCommandType : u8
    {
        kSetTarget,
        kClearTarget,
        kDraw,
        kDispatch,
        kResourceUpload,
        kRequireResourceState,
        kUavBarrier,
        kAllocConstBuffer,
        kCommandProfiler,
        kCopyCounter,
        kReadBack,
        kReadBackTexture,
        kPresent,
        kEndFrame,
        kScissorRect,
        kBuildAS,
        kDispatchRays,
        kDestroyGpuResource,
        kCustom,
        kCount
    };

    AILU_API const char *GfxCommandTypeName(EGpuCommandType type);


    struct GfxCommand
    {
        explicit constexpr GfxCommand(EGpuCommandType type) : _type(type) {}
        EGpuCommandType GetCmdType() const { return _type; }
        const char *GetName() const { return GfxCommandTypeName(_type); }

        EGpuCommandType _type;
    };

    template<EGpuCommandType Type>
    struct TypedGfxCommand : public GfxCommand
    {
        TypedGfxCommand() : GfxCommand(Type) {}
        static constexpr EGpuCommandType GetStaticType() { return Type; }
    };

    struct CommandSetTarget : public TypedGfxCommand<EGpuCommandType::kSetTarget>
    {
        Array<GpuResourceHandle, RenderConstants::kMaxMRTNum> _color_target;
        GpuResourceHandle _depth_target;
        u16 _color_target_num;
        Array<u16, RenderConstants::kMaxMRTNum> _color_indices;
        Array<Rect, RenderConstants::kMaxMRTNum> _viewports;
        u16 _depth_index;
        bool _read_only_depth_stencil = false;
        bool _is_scissor_rect;
    };
    enum EClearFlag
    {
        kColor = 1 << 0,
        kDepth = 1 << 1,
        kStencil = 1 << 2,
        kAll = kColor | kDepth | kStencil
    };
    struct CommandClearTarget : public TypedGfxCommand<EGpuCommandType::kClearTarget>
    {
        EClearFlag _flag;
        u16 _color_target_num;
        Array<Color, RenderConstants::kMaxMRTNum> _colors;
        f32 _depth;
        u8 _stencil;
    };
    struct CommandDraw : public TypedGfxCommand<EGpuCommandType::kDraw>
    {
        MaterialDrawState _material_draw_state;
        BufferHandle _vb;
        BufferHandle _ib;
        Ref<const VertexBufferBindingSnapshot> _vertex_bindings;
        Ref<const IndexBufferBindingSnapshot> _index_bindings;
        Ref<GPUBuffer> _argument_owner;
        Ref<GpuResource> _argument_upload_owner;
        BufferDataVersion _argument_version;
        ObjectId _material_id = kInvalidObjectId;
        u16 _pass_index;
        u32 _variant_override_hash = UINT32_MAX;
        BufferHandle _per_obj_cb;
        CBufferPrimitiveDrawData _primitive_draw_data{};
        bool _is_scene_primitive_draw = false;
        u32 _instance_count;
        u32 _start_instance;
        u16 _sub_mesh;
        u32 _vertex_count;
        u32 _index_start;
        u32 _index_num;
        BufferHandle _arg_buffer;
        u32 _arg_offset;
        // Indirect draw execution: stride is zero for legacy procedural indirect (derived from draw kind).
        u32 _indirect_max_command_count = 1u;
        u32 _indirect_command_stride = 0u;
        BufferHandle _indirect_count_buffer{};
        u32 _indirect_count_offset = 0u;
        Ref<GPUBuffer> _indirect_count_owner;
        BufferDataVersion _indirect_count_version;
        Ref<GpuResource> _indirect_count_upload_owner;
    };
    struct CommandDispatch : public TypedGfxCommand<EGpuCommandType::kDispatch>
    {
        ShaderHandle _cs;
        ComputeShaderKernelId _kernel;
        ComputeDispatchSnapshot _bindings;
        u16 _group_num_x;
        u16 _group_num_y;
        u16 _group_num_z;
        BufferHandle _arg_buffer;
        u16 _arg_offset;
        Ref<GPUBuffer> _argument_owner;
        BufferDataVersion _argument_version;
        Ref<GpuResource> _argument_upload_owner;
    };
    struct CommandGpuResourceUpload : public TypedGfxCommand<EGpuCommandType::kResourceUpload>
    {
        GpuResourceHandle _res;
        UploadParams *_params = nullptr; // Packet owns params until its concrete destructor runs.
        u64 _creation_revision = 0u;
        ~CommandGpuResourceUpload()
        {
            AL_DELETE(_params);
        }
    };
    struct CommandRequireResourceState : public TypedGfxCommand<EGpuCommandType::kRequireResourceState>
    {
        GpuResourceHandle _res;
        EResourceState _state;
        u32 _sub_res;
        RHI::ResourceAccessDesc _access;
        bool _uses_access = false;
        BufferDataVersion _buffer_version;
        Ref<GpuResource> _upload_owner;
        CommandRequireResourceState() : _res{}, _state(EResourceState::kCommon), _sub_res(kTotalSubRes) {}
        CommandRequireResourceState(GpuResource *res, EResourceState state, u32 sub_res = kTotalSubRes)
            : _res(res != nullptr ? res->Handle() : GpuResourceHandle{}), _state(state), _sub_res(sub_res)
        {
            if (res != nullptr)
            {
                if (const auto *version = res->CurrentBufferDataVersion())
                {
                    _buffer_version = *version;
                    _upload_owner = version->PinUploadOwner();
                }
            }
        }
    };
    struct CommandUavBarrier : public TypedGfxCommand<EGpuCommandType::kUavBarrier>
    {
        GpuResourceHandle _res;
        CommandUavBarrier() : _res{} {}
        explicit CommandUavBarrier(GpuResource *res) : _res(res != nullptr ? res->Handle() : GpuResourceHandle{}) {}
    };

    struct CommandBuildAS : public TypedGfxCommand<EGpuCommandType::kBuildAS>
    {
        bool _is_update;
        bool _is_blas;
        // 通用
        GpuResourceHandle _dst;      // 目标AS
        GpuResourceHandle _src;      // update用（BLAS/TLAS都可能用到）

        u64 _scratch_size;
        Ref<const VertexBufferBindingSnapshot> _vertex_bindings;
        Ref<VertexBuffer> _vertex_owner;
        Vector<Ref<const IndexBufferBindingSnapshot>> _index_bindings;
        Vector<Ref<IndexBuffer>> _index_owners;

        // ===== BLAS =====
        // ===== TLAS =====
        struct
        {
            Ref<const RayTracingSceneBuildSnapshot> _build_snapshot;
        } _tlas;

    };

    struct CommandCustom : public TypedGfxCommand<EGpuCommandType::kCustom>
    {
        std::function<void(RHICommandBuffer *)> _func;
    };
    struct CommandAllocConstBuffer : public TypedGfxCommand<EGpuCommandType::kAllocConstBuffer>
    {
        char _name[64];
        u64 _gpu_handle;
        u32 _size;
        i16 _kernel;
    };
    //同时也会创建一个cpu profile
    struct CommandProfiler : public TypedGfxCommand<EGpuCommandType::kCommandProfiler>
    {
        String _name;
        bool _is_start;
        u32 _cpu_index;//用于索引具体的profiler，处理begin事件时赋值，遇到end事件时，找最近的begin事件
        u32 _gpu_index;//用于索引具体的profiler，处理begin事件时赋值，遇到end事件时，找最近的begin事件
    };

    struct CommandCopyCounter : public TypedGfxCommand<EGpuCommandType::kCopyCounter>
    {
        BufferDataVersion _destination_version;
        Ref<GpuResource> _upload_owner;
        BufferHandle _src;
        BufferHandle _dst;
        u32 _dst_offset;
    };

    struct PendingResourceReleases
    {
        explicit PendingResourceReleases(Vector<GpuResourceHandle> handles) : _handles(std::move(handles)) {}
        AILU_API ~PendingResourceReleases();
        AILU_API void Retire(u64 fence);
        Vector<GpuResourceHandle> _handles;
    };

    struct ImGuiFramePayload;

    struct CommandPresent : public TypedGfxCommand<EGpuCommandType::kPresent>
    {
        Ref<ImGuiFramePayload> _imgui_payload;
        Ref<PendingResourceReleases> _resource_releases;
        Ref<FrameSubmissionCompletion> _frame_completion;
    };

    struct CommandEndFrame : public TypedGfxCommand<EGpuCommandType::kEndFrame>
    {
        Ref<PendingResourceReleases> _resource_releases;
        Ref<FrameSubmissionCompletion> _frame_completion;
    };

    struct CommandScissor : public TypedGfxCommand<EGpuCommandType::kScissorRect>
    {
        Array<Rect, RenderConstants::kMaxMRTNum> _rects;
        u16 _num;
    };

    using ReadbackCallback = std::function<void(const u8*,u32)>;
    struct CommandReadBack : public TypedGfxCommand<EGpuCommandType::kReadBack>
    {
        GpuResourceHandle _res;
        BufferDataVersion _buffer_version;
        Ref<GpuResource> _upload_owner;
        bool _is_buffer;
        bool _is_counter_value;
        u32 _size;
        ReadbackCallback _callback;
    };

    struct CommandDispatchRays : public TypedGfxCommand<EGpuCommandType::kDispatchRays>
    {
        ShaderHandle _shader;
        GpuResourceHandle _scene;
        DispatchBindingSnapshot _bindings;
        u16 _w;
        u16 _h;
        u16 _depth;
    };

    struct CommandDestroyGpuResource : public TypedGfxCommand<EGpuCommandType::kDestroyGpuResource>
    {
        GpuResourceHandle _handle;
    };

    struct TextureReadbackSubresource
    {
        u32 _mip_level = 0u;
        u32 _array_slice = 0u;
        u32 _subresource = 0u;
    };

    struct CommandReadBackTexture : public TypedGfxCommand<EGpuCommandType::kReadBackTexture>
    {
        GpuResourceHandle _res;
        Vector<TextureReadbackSubresource> _sub_resources;
        EResourceState _restore_state = EResourceState::kCommon;
        bool _has_explicit_restore_state = false;
        bool _all_sub_resources = true;
        u32 _mip_level = 0u;
        u32 _mip_count = 1u;
        u32 _array_slice = 0u;
        u32 _array_slice_count = 1u;
        ImageCaptureSessionId _session_id = 0u;
        ImageCaptureReadbackId _readback_id = 0u;
        u32 _capture_index = 0u;
        u64 _engine_frame_index = 0u;
        ImageCaptureReadbackCallback _callback;

    };

    template<typename... Values>
    constexpr size_t MaxCommandValue(size_t first, Values... rest)
    {
        size_t result = first;
        ((result = result > rest ? result : rest), ...);
        return result;
    }

    inline constexpr size_t kCommandPayloadSize = MaxCommandValue(
        sizeof(CommandSetTarget), sizeof(CommandClearTarget), sizeof(CommandDraw), sizeof(CommandDispatch),
        sizeof(CommandGpuResourceUpload), sizeof(CommandRequireResourceState), sizeof(CommandUavBarrier),
        sizeof(CommandCustom), sizeof(CommandAllocConstBuffer), sizeof(CommandProfiler),
        sizeof(CommandCopyCounter), sizeof(CommandPresent), sizeof(CommandEndFrame), sizeof(CommandScissor), sizeof(CommandDispatchRays),
        sizeof(CommandReadBack), sizeof(CommandReadBackTexture), sizeof(CommandBuildAS),
        sizeof(CommandDestroyGpuResource));

    inline constexpr size_t kCommandPayloadAlign = MaxCommandValue(
        alignof(CommandSetTarget), alignof(CommandClearTarget), alignof(CommandDraw), alignof(CommandDispatch),
        alignof(CommandGpuResourceUpload), alignof(CommandRequireResourceState), alignof(CommandUavBarrier),
        alignof(CommandCustom), alignof(CommandAllocConstBuffer), alignof(CommandProfiler),
        alignof(CommandCopyCounter), alignof(CommandPresent), alignof(CommandEndFrame), alignof(CommandScissor), alignof(CommandDispatchRays),
        alignof(CommandReadBack), alignof(CommandReadBackTexture), alignof(CommandBuildAS),
        alignof(CommandDestroyGpuResource));

    struct alignas(kCommandPayloadAlign) CommandPayload
    {
        u8 _storage[kCommandPayloadSize];
        std::atomic_bool _in_use{false};

        void *Data() { return _storage; }
        const void *Data() const { return _storage; }

        static CommandPayload *FromCommand(GfxCommand *cmd)
        {
            return reinterpret_cast<CommandPayload *>(cmd);
        }
    };

    static_assert(offsetof(CommandPayload, _storage) == 0, "Command payload storage must start at byte 0");

    template<typename T>
    inline T *ConstructCommand(CommandPayload *payload)
    {
        static_assert(std::is_base_of_v<GfxCommand, T> && !std::is_same_v<GfxCommand, T>, "T must inherit from GfxCommand");
        static_assert(sizeof(T) <= sizeof(CommandPayload::_storage), "payload block is too small for command type");
        static_assert(alignof(T) <= alignof(CommandPayload), "payload block alignment is too small for command type");
        return new (payload->Data()) T();
    }

    AILU_API void DestroyCommand(GfxCommand *cmd);

#if defined(_DEBUG)
    struct CommandPoolStatistics
    {
        u64 _acquire_count = 0u;
        u64 _construct_count = 0u;
        u64 _destruct_count = 0u;
        u64 _release_count = 0u;
        u64 _construction_failure_count = 0u;
        u64 _duplicate_return_count = 0u;
        u64 _live_count = 0u;
        u64 _peak_live_count = 0u;
        u64 _payload_capacity = 0u;
    };
    AILU_API CommandPoolStatistics CaptureCommandPoolStatistics();
#endif

    class CommandPool
    {
    public:
        inline static constexpr u32 kCommandPoolPayloadCount = 5000u;
        inline static constexpr u32 kCommandPoolPayloadGrowthCount = 256u;
    public:
        CommandPool() = default;
        ~CommandPool();
        static AILU_API CommandPool &Get();
        static AILU_API void Init();
        static AILU_API void Shutdown();
#if defined(_DEBUG)
        // Exact totals require quiescent producers/consumers; this is not a synchronization primitive.
        CommandPoolStatistics CaptureStatistics();
#endif
        template<typename T>
        T *Alloc()
        {
            auto payload = AcquirePayload();
            try
            {
                auto command = ConstructCommand<T>(payload);
#if defined(_DEBUG)
                _construct_count.fetch_add(1u, std::memory_order_relaxed);
                const auto live_count = _live_count.fetch_add(1u, std::memory_order_relaxed) + 1u;
                auto peak_live_count = _peak_live_count.load(std::memory_order_relaxed);
                while (peak_live_count < live_count &&
                       !_peak_live_count.compare_exchange_weak(peak_live_count, live_count, std::memory_order_relaxed)) {}
#endif
                return command;
            }
            catch (...)
            {
                payload->_in_use.store(false, std::memory_order_release);
                _payload_pool.Push(payload);
#if defined(_DEBUG)
                _construction_failure_count.fetch_add(1u, std::memory_order_relaxed);
                _release_count.fetch_add(1u, std::memory_order_relaxed);
#endif
                throw;
            }
        }
        void DeAlloc(GfxCommand *cmd)
        {
            if (cmd == nullptr)
                return;
            auto payload = CommandPayload::FromCommand(cmd);
            if (!payload->_in_use.exchange(false, std::memory_order_acq_rel))
            {
                LOG_WARNING("Ignoring duplicate GPU command deallocation");
#if defined(_DEBUG)
                _duplicate_return_count.fetch_add(1u, std::memory_order_relaxed);
#endif
                return;
            }
            DestroyCommand(cmd);
#if defined(_DEBUG)
            _destruct_count.fetch_add(1u, std::memory_order_relaxed);
            _live_count.fetch_sub(1u, std::memory_order_relaxed);
#endif
            _payload_pool.Push(payload);
#if defined(_DEBUG)
            _release_count.fetch_add(1u, std::memory_order_relaxed);
#endif
        }
        void DeAllocBatch(std::span<GfxCommand *const> commands)
        {
            std::array<CommandPayload *, 32u> released{};
            u32 released_count = 0u;
            const auto flush_released = [&]()
            {
                _payload_pool.PushBatch(std::span<CommandPayload *>(released.data(), released_count));
#if defined(_DEBUG)
                _release_count.fetch_add(released_count, std::memory_order_relaxed);
#endif
                released_count = 0u;
            };
            for (auto *cmd : commands)
            {
                if (cmd == nullptr)
                    continue;
                auto payload = CommandPayload::FromCommand(cmd);
                if (!payload->_in_use.exchange(false, std::memory_order_acq_rel))
                {
                    LOG_WARNING("Ignoring duplicate GPU command deallocation");
#if defined(_DEBUG)
                    _duplicate_return_count.fetch_add(1u, std::memory_order_relaxed);
#endif
                    continue;
                }
                DestroyCommand(cmd);
#if defined(_DEBUG)
                _destruct_count.fetch_add(1u, std::memory_order_relaxed);
                _live_count.fetch_sub(1u, std::memory_order_relaxed);
#endif
                released[released_count++] = payload;
                if (released_count == released.size())
                    flush_released();
            }
            if (released_count != 0u)
                flush_released();
        }

    private:
        AILU_API CommandPayload *AcquirePayload();

        Core::ParallelQueue<CommandPayload *> _payload_pool;
        std::vector<CommandPayload *> _owned_payloads;
        std::mutex _growth_mutex;
#if defined(_DEBUG)
        std::atomic<u64> _acquire_count{0u};
        std::atomic<u64> _construct_count{0u};
        std::atomic<u64> _destruct_count{0u};
        std::atomic<u64> _release_count{0u};
        std::atomic<u64> _construction_failure_count{0u};
        std::atomic<u64> _duplicate_return_count{0u};
        std::atomic<u64> _live_count{0u};
        std::atomic<u64> _peak_live_count{0u};
#endif
    };
}// namespace Ailu

#endif// __GPU_COMMAND__H_
