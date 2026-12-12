#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DQueueResourceStateTracker.h"
#include <d3dcommon.h>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include <unordered_set>

namespace Ailu::RHI::DX12
{
    struct StateRetirementQueue
    {
        struct Event
        {
            ResourceStateId _id;
            std::shared_ptr<StateRetirementQueue> _queue;
            Event *_next = nullptr;
            u64 _safe_fence = UINT64_MAX;
        };
        std::mutex _mutex;
        std::unordered_set<ResourceStateId, ResourceStateIdHash> _registered;
        Event *_events = nullptr;

        ~StateRetirementQueue()
        {
            while (_events != nullptr)
            {
                auto *event = _events;
                _events = event->_next;
                delete event;
            }
        }

        static void CALLBACK OnDestroyed(void *data)
        {
            auto *event = static_cast<Event *>(data);
            // No context pointer, native reference, allocation, or submit lock in this callback.
            auto queue = std::move(event->_queue);
            std::lock_guard lock(queue->_mutex);
            event->_next = queue->_events;
            queue->_events = event;
        }
    };

    D3DQueueResourceStateTracker::D3DQueueResourceStateTracker() : _retirement_queue(std::make_shared<StateRetirementQueue>()) {}

    D3DQueueResourceStateTracker::D3DQueueResourceStateTracker(D3DQueueResourceStateTracker *base)
        : _states(64u), _retirement_queue(base->_retirement_queue), _base(base) {}

    D3DQueueResourceStateTracker D3DQueueResourceStateTracker::CreateOverlay()
    {
        if (_base != nullptr) throw std::logic_error("Queue state overlays cannot be nested");
        return D3DQueueResourceStateTracker(this);
    }

    void D3DQueueResourceStateTracker::PrepareCommit()
    {
        if (_base == nullptr) throw std::logic_error("Only a queue state overlay can prepare a commit");
        _new_state_count = 0u;
        for (const auto &[id, state] : _states)
            if (!_base->_states.contains(id)) ++_new_state_count;
        // All allocation/rehashing happens before ExecuteCommandLists. Existing keys need no extra capacity.
        const auto required_size = _base->_states.size() + _new_state_count;
        _base->_states.Reserve(required_size);
        _commit_prepared = true;
    }

    void D3DQueueResourceStateTracker::CommitPrepared() noexcept
    {
        if (_base == nullptr || !_commit_prepared) std::terminate();
        static_assert(std::is_nothrow_move_assignable_v<ResourceState>);
        while (!_states.empty())
        {
            auto overlay_it = _states.begin();
            const ResourceStateId id = overlay_it->first;
            auto it = _base->_states.find(id);
            if (it == _base->_states.end())
                _base->_states.try_emplace(id, std::move(overlay_it->second));
            else
                it->second = std::move(overlay_it->second);
            _states.erase(id);
        }
        _commit_prepared = false;
    }

    void D3DQueueResourceStateTracker::RegisterResource(const D3DResource &resource)
    {
        if (resource._state_id._index == 0u || resource._state_id._generation == 0u)
            throw std::logic_error("Native resource entered queue tracking without a valid StateId");
        std::lock_guard lock(_retirement_queue->_mutex);
        if (_retirement_queue->_registered.contains(resource._state_id)) return;
        ComPtr<ID3DDestructionNotifier> notifier;
        if (FAILED(resource._resource.As(&notifier)))
            throw std::runtime_error("Native resource does not support destruction notifications");
        auto event = std::make_unique<StateRetirementQueue::Event>();
        event->_id = resource._state_id;
        event->_queue = _retirement_queue;
        auto it = _retirement_queue->_registered.insert(resource._state_id).first;
        UINT callback_id = 0u;
        if (FAILED(notifier->RegisterDestructionCallback(StateRetirementQueue::OnDestroyed, event.get(), &callback_id)))
        {
            _retirement_queue->_registered.erase(it);
            throw std::runtime_error("Native resource destruction registration failed");
        }
        event.release();
    }

    ResourceState &D3DQueueResourceStateTracker::GetOrCreateState(const D3DResource &resource)
    {
        _commit_prepared = false;
        auto it = _states.find(resource._state_id);
        if (it != _states.end()) return it->second;
        if (_base != nullptr)
        {
            auto base_it = _base->_states.find(resource._state_id);
            if (base_it != _base->_states.end())
                return _states.emplace(resource._state_id, base_it->second).first->second;
        }
        // Failed registration must not publish a fabricated COMMON state.
        RegisterResource(resource);
        return _states.try_emplace(resource._state_id).first->second;
    }

    void D3DQueueResourceStateTracker::CollectRetiredStates(u64 completed_fence, u64 submitted_fence)
    {
        std::lock_guard lock(_retirement_queue->_mutex);
        auto **link = &_retirement_queue->_events;
        while (*link != nullptr)
        {
            auto *event = *link;
            if (event->_safe_fence == UINT64_MAX) event->_safe_fence = submitted_fence;
            if (completed_fence < event->_safe_fence)
            {
                link = &event->_next;
                continue;
            }
            _retired_state_count += _states.erase(event->_id);
            _retirement_queue->_registered.erase(event->_id);
            *link = event->_next;
            delete event;
        }
    }

    size_t D3DQueueResourceStateTracker::PendingRetireCount() const
    {
        std::lock_guard lock(_retirement_queue->_mutex);
        size_t count = 0u;
        for (auto *event = _retirement_queue->_events; event != nullptr; event = event->_next) ++count;
        return count;
    }

    namespace
    {
        bool NeedsBoundaryTransition(Render::EResourceState current_state, Render::EResourceState required_state)
        {
            // Local barriers were recorded from the first requirement, not the queue's wider read state.
            // Access compatibility cannot replace this transition without relocating that entire local chain.
            return current_state != required_state;
        }

        void SetState(ResourceState &state, u32 subresource_count, u32 subresource, Render::EResourceState value)
        {
            if (subresource == Render::kTotalSubRes || subresource_count == 1u)
            {
                SetAllSubresourceStates(state, value);
                return;
            }
            ExpandSubresourceStates(state, subresource_count);
            state._subresource_states[subresource] = value;
            CollapseSubresourceStates(state);
        }
    }

    bool D3DQueueResourceStateTracker::ResolveInitialBarriers(
        D3DCommandBuffer &command_buffer, const D3DResourceStateTracker &command_state_tracker)
    {
        return ResolveInitialBarriers(
            [](void *ctx) -> D3DCommandBuffer & { return *static_cast<D3DCommandBuffer *>(ctx); },
            &command_buffer, command_state_tracker);
    }

    bool D3DQueueResourceStateTracker::ResolveInitialBarriers(
        LazyCommandBufferGetter ensure_command_buffer, void *user_data,
        const D3DResourceStateTracker &command_state_tracker)
    {
        bool has_barriers = false;
        command_state_tracker.ForEachState([&](const ResourceStateId &, const LocalResourceState &local_state)
        {
            auto &queue_state = GetOrCreateState(local_state._resource);

            const auto &first_state = local_state._first_state;
            if (first_state._subresource_states.empty())
            {
                if (queue_state._subresource_states.empty())
                {
                    if (NeedsBoundaryTransition(queue_state._state, first_state._state))
                    {
                        has_barriers = true;
                        ensure_command_buffer(user_data).RecordQueueTransition(
                            local_state._resource, queue_state._state, first_state._state, Render::kTotalSubRes);
                    }
                }
                else
                {
                    for (u32 subresource = 0u; subresource < local_state._resource._subresource_count; ++subresource)
                    {
                        const auto current_state = GetSubresourceState(queue_state, subresource);
                        if (NeedsBoundaryTransition(current_state, first_state._state))
                        {
                            has_barriers = true;
                            ensure_command_buffer(user_data).RecordQueueTransition(
                                local_state._resource, current_state, first_state._state, subresource);
                        }
                    }
                }
                return;
            }

            for (u32 subresource = 0u; subresource < local_state._resource._subresource_count; ++subresource)
            {
                if (!local_state.IsInitialized(subresource))
                    continue;
                const auto current_state = GetSubresourceState(queue_state, subresource);
                const auto required_state = first_state._subresource_states[subresource];
                if (NeedsBoundaryTransition(current_state, required_state))
                {
                    has_barriers = true;
                    ensure_command_buffer(user_data).RecordQueueTransition(
                        local_state._resource, current_state, required_state, subresource);
                }
            }
        });
        return has_barriers;
    }

    void D3DQueueResourceStateTracker::CommitFinalStates(const D3DResourceStateTracker &command_state_tracker)
    {
        command_state_tracker.ForEachState([&](const ResourceStateId &, const LocalResourceState &local_state)
        {
            auto &queue_state = GetOrCreateState(local_state._resource);

            const auto &current_state = local_state._current_state;
            if (current_state._subresource_states.empty())
            {
                SetAllSubresourceStates(queue_state, current_state._state);
                return;
            }

            for (u32 subresource = 0u; subresource < local_state._resource._subresource_count; ++subresource)
            {
                if (local_state.IsInitialized(subresource))
                {
                    SetState(queue_state, local_state._resource._subresource_count, subresource,
                             current_state._subresource_states[subresource]);
                }
            }
        });
    }

    void D3DQueueResourceStateTracker::SetExternalState(const D3DResource &resource,
                                                        Render::EResourceState state, u32 subresource)
    {
        if (resource._resource == nullptr)
            return;
        if (subresource != Render::kTotalSubRes && subresource >= resource._subresource_count)
            return;
        auto &queue_state = GetOrCreateState(resource);
        SetState(queue_state, resource._subresource_count, subresource, state);
    }
}
