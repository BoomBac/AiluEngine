#ifdef _DEBUG
#include "Automation/AutomationService.h"
#include "Common/EditorStyle.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/FontAtlasCache.h"
#include "UI/UIFramework.h"
#include "UI/Widget.h"
#include "Widgets/StyleThemeEditor.h"

namespace Ailu::Editor
{
    namespace
    {
        constexpr const char *kFontPreviewName = "AutomationFontPreview";
        void PlaceFontControl(UI::UIElement *element, f32 x, f32 y, f32 width, f32 height)
        {
            element->GetSlotAs<UI::CanvasSlot>().Position({x, y}).Size({width, height});
        }
    }

    void RegisterFontPreview(EditorAutomationRegistry &registry)
    {
        AutomationMethodDesc desc;
        desc._name = "editor.font_preview";
        desc._description = "Temporary native font matrix and atlas counters (Debug only).";
        desc._permission = EAutomationPermission::kExternalEffect;
        desc._input_schema.AddParam("stats", "Read atlas counters without changing the fixture.",
                                    EAutomationValueType::kBool);
        desc._input_schema.AddParam("close", "Close this fixture.", EAutomationValueType::kBool);
        desc._input_schema.AddParam("stress", "Add a 128px ASCII multipage row.", EAutomationValueType::kBool);
        desc._input_schema.AddParam("text", "Sample text for incremental glyph validation.",
                                    EAutomationValueType::kString);
        desc._input_schema.AddParam("transparent", "Render the fixture without a background over the Editor UI.",
                                    EAutomationValueType::kBool);
        registry.Register("editor.font_preview", std::move(desc), [](EditorAutomationContext &,
                                                        const AutomationObject &arguments) -> AutomationResult
        {
            auto *manager = UI::UIManager::Get();
            if (!manager) return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "UIManager unavailable");
            const auto stats = arguments.find("stats");
            const auto close = arguments.find("close");
            if (stats == arguments.end() || !stats->second.AsBool())
            {
                if (auto *popup = manager->GetPopupWidget(); popup)
                {
                    if (popup->Name() != kFontPreviewName)
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Close existing popup first");
                    manager->HidePopup();
                }
                if (close == arguments.end() || !close->second.AsBool())
                {
                    const auto stress_arg = arguments.find("stress");
                    const bool stress = stress_arg != arguments.end() && stress_arg->second.AsBool();
                    const auto text_arg = arguments.find("text");
                    const String sample = text_arg == arguments.end() ? "SceneView 12345" : text_arg->second.AsString();
                    if (sample.size() > 256)
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                      "Sample text is limited to 256 bytes");
                    const auto transparent_arg = arguments.find("transparent");
                    const bool transparent = transparent_arg != arguments.end() && transparent_arg->second.AsBool();
                    auto frame = MakeRef<UI::Border>();
                    frame->GetSlot()->Size({880.0f, stress ? 660.0f : 470.0f});
                    if (transparent)
                    {
                        UI::UIBrush brush;
                        brush._type = UI::EUIBrushType::kColor;
                        brush._tint = Colors::kTransparent;
                        frame->GetStyleOverride().SetBackground(brush);
                    }
                    auto *canvas = frame->AddChild<UI::Canvas>();
                    auto label = [&](const String &text, f32 x, f32 y, f32 width, f32 size, UI::EUIFontRole role)
                    {
                        auto *element = canvas->AddChild<UI::Text>(text);
                        PlaceFontControl(element, x, y, width, size > 32 ? 150.0f : 26.0f);
                        element->FontSize(size);
                        element->SetFontRole(role);
                        return element;
                    };
                    label("Native font matrix: roles / 10.5, 12, 14 px / X phase 0, .25, .5, .75",
                          16, 12, 848, 12, UI::EUIFontRole::kBody);
                    u32 row = 0;
                    for (auto role : {UI::EUIFontRole::kBody, UI::EUIFontRole::kEmphasis, UI::EUIFontRole::kMonospace})
                        for (f32 size : {10.5f, 12.0f, 14.0f})
                        {
                            const f32 y = 52.0f + row++ * 30.0f;
                            label(std::format("{} / {}", static_cast<u32>(role), size),
                                  16, y, 100, 12, UI::EUIFontRole::kBody);
                            for (u32 phase = 0; phase < 4; ++phase)
                                label(sample, 120.0f + phase * 184.25f, y, 180, size, role);
                        }
                    auto *input = canvas->AddChild<UI::InputBlock>("AV 123.45 path/to/asset");
                    input->Name("AutomationFontInput");
                    input->GetStyleOverride().SetFontSize(10.5f);
                    input->GetStyleOverride().SetFontRole(UI::EUIFontRole::kMonospace);
                    PlaceFontControl(input, 16, 420, 400, 24);
                    if (stress)
                    {
                        String ascii;
                        for (char c = 33; c <= 126; ++c) ascii += c;
                        label(ascii, 16, 456, 600, 128, UI::EUIFontRole::kBody);
                        label("~", 720, 456, 144, 128, UI::EUIFontRole::kBody);
                    }
                    manager->ShowPopupAt(48, 100, frame, nullptr, nullptr, false, false);
                    manager->GetPopupWidget()->Name(kFontPreviewName);
                    manager->SetFocus(input);
                    input->SelectAllText();
                }
            }
            const auto counters = manager->FontAtlases().Stats();
            const auto input = manager->GetFocusedElement() ?
                manager->GetFocusedElement()->As<UI::InputBlock>() : nullptr;
            const auto content_rect = input ? input->GetContentRect() : Vector4f{};
            const f32 text_width = input ? input->TextRectSize().x : 0.0f;
            AutomationObject state{
                {"input_text_width", AutomationValue(text_width)},
                {"input_hit_text_mid", AutomationValue(input ?
                    input->IndexFromMouseX(content_rect.x + text_width * 0.5f) : 0u)},
                {"input_cursor_pos", AutomationValue(input ? input->CursorPosition() : 0u)},
                {"input_select_start", AutomationValue(input ? input->SelectionStart() : 0u)},
                {"input_select_end", AutomationValue(input ? input->SelectionEnd() : 0u)},
                {"input_content_rect", AutomationValue(AutomationArray{
                    AutomationValue(static_cast<double>(content_rect.x)),
                    AutomationValue(static_cast<double>(content_rect.y)),
                    AutomationValue(static_cast<double>(content_rect.z)),
                    AutomationValue(static_cast<double>(content_rect.w))})},
                {"input_hit_left", AutomationValue(input ? input->IndexFromMouseX(content_rect.x) : 0u)},
                {"input_hit_mid", AutomationValue(input ?
                    input->IndexFromMouseX(content_rect.x + content_rect.z * 0.5f) : 0u)},
                {"input_hit_right", AutomationValue(input ?
                    input->IndexFromMouseX(content_rect.x + content_rect.z) : 0u)},
                {"font_mode", AutomationValue(g_editor_style._ui_font_mode)},
                {"family_revision", AutomationValue(manager->FontRevision())},
                {"upload_count", AutomationValue(counters._upload_count)},
                {"upload_bytes", AutomationValue(counters._upload_bytes)},
                {"cpu_atlas_bytes", AutomationValue(counters._cpu_bytes)},
                {"published_bytes", AutomationValue(counters._published_bytes)},
                {"pending_bytes", AutomationValue(counters._pending_bytes)},
                {"size_count", AutomationValue(counters._size_count)},
                {"page_count", AutomationValue(counters._page_count)},
                {"rasterized_glyphs", AutomationValue(counters._rasterized_glyphs)},
                {"raster_failures", AutomationValue(counters._raster_failures)},
                {"input_has_selection", AutomationValue(input && input->HasTextSelection())}};
            return AutomationResult::Ok(AutomationValue(std::move(state)));
        });
    }
}
#endif
