#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/LinearAllocator.h"
#include "Framework/Common/ScratchAllocator.h"
#include "Render/FrameAllocator.h"

#include <chrono>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <array>
#include <string_view>
#include <vector>
#include <mutex>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;
    using Clock = std::chrono::steady_clock;
    constexpr u64 kPageSize = 4u * 1024u * 1024u;
    constexpr u64 kAllocationCount = 1u << 20u;
    constexpr u64 kFrameBatchSize = 1024u;
    constexpr u32 kSampleCount = 7u;
    volatile u8 s_touch_sink = 0u;

    void Touch(void *ptr)
    {
        if (ptr != nullptr)
        {
            *static_cast<volatile u8 *>(ptr) = 0x5au;
            s_touch_sink = *static_cast<volatile u8 *>(ptr);
        }
    }

    struct Result
    {
        const char *_name = "";
        f64 _allocations_per_second = 0.0;
        u64 _cold_page_growth = 0u;
        u64 _steady_page_growth = 0u;
        u64 _reserved_bytes = 0u;
    };

    class LegacyFrameAllocator
    {
    public:
        explicit LegacyFrameAllocator(u64 page_size = kPageSize) : _page_size(page_size) { AddPage(_page_size); }
        ~LegacyFrameAllocator()
        {
            for (auto &page : _pages)
                AL_FREE(page._data);
        }

        // The original allocator lived in a separate translation unit. Keep the same call boundary in this baseline.
        __declspec(noinline) void *Allocate(u64 size, u64 align)
        {
            if (size == 0u)
                return nullptr;
            if (align == 0u)
                align = 1u;
            std::lock_guard lock(_mutex);
            if (_pages.empty())
            {
                AddPage(_page_size);
                _current_page = 0u;
            }
            Page *page = &_pages[_current_page];
            u64 offset = Align(reinterpret_cast<uintptr_t>(page->_data + page->_offset), align) -
                         reinterpret_cast<uintptr_t>(page->_data);
            if (offset + size > page->_size)
            {
                if (_current_page + 1u < _pages.size())
                {
                    ++_current_page;
                    page = &_pages[_current_page];
                    page->_offset = 0u;
                }
                else
                {
                    const u64 request = (size + align - 1u) & ~(align - 1u);
                    AddPage(std::max(_page_size, request));
                    _current_page = _pages.size() - 1u;
                    page = &_pages[_current_page];
                }
                offset = Align(reinterpret_cast<uintptr_t>(page->_data + page->_offset), align) -
                         reinterpret_cast<uintptr_t>(page->_data);
                if (offset + size > page->_size)
                    return nullptr;
            }
            void *result = page->_data + offset;
            page->_offset = offset + size;
            _used_size += size;
            return result;
        }

        __declspec(noinline) void Reset()
        {
            std::lock_guard lock(_mutex);
            for (auto &page : _pages)
                page._offset = 0u;
            _current_page = 0u;
            _used_size = 0u;
        }

        u64 PageGrowthCount() const { return _growth_count; }
        u64 ReservedBytes() const { return _reserved_bytes; }

    private:
        struct Page
        {
            u8 *_data = nullptr;
            u64 _size = 0u;
            u64 _offset = 0u;
        };

        static uintptr_t Align(uintptr_t ptr, u64 align) { return (ptr + align - 1u) & ~(align - 1u); }

        void AddPage(u64 size)
        {
            auto *data = AL_ALLOC_TAG(EMemoryTag::kTemporary, u8, size);
            if (data == nullptr)
                return;
            _pages.push_back(Page{data, size, 0u});
            _reserved_bytes += size;
            ++_growth_count;
        }

        std::vector<Page> _pages;
        const u64 _page_size;
        mutable std::mutex _mutex;
        u64 _current_page = 0u;
        u64 _growth_count = 0u;
        u64 _reserved_bytes = 0u;
        u64 _used_size = 0u;
    };

    template<typename Fn, typename GrowthFn, typename ReservedFn>
    Result Run(const char *name, Fn &&batch, GrowthFn &&get_growth, ReservedFn &&get_reserved)
    {
        batch(); // cold allocation / warm-up
        const u64 cold_growth = get_growth();
        const u64 reserved = get_reserved();
        std::array<f64, kSampleCount> samples{};
        for (u32 sample = 0u; sample < kSampleCount; ++sample)
        {
            const auto start = Clock::now();
            for (u64 i = 0u; i < kAllocationCount / kFrameBatchSize; ++i)
                batch();
            samples[sample] = std::chrono::duration<f64>(Clock::now() - start).count();
        }
        std::sort(samples.begin(), samples.end());
        const u64 steady_growth = get_growth() - cold_growth;
        return Result{name, static_cast<f64>(kAllocationCount) / samples[kSampleCount / 2u], cold_growth, steady_growth, reserved};
    }

    void WriteResults(const std::filesystem::path &path, const std::vector<Result> &results)
    {
        if (!path.parent_path().empty())
            std::filesystem::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << "name,allocations_per_second,cold_page_growth,steady_page_growth,reserved_bytes\n";
        for (const auto &result : results)
            out << result._name << ',' << static_cast<u64>(result._allocations_per_second) << ',' << result._cold_page_growth << ','
                << result._steady_page_growth << ',' << result._reserved_bytes << '\n';
    }
}

int main(int argc, char **argv)
{
    std::filesystem::path output_path = L"F:/AiluEngine/TestArtifacts/LinearAllocator_20261130/benchmark.csv";
    for (int i = 1; i + 1 < argc; ++i)
        if (std::string_view(argv[i]) == "--out")
            output_path = argv[++i];

    Allocator::Init();
    InitializeThreadScratchAllocator();
    {
        std::vector<Result> results;
        std::vector<void *> batch_pointers(static_cast<size_t>(kFrameBatchSize));

        LegacyFrameAllocator legacy;
        results.push_back(Run("legacy_frame", [&]
        {
            for (u64 i = 0u; i < kFrameBatchSize; ++i)
                Touch(legacy.Allocate(64u, 16u));
            legacy.Reset();
        }, [&] { return legacy.PageGrowthCount(); }, [&] { return legacy.ReservedBytes(); }));

        FrameAllocator frame(kPageSize);
        results.push_back(Run("frame_allocator", [&]
        {
            for (u64 i = 0u; i < kFrameBatchSize; ++i)
                Touch(frame.Allocate(64u, 16u));
            frame.Reset();
        }, [&] { return frame.PageGrowthCount(); }, [&] { return frame.TotalSize(); }));

        auto &scratch = GetThreadScratchAllocator();
        results.push_back(Run("scratch_scope_batch", [&]
        {
            ScratchScope scope(scratch);
            for (u64 i = 0u; i < kFrameBatchSize; ++i)
                Touch(scope.Allocate(64u, 16u));
        }, [&] { return scratch.PageGrowthCount(); }, [&] { return scratch.TotalSize(); }));
        results.push_back(Run("scratch_scope_per_alloc", [&]
        {
            for (u64 i = 0u; i < kFrameBatchSize; ++i)
            {
                ScratchScope scope(scratch);
                Touch(scope.Allocate(64u, 16u));
            }
        }, [&] { return scratch.PageGrowthCount(); }, [&] { return scratch.TotalSize(); }));

        results.push_back(Run("malloc_free_batch", [&]
        {
            for (u64 i = 0u; i < kFrameBatchSize; ++i)
            {
                batch_pointers[static_cast<size_t>(i)] = std::malloc(64u);
                Touch(batch_pointers[static_cast<size_t>(i)]);
            }
            for (void *ptr : batch_pointers)
                std::free(ptr);
        }, [] { return 0u; }, [] { return 0u; }));

        results.push_back(Run("malloc_free_per_alloc", [&]
        {
            for (u64 i = 0u; i < kFrameBatchSize; ++i)
            {
                void *ptr = std::malloc(64u);
                Touch(ptr);
                std::free(ptr);
            }
        }, [] { return 0u; }, [] { return 0u; }));

        // Mixed sizes/alignments exercise padding and avoid specializing the comparison around 64B/16B requests.
        constexpr std::array<u64, 8u> kMixedSizes{1u, 7u, 31u, 65u, 3u, 127u, 128u, 15u};
        constexpr std::array<u64, 8u> kMixedAlignments{1u, 8u, 16u, 64u, 4u, 256u, 32u, 8u};
        LegacyFrameAllocator legacy_mixed;
        results.push_back(Run("legacy_frame_mixed", [&]
        {
            for (u64 i = 0u; i < kFrameBatchSize; ++i)
                Touch(legacy_mixed.Allocate(kMixedSizes[i % kMixedSizes.size()], kMixedAlignments[i % kMixedAlignments.size()]));
            legacy_mixed.Reset();
        }, [&] { return legacy_mixed.PageGrowthCount(); }, [&] { return legacy_mixed.ReservedBytes(); }));

        FrameAllocator frame_mixed(kPageSize);
        results.push_back(Run("frame_allocator_mixed", [&]
        {
            for (u64 i = 0u; i < kFrameBatchSize; ++i)
                Touch(frame_mixed.Allocate(kMixedSizes[i % kMixedSizes.size()], kMixedAlignments[i % kMixedAlignments.size()]));
            frame_mixed.Reset();
        }, [&] { return frame_mixed.PageGrowthCount(); }, [&] { return frame_mixed.TotalSize(); }));

        WriteResults(output_path, results);
        for (const auto &result : results)
            std::cout << result._name << " allocations/s=" << static_cast<u64>(result._allocations_per_second)
                      << " cold_growth=" << result._cold_page_growth << " steady_growth=" << result._steady_page_growth
                      << " reserved=" << result._reserved_bytes << '\n';

    if (!ShutdownThreadScratchAllocator())
    {
        std::cerr << "Failed to shut down thread scratch allocator.\n";
        return 1;
    }
    }
    Allocator::Shutdown();
    return 0;
}
