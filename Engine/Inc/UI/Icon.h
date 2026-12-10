#pragma once
#include "Render/Texture.h"
#include "UI/Basic.h"

namespace Ailu::UI
{
    enum class EUIIcon : u32
    {
        ChevronDown,
        ChevronUp,
        ChevronLeft,
        ChevronRight,
        Plus,
        Close,
        First,
        Last,
        Error,
        Separator,
        None
    };

    AILU_API Ref<Render::Texture2D> LoadUIIconAtlas();
    AILU_API void DrawUIIcon(UIRenderer &renderer, Render::Texture2D *atlas, EUIIcon icon, Vector4f rect, const Matrix4x4f &matrix, Color color);

    // Transient native controls; texture ownership stays inside Engine across the DLL boundary.
    class AILU_API Icon : public Image
    {
    public:
        explicit Icon(EUIIcon icon, f32 size = 12.0f);
        void SetIcon(EUIIcon icon)
        {
            if (_icon == icon)
                return;
            _icon = icon;
            InvalidatePaint();
        }
        EUIIcon GetIcon() const { return _icon; }
        Vector2f MeasureDesiredSize() override;

    private:
        void ResolveStyle(const UIStyleContext &context) override;
        const UIControlVisual *GetVisual(EUIVisualState) const override;
        void RenderImpl(UIRenderer &renderer) override;
        EUIIcon _icon;
        f32 _size;
        Ref<Render::Texture2D> _atlas;
        UIControlVisual _resolved_visual;
    };

    class AILU_API IconButton : public Button
    {
    public:
        explicit IconButton(EUIIcon icon, const String &text = {});
        void SetIcon(EUIIcon icon);
        Vector2f MeasureDesiredSize() override;

    private:
        void RenderImpl(UIRenderer &renderer) override;
        EUIIcon _icon;
        Ref<Render::Texture2D> _atlas;
    };
}// namespace Ailu::UI
