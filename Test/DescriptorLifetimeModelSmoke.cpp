#include "RHI/DX12/DescriptorLifetime.h"
#include <array>
#include <iostream>
#include <random>
#include <string>

using Ailu::RHI::DX12::DescriptorLifetime;
namespace
{
    void Require(bool value, const char *message)
    {
        if (!value) throw std::runtime_error(message);
    }
    template<class Function> void RequireFailure(Function function)
    {
        bool failed = false;
        try { function(); } catch (const std::exception &) { failed = true; }
        Require(failed, "Unsafe operation was accepted");
    }
    void Submit(DescriptorLifetime &ring, const DescriptorLifetime::OwnerRef &owner, uint64_t fence)
    {
        ring.MarkExecuting(owner);
        ring.Submit(owner, fence);
    }
    void CheckCases()
    {
        DescriptorLifetime ring(8u);
        auto a = ring.Begin(), b = ring.Begin();
        Require(ring.Reserve(a, 6u, 100u) == 0u, "DESC-01: wrong A interval");
        RequireFailure([&] { ring.Reserve(b, 4u, 100u); });
        Require(ring.Used() == 6u, "DESC-01: failed reservation changed occupancy");
        Require(ring.Reserve(b, 2u, 100u) == 6u, "DESC-02: wrong B interval");
        Submit(ring, b, 101u);
        ring.Collect(101u);
        Require(ring.Used() == 8u, "DESC-02: B completion reclaimed recording-owned A");
        RequireFailure([&] { ring.Reserve(a, 1u, 101u); });
        const auto pending = ring.SnapshotUsers();
        Require(!pending.IsComplete(999u), "Bindless retirement ignored a recording owner");
        ring.Cancel(a);
        ring.Collect(101u);
        Require(ring.Used() == 0u && pending.IsComplete(101u), "DESC-04: cancellation failed");
        auto c = ring.Begin();
        Require(ring.Reserve(c, 8u, 101u) == 0u, "DESC-04: canceled range cannot be reused");
        ring.Cancel(c);
        ring.Collect(101u);

        // Independent copies of one staging SRV belong to different command lists.
        a = ring.Begin(); b = ring.Begin();
        const auto a_begin = ring.Reserve(a, 1u, 101u);
        const auto b_begin = ring.Reserve(b, 1u, 101u);
        Require(a_begin != b_begin, "DESC-03: cross-list alias");
        Submit(ring, a, 102u);
        ring.Collect(102u);
        Require(ring.Used() == 1u, "DESC-03: B lost its descriptor");
        const auto retirement = ring.SnapshotUsers();
        Submit(ring, b, 103u);
        Require(!retirement.IsComplete(102u) && retirement.IsComplete(103u), "Bindless fence union is incomplete");
        ring.Collect(103u);

        auto ui = ring.Begin(), command = ring.Begin();
        ring.Reserve(ui, 2u, 103u);
        ring.Adopt(ui, command);
        ring.Cancel(ui);
        RequireFailure([&] { ring.Reserve(ui, 1u, 103u); });
        ring.Collect(999u);
        Require(ring.Used() == 2u, "Adopted UI slots lost their command owner");
        Submit(ring, command, 104u);
        ring.Collect(104u);
        Require(ring.Used() == 0u, "Adopted UI slots failed to retire");

        auto failed = ring.Begin();
        ring.Reserve(failed, 2u, 104u);
        ring.MarkExecuting(failed);
        ring.Cancel(failed);
        ring.Collect(UINT64_MAX);
        Require(ring.Used() == 2u, "Execute/Signal failure prematurely reclaimed descriptors");
        RequireFailure([&] { ring.ResetCapacity(4u, UINT64_MAX); });
        RequireFailure([&] { ring.Reserve({}, 1u, 0u); });
        auto invalid = ring.Begin();
        RequireFailure([&] { ring.Reserve(invalid, 0u, 0u); });
        RequireFailure([&] { ring.Reserve(invalid, UINT32_MAX, 0u); });
        ring.Cancel(invalid);
        std::cout << "DESC-01/02/03/04/07/08 model cases PASS; failed signal stays pinned\n";
    }

    void CheckRandomOracle()
    {
        // Oracle stores the actual live user of each physical slot, independently of ring head/tail.
        constexpr uint32_t kCapacity = 8u;
        DescriptorLifetime ring(kCapacity);
        struct User { DescriptorLifetime::OwnerRef _owner; uint64_t _fence = 0u; bool _canceled = false; };
        std::vector<User> users;
        std::vector<size_t> active;
        std::array<size_t, kCapacity> slots;
        slots.fill(SIZE_MAX);
        std::mt19937 random(17u);
        uint64_t next_fence = 0u, completed = 0u;
        uint32_t allocations = 0u, failures = 0u;
        for (uint32_t step = 0u; step < 50000u; ++step)
        {
            if (active.empty() || random() % 4u == 0u)
            {
                active.push_back(users.size());
                users.push_back({ring.Begin()});
            }
            const size_t active_index = random() % active.size();
            auto &user = users[active[active_index]];
            if (!user._canceled && user._fence == 0u)
            {
                const auto operation = random() % 3u;
                if (operation == 0u)
                {
                    const uint32_t count = 1u + random() % 6u;
                    try
                    {
                        const auto begin = ring.Reserve(user._owner, count, completed);
                        Require(begin + count <= kCapacity, "Oracle: allocation crosses heap end");
                        for (uint32_t slot = begin; slot < begin + count; ++slot)
                        {
                            if (slots[slot] != SIZE_MAX)
                            {
                                const auto &previous = users[slots[slot]];
                                Require(previous._canceled || (previous._fence != 0u && previous._fence <= completed), "Oracle: live slot overwritten");
                            }
                            slots[slot] = static_cast<size_t>(&user - users.data());
                        }
                        ++allocations;
                    }
                    catch (const std::runtime_error &error)
                    {
                        if (std::string(error.what()).find("CapacityExceeded") == std::string::npos) throw;
                        ++failures;
                    }
                }
                else
                {
                    if (operation == 1u) { user._fence = ++next_fence; Submit(ring, user._owner, user._fence); }
                    else { user._canceled = true; ring.Cancel(user._owner); }
                    active[active_index] = active.back();
                    active.pop_back();
                }
            }
            if (random() % 3u == 0u) completed = next_fence;
            ring.Collect(completed);
            Require(ring.Used() <= kCapacity, "Oracle: capacity exceeded");
        }
        for (auto &user : users) if (!user._canceled && user._fence == 0u) ring.Cancel(user._owner);
        ring.Collect(next_fence);
        Require(ring.Used() == 0u && ring.RecordingCount() == 0u, "DESC-08: canceled owners leaked");
        Require(allocations > 1000u && failures > 0u, "Oracle did not exercise allocation and overflow");
        std::cout << "seed=17 steps=50000 allocations=" << allocations << " controlled_overflows=" << failures << " oracle=PASS\n";
    }

    void CheckSharedReservations()
    {
        DescriptorLifetime ring(8u);
        auto a = ring.Begin(), b = ring.Begin();
        ring.Reserve(a, 6u, 0u);
        auto lease = ring.Reservations().back();
        ring.Retain(b, lease);
        Submit(ring, a, 1u);
        ring.Collect(1u);
        Require(ring.Used() == 6u, "Shared SRV lost its recording-owned B reference");
        ring.Cancel(b); ring.Collect(1u);
        Require(ring.Used() == 0u, "Shared SRV failed to retire after the final cancellation");
        auto expired_user = ring.Begin();
        RequireFailure([&] { ring.Retain(expired_user, lease); });
        ring.Cancel(expired_user);

        a = ring.Begin(); b = ring.Begin();
        ring.Reserve(a, 4u, 1u);
        lease = ring.Reservations().back(); ring.Retain(b, lease);
        Submit(ring, b, 2u); ring.Collect(2u);
        Require(ring.Used() == 4u, "Reverse submit reclaimed shared A");
        Submit(ring, a, 3u); ring.Collect(2u);
        Require(ring.Used() == 4u, "Shared reservation ignored the later use fence");
        ring.Collect(3u);
        Require(ring.Used() == 0u, "Shared reservation did not honor the fence union");

        auto ui = ring.Begin(), command = ring.Begin();
        ring.Reserve(ui, 2u, 3u);
        lease = ring.Reservations().back(); ring.Retain(command, lease);
        ring.Adopt(ui, command); ring.Cancel(ui);
        Submit(ring, command, 4u); ring.Collect(3u);
        Require(ring.Used() == 2u, "Adoption lost a duplicate shared reservation claim");
        ring.Collect(4u);
        Require(ring.Used() == 0u, "Adoption leaked a duplicate shared claim");

        auto prepared = ring.Begin();
        const auto snapshot = ring.SnapshotUsers();
        ring.Cancel(prepared);
        auto replacement = ring.Begin(prepared, 4u);
        Require(replacement.get() != prepared.get() && snapshot.IsComplete(4u), "Owner reuse mutated a retained retirement snapshot");
        ring.Cancel(replacement);
        std::cout << "Shared reservation: pending users, reverse submit, cancel, fence union, adoption and owner snapshot PASS\n";
    }
    void CheckStorageReuse()
    {
        DescriptorLifetime ring(8u);
        auto owner = ring.Begin();
        auto *original_owner = owner.get();
        ring.Reserve(owner, 4u, 0u);
        auto copy = ring.Reservations().back();
        auto *original_copy = copy.get();
        Submit(ring, owner, 1u); ring.Collect(1u);
        Require(owner.use_count() == 1u, "Cached recording node retained its own owner");
        owner = ring.Begin(owner, 1u);
        Require(owner.get() == original_owner, "Completed unique owner storage was not reused");
        ring.Reserve(owner, 4u, 1u, copy);
        Require(ring.Reservations().back().get() == original_copy && !copy->_retired, "Unique retired copy storage was not reused");
        for (uint32_t index = 0u; index < 20u; ++index) ring.Retain(owner, copy);
        Require(copy->_pending_users == 21u, "Growing claim storage lost a pending user");
        auto destination = ring.Begin();
        ring.Adopt(owner, destination); Submit(ring, destination, 2u); ring.Collect(2u);
        Require(copy->_retired && ring.Used() == 0u, "Growing/adopting claim storage leaked use claims");
        auto alias = copy;
        destination = ring.Begin(destination, 2u);
        ring.Reserve(destination, 4u, 2u, copy);
        Require(ring.Reservations().back().get() != original_copy && alias->_retired, "Reuse mutated an externally retained copy");
        ring.Cancel(destination); ring.Collect(2u);
        Require(ring.RecordingCount() == 0u && ring.Used() == 0u, "Storage reuse left active ownership");
        std::cout << "Storage reuse: owner node has no self-cycle; unique retired copy reuse; external alias isolation; claim growth/adoption PASS\n";
    }

    void CheckLazyCollection()
    {
        DescriptorLifetime ring(8u);
        auto a = ring.Begin();
        ring.Reserve(a, 1u, 0u);
        auto cached = ring.Reservations().back();
        Submit(ring, a, 1u);
        auto b = ring.Begin();
        Require(ring.Reserve(b, 1u, 1u) == 1u && !cached->_retired, "Unpressured allocation invalidated a reusable completed copy");
        ring.Retain(b, cached);
        Submit(ring, b, 2u); ring.Collect(2u);
        auto c = ring.Begin();
        Require(ring.Reserve(c, 8u, 2u) == 0u && ring.Used() == 8u, "Idle tail padding prevented a full-capacity reservation");
        ring.Cancel(c); ring.Collect(2u);
        c = ring.Begin();
        Require(ring.Reserve(c, 1u, 2u) == 0u, "Ring did not preserve the monotonic sequence after wrapping");
        ring.Cancel(c); ring.Collect(2u);
        std::cout << "Lazy collection: completed cache retained until pressure/boundary; monotonic cursor and idle full-capacity wrap PASS\n";
    }
}
int main()
{
    try { CheckCases(); CheckRandomOracle(); CheckSharedReservations(); CheckStorageReuse(); CheckLazyCollection(); return 0; }
    catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
