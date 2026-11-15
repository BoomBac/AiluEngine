#include "Automation/AutomationEditorService.h"

#include "Automation/AutomationReadModel.h"
#include "Automation/ViewCaptureService.h"
#include "Common/EditorLogService.h"
#include "Common/EditorStyle.h"
#include "Common/Selection.h"
#include "EditorApp.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Plugin/PluginManager.h"
#include "Project/ProjectManager.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Style/UITheme.h"
#include "UI/TextRenderer.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include "UI/Widget.h"
#include "Widgets/StyleThemeEditor.h"
#include "Widgets/UIAnimationDemo.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>

namespace Ailu
{
    namespace Editor
    {
#ifdef _DEBUG
        void RegisterThemePreview(EditorAutomationRegistry &registry);
#endif

        void RegisterEditorAutomationMethods(EditorAutomationRegistry &registry, ViewCaptureService *view_capture)
        {
#ifdef _DEBUG
            AutomationMethodDesc animation_demo_desc;
            animation_demo_desc._name = "editor.ui_animation_demo";
            animation_demo_desc._description = "Control temporary native UI transform/style animation demos (Debug only).";
            animation_demo_desc._permission = EAutomationPermission::kSafeWrite;
            animation_demo_desc._input_schema.AddParam("action", "Transform, fade, style and opt-in Popup demo actions.", EAutomationValueType::kString);
            animation_demo_desc._input_schema._params.back()._enum_values = {"show", "start", "reverse", "remove", "close", "fade", "popup_show", "popup_close",
                "visual_show", "visual_close", "visual_normal", "visual_hover", "visual_pressed", "visual_focused", "visual_fade",
                "visual_slow", "visual_fast"};
            registry.Register("editor.ui_animation_demo", std::move(animation_demo_desc),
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
            registry.Register("editor.chrome", std::move(chrome_desc),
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
            registry.Register("editor.content_scale", std::move(content_scale_desc),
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
            registry.Register("editor.theme", std::move(theme_desc),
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

            {
                AutomationMethodDesc desc;
                desc._name = "editor.play_mode";
                desc._description = "Enter, stop or toggle Editor Play mode for interactive runs; returns the resulting mode.";
                desc._permission = EAutomationPermission::kSafeWrite;
                AutomationParamDesc &action = desc._input_schema.AddParam(
                    "action", "play, stop or toggle.", EAutomationValueType::kEnum);
                action._enum_values = {"play", "stop", "toggle"};
                registry.Register("editor.play_mode", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        const auto action_it = arguments.find("action");
                        const String action = action_it != arguments.end() && action_it->second.IsString()
                                                  ? action_it->second.AsString()
                                                  : String("toggle");
                        SceneManagement::SceneMgr &scene_manager = SceneManagement::SceneMgr::Get();
                        const bool was_playing = scene_manager.IsPlaying();
                        if (action == "play")
                        {
                            if (!was_playing)
                                scene_manager.EnterPlayMode();
                        }
                        else if (action == "stop")
                        {
                            if (was_playing)
                                scene_manager.ExitPlayMode();
                        }
                        else if (action == "toggle")
                        {
                            if (was_playing)
                                scene_manager.ExitPlayMode();
                            else
                                scene_manager.EnterPlayMode();
                        }
                        else
                        {
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "action must be play, stop or toggle");
                        }
                        AutomationObject result;
                        result.emplace("play_mode", AutomationValue(scene_manager.IsPlaying()));
                        result.emplace("editor_mode", AutomationValue(scene_manager.IsPlaying() ? "play" : "edit"));
                        result.emplace("scene_guid", AutomationValue(
                            scene_manager.ActiveScene() != nullptr
                                ? scene_manager.ActiveScene()->AssetGuid().ToString()
                                : String{}));
                        return AutomationResult::Ok(AutomationValue(std::move(result)));
                    });
            }

            {
                AutomationMethodDesc desc;
                desc._name = "editor.observe";
                desc._description =
                    "Bounded structured observation of editor mode, scene revisions, selection, entity summaries, "
                    "recent warning/error logs and the last completed view capture id.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("since_revision", "Only include entity summaries when the scene edit revision differs.",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("since_log_id", "Only include warning/error logs newer than this sequence id.",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("max_entities", "Maximum entity summaries (1 to 128, default 32).",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("max_logs", "Maximum warning/error logs (0 to 50, default 8).",
                                            EAutomationValueType::kInteger);
                registry.Register("editor.observe", std::move(desc),
                    [view_capture](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        const auto arg_int = [&arguments](const char *key, i64 fallback) -> i64
                        {
                            const auto it = arguments.find(key);
                            return it != arguments.end() && it->second.IsInt() ? it->second.AsInt() : fallback;
                        };
                        const i64 since_revision = arg_int("since_revision", -1);
                        const i64 since_log_id = arg_int("since_log_id", -1);
                        const u32 max_entities = static_cast<u32>(std::clamp<i64>(arg_int("max_entities", 32), 1, 128));
                        const u32 max_logs = static_cast<u32>(std::clamp<i64>(arg_int("max_logs", 8), 0, 50));

                        AutomationObject result;
                        const char *mode = Application::Get()._is_playing_mode ? "play" :
                            (Application::Get()._is_simulate_mode ? "simulate" : "edit");
                        result.emplace("editor_mode", AutomationValue(mode));
                        result.emplace("project_path", AutomationValue(ProjectManager::Get().HasOpenedProject()
                            ? ToChar(ProjectManager::Get().CurrentProject().RootDirectory()) : String{}));

                        SceneManagement::Scene *scene = SceneManagement::SceneMgr::Get().ActiveScene();
                        AutomationObject scene_info;
                        const bool scene_changed = scene != nullptr &&
                            (since_revision < 0 || scene->EditRevision() != static_cast<u64>(since_revision));
                        if (scene != nullptr)
                        {
                            scene_info.emplace("guid", AutomationValue(scene->AssetGuid().ToString()));
                            scene_info.emplace("name", AutomationValue(scene->Name()));
                            scene_info.emplace("structure_revision", AutomationValue(scene->StructureRevision()));
                            scene_info.emplace("edit_revision", AutomationValue(scene->EditRevision()));
                            scene_info.emplace("entity_count", AutomationValue(scene->EntityNum()));
                        }
                        result.emplace("scene", AutomationValue(std::move(scene_info)));
                        result.emplace("scene_changed", AutomationValue(scene_changed));

                        AutomationArray selection;
                        for (const ECS::Entity entity : Selection::SelectedEntities())
                        {
                            if (selection.size() >= 64u)
                                break;
                            const Guid *guid = scene != nullptr ? scene->FindEntityGuid(entity) : nullptr;
                            if (guid != nullptr)
                                selection.emplace_back(AutomationValue(guid->ToString()));
                        }
                        result.emplace("selection", AutomationValue(std::move(selection)));

                        AutomationArray entities;
                        u32 total_entities = 0u;
                        if (scene != nullptr && scene_changed)
                        {
                            for (const ECS::Entity entity : scene->EntityView())
                            {
                                if (entity == scene->SceneRoot())
                                    continue;
                                ++total_entities;
                                if (entities.size() >= max_entities)
                                    continue;
                                const Guid *guid = scene->FindEntityGuid(entity);
                                if (guid == nullptr)
                                    continue;
                                const ECS::TagComponent *tag = scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
                                AutomationObject entry;
                                entry.emplace("guid", AutomationValue(guid->ToString()));
                                entry.emplace("name", AutomationValue(tag != nullptr ? tag->_name : String{}));
                                entry.emplace("enabled", AutomationValue(scene->IsEntityEnabled(entity)));
                                if (const auto *hierarchy = scene->GetRegister().GetComponent<ECS::CHierarchy>(entity);
                                    hierarchy != nullptr)
                                {
                                    const Guid *parent_guid = scene->FindEntityGuid(hierarchy->_parent);
                                    entry.emplace("parent_guid", AutomationValue(parent_guid != nullptr
                                        ? parent_guid->ToString() : String{}));
                                }
                                AutomationArray components;
                                for (const ECS::ComponentTypeId type : scene->GetRegister().GetEntityComponentTypes(entity))
                                    components.emplace_back(AutomationValue(ComponentStableTypeName(type)));
                                entry.emplace("components", AutomationValue(std::move(components)));
                                entities.emplace_back(AutomationValue(std::move(entry)));
                            }
                        }
                        result.emplace("entities", AutomationValue(std::move(entities)));
                        result.emplace("entities_truncated", AutomationValue(total_entities > max_entities));

                        AutomationArray logs;
                        u64 log_revision = 0u;
                        if (EditorLogService *log_service = EditorApp::GetEditor() != nullptr
                            ? EditorApp::GetEditor()->GetLogService() : nullptr)
                        {
                            log_service->DrainPending(128u, std::chrono::microseconds(1000));
                            log_revision = log_service->Revision();
                            Vector<EditorLogRecord> records;
                            log_service->GetSnapshot(records);
                            for (auto it = records.rbegin(); it != records.rend() && logs.size() < max_logs; ++it)
                            {
                                if (it->_level < ELogLevel::kWarning)
                                    continue;
                                if (since_log_id >= 0 && it->_sequence <= static_cast<u64>(since_log_id))
                                    continue;
                                AutomationObject entry;
                                entry.emplace("id", AutomationValue(it->_sequence));
                                entry.emplace("level", AutomationValue(it->_level == ELogLevel::kError ? "error" : "warning"));
                                entry.emplace("message", AutomationValue(it->_message));
                                entry.emplace("file", AutomationValue(String(it->_file)));
                                entry.emplace("line", AutomationValue(it->_line));
                                entry.emplace("timestamp_ms", AutomationValue(static_cast<i64>(
                                    std::chrono::duration_cast<std::chrono::milliseconds>(
                                        it->_timestamp.time_since_epoch()).count())));
                                logs.emplace_back(AutomationValue(std::move(entry)));
                            }
                        }
                        std::reverse(logs.begin(), logs.end());
                        result.emplace("logs", AutomationValue(std::move(logs)));
                        result.emplace("log_revision", AutomationValue(log_revision));
                        result.emplace("last_capture_id", AutomationValue(
                            view_capture != nullptr ? view_capture->LastCompletedCaptureId() : 0u));
                        return AutomationResult::Ok(AutomationValue(std::move(result)));
                    });
            }

            {
                AutomationMethodDesc desc;
                desc._name = "plugin.list";
                desc._description = "List discovered and loaded Editor/runtime plugins.";
                desc._permission = EAutomationPermission::kReadOnly;
                registry.Register("plugin.list", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &) -> AutomationResult
                    {
                        EditorApp *editor = EditorApp::GetEditor();
                        PluginManager *manager = editor != nullptr ? editor->GetPluginManager() : nullptr;
                        if (manager == nullptr)
                            return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "PluginManager unavailable");
                        AutomationArray discovered;
                        for (const PluginManifest &manifest : manager->DiscoveredPlugins())
                        {
                            discovered.emplace_back(AutomationValue(AutomationObject{
                                {"id", AutomationValue(manifest._id)},
                                {"name", AutomationValue(manifest._name)},
                                {"version", AutomationValue(manifest._version)},
                                {"autoload", AutomationValue(manifest._autoload)},
                                {"loaded", AutomationValue(manager->IsLoaded(manifest._id))}}));
                        }
                        return AutomationResult::Ok(AutomationValue(AutomationObject{
                            {"plugins", AutomationValue(std::move(discovered))},
                            {"loaded_count", AutomationValue(manager->LoadedPluginCount())}}));
                    });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "plugin.load";
                desc._description = "Load a discovered plugin by id (destructive: executes plugin code in-process).";
                desc._permission = EAutomationPermission::kDestructiveWrite;
                desc._input_schema.AddParam("plugin_id", "Manifest plugin id.", EAutomationValueType::kString, true);
                registry.Register("plugin.load", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        EditorApp *editor = EditorApp::GetEditor();
                        PluginManager *manager = editor != nullptr ? editor->GetPluginManager() : nullptr;
                        const auto id_it = arguments.find("plugin_id");
                        if (manager == nullptr || id_it == arguments.end() || !id_it->second.IsString())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "plugin_id and PluginManager are required");
                        const String plugin_id = id_it->second.AsString();
                        if (!manager->LoadPlugin(plugin_id))
                            return AutomationResult::Fail(AutomationErrors::kCommandFailed,
                                                          std::format("plugin '{}' did not load", plugin_id));
                        return AutomationResult::Ok(AutomationValue(AutomationObject{
                            {"plugin_id", AutomationValue(plugin_id)},
                            {"loaded", AutomationValue(manager->IsLoaded(plugin_id))},
                            {"loaded_count", AutomationValue(manager->LoadedPluginCount())}}));
                    });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "plugin.unload";
                desc._description = "Unload a loaded plugin by id; registered methods and UI owners must be released first.";
                desc._permission = EAutomationPermission::kDestructiveWrite;
                desc._input_schema.AddParam("plugin_id", "Manifest plugin id.", EAutomationValueType::kString, true);
                registry.Register("plugin.unload", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        EditorApp *editor = EditorApp::GetEditor();
                        PluginManager *manager = editor != nullptr ? editor->GetPluginManager() : nullptr;
                        const auto id_it = arguments.find("plugin_id");
                        if (manager == nullptr || id_it == arguments.end() || !id_it->second.IsString())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "plugin_id and PluginManager are required");
                        const String plugin_id = id_it->second.AsString();
                        if (!manager->UnloadPlugin(plugin_id))
                            return AutomationResult::Fail(AutomationErrors::kCommandFailed,
                                                          std::format("plugin '{}' did not unload", plugin_id));
                        return AutomationResult::Ok(AutomationValue(AutomationObject{
                            {"plugin_id", AutomationValue(plugin_id)},
                            {"loaded", AutomationValue(manager->IsLoaded(plugin_id))},
                            {"loaded_count", AutomationValue(manager->LoadedPluginCount())}}));
                    });
            }

#ifdef _DEBUG
            RegisterThemePreview(registry);
#endif
        }
    }// namespace Editor
}// namespace Ailu
