#pragma once
#include <algorithm>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace Ailu::RHI::DX12
{
    // Internal CPU model. The descriptor allocator serializes every operation with its MainHeap mutex.
    class DescriptorLifetime
    {
    public:
        enum class Phase { kRecording, kExecuting, kSubmitted, kCanceled, kAdopted };
        struct Reservation;
        using ReservationRef = std::shared_ptr<Reservation>;
        struct Owner
        {
            uint64_t _id = 0u;
            uint64_t _fence = 0u;
            uint64_t _reservation_count = 0u;
            Phase _phase = Phase::kRecording;
            const DescriptorLifetime *_domain = nullptr;
            std::shared_ptr<Owner> _parent;
            // The ring owns each reservation until all claims are returned and its last fence completes.
            std::vector<Reservation *> _reservations; // Reusable storage; only the first _reservation_count entries are active.
        };
        using OwnerRef = std::shared_ptr<Owner>;
        struct Retirement
        {
            uint64_t _fence = 0u;
            std::vector<OwnerRef> _users;

            bool IsComplete(uint64_t completed) const
            {
                return _fence <= completed && std::all_of(_users.begin(), _users.end(),
                    [completed](const auto &owner) { return IsCompleteOwner(owner, completed); });
            }
        };
        struct Reservation
        {
            uint64_t _end = 0u;
            uint64_t _pending_users = 0u;
            uint64_t _last_use_fence = 0u;
            const DescriptorLifetime *_domain = nullptr;
            bool _retired = false;
        };

        explicit DescriptorLifetime(uint32_t capacity) : _capacity(capacity)
        {
            if (capacity == 0u) throw std::invalid_argument("Descriptor ring capacity must be positive");
        }

        OwnerRef Begin(const OwnerRef &reusable = {}, uint64_t completed = 0u)
        {
            if (_next_owner == std::numeric_limits<uint64_t>::max()) throw std::overflow_error("Descriptor owner ID exhausted");
            auto owner = reusable && reusable.use_count() == 1u && reusable->_domain == this && !reusable->_parent &&
                IsCompleteOwner(reusable, completed) ? reusable : std::make_shared<Owner>();
            owner->_fence = owner->_reservation_count = 0u;
            owner->_phase = Phase::kRecording;
            owner->_id = ++_next_owner;
            owner->_domain = this;
            _recordings.emplace(owner->_id, owner);
            return owner;
        }

        uint32_t Reserve(const OwnerRef &owner, uint32_t count, uint64_t completed)
        {
            RequireRecording(owner);
            if (count == 0u || count > _capacity) throw std::invalid_argument("Descriptor count outside ring capacity");
            Collect(completed);
            if (_reservations.empty()) _head = _tail = 0u;
            const uint64_t offset = _head % _capacity;
            const uint64_t padding = count > _capacity - offset ? _capacity - offset : 0u;
            const uint64_t required = padding + count;
            if (required > _capacity - Used())
            {
                ++_overflow;
                throw std::runtime_error("Descriptor ring CapacityExceeded: pending recording or GPU work owns the requested space");
            }
            if (_head > std::numeric_limits<uint64_t>::max() - required) throw std::overflow_error("Descriptor ring sequence exhausted");
            const auto begin = static_cast<uint32_t>((_head + padding) % _capacity);
            const uint64_t end = _head + required;
            auto reservation = std::make_shared<Reservation>();
            reservation->_end = end;
            reservation->_domain = this;
            Retain(owner, reservation);
            try { _reservations.push_back(reservation); }
            catch (...)
            {
                --owner->_reservation_count;
                --reservation->_pending_users;
                throw;
            }
            _head = end;
            _peak = std::max(_peak, Used());
            return begin;
        }

        void Retain(const OwnerRef &owner, const ReservationRef &reservation) { Retain(owner.get(), reservation.get()); }
        void Retain(Owner *owner, Reservation *copy)
        {
            auto &recording = RequireRecording(owner);
            if (copy == nullptr || copy->_domain != this || copy->_retired)
                throw std::logic_error("Cannot retain a retired or foreign GPU descriptor copy");
            const auto count = recording._reservation_count;
            if (count == recording._reservations.size()) recording._reservations.resize(std::max<size_t>(4u, count * 2u));
            recording._reservations.data()[count] = copy;
            ++copy->_pending_users;
            ++recording._reservation_count;
        }

        void MarkExecuting(const OwnerRef &owner)
        {
            RequireRecording(owner);
            owner->_phase = Phase::kExecuting;
        }

        void Submit(const OwnerRef &owner, uint64_t fence)
        {
            if (!owner || owner->_domain != this || owner->_parent || owner->_phase != Phase::kExecuting || fence == 0u)
                throw std::logic_error("Descriptor submission requires an executing owner and a real fence");
            _submitted += owner->_reservation_count;
            ReleaseClaims(owner, fence);
            owner->_fence = fence;
            owner->_phase = Phase::kSubmitted;
            _last_submitted = std::max(_last_submitted, fence);
            _recordings.erase(owner->_id);
        }

        void Cancel(const OwnerRef &owner)
        {
            // Executed-but-unsignaled work stays pinned, even when error cleanup drops its command buffer.
            if (!owner || owner->_domain != this || owner->_parent || owner->_phase != Phase::kRecording) return;
            ReleaseClaims(owner, 0u);
            owner->_phase = Phase::kCanceled;
            _recordings.erase(owner->_id);
            ++_canceled;
        }

        void Adopt(const OwnerRef &source, const OwnerRef &destination)
        {
            RequireRecording(source);
            RequireRecording(destination);
            if (source == destination) throw std::logic_error("Cannot adopt a descriptor owner into itself");
            const auto count = destination->_reservation_count + source->_reservation_count;
            if (destination->_reservations.size() < count) destination->_reservations.resize(count);
            if (source->_reservation_count != 0u)
                std::copy_n(source->_reservations.data(), source->_reservation_count,
                            destination->_reservations.data() + destination->_reservation_count);
            destination->_reservation_count = count;
            source->_reservation_count = 0u;
            source->_parent = destination;
            source->_phase = Phase::kAdopted;
            _recordings.erase(source->_id);
        }

        void Collect(uint64_t completed)
        {
            // Allocation order, never fence order: an unsubmitted front reservation blocks reuse.
            while (!_reservations.empty() && _reservations.front()->_pending_users == 0u && _reservations.front()->_last_use_fence <= completed)
            {
                _tail = _reservations.front()->_end;
                _reservations.front()->_retired = true;
                _reservations.pop_front();
                ++_retired;
            }
        }

        Retirement SnapshotUsers() const
        {
            Retirement retirement;
            retirement._fence = _last_submitted;
            retirement._users.reserve(_recordings.size());
            for (const auto &[id, owner] : _recordings) retirement._users.push_back(owner);
            return retirement;
        }

        void ResetCapacity(uint32_t capacity, uint64_t completed)
        {
            Collect(completed);
            if (capacity == 0u || !_reservations.empty() || !_recordings.empty())
                throw std::logic_error("Descriptor capacity override requires an idle, exclusively owned allocator");
            _capacity = capacity;
            _head = _tail = 0u;
        }

        uint64_t Used() const { return _head - _tail; }
        uint64_t Peak() const { return _peak; }
        uint64_t Overflow() const { return _overflow; }
        uint64_t Submitted() const { return _submitted; }
        uint64_t Canceled() const { return _canceled; }
        uint64_t Retired() const { return _retired; }
        size_t RecordingCount() const { return _recordings.size(); }
        size_t ReservationCount() const { return _reservations.size(); }
        const std::deque<ReservationRef> &Reservations() const { return _reservations; }

    private:
        static void ReleaseClaims(const OwnerRef &owner, uint64_t fence)
        {
            auto **claims = owner->_reservations.data();
            for (uint64_t index = 0u; index < owner->_reservation_count; ++index)
            {
                auto *reservation = claims[index];
                if (reservation->_pending_users == 0u) throw std::logic_error("Descriptor reservation use count underflow");
                --reservation->_pending_users;
                reservation->_last_use_fence = std::max(reservation->_last_use_fence, fence);
            }
            owner->_reservation_count = 0u;
        }
        Owner &RequireRecording(const OwnerRef &owner) const { return RequireRecording(owner.get()); }
        Owner &RequireRecording(Owner *recording) const
        {
            if (recording == nullptr || recording->_domain != this || recording->_phase != Phase::kRecording)
                throw std::logic_error("Descriptor allocation requires an active recording owner");
            return *recording;
        }
        static bool IsCompleteOwner(const OwnerRef &owner, uint64_t completed)
        {
            const Owner *effective = owner.get();
            while (effective->_parent) effective = effective->_parent.get();
            return effective->_phase == Phase::kCanceled || (effective->_phase == Phase::kSubmitted && effective->_fence <= completed);
        }

        uint32_t _capacity;
        uint64_t _next_owner = 0u, _head = 0u, _tail = 0u, _last_submitted = 0u;
        uint64_t _peak = 0u, _overflow = 0u, _submitted = 0u, _canceled = 0u, _retired = 0u;
        std::unordered_map<uint64_t, OwnerRef> _recordings;
        std::deque<ReservationRef> _reservations;
    };
}
