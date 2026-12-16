#include "Widgets/GameViewPreviewLayout.h"
#include <cmath>
#include <iostream>
using namespace Ailu::Editor;
using namespace Ailu::Math;
int main()
{
    unsigned failures = 0;
    auto check = [&](bool condition, const char *message)
    {
        if (!condition)
        {
            ++failures;
            std::cerr << message << '\n';
        }
    };
    GameViewPreviewSettings settings;
    settings._resolution_mode = EGameViewResolutionMode::kFixedResolution;
    settings._resolution = {2400u, 1080u};
    check(ResolveGameViewOutputSize(settings, {1000.0f, 600.0f}) == settings._resolution, "fixed output");
    auto layout = CalculateGameViewPreviewLayout(settings, {0.0f, 0.0f, 1000.0f, 600.0f}, settings._resolution);
    check(std::abs(layout._image_rect.z - 1000.0f) < 0.01f && std::abs(layout._image_rect.w - 450.0f) < 0.01f &&
          std::abs(layout._image_rect.y - 75.0f) < 0.01f, "fit 2400x1080");
    settings._resolution_mode = EGameViewResolutionMode::kFixedAspect;
    check(ResolveGameViewOutputSize(settings, {1000.0f, 600.0f}) == Vector2UInt(1000u, 563u), "fixed aspect");
    settings._aspect_ratio = {9u, 16u};
    check(ResolveGameViewOutputSize(settings, {1000.0f, 600.0f}) == Vector2UInt(338u, 600u), "portrait");
    settings._aspect_ratio = {0u, 16u};
    check(ResolveGameViewOutputSize(settings, {1000.0f, 600.0f}) == Vector2UInt::kZero, "invalid aspect");
    settings._resolution_mode = EGameViewResolutionMode::kFixedResolution;
    settings._resolution = {4096u, 1080u};
    check(ResolveGameViewOutputSize(settings, {1000.0f, 600.0f}) == Vector2UInt::kZero, "reject oversized");
    settings._resolution = {2400u, 1080u};
    check(ResolveGameViewOutputSize(settings, {0.0f, 600.0f}) == Vector2UInt::kZero, "hidden content");
    settings._resolution_mode = EGameViewResolutionMode::kFreeAspect;
    check(ResolveGameViewOutputSize(settings, {800.0f, 600.0f}) == Vector2UInt(800u, 600u), "free output");
    settings._fit_to_window = false;
    settings._pan = {100000.0f, -100000.0f};
    for (float zoom : {0.25f, 0.5f, 1.0f, 2.0f})
    {
        settings._zoom = zoom;
        layout = CalculateGameViewPreviewLayout(settings, {100.0f, 50.0f, 1000.0f, 600.0f}, {2400u, 1080u});
        check(std::abs(layout._image_rect.z - 2400.0f * zoom) < 0.01f, "physical pixel zoom");
        Vector2f output;
        const Vector2f point = layout._visible_rect.xy + layout._visible_rect.zw * 0.5f;
        check(MapGameViewPointer(layout, point, output), "visible mapping");
        const Vector2f round_trip{layout._image_rect.x + output.x * zoom, layout._image_rect.y + output.y * zoom};
        check(std::abs(round_trip.x - point.x) < 0.01f && std::abs(round_trip.y - point.y) < 0.01f, "mapping round trip");
        check(!MapGameViewPointer(layout, {layout._visible_rect.x + layout._visible_rect.z, point.y}, output), "half open clip edge");
        check(!MapGameViewPointer(layout, {100.0f, 49.0f}, output), "toolbar excluded");
    }
    for (float dpi : {1.0f, 1.5f, 2.0f})
    {
        settings._zoom = 1.0f;
        layout = CalculateGameViewPreviewLayout(settings, {0.0f, 0.0f, 1000.0f * dpi, 600.0f * dpi}, {2400u, 1080u});
        check(layout._image_rect.z == 2400.0f && layout._image_rect.w == 1080.0f, "100 percent remains physical 1:1 at any host DPI");
    }
    // Pan clamping keeps smaller axes centered and clamps larger axes cleanly.
    const Vector2f clamped_small = ClampGameViewPan({500.0f, -500.0f}, {600.0f, 400.0f}, {1000.0f, 600.0f});
    check(clamped_small.x == 0.0f && clamped_small.y == 0.0f, "smaller axis pan clamps to zero");
    const Vector2f clamped_large = ClampGameViewPan({5000.0f, -5000.0f}, {2400.0f, 1080.0f}, {1000.0f, 600.0f});
    check(std::abs(clamped_large.x - 700.0f) < 0.01f && std::abs(clamped_large.y + 240.0f) < 0.01f, "larger axis pan clamps to edge");
    // Fit mode ignores stored pan and preserves aspect ratio without distortion.
    settings._fit_to_window = true;
    settings._pan = {300.0f, -200.0f};
    layout = CalculateGameViewPreviewLayout(settings, {10.0f, 32.0f, 1000.0f, 600.0f}, {2400u, 1080u});
    check(std::abs(layout._image_rect.x - 10.0f) < 0.01f && std::abs(layout._image_rect.y - 107.0f) < 0.01f &&
          std::abs(layout._image_rect.z - 1000.0f) < 0.01f && std::abs(layout._image_rect.w - 450.0f) < 0.01f,
          "fit ignores pan and centers within offset content rect");
    std::cout << "GameViewPreviewLayoutSmoke: " << failures << " failures\n";
    return failures != 0u;
}
