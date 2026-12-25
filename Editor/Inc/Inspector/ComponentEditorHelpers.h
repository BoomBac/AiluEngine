#ifndef INSPECTOR_COMPONENTEDITORHELPERS_H
#define INSPECTOR_COMPONENTEDITORHELPERS_H
#include "UI/Basic.h"
#include "UI/Container.h"
#include "Framework/Math/Color.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Array.h"
#include <functional>

namespace Ailu
{
    class Type;
    namespace UI
    {
        class UIRenderer;
        class ObjectAssetDropdown;
    }

    namespace Editor
    {
        inline const Vector4f kPropLabelMargin = {2.0f, 0.0f, 2.0f, 2.0f};
        inline const Vector4f kPropValueMargin = {4.0f, 0.0f, 2.0f, 2.0f};
        inline const Vector4f kPropInnerMargin = {1.0f, 0.0f, 1.0f, 2.0f};
        inline constexpr f32 kPropLabelWidth = 120.0f;
        inline constexpr f32 kPropNumberWidth = 56.0f;

        // Resolve secondary text on each theme revision, just like native control styles.
        class EditorText : public UI::Text
        {
        public:
            using UI::Text::Text;
            void SetSecondary(bool secondary);
            void ResolveStyle(const UI::UIStyleContext &context) override;
        private:
            bool _secondary = false;
        };

        void StyleEditorText(UI::Text *text, bool secondary = false, f32 size = 11.0f);

        void ApplyEditorSurface(UI::Border *border, bool inset = false);

        Color EditorSurfaceColor(bool inset = false);

        Color EditorBorderColor();

        Color EditorSecondaryTextColor();

        UI::Text *AddSectionTitle(UI::UIElement *parent, const String &title);

        // Property values may contain long asset names or read-only strings. Keep their paint in the value column.
        class EditorPropertyValueBox final : public UI::HorizontalBox
        {
        public:
            void Update(f32 dt) override;

        private:
            void RenderImpl(UI::UIRenderer &renderer) override;
        };

        Color EditorThemeTextColor(bool disabled = false);

        void ApplyEditorInputStyle(UI::InputBlock *input);

        void ApplyEditorButtonStyle(UI::Button *button);

        void ApplyEditorTextColor(UI::Text *text, bool disabled = false);

        void ApplyEditorPropertyLabelLayout(UI::Text *label, f32 label_width = kPropLabelWidth);

        void ApplyEditorPropertyStyles(UI::UIElement *element);

        String FormatColorButtonText(const Vector4f &color, bool include_alpha = false);

        void UpdateEditorColorButton(UI::Button *button, const Color &color, bool show_srgb_text = false);

        void ShowEditorColorPicker(UI::UIElement *anchor, const Color &color, const String &name,
                                   std::function<void(Color)> on_changed,
                                   std::function<void()> on_closed = {});

        UI::HorizontalBox *AddPropertyRow(UI::UIElement *parent, const String &label,
                                                 UI::HorizontalBox **out_value_box = nullptr, f32 label_width = kPropLabelWidth);

        UI::HorizontalBox *AddAssetPropertyRow(UI::UIElement *parent, const String &label, f32 label_width = 78.0f);

        UI::Text *AddInfoRow(UI::UIElement *parent, const String &label, f32 label_width = 100.0f);

        UI::InputBlock *AddFloatInputRow(UI::UIElement *parent, const String &label, const String &initial_text, const std::function<void(f32)> &on_value_changed);

        UI::InputBlock *AddTextInputRow(UI::UIElement *parent, const String &label, const String &initial_text, const std::function<void(const String &)> &on_value_changed);

        UI::Slider *AddFloatSliderRow(UI::UIElement *parent, const String &label, f32 min_value, f32 max_value, f32 value, const std::function<void(f32)> &on_value_changed);

        Array<UI::InputBlock *, 3> AddVec3InputRow(UI::UIElement *parent, const String &label,
                                                          const String &x_text = String{}, const String &y_text = String{}, const String &z_text = String{},
                                                          const std::function<void(int, f32)> &on_axis_value_changed = {});

        UI::Button *AddButtonRow(UI::UIElement *parent, const String &label, const String &button_text);

        UI::Dropdown *AddDropdownRow(UI::UIElement *parent, const String &label, const Vector<String> &items);

        UI::ObjectAssetDropdown *AddObjectAssetDropdownRow(UI::UIElement *parent, const String &label,
                                                                    const Type *object_type, const Guid &selected_guid = Guid::EmptyGuid(),
                                                                    bool allow_none = true);

        UI::CheckBox *AddCheckBoxRow(UI::UIElement *parent, const String &label, bool initial_state);
    }// namespace Editor
}// namespace Ailu
#endif// INSPECTOR_COMPONENTEDITORHELPERS_H
