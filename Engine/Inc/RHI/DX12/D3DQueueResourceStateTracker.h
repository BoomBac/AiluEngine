#pragma once
#ifndef __D3D_QUEUE_RESOURCE_STATE_TRACKER_H__
#define __D3D_QUEUE_RESOURCE_STATE_TRACKER_H__

#include "D3DResourceStateTracker.h"
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <type_traits>

namespace Ailu::RHI::DX12
{
    class D3DCommandBuffer;
    struct StateRetirementQueue;

    class D3DQueueResourceStateTracker
    {
    public:
        class StateMap
        {
        private:
            using Entry = std::pair<ResourceStateId, ResourceState>;
            static_assert(std::is_nothrow_move_constructible_v<Entry>);
            struct Slot
            {
                u8 _tag = 0u;
                u32 _active_pos = 0u;
                std::optional<Entry> _entry;
            };

        public:
            class Iterator
            {
            public:
                using iterator_category = std::forward_iterator_tag;
                using difference_type = std::ptrdiff_t;
                using value_type = Entry;
                using pointer = Entry *;
                using reference = Entry &;
                Iterator() = default;
                Iterator(StateMap *map, size_t pos) : _map(map), _pos(pos) {}
                reference operator*() const { return *_map->_slots[_map->_active_indices[_pos]]._entry; }
                pointer operator->() const { return std::addressof(operator*()); }
                Iterator &operator++() { ++_pos; return *this; }
                Iterator operator++(int) { Iterator copy = *this; ++_pos; return copy; }
                bool operator==(const Iterator &other) const { return _map == other._map && _pos == other._pos; }
                bool operator!=(const Iterator &other) const { return !(*this == other); }

            private:
                StateMap *_map = nullptr;
                size_t _pos = 0u;
            };

            class ConstIterator
            {
            public:
                using iterator_category = std::forward_iterator_tag;
                using difference_type = std::ptrdiff_t;
                using value_type = Entry;
                using pointer = const Entry *;
                using reference = const Entry &;
                ConstIterator() = default;
                ConstIterator(const StateMap *map, size_t pos) : _map(map), _pos(pos) {}
                reference operator*() const { return *_map->_slots[_map->_active_indices[_pos]]._entry; }
                pointer operator->() const { return std::addressof(operator*()); }
                ConstIterator &operator++() { ++_pos; return *this; }
                ConstIterator operator++(int) { ConstIterator copy = *this; ++_pos; return copy; }
                bool operator==(const ConstIterator &other) const { return _map == other._map && _pos == other._pos; }
                bool operator!=(const ConstIterator &other) const { return !(*this == other); }

            private:
                const StateMap *_map = nullptr;
                size_t _pos = 0u;
            };

            StateMap() = default;
            explicit StateMap(size_t initial_capacity) { Reserve(initial_capacity); }
            size_t size() const { return _active_indices.size(); }
            bool empty() const { return _active_indices.empty(); }
            Iterator begin() { return Iterator(this, 0u); }
            Iterator end() { return Iterator(this, size()); }
            ConstIterator begin() const { return ConstIterator(this, 0u); }
            ConstIterator end() const { return ConstIterator(this, size()); }
            ConstIterator cbegin() const { return begin(); }
            ConstIterator cend() const { return end(); }
            bool contains(ResourceStateId id) const { return FindSlot(id) != kMissingSlot; }
            Iterator find(ResourceStateId id)
            {
                const size_t index = FindSlot(id);
                return Iterator(this, index == kMissingSlot ? size() : _slots[index]._active_pos);
            }
            ConstIterator find(ResourceStateId id) const
            {
                const size_t index = FindSlot(id);
                return ConstIterator(this, index == kMissingSlot ? size() : _slots[index]._active_pos);
            }
            ResourceState &at(ResourceStateId id)
            {
                auto it = find(id);
                if (it == end()) throw std::out_of_range("ResourceStateId not present in queue state map");
                return it->second;
            }
            const ResourceState &at(ResourceStateId id) const
            {
                auto it = find(id);
                if (it == end()) throw std::out_of_range("ResourceStateId not present in queue state map");
                return it->second;
            }
            std::pair<Iterator, bool> emplace(ResourceStateId id, ResourceState value)
            {
                return Insert(id, std::move(value));
            }
            template<typename... Args>
            std::pair<Iterator, bool> try_emplace(ResourceStateId id, Args &&...args)
            {
                if (FindSlot(id) != kMissingSlot) return {find(id), false};
                return Insert(id, ResourceState(std::forward<Args>(args)...));
            }
            size_t erase(ResourceStateId id)
            {
                const size_t index = FindSlot(id);
                if (index == kMissingSlot) return 0u;
                auto &slot = _slots[index];
                const u32 active_pos = slot._active_pos;
                const u32 moved_index = _active_indices.back();
                if (active_pos + 1u != _active_indices.size())
                {
                    _active_indices[active_pos] = moved_index;
                    _slots[moved_index]._active_pos = active_pos;
                }
                _active_indices.pop_back();
                slot._entry.reset();
                slot._tag = kTombstone;
                ++_tombstone_count;
                return 1u;
            }
            void clear() noexcept
            {
                for (auto &slot : _slots)
                {
                    slot._entry.reset();
                    slot._tag = kEmpty;
                }
                _active_indices.clear();
                _tombstone_count = 0u;
            }
            void Reserve(size_t entry_count)
            {
                _active_indices.reserve(entry_count);
                const size_t capacity = CapacityFor(entry_count);
                const bool has_capacity = capacity <= _slots.size() &&
                    (entry_count + _tombstone_count) * 10u < _slots.size() * 7u;
                if (has_capacity && _tombstone_count <= _slots.size() / 4u) return;
                Vector<Slot> new_slots(capacity);
                Vector<u32> new_active_indices;
                new_active_indices.reserve(entry_count);
                for (const u32 old_index : _active_indices)
                {
                    auto &old_slot = _slots[old_index];
                    const size_t new_index = FindEmptySlot(new_slots, old_slot._entry->first);
                    new_slots[new_index]._tag = kOccupied;
                    new_slots[new_index]._active_pos = static_cast<u32>(new_active_indices.size());
                    new_slots[new_index]._entry.emplace(std::move(*old_slot._entry));
                    new_active_indices.push_back(static_cast<u32>(new_index));
                }
                _slots = std::move(new_slots);
                _active_indices = std::move(new_active_indices);
                _tombstone_count = 0u;
            }

        private:
            static constexpr u8 kEmpty = 0u;
            static constexpr u8 kOccupied = 1u;
            static constexpr u8 kTombstone = 2u;
            static constexpr size_t kMissingSlot = std::numeric_limits<size_t>::max();
            static size_t CapacityFor(size_t entry_count)
            {
                if (entry_count == 0u) return 0u;
                size_t capacity = 8u;
                while (entry_count * 10u >= capacity * 7u) capacity *= 2u;
                return capacity;
            }
            static size_t FindEmptySlot(Vector<Slot> &slots, ResourceStateId id)
            {
                size_t index = ResourceStateIdHash{}(id) & (slots.size() - 1u);
                while (slots[index]._tag == kOccupied) index = (index + 1u) & (slots.size() - 1u);
                return index;
            }
            size_t FindSlot(ResourceStateId id) const
            {
                if (_slots.empty()) return kMissingSlot;
                size_t index = ResourceStateIdHash{}(id) & (_slots.size() - 1u);
                for (size_t probes = 0u; probes < _slots.size(); ++probes)
                {
                    const auto &slot = _slots[index];
                    if (slot._tag == kEmpty) return kMissingSlot;
                    if (slot._tag == kOccupied && slot._entry->first == id) return index;
                    index = (index + 1u) & (_slots.size() - 1u);
                }
                return kMissingSlot;
            }
            std::pair<Iterator, bool> Insert(ResourceStateId id, ResourceState value)
            {
                if (const size_t index = FindSlot(id); index != kMissingSlot)
                    return {Iterator(this, _slots[index]._active_pos), false};
                if (_slots.empty() || (size() + _tombstone_count + 1u) * 10u >= _slots.size() * 7u)
                    Reserve(size() + 1u);
                size_t index = ResourceStateIdHash{}(id) & (_slots.size() - 1u);
                size_t first_tombstone = kMissingSlot;
                while (_slots[index]._tag != kEmpty)
                {
                    if (_slots[index]._tag == kTombstone && first_tombstone == kMissingSlot) first_tombstone = index;
                    index = (index + 1u) & (_slots.size() - 1u);
                }
                if (first_tombstone != kMissingSlot) { index = first_tombstone; --_tombstone_count; }
                _active_indices.push_back(static_cast<u32>(index));
                auto &slot = _slots[index];
                slot._active_pos = static_cast<u32>(_active_indices.size() - 1u);
                slot._entry.emplace(id, std::move(value));
                slot._tag = kOccupied;
                return {Iterator(this, slot._active_pos), true};
            }

            Vector<Slot> _slots;
            Vector<u32> _active_indices;
            size_t _tombstone_count = 0u;
        };

        D3DQueueResourceStateTracker();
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

        using LazyCommandBufferGetter = D3DCommandBuffer &(*)(void *);
        bool ResolveInitialBarriers(D3DCommandBuffer &command_buffer,
                                     const D3DResourceStateTracker &command_state_tracker);
        bool ResolveInitialBarriers(LazyCommandBufferGetter ensure_command_buffer, void *user_data,
                                     const D3DResourceStateTracker &command_state_tracker);
        template<typename Fn>
        bool ResolveInitialBarriersLazy(Fn &&ensure_command_buffer,
                                        const D3DResourceStateTracker &command_state_tracker)
        {
            using FnType = std::remove_reference_t<Fn>;
            return ResolveInitialBarriers(
                [](void *ctx) -> D3DCommandBuffer & { return (*static_cast<FnType *>(ctx))(); },
                const_cast<void *>(static_cast<const void *>(std::addressof(ensure_command_buffer))),
                command_state_tracker);
        }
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
