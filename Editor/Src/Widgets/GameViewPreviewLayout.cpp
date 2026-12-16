#include "Widgets/GameViewPreviewLayout.h"
#include <algorithm>
#include <cmath>

namespace Ailu::Editor
{
    using namespace Math;
    bool IsGameViewOutputSizeValid(Vector2UInt size)
    {
        return size.x > 0u && size.y > 0u && size.x <= kMaxGameViewOutputSize && size.y <= kMaxGameViewOutputSize;
    }
    Vector2UInt ResolveGameViewOutputSize(const GameViewPreviewSettings &settings, Vector2f content_pixels)
    {
        if (!std::isfinite(content_pixels.x) || !std::isfinite(content_pixels.y) || content_pixels.x < 1.0f || content_pixels.y < 1.0f)
            return Vector2UInt::kZero;
        if (settings._resolution_mode == EGameViewResolutionMode::kFixedResolution)
            return IsGameViewOutputSizeValid(settings._resolution) ? settings._resolution : Vector2UInt::kZero;
        if (settings._resolution_mode == EGameViewResolutionMode::kFixedAspect)
        {
            if (settings._aspect_ratio.x == 0u || settings._aspect_ratio.y == 0u)
                return Vector2UInt::kZero;
            const double aspect = double(settings._aspect_ratio.x) / settings._aspect_ratio.y;
            const double width = std::min(double(content_pixels.x), double(content_pixels.y) * aspect);
            content_pixels = {float(width), float(width / aspect)};
        }
        if (content_pixels.x > kMaxGameViewOutputSize + 0.49f || content_pixels.y > kMaxGameViewOutputSize + 0.49f)
            return Vector2UInt::kZero;
        const Vector2UInt size = {unsigned(std::round(content_pixels.x)), unsigned(std::round(content_pixels.y))};
        return IsGameViewOutputSizeValid(size) ? size : Vector2UInt::kZero;
    }
    Vector2f ClampGameViewPan(Vector2f pan, Vector2f image_size, Vector2f content_size)
    {
        const Vector2f limit = {std::max(0.0f, (image_size.x - content_size.x) * 0.5f),
                                std::max(0.0f, (image_size.y - content_size.y) * 0.5f)};
        return {std::clamp(pan.x, -limit.x, limit.x), std::clamp(pan.y, -limit.y, limit.y)};
    }
    bool MapGameViewPointer(const GameViewPreviewLayout &layout, Vector2f position, Vector2f &output_position)
    {
        const auto visible = layout._visible_rect;
        const auto image = layout._image_rect;
        if (image.z <= 0.0f || image.w <= 0.0f || position.x < visible.x || position.y < visible.y ||
            position.x >= visible.x + visible.z || position.y >= visible.y + visible.w)
            return false;
        output_position = {(position.x - image.x) / image.z * layout._output_size.x,
                           (position.y - image.y) / image.w * layout._output_size.y};
        return std::isfinite(output_position.x) && std::isfinite(output_position.y);
    }
    GameViewPreviewLayout CalculateGameViewPreviewLayout(const GameViewPreviewSettings &settings, Vector4f content_rect, Vector2UInt displayed_size)
    {
        GameViewPreviewLayout layout;
        layout._content_rect = content_rect;
        layout._output_size = displayed_size;
        if (!IsGameViewOutputSizeValid(displayed_size) || !std::isfinite(content_rect.z) || !std::isfinite(content_rect.w) ||
            content_rect.z <= 0.0f || content_rect.w <= 0.0f)
            return layout;
        layout._preview_scale = std::min(content_rect.z / displayed_size.x, content_rect.w / displayed_size.y);
        if (!settings._fit_to_window)
            layout._preview_scale = std::isfinite(settings._zoom) ? std::clamp(settings._zoom, 0.1f, 4.0f) : 1.0f;
        const Vector2f size{static_cast<float>(displayed_size.x) * layout._preview_scale,
                            static_cast<float>(displayed_size.y) * layout._preview_scale};
        const Vector2f pan = settings._fit_to_window ? Vector2f::kZero : ClampGameViewPan(settings._pan, size, content_rect.zw);
        layout._image_rect = {content_rect.x + (content_rect.z - size.x) * 0.5f, content_rect.y + (content_rect.w - size.y) * 0.5f, size.x, size.y};
        layout._image_rect.x += pan.x;
        layout._image_rect.y += pan.y;
        const f32 left = std::max(content_rect.x, layout._image_rect.x), top = std::max(content_rect.y, layout._image_rect.y);
        layout._visible_rect = {left, top, std::max(0.0f, std::min(content_rect.x + content_rect.z, layout._image_rect.x + size.x) - left),
                               std::max(0.0f, std::min(content_rect.y + content_rect.w, layout._image_rect.y + size.y) - top)};
        return layout;
    }
}
