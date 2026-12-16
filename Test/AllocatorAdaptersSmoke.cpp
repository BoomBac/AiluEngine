// Include lightweight entry points first: they must not depend on Allocator.hpp or CoreMinimal include order.
#include <limits>
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/LinearMemoryResource.h"
#include "Framework/Common/ScratchAllocator.h"
#include "Framework/Core/Containers/AllocatorContainers.h"
#include "Framework/Core/SmartPtr.h"
#include "Render/FrameAllocator.h"
#include "Render/FrameMemoryResource.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <thread>

#ifdef AILU_ADAPTER_DLL_TEST
#include "Framework/Common/Log.h"
#endif

#ifndef AILU_ADAPTER_DLL_TEST
namespace Ailu
{
    u32 LinearAllocatorTestLeakReportCount();
    u32 LinearAllocatorTestNoLeakReportCount();
}// namespace Ailu
#endif

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;
    u32 s_checks = 0u;
    u32 s_failures = 0u;

    void Check(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
        {
            ++s_failures;
            std::cerr << "FAIL: " << message << '\n';
        }
    }

    template<typename Exception, typename Fn>
    void Throws(Fn &&fn, const char *message)
    {
        bool caught = false;
        try
        {
            fn();
        }
        catch (const Exception &)
        {
            caught = true;
        }
        Check(caught, message);
    }

    AllocatorGlobalSnapshot Snapshot()
    {
        AllocatorGlobalSnapshot snapshot;
        Allocator::Get().CaptureGlobalSnapshot(snapshot);
        return snapshot;
    }

    struct alignas(256) AlignedValue
    {
        u64 _value = 0u;
    };
    struct alignas(8192) LargeAlignedValue
    {
        u64 _value = 0u;
    };
    struct TrackedValue
    {
        inline static i32 s_live = 0;
        i32 _value;
        explicit TrackedValue(i32 value = 0) : _value(value) { ++s_live; }
        TrackedValue(const TrackedValue &other) : _value(other._value) { ++s_live; }
        TrackedValue(TrackedValue &&other) noexcept : _value(other._value) { ++s_live; }
        TrackedValue &operator=(const TrackedValue &) = default;
        ~TrackedValue() { --s_live; }
    };
    struct ThrowingValue
    {
        ThrowingValue() { throw std::runtime_error("intentional constructor failure"); }
    };
    struct Hash
    {
        std::size_t operator()(i32 value) const noexcept { return static_cast<std::size_t>(value * 17); }
    };

    void TestHeap()
    {
        using Tagged = HeapAllocator<u64, EMemoryTag::kAsset>;
        using Rebound = std::allocator_traits<Tagged>::rebind_alloc<AlignedValue>;
        static_assert(std::is_same_v<Rebound, HeapAllocator<AlignedValue, EMemoryTag::kAsset>>);
        static_assert(std::allocator_traits<Tagged>::is_always_equal::value);
        static_assert(std::allocator_traits<Tagged>::propagate_on_container_move_assignment::value);
        static_assert(Tagged{} == HeapAllocator<char, EMemoryTag::kAsset>{});
        static_assert(Tagged{} != HeapAllocator<char, EMemoryTag::kRenderer>{});
        static_assert(std::is_nothrow_constructible_v<Rebound, Tagged>);
        const auto baseline = Snapshot();
        Allocator::Get().ClearMemoryDebugEvents();
        {
            Tagged allocator;
            Check(allocator.allocate(0u) == nullptr, "zero count does not allocate");
            allocator.deallocate(nullptr, 0u);
            Throws<std::bad_array_new_length>([&] { (void) allocator.allocate(allocator.max_size() + 1u); }, "oversize count throws before multiplication");
            Throws<std::bad_array_new_length>([&] { (void) allocator.allocate((std::numeric_limits<std::size_t>::max)()); },
                                              "byte multiplication overflow rejected");
            Throws<std::bad_alloc>([] { (void) Memory::AllocateHeap(1u, 65536u, EMemoryTag::kAsset); },
                                   "unsupported backend alignment throws without assertion");
            HeapVector<AlignedValue, EMemoryTag::kAsset> aligned(3u);
            HeapVector<LargeAlignedValue, EMemoryTag::kAsset> large_aligned(2u);
            Check(reinterpret_cast<uintptr_t>(aligned.data()) % alignof(AlignedValue) == 0u, "vector over-alignment honored");
            Check(reinterpret_cast<uintptr_t>(large_aligned.data()) % alignof(LargeAlignedValue) == 0u, "large system allocation over-alignment honored");
            // Construct/destroy through traits, rather than through the storage allocator itself.
            Rebound rebound(allocator);
            auto *raw = std::allocator_traits<Rebound>::allocate(rebound, 1u);
            std::allocator_traits<Rebound>::construct(rebound, raw);
            std::allocator_traits<Rebound>::destroy(rebound, raw);
            std::allocator_traits<Rebound>::deallocate(rebound, raw, 1u);
            HeapVector<TrackedValue, EMemoryTag::kAsset> values;
            for (i32 index = 0; index < 150; ++index) values.emplace_back(index);
            auto copied = values;
            auto moved = std::move(copied);
            Check(moved.size() == 150u && moved.back()._value == 149, "vector growth/copy/move preserves values");
            copied = moved;
            moved = std::move(values);
            moved.swap(copied);
            Check(moved.front()._value == 0 && TrackedValue::s_live == 300, "vector assignment/swap maintains object lifetime");

            HeapMap<i32, i32, EMemoryTag::kAsset, std::greater<i32>> ordered;
            HeapHashMap<i32, i32, EMemoryTag::kAsset, Hash> hashed;
            HeapSet<i32, EMemoryTag::kAsset, std::greater<i32>> ordered_set;
            HeapHashSet<i32, EMemoryTag::kAsset, Hash> hashed_set;
            for (i32 index = 0; index < 96; ++index)
            {
                ordered.emplace(index, index * 2);
                hashed.emplace(index, index * 3);
                ordered_set.emplace(index);
                hashed_set.emplace(index);
            }
            auto ordered_copy = ordered;
            auto hash_copy = hashed;
            auto set_copy = ordered_set;
            auto hash_set_copy = hashed_set;
            ordered = std::move(ordered_copy);
            hashed = std::move(hash_copy);
            ordered_set = std::move(set_copy);
            hashed_set = std::move(hash_set_copy);
            Check(ordered.begin()->first == 95 && *ordered_set.begin() == 95, "custom comparator supported");
            Check(hashed.at(37) == 111 && hashed_set.contains(37), "custom hash containers survive copy/move and node rebind");
            Check(ordered.erase(12) == 1u && hashed_set.erase(12) == 1u, "node erasure releases correctly");
        }
        Check(TrackedValue::s_live == 0, "all heap container elements destroyed");
        Check(Snapshot()._requested_bytes == baseline._requested_bytes, "heap containers return all requested bytes");
        Vector<MemoryDebugEvent> events;
        Allocator::Get().CaptureRecentEvents(events, kMemoryDebugEventCapacity);
        u32 allocations = 0u, frees = 0u;
        for (const auto &event: events)
        {
            if (event._type != EMemoryEventType::kAllocate && event._type != EMemoryEventType::kFree) continue;
            Check(event._tag != nullptr && std::strcmp(event._tag, "Asset") == 0, "all rebound allocations/free events retain Asset tag");
            if (event._type == EMemoryEventType::kAllocate) ++allocations;
            else
                ++frees;
        }
        Check(allocations > 0u && allocations == frees, "tagged allocation/free totals balance in Debug and optimized builds");
    }

    void TestRef()
    {
        const auto baseline = Snapshot();
        Weak<TrackedValue> weak;
        {
            auto value = MakeTaggedRef<TrackedValue, EMemoryTag::kRenderer>(42);
            weak = value;
            const auto owned = Snapshot();
            Check(owned._total_allocation_count == baseline._total_allocation_count + 1u, "allocate_shared uses one object/control-block allocation");
            Check(value->_value == 42 && value.use_count() == 1, "tagged Ref constructs object and preserves shared_ptr type");
            Vector<MemoryDebugEvent> events;
            Allocator::Get().CaptureRecentEvents(events, 1u);
            Check(!events.empty() && events.back()._tag != nullptr && std::strcmp(events.back()._tag, "Renderer") == 0,
                  "shared control-block rebind preserves Renderer tag in event telemetry");
            auto copy = value;
            auto moved = std::move(copy);
            Check(moved.use_count() == 2 && !copy, "Ref copy/move reference counts correct");
#ifdef _DEBUG
            Vector<AllocatorAllocationSnapshot> active;
            Allocator::Get().CaptureActiveAllocations(active);
            Check(std::any_of(active.begin(), active.end(),
                              [](const auto &entry) { return entry._tag != nullptr && std::strcmp(entry._tag, "Renderer") == 0; }),
                  "Debug control block records Renderer tag");
#endif
        }
        Check(weak.expired() && TrackedValue::s_live == 0, "last shared owner destroys object while weak owner remains");
        Check(Snapshot()._requested_bytes > baseline._requested_bytes, "weak owner retains tagged control-block storage");
        weak.reset();
        Check(Snapshot()._requested_bytes == baseline._requested_bytes, "last weak owner returns control-block storage");
        Throws<std::runtime_error>([] { (void) MakeTaggedRef<ThrowingValue, EMemoryTag::kRenderer>(); }, "constructor exception propagates");
        Check(Snapshot()._requested_bytes == baseline._requested_bytes, "constructor exception frees shared allocation");
        {
            auto value = MakeTaggedRef<AlignedValue, EMemoryTag::kRenderer>();
            Check(reinterpret_cast<uintptr_t>(value.get()) % alignof(AlignedValue) == 0u, "allocate_shared honors over-aligned object");
            HeapVector<u64, EMemoryTag::kAsset> remote(100u, 7u);
            std::atomic<bool> correct = false;
            std::thread worker(
                    [owned = std::move(remote), shared = std::move(value), &correct]() mutable
                    {
                        correct.store(owned.back() == 7u && shared.use_count() == 1);
                        owned.clear();
                        shared.reset();
                    });
            worker.join();
            Check(correct.load(), "ownership and deallocation can transfer to a joined thread");
        }
        Check(Snapshot()._requested_bytes == baseline._requested_bytes, "remote release returns all storage");
        const auto before_default = Snapshot();
        {
            auto value = MakeRef<i32>(9);
            Check(*value == 9, "existing MakeRef still works");
        }
        Check(Snapshot()._total_allocation_count == before_default._total_allocation_count, "existing MakeRef keeps CRT allocation behavior");
    }

    void TestLinearResource()
    {
        LinearAllocator allocator(4096u);
        LinearMemoryResource resource(allocator), other(allocator);
        Check(resource.is_equal(resource) && !resource.is_equal(other) && !other.is_equal(resource), "resource identity is conservative and symmetric");
        Check(!resource.is_equal(*std::pmr::new_delete_resource()), "unrelated PMR resource is incompatible");
        for (std::size_t alignment: {1u, 8u, 64u, 256u, 4096u})
        {
            void *memory = resource.allocate(31u, alignment);
            Check(reinterpret_cast<uintptr_t>(memory) % alignment == 0u, "linear PMR requested alignment honored");
            const auto used = allocator.UsedSize();
            std::memset(memory, 0x5a, 31u);
            resource.deallocate(memory, 31u, alignment);
            Check(allocator.UsedSize() == used && *static_cast<u8 *>(memory) == 0x5a, "PMR deallocate retains storage until reset/rewind");
        }
        Check(resource.allocate(0u, 16u) != nullptr, "PMR zero-byte request succeeds");
        const auto used = allocator.UsedSize();
        Throws<std::bad_alloc>([&] { (void) resource.allocate((std::numeric_limits<std::size_t>::max)(), 16u); }, "PMR impossible size throws bad_alloc");
        Check(allocator.UsedSize() == used, "failed PMR allocation leaves allocator unchanged");
        allocator.Reset();
        {
            ScratchScope scope(allocator);
            ScratchVector<std::pmr::vector<u64>> nested(scope.Resource());
            nested.emplace_back();
            nested.back().resize(100u, 5u);
            ScratchHashMap<u32, std::pmr::string> names(scope.Resource());
            names.try_emplace(17u, 200u, 'x');
            Check(nested.back().get_allocator().resource() == scope.Resource(), "nested PMR vector inherits resource");
            Check(names.at(17u).get_allocator().resource() == scope.Resource(), "nested mapped PMR string inherits resource");
            Check(names.at(17u).size() == 200u && nested.back().back() == 5u, "nested resource-backed contents valid");
            const auto outer_used = allocator.UsedSize();
            {
                ScratchScope inner(allocator);
                Check(!scope.Resource()->is_equal(*inner.Resource()), "nested scopes have distinct resource identity");
                ScratchVector<TrackedValue> values(inner.Resource());
                for (i32 index = 0; index < 20; ++index) values.emplace_back(index);
            }
            Check(TrackedValue::s_live == 0 && allocator.UsedSize() == outer_used, "nested containers destruct before inner scope rewind");
        }
        Check(allocator.UsedSize() == 0u, "outer scope rewinds all nested allocations");
        {
            std::pmr::monotonic_buffer_resource default_resource;
            auto *previous = std::pmr::set_default_resource(&default_resource);
            {
                ScratchVector<u64> source(&resource);
                source.assign(20u, 42u);
                auto copy = source;
                Check(copy.get_allocator().resource() == &default_resource, "plain PMR copy selects default resource");
                ScratchVector<u64> explicit_copy(source, &other);
                Check(explicit_copy.get_allocator().resource() == &other, "explicit PMR copy uses requested resource");
                auto moved = std::move(source);
                Check(moved.get_allocator().resource() == &resource, "move construction retains source resource");
                ScratchVector<u64> destination(&other);
                destination = std::move(moved);
                Check(destination.get_allocator().resource() == &other && destination.back() == 42u, "move assignment keeps unequal destination resource");
                explicit_copy.swap(destination);// Only equal resources may be swapped.
                Check(destination.size() == 20u, "equal-resource swap preserves contents");
            }
            std::pmr::set_default_resource(previous);
        }
        allocator.Reset();
    }

    void TestWarmScratch()
    {
        auto &allocator = GetThreadScratchAllocator();
        const auto used = allocator.UsedSize();
        const auto batch = [&]
        {
            ScratchScope scope(allocator);
            ScratchHashMap<u32, std::pmr::vector<u64>> data(scope.Resource());
            for (u32 index = 0u; index < 32u; ++index) data[index].resize(16u, index);
        };
        batch();
        const auto baseline = Snapshot();
        const auto growth = allocator.PageGrowthCount();
        for (u32 index = 0u; index < 1000u; ++index) batch();
        Check(Snapshot()._total_allocation_count == baseline._total_allocation_count, "warm nested scratch containers create no general allocation records");
        Check(allocator.PageGrowthCount() == growth && allocator.UsedSize() == used, "warm nested scratch containers reuse pages and rewind");
        Check(ShutdownThreadScratchAllocator(), "scratch resources retired before thread allocator shutdown");
    }

    void TestFrameResource()
    {
        FrameAllocator allocator(4096u);
        FrameMemoryResource resource(allocator), other(allocator);
        Check(resource.is_equal(resource) && !resource.is_equal(other), "frame resources use identity equality");
        {
            FrameHashMap<u32, std::pmr::vector<u64>> data(&resource);
            data[9u].resize(20u, 3u);
            FrameVector<AlignedValue> aligned(&resource);
            aligned.resize(2u);
            Check(data[9u].get_allocator().resource() == &resource, "nested frame allocation uses frame resource");
            Check(reinterpret_cast<uintptr_t>(aligned.data()) % alignof(AlignedValue) == 0u, "frame PMR over-alignment honored");
        }
        Check(allocator.UsedSize() > 0u, "frame container destructors do not reset slot allocator");
        allocator.NewFrame(1u);
        Check(allocator.UsedSize() == 0u, "owner NewFrame resets retired slot storage");
        std::array<std::thread, 4> workers;
        std::atomic<bool> correct = true;
        for (auto &worker: workers)
            worker = std::thread(
                    [&]
                    {
                        FrameVector<u64> values(&resource);
                        for (u64 index = 0u; index < 1000u; ++index) values.push_back(index);
                        if (values.back() != 999u) correct.store(false);
                    });
        for (auto &worker: workers) worker.join();
        Check(correct.load() && allocator.UsedSize() > 0u, "concurrent frame allocations use synchronized FrameAllocator entry point");
        allocator.Reset();// Test-owned allocator; all CPU consumers have joined and there is no GPU work.
        Check(allocator.UsedSize() == 0u, "frame storage resets only after consumers retire");
        Throws<std::bad_alloc>([&] { (void) resource.allocate((std::numeric_limits<std::size_t>::max)(), 16u); }, "frame PMR invalid size throws");
    }
}// namespace

int main()
{
#ifdef AILU_ADAPTER_DLL_TEST
    LogMgr::Init();
#endif
    Allocator::Init();
    AllocatorTelemetryStats baseline;
    Allocator::Get().CaptureTelemetryStats(baseline);
#if defined(AILU_ADAPTER_DLL_TEST) && defined(_DEBUG)
    Vector<AllocatorAllocationSnapshot> baseline_allocations;
    Allocator::Get().CaptureActiveAllocations(baseline_allocations);
    std::cout << "Engine DLL baseline bytes=" << baseline._requested_bytes.value_or(0u) << " active=" << baseline_allocations.size() << '\n';
    for (std::size_t index = 0u; index < (std::min) (baseline_allocations.size(), std::size_t{4u}); ++index)
    {
        const auto &entry = baseline_allocations[index];
        std::cout << "baseline allocation: bytes=" << entry._requested_size << " file=" << (entry._file != nullptr ? entry._file : "unknown") << '\n';
    }
#endif
    try
    {
        TestHeap();
        TestRef();
        TestLinearResource();
        TestWarmScratch();
        TestFrameResource();
        AllocatorTelemetryStats stats;
        Allocator::Get().CaptureTelemetryStats(stats);
        Check(stats._available && stats._requested_bytes == baseline._requested_bytes, "final basic telemetry returns to host baseline");
        Check(stats._total_allocation_count.value_or(0u) - baseline._total_allocation_count.value_or(0u) ==
                      stats._total_free_count.value_or(0u) - baseline._total_free_count.value_or(0u),
              "all adapter backing and heap allocations have matching frees");
#ifdef _DEBUG
        Check(stats._detailed_tracking_available && stats._active_allocation_count == baseline._active_allocation_count,
              "Debug tracking returns to host baseline");
#else
        Check(!stats._detailed_tracking_available && stats._active_allocation_count == baseline._active_allocation_count, "optimized basic telemetry balanced");
#endif
#if defined(AILU_ADAPTER_DLL_TEST) && defined(_DEBUG)
        Vector<AllocatorAllocationSnapshot> final_allocations;
        Allocator::Get().CaptureActiveAllocations(final_allocations);
        Check(final_allocations.size() == baseline_allocations.size() &&
                      std::all_of(baseline_allocations.begin(), baseline_allocations.end(),
                                  [&](const auto &expected)
                                  {
                                      return std::any_of(
                                              final_allocations.begin(), final_allocations.end(), [&](const auto &actual)
                                              { return expected._address == actual._address && expected._requested_size == actual._requested_size; });
                                  }),
              "DLL host retains exactly the original live allocations, with no adapter allocation left behind");
#endif
    }
    catch (const std::exception &error)
    {
        ++s_failures;
        std::cerr << "Unexpected exception: " << error.what() << '\n';
    }
#ifdef AILU_ADAPTER_DLL_TEST
    // This minimal consumer does not own the Engine DLL's pre-main reflection registrations/allocator lifetime.
    // The standalone suite owns an isolated allocator and validates full shutdown/leak reporting below.
    LogMgr::Shutdown();
#else
    Allocator::Shutdown();
    Check(LinearAllocatorTestLeakReportCount() == 0u, "no allocator leak diagnostic");
#ifdef _DEBUG
    Check(LinearAllocatorTestNoLeakReportCount() == 1u, "Debug shutdown actually performed leak check");
#endif
#endif
    std::cout << "AllocatorAdaptersSmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures == 0u ? 0 : 1;
}
