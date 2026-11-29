#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "UI/UIElement.h"

namespace Ailu { class Window; }

namespace Ailu::UI
{
    class UIManager;
    class Widget;

    // UIManager-owned passive hover presentation. Tooltip text belongs to the source UIElement, never serialized UI state.
    class AILU_API Tooltip final
    {
    public:
        explicit Tooltip(UIManager &manager);
        ~Tooltip();
        void Update(UIElement *hover_target, f32 dt);
        void OnElementDestroying(UIElement *element);
        void OnWidgetUnregistering(Widget *widget);
        void OnWindowLostFocus(Window *window);

    private:
        UIElement *FindAnchor(UIElement *hover_target) const;
        bool IsAnchorValid() const;
        void ResetAnchor();
        void RetireHiddenWidget();
        void Show();
        void Refresh();
        f32 MeasureWidth(const String &text) const;

        UIManager &_manager;
        UIElement *_anchor = nullptr;
        Widget *_host = nullptr;
        Window *_window = nullptr;
        Ref<Widget> _widget;
        String _shown_text;
        Vector4f _shown_anchor{};
        Vector2f _shown_window{};
        f32 _shown_scale = 0.0f;
        u64 _shown_font_revision = ~u64(0u);
        f32 _hover_seconds = 0.0f;
        bool _retire_widget = false;
    };
}
