#include "Scene/CloudCoveragePaint.h"

#include <bit>
#include <limits>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace Ailu::ECS::CloudCoveragePaint;

static void Check(bool valid, const char *message)
{
    if (!valid)
        throw std::runtime_error(message);
}

int main()
{
    Grid grid{};
    Check(Encode(grid).empty(), "Empty paint is compact");
    Check(Resolve(grid, .65f, .5f, .5f) == .65f, "Unset cells use the base");
    Stamp(grid, .5f, .5f, .15f, 0.0f, false);
    Check(Resolve(grid, .85f, .5f, .5f) == 0.0f, "An authored clear hole overrides cloud");
    Check(Resolve(grid, .85f, .1f, .1f) == .85f, "No changes outside the brush");
    Check(Resolve(grid, .35f, .5f, .5f) == 0.0f, "The hole survives replacing the base map");
    Check(Resolve(grid, .85f, .63f, .5f) > 0.0f && Resolve(grid, .85f, .63f, .5f) < .85f, "Feathered edge");
    auto encoded = Encode(grid);
    Check(Encode(Decode(encoded)) == encoded, "Paint serialization round trip");
    encoded.at(1) = 'z';
    Check(Encode(Decode(encoded)).empty(), "Malformed paint is ignored");
    Stamp(grid, .5f, .5f, .15f, 1.0f, true);
    Check(Resolve(grid, .62f, .5f, .5f) == .62f, "Erase restores the base");
    Stamp(grid, .30f, .30f, .1f, 1.0f, false);
    Check(Resolve(grid, 0.0f, .30f, .30f) == 1.0f, "Pure hand painting works on a blank map");
    Check(Resolve(grid, 0.0f, .72f, .72f) == 0.0f, "No clouds grow in unpainted blank space");
    Grid brush{};
    const auto left = [](float x, float) { return x < .5f; };
    StampBrush(brush, .5f, .5f, .12f, 1.f, false, .5f, .4f, left);
    Check(Resolve(brush, .25f, .48f, .5f) > .6f && Resolve(brush, .25f, .48f, .5f) < .65f, "Soft-strength add");
    Check(Resolve(brush, .25f, .53f, .5f) == .25f, "Region mask clips stamp texels");
    StampBrush(brush, .5f, .5f, .12f, 0.f, false, 1.f, .4f, left);
    Check(Resolve(brush, .25f, .48f, .5f) == 0.f, "Cut is different from restore");
    StampBrush(brush, .5f, .5f, .5f, 0.f, true, 1.f, 0.f, [](float, float) { return true; });
    Check(Encode(brush).empty() && Resolve(brush, .25f, .48f, .5f) == .25f, "Restore can remove the last override");

    const auto off = NormalizeSourceRemap(0u, .25f, .75f);
    const auto linear_identity = NormalizeSourceRemap(1u, 0.0f, 1.0f);
    for (int i = 0; i <= 4096; ++i)
    {
        const float value = i / 4096.0f;
        Check(std::bit_cast<std::uint32_t>(off.Apply(value)) == std::bit_cast<std::uint32_t>(value), "Off is bit-exact");
        Check(std::bit_cast<std::uint32_t>(linear_identity.Apply(value)) == std::bit_cast<std::uint32_t>(value), "Full linear is bit-exact");
    }
    const auto linear = NormalizeSourceRemap(1u, .25f, .75f);
    const auto smooth = NormalizeSourceRemap(2u, .25f, .75f);
    Check(linear.Apply(.25f) == 0.f && linear.Apply(.5f) == .5f && linear.Apply(.75f) == 1.f, "Linear endpoints and midpoint");
    Check(smooth.Apply(.25f) == 0.f && smooth.Apply(.375f) == .15625f && smooth.Apply(.5f) == .5f && smooth.Apply(.75f) == 1.f,
          "Smoothstep thresholds, midpoint and cubic shoulder");
    Check(NormalizeSourceRemap(2u, .25f, .8f) != smooth && NormalizeSourceRemap(2u, .2f, .75f) != smooth && linear != smooth,
          "Each effective threshold and mode invalidates the baked key");
    Check(NormalizeSourceRemap(2u, .6f, .4f) == off && NormalizeSourceRemap(2u, .5f, .5f) == off &&
              NormalizeSourceRemap(2u, std::numeric_limits<float>::infinity(), 1.f) == off && NormalizeSourceRemap(99u, .25f, .75f) == off,
          "Invalid mode/ranges safely fall back to identity");
    const float source = smooth.Apply(.375f);
    Check(Resolve(grid, source, .30f, .30f) == 1.f, "Paint target overrides remapped source");
    Stamp(grid, .30f, .30f, .1f, 0.f, true);
    Check(Resolve(grid, source, .30f, .30f) == source, "Erase restores remapped source");

    // The runtime advected path bakes fixed-paint RG=(retain, add) coefficients instead
    // of the moving base. Sampling them bilinearly must equal the old base-lerp resolve.
    Grid affine{};
    Stamp(affine, .35f, .40f, .12f, 0.0f, false);
    Stamp(affine, .55f, .45f, .10f, 0.85f, false);
    Stamp(affine, .45f, .52f, .08f, 0.20f, true);
    Stamp(affine, .70f, .30f, .15f, 0.30f, false);
    const auto sample_affine = [&](float u, float v, bool quantized)
    {
        const float x = std::clamp(u * kSize - .5f, 0.0f, float(kSize - 1));
        const float y = std::clamp(v * kSize - .5f, 0.0f, float(kSize - 1));
        const int x0 = int(x), y0 = int(y);
        const int x1 = std::min(x0 + 1, kSize - 1), y1 = std::min(y0 + 1, kSize - 1);
        const auto value = [&](int ix, int iy) {
            const auto p = affine[iy * kSize + ix];
            float w = p._weight / 255.0f, target = p._target / 255.0f;
            if (quantized)
            {
                w = std::lround(w * 255.0f) / 255.0f;
                target = std::lround(target * 255.0f) / 255.0f;
            }
            return std::array<float, 2>{
                quantized ? Quantize(1.0f - p._weight / 255.0f) / 255.0f : 1.0f - w,
                quantized ? Quantize((p._weight / 255.0f) * (p._target / 255.0f)) / 255.0f : w * target};
        };
        const auto a0 = value(x0, y0), a1 = value(x1, y0), a2 = value(x0, y1), a3 = value(x1, y1);
        const float tx = x - x0, ty = y - y0;
        return std::array<float, 2>{
            std::lerp(std::lerp(a0[0], a1[0], tx), std::lerp(a2[0], a3[0], tx), ty),
            std::lerp(std::lerp(a0[1], a1[1], tx), std::lerp(a2[1], a3[1], tx), ty)};
    };
    for (int i = 0; i <= 64; ++i)
    {
        for (int j = 0; j <= 64; ++j)
        {
            const float u = i / 64.0f, v = j / 64.0f;
            for (const float base : {0.0f, 0.23f, 0.5f, 0.91f, 1.0f})
            {
                const float expected = Resolve(affine, base, u, v);
                const auto coeff = sample_affine(u, v, false);
                Check(std::abs(std::clamp(coeff[0] * base + coeff[1], 0.0f, 1.0f) - expected) < 1.0e-5f,
                      "Affine (retain, add) coefficients reproduce painted resolve");
                const auto baked = sample_affine(u, v, true);
                Check(std::abs(std::clamp(baked[0] * base + baked[1], 0.0f, 1.0f) - expected) < 1.0f / 255.0f + 1.0e-5f,
                      "Baked affine coefficients stay within 8-bit quantization");
            }
        }
    }
    std::cout << "PASS: separate clear/unset, feather, erase, base replacement, persistence, manual paint, affine paint overlay\n";
}
