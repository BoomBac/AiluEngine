#include "Inspector/CloudRegionListEdit.h"
#include <iostream>
#include <stdexcept>

using Ailu::Editor::EraseCloudRegionSlot;
namespace Curves = Ailu::ECS::CloudStructureCurves;

static void Check(bool value, const char *message)
{
    if (!value) throw std::runtime_error(message);
}

int main()
{
    unsigned cases = 0;
    const std::array<int,4> original{11,22,33,44};
    std::string original_payload;
    std::array<std::string,4> original_curves;
    for (unsigned i = 0; i < 4; ++i)
    {
        Curves::Grid grid{};
        grid[0].d1 = Curves::Quantize(0.1f * (i + 1));
        original_curves[i] = Curves::Encode(grid);
        if (i == 1) original_curves[i][2] = '0'; // disabled but authored lattice
        original_payload = Curves::WithRegionCurve(original_payload, i, original_curves[i]);
    }
    for (std::uint32_t count = 1; count <= 4; ++count)
        for (std::uint32_t index = 0; index < count; ++index)
        {
            auto regions = original;
            auto payload = original_payload;
            auto n = count, selected = index;
            Check(EraseCloudRegionSlot(regions,payload,n,selected,index), "remove active region");
            Check(n == count-1 && selected == (n ? std::min(index,n-1) : 0), "count and selection");
            const auto curves = Curves::RegionCurves(payload);
            for (unsigned i = 0; i < 4; ++i)
            {
                const unsigned old = i < index ? i : i+1;
                Check(regions[i] == (old < 4 ? original[old] : 0), "settings remain aligned");
                Check(curves[i] == (old < 4 ? std::string_view(original_curves[old]) : std::string_view{}), "curves remain aligned");
            }
            // Before/after snapshots retain the entire authored list for exact undo and redo.
            const auto after = regions;
            const auto after_payload = payload;
            regions = original; payload = original_payload; n = count; selected = index;
            Check(EraseCloudRegionSlot(regions,payload,n,selected,index) &&
                  regions == after && payload == after_payload, "repeat exact redo");
            ++cases;
        }
    auto regions = original;
    auto payload = original_curves[0]; // legacy single-region payload
    std::uint32_t n = 1, selected = 0;
    Check(EraseCloudRegionSlot(regions,payload,n,selected,0) && n == 0 && payload.empty(), "delete last legacy region");
    Check(!EraseCloudRegionSlot(regions,payload,n,selected,0), "empty list is not deletable");
    n = 2;
    Check(!EraseCloudRegionSlot(regions,payload,n,selected,2) && n == 2, "inactive slot is not deletable");
    std::cout << "PASS: " << cases << " region permutations, legacy last, empty and inactive slot\n";
}
