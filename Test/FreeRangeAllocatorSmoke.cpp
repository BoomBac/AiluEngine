#include "Framework/Common/FreeRangeAllocator.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

// Fault injection exists only in this standalone CPU executable, never in the production allocator.
static thread_local long s_fail_after = -1;
void *operator new(std::size_t size)
{
    if (s_fail_after == 0) throw std::bad_alloc();
    if (s_fail_after > 0) --s_fail_after;
    if (void *result = std::malloc(size ? size : 1u)) return result;
    throw std::bad_alloc();
}
void *operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void *ptr) noexcept { std::free(ptr); }
void operator delete[](void *ptr) noexcept { std::free(ptr); }
void operator delete(void *ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void *ptr, std::size_t) noexcept { std::free(ptr); }

namespace
{
    using namespace Ailu;
    static_assert(!std::is_copy_constructible_v<FreeRangeAllocator> && !std::is_move_constructible_v<FreeRangeAllocator>);
    struct Operation
    {
        bool _free = false;
        u64 _offset = 0u, _size = 0u, _alignment = 1u;
    };
    std::array<Operation, 32> s_history{};
    u64 s_seed = 0u, s_step = 0u;
    bool s_large = false;
    u64 s_checks = 0u;
    void Require(bool value, const char *message)
    {
        ++s_checks;
        if (!value) throw std::runtime_error(message);
    }
    bool Same(AllocationRange a, AllocationRange b) { return a._offset == b._offset && a._size == b._size; }
    AllocationRange Allocate(FreeRangeAllocator &allocator, u64 size, u64 alignment = 1u)
    {
        AllocationRange result{123u, 456u};
        Require(allocator.Allocate(size, alignment, result), "Expected allocation failed");
        Require(result._size == size && result._offset % alignment == 0u && allocator.Validate(), "Allocation invariant failed");
        return result;
    }
    void Free(FreeRangeAllocator &allocator, AllocationRange range)
    { Require(allocator.Free(range._offset, range._size) && allocator.Validate(), "Expected exact free failed"); }
    void Full(const FreeRangeAllocator &allocator)
    {
        Require(allocator.Validate() && allocator.AvailableSize() == allocator.Capacity() && allocator.AllocationCount() == 0u &&
                        allocator.FreeRangeCount() == (allocator.Capacity() ? 1u : 0u) && allocator.LargestFreeRange() == allocator.Capacity(),
                "Capacity not restored");
    }
    void FixedCases()
    {
        {// RANGE-01: zero is a valid offset; exact fit has no zero-length free node.
            FreeRangeAllocator empty(0u);
            Full(empty);
            AllocationRange out{7u, 9u};
            Require(!empty.Allocate(1u, 1u, out) && Same(out, {7u, 9u}) && !empty.Free(0u, 1u), "Empty allocator changed");
            FreeRangeAllocator allocator(128u);
            auto all = Allocate(allocator, 128u);
            Require(all._offset == 0u && allocator.FreeRangeCount() == 0u && allocator.AvailableSize() == 0u, "Exact-fit regression");
            Require(!allocator.Allocate(1u, 1u, out) && Same(out, {7u, 9u}) && allocator.Validate(), "Failed allocation changed output");
            Free(allocator, all);
            Full(allocator);
        }
        for (u64 alignment: {1ull, 256ull, 4096ull, 65536ull, 4194304ull})
        {// RANGE-02: suffix, prefix+suffix, prefix only, exact fit; padding stays available.
            FreeRangeAllocator allocator(alignment * 3u + 11u);
            auto first = Allocate(allocator, 1u), middle = Allocate(allocator, 3u, alignment);
            Require(allocator.AvailableSize() == allocator.Capacity() - 4u, "Alignment padding charged as used");
            Free(allocator, first);
            Free(allocator, middle);
            Full(allocator);
            FreeRangeAllocator edge(alignment * 2u + 1u);
            first = Allocate(edge, 1u);
            auto last = Allocate(edge, alignment + 1u, alignment);
            Require(last._offset == alignment && edge.AvailableSize() == alignment - 1u, "Prefix-only split differs");
            Free(edge, last);
            Free(edge, first);
            Full(edge);
        }
        {// RANGE-03: smallest raw hole cannot satisfy alignment; the next candidate can.
            FreeRangeAllocator allocator(256u);
            auto a = Allocate(allocator, 1u), b = Allocate(allocator, 17u), c = Allocate(allocator, 30u);
            auto d = Allocate(allocator, 24u), e = Allocate(allocator, 184u);
            Free(allocator, b);
            Free(allocator, d);
            auto aligned = Allocate(allocator, 8u, 16u);
            Require(aligned._offset == 48u, "Alignment-aware best fit did not continue");
            Free(allocator, aligned);
            Free(allocator, a);
            Free(allocator, c);
            Free(allocator, e);
            Full(allocator);
            FreeRangeAllocator fragmented(64u);
            std::array<AllocationRange, 4> live;
            for (auto &range: live) range = Allocate(fragmented, 16u);
            Free(fragmented, live[0]);
            Free(fragmented, live[2]);
            AllocationRange out{3u, 4u};
            Require(fragmented.AvailableSize() == 32u && !fragmented.CanAllocate(24u) && !fragmented.Allocate(24u, 1u, out) && Same(out, {3u, 4u}) &&
                            fragmented.Validate(),
                    "Fragmentation feasibility mismatch");
            Free(fragmented, live[1]);
            Free(fragmented, live[3]);
            Full(fragmented);
        }
        for (const auto order: {std::array<int, 4>{1, 0, 3, 2}, std::array<int, 4>{0, 1, 3, 2}})
        {// RANGE-04: left, right, both-neighbor and nonadjacent frees.
            FreeRangeAllocator allocator(64u);
            std::array<AllocationRange, 4> live;
            for (auto &range: live) range = Allocate(allocator, 16u);
            for (int index: order) Free(allocator, live[index]);
            Full(allocator);
        }
        {// RANGE-05: invalid requests/free, partial/cross-allocation/duplicate frees, overflow.
            FreeRangeAllocator allocator(64u);
            auto first = Allocate(allocator, 16u), second = Allocate(allocator, 16u);
            for (auto request: {AllocationRange{0u, 1u}, {1u, 0u}, {1u, 3u}, {std::numeric_limits<u64>::max(), 8u}})
            {
                AllocationRange out{77u, 88u};
                Require(!allocator.CanAllocate(request._offset, request._size) && !allocator.Allocate(request._offset, request._size, out) &&
                                Same(out, {77u, 88u}) && allocator.AvailableSize() == 32u && allocator.Validate(),
                        "Invalid allocation mutated state");
            }
            for (auto range: {AllocationRange{0u, 0u},
                              {0u, 8u},
                              {1u, 15u},
                              {0u, 32u},
                              {64u, 1u},
                              {63u, 2u},
                              {std::numeric_limits<u64>::max(), 1u},
                              {1u, std::numeric_limits<u64>::max()}})
                Require(!allocator.Free(range._offset, range._size) && allocator.AvailableSize() == 32u && allocator.AllocationCount() == 2u &&
                                allocator.Validate(),
                        "Invalid free mutated state");
            Free(allocator, first);
            Require(!allocator.Free(first._offset, first._size) && allocator.Validate(), "Duplicate free accepted");
            Free(allocator, second);
            Full(allocator);
        }
        {// RANGE-06: integer-only >4GiB, old u16 count and u64-end alignment overflow.
            FreeRangeAllocator allocator((1ull << 40u) + 131072u);
            auto big = Allocate(allocator, (1ull << 32u) + 131072u, 65536u);
            Free(allocator, big);
            Full(allocator);
            auto old_truncation = Allocate(allocator, 131072u);
            Free(allocator, old_truncation);
            Full(allocator);
            FreeRangeAllocator edge(std::numeric_limits<u64>::max());
            auto almost_all = Allocate(edge, edge.Capacity() - 3u);
            AllocationRange out{77u, 88u};
            Require(!edge.CanAllocate(1u, 8u) && !edge.Allocate(1u, 8u, out) && Same(out, {77u, 88u}) && edge.Validate(), "Align-up wrapped u64");
            auto tail = Allocate(edge, 3u);
            Free(edge, almost_all);
            Free(edge, tail);
            Full(edge);
        }
    }
    u64 FaultCases(bool freeing)
    {// RANGE-07: inject at every allocation site through first success, including intermediate split/free metadata.
        u64 failures = 0u;
        for (long fail_after = 0; fail_after != 64; ++fail_after)
        {
            FreeRangeAllocator allocator(64u);
            AllocationRange original, out{77u, 88u};
            if (freeing)
            {
                auto left = Allocate(allocator, 16u);
                original = Allocate(allocator, 16u);
                auto right = Allocate(allocator, 32u);
                Free(allocator, left);
                Free(allocator, right);
            }
            else
                original = Allocate(allocator, 1u);
            const auto available = allocator.AvailableSize(), live = allocator.AllocationCount(), nodes = allocator.FreeRangeCount();
            bool threw = false, success = false;
            s_fail_after = fail_after;
            try
            {
                success = freeing ? allocator.Free(original._offset, original._size) : allocator.Allocate(4u, 8u, out);
            }
            catch (const std::bad_alloc &)
            {
                threw = true;
            }
            s_fail_after = -1;
            if (threw)
            {
                ++failures;
                Require(allocator.Validate() && allocator.AvailableSize() == available && allocator.AllocationCount() == live &&
                                allocator.FreeRangeCount() == nodes && Same(out, {77u, 88u}),
                        "OOM changed published state/output");
                if (freeing) Free(allocator, original);
                else
                {
                    auto retry = Allocate(allocator, 4u, 8u);
                    Free(allocator, retry);
                    Free(allocator, original);
                }
                Full(allocator);
            }
            else
            {
                Require(success && allocator.Validate() && failures >= 2u, "OOM injection missed metadata sites");
                if (freeing) Full(allocator);
                else
                {
                    Free(allocator, out);
                    Free(allocator, original);
                    Full(allocator);
                }
                return failures;
            }
        }
        throw std::runtime_error("OOM sequence never succeeded");
    }
    u64 Random(u64 &state)
    {
        state ^= state << 13u;
        state ^= state >> 7u;
        state ^= state << 17u;
        return state;
    }
    std::vector<AllocationRange> Holes(std::vector<AllocationRange> live, u64 capacity)
    {
        std::sort(live.begin(), live.end(), [](auto a, auto b) { return a._offset < b._offset; });
        std::vector<AllocationRange> holes;
        u64 cursor = 0u;
        for (auto range: live)
        {
            if (range._offset != cursor) holes.push_back({cursor, range._offset - cursor});
            cursor = range._offset + range._size;
        }
        if (cursor != capacity) holes.push_back({cursor, capacity - cursor});
        return holes;
    }
    void RandomCases(bool large)
    {// RANGE-08: independent bitmap and sorted interval oracles, each 10 seeds x10,000 operations.
        for (u64 seed = 1u; seed <= 10u; ++seed)
        {
            const u64 capacity = large ? (5ull << 30u) + 65537u : 4096u;
            FreeRangeAllocator allocator(capacity);
            std::vector<AllocationRange> live;
            std::vector<unsigned char> bitmap(large ? 0u : static_cast<std::size_t>(capacity), 0u);
            u64 state = seed * 0x9e3779b97f4a7c15ull;
            s_seed = seed;
            s_large = large;
            s_history = {};
            for (u64 step = 0u; step < 10000u; ++step)
            {
                s_step = step;
                if (!live.empty() && (live.size() >= 96u || Random(state) % 100u < 43u))
                {
                    const auto index = static_cast<std::size_t>(Random(state) % live.size());
                    const auto range = live[index];
                    s_history[step % s_history.size()] = {true, range._offset, range._size, 1u};
                    Free(allocator, range);
                    if (!large)
                        for (u64 i = range._offset; i < range._offset + range._size; ++i)
                        {
                            Require(bitmap[i] == 1u, "Bitmap free mismatch");
                            bitmap[i] = 0u;
                        }
                    live.erase(live.begin() + index);
                }
                else
                {
                    const u64 size_exponent = Random(state) % 31u;
                    const u64 size = large ? 1u + Random(state) % (1ull << size_exponent) : 1u + Random(state) % 513u;
                    const u64 alignment = 1ull << (Random(state) % (large ? 24u : 13u));
                    s_history[step % s_history.size()] = {false, 0u, size, alignment};
                    bool possible = false;
                    u64 best_raw = std::numeric_limits<u64>::max();
                    const auto holes = Holes(live, capacity);
                    if (large)
                    {
                        for (auto hole: holes)
                        {
                            const u64 aligned = (hole._offset / alignment + (hole._offset % alignment != 0u)) * alignment;
                            if (aligned <= hole._offset + hole._size && size <= hole._offset + hole._size - aligned)
                            {
                                possible = true;
                                best_raw = std::min(best_raw, hole._size);
                            }
                        }
                    }
                    else
                    {
                        for (u64 offset = 0u; offset <= capacity - std::min(size, capacity); offset += alignment)
                        {
                            if (size > capacity - offset) break;
                            bool clear = true;
                            for (u64 i = offset; i < offset + size; ++i)
                                if (bitmap[i])
                                {
                                    clear = false;
                                    break;
                                }
                            if (clear)
                            {
                                possible = true;
                                break;
                            }
                        }
                    }
                    Require(allocator.CanAllocate(size, alignment) == possible, "CanAllocate differs from independent oracle");
                    AllocationRange range{77u, 88u};
                    const bool success = allocator.Allocate(size, alignment, range);
                    Require(success == possible, "Allocate feasibility differs from independent oracle");
                    if (success)
                    {
                        Require(range._size == size && range._offset % alignment == 0u && range._offset <= capacity && size <= capacity - range._offset,
                                "Random allocation outside aligned capacity");
                        bool contained = false;
                        for (auto hole: holes)
                            if (range._offset >= hole._offset && range._offset - hole._offset <= hole._size &&
                                size <= hole._size - (range._offset - hole._offset))
                            {
                                contained = true;
                                if (large) Require(hole._size == best_raw, "Best fit used larger raw hole");
                                break;
                            }
                        Require(contained, "Random live allocations overlap");
                        if (!large)
                            for (u64 i = range._offset; i < range._offset + size; ++i)
                            {
                                Require(bitmap[i] == 0u, "Bitmap allocation overlap");
                                bitmap[i] = 1u;
                            }
                        live.push_back(range);
                    }
                    else
                        Require(Same(range, {77u, 88u}), "Random failed allocation changed output");
                }
                u64 used = 0u;
                for (auto range: live) used += range._size;
                const auto holes = Holes(live, capacity);
                u64 largest = 0u;
                for (auto hole: holes) largest = std::max(largest, hole._size);
                Require(allocator.Validate() && allocator.AllocationCount() == live.size() && allocator.AvailableSize() == capacity - used &&
                                allocator.FreeRangeCount() == holes.size() && allocator.LargestFreeRange() == largest,
                        "Random oracle/statistics conservation failed");
            }
            for (auto range: live) Free(allocator, range);
            Full(allocator);
        }
    }
}// namespace
int main(int argc, char **argv)
{
    try
    {
        FixedCases();
        const auto split_failures = FaultCases(false), free_failures = FaultCases(true);
        RandomCases(false);
        RandomCases(true);
        const std::string result = "{\"status\":\"PASS\",\"range_cases\":8,\"random_workloads\":2,\"seeds_per_workload\":10,"
                                   "\"operations_per_seed\":10000,\"total_random_operations\":200000,\"checks\":" +
                                   std::to_string(s_checks) + ",\"split_oom_sites\":" + std::to_string(split_failures) +
                                   ",\"free_oom_sites\":" + std::to_string(free_failures) + "}";
        std::cout << result << '\n';
        if (argc > 1)
        {
            std::ofstream output(argv[1]);
            output << result << '\n';
            if (!output.good()) return 2;
        }
        return 0;
    }
    catch (const std::exception &error)
    {
        s_fail_after = -1;
        std::cerr << "FAIL: " << error.what() << " workload=" << (s_large ? "interval" : "bitmap") << " seed=" << s_seed << " step=" << s_step << '\n';
        for (u64 i = s_step < 31u ? 0u : s_step - 31u; i <= s_step; ++i)
        {
            const auto &op = s_history[i % s_history.size()];
            std::cerr << i << ' ' << (op._free ? "free" : "allocate") << ' ' << op._offset << ' ' << op._size << ' ' << op._alignment << '\n';
        }
        return 1;
    }
}
