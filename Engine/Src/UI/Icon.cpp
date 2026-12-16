#include "UI/Icon.h"
#include "UI/Style/UITheme.h"
#include "Render/Texture.h"
#include "Framework/Common/AssetSystem.h"
#include "UI/TextRenderer.h"
#include "UI/UIRenderer.h"
#include <algorithm>

namespace Ailu::UI
{
    Ref<Render::Texture2D> LoadUIIconAtlas()
    {
        auto *assets = AssetSystem::TryGet();
        if (assets == nullptr)
            return nullptr;
        constexpr const char *kAtlasPath = "Icons/UIControls.alasset";
        auto atlas = assets->GetHandle<Render::Texture2D>(kAtlasPath).ResolveMutableSnapshot();
        return atlas ? atlas : assets->LoadSnapshot<Render::Texture2D>(kAtlasPath);
    }

    void DrawUIIcon(UIRenderer &renderer, Render::Texture2D *atlas, EUIIcon icon, Vector4f rect, const Matrix4x4f &matrix, Color color)
    {
        if (!atlas || icon == EUIIcon::None || rect.z <= 0.0f || rect.w <= 0.0f) return;
        const u32 index = static_cast<u32>(icon);
        ImageDrawOptions options;
        options._transform = matrix;
        options._tint = color;
        options._uv_rect = {(index % 8u * 64.0f + 8.0f) / 512.0f, (index / 8u * 64.0f + 8.0f) / 128.0f, 48.0f / 512.0f, 48.0f / 128.0f};
        renderer.DrawImage(atlas, rect, options);
    }

    Icon::Icon(EUIIcon icon, f32 size) : _icon(icon), _size(size), _atlas(LoadUIIconAtlas())
    {
        SetTexture(_atlas.get());
        Name(std::format("UIIcon_{}_{}", static_cast<u32>(icon), _atlas ? _atlas->Width() : 0u));
    }

    Vector2f Icon::MeasureDesiredSize()
    {
        auto size = Vector2f(_size, _size);
        const auto *slot = dynamic_cast<const LinearSlot *>(GetSlot().get());
        if (slot && slot->_size_policy_h == ESizePolicy::kFixed) size.x = slot->_size.x;
        if (slot && slot->_size_policy_v == ESizePolicy::kFixed) size.y = slot->_size.y;
        return size;
    }

    void Icon::ResolveStyle(const UIStyleContext &context)
    {
        _resolved_visual._content_color =
                context._theme ? (IsInteractiveEnabled() ? context._theme->_colors._text_primary : context._theme->_colors._text_disabled) : Colors::kWhite;
        GetStyleOverride().ApplyTo(_resolved_visual);
    }

    const UIControlVisual *Icon::GetVisual(EUIVisualState) const { return &_resolved_visual; }

    void Icon::RenderImpl(UIRenderer &renderer)
    {
        const f32 size = std::min(_size, std::min(_arrange_rect.z, _arrange_rect.w));
        DrawUIIcon(renderer, _atlas.get(), _icon,
                   {_arrange_rect.x + (_arrange_rect.z - size) * 0.5f, _arrange_rect.y + (_arrange_rect.w - size) * 0.5f, size, size}, _matrix,
                   GetCurrentVisual()->_content_color);
    }

    IconButton::IconButton(EUIIcon icon, const String &text) : Button(text), _icon(icon), _atlas(LoadUIIconAtlas()) { SetText(text, false); }

    void IconButton::SetIcon(EUIIcon icon)
    {
        if (_icon != icon)
        {
            _icon = icon;
            InvalidateLayout();
            InvalidatePaint();
        }
    }

    Vector2f IconButton::MeasureDesiredSize()
    {
        auto size = Button::MeasureDesiredSize();
        const auto *slot = dynamic_cast<const LinearSlot *>(GetSlot().get());
        if (!GetText().empty() && _icon != EUIIcon::None && (!slot || slot->_size_policy_h != ESizePolicy::kFixed)) size.x += 20.0f;
        return size;
    }

    void IconButton::RenderImpl(UIRenderer &renderer)
    {
        const auto *visual = GetPresentedVisual();
        renderer.DrawVisual(_arrange_rect, _matrix, *visual, this);
        const String text = GetText();
        const f32 icon_size = std::min(14.0f, std::min(_arrange_rect.z, _arrange_rect.w));
        const bool has_icon = _icon != EUIIcon::None;
        auto *font = TextRenderer::GetFont(FontRole());
        if (!GetChildren().empty()) ChildAt(0u)->EnsureStyleResolved();
        const f32 font_size = !GetChildren().empty() && ChildAt(0u)->As<Text>() ? ChildAt(0u)->As<Text>()->FontSize() : 12.0f;
        const auto layout = TextRenderer::BuildLayout(text, Vector2f::kZero, font_size, font);
        const auto bounds = TextRenderer::CalculateTextVisualBounds(layout);
        const f32 gap = has_icon && !text.empty() ? 5.0f : 0.0f;
        const f32 width = (has_icon ? icon_size : 0.0f) + gap + bounds.z;
        const f32 left = _arrange_rect.x + std::max(0.0f, (_arrange_rect.z - width) * 0.5f);
        DrawUIIcon(renderer, _atlas.get(), _icon, {left, _arrange_rect.y + (_arrange_rect.w - icon_size) * 0.5f, icon_size, icon_size}, _matrix,
                   visual->_content_color);
        if (!text.empty())
            renderer.DrawTextLayout(layout,
                                    {left + (has_icon ? icon_size : 0.0f) + gap - bounds.x, _arrange_rect.y + (_arrange_rect.w - bounds.w) * 0.5f - bounds.y},
                                    _matrix, font_size, visual->_content_color, Vector2f::kOne, font);
    }

}// namespace Ailu::UI
