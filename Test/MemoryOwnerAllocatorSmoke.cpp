#include "Framework/Common/Allocator.hpp"
#include "Framework/Core/Containers/AllocatorContainers.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <thread>
#include <type_traits>

namespace
{
    using namespace Ailu;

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

    struct alignas(256) AlignedValue { u64 _value = 0u; };
    struct ThrowingValue
    {
        ThrowingValue() { throw std::runtime_error("intentional constructor failure"); }
    };
    struct TrackedValue
    {
        inline static i32 s_live = 0;
        i32 _value = 0;
        explicit TrackedValue(i32 value = 0) : _value(value) { ++s_live; }
        TrackedValue(const TrackedValue &other) : _value(other._value) { ++s_live; }
        TrackedValue(TrackedValue &&other) noexcept : _value(other._value) { ++s_live; }
        ~TrackedValue() { --s_live; }
    };

    AllocatorTelemetryStats CaptureTelemetry()
    {
        AllocatorTelemetryStats stats;
        Allocator::Get().CaptureTelemetryStats(stats);
        return stats;
    }

    u64 OwnerRequestedBytes(const Vector<AllocatorOwnerTagStats> &stats)
    {
        u64 total = 0u;
        for (const auto &row : stats) total += row._requested_bytes;
        return total;
    }

    u64 OwnerChargeBytes(const Vector<AllocatorOwnerTagStats> &stats)
    {
        u64 total = 0u;
        for (const auto &row : stats) total += row._allocator_charge_bytes;
        return total;
    }

    u64 OwnerAllocationCount(const Vector<AllocatorOwnerTagStats> &stats)
    {
        u64 total = 0u;
        for (const auto &row : stats) total += row._allocation_count;
        return total;
    }

    u64 SumActiveTagRequested(const AllocatorTelemetryStats &stats)
    {
        u64 total = 0u;
        for (const auto &row : stats._per_tag) total += row._active_requested_bytes;
        return total;
    }

    u64 SumActiveTagCount(const AllocatorTelemetryStats &stats)
    {
        u64 total = 0u;
        for (const auto &row : stats._per_tag) total += row._active_allocation_count;
        return total;
    }

    void TestStatelessCompatibilityAndSnapshot()
    {
        using Stateless = HeapAllocator<u64, EMemoryTag::kResource>;
        static_assert(std::allocator_traits<Stateless>::is_always_equal::value);
        static_assert(std::allocator_traits<Stateless>::propagate_on_container_copy_assignment::value);
        static_assert(std::allocator_traits<Stateless>::propagate_on_container_move_assignment::value);
        static_assert(std::allocator_traits<Stateless>::propagate_on_container_swap::value);
        static_assert(Stateless{} == HeapAllocator<u8, EMemoryTag::kResource>{});
        static_assert(Stateless{} != HeapAllocator<u8, EMemoryTag::kAsset>{});

        auto &allocator = Allocator::Get();
        void *memory = Memory::AllocateHeap(128u, alignof(u64), EMemoryTag::kResource);
        Vector<AllocatorAllocationSnapshot> active;
        allocator.CaptureActiveAllocations(active);
        const auto record = std::find_if(active.begin(), active.end(), [](const auto &entry)
        { return entry._requested_size == 128u && entry._tag != nullptr && std::strcmp(entry._tag, "Resource") == 0; });
        Check(record != active.end() && record->_owner_id == kInvalidObjectId,
              "legacy HeapAllocator bridge keeps invalid OwnerId");
        if (record != active.end())
        {
            Vector<AllocatorBinSnapshot> bins;
            allocator.CaptureBinSnapshots(bins);
            Check(record->_bin_index < bins.size() && record->_allocator_charge_bytes == bins[record->_bin_index]._block_size,
                  "small allocation charge exactly matches its bin block size");
        }
        Memory::DeallocateHeap(memory);
    }

    void TestTraitsAndContainerSemantics()
    {
        using OwnerAlloc = OwnedHeapAllocator<u64, EMemoryTag::kResource>;
        using Rebound = std::allocator_traits<OwnerAlloc>::rebind_alloc<u8>;
        static_assert(std::is_same_v<typename OwnerAlloc::value_type, u64>);
        static_assert(std::is_same_v<Rebound, OwnedHeapAllocator<u8, EMemoryTag::kResource>>);
        static_assert(!std::allocator_traits<OwnerAlloc>::is_always_equal::value);
        static_assert(!std::allocator_traits<OwnerAlloc>::propagate_on_container_copy_assignment::value);
        static_assert(!std::allocator_traits<OwnerAlloc>::propagate_on_container_move_assignment::value);
        static_assert(!std::allocator_traits<OwnerAlloc>::propagate_on_container_swap::value);

        constexpr ObjectId kOwnerA = 0x101u;
        constexpr ObjectId kOwnerB = 0x202u;
        const OwnerAlloc allocator_a(kOwnerA);
        const OwnerAlloc allocator_b(kOwnerB);
        const OwnedHeapAllocator<u64, EMemoryTag::kAsset> other_tag(kOwnerA);
        Check(allocator_a == OwnerAlloc(kOwnerA), "same Owner and Tag allocators compare equal");
        Check(allocator_a != allocator_b && allocator_a != other_tag, "different Owner or Tag allocators compare unequal");
        Check(allocator_a.select_on_container_copy_construction().OwnerId() == kInvalidObjectId,
              "allocator copy-selection does not inherit source OwnerId");
        const Rebound rebound(allocator_a);
        Check(rebound.OwnerId() == kOwnerA && rebound == Rebound(kOwnerA), "converting/rebind constructor preserves OwnerId and Tag");

        OwnedHeapVector<u64, EMemoryTag::kResource> source(allocator_a);
        source.reserve(32u);
        for (u64 index = 0u; index < 24u; ++index) source.push_back(index * 3u);
        const auto source_address = source.data();
        OwnedHeapVector<u64, EMemoryTag::kResource> same_owner_move(std::move(source));
        Check(same_owner_move.get_allocator().OwnerId() == kOwnerA && same_owner_move.data() == source_address,
              "same-owner move construction transfers storage and OwnerId");
        OwnedHeapVector<u64, EMemoryTag::kResource> same_owner_target(allocator_a);
        same_owner_target.assign(2u, 17u);
        same_owner_target = std::move(same_owner_move);
        Check(same_owner_target.get_allocator().OwnerId() == kOwnerA && same_owner_target.data() == source_address &&
                  same_owner_target.size() == 24u,
              "same-owner move assignment retains owner and transfers storage");

        OwnedHeapVector<u64, EMemoryTag::kResource> copied(same_owner_target);
        Check(copied.get_allocator().OwnerId() == kInvalidObjectId && copied == same_owner_target,
              "copy construction selects Unowned allocator and copies values");
        OwnedHeapVector<u64, EMemoryTag::kResource> copy_target(allocator_b);
        copy_target.assign(2u, 99u);
        copy_target = same_owner_target;
        Check(copy_target.get_allocator().OwnerId() == kOwnerB && copy_target == same_owner_target,
              "copy assignment keeps destination OwnerId and copies values");

        OwnedHeapVector<u64, EMemoryTag::kResource> cross_owner_source(allocator_a);
        cross_owner_source.reserve(48u);
        for (u64 index = 0u; index < 40u; ++index) cross_owner_source.push_back(index + 5u);
        OwnedHeapVector<u64, EMemoryTag::kResource> cross_owner_target(allocator_b);
        cross_owner_target.assign(3u, 7u);
        cross_owner_target = std::move(cross_owner_source);
        Check(cross_owner_target.get_allocator().OwnerId() == kOwnerB && cross_owner_target.size() == 40u &&
                  cross_owner_target.front() == 5u && cross_owner_target.back() == 44u,
              "cross-owner move assignment retains destination OwnerId and values");

        OwnedHeapVector<u64, EMemoryTag::kResource> same_swap_left(allocator_a), same_swap_right(allocator_a);
        same_swap_left.push_back(11u);
        same_swap_right.push_back(22u);
        Check(CheckedSwap(same_swap_left, same_swap_right) && same_swap_left.front() == 22u && same_swap_right.front() == 11u,
              "checked same-owner swap exchanges contents");
        OwnedHeapVector<u64, EMemoryTag::kResource> cross_swap_left(allocator_a), cross_swap_right(allocator_b);
        cross_swap_left.push_back(31u);
        cross_swap_right.push_back(42u);
        Check(!CheckedSwap(cross_swap_left, cross_swap_right) && cross_swap_left.front() == 31u && cross_swap_right.front() == 42u,
              "checked cross-owner swap rejects and preserves both containers");

        OwnedHeapVector<TrackedValue, EMemoryTag::kResource> values{OwnedHeapAllocator<TrackedValue, EMemoryTag::kResource>(kOwnerA)};
        for (i32 index = 0; index < 20; ++index) values.emplace_back(index);
        const auto before_throw = CaptureTelemetry()._requested_bytes.value_or(0u);
        Throws<std::runtime_error>([]
        {
            OwnedHeapVector<ThrowingValue, EMemoryTag::kResource> throwing{
                OwnedHeapAllocator<ThrowingValue, EMemoryTag::kResource>(kOwnerA)};
            throwing.emplace_back();
        }, "throwing element constructor propagates");
        Check(CaptureTelemetry()._requested_bytes.value_or(0u) == before_throw,
              "throwing element construction releases newly allocated storage");
    }

    void TestTagAndOwnerAccounting()
    {
        constexpr ObjectId kOwnerA = 0x1111u;
        constexpr ObjectId kOwnerB = 0x2222u;
        auto &allocator = Allocator::Get();
        const AllocatorTelemetryStats baseline = CaptureTelemetry();
        allocator.ClearMemoryDebugEvents();
        void *small = Memory::AllocateOwnedHeap(96u, alignof(u64), EMemoryTag::kResource, kOwnerA);
        void *system = Memory::AllocateOwnedHeap(8192u, alignof(u64), EMemoryTag::kResource, kOwnerA);
        {
        OwnedHeapVector<u32, EMemoryTag::kResource> owner_b{OwnedHeapAllocator<u32, EMemoryTag::kResource>(kOwnerB)};
        owner_b.resize(64u, 3u);

        AllocatorTelemetryStats active;
        allocator.CaptureTelemetryStats(active);
        const auto &tag = active._per_tag[static_cast<size_t>(EMemoryTag::kResource)];
        Check(tag._active_requested_bytes >= 96u + 8192u + owner_b.capacity() * sizeof(u32),
              "Resource Per-Tag requested bytes include small, system, and vector allocations");
        Check(tag._active_allocation_count >= 3u && tag._total_allocation_count >= baseline._per_tag[static_cast<size_t>(EMemoryTag::kResource)]._total_allocation_count + 3u,
              "Resource Per-Tag allocation counts include each active allocation");
        Check(tag._active_allocator_charge_bytes >= tag._active_requested_bytes,
              "allocator charge remains an independent non-smaller accounting domain");
        Check(SumActiveTagRequested(active) == active._requested_bytes.value_or(0u) &&
                  SumActiveTagCount(active) == active._active_allocation_count.value_or(0u),
              "active Per-Tag bytes and count reconcile with global telemetry while allocations are live");

        Vector<AllocatorAllocationSnapshot> allocations;
        allocator.CaptureActiveAllocations(allocations);
        const auto find_owner_allocations = [&](ObjectId owner_id)
        {
            return std::count_if(allocations.begin(), allocations.end(), [&](const auto &entry) { return entry._owner_id == owner_id; });
        };
        Check(find_owner_allocations(kOwnerA) >= 2 && find_owner_allocations(kOwnerB) >= 1,
              "active Debug allocation snapshots retain OwnerId");
        const auto small_record = std::find_if(allocations.begin(), allocations.end(), [&](const auto &entry)
        { return entry._owner_id == kOwnerA && entry._requested_size == 96u; });
        const auto system_record = std::find_if(allocations.begin(), allocations.end(), [&](const auto &entry)
        { return entry._owner_id == kOwnerA && entry._requested_size == 8192u; });
        Vector<AllocatorBinSnapshot> bins;
        allocator.CaptureBinSnapshots(bins);
        Check(small_record != allocations.end() && small_record->_bin_index < bins.size() &&
                  small_record->_allocator_charge_bytes == bins[small_record->_bin_index]._block_size,
              "small allocation charge exactly matches its bin block size");
        Check(system_record != allocations.end() && system_record->_allocator_charge_bytes == system_record->_actual_size,
              "system allocation charge exactly matches allocator request size");

        Vector<AllocatorOwnerTagStats> owner_stats;
        const bool owner_available = allocator.CaptureOwnerStats(kOwnerA, owner_stats);
#ifdef _DEBUG
        Check(owner_available, "Debug owner aggregate is available on explicit request");
        Check(OwnerRequestedBytes(owner_stats) == std::accumulate(allocations.begin(), allocations.end(), u64{0u},
              [&](u64 total, const auto &entry) { return total + (entry._owner_id == kOwnerA ? entry._requested_size : 0u); }),
              "owner aggregate requested bytes equal active allocation records");
        Check(OwnerChargeBytes(owner_stats) == std::accumulate(allocations.begin(), allocations.end(), u64{0u},
              [&](u64 total, const auto &entry) { return total + (entry._owner_id == kOwnerA ? entry._allocator_charge_bytes : 0u); }),
              "owner aggregate charge equals active allocation records");
        Check(OwnerAllocationCount(owner_stats) == static_cast<u64>(find_owner_allocations(kOwnerA)),
              "owner aggregate allocation count equals active allocation records");
#else
        Check(!owner_available, "owner aggregation reports unavailable in optimized builds");
#endif

        Vector<MemoryDebugEvent> events;
        allocator.CaptureRecentEvents(events, 64u);
        const bool saw_owner_allocate = std::any_of(events.begin(), events.end(), [&](const auto &event)
        { return event._type == EMemoryEventType::kAllocate && event._owner_id == kOwnerA && event._allocator_charge_bytes >= event._requested_size; });
        Check(saw_owner_allocate, "allocation events retain OwnerId and allocator charge");

        void *invalid = Memory::AllocateOwnedHeap(48u, alignof(u64), EMemoryTag::kAsset, kInvalidObjectId);
        Vector<AllocatorOwnerTagStats> invalid_owner_stats;
        (void) allocator.CaptureOwnerStats(kInvalidObjectId, invalid_owner_stats);
        Check(invalid_owner_stats.empty(), "invalid OwnerId is excluded from object-owner aggregates");

        std::thread worker([&]
        {
            Memory::DeallocateHeap(small);
            Memory::DeallocateHeap(system);
            Memory::DeallocateHeap(invalid);
        });
        worker.join();
        Vector<MemoryDebugEvent> freed_events;
        allocator.CaptureRecentEvents(freed_events, 64u);
        const bool saw_owner_free = std::any_of(freed_events.begin(), freed_events.end(), [&](const auto &event)
        { return event._type == EMemoryEventType::kFree && event._owner_id == kOwnerA; });
        Check(saw_owner_free, "cross-thread free events retain the original OwnerId");
        }
        AllocatorTelemetryStats after;
        allocator.CaptureTelemetryStats(after);
        const auto &tag_after = after._per_tag[static_cast<size_t>(EMemoryTag::kResource)];
        Check(tag_after._active_requested_bytes == baseline._per_tag[static_cast<size_t>(EMemoryTag::kResource)]._active_requested_bytes,
              "Resource Per-Tag active requested bytes return to baseline");
        Check(tag_after._active_allocation_count == baseline._per_tag[static_cast<size_t>(EMemoryTag::kResource)]._active_allocation_count,
              "Resource Per-Tag active allocation count returns to baseline");

        u64 all_tag_requested = 0u;
        u64 all_tag_charge = 0u;
        u64 all_tag_count = 0u;
        for (const auto &row : after._per_tag)
        {
            all_tag_requested += row._active_requested_bytes;
            all_tag_charge += row._active_allocator_charge_bytes;
            all_tag_count += row._active_allocation_count;
        }
        Check(all_tag_requested == after._requested_bytes.value_or(0u), "sum of Per-Tag requested bytes matches global active bytes");
        Check(all_tag_charge >= all_tag_requested && all_tag_count == after._active_allocation_count,
              "Per-Tag charge and active counts reconcile with global telemetry");
    }

    void TestFailuresAndAlignment()
    {
        using Alloc = OwnedHeapAllocator<u64, EMemoryTag::kAsset>;
        Alloc allocator(0x303u);
        Check(allocator.allocate(0u) == nullptr, "zero allocation count returns null");
        allocator.deallocate(nullptr, 0u);
        const AllocatorTelemetryStats before_overflow = CaptureTelemetry();
        Throws<std::bad_array_new_length>([&] { (void) allocator.allocate(allocator.max_size() + 1u); },
                                          "element count overflow throws before allocation");
        Throws<std::bad_array_new_length>([&] { (void) allocator.allocate((std::numeric_limits<size_t>::max)()); },
                                          "size multiplication overflow is rejected");
        const AllocatorTelemetryStats after_overflow = CaptureTelemetry();
        const auto &before_asset = before_overflow._per_tag[static_cast<size_t>(EMemoryTag::kAsset)];
        const auto &after_asset = after_overflow._per_tag[static_cast<size_t>(EMemoryTag::kAsset)];
        Check(after_asset._active_requested_bytes == before_asset._active_requested_bytes &&
                  after_asset._active_allocation_count == before_asset._active_allocation_count &&
                  after_asset._total_allocation_count == before_asset._total_allocation_count &&
                  after_asset._total_free_count == before_asset._total_free_count,
              "failed allocation requests do not change per-Tag active or cumulative counters");
#ifdef _DEBUG
        auto &engine_allocator = Allocator::Get();
        const auto before_invalid_free = CaptureTelemetry();
        engine_allocator.Deallocate(reinterpret_cast<void *>(static_cast<uintptr_t>(1u)));
        void *valid = Memory::AllocateOwnedHeap(64u, alignof(u64), EMemoryTag::kAsset, 0x303u);
        Memory::DeallocateHeap(valid);
        engine_allocator.Deallocate(valid);
        const auto after_invalid_free = CaptureTelemetry();
        Check(after_invalid_free._requested_bytes == before_invalid_free._requested_bytes &&
                  after_invalid_free._per_tag[static_cast<size_t>(EMemoryTag::kAsset)]._active_allocation_count ==
                      before_invalid_free._per_tag[static_cast<size_t>(EMemoryTag::kAsset)]._active_allocation_count,
              "Debug invalid and double frees are safely rejected without changing totals");
#endif
        Throws<std::bad_alloc>([]
        { (void) Memory::AllocateOwnedHeap(8u, 65536u, EMemoryTag::kAsset, 0x303u); },
          "unsupported over-alignment throws bad_alloc");
        OwnedHeapVector<AlignedValue, EMemoryTag::kAsset> aligned{allocator};
        aligned.resize(2u);
        Check(reinterpret_cast<uintptr_t>(aligned.data()) % alignof(AlignedValue) == 0u, "supported over-alignment is honored");
    }

    template<size_t Count>
    std::array<i64, Count> MeasureSamples(const auto &measure)
    {
        std::array<i64, Count> samples{};
        for (size_t index = 0u; index < Count; ++index) samples[index] = measure();
        return samples;
    }

    template<size_t Count>
    void PrintTimingRange(std::array<i64, Count> samples)
    {
        std::sort(samples.begin(), samples.end());
        std::cout << "median_us=" << samples[Count / 2u] << " min_us=" << samples.front() << " max_us=" << samples.back();
    }

    void RunTimingReport()
    {
        using Clock = std::chrono::steady_clock;
        constexpr u32 kIterations = 6000u;
        constexpr size_t kSampleCount = 5u;
        std::cout << "Timing (local build only; includes allocator lock/event/debug tracking): iterations=" << kIterations
                  << " samples=" << kSampleCount << '\n';
        for (const size_t bytes : {size_t{32u}, size_t{256u}, size_t{4096u}, size_t{8192u}})
        {
            const auto time_path = [&](bool owned)
            {
                const auto start = Clock::now();
                for (u32 index = 0u; index < kIterations; ++index)
                {
                    void *memory = owned ? Memory::AllocateOwnedHeap(bytes, alignof(std::max_align_t), EMemoryTag::kTemporary, 0x404u)
                                         : Memory::AllocateHeap(bytes, alignof(std::max_align_t), EMemoryTag::kTemporary);
                    Memory::DeallocateHeap(memory);
                }
                return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
            };
            (void) time_path(false);
            (void) time_path(true);
            std::array<i64, kSampleCount> stateless_samples{};
            std::array<i64, kSampleCount> owner_samples{};
            for (size_t sample = 0u; sample < kSampleCount; ++sample)
            {
                // Alternate order to reduce bias from cache warmth and timer drift.
                if ((sample & 1u) == 0u)
                {
                    stateless_samples[sample] = time_path(false);
                    owner_samples[sample] = time_path(true);
                }
                else
                {
                    owner_samples[sample] = time_path(true);
                    stateless_samples[sample] = time_path(false);
                }
            }
            std::cout << "  bytes=" << bytes << " stateless ";
            PrintTimingRange(stateless_samples);
            std::cout << " owner ";
            PrintTimingRange(owner_samples);
            std::cout << '\n';
        }

        AllocatorTelemetryStats stats;
        constexpr u32 kCaptureIterations = 1000u;
        constexpr u32 kCaptureWarmup = 500u;
        constexpr size_t kCaptureSamples = 5u;
        for (u32 index = 0u; index < kCaptureWarmup; ++index) Allocator::Get().CaptureTelemetryStats(stats);
        const auto measure_capture = [&]
        {
            const auto start = Clock::now();
            for (u32 index = 0u; index < kCaptureIterations; ++index) Allocator::Get().CaptureTelemetryStats(stats);
            return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
        };
        auto capture_samples = MeasureSamples<kCaptureSamples>(measure_capture);
        std::cout << "  per_tag_capture_count=" << kCaptureIterations << " ";
        PrintTimingRange(capture_samples);
        std::cout << " (local allocator telemetry call, not whole Editor overhead)\n";
    }
}// namespace

int main()
{
    Allocator::Init();
    const AllocatorTelemetryStats baseline = CaptureTelemetry();
    try
    {
        TestTraitsAndContainerSemantics();
        Check(TrackedValue::s_live == 0, "all tracked test objects are destroyed");
        TestTagAndOwnerAccounting();
        TestFailuresAndAlignment();
        RunTimingReport();
        const AllocatorTelemetryStats final = CaptureTelemetry();
        Check(final._requested_bytes == baseline._requested_bytes, "all requested bytes return to process baseline");
        Check(final._active_allocation_count == baseline._active_allocation_count, "active allocation count returns to process baseline");
        Check(final._total_allocation_count.value_or(0u) - baseline._total_allocation_count.value_or(0u) ==
                  final._total_free_count.value_or(0u) - baseline._total_free_count.value_or(0u),
              "all test allocations have matching frees");
    }
    catch (const std::exception &error)
    {
        ++s_failures;
        std::cerr << "Unexpected exception: " << error.what() << '\n';
    }
    Allocator::Shutdown();
    std::cout << "MemoryOwnerAllocatorSmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures == 0u ? 0 : 1;
}
