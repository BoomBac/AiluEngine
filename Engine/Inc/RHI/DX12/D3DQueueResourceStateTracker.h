#pragma once
#ifndef __D3D_QUEUE_RESOURCE_STATE_TRACKER_H__
#define __D3D_QUEUE_RESOURCE_STATE_TRACKER_H__

#include "D3DResourceStateTracker.h"
#include <memory>
#include <unordered_map>

namespace Ailu::RHI::DX12
{
    class D3DCommandBuffer;
    struct StateRetirementQueue;

    class D3DQueueResourceStateTracker
    {
    public:
        D3DQueueResourceStateTracker();
        using StateMap = std::unordered_map<ResourceStateId, ResourceState, ResourceStateIdHash>;
        // An overlay exposes only touched entries. Its base must remain locked and alive through commit/discard.
        D3DQueueResourceStateTracker CreateOverlay();
        void PrepareCommit();
        void CommitPrepared() noexcept;
        size_t NewStateCount() const { return _new_state_count; }
        const StateMap &States() const { return _states; }
#if defined(_DEBUG)
        // Pure-data history for differential/complexity tests; never imported into the live context.
        void SetValidationStates(StateMap states) { _states = std::move(states); }
#endif

        bool ResolveInitialBarriers(D3DCommandBuffer &command_buffer,
                                     const D3DResourceStateTracker &command_state_tracker);
        void CommitFinalStates(const D3DResourceStateTracker &command_state_tracker);
        void SetExternalState(const D3DResource &resource, Render::EResourceState state,
                               u32 subresource = Render::kTotalSubRes);
        // Called under the context submit lock. Native destruction excludes future legal recordings;
        // the conservative submission fence also excludes outstanding GPU work.
        void CollectRetiredStates(u64 completed_fence, u64 submitted_fence);
        u64 RetiredStateCount() const { return _retired_state_count; }
        size_t PendingRetireCount() const;

    private:
        explicit D3DQueueResourceStateTracker(D3DQueueResourceStateTracker *base);
        void RegisterResource(const D3DResource &resource);
        ResourceState &GetOrCreateState(const D3DResource &resource);
        StateMap _states;
        std::shared_ptr<StateRetirementQueue> _retirement_queue;
        u64 _retired_state_count = 0u;
        D3DQueueResourceStateTracker *_base = nullptr;
        size_t _new_state_count = 0u;
        bool _commit_prepared = false;
    };
}

#endif // !__D3D_QUEUE_RESOURCE_STATE_TRACKER_H__
