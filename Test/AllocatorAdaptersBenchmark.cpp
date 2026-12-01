#include "Framework/Common/ScratchAllocator.h"
#include "Framework/Core/Containers/AllocatorContainers.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace
{
    using namespace Ailu;
    constexpr u32 kSampleCount = 7u;
    constexpr u32 kVectorIterations = 4000u;
    constexpr u32 kHashIterations = 1000u;
    constexpr u32 kVectorSize = 256u;
    constexpr u32 kHashSize = 64u;
    volatile u64 s_checksum = 0u;

    template<typename Container>
    u64 FillVector(Container &values)
    {
        values.reserve(kVectorSize);
        for (u32 index = 0u; index < kVectorSize; ++index) values.push_back(index);
        u64 sum = 0u;
        for (auto value: values) sum += value;
        return sum;
    }

    template<typename Container>
    u64 FillHash(Container &values)
    {
        values.reserve(kHashSize);
        for (u32 index = 0u; index < kHashSize; ++index) values.emplace(index, index * 3u);
        u64 sum = 0u;
        for (u32 index = 0u; index < kHashSize; ++index) sum += values.at(index);
        return sum;
    }

    struct Case
    {
        const char *_name;
        u32 _iterations;
        u64 (*_batch)(LinearAllocator &);
        std::array<f64, kSampleCount> _samples{};
        u64 _heap_allocations = 0u;
        u64 _page_growth = 0u;
        u64 _reserved_bytes = 0u;
    };
}// namespace

int main(int argc, char **argv)
{
    if (argc != 2)
    {
        std::cerr << "Usage: AllocatorAdaptersBenchmark <csv-path>\n";
        return 2;
    }
    Allocator::Init();
    u64 final_bytes = 0u;
    {
        LinearAllocator scratch(256u * 1024u);
        std::array<Case, 6> cases{{{"vector_crt", kVectorIterations,
                                    [](LinearAllocator &)
                                    {
                                        std::vector<u64> values;
                                        return FillVector(values);
                                    }},
                                   {"vector_heap", kVectorIterations,
                                    [](LinearAllocator &)
                                    {
                                        HeapVector<u64, EMemoryTag::kTemporary> values;
                                        return FillVector(values);
                                    }},
                                   {"vector_scratch", kVectorIterations,
                                    [](LinearAllocator &allocator)
                                    {
                                        ScratchScope scope(allocator);
                                        ScratchVector<u64> values(scope.Resource());
                                        return FillVector(values);
                                    }},
                                   {"hash_crt", kHashIterations,
                                    [](LinearAllocator &)
                                    {
                                        std::unordered_map<u32, u32> values;
                                        return FillHash(values);
                                    }},
                                   {"hash_heap", kHashIterations,
                                    [](LinearAllocator &)
                                    {
                                        HeapHashMap<u32, u32, EMemoryTag::kTemporary> values;
                                        return FillHash(values);
                                    }},
                                   {"hash_scratch", kHashIterations, [](LinearAllocator &allocator)
                                    {
                                        ScratchScope scope(allocator);
                                        ScratchHashMap<u32, u32> values(scope.Resource());
                                        return FillHash(values);
                                    }}}};
        for (auto &entry: cases)
            for (u32 warmup = 0u; warmup < 100u; ++warmup) s_checksum = entry._batch(scratch);
        for (u32 sample = 0u; sample < kSampleCount; ++sample)
            for (u32 offset = 0u; offset < cases.size(); ++offset)
            {
                auto &entry = cases[(offset + sample) % cases.size()];// Rotate order rather than measuring all CRT samples first.
                AllocatorGlobalSnapshot before, after;
                Allocator::Get().CaptureGlobalSnapshot(before);
                const u64 growth = scratch.PageGrowthCount();
                const auto begin = std::chrono::steady_clock::now();
                u64 checksum = 0u;
                for (u32 iteration = 0u; iteration < entry._iterations; ++iteration) checksum += entry._batch(scratch);
                entry._samples[sample] = std::chrono::duration<f64, std::nano>(std::chrono::steady_clock::now() - begin).count() / entry._iterations;
                s_checksum = checksum;
                const u64 expected = entry._name[0] == 'v' ? static_cast<u64>(kVectorSize) * (kVectorSize - 1u) / 2u
                                                           : static_cast<u64>(kHashSize) * (kHashSize - 1u) * 3u / 2u;
                if (checksum != expected * entry._iterations)
                {
                    std::cerr << "Checksum mismatch\n";
                    return 1;
                }
                Allocator::Get().CaptureGlobalSnapshot(after);
                entry._heap_allocations += after._total_allocation_count - before._total_allocation_count;
                entry._page_growth += scratch.PageGrowthCount() - growth;
                entry._reserved_bytes = scratch.TotalSize();
            }
        const std::filesystem::path path(argv[1]);
        std::ofstream output(path);
        if (!output)
        {
            std::cerr << "Cannot open output\n";
            return 2;
        }
        output << "name,iterations_per_sample,median_ns_per_batch,min_ns_per_batch,max_ns_per_batch,engine_allocations_all_samples,warm_page_growth,scratch_"
                  "reserved_bytes";
        for (u32 sample = 0u; sample < kSampleCount; ++sample) output << ",sample_" << sample << "_ns";
        output << '\n';
        for (const auto &entry: cases)
        {
            auto sorted = entry._samples;
            std::sort(sorted.begin(), sorted.end());
            output << entry._name << ',' << entry._iterations << ',' << sorted[kSampleCount / 2u] << ',' << sorted.front() << ',' << sorted.back() << ','
                   << entry._heap_allocations << ',' << entry._page_growth << ',' << entry._reserved_bytes;
            for (auto value: entry._samples) output << ',' << value;
            output << '\n';
            std::cout << entry._name << " median_ns_per_batch=" << sorted[kSampleCount / 2u] << " engine_allocations=" << entry._heap_allocations
                      << " warm_page_growth=" << entry._page_growth << '\n';
        }
    }
    final_bytes = Allocator::Get().TotalAllocated();
    Allocator::Shutdown();
    if (final_bytes != 0u)
    {
        std::cerr << "Benchmark leaked allocator storage\n";
        return 1;
    }
    return 0;
}
