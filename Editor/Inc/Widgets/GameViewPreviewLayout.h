#pragma once
#include "Framework/Math/Vector.hpp"

namespace Ailu::Editor
{
    enum class EGameViewResolutionMode : unsigned char { kFreeAspect, kFixedAspect, kFixedResolution };
    struct GameViewPreviewSettings
    {
        EGameViewResolutionMode _resolution_mode = EGameViewResolutionMode::kFreeAspect;
        Math::Vector2UInt _resolution = {1920u, 1080u};
        Math::Vector2UInt _aspect_ratio = {16u, 9u};
        bool _fit_to_window = true;
        float _zoom = 1.0f;
        Math::Vector2f _pan = Math::Vector2f::kZero;
    };
    struct GameViewPreviewLayout
    {
        Math::Vector2UInt _output_size = Math::Vector2UInt::kZero;
        Math::Vector4f _content_rect = Math::Vector4f::kZero;
        Math::Vector4f _image_rect = Math::Vector4f::kZero;
        Math::Vector4f _visible_rect = Math::Vector4f::kZero;
        float _preview_scale = 0.0f;
    };
    inline constexpr unsigned kMaxGameViewOutputSize = 4095u;
    bool IsGameViewOutputSizeValid(Math::Vector2UInt size);
    Math::Vector2UInt ResolveGameViewOutputSize(const GameViewPreviewSettings &settings, Math::Vector2f content_pixels);
    Math::Vector2f ClampGameViewPan(Math::Vector2f pan, Math::Vector2f image_size, Math::Vector2f content_size);
    bool MapGameViewPointer(const GameViewPreviewLayout &layout, Math::Vector2f window_position, Math::Vector2f &output_position);
    GameViewPreviewLayout CalculateGameViewPreviewLayout(const GameViewPreviewSettings &settings, Math::Vector4f content_rect,
                                                        Math::Vector2UInt displayed_size);
}
