#pragma once
#ifndef __D3D_RESOURCE_STATE_TRACKER_H__
#define __D3D_RESOURCE_STATE_TRACKER_H__

#include "D3DResource.h"
#include <iterator>
#include <stdexcept>
#include <utility>

namespace Ailu::RHI::DX12
{
    struct ResourceTransition
    {
        Render::EResourceState _before = Render::EResourceState::kCommon;
        Render::EResourceState _after = Render::EResourceState::kCommon;
        u32 _subresource = Render::kTotalSubRes;
    };

    struct LocalResourceState
    {
        D3DResource _resource;
        ResourceState _first_state;
        ResourceState _current_state;
        Vector<u8> _first_initialized;
        bool _all_subresources_initialized = false;

        bool IsInitialized(u32 subresource) const
        {
            return _all_subresources_initialized ||
                   (!_first_initialized.empty() && _first_initialized[subresource] != 0u);
        }
    };

    class D3DResourceStateTracker
    {
    private:
        struct Slot
        {
            u32 _epoch = 0u;
            ResourceStateId _key{};
            LocalResourceState _value;
        };

    public:
        class StateView
        {
        public:
            struct EntryRef
            {
                const ResourceStateId &first;
                const LocalResourceState &second;
            };

            struct ArrowProxy
            {
                EntryRef _ref;
                const EntryRef *operator->() const { return &_ref; }
            };

            class Iterator
            {
            public:
                using iterator_category = std::forward_iterator_tag;
                using difference_type = std::ptrdiff_t;
                using value_type = EntryRef;
                using pointer = ArrowProxy;
                using reference = EntryRef;

                Iterator() = default;
                Iterator(const Slot *slots, const u32 *active_indices, size_t pos)
                    : _slots(slots), _active_indices(active_indices), _pos(pos) {}

                EntryRef operator*() const
                {
                    const Slot &slot = _slots[_active_indices[_pos]];
                    return {slot._key, slot._value};
                }
                ArrowProxy operator->() const { return ArrowProxy{**this}; }
                Iterator &operator++()
                {
                    ++_pos;
                    return *this;
                }
                Iterator operator++(int)
                {
                    Iterator copy = *this;
                    ++_pos;
                    return copy;
                }
                bool operator==(const Iterator &other) const
                {
                    return _pos == other._pos && _active_indices == other._active_indices;
                }
                bool operator!=(const Iterator &other) const { return !(*this == other); }

            private:
                const Slot *_slots = nullptr;
                const u32 *_active_indices = nullptr;
                size_t _pos = 0u;
            };

            explicit StateView(const D3DResourceStateTracker *tracker) : _tracker(tracker) {}
            size_t size() const { return _tracker->Size(); }
            bool empty() const { return _tracker->Empty(); }
            const LocalResourceState &at(ResourceStateId id) const
            {
                const LocalResourceState *found = _tracker->FindSlot(id);
                if (found == nullptr)
                    throw std::out_of_range("ResourceStateId not present in D3DResourceStateTracker");
                return *found;
            }
            Iterator begin() const
            {
                return Iterator(_tracker->_slots.data(), _tracker->_active_slot_indices.data(), 0u);
            }
            Iterator end() const
            {
                return Iterator(_tracker->_slots.data(), _tracker->_active_slot_indices.data(),
                                _tracker->_active_slot_indices.size());
            }

        private:
            const D3DResourceStateTracker *_tracker = nullptr;
        };

        void RequireState(const D3DResource &resource, Render::EResourceState state, u32 subresource);
        void Clear();
        /// @brief 释放跟踪器持有的资源强引用，但保留状态条目。
        void ReleaseRecordedResources();

        StateView States() const { return StateView(this); }
        size_t Size() const { return _active_slot_indices.size(); }
        bool Empty() const { return _active_slot_indices.empty(); }

        template<typename Fn>
        void ForEachState(Fn &&fn) const
        {
            for (const u32 slot_idx : _active_slot_indices)
            {
                const Slot &slot = _slots[slot_idx];
                fn(slot._key, slot._value);
            }
        }

        const Vector<ResourceTransition> &Transitions() const { return _transitions; }

    private:
        static u64 HashStateId(ResourceStateId id) noexcept
        {
            u64 key = (static_cast<u64>(id._index) << 32u) | static_cast<u64>(id._generation);
            key *= 0x9E3779B97F4A7C15ull;
            key ^= key >> 30u;
            key *= 0xBF58476D1CE4E5B9ull;
            key ^= key >> 27u;
            return key;
        }
        const LocalResourceState *FindSlot(ResourceStateId id) const noexcept;
        std::pair<LocalResourceState *, bool> FindOrInsertSlot(const D3DResource &resource);
        void Rehash(size_t new_capacity);
        void InitializeWholeResource(LocalResourceState &local_state, Render::EResourceState state);
        void ExpandForPartialUse(LocalResourceState &local_state);
        void CollapseIfPossible(LocalResourceState &local_state);

        Vector<Slot> _slots;
        Vector<u32> _active_slot_indices;
        u32 _current_epoch = 1u;
        Vector<ResourceTransition> _transitions;
    };
}

#endif // !__D3D_RESOURCE_STATE_TRACKER_H__
