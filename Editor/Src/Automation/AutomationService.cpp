#include "Automation/AutomationService.h"

#include "Automation/AutomationReadModel.h"
#include "Widgets/StyleThemeEditor.h"
#include "Widgets/UIAnimationDemo.h"
#include "Common/EditorStyle.h"
#include "EditorApp.h"
#include "UI/Style/UITheme.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include "UI/Widget.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/TextRenderer.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/ResourceMgr.h"
#include <cmath>

namespace Ailu
{
    namespace Editor
    {
#ifdef _DEBUG
        void RegisterThemePreview(EditorAutomationRegistry &registry);
#endif
        namespace
        {
            const char *PermissionToString(EAutomationPermission permission)
            {
                switch (permission)
                {
                    case EAutomationPermission::kReadOnly: return "read_only";
                    case EAutomationPermission::kSafeWrite: return "safe_write";
                    case EAutomationPermission::kDestructiveWrite: return "destructive_write";
                    case EAutomationPermission::kExternalEffect: return "external_effect";
                }
                return "read_only";
            }
        }// namespace

        void EditorAutomationService::Initialize()
        {
            if (_is_initialized)
                return;

            // Smoke-test method so the request/response loop is verifiable end to end.
            AutomationMethodDesc ping_desc;
            ping_desc._name = "automation.ping";
            ping_desc._description = "Echo the input arguments back as a smoke test.";
            ping_desc._permission = EAutomationPermission::kReadOnly;
            _registry.Register("automation.ping", std::move(ping_desc),
                               [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                               {
                                   AutomationObject result = arguments;
                                   result.emplace("pong", AutomationValue(true));
                                   return AutomationResult::Ok(AutomationValue(std::move(result)));
                               });

            // Introspection: feeds MCP tool-schema generation from one source of truth.
            AutomationMethodDesc list_desc;
            list_desc._name = "automation.list_methods";
            list_desc._description = "Return every registered automation method with its input schema.";
            list_desc._permission = EAutomationPermission::kReadOnly;
            _registry.Register("automation.list_methods", std::move(list_desc),
                               [](EditorAutomationContext &context, const AutomationObject &) -> AutomationResult
                               {
                                   AutomationArray methods;
                                   if (context._registry != nullptr)
                                   {
                                       context._registry->ForEachMethod([&methods](const AutomationMethodDesc &method)
                                       {
                                           AutomationObject entry;
                                           entry.emplace("name", AutomationValue(method._name));
                                           entry.emplace("description", AutomationValue(method._description));
                                           entry.emplace("permission", AutomationValue(PermissionToString(method._permission)));
                                           AutomationArray params;
                                           for (const AutomationParamDesc &param : method._input_schema._params)
                                           {
                                               AutomationObject param_entry;
                                               param_entry.emplace("name", AutomationValue(param._name));
                                               param_entry.emplace("description", AutomationValue(param._description));
                                               param_entry.emplace("type", AutomationValue(ValueTypeToString(param._type)));
                                               param_entry.emplace("required", AutomationValue(param._required));
                                               param_entry.emplace("is_array", AutomationValue(param._is_array));
                                               if (!param._enum_values.empty())
                                               {
                                                   AutomationArray values;
                                                   for (const String &value : param._enum_values)
                                                       values.emplace_back(AutomationValue(value));
                                                   param_entry.emplace("enum_values", AutomationValue(std::move(values)));
                                               }
                                               params.emplace_back(AutomationValue(std::move(param_entry)));
                                           }
                                           entry.emplace("input_schema", AutomationValue(std::move(params)));
                                           methods.emplace_back(AutomationValue(std::move(entry)));
                                       });
                                   }
                                   AutomationObject result;
                                   result.emplace("methods", AutomationValue(std::move(methods)));
                                   return AutomationResult::Ok(AutomationValue(std::move(result)));
                               });

#ifdef _DEBUG
            AutomationMethodDesc animation_demo_desc;
            animation_demo_desc._name = "editor.ui_animation_demo";
            animation_demo_desc._description = "Control temporary native UI transform/style animation demos (Debug only).";
            animation_demo_desc._permission = EAutomationPermission::kSafeWrite;
            animation_demo_desc._input_schema.AddParam("action", "Transform, fade, style and opt-in Popup demo actions.", EAutomationValueType::kString);
            animation_demo_desc._input_schema._params.back()._enum_values = {"show", "start", "reverse", "remove", "close", "fade", "popup_show", "popup_close",
                "visual_show", "visual_close", "visual_normal", "visual_hover", "visual_pressed", "visual_focused", "visual_fade",
                "visual_slow", "visual_fast"};
            _registry.Register("editor.ui_animation_demo", std::move(animation_demo_desc),
                [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                {
                    if (!UI::UIManager::Get())
                        return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "UIManager unavailable");
                    const auto action_it = arguments.find("action");
                    const String action = action_it == arguments.end() ? "show" : action_it->second.AsString();
                    if (!RunUIAnimationDemoAction(action))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Invalid action, demo closed, or animation targets removed");
                    return AutomationResult::Ok(AutomationValue(true));
                });

            AutomationMethodDesc chrome_desc;
            chrome_desc._name = "editor.chrome";
            chrome_desc._description = "Inspect actual arranged chrome and Dock widget geometry (Debug only).";
            chrome_desc._permission = EAutomationPermission::kReadOnly;
            _registry.Register("editor.chrome", std::move(chrome_desc),
                [](EditorAutomationContext &, const AutomationObject &) -> AutomationResult
                {
                    AutomationArray widgets;
                    auto rect_value = [](Vector4f rect)
                    {
                        return AutomationValue(AutomationArray{AutomationValue((double)rect.x), AutomationValue((double)rect.y),
                            AutomationValue((double)rect.z), AutomationValue((double)rect.w)});
                    };
                    for (const auto &widget : UI::UIManager::Get()->_widgets)
                    {
                        if (!widget || !widget->Root() || widget->_visibility != UI::EVisibility::kVisible) continue;
                        AutomationObject entry;
                        entry.emplace("name", AutomationValue(widget->Name()));
                        if (const auto *host = widget->Parent())
                            entry.emplace("native_handle", AutomationValue(std::to_string(
                                reinterpret_cast<u64>(host->GetNativeWindowPtr()))));
                        entry.emplace("rect", rect_value(widget->Root()->GetArrangeRect()));
                        const auto cache_status = UI::UIRenderer::Get()->GetWidgetTextureCacheStatus(widget.get());
                        entry.emplace("texture_cache_status", AutomationValue(cache_status == UI::EWidgetTextureCacheStatus::kHit ? "Hit" :
                            cache_status == UI::EWidgetTextureCacheStatus::kRepaint ? "Repaint" : "Geometry"));
                        entry.emplace("invalidation_count", AutomationValue(widget->GetInvalidationCount()));
                        AutomationArray elements;
                        auto visit = [&](auto &&self, UI::UIElement *element) -> void
                        {
                            if (!element || !element->IsVisible()) return;
                            AutomationObject item;
                            item.emplace("name", AutomationValue(element->Name()));
                            item.emplace("rect", rect_value(element->GetArrangeRect()));
                            const auto transform = element->GetTransform();
                            item.emplace("presented_transform", AutomationValue(AutomationArray{
                                AutomationValue((double)transform._position.x), AutomationValue((double)transform._position.y),
                                AutomationValue((double)transform._scale.x), AutomationValue((double)transform._scale.y),
                                AutomationValue((double)transform._rotation)}));
                            if (element->Name().starts_with("UIVisualAnimation"))
                            {
                                item.emplace("opacity", AutomationValue((double)element->GetOpacity()));
                                item.emplace("opacity_multiplier", AutomationValue((double)element->GetAnimatedOpacityMultiplier()));
                                if (const auto *visual = element->GetPresentedVisual())
                                {
                                    auto color_value = [](Color color)
                                    {
                                        return AutomationValue(AutomationArray{AutomationValue((double)color.r), AutomationValue((double)color.g),
                                            AutomationValue((double)color.b), AutomationValue((double)color.a)});
                                    };
                                    item.emplace("background", color_value(visual->_background._tint));
                                    item.emplace("content", color_value(visual->_content_color));
                                    item.emplace("border", color_value(visual->_border_color));
                                    item.emplace("visual_opacity", AutomationValue((double)visual->_opacity));
                                }
                            }
                            if (auto *text = dynamic_cast<UI::Text *>(element)) item.emplace("text", AutomationValue(text->GetText()));
                            if (auto *input = dynamic_cast<UI::InputBlock *>(element))
                                item.emplace("input_text", AutomationValue(input->GetContent()));
                            if (auto *button = dynamic_cast<UI::Button *>(element)) item.emplace("style_id", AutomationValue(button->GetStyleId()));
                            if (auto *split = dynamic_cast<UI::SplitView *>(element))
                            {
                                item.emplace("split_ratio", AutomationValue(split->GetRatio()));
                                item.emplace("split_horizontal", AutomationValue(split->_is_horizontal));
                            }
                            item.emplace("enabled", AutomationValue(element->IsInteractiveEnabled()));
                            item.emplace("hovered", AutomationValue(element->IsHovered()));
                            item.emplace("pressed", AutomationValue(element->IsPressed()));
                            item.emplace("focused", AutomationValue(element->IsFocused()));
                            elements.emplace_back(AutomationValue(std::move(item)));
                            for (const auto &child : element->GetChildren()) self(self, child.get());
                        };
                        visit(visit, widget->Root());
                        entry.emplace("elements", AutomationValue(std::move(elements)));
                        widgets.emplace_back(AutomationValue(std::move(entry)));
                    }
                    AutomationObject result;
                    result.emplace("widgets", AutomationValue(std::move(widgets)));
                    const auto &animation_stats = UI::UIManager::Get()->Animations().Stats();
                    result.emplace("animation_active_count", AutomationValue(UI::UIManager::Get()->Animations().ActiveCount()));
                    result.emplace("animation_evaluated_count", AutomationValue(animation_stats._evaluated_count));
                    result.emplace("animation_tick_ms", AutomationValue(animation_stats._tick_time_ms));
                    AutomationArray dock_nodes;
                    auto &dock_manager = DockManager::Get();
                    for (const auto &node : dock_manager.GetDebugNodes())
                    {
                        AutomationArray tabs;
                        for (const auto &title : node._tabs)
                            tabs.emplace_back(AutomationValue(title));
                        dock_nodes.emplace_back(AutomationValue(AutomationObject{
                            {"id", AutomationValue(node._id)}, {"parent_id", AutomationValue(node._parent_id)},
                            {"type", AutomationValue(node._type)}, {"native_handle", AutomationValue(std::to_string(node._native_handle))},
                            {"rect", rect_value(node._rect)}, {"drag_rect", rect_value(node._drag_rect)},
                            {"split_ratio", AutomationValue(node._split_ratio)},
                            {"vertical", AutomationValue(node._is_vertical_split)}, {"title", AutomationValue(node._title)},
                            {"tabs", AutomationValue(std::move(tabs))}}));
                    }
                    result.emplace("dock_nodes", AutomationValue(std::move(dock_nodes)));
                    result.emplace("dock_drag_active", AutomationValue(dock_manager.IsDockDragActive()));
                    return AutomationResult::Ok(AutomationValue(std::move(result)));
                });
#endif

            AutomationMethodDesc content_scale_desc;
            content_scale_desc._name = "editor.content_scale";
            content_scale_desc._description =
                "Query or override the main window's effective pixels per logical UI unit (Debug acceptance).";
            content_scale_desc._permission = EAutomationPermission::kExternalEffect;
            content_scale_desc._input_schema.AddParam("scale",
                                                      "Positive override; omit to query the current host scale.",
                                                      EAutomationValueType::kFloat);
            _registry.Register("editor.content_scale", std::move(content_scale_desc),
                [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                {
                    auto &window = Application::Get().GetWindow();
                    const auto scale_it = arguments.find("scale");
                    if (scale_it != arguments.end())
                    {
                        const f64 scale = scale_it->second.AsFloat(0.0);
                        if (!std::isfinite(scale) || scale < 0.5 || scale > 3.0)
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "scale must be within [0.5, 3.0]");
                        window.SetContentScaleOverride(static_cast<f32>(scale));
                    }
                    const auto [client_width, client_height] = window.GetClientSize();
                    AutomationObject result{
                        {"scale", AutomationValue(window.GetContentScale())},
                        {"client_width", AutomationValue(static_cast<u32>(client_width))},
                        {"client_height", AutomationValue(static_cast<u32>(client_height))}};
                    return AutomationResult::Ok(AutomationValue(std::move(result)));
                });

            AutomationMethodDesc theme_desc;
            theme_desc._name = "editor.theme";
            theme_desc._description = "Query or apply the Editor theme pair; optional snapshot saves both reflected objects.";
            theme_desc._permission = EAutomationPermission::kExternalEffect;
            theme_desc._input_schema.AddParam("preset", "Dark or Light preset.", EAutomationValueType::kString);
            theme_desc._input_schema.AddParam("ui_path", "Custom UITheme file.", EAutomationValueType::kString);
            theme_desc._input_schema.AddParam("style_path", "Custom EditorStyle file.", EAutomationValueType::kString);
            theme_desc._input_schema.AddParam("snapshot_directory", "Absolute existing directory for theme snapshots.", EAutomationValueType::kString);
            _registry.Register("editor.theme", std::move(theme_desc),
                [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                {
                    auto &config = EditorApp::GetEditor()->GetEditorConfig();
                    bool applied = true;
                    const auto preset = arguments.find("preset"), ui = arguments.find("ui_path"), shell = arguments.find("style_path");
                    if (ui != arguments.end() || shell != arguments.end())
                        applied = ApplyEditorTheme(preset != arguments.end() ? preset->second.AsString() : config._theme_preset,
                            shell != arguments.end() ? Path(shell->second.AsString()) : GetActiveEditorStylePath(),
                            ui != arguments.end() ? Path(ui->second.AsString()) : GetActiveUIThemePath());
                    else if (preset != arguments.end()) applied = ApplyEditorThemePreset(preset->second.AsString());
                    if (!applied) return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Theme rejected; active pair retained");
                    const auto snapshot = arguments.find("snapshot_directory");
                    if (snapshot != arguments.end())
                    {
                        const Path directory(snapshot->second.AsString());
                        if (!directory.is_absolute() || !std::filesystem::is_directory(directory) ||
                            !SaveUIThemeToFile(directory / "UITheme.json") || !SaveEditorStyleToFile(directory / "EditorStyle.json"))
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Snapshot directory must exist and be writable");
                    }
                    const auto *popup = g_editor_ui_theme.FindButtonStyle("Popup");
                    const auto *font = UI::TextRenderer::GetDefaultFont();
                    const auto *emphasis_font = UI::TextRenderer::GetFont(UI::EUIFontRole::kEmphasis);
                    auto *monospace_font = UI::TextRenderer::GetFont(UI::EUIFontRole::kMonospace);
                    AutomationObject state{
                        {"preset", AutomationValue(config._theme_preset)},
                        {"font_mode", AutomationValue(g_editor_style._ui_font_mode)},
                        {"font_hinting", AutomationValue(g_editor_style._ui_font_hinting)},
                        {"font_ttf_uri", AutomationValue(g_editor_style._ui_font_ttf)},
                        {"emphasis_font_ttf_uri", AutomationValue(g_editor_style._ui_emphasis_font_ttf)},
                        {"monospace_font_ttf_uri", AutomationValue(g_editor_style._ui_monospace_font_ttf)},
                        {"dynamic_fonts", AutomationValue(font != nullptr && font->_raster_face != nullptr)},
                        {"font_atlas_uri", AutomationValue(font && !font->_pages.empty() ?
                            ResourceMgr::GetAssetUri(Path(font->_pages[0]._file)) : String{})},
                        {"emphasis_font_atlas_uri", AutomationValue(emphasis_font && !emphasis_font->_pages.empty() ?
                            ResourceMgr::GetAssetUri(Path(emphasis_font->_pages[0]._file)) : String{})},
                        {"monospace_font_atlas_uri", AutomationValue(monospace_font && !monospace_font->_pages.empty() ?
                            ResourceMgr::GetAssetUri(Path(monospace_font->_pages[0]._file)) : String{})},
                        {"monospace_narrow_advance", AutomationValue(monospace_font ?
                            (double)monospace_font->GetChar('1')._xadvance : 0.0)},
                        {"monospace_wide_advance", AutomationValue(monospace_font ?
                            (double)monospace_font->GetChar('W')._xadvance : 0.0)},
                        {"monospace_narrow_width", AutomationValue((double)UI::TextRenderer::CalculateTextSize(
                            "111111", 12.0f, monospace_font).x)},
                        {"monospace_wide_width", AutomationValue((double)UI::TextRenderer::CalculateTextSize(
                            "WWWWWW", 12.0f, monospace_font).x)},
                        {"font_sample_width", AutomationValue((double)UI::TextRenderer::CalculateTextSize("Workspace", 12.0f).x)},
                        {"ui_path", AutomationValue(config._theme_ui_path)},
                        {"style_path", AutomationValue(config._theme_style_path)},
                        {"revision", AutomationValue(g_editor_ui_theme.Revision())},
                        {"primary", AutomationValue(g_editor_ui_theme.FindButtonStyle("Primary") != nullptr)},
                        {"popup_button", AutomationValue(popup != nullptr)},
                        {"popup_input", AutomationValue(g_editor_ui_theme.FindInputStyle("Popup") != nullptr)},
                        {"popup_border", AutomationValue(g_editor_ui_theme.FindBorderStyle("Popup") != nullptr)},
                        {"dropdown_popup", AutomationValue(g_editor_ui_theme.FindListViewStyle("DropdownPopup") != nullptr)},
                        {"popup_blur", AutomationValue(popup && popup->_normal._background._type == UI::EUIBrushType::kBackdropBlur)},
                        {"button_min_width", AutomationValue(g_editor_ui_theme._button_style._min_size.x)},
                        {"toolbar_height", AutomationValue(g_editor_style._toolbar_height)}
                    };
                    return AutomationResult::Ok(AutomationValue(std::move(state)));
                });

#ifdef _DEBUG
            RegisterThemePreview(_registry);
#endif
            _is_initialized = true;
            _is_shutting_down = false;
        }

        void EditorAutomationService::Finalize()
        {
            _is_shutting_down = true;
            // Fail any request still in flight so no caller waits forever.
            PendingAutomationRequest pending;
            while (_pending_requests.TryPop(pending))
            {
                if (pending._promise)
                {
                    pending._promise->set_value(AutomationResult::Fail(AutomationErrors::kEditorShuttingDown,
                                                                       "editor automation service is shutting down"));
                }
            }
            _is_initialized = false;
        }

        void EditorAutomationService::Tick()
        {
            if (!_is_initialized)
                return;
            DrainRequests();
        }

        std::future<AutomationResult> EditorAutomationService::Submit(AutomationRequest request)
        {
            auto promise = std::make_shared<std::promise<AutomationResult>>();
            std::future<AutomationResult> future = promise->get_future();
            _pending_requests.Push(PendingAutomationRequest{std::move(request), std::move(promise)});
            return future;
        }

        void EditorAutomationService::DrainRequests()
        {
            u32 processed = 0u;
            PendingAutomationRequest pending;
            while (processed < _max_requests_per_tick && _pending_requests.TryPop(pending))
            {
                if (pending._promise)
                    pending._promise->set_value(Execute(pending._request));
                ++processed;
            }
        }

        AutomationResult EditorAutomationService::Execute(const AutomationRequest &request)
        {
            if (!_is_initialized)
            {
                return AutomationResult::Fail(AutomationErrors::kEditorNotReady,
                                              "editor automation service is not initialized");
            }
            if (_is_shutting_down)
            {
                return AutomationResult::Fail(AutomationErrors::kEditorShuttingDown,
                                              "editor automation service is shutting down");
            }

            // Permission gate: the method's declared permission vs the request context.
            if (const AutomationMethodDesc *desc = _registry.Find(request._method))
            {
                switch (desc->_permission)
                {
                    case EAutomationPermission::kReadOnly:
                        break;
                    case EAutomationPermission::kSafeWrite:
                        if (!request._context._allow_write)
                            return AutomationResult::Fail(AutomationErrors::kPermissionDenied,
                                                          "safe write is not allowed for this caller");
                        break;
                    case EAutomationPermission::kDestructiveWrite:
                    case EAutomationPermission::kExternalEffect:
                        if (!request._context._allow_destructive)
                            return AutomationResult::Fail(AutomationErrors::kPermissionDenied,
                                                          "destructive write is not allowed for this caller");
                        break;
                }
            }

            EditorAutomationContext context;
            context._request = &request._context;
            context._registry = &_registry;
            return _registry.Invoke(request._method, context, request._arguments);
        }
    }// namespace Editor
}// namespace Ailu
