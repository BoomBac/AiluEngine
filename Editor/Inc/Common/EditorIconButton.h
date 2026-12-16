#pragma once
#include "UI/Basic.h"
#include "UI/Style/UITheme.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include "UI/TextRenderer.h"
#include "Render/Texture.h"
#include "Framework/Common/AssetSystem.h"
#include "Common/EditorIconAtlasData.h"

namespace Ailu::Editor
{
    inline Ref<Render::Texture2D> LoadEditorIconAtlas()
    {
        constexpr const char *kAtlasPath = "editor://Icons/B1Controls.alasset";
        auto atlas = AssetSystem::Get().GetHandle<Render::Texture2D>(kAtlasPath).ResolveMutableSnapshot();
        return atlas != nullptr ? atlas : AssetSystem::Get().LoadSnapshot<Render::Texture2D>(kAtlasPath);
    }

    inline Vector4f EditorIconUV(EEditorIcon icon)
    {
        const u32 index = static_cast<u32>(icon);
        return {(index % kEditorIconAtlasColumns * kEditorIconCellSize + kEditorIconPadding) / kEditorIconAtlasWidth,
                (index / kEditorIconAtlasColumns * kEditorIconCellSize + kEditorIconPadding) / kEditorIconAtlasHeight,
                kEditorIconGlyphSize / kEditorIconAtlasWidth, kEditorIconGlyphSize / kEditorIconAtlasHeight};
    }

    inline void DrawEditorIcon(UI::UIRenderer &renderer, Render::Texture2D *atlas, EEditorIcon icon, Vector4f rect,
                               const Matrix4x4f &matrix, Color color)
    {
        if (atlas == nullptr || icon == EEditorIcon::None) return;
        UI::ImageDrawOptions options;
        options._transform = matrix;
        options._tint = color;
        options._uv_rect = EditorIconUV(icon);
        renderer.DrawImage(atlas, rect, options);
    }

    // Toolbar focus is an independent outline, so hover/press cannot hide the focus indication.
    class EditorToolbarButton : public UI::Button
    {
    public:
        explicit EditorToolbarButton(const String &text = {}) : UI::Button(text)
        {
            OnMouseUp() += [this](UI::UIEvent &event)
            {
                if (_toolbar_focus_ring)
                    SetHovered(IsPointInside(TransformCoord(_inv_matrix, Vector3f{event._mouse_position, 0.0f}).xy));
            };
        }
        void EnableToolbarFocusRing() { _toolbar_focus_ring = true; }
    protected:
        const UI::UIControlVisual *ToolbarVisual() const
        {
            const auto *theme = GetTheme();
            const bool b1_toolbar = _toolbar_focus_ring && theme && theme->FindButtonStyle("Editor.ToolbarProject");
            if (b1_toolbar && GetVisualState() == UI::EUIVisualState::kPressed) return GetVisual(UI::EUIVisualState::kHovered);
            return b1_toolbar && GetVisualState() == UI::EUIVisualState::kFocused
                ? GetVisual(UI::EUIVisualState::kNormal) : GetCurrentVisual();
        }
        void RenderToolbarFocusRing(UI::UIRenderer &renderer)
        {
            const auto *theme = GetTheme();
            const auto *ui_manager = UI::UIManager::Get();
            if (!_toolbar_focus_ring || !IsFocused() || !ui_manager || !ui_manager->IsFocusVisible() ||
                !IsInteractiveEnabled() || !theme ||
                !theme->FindButtonStyle("Editor.ToolbarProject")) return;
            auto outline = *GetVisual(UI::EUIVisualState::kNormal);
            outline._background._tint = Colors::kTransparent;
            outline._border_color = theme->_colors._accent;
            outline._border_width = Vector4f(2.0f);
            outline._corner_radius += Vector4f(3.0f);
            renderer.DrawVisual({_arrange_rect.x - 3.0f, _arrange_rect.y - 3.0f,
                                 _arrange_rect.z + 6.0f, _arrange_rect.w + 6.0f}, _matrix, outline, this);
        }
    private:
        bool _toolbar_focus_ring = false;
    };

    // ResourceMgr caches one texture; each native control retains it for its own UI lifetime.
    class EditorIconButton final : public EditorToolbarButton
    {
    public:
        explicit EditorIconButton(EEditorIcon icon, const String &text = {}, f32 icon_size = 16.0f,
                                  f32 left_padding = 6.0f, f32 icon_text_gap = 4.0f)
            : EditorToolbarButton(text), _icon(icon), _show_label(!text.empty()), _atlas(LoadEditorIconAtlas()),
              _icon_size(icon_size), _left_padding(left_padding), _icon_text_gap(icon_text_gap) {}
    private:
        void RenderImpl(UI::UIRenderer &renderer) override
        {
            const auto *visual = ToolbarVisual();
            renderer.DrawVisual(_arrange_rect, _matrix, *visual, this);
            RenderToolbarFocusRing(renderer);
            const Vector4f icon_rect{_arrange_rect.x + (_show_label ? _left_padding : (_arrange_rect.z - _icon_size) * 0.5f),
                                     _arrange_rect.y + (_arrange_rect.w - _icon_size) * 0.5f, _icon_size, _icon_size};
            DrawEditorIcon(renderer, _atlas.get(), _icon, icon_rect, _matrix, visual->_content_color);
            if (_show_label)
            {
                constexpr f32 kLabelFontSize = 12.0f;
                auto *font = UI::TextRenderer::GetFont(FontRole());
                const auto layout = UI::TextRenderer::BuildLayout(GetText(), Vector2f::kZero, kLabelFontSize, font);
                const Vector4f bounds = UI::TextRenderer::CalculateTextVisualBounds(layout);
                const Vector2f text_pos{_arrange_rect.x + _left_padding + _icon_size + _icon_text_gap,
                                       _arrange_rect.y + (_arrange_rect.w - bounds.w) * 0.5f - bounds.y};
                renderer.DrawTextLayout(layout, text_pos, _matrix, kLabelFontSize, visual->_content_color,
                                        Vector2f::kOne, font);
            }
        }
        EEditorIcon _icon;
        bool _show_label = false;
        Ref<Render::Texture2D> _atlas;
        f32 _icon_size = 16.0f;
        f32 _left_padding = 6.0f;
        f32 _icon_text_gap = 4.0f;
    };

    // Project entry: native Button state/hit/focus plus the reference dot, label and chevron.
    class EditorProjectButton final : public EditorToolbarButton
    {
    public:
        explicit EditorProjectButton(const String &text, const Color &accent)
            : EditorToolbarButton(text), _accent(accent) { EnableToolbarFocusRing(); }
        void SetAccentColor(const Color &accent)
        {
            if (_accent == accent) return;
            _accent = accent;
            InvalidatePaint();
        }
    private:
        void RenderImpl(UI::UIRenderer &renderer) override
        {
            const auto *visual = ToolbarVisual();
            if (visual == nullptr) return;
            renderer.DrawVisual(_arrange_rect, _matrix, *visual, this);
            RenderToolbarFocusRing(renderer);

            constexpr f32 kDotSize = 7.0f;
            constexpr f32 kLeftPadding = 10.0f;
            constexpr f32 kDotTextGap = 6.0f;
            constexpr f32 kLabelFontSize = 12.0f;
            constexpr f32 kChevronSize = 12.0f;

            Vector4f dot_rect{_arrange_rect.x + kLeftPadding, _arrange_rect.y + (_arrange_rect.w - kDotSize) * 0.5f,
                              kDotSize, kDotSize};
            UI::UIBrush dot_brush;
            dot_brush._type = UI::EUIBrushType::kColor;
            dot_brush._tint = _accent;
            renderer.DrawQuad(dot_rect, _matrix, dot_brush, Vector4f(kDotSize * 0.5f));

            auto *font = UI::TextRenderer::GetFont(FontRole());
            const auto layout = UI::TextRenderer::BuildLayout(GetText(), Vector2f::kZero, kLabelFontSize, font);
            const Vector4f bounds = UI::TextRenderer::CalculateTextVisualBounds(layout);
            const Vector2f text_pos{_arrange_rect.x + kLeftPadding + kDotSize + kDotTextGap,
                                   _arrange_rect.y + (_arrange_rect.w - bounds.w) * 0.5f - bounds.y};
            renderer.DrawTextLayout(layout, text_pos, _matrix, kLabelFontSize, visual->_content_color,
                                    Vector2f::kOne, font);

            const f32 chevron_x = _arrange_rect.x + _arrange_rect.z - kLeftPadding - kChevronSize;
            const f32 chevron_y = _arrange_rect.y + _arrange_rect.w * 0.5f;
            renderer.DrawLine({chevron_x + 2.0f, chevron_y - 2.0f}, {chevron_x + 6.0f, chevron_y + 2.0f},
                              _matrix, 1.4f, visual->_content_color);
            renderer.DrawLine({chevron_x + 6.0f, chevron_y + 2.0f}, {chevron_x + 10.0f, chevron_y - 2.0f},
                              _matrix, 1.4f, visual->_content_color);
        }
        Color _accent;
    };
}
