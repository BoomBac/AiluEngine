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
        const StateMap &States() const { return _states; }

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
        void RegisterResource(const D3DResource &resource);
        ResourceState &GetOrCreateState(const D3DResource &resource);
        StateMap _states;
        std::shared_ptr<StateRetirementQueue> _retirement_queue;
        u64 _retired_state_count = 0u;
    };
}

#endif // !__D3D_QUEUE_RESOURCE_STATE_TRACKER_H__
