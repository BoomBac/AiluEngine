#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Assert.h"
#include "Framework/Common/LinearAllocator.h"
#include "Framework/Common/ScratchAllocator.h"
#include "Render/FrameAllocator.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <iostream>
#include <limits>
#include <new>
#include <cstdlib>
#include <thread>
#include <vector>

namespace Ailu
{
    u32 LinearAllocatorTestLeakReportCount();
    u32 LinearAllocatorTestNoLeakReportCount();
}

namespace
{
    std::atomic<bool> s_count_global_new = false;
    std::atomic<Ailu::u64> s_global_new_count = 0u;
}

void *operator new(std::size_t size)
{
    if (s_count_global_new.load(std::memory_order_acquire))
        s_global_new_count.fetch_add(1u, std::memory_order_relaxed);
    if (void *memory = std::malloc(size == 0u ? 1u : size))
        return memory;
    throw std::bad_alloc();
}

void *operator new[](std::size_t size)
{
    return ::operator new(size);
}

void operator delete(void *memory) noexcept { std::free(memory); }
void operator delete[](void *memory) noexcept { std::free(memory); }
void operator delete(void *memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void *memory, std::size_t) noexcept { std::free(memory); }

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;

    u32 s_checks = 0u;
    u32 s_failures = 0u;
    bool s_expect_assert = false;
    u32 s_unexpected_asserts = 0u;

    void Check(bool condition, const char *message)
    {
        ++s_checks;
        if (condition)
            return;
        ++s_failures;
        std::cerr << "FAIL: " << message << '\n';
    }

    pow2::Assert::FailBehavior ContinueAssert(const char *, const char *, const char *, int)
    {
        if (!s_expect_assert)
            ++s_unexpected_asserts;
        s_expect_assert = false;
        return pow2::Assert::Continue;
    }

    template<typename Fn>
    bool ExpectDebugAssert(Fn &&fn, const char *message)
    {
#if defined(_DEBUG)
        s_expect_assert = true;
#endif
        const bool result = fn();
#if defined(_DEBUG)
        Check(!s_expect_assert, message);
#endif
        return result;
    }

    void TestLinearAllocator()
    {
        LinearAllocator allocator(128u);
        Check(allocator.TotalSize() == 0u, "constructor allocates no pages");

        auto *byte = allocator.Allocate<u8>();
        auto *aligned = allocator.Allocate<u64>(2u, 64u);
        Check(byte != nullptr && aligned != nullptr, "ordinary and aligned allocations succeed");
        Check(reinterpret_cast<uintptr_t>(aligned) % 64u == 0u, "requested alignment is honored");
        const u64 used = allocator.UsedSize();
        Check(allocator.ConsumedSize() >= used, "consumed bytes include alignment padding");
        Check(allocator.PeakUsage() >= used, "peak usage tracks requested bytes");

        LinearAllocator exact_stats(512u);
        auto *exact_base = exact_stats.Allocate(3u, 1u);
        auto *exact_aligned = exact_stats.Allocate(17u, 64u);
        const u64 expected_consumed = static_cast<u64>(reinterpret_cast<uintptr_t>(exact_aligned) + 17u -
                                                       reinterpret_cast<uintptr_t>(exact_base));
        Check(exact_stats.UsedSize() == 20u && exact_stats.ConsumedSize() == expected_consumed,
              "requested and consumed counters match exact padding model");

        auto *first = allocator.Allocate<u8>(80u);
        std::memset(first, 0x5a, 80u);
        auto *second = allocator.Allocate<u8>(96u);
        Check(second != nullptr && allocator.PageCount() >= 2u, "allocation crosses to a new page");
        Check(allocator.PageGrowthCount() >= 2u, "page growth is recorded");
        for (u32 i = 0u; i < 80u; ++i)
            Check(first[i] == 0x5a, "previous contents survive page expansion");

        auto *large = allocator.Allocate<u8>(1024u, 128u);
        Check(large != nullptr && reinterpret_cast<uintptr_t>(large) % 128u == 0u, "oversized aligned allocation succeeds");

        allocator.Reset();
        const u64 pages_before_reuse = allocator.PageCount();
        Check(allocator.UsedSize() == 0u && allocator.ConsumedSize() == 0u, "reset clears live usage statistics");
        Check(allocator.Allocate<u8>(120u) != nullptr, "reset allocator can allocate again");
        Check(allocator.PageCount() == pages_before_reuse, "reset reuses retained pages");

        LinearAllocator skip_allocator(128u);
        Check(skip_allocator.Allocate<u8>(128u) != nullptr, "skip test fills first page");
        Check(skip_allocator.Allocate<u8>(128u) != nullptr, "skip test fills second page");
        Check(skip_allocator.Allocate<u8>(512u) != nullptr, "skip test creates a later large page");
        skip_allocator.Reset();
        Check(skip_allocator.Allocate<u8>(128u) != nullptr, "skip test primes first cached page");
        Check(skip_allocator.Allocate<u8>(256u) != nullptr, "allocator skips insufficient cached page");
        Check(skip_allocator.PageCount() == 3u, "skip reuses later fitting page without growth");

        LinearAllocator marker_allocator(64u);
        auto *outer = marker_allocator.Allocate<u64>(4u);
        std::fill_n(outer, 4u, 0x12345678u);
        const auto outer_marker = marker_allocator.Mark();
        auto *inner = marker_allocator.Allocate<u8>(160u);
        Check(inner != nullptr && marker_allocator.PageCount() > 1u, "marker spans pages");
        Check(marker_allocator.Rewind(outer_marker), "rewind across pages succeeds");
        Check(marker_allocator.UsedSize() == sizeof(u64) * 4u, "rewind restores requested byte count");
        for (u32 i = 0u; i < 4u; ++i)
            Check(outer[i] == 0x12345678u, "rewind preserves outer data");
        Check(marker_allocator.Allocate<u8>(160u) == inner, "rewind makes later page space reusable");

        const auto stale_marker = marker_allocator.Mark();
        marker_allocator.Reset();
        Check(!ExpectDebugAssert([&] { return marker_allocator.Rewind(stale_marker); }, "stale marker asserts in Debug"),
              "reset invalidates outstanding marker");
        Check(marker_allocator.Trim(), "trim succeeds when no marker is live");
        Check(marker_allocator.TotalSize() == 0u && marker_allocator.PageCount() == 0u, "trim releases unused pages");
        Check(marker_allocator.Allocate<u8>(32u) != nullptr, "allocation succeeds after trim");
        Check(marker_allocator.TotalSize() >= 64u, "post-trim allocation reserves a page");

        LinearAllocator foreign_allocator(64u);
        const auto foreign_marker = foreign_allocator.Mark();
        Check(!ExpectDebugAssert([&] { return marker_allocator.Rewind(foreign_marker); }, "foreign marker asserts in Debug"),
              "cross-instance marker is rejected");
        Check(foreign_allocator.Rewind(foreign_marker), "valid marker remains usable after rejected foreign rewind");

        LinearAllocator lifo_allocator(64u);
        const auto lifo_outer_marker = lifo_allocator.Mark();
        const auto inner_marker = lifo_allocator.Mark();
        Check(!ExpectDebugAssert([&] { return lifo_allocator.Rewind(lifo_outer_marker); }, "out-of-order marker asserts in Debug"),
              "rewind enforces LIFO order");
        Check(lifo_allocator.Rewind(inner_marker), "top marker rewinds first");
        Check(!ExpectDebugAssert([&] { return lifo_allocator.Rewind(inner_marker); }, "duplicate marker asserts in Debug"),
              "marker is single-use");
        Check(lifo_allocator.Rewind(lifo_outer_marker), "outer marker remains valid after rejected rewind");
        const auto active_marker = lifo_allocator.Mark();
        Check(!ExpectDebugAssert([&] { return lifo_allocator.Trim(); }, "trim with live marker asserts in Debug"),
              "trim refuses active markers");
        Check(lifo_allocator.Rewind(active_marker), "active marker remains valid after rejected trim");

        LinearAllocator trim_allocator(128u);
        auto *live_data = trim_allocator.Allocate<u8>(64u);
        std::memset(live_data, 0x6b, 64u);
        const auto trim_marker = trim_allocator.Mark();
        Check(trim_allocator.Allocate<u8>(100u) != nullptr, "trim test adds a second page");
        Check(trim_allocator.Rewind(trim_marker), "trim test rewinds to live first page");
        Check(trim_allocator.Trim(), "trim reclaims empty pages around live allocations");
        Check(trim_allocator.PageCount() == 1u && trim_allocator.TotalSize() == 128u && live_data[0] == 0x6b,
              "trim preserves live page and data");

        LinearAllocator failure_allocator(128u);
        Check(failure_allocator.Allocate(16u, 3u) == nullptr, "non-power-of-two alignment is rejected");
        Check(failure_allocator.Allocate<u64>((std::numeric_limits<u64>::max)()) == nullptr,
              "typed allocation multiplication overflow is rejected");
        const u64 failure_used = failure_allocator.UsedSize();
        const u64 failure_reserved = failure_allocator.TotalSize();
        const u64 generic_allocated_before_failure = Allocator::Get().TotalAllocated();
        Check(failure_allocator.Allocate(static_cast<u64>((std::numeric_limits<ptrdiff_t>::max)()), 1u) == nullptr,
              "backing allocator rejects impossible system allocation");
        Check(failure_allocator.UsedSize() == failure_used && failure_allocator.TotalSize() == failure_reserved,
              "failed backing allocation leaves allocator statistics unchanged");
        Check(Allocator::Get().TotalAllocated() == generic_allocated_before_failure,
              "failed backing allocation does not enter generic allocator telemetry");
    }

    void TestPaddingStatistics()
    {
        LinearAllocator allocator(64u * 1024u);
        auto *base = allocator.Allocate<u8>();
        const auto outer_marker = allocator.Mark();
        constexpr std::array<u64, 8u> kSizes{1u, 7u, 31u, 65u, 3u, 127u, 128u, 15u};
        constexpr std::array<u64, 8u> kAlignments{1u, 8u, 16u, 64u, 4u, 256u, 32u, 8u};
        uintptr_t cursor = reinterpret_cast<uintptr_t>(base) + 1u;
        u64 requested = 1u;
        for (u64 i = 0u; i < 128u; ++i)
        {
            const u64 size = kSizes[i % kSizes.size()];
            const u64 align = kAlignments[i % kAlignments.size()];
            const u64 padding = (align - cursor % align) % align;
            auto *memory = allocator.Allocate(size, align);
            Check(reinterpret_cast<uintptr_t>(memory) == cursor + padding, "mixed allocation follows independent address model");
            cursor += padding + size;
            requested += size;
            Check(allocator.UsedSize() == requested, "mixed requested bytes remain exact");
            Check(allocator.ConsumedSize() == cursor - reinterpret_cast<uintptr_t>(base), "mixed consumed bytes include every padding gap");
        }
        const auto inner_marker = allocator.Mark();
        const u64 outer_consumed = allocator.ConsumedSize();
        Check(allocator.Allocate(33u, 512u) != nullptr, "padding statistics inner allocation succeeds");
        const u64 peak = allocator.PeakUsage();
        Check(allocator.Rewind(inner_marker), "padding statistics inner rewind succeeds");
        Check(allocator.UsedSize() == requested && allocator.ConsumedSize() == outer_consumed,
              "rewind restores requested and padding statistics exactly");
        Check(allocator.Rewind(outer_marker), "padding statistics outer rewind succeeds");
        Check(allocator.UsedSize() == 1u && allocator.ConsumedSize() == 1u && allocator.PeakUsage() == peak,
              "rewind clears inner padding and retains lifetime peak");
        const u64 padding = (64u - (reinterpret_cast<uintptr_t>(base) + 1u) % 64u) % 64u;
        Check(allocator.Allocate(1u, 64u) != nullptr && allocator.ConsumedSize() == 2u + padding,
              "padding is counted again when rewound space is reused");
        const u64 used_before = allocator.UsedSize();
        const u64 consumed_before = allocator.ConsumedSize();
        Check(allocator.Allocate((std::numeric_limits<u64>::max)(), 16u) == nullptr, "raw size plus alignment overflow is rejected");
        Check(allocator.Allocate(1u, 0u) == nullptr && allocator.Allocate(0u, 16u) == nullptr, "zero alignment and size are rejected");
        Check(allocator.Allocate<u64>(1u, 1u) == nullptr, "typed under-alignment is rejected");
        Check(allocator.UsedSize() == used_before && allocator.ConsumedSize() == consumed_before,
              "invalid requests preserve both counters");
        allocator.Reset();
        Check(allocator.UsedSize() == 0u && allocator.ConsumedSize() == 0u && allocator.PeakUsage() == peak,
              "reset clears padding/requested counters while retaining peak");
    }

    void TestScratchScopes()
    {
        LinearAllocator allocator(128u);
        auto *outer = allocator.Allocate<u32>(8u);
        std::fill_n(outer, 8u, 0xabcdef01u);
        {
            ScratchScope outer_scope(allocator);
            auto *outer_temp = outer_scope.Allocate<u32>(16u);
            std::fill_n(outer_temp, 16u, 77u);
            {
                ScratchScope middle_scope(allocator);
                auto *middle = middle_scope.Allocate<u8>(512u);
                Check(middle != nullptr, "nested scope can span pages");
                middle[0] = 0x42u;
                {
                    ScratchScope inner_scope(allocator);
                    Check(inner_scope.Allocate<u64>(8u) != nullptr, "third nested scope allocates");
                }
                Check(middle[0] == 0x42u, "inner rewind leaves middle scope memory intact");
            }
            Check(outer_temp[0] == 77u, "middle rewind leaves outer scope data intact");
        }
        for (u32 i = 0u; i < 8u; ++i)
            Check(outer[i] == 0xabcdef01u, "scope rewind preserves caller data");
        Check(allocator.UsedSize() == sizeof(u32) * 8u, "nested scopes rewind to the outer allocation point");
    }

    void TestThreadingAndShutdown()
    {
        Allocator::Init();
        InitializeThreadScratchAllocator();
        std::array<const void *, 4u> worker_addresses{};
        std::array<bool, 4u> worker_alignments{};
        std::vector<std::thread> workers;
        for (u32 i = 0u; i < worker_addresses.size(); ++i)
        {
            workers.emplace_back([&, i]
            {
                auto &scratch = GetThreadScratchAllocator();
                worker_addresses[i] = scratch.Allocate<u8>(32u);
                auto *aligned = scratch.Allocate<u64>(1u, 64u);
                worker_alignments[i] = aligned != nullptr && reinterpret_cast<uintptr_t>(aligned) % 64u == 0u;
            });
        }
        for (auto &worker : workers)
            worker.join();
        for (u32 i = 0u; i < worker_addresses.size(); ++i)
        {
            Check(worker_alignments[i], "worker scratch aligns allocations");
            for (u32 j = i + 1u; j < worker_addresses.size(); ++j)
                Check(worker_addresses[i] != worker_addresses[j], "worker threads own independent scratch pages");
        }

        auto &scratch = GetThreadScratchAllocator();
        Check(scratch.Allocate<u8>(64u) != nullptr, "main-thread scratch allocated");
        const u64 page_count = scratch.PageCount();
        AllocatorGlobalSnapshot before{};
        Allocator::Get().CaptureGlobalSnapshot(before);
        s_global_new_count.store(0u, std::memory_order_relaxed);
        s_count_global_new.store(true, std::memory_order_release);
        for (u32 i = 0u; i < 10000u; ++i)
        {
            ScratchScope scope(scratch);
            Check(scope.Allocate<u64>(8u) != nullptr, "warmed scratch allocation succeeds");
        }
        s_count_global_new.store(false, std::memory_order_release);
        const u64 global_new_count = s_global_new_count.load(std::memory_order_relaxed);
        AllocatorGlobalSnapshot after{};
        Allocator::Get().CaptureGlobalSnapshot(after);
        Check(before._total_allocation_count == after._total_allocation_count, "warmed scratch scope adds no generic allocator records");
        Check(global_new_count == 0u, "warmed scratch scope performs no general heap allocations");
        Check(scratch.PageCount() == page_count, "warmed scratch scopes reuse retained pages");

        {
            FrameAllocator frame_allocator(1024u);
        std::vector<std::thread> frame_workers;
        std::array<std::array<void *, 128u>, 4u> frame_results{};
        for (u32 i = 0u; i < frame_results.size(); ++i)
        {
            frame_workers.emplace_back([&, i]
            {
                for (u32 j = 0u; j < frame_results[i].size(); ++j)
                    frame_results[i][j] = frame_allocator.Allocate(16u, 16u);
            });
        }
        std::atomic<bool> stop_stats = false;
        std::thread stats_worker([&]
        {
            while (!stop_stats.load(std::memory_order_acquire))
            {
                u64 sample_pages = 0u, sample_used = 0u, sample_consumed = 0u, sample_reserved = 0u, sample_peak = 0u, sample_frame = 0u;
                frame_allocator.CaptureStats(sample_pages, sample_used, sample_consumed, sample_reserved, sample_peak, sample_frame);
                if (sample_consumed < sample_used || sample_reserved < sample_consumed)
                    ++s_unexpected_asserts;
            }
        });
        for (auto &worker : frame_workers)
            worker.join();
        stop_stats.store(true, std::memory_order_release);
        stats_worker.join();
        for (const auto &thread_results : frame_results)
            for (void *ptr : thread_results)
                Check(ptr != nullptr, "concurrent frame allocation succeeds");
        std::vector<uintptr_t> frame_addresses;
        frame_addresses.reserve(frame_results.size() * frame_results[0].size());
        for (const auto &thread_results : frame_results)
            for (void *ptr : thread_results)
                frame_addresses.push_back(reinterpret_cast<uintptr_t>(ptr));
        std::sort(frame_addresses.begin(), frame_addresses.end());
        Check(std::adjacent_find(frame_addresses.begin(), frame_addresses.end()) == frame_addresses.end(),
              "concurrent frame allocations have unique addresses");
        u64 pages = 0u, requested = 0u, consumed = 0u, reserved = 0u, peak = 0u, last_frame = 0u;
        frame_allocator.CaptureStats(pages, requested, consumed, reserved, peak, last_frame);
        Check(requested == 4u * 128u * 16u && consumed >= requested, "frame stats are synchronized with concurrent allocation");
        frame_allocator.Reset();
        frame_allocator.Allocate(92u, 1u);
        frame_allocator.NewFrame(7u);
        frame_allocator.Allocate(92u, 1u);
        frame_allocator.NewFrame(7u);
        Check(frame_allocator.UsedSize() == 92u, "same frame id does not reset twice");
        }

        Check(ShutdownThreadScratchAllocator(), "main-thread scratch shuts down cleanly");
        Allocator::Shutdown(); // Also reclaims worker thread scratch whose threads have exited.
#if defined(_DEBUG)
        Check(LinearAllocatorTestLeakReportCount() == 0u && LinearAllocatorTestNoLeakReportCount() == 1u,
              "allocator shutdown reports no leaked worker scratch pages");
#endif
        Allocator::Init();
        InitializeThreadScratchAllocator();
        Check(GetThreadScratchAllocator().Allocate<u8>(24u) != nullptr, "scratch works after allocator reinitialization");
        Check(ShutdownThreadScratchAllocator(), "reinitialized scratch shuts down cleanly");
        Allocator::Shutdown();
    }
}

int main()
{
    pow2::Assert::SetHandler(&ContinueAssert);
    TestLinearAllocator();
    TestPaddingStatistics();
    TestScratchScopes();
    TestThreadingAndShutdown();
    Check(s_unexpected_asserts == 0u, "no unexpected assertion or concurrent stats invariant failure");
    std::cout << "LinearAllocatorSmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures == 0u ? 0 : 1;
}
