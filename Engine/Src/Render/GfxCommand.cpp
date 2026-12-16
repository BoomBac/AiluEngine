#include "Framework/Common/Log.h"
#include "Render/GpuResourceRegistry.h"
//
// Created by 22292 on 2025/3/17.
//
#include "Render/GfxCommand.h"
#include "pch.h"

namespace Ailu::Render
{
    const char *GfxCommandTypeName(EGpuCommandType type)
    {
        switch (type)
        {
        case EGpuCommandType::kSetTarget:
            return "kSetTarget";
        case EGpuCommandType::kClearTarget:
            return "kClearTarget";
        case EGpuCommandType::kDraw:
            return "kDraw";
        case EGpuCommandType::kDispatch:
            return "kDispatch";
        case EGpuCommandType::kResourceUpload:
            return "kResourceUpload";
        case EGpuCommandType::kRequireResourceState:
            return "kRequireResourceState";
        case EGpuCommandType::kUavBarrier:
            return "kUavBarrier";
        case EGpuCommandType::kAllocConstBuffer:
            return "kAllocConstBuffer";
        case EGpuCommandType::kCommandProfiler:
            return "kCommandProfiler";
        case EGpuCommandType::kCopyCounter:
            return "kCopyCounter";
        case EGpuCommandType::kReadBack:
            return "kReadBack";
        case EGpuCommandType::kReadBackTexture:
            return "kReadBackTexture";
        case EGpuCommandType::kPresent:
            return "kPresent";
        case EGpuCommandType::kEndFrame:
            return "kEndFrame";
        case EGpuCommandType::kScissorRect:
            return "kScissorRect";
        case EGpuCommandType::kBuildAS:
            return "kBuildAS";
        case EGpuCommandType::kDispatchRays:
            return "kDispatchRays";
        case EGpuCommandType::kDestroyGpuResource:
            return "kDestroyGpuResource";
        case EGpuCommandType::kCustom:
            return "kCustom";
        default:
            return "Unknown";
        }
    }

    void DestroyCommand(GfxCommand *cmd)
    {
        const auto destroy = []<typename T>(GfxCommand *command)
        {
            if constexpr (!std::is_trivially_destructible_v<T>)
                static_cast<T *>(command)->~T();
        };
        switch (cmd->GetCmdType())
        {
        case EGpuCommandType::kSetTarget:
            destroy.template operator()<CommandSetTarget>(cmd);
            break;
        case EGpuCommandType::kClearTarget:
            destroy.template operator()<CommandClearTarget>(cmd);
            break;
        case EGpuCommandType::kDraw:
            destroy.template operator()<CommandDraw>(cmd);
            break;
        case EGpuCommandType::kDispatch:
            destroy.template operator()<CommandDispatch>(cmd);
            break;
        case EGpuCommandType::kResourceUpload:
            destroy.template operator()<CommandGpuResourceUpload>(cmd);
            break;
        case EGpuCommandType::kRequireResourceState:
            destroy.template operator()<CommandRequireResourceState>(cmd);
            break;
        case EGpuCommandType::kUavBarrier:
            destroy.template operator()<CommandUavBarrier>(cmd);
            break;
        case EGpuCommandType::kAllocConstBuffer:
            destroy.template operator()<CommandAllocConstBuffer>(cmd);
            break;
        case EGpuCommandType::kCommandProfiler:
            destroy.template operator()<CommandProfiler>(cmd);
            break;
        case EGpuCommandType::kCopyCounter:
            destroy.template operator()<CommandCopyCounter>(cmd);
            break;
        case EGpuCommandType::kReadBack:
            destroy.template operator()<CommandReadBack>(cmd);
            break;
        case EGpuCommandType::kReadBackTexture:
            destroy.template operator()<CommandReadBackTexture>(cmd);
            break;
        case EGpuCommandType::kPresent:
            destroy.template operator()<CommandPresent>(cmd);
            break;
        case EGpuCommandType::kEndFrame:
            destroy.template operator()<CommandEndFrame>(cmd);
            break;
        case EGpuCommandType::kScissorRect:
            destroy.template operator()<CommandScissor>(cmd);
            break;
        case EGpuCommandType::kBuildAS:
            destroy.template operator()<CommandBuildAS>(cmd);
            break;
        case EGpuCommandType::kDispatchRays:
            destroy.template operator()<CommandDispatchRays>(cmd);
            break;
        case EGpuCommandType::kDestroyGpuResource:
            destroy.template operator()<CommandDestroyGpuResource>(cmd);
            break;
        case EGpuCommandType::kCustom:
            destroy.template operator()<CommandCustom>(cmd);
            break;
        default:
            AL_ASSERT_MSG(false, "Unknown GPU command type cannot be destroyed");
            break;
        }
    }
    
    static CommandPool *s_command_pool = nullptr;
    CommandPool &CommandPool::Get()
    {
        return *s_command_pool;
    }
    void CommandPool::Init()
    {
        if (s_command_pool == nullptr)
        {
            auto command_pool = AL_NEW_TAG(EMemoryTag::kRenderer, CommandPool);
            if (command_pool == nullptr)
                throw std::bad_alloc();
            // Publish only a complete pool; a failed payload/queue allocation must unwind owned storage.
            auto cleanup = [](CommandPool *pool) { AL_DELETE(pool); };
            std::unique_ptr<CommandPool, decltype(cleanup)> pending_pool(command_pool, cleanup);
            command_pool->_owned_payloads.reserve(kCommandPoolPayloadCount);
            for (u32 payload_index = 0; payload_index < kCommandPoolPayloadCount; ++payload_index)
            {
                auto payload = AL_NEW(CommandPayload);
                if (payload == nullptr)
                    throw std::bad_alloc();
                command_pool->_owned_payloads.push_back(payload);
                command_pool->_payload_pool.Push(payload);
            }
            s_command_pool = pending_pool.release();
        }
    }

    CommandPayload *CommandPool::AcquirePayload()
    {
        auto payload = _payload_pool.Pop().value_or(nullptr);
        if (payload == nullptr)
        {
            std::lock_guard lock(_growth_mutex);
            payload = _payload_pool.Pop().value_or(nullptr);
            if (payload == nullptr)
            {
                _owned_payloads.reserve(_owned_payloads.size() + kCommandPoolPayloadGrowthCount);
                for (u32 i = 0; i < kCommandPoolPayloadGrowthCount; ++i)
                {
                    auto new_payload = AL_NEW(CommandPayload);
                    if (new_payload == nullptr)
                        break;

                    _owned_payloads.push_back(new_payload);
                    if (payload == nullptr)
                        payload = new_payload;
                    else
                        _payload_pool.Push(new_payload);
                }

                if (payload == nullptr)
                {
                    LOG_ERROR("Failed to grow GPU command payload pool; allocation returned null");
                    throw std::bad_alloc();
                }

                LOG_WARNING("Expanded GPU command payload pool to {} payloads", _owned_payloads.size());
            }
        }

        payload->_in_use.store(true, std::memory_order_release);
#if defined(_DEBUG)
        _acquire_count.fetch_add(1u, std::memory_order_relaxed);
#endif
        return payload;
    }

    CommandPool::~CommandPool()
    {
        // Owner-thread teardown only, after worker join and frontend owners have released their packets.
        for (auto &payload : _owned_payloads)
        {
            if (payload->_in_use.exchange(false, std::memory_order_acq_rel))
            {
                LOG_ERROR("GPU command pool shutdown found a live packet; its frontend owner must not outlive the pool");
                DestroyCommand(static_cast<GfxCommand *>(static_cast<void *>(payload->Data())));
            }
            AL_DELETE(payload);
        }
    }

    void CommandPool::Shutdown()
    {
        AL_DELETE(s_command_pool);
    }

#if defined(_DEBUG)
    CommandPoolStatistics CaptureCommandPoolStatistics()
    {
        return s_command_pool != nullptr ? s_command_pool->CaptureStatistics() : CommandPoolStatistics{};
    }

    CommandPoolStatistics CommandPool::CaptureStatistics()
    {
        std::lock_guard lock(_growth_mutex);
        return {_acquire_count.load(std::memory_order_relaxed), _construct_count.load(std::memory_order_relaxed),
                _destruct_count.load(std::memory_order_relaxed), _release_count.load(std::memory_order_relaxed),
                _construction_failure_count.load(std::memory_order_relaxed), _duplicate_return_count.load(std::memory_order_relaxed),
                _live_count.load(std::memory_order_relaxed), _peak_live_count.load(std::memory_order_relaxed), _owned_payloads.size()};
    }
#endif
}// namespace Ailu

namespace Ailu::Render
{
    PendingResourceReleases::~PendingResourceReleases()
    {
        // Cancel/failure returns unsubmitted requests instead of retiring with an invented fence.
        for (const auto handle : _handles)
            GpuResourceRegistry::Get().Release(handle);
    }
    void PendingResourceReleases::Retire(u64 fence)
    {
        for (const auto handle : _handles)
            GpuResourceRegistry::Get().Retire(handle, fence);
        _handles.clear();
    }
}
