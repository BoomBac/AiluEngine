#include "Framework/Common/Log.h"
#include "Common/EditorTheme.h"
#include "Framework/Interface/ImportSettings.h"
#include "Common/EditorStyle.h"
#include "EditorApp.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Font.h"
#include "Render/Texture.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "UI/Style/UITheme.h"
#include "UI/UIElement.h"
#include "UI/UIFramework.h"
#include "UI/Widget.h"
#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <cwctype>
#include <algorithm>
#include <cmath>

namespace Ailu::Editor
{
    namespace
    {
        Path NormalizeThemePath(const Path &path)
        {
            if (path.empty()) return {};
            auto text = std::filesystem::weakly_canonical(std::filesystem::absolute(path)).wstring();
            std::transform(text.begin(), text.end(), text.begin(), [](wchar_t c) { return std::towlower(c); });
            return Path(text);
        }

        // Overlay defaults before reflection reads: missing primitive fields otherwise become zero.
        bool MergeThemeJson(rapidjson::Value &target, const rapidjson::Value &source, rapidjson::Document::AllocatorType &allocator)
        {
            if (target.IsObject() && source.IsObject())
            {
                for (auto it = source.MemberBegin(); it != source.MemberEnd(); ++it)
                {
                    auto found = target.FindMember(it->name);
                    if (found != target.MemberEnd() && !MergeThemeJson(found->value, it->value, allocator)) return false;
                }
                return true;
            }
            if (target.GetType() != source.GetType() && !(target.IsNumber() && source.IsNumber()) &&
                !(target.IsBool() && source.IsBool())) return false;
            if (target.IsArray() && !target.Empty() && !target[0].IsObject())
            {
                if (target.Size() != source.Size()) return false;
                for (rapidjson::SizeType i = 0; i < target.Size(); ++i)
                    if (!MergeThemeJson(target[i], source[i], allocator)) return false;
                return true;
            }
            target.CopyFrom(source, allocator);
            return true;
        }

        template<typename T>
        bool ReadTheme(const Path &path, T &value)
        {
            String text;
            if (!FileManager::ReadFile(path, text)) return false;
            rapidjson::Document source;
            source.Parse(text.c_str());
            if (source.HasParseError() || !source.IsObject() || source.ObjectEmpty()) return false;
            // Existing Light resources use object maps; reflection writes arrays of key/value pairs.
            for (auto it = source.MemberBegin(); it != source.MemberEnd(); ++it)
            {
                const String name = it->name.GetString();
                if (!name.ends_with("_styles") || !it->value.IsObject()) continue;
                rapidjson::Value entries(rapidjson::kArrayType);
                for (auto entry = it->value.MemberBegin(); entry != it->value.MemberEnd(); ++entry)
                {
                    rapidjson::Value pair(rapidjson::kObjectType), key, data;
                    key.CopyFrom(entry->name, source.GetAllocator());
                    data.CopyFrom(entry->value, source.GetAllocator());
                    pair.AddMember("key", key, source.GetAllocator());
                    pair.AddMember("value", data, source.GetAllocator());
                    entries.PushBack(pair, source.GetAllocator());
                }
                it->value.Swap(entries);
            }
            JsonArchive defaults;
            defaults << value;
            rapidjson::Document merged;
            merged.Parse(defaults.SaveToString().c_str());
            for (auto it = source.MemberBegin(); it != source.MemberEnd(); ++it)
            {
                String name = it->name.GetString();
                if (!name.ends_with("_styles")) continue;
                if (!it->value.IsArray()) return false;
                name.pop_back();
                const auto base = merged.FindMember(name.c_str());
                if (base == merged.MemberEnd()) continue;
                for (auto &entry : it->value.GetArray())
                {
                    if (!entry.IsObject() || !entry.HasMember("key") || !entry["key"].IsString() ||
                        !entry.HasMember("value") || !entry["value"].IsObject()) return false;
                    rapidjson::Value complete;
                    complete.CopyFrom(base->value, source.GetAllocator());
                    if (!MergeThemeJson(complete, entry["value"], source.GetAllocator())) return false;
                    entry["value"].Swap(complete);
                }
            }
            bool has_known_field = false;
            for (auto it = source.MemberBegin(); it != source.MemberEnd(); ++it)
                has_known_field |= merged.HasMember(it->name);
            if (!has_known_field || !MergeThemeJson(merged, source, merged.GetAllocator())) return false;
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            merged.Accept(writer);
            JsonArchive archive;
            if (!archive.LoadFromString(buffer.GetString())) return false;
            archive >> value;
            return true;
        }
    }

    Path GetActiveUIThemePath() { return Path(EditorApp::GetEditor()->GetEditorConfig()._theme_ui_path); }
    Path GetActiveEditorStylePath() { return Path(EditorApp::GetEditor()->GetEditorConfig()._theme_style_path); }

    void ApplyUIThemeChanges()
    {
        g_editor_ui_theme.BumpRevision();
        auto *manager = UI::UIManager::Get();
        if (!manager) return;
        manager->SetTheme(&g_editor_ui_theme);
        for (const auto &widget : manager->_widgets)
        {
            if (!widget || !widget->Root()) continue;
            // Invalidate every descendant, including hidden tabs and floating-window widgets.
            auto invalidate = [](auto &&self, UI::UIElement *element) -> void
            {
                element->InvalidateStyle(UI::EStyleInvalidation::kLayoutAndPaint);
                for (const auto &child : element->GetChildren()) self(self, child.get());
            };
            invalidate(invalidate, widget->Root());
        }
    }

    bool ApplyEditorTheme(const String &preset_id, const Path &style_path, const Path &ui_path)
    {
        try
        {
            const bool light = preset_id == "Light";
            const Path resolved_style = style_path.empty()
                ? Path(EditorApp::GetEditorRootPath()) / (light ? L"Res/UI/EditorStyle_Light.json" : L"Res/UI/EditorStyle.json") : style_path;
            auto style = light ? DefaultLight() : DefaultDark();
            auto theme = light ? UI::UITheme::DefaultLight() : UI::UITheme::DefaultDark();
            if (!ReadTheme(resolved_style, style) || !ReadTheme(ui_path, theme) ||
                !std::isfinite(style._toolbar_height) || style._toolbar_height <= 0.0f ||
                !std::isfinite(style._window_title_height) || style._window_title_height <= 0.0f ||
                !std::isfinite(style._panel_tab_height) || style._panel_tab_height <= 0.0f ||
                !std::isfinite(style._workspace_tab_height) || style._workspace_tab_height <= 0.0f ||
                !std::isfinite(style._title_content_overlap) || style._title_content_overlap < 0.0f ||
                style._title_content_overlap >= std::min({style._window_title_height, style._panel_tab_height, style._workspace_tab_height}) ||
                !std::isfinite(style._status_bar_height) || style._status_bar_height <= 0.0f ||
                !std::isfinite(style._editor_rail_width) || style._editor_rail_width < 0.0f ||
                !std::isfinite(theme._typography._normal_font_size) || theme._typography._normal_font_size <= 0.0f ||
                theme._button_style._min_size.x < 0.0f || theme._input_style._min_size.y <= 0.0f)
            {
                LOG_ERROR("Editor theme '{}' rejected; current theme retained ({}, {})", preset_id, style_path.string(), ui_path.string());
                return false;
            }
            if (style._ui_font_mode != "atlas" && style._ui_font_mode != "dynamic_hinted")
                throw std::runtime_error("Unknown UI font mode");
            const bool dynamic = style._ui_font_mode == "dynamic_hinted";
            if (dynamic && style._ui_font_hinting != "native" && style._ui_font_hinting != "auto_light")
                throw std::runtime_error("Unknown UI font hinting mode");
            auto load_font = [&](const String &atlas_uri, const String &metrics_uri,
                                 const String &ttf_uri) -> Ref<Render::Font>
            {
                if (dynamic)
                {
                    auto *manager = UI::UIManager::Get();
                    Path path;
                    if (!manager || ttf_uri.empty() || !AssetSystem::TryResolveAssetUri(ttf_uri, path))
                        throw std::runtime_error("Invalid dynamic UI font resource URI");
                    auto font = MakeRef<Render::Font>();
                    const auto revision = static_cast<u64>(std::filesystem::last_write_time(path).time_since_epoch().count());
                    font->_raster_face = manager->RasterFonts().LoadFace(path, revision);
                    font->_raster_hinting = style._ui_font_hinting == "native" ?
                        Render::EFontHinting::kNative : Render::EFontHinting::kAutoLight;
                    // Validate metrics/rasterization for every role before committing any theme or font reference.
                    for (f32 size : {10.5f, 12.0f, 14.0f})
                        Render::LayoutRasterText("Ag 0123", {}, size, Vector2f::kOne,
                                                 font->_raster_face, font->_raster_hinting);
                    return font;
                }
                if (atlas_uri.empty() && metrics_uri.empty()) return {};
                Path atlas_path, metrics_path;
                if (!AssetSystem::TryResolveAssetUri(atlas_uri, atlas_path) ||
                    !AssetSystem::TryResolveAssetUri(metrics_uri, metrics_path))
                    throw std::runtime_error("Invalid UI font resource URI");
                auto font = Render::Font::Create(atlas_path, metrics_path);
                if (!font || font->_pages.empty() || font->_char_list.empty() || font->_size == 0 ||
                    font->_tex_width == 0 || font->_tex_height == 0 || !std::isfinite(font->_line_height) ||
                    font->_line_height <= 0.0f || !std::isfinite(font->_msdf_distance_range) || font->_msdf_distance_range <= 0.0f)
                    throw std::runtime_error("Cannot load valid UI font metrics");
                for (auto &page : font->_pages)
                {
                    const auto uri = AssetSystem::GetAssetUri(Path(page._file));
                    page._texture = AssetSystem::Get().GetHandle<Render::Texture2D>(uri).ResolveMutableSnapshot();
                    if (!page._texture)
                    {
                        auto settings = TextureImportSetting::Default();
                        settings._is_srgb = false;
                        settings._generate_mipmap = false;
                        page._texture = AssetSystem::Get().LoadExternalTexture(page._file, settings);
                        if (!page._texture) throw std::runtime_error("Cannot load UI font atlas");
                    }
                }
                return font;
            };
            auto font = load_font(style._ui_font_atlas, style._ui_font_metrics, style._ui_font_ttf);
            auto emphasis_font = load_font(style._ui_emphasis_font_atlas, style._ui_emphasis_font_metrics,
                                           style._ui_emphasis_font_ttf);
            auto monospace_font = load_font(style._ui_monospace_font_atlas, style._ui_monospace_font_metrics,
                                            style._ui_monospace_font_ttf);
            const auto normalized_style = NormalizeThemePath(resolved_style).string();
            const auto normalized_ui = NormalizeThemePath(ui_path).string();
            theme.BumpRevision(g_editor_ui_theme.Revision());
            g_editor_style = std::move(style);
            g_editor_ui_theme = std::move(theme);
            auto &config = EditorApp::GetEditor()->GetEditorConfig();
            config._theme_preset = preset_id;
            config._theme_style_path = normalized_style;
            config._theme_ui_path = normalized_ui;
            EditorApp::GetEditor()->WatchEditorThemeFiles();
            if (auto *manager = UI::UIManager::Get())
                manager->SetFonts(std::move(font), std::move(emphasis_font), std::move(monospace_font));
            ApplyUIThemeChanges();
            return true;
        }
        catch (const std::exception &error)
        {
            LOG_ERROR("Editor theme '{}' rejected: {}", preset_id, error.what());
            return false;
        }
    }

    bool ApplyEditorThemePreset(const String &preset_id)
    {
        if (preset_id != "Dark" && preset_id != "Light") return false;
        const auto root = Path(EditorApp::GetEditorRootPath()) / L"Res/UI";
        return ApplyEditorTheme(preset_id, root / (preset_id == "Light" ? L"EditorStyle_Light.json" : L"EditorStyle.json"),
                                root / (preset_id == "Light" ? L"UITheme_Light.json" : L"UITheme_Dark.json"));
    }

    bool LoadUIThemeFromFile(const Path &path)
    {
        const auto normalized = NormalizeThemePath(path);
        if (normalized == NormalizeThemePath(GetDefaultUIThemePath())) return ApplyEditorThemePreset("Dark");
        if (normalized == NormalizeThemePath(Path(EditorApp::GetEditorRootPath()) / L"Res/UI/UITheme_Light.json"))
            return ApplyEditorThemePreset("Light");
        return ApplyEditorTheme(EditorApp::GetEditor()->GetEditorConfig()._theme_preset, GetActiveEditorStylePath(), path);
    }

    bool LoadEditorStyleFromFile(const Path &path)
    {
        return ApplyEditorTheme(EditorApp::GetEditor()->GetEditorConfig()._theme_preset, path, GetActiveUIThemePath());
    }

    bool ReloadActiveEditorTheme(const Path &changed_path)
    {
        const auto changed = NormalizeThemePath(changed_path);
        if (changed != NormalizeThemePath(GetActiveUIThemePath()) && changed != NormalizeThemePath(GetActiveEditorStylePath())) return false;
        return ApplyEditorTheme(EditorApp::GetEditor()->GetEditorConfig()._theme_preset, GetActiveEditorStylePath(), GetActiveUIThemePath());
    }

    void InitializeEditorTheme()
    {
        g_editor_style = DefaultDark();
        g_editor_ui_theme = UI::UITheme::DefaultDark();
        const auto config = EditorApp::GetEditor()->GetEditorConfig();
        const bool use_preset = config._theme_ui_path.empty();
        const bool loaded = use_preset ? ApplyEditorThemePreset(config._theme_preset) :
            ApplyEditorTheme(config._theme_preset, Path(config._theme_style_path), Path(config._theme_ui_path));
        if (!loaded && !ApplyEditorThemePreset("Dark")) ApplyUIThemeChanges();
    }

    Path GetDefaultUIThemePath()
    {
        return Path(EditorApp::GetEditorRootPath()) / L"Res/UI/UITheme_Dark.json";
    }

    Path GetDefaultEditorStylePath()
    {
        return Path(EditorApp::GetEditorRootPath()) / L"Res/UI/EditorStyle.json";
    }

    bool SaveUIThemeToFile(const Path &path)
    {
        JsonArchive ar;
        UI::UITheme theme_for_file = g_editor_ui_theme;
        for (auto &property : UI::UITheme::StaticType()->GetProperties())
            property.Serialize(&theme_for_file, ar);
        return ar.Save(path);
    }

    bool SaveEditorStyleToFile(const Path &path)
    {
        JsonArchive ar;
        for (auto &property : EditorStyle::StaticType()->GetProperties())
            property.Serialize(&g_editor_style, ar);
        return ar.Save(path);
    }

}
