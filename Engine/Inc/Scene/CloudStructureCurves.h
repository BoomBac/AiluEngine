#pragma once
#include "Scene/CloudStructureAtlas.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>

namespace Ailu::ECS::CloudStructureCurves
{
    inline constexpr int kGrid = 5;
    inline constexpr size_t kRegionSlots = 4;

    // Keep the existing single-region CS payload unchanged for old scenes.
    // CR1 packs four optional CS entries into the same reflected string field.
    inline std::array<std::string_view, kRegionSlots> RegionCurves(std::string_view payload)
    {
        std::array<std::string_view, kRegionSlots> curves{};
        if (!payload.starts_with("CR1:"))
        {
            curves[0] = payload;
            return curves;
        }
        payload.remove_prefix(4);
        for (size_t i = 0; i + 1 < curves.size(); ++i)
        {
            const auto separator = payload.find('|');
            if (separator == std::string_view::npos)
                return {};
            curves[i] = payload.substr(0, separator);
            payload.remove_prefix(separator + 1);
        }
        if (payload.find('|') != std::string_view::npos)
            return {};
        curves.back() = payload;
        return curves;
    }

    inline std::string WithRegionCurve(std::string_view payload, size_t region, std::string_view curve)
    {
        if (region >= kRegionSlots)
            return std::string(payload);
        auto curves = RegionCurves(payload);
        curves[region] = curve;
        if (std::all_of(curves.begin() + 1, curves.end(), [](std::string_view c) { return c.empty(); }))
            return std::string(curves[0]);
        std::string result("CR1:");
        for (size_t i = 0; i < curves.size(); ++i)
        {
            if (i > 0)
                result += '|';
            result += curves[i];
        }
        return result;
    }
    struct Column
    {
        // Heights are normalized to the conservative region; inner heights are relative to this column.
        uint8_t base = 30, top = 225, h1 = 48, h2 = 192, d1 = 235, d2 = 235;
    };
    using Grid = std::array<Column, kGrid * kGrid>;
    inline constexpr float Normal(uint8_t v) { return v / 255.0f; }
    inline uint8_t Quantize(float v) { return static_cast<uint8_t>(std::round(255.0f * std::clamp(v, 0.0f, 1.0f))); }
    inline constexpr uint8_t kMinimumSpan = 8;

    inline std::string Encode(const Grid &grid)
    {
        std::string s = "CS1:";
        constexpr char digits[] = "0123456789abcdef";
        for (const auto &c : grid)
            for (auto b : {c.base,c.top,c.h1,c.h2,c.d1,c.d2})
            {
                s += digits[b >> 4];
                s += digits[b & 15];
            }
        return s;
    }

    inline bool Decode(std::string_view s, Grid &out)
    {
        if (!s.starts_with("CS1:") || s.size() != 4 + kGrid*kGrid*12)
            return false;
        auto hex = [](char c) { return c >= '0' && c <= '9' ? c-'0' : c >= 'a' && c <= 'f' ? c-'a'+10 : -1; };
        Grid g{};
        size_t i = 4;
        for (auto &c : g)
        {
            for (auto *b : {&c.base,&c.top,&c.h1,&c.h2,&c.d1,&c.d2})
            {
                const int a = hex(s[i++]), n = hex(s[i++]);
                if (a < 0 || n < 0)
                    return false;
                *b = static_cast<uint8_t>(a*16+n);
            }
            if (c.top < c.base + kMinimumSpan || c.h1 > c.h2)
                return false;
        }
        out = g;
        return true;
    }

    inline float Cubic(float a, float b, float c, float d, float t)
    {
        const float u = 1.0f - t;
        return u*u*u*a + 3*u*u*t*b + 3*u*t*t*c + t*t*t*d;
    }

    inline float Density(const Column &c, float y)
    {
        const float lo = Normal(c.base), hi = Normal(c.top);
        if (y <= lo || y >= hi)
            return 0;
        const float target = (y - lo) / (hi - lo);
        float a = 0, b = 1;
        for (int iteration = 0; iteration < 14; ++iteration)
        {
            const float t = (a+b)*0.5f;
            if (Cubic(0, Normal(c.h1), Normal(c.h2), 1, t) < target)
                a = t;
            else
                b = t;
        }
        return Cubic(0, Normal(c.d1), Normal(c.d2), 0, (a+b)*0.5f);
    }

    inline uint16_t HalfUnit(float v)
    {
        if (v < 0x1p-14f)
            return static_cast<uint16_t>(std::round(std::ldexp(v, 24)));
        int e;
        const float m = std::frexp(v, &e);
        return static_cast<uint16_t>(((e+14) << 10) + static_cast<int>(std::round((2*m-1)*1024)));
    }

    inline void Bake(const Grid &grid, std::span<uint8_t,CloudStructureAtlas::kVoxelBytes> bytes)
    {
        constexpr int side = static_cast<int>(CloudStructureAtlas::kSide);
        std::array<std::array<float, side>, kGrid*kGrid> profiles{};
        for (size_t i = 0; i < grid.size(); ++i)
            for (int y = 0; y < side; ++y)
                profiles[i][y] = Density(grid[i], (y+0.5f)/side);
        for (int z = 0; z < side; ++z)
            for (int x = 0; x < side; ++x)
            {
                const float u = (x+0.5f)*(kGrid-1)/side, v = (z+0.5f)*(kGrid-1)/side;
                const int x0 = static_cast<int>(u), z0 = static_cast<int>(v);
                for (int y = 0; y < side; ++y)
                {
                    auto at = [&](int cx, int cz){ return profiles[cz*kGrid+cx][y]; };
                    const float value = std::lerp(std::lerp(at(x0,z0),at(x0+1,z0),u-x0),
                                                  std::lerp(at(x0,z0+1),at(x0+1,z0+1),u-x0),v-z0);
                    const uint16_t h = HalfUnit(value);
                    const size_t i = 2u*((z*side+y)*side+x);
                    bytes[i] = uint8_t(h);
                    bytes[i+1] = uint8_t(h >> 8);
                }
            }
    }
}
