#include "RHI/DX12/D3DResourceStateTracker.h"

namespace Ailu::RHI::DX12
{
    namespace
    {
        bool NeedsTransition(Render::EResourceState current_state, Render::EResourceState required_state)
        {
            return !Render::IsResourceStateCompatible(current_state, required_state);
        }
    }

    void D3DResourceStateTracker::Clear()
    {
        for (const u32 slot_idx : _active_slot_indices)
            _slots[slot_idx]._value._resource._resource.Reset();
        _active_slot_indices.clear();
        ++_current_epoch;
        if (_current_epoch == 0u)
        {
            for (auto &slot : _slots)
                slot._epoch = 0u;
            _current_epoch = 1u;
        }
        _transitions.clear();
    }

    void D3DResourceStateTracker::ReleaseRecordedResources()
    {
        // 只释放资源强引用，保留状态条目（状态ID仍在队列状态跟踪器里用于后续初始化），
        // 命令缓冲回到池中后不能再持有 D3D12 资源，否则交换链 ResizeBuffers 会因
        // 后台缓冲仍有未释放引用而返回 DXGI_ERROR_INVALID_CALL。
        for (const u32 slot_idx : _active_slot_indices)
            _slots[slot_idx]._value._resource._resource.Reset();
        _transitions.clear();
    }

    const LocalResourceState *D3DResourceStateTracker::FindSlot(ResourceStateId id) const noexcept
    {
        if (_slots.empty())
            return nullptr;
        const size_t mask = _slots.size() - 1u;
        size_t idx = static_cast<size_t>(HashStateId(id)) & mask;
        while (_slots[idx]._epoch == _current_epoch)
        {
            if (_slots[idx]._key == id)
                return &_slots[idx]._value;
            idx = (idx + 1u) & mask;
        }
        return nullptr;
    }

    void D3DResourceStateTracker::Rehash(size_t new_capacity)
    {
        Vector<Slot> new_slots(new_capacity);
        const size_t mask = new_capacity - 1u;
        for (u32 &active_idx : _active_slot_indices)
        {
            Slot &old_slot = _slots[active_idx];
            size_t idx = static_cast<size_t>(HashStateId(old_slot._key)) & mask;
            while (new_slots[idx]._epoch == _current_epoch)
                idx = (idx + 1u) & mask;
            new_slots[idx]._epoch = _current_epoch;
            new_slots[idx]._key = old_slot._key;
            new_slots[idx]._value = std::move(old_slot._value);
            active_idx = static_cast<u32>(idx);
        }
        _slots.swap(new_slots);
    }

    std::pair<LocalResourceState *, bool> D3DResourceStateTracker::FindOrInsertSlot(const D3DResource &resource)
    {
        const ResourceStateId id = resource._state_id;
        size_t idx = 0u;
        if (!_slots.empty())
        {
            const size_t mask = _slots.size() - 1u;
            idx = static_cast<size_t>(HashStateId(id)) & mask;
            while (_slots[idx]._epoch == _current_epoch)
            {
                if (_slots[idx]._key == id)
                    return {&_slots[idx]._value, false};
                idx = (idx + 1u) & mask;
            }
        }
        if (_slots.empty() || (_active_slot_indices.size() + 1u) * 10u >= _slots.size() * 7u)
        {
            Rehash(_slots.empty() ? 64u : _slots.size() * 2u);
            const size_t mask = _slots.size() - 1u;
            idx = static_cast<size_t>(HashStateId(id)) & mask;
            while (_slots[idx]._epoch == _current_epoch)
                idx = (idx + 1u) & mask;
        }
        Slot &slot = _slots[idx];
        slot._epoch = _current_epoch;
        slot._key = id;
        slot._value._resource = resource;
        slot._value._first_state._state = Render::EResourceState::kCommon;
        slot._value._first_state._subresource_states.clear();
        slot._value._current_state._state = Render::EResourceState::kCommon;
        slot._value._current_state._subresource_states.clear();
        slot._value._first_initialized.clear();
        slot._value._all_subresources_initialized = false;
        _active_slot_indices.push_back(static_cast<u32>(idx));
        return {&slot._value, true};
    }

    void D3DResourceStateTracker::InitializeWholeResource(LocalResourceState &local_state,
                                                           Render::EResourceState state)
    {
        SetAllSubresourceStates(local_state._first_state, state);
        SetAllSubresourceStates(local_state._current_state, state);
        local_state._first_initialized.clear();
        local_state._all_subresources_initialized = true;
    }

    void D3DResourceStateTracker::ExpandForPartialUse(LocalResourceState &local_state)
    {
        const u32 subresource_count = local_state._resource._subresource_count;
        ExpandSubresourceStates(local_state._first_state, subresource_count);
        ExpandSubresourceStates(local_state._current_state, subresource_count);
        if (local_state._first_initialized.empty())
        {
            local_state._first_initialized.assign(subresource_count,
                                                  local_state._all_subresources_initialized ? 1u : 0u);
        }
        local_state._all_subresources_initialized = false;
    }

    void D3DResourceStateTracker::CollapseIfPossible(LocalResourceState &local_state)
    {
        if (!local_state._all_subresources_initialized)
            return;
        CollapseSubresourceStates(local_state._first_state);
        CollapseSubresourceStates(local_state._current_state);
        local_state._first_initialized.clear();
    }

    void D3DResourceStateTracker::RequireState(const D3DResource &resource, Render::EResourceState state,
                                               u32 subresource)
    {
        _transitions.clear();
        if (resource._resource == nullptr)
            return;
        if (subresource != Render::kTotalSubRes && subresource >= resource._subresource_count)
            return;

        auto [local_state_ptr, inserted] = FindOrInsertSlot(resource);
        auto &local_state = *local_state_ptr;
        if (inserted)
        {
            if (subresource == Render::kTotalSubRes || resource._subresource_count == 1u)
            {
                InitializeWholeResource(local_state, state);
                return;
            }
            ExpandForPartialUse(local_state);
            local_state._first_state._subresource_states[subresource] = state;
            local_state._current_state._subresource_states[subresource] = state;
            local_state._first_initialized[subresource] = 1u;
            return;
        }

        if (subresource == Render::kTotalSubRes || resource._subresource_count == 1u)
        {
            if (local_state._resource._subresource_count == 1u)
            {
                if (NeedsTransition(local_state._current_state._state, state))
                {
                    _transitions.push_back({local_state._current_state._state, state, Render::kTotalSubRes});
                    local_state._current_state._state = state;
                }
                return;
            }

            if (local_state._all_subresources_initialized && local_state._current_state._subresource_states.empty() &&
                !NeedsTransition(local_state._current_state._state, state))
                return;

            ExpandForPartialUse(local_state);
            for (u32 index = 0u; index < resource._subresource_count; ++index)
            {
                if (local_state._first_initialized[index] == 0u)
                {
                    local_state._first_state._subresource_states[index] = state;
                    local_state._current_state._subresource_states[index] = state;
                    local_state._first_initialized[index] = 1u;
                    continue;
                }
                auto &current_state = local_state._current_state._subresource_states[index];
                if (NeedsTransition(current_state, state))
                {
                    _transitions.push_back({current_state, state, index});
                    current_state = state;
                }
            }
            local_state._all_subresources_initialized = true;
            CollapseIfPossible(local_state);
            return;
        }

        if (subresource >= resource._subresource_count)
            return;
        if (local_state._all_subresources_initialized || local_state._first_initialized.empty())
            ExpandForPartialUse(local_state);
        if (local_state._first_initialized[subresource] == 0u)
        {
            local_state._first_state._subresource_states[subresource] = state;
            local_state._current_state._subresource_states[subresource] = state;
            local_state._first_initialized[subresource] = 1u;
            return;
        }

        auto &current_state = local_state._current_state._subresource_states[subresource];
        if (NeedsTransition(current_state, state))
        {
            _transitions.push_back({current_state, state, subresource});
            current_state = state;
        }
    }
}
