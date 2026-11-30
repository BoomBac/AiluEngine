#include "RHI/DX12/Page.h"
#include <cstdio>
#include <map>
using namespace Ailu;
using Ailu::RHI::DX12::Page;
class InspectPage : public Page
{
public:
    using Page::Page;
    std::size_t NodeCount() const { return _lut_free_block_by_offset.size(); }
    u64 LargestFree() const { return _lut_free_block_by_size.empty() ? 0 : _lut_free_block_by_size.rbegin()->first; }
};
int main()
{
    InspectPage exact(0, 256);
    const auto exact_offset = exact.Allocate(256);
    const bool exact_red = exact_offset == 0 && exact.AvailableSize() == 0 && exact.NodeCount() != 0 && exact.LargestFree() == 0;
    std::printf("{\"case\":\"exact-fit\",\"scope\":\"original-Page.cpp\",\"expected_free_nodes\":0,"
                "\"actual_free_nodes\":%zu,\"red_reproduced\":%s}\n", exact.NodeCount(), exact_red ? "true" : "false");
    InspectPage counter(1, 131072);
    const auto counter_offset = counter.Allocate(131072);
    counter.Free(counter_offset, 131072, 1);
    const auto reported = counter.ReleaseAllStaleBlock(1);
    const bool counter_red = reported == 0 && counter.AvailableSize() == 131072;
    std::printf("{\"case\":\"release-byte-truncation\",\"scope\":\"original-Page.cpp\",\"expected_reported_bytes\":131072,"
                "\"actual_reported_bytes\":%u,\"actual_free_bytes\":%llu,\"red_reproduced\":%s}\n",
                static_cast<unsigned>(reported), counter.AvailableSize(), counter_red ? "true" : "false");
    InspectPage fragmented(2, 1024);
    for (u32 i = 0; i < 4; ++i) { if (fragmented.Allocate(256) != i * 256) return 90; }
    fragmented.Free(0, 256, 1);
    fragmented.Free(512, 256, 1);
    fragmented.ReleaseAllStaleBlock(1);
    InspectPage spare(3, 1024);
    std::multimap<u32, u16> total_free_lut{{static_cast<u32>(fragmented.AvailableSize()), u16{0}}, {static_cast<u32>(spare.AvailableSize()), u16{1}}};
    const auto selected = total_free_lut.lower_bound(384);
    const auto selected_result = selected->second == 0 ? fragmented.Allocate(384) : spare.Allocate(384);
    const bool fragment_red = selected->second == 0 && selected_result == -1 && spare.HasSpace(384);
    std::printf("{\"case\":\"fragmented-page-selection\",\"scope\":\"manager-policy-model-plus-original-Page.cpp\",\"request_bytes\":384,"
                "\"selected_total_free\":%llu,\"selected_largest_free\":%llu,\"selected_result\":%lld,"
                "\"alternative_page_fits\":true,\"red_reproduced\":%s}\n",
                fragmented.AvailableSize(), fragmented.LargestFree(), selected_result, fragment_red ? "true" : "false");
    constexpr u64 kDefaultPageSize = 2097152;
    constexpr u64 kLargeRequest = kDefaultPageSize + 256;
    InspectPage default_page(4, kDefaultPageSize);
    const auto large_result = default_page.Allocate(kLargeRequest);
    InspectPage large_page(5, kLargeRequest);
    const bool large_red = large_result == -1 && large_page.Allocate(kLargeRequest) == 0;
    std::printf("{\"case\":\"oversized-page-request\",\"scope\":\"manager-policy-model-plus-original-Page.cpp\",\"request_bytes\":%llu,"
                "\"default_page_bytes\":%llu,\"actual_offset\":%lld,\"request_sized_page_fits\":true,\"red_reproduced\":%s}\n",
                kLargeRequest, kDefaultPageSize, large_result, large_red ? "true" : "false");
    if (!(exact_red && counter_red && fragment_red && large_red)) return 91;
    return 1; // Expected RED: original behavior violates all four desired invariants/policies.
}
