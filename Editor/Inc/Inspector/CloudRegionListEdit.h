#pragma once
#include "Scene/CloudStructureCurves.h"
#include <cstdint>
#include <utility>

namespace Ailu::Editor
{
    // Region records and lattice payloads share slot indices. Compact them together;
    // the global coverage/paint data is world-space and does not belong to a slot.
    template<typename Region>
    bool EraseCloudRegionSlot(std::array<Region, ECS::CloudStructureCurves::kRegionSlots> &regions,
                              std::string &payload, std::uint32_t &count,
                              std::uint32_t &selected, std::uint32_t index)
    {
        namespace Curves = ECS::CloudStructureCurves;
        const auto active = std::min(count, static_cast<std::uint32_t>(regions.size()));
        if (index >= active)
            return false;
        const auto curves = Curves::RegionCurves(payload);
        std::string next;
        for (std::uint32_t i = 0; i < regions.size(); ++i)
        {
            if (i < index)
                next = Curves::WithRegionCurve(next, i, curves[i]);
            else if (i + 1u < regions.size())
            {
                regions[i] = regions[i + 1u];
                next = Curves::WithRegionCurve(next, i, curves[i + 1u]);
            }
            else
                regions[i] = Region{};
        }
        payload = std::move(next);
        count = active - 1u;
        selected = count ? std::min(index, count - 1u) : 0u;
        return true;
    }
}
