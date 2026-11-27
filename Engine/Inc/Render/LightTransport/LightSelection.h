#pragma once

#include "Render/LightTransport/TransportMath.h"
#include <span>

namespace Ailu::Render::LightTransport
{
    struct CpuLightSamplingData
    {
        float _pmf = 0.0f;
        float _alias_probability = 1.0f;
        uint _alias_index = 0u;
        uint _padding = 0u;
    };

    inline float EstimateLightSamplingWeight(float3 radiance, bool rectangle, float3 shape_u, float3 shape_v)
    {
        constexpr double kMinWeight = 1.0e-6;
        const bool finite = std::isfinite(radiance.x) && std::isfinite(radiance.y) && std::isfinite(radiance.z);
        const double luminance = finite ? std::max(0.0, double(radiance.x) * 0.2126 + double(radiance.y) * 0.7152 + double(radiance.z) * 0.0722) : 0.0;
        if (!std::isfinite(luminance) || luminance <= 0.0)
            return 0.0f;
        double shape_factor = 1.0;
        if (rectangle)
        {
            const double cx = double(shape_u.y) * shape_v.z - double(shape_u.z) * shape_v.y;
            const double cy = double(shape_u.z) * shape_v.x - double(shape_u.x) * shape_v.z;
            const double cz = double(shape_u.x) * shape_v.y - double(shape_u.y) * shape_v.x;
            shape_factor = std::sqrt(cx * cx + cy * cy + cz * cz);
            if (!std::isfinite(shape_factor))
                shape_factor = 0.0;
            shape_factor = std::max(kMinWeight, shape_factor);
        }
        return float(std::min(std::max(kMinWeight, luminance * shape_factor), double(std::numeric_limits<float>::max())));
    }

    // Entry is a value record with the four existing alias-table fields. GPU ABI stays owned by ShaderFeatureInterop.
    template<typename Entry>
    void BuildLightAliasTable(std::span<const float> weights, Vector<Entry> &sampling_table)
    {
        const uint count = static_cast<uint>(weights.size());
        sampling_table.clear();
        sampling_table.resize(count);
        if (count == 0u)
            return;
        double total = 0.0;
        for (float weight : weights)
            if (std::isfinite(weight) && weight > 0.0f)
                total += double(weight);
        if (!std::isfinite(total) || total <= 1.0e-12)
        {
            for (uint index = 0u; index < count; ++index)
                sampling_table[index] = {1.0f / float(count), 1.0f, index, 0u};
            return;
        }
        Vector<double> scaled(count);
        Vector<uint> small_entries, large_entries;
        small_entries.reserve(count);
        large_entries.reserve(count);
        for (uint index = 0u; index < count; ++index)
        {
            const float input = weights[index];
            const double weight = std::isfinite(input) && input > 0.0f ? double(input) : 0.0;
            const double pmf = weight / total;
            sampling_table[index] = {float(pmf), 1.0f, index, 0u};
            scaled[index] = pmf * double(count);
            (scaled[index] < 1.0 ? small_entries : large_entries).push_back(index);
        }
        while (!small_entries.empty() && !large_entries.empty())
        {
            const uint low = small_entries.back();
            small_entries.pop_back();
            const uint high = large_entries.back();
            large_entries.pop_back();
            sampling_table[low]._alias_probability = float(scaled[low]);
            sampling_table[low]._alias_index = high;
            scaled[high] += scaled[low] - 1.0;
            (scaled[high] < 1.0 ? small_entries : large_entries).push_back(high);
        }
        for (uint index : large_entries)
        {
            sampling_table[index]._alias_probability = 1.0f;
            sampling_table[index]._alias_index = index;
        }
        for (uint index : small_entries)
        {
            sampling_table[index]._alias_probability = 1.0f;
            sampling_table[index]._alias_index = index;
        }
    }
}
