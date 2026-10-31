#include "UI/Icon.h"
#ifdef _DEBUG
#include "Automation/AutomationService.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Element/UITableElement.h"
#include "UI/Style/UITheme.h"
#include "UI/TreeView.h"
#include "UI/UIFramework.h"
#include "UI/Widget.h"
#include "Widgets/StyleThemeEditor.h"

namespace Ailu::Editor
{
    namespace
    {
        constexpr const char *kPreviewName = "AutomationThemePreview";

        class ThemePreviewData final : public UI::ITreeViewDataSource, public UI::TableDataSource
        {
        public:
            Vector<UI::TreeItemId> GetRootItems() const override { return {1u, 2u, 3u}; }
            Vector<UI::TreeItemId> GetChildren(UI::TreeItemId item) const override { return item == 1u ? Vector<UI::TreeItemId>{4u} : Vector<UI::TreeItemId>{}; }
            UI::TreeItemId GetParent(UI::TreeItemId item) const override { return item == 4u ? 1u : UI::kInvalidTreeItemId; }
            bool IsValid(UI::TreeItemId item) const override { return item >= 1u && item <= 4u; }
            UI::TreeItemPresentation GetPresentation(UI::TreeItemId item) const override
            {
                UI::TreeItemPresentation presentation;
                presentation._label = item == 2u ? "Selected row" : "Normal row";
                presentation._text_color = g_editor_ui_theme._colors._text_primary;
                return presentation;
            }
            i32 GetRowCount() const override { return 3; }
            String GetCellText(i32 row, i32 column) const override
            {
                return column == 0 ? (row == 1 ? "Selected entry" : "Normal entry") : "12 px";
            }
        };

        void Place(UI::UIElement *element, f32 x, f32 y, f32 width, f32 height)
        {
            element->GetSlotAs<UI::CanvasSlot>().Position({x, y}).Size({width, height});
        }
    }

    void RegisterFontPreview(EditorAutomationRegistry &registry);

    // Transient, opt-in automation fixture. UIManager owns the popup and its data lifetime; no Dock/business state is persisted.
    void RegisterThemePreview(EditorAutomationRegistry &registry)
    {
        RegisterFontPreview(registry);
        AutomationMethodDesc desc;
        desc._name = "editor.theme_preview";
        desc._description = "Open/close a temporary native control fixture for theme pixel validation (Debug only).";
        desc._permission = EAutomationPermission::kExternalEffect;
        desc._input_schema.AddParam("inspect", "Read focused input state without rebuilding the fixture.", EAutomationValueType::kBool);
        desc._input_schema.AddParam("close", "Close only this fixture if it is the top popup.", EAutomationValueType::kBool);
        registry.Register("editor.theme_preview", std::move(desc), [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
        {
            auto *manager = UI::UIManager::Get();
            if (!manager) return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "UIManager unavailable");
            const auto inspect = arguments.find("inspect");
            if (inspect != arguments.end() && inspect->second.AsBool())
            {
                auto *popup = manager->GetPopupWidget();
                auto *input = manager->GetFocusedElement() ? manager->GetFocusedElement()->As<UI::InputBlock>() : nullptr;
                if (!popup || popup->Name() != kPreviewName || !input || input->Name() != "AutomationThemeFocusedInput")
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Theme fixture input is not focused");
                AutomationObject state{{"input_has_selection", AutomationValue(input->HasTextSelection())},
                                       {"input_is_focused", AutomationValue(input->IsFocused())}};
                return AutomationResult::Ok(AutomationValue(std::move(state)));
            }
            if (auto *popup = manager->GetPopupWidget(); popup != nullptr)
            {
                if (popup->Name() != kPreviewName)
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Close existing popup before opening theme fixture");
                manager->HidePopup();
            }
            const auto close = arguments.find("close");
            if (close != arguments.end() && close->second.AsBool()) return AutomationResult::Ok(AutomationValue(true));

            auto source = MakeRef<ThemePreviewData>();
            auto frame = MakeRef<UI::Border>();
            frame->GetSlot()->Size({880.0f, 554.0f});
            auto *canvas = frame->AddChild<UI::Canvas>();
            auto label = [canvas](const String &text, f32 x, f32 y, f32 width)
            {
                auto *element = canvas->AddChild<UI::Text>(text);
                Place(element, x, y, width, 20.0f);
                return element;
            };
            label("Theme controls - automation fixture (programmatic states, not interaction acceptance)", 20, 12, 840);
            const Vector<std::pair<String, Color>> swatches = {
                {"Accent", g_editor_ui_theme._colors._accent}, {"Surface", g_editor_ui_theme._colors._surface},
                {"Border", g_editor_ui_theme._colors._border}, {"Selected", g_editor_ui_theme._colors._surface_pressed}};
            f32 x = 20.0f;
            for (const auto &[name, color] : swatches)
            {
                auto *swatch = canvas->AddChild<UI::Border>();
                UI::UIBrush brush;
                brush._tint = color;
                swatch->GetStyleOverride().SetBackground(brush);
                swatch->GetStyleOverride().SetBorderWidth(0.0f);
                Place(swatch, x, 42, 180, 22);
                label(name, x, 66, 180);
                x += 210.0f;
            }
            const char *kStates[] = {"Normal", "Hover", "Pressed", "Focused", "Disabled", "Primary"};
            for (u32 i = 0u; i < 6u; ++i)
            {
                auto *button = canvas->AddChild<UI::IconButton>(UI::EUIIcon::Plus, kStates[i]);
                Place(button, 20.0f + i * 138.0f, 100, 126, 26);
                if (i == 1u) button->SetHovered(true);
                if (i == 2u) button->SetPressed(true);
                if (i == 3u) button->SetFocused(true);
                if (i == 4u) button->SetInteractiveEnabled(false);
                if (i == 5u) button->SetStyleId("Primary");
            }
            auto *icon = canvas->AddChild<UI::IconButton>(UI::EUIIcon::Plus);
            icon->SetStyleId("Editor.IconButton");
            Place(icon, 20, 142, 22, 22);
            auto *toolbar = canvas->AddChild<UI::Button>("Toolbar button");
            toolbar->SetStyleId("Editor.ToolbarButton");
            Place(toolbar, 58, 140, 160, 26);
            label("Icon 22 / Toolbar 26 / Input 24 / Tree 26 & 24 / Section 20", 240, 142, 610);
            auto *normal_input = canvas->AddChild<UI::InputBlock>("Property input");
            normal_input->SetStyleId("Editor.PropertyInput");
            Place(normal_input, 20, 184, 250, 24);
            auto *focused_input = canvas->AddChild<UI::InputBlock>("Focused selection");
            focused_input->Name("AutomationThemeFocusedInput");
            focused_input->SetStyleId("Editor.PropertyInput");
            Place(focused_input, 300, 184, 250, 24);
            auto *disabled_input = canvas->AddChild<UI::InputBlock>("Disabled input");
            disabled_input->SetInteractiveEnabled(false);
            Place(disabled_input, 580, 184, 250, 24);

            for (u32 i = 0u; i < 2u; ++i)
            {
                auto *tree = canvas->AddChild<UI::TreeView>();
                if (i == 1u) tree->SetStyleId("Editor.SecondaryTree");
                tree->SetDataSource(source.get());
                tree->SetSelectedItem(2u, false);
                tree->SetExpanded(1u, i == 1u);
                Place(tree, 20.0f + i * 280.0f, 240, 250, 98);
            }
            auto *table = canvas->AddChild<UI::UITableElement>();
            table->SetDataSource(source.get());
            table->AddColumn({"Name", 150.0f, true});
            table->AddColumn({"Size", 80.0f});
            table->SetSelectedRow(1);
            table->SortByColumn(0);
            Place(table, 580, 240, 250, 104);
            for (u32 index = 0u; index < static_cast<u32>(UI::EUIIcon::None); ++index)
            {
                auto *glyph = canvas->AddChild<UI::Icon>(static_cast<UI::EUIIcon>(index), 16.0f);
                Place(glyph, 20.0f + index * 28.0f, 348, 22, 22);
            }
            auto *section = canvas->AddChild<UI::CollapsibleView>("SECTION HEADER");
            section->SetStyleId("Editor.SectionHeader");
            Place(section, 20, 376, 400, 142);
            auto *section_text = section->GetContent()->AddChild<UI::Text>("Section content / Open Sans fallback");
            section_text->GetSlot()->Size({370, 24});
            auto *popup_frame = canvas->AddChild<UI::Border>();
            popup_frame->SetStyleId("Popup");
            Place(popup_frame, 460, 376, 370, 142);
            auto *list = popup_frame->AddChild<UI::ListView>();
            list->SetStyleId("Popup");
            for (const String text : {String("Popup / backdrop blur"), String("Selected menu entry"), String("Normal menu entry")})
            {
                auto item = MakeRef<UI::Text>(text);
                list->AddItem(item);
                item->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({340, 26});
            }
            list->SetSelectedIndex(1);
            manager->ShowPopupAt(236.0f, 120.0f, frame, [source]() {}, nullptr, false, false);
            manager->GetPopupWidget()->Name(kPreviewName);
            manager->SetFocus(focused_input);
            focused_input->SelectAllText();
            const auto &theme = g_editor_ui_theme;
            AutomationObject metrics{
                {"fixture", AutomationValue(String(kPreviewName))},
                {"input_has_selection", AutomationValue(focused_input->HasTextSelection())},
                {"tree_height", AutomationValue(theme._tree_view_style._row_height)},
                {"input_height", AutomationValue(theme._input_style._min_size.y)},
                {"section_height", AutomationValue(theme._collapsible_view_style._header_height)}};
            return AutomationResult::Ok(AutomationValue(std::move(metrics)));
        });
    }
}
#endif
