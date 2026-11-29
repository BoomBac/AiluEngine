#ifndef INSPECTOR_COMPONENTEDITORHELPERS_H
#define INSPECTOR_COMPONENTEDITORHELPERS_H
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/ObjectAssetDropdown.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include "UI/TextRenderer.h"
#include "UI/Widget.h"
#include "UI/Style/UITheme.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Array.h"
#include <algorithm>

namespace Ailu
{
    namespace Editor
    {
        inline const Vector4f kPropLabelMargin = {2.0f, 0.0f, 2.0f, 2.0f};
        inline const Vector4f kPropValueMargin = {4.0f, 0.0f, 2.0f, 2.0f};
        inline const Vector4f kPropInnerMargin = {1.0f, 0.0f, 1.0f, 2.0f};
        inline constexpr f32 kPropLabelWidth = 120.0f;
        inline constexpr f32 kPropNumberWidth = 56.0f;

        // Property values may contain long asset names or read-only strings. Keep their paint in the value column.
        class EditorPropertyValueBox final : public UI::HorizontalBox
        {
        public:
            void Update(f32 dt) override
            {
                UI::HorizontalBox::Update(dt);
                for (const auto &child : GetChildren())
                    if (auto *text = child->As<UI::Text>())
                        text->SetTooltip(text->GetText());
            }

        private:
            void RenderImpl(UI::UIRenderer &renderer) override
            {
                if (const auto *visual = GetPresentedVisual())
                    renderer.DrawVisual(_arrange_rect, _matrix, *visual, this);
                renderer.PushScissor(GetArrangeRect());
                for (const auto &child : GetChildren())
                    child->Render(renderer);
                renderer.PopScissor();
            }
        };

        inline Color EditorThemeTextColor(bool disabled = false)
        {
            auto *ui_manager = UI::UIManager::Get();
            auto *theme = ui_manager != nullptr ? ui_manager->GetTheme() : nullptr;
            if (theme == nullptr)
                return Colors::kWhite;
            return disabled ? theme->_colors._text_disabled : theme->_colors._text_primary;
        }

        inline void ApplyEditorInputStyle(UI::InputBlock *input)
        {
            if (input != nullptr)
                input->SetStyleId("Editor.PropertyInput");
        }

        inline void ApplyEditorButtonStyle(UI::Button *button)
        {
            if (button != nullptr)
                button->SetStyleId("Editor.ToolbarButton");
        }

        inline void ApplyEditorTextColor(UI::Text *text, bool disabled = false)
        {
            if (text != nullptr)
                text->_color = EditorThemeTextColor(disabled);
        }

        inline void ApplyEditorPropertyLabelLayout(UI::Text *label)
        {
            const String full_label = label->GetTooltip().empty() ? label->GetText() : label->GetTooltip();
            label->SetTooltip(full_label);
            label->GetSlotAs<UI::LinearSlot>().Margin(kPropLabelMargin)
                .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kAuto).Size({kPropLabelWidth, 0.0f});
            label->FontSize(12.0f);
            label->SetText(full_label, false);
            String shortened_label = full_label;
            const f32 pixel_ratio = label->GetOwningWidget() != nullptr ? label->GetOwningWidget()->ContentScale() : 1.0f;
            while (!shortened_label.empty() && UI::TextRenderer::CalculateTextSize(label->GetText(), label->FontSize(),
                UI::TextRenderer::GetFont(label->FontRole()), Vector2f::kOne, pixel_ratio).x > kPropLabelWidth)
            {
                size_t last = shortened_label.size() - 1u;
                while (last > 0u && (static_cast<u8>(shortened_label[last]) & 0xc0u) == 0x80u)
                    --last;
                shortened_label.resize(last);
                label->SetText(shortened_label + "...", false);
            }
        }

        inline void ApplyEditorPropertyStyles(UI::UIElement *element)
        {
            if (element == nullptr)
                return;
            if (auto *input = dynamic_cast<UI::InputBlock *>(element))
            {
                ApplyEditorInputStyle(input);
                input->SetTextRightAligned(true);
                return;
            }
            else if (auto *button = dynamic_cast<UI::Button *>(element))
            {
                ApplyEditorButtonStyle(button);
                return;
            }
            else if (auto *dropdown = dynamic_cast<UI::Dropdown *>(element))
            {
                const auto *theme = UI::UIManager::Get()->GetTheme();
                dropdown->SetStyleId(theme && theme->FindButtonStyle("Editor.PropertyDropdown") ?
                    "Editor.PropertyDropdown" : "Editor.ToolbarButton");
                return;
            }
            else if (auto *section = dynamic_cast<UI::CollapsibleView *>(element))
                section->SetStyleId("Editor.SectionHeader");
            else if (auto *checkbox = dynamic_cast<UI::CheckBox *>(element))
            {
                auto &slot = checkbox->GetSlotAs<UI::LinearSlot>();
                const bool compact_checkbox = slot._size_policy_h == UI::ESizePolicy::kFixed && slot._size.x < 26.0f;
                checkbox->SetSwitchAppearance(!compact_checkbox);
                if (!compact_checkbox)
                    slot.SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kFixed).Size({0.0f, 24.0f});
                return;
            }
            else if (auto *text = dynamic_cast<UI::Text *>(element))
            {
                ApplyEditorTextColor(text);
                if (dynamic_cast<EditorPropertyValueBox *>(text->GetParent()) != nullptr)
                {
                    text->GetSlotAs<UI::LinearSlot>().Margin(kPropInnerMargin);
                    text->_horizontal_align = UI::EAlignment::kRight;
                    text->InvalidatePaint();
                }
                return;
            }

            if (auto *value_box = dynamic_cast<EditorPropertyValueBox *>(element);
                value_box != nullptr && value_box->GetChildren().size() == 1u &&
                (value_box->ChildAt(0)->As<UI::CheckBox>() != nullptr ||
                 value_box->ChildAt(0)->GetSlotAs<UI::LinearSlot>()._size_policy_h != UI::ESizePolicy::kFill))
            {
                auto *spacer = value_box->AddChild<UI::HorizontalBox>();
                spacer->Name("InspectorPropertySpacer");
                spacer->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                value_box->MoveChild(spacer, 0u);
            }

            for (const auto &child : element->GetChildren())
                ApplyEditorPropertyStyles(child.get());

            if (auto *row = dynamic_cast<UI::HorizontalBox *>(element); row != nullptr && row->GetChildren().size() > 1u)
            {
                auto *label = row->ChildAt(0)->As<UI::Text>();
                if (label != nullptr)
                {
                    const auto &slot = label->GetSlotAs<UI::LinearSlot>();
                    if (slot._size_policy_h == UI::ESizePolicy::kFixed && slot._size.x == kPropLabelWidth && !label->GetTooltip().empty())
                        ApplyEditorPropertyLabelLayout(label);
                }
            }
        }

        inline String FormatColorButtonText(const Vector4f &color, bool include_alpha = false)
        {
            if (include_alpha)
                return std::format("R:{:.2f} G:{:.2f} B:{:.2f} A:{:.2f}", color.x, color.y, color.z, color.w);
            return std::format("R:{:.2f} G:{:.2f} B:{:.2f}", color.x, color.y, color.z);
        }

        inline UI::HorizontalBox *AddPropertyRow(UI::UIElement *parent, const String &label,
                                                 UI::HorizontalBox **out_value_box = nullptr)
        {
            auto row = parent->AddChild<UI::HorizontalBox>();
            auto *label_text = row->AddChild<UI::Text>(label);
            ApplyEditorTextColor(label_text, true);
            label_text->FontSize(12.0f);
            ApplyEditorPropertyLabelLayout(label_text);

            auto value_box = row->AddChild<EditorPropertyValueBox>();
            value_box->GetSlotAs<UI::LinearSlot>().Margin(kPropValueMargin).CrossAlignment(UI::EAlignment::kRight)
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto)
                    .FillRate(1.0f);

            if (out_value_box != nullptr)
                *out_value_box = value_box;
            return row;
        }

        inline UI::InputBlock *AddFloatInputRow(UI::UIElement *parent, const String &label, const String &initial_text, const std::function<void(f32)> &on_value_changed)
        {
            UI::HorizontalBox *value_box = nullptr;
            AddPropertyRow(parent, label, &value_box);

            auto input = value_box->AddChild<UI::InputBlock>(initial_text);
            ApplyEditorInputStyle(input);
            input->GetStyleOverride().SetFontRole(UI::EUIFontRole::kMonospace);
            input->GetSlotAs<UI::LinearSlot>().Margin(kPropInnerMargin).CrossAlignment(UI::EAlignment::kRight)
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(1.0f);
            if (on_value_changed)
            {
                input->_on_content_changed += [on_value_changed](String content)
                {
                    if (auto opt = StringUtils::ParseFloat(content); opt.has_value())
                        on_value_changed(opt.value());
                };
            }
            return input;
        }

        inline UI::InputBlock *AddTextInputRow(UI::UIElement *parent, const String &label, const String &initial_text, const std::function<void(const String &)> &on_value_changed)
        {
            UI::HorizontalBox *value_box = nullptr;
            AddPropertyRow(parent, label, &value_box);

            auto input = value_box->AddChild<UI::InputBlock>(initial_text);
            ApplyEditorInputStyle(input);
            input->GetSlotAs<UI::LinearSlot>().Margin(kPropInnerMargin).CrossAlignment(UI::EAlignment::kRight)
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(1.0f);
            if (on_value_changed)
            {
                input->_on_content_changed += [on_value_changed](String content)
                {
                    on_value_changed(content);
                };
            }
            return input;
        }

        inline UI::Slider *AddFloatSliderRow(UI::UIElement *parent, const String &label, f32 min_value, f32 max_value, f32 value, const std::function<void(f32)> &on_value_changed)
        {
            UI::HorizontalBox *value_box = nullptr;
            AddPropertyRow(parent, label, &value_box);

            auto slider = value_box->AddChild<UI::Slider>(min_value, max_value, value);
            slider->GetSlotAs<UI::LinearSlot>().Margin(kPropInnerMargin).CrossAlignment(UI::EAlignment::kRight)
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(3.0f);
            auto input = value_box->AddChild<UI::InputBlock>(std::format("{:.2f}", value));
            ApplyEditorInputStyle(input);
            input->GetStyleOverride().SetFontRole(UI::EUIFontRole::kMonospace);
            input->GetSlotAs<UI::LinearSlot>().Margin(kPropInnerMargin).CrossAlignment(UI::EAlignment::kRight)
                    .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kAuto).Size({kPropNumberWidth, 0.0f});
            slider->_on_value_change += [input, on_value_changed](f32 v)
            {
                input->SetContent(std::format("{:.2f}", v), false);
                if (on_value_changed)
                    on_value_changed(v);
            };
            input->_on_content_changed += [slider](String content)
            {
                if (auto opt = StringUtils::ParseFloat(content); opt.has_value())
                    slider->SetValue(opt.value());
            };
            return slider;
        }

        inline Array<UI::InputBlock *, 3> AddVec3InputRow(UI::UIElement *parent, const String &label,
                                                          const String &x_text = String{}, const String &y_text = String{}, const String &z_text = String{},
                                                          const std::function<void(int, f32)> &on_axis_value_changed = {})
        {
            UI::HorizontalBox *value_box = nullptr;
            AddPropertyRow(parent, label, &value_box);

            Array<UI::InputBlock *, 3> blocks{};
            const Array<String, 3> texts = {x_text, y_text, z_text};
            for (int axis = 0; axis < 3; ++axis)
            {
                auto *axis_box = value_box->AddChild<UI::HorizontalBox>();
                axis_box->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(1.0f);
                constexpr const char *kAxisNames[] = {"X", "Y", "Z"};
                const Color axis_colors[] = {Colors::kRed, Colors::kGreen, Colors::kBlue};
                auto *axis_label = axis_box->AddChild<UI::Text>(kAxisNames[axis]);
                axis_label->GetStyleOverride().SetContentColor(axis_colors[axis]);
                axis_label->FontSize(10.0f);
                axis_label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill).Size({10.0f, 0.0f});
                blocks[axis] = axis_box->AddChild<UI::InputBlock>(texts[axis]);
                ApplyEditorInputStyle(blocks[axis]);
                blocks[axis]->GetStyleOverride().SetFontRole(UI::EUIFontRole::kMonospace);
                blocks[axis]->GetSlotAs<UI::LinearSlot>().Margin(kPropInnerMargin).CrossAlignment(UI::EAlignment::kRight)
                        .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(1.0f);
                if (on_axis_value_changed)
                {
                    blocks[axis]->_on_content_changed += [axis, on_axis_value_changed](String content)
                    {
                        if (auto opt = StringUtils::ParseFloat(content); opt.has_value())
                            on_axis_value_changed(axis, opt.value());
                    };
                }
            }
            return blocks;
        }

        inline UI::Button *AddButtonRow(UI::UIElement *parent, const String &label, const String &button_text)
        {
            UI::HorizontalBox *value_box = nullptr;
            AddPropertyRow(parent, label, &value_box);
            auto btn = value_box->AddChild<UI::Button>();
            ApplyEditorButtonStyle(btn);
            btn->GetSlotAs<UI::LinearSlot>().Margin(kPropInnerMargin).CrossAlignment(UI::EAlignment::kRight);
            btn->SetText(button_text);
            return btn;
        }

        inline UI::Dropdown *AddDropdownRow(UI::UIElement *parent, const String &label, const Vector<String> &items)
        {
            UI::HorizontalBox *value_box = nullptr;
            AddPropertyRow(parent, label, &value_box);
            auto dropdown = value_box->AddChild<UI::Dropdown>(items);
            auto *ui_manager = UI::UIManager::Get();
            if (auto *theme = ui_manager ? ui_manager->GetTheme() : nullptr;
                theme != nullptr && theme->FindButtonStyle("Editor.PropertyDropdown") != nullptr)
                dropdown->SetStyleId("Editor.PropertyDropdown");
            else
                dropdown->SetStyleId("Editor.ToolbarButton");
            dropdown->GetSlotAs<UI::LinearSlot>().Margin(kPropInnerMargin).CrossAlignment(UI::EAlignment::kRight)
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(1.0f);
            return dropdown;
        }

        inline UI::ObjectAssetDropdown *AddObjectAssetDropdownRow(UI::UIElement *parent, const String &label,
                                                                    const Type *object_type, const Guid &selected_guid = Guid::EmptyGuid(),
                                                                    bool allow_none = true)
        {
            UI::HorizontalBox *value_box = nullptr;
            AddPropertyRow(parent, label, &value_box);
            auto *dropdown = value_box->AddChild<UI::ObjectAssetDropdown>(object_type);
            dropdown->GetSlotAs<UI::LinearSlot>().Margin(kPropInnerMargin).CrossAlignment(UI::EAlignment::kRight)
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(1.0f);
            dropdown->SetAllowNone(allow_none);
            dropdown->SetSelectedGuid(selected_guid);
            return dropdown;
        }

        inline UI::CheckBox *AddCheckBoxRow(UI::UIElement *parent, const String &label, bool initial_state)
        {
            UI::HorizontalBox *value_box = nullptr;
            AddPropertyRow(parent, label, &value_box);
            auto checkbox = value_box->AddChild<UI::CheckBox>();
            checkbox->SetSwitchAppearance(true);
            checkbox->GetSlotAs<UI::LinearSlot>().Margin(kPropInnerMargin).CrossAlignment(UI::EAlignment::kRight)
                    .SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kFixed).Size({0.0f, 24.0f});
            checkbox->SetChecked(initial_state);
            return checkbox;
        }
    }// namespace Editor
}// namespace Ailu
#endif// INSPECTOR_COMPONENTEDITORHELPERS_H
