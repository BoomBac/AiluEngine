#include "Widgets/BuildWindow.h"

#include "EditorApp.h"
#include "Common/EditorPopup.h"
#include "Widgets/StyleThemeEditor.h"
#include "UI/Style/UITheme.h"
#include "UI/UIFramework.h"
#include "UI/Widget.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/Path.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/ThreadPool.h"
#include "Project/ProjectManager.h"
#include "Assets/WidgetAsset.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/ObjectAssetDropdown.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/istreamwrapper.h>
#include <Ext/rapidjson/inc/prettywriter.h>
#include <Ext/rapidjson/inc/stringbuffer.h>

#include <Windows.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <filesystem>
#include <algorithm>
#include <fstream>
#include <stdexcept>

#pragma comment(lib, "Ole32.lib")
#pragma comment(lib, "Shell32.lib")

namespace Ailu::Editor
{
    namespace
    {
        namespace fs = std::filesystem;

        // The shared dialog's backdrop brush can resolve to black in a popup render target. Keep this dialog's
        // native controls and state colors, using the active theme's solid surface instead of that backdrop.
        void ApplyBuildDialogTheme(UI::UIElement *element)
        {
            auto solid = [](UI::UIControlVisual visual)
            {
                visual._background._type = UI::EUIBrushType::kColor;
                return visual;
            };
            if (auto *button = element->As<UI::Button>())
            {
                const auto *style = g_editor_ui_theme.FindButtonStyle("Popup");
                if (style != nullptr)
                {
                    auto &override = button->GetStyleOverride();
                    override.SetNormal(solid(style->_normal));
                    override.SetHovered(solid(style->_hovered));
                    override.SetPressed(solid(style->_pressed));
                    override.SetFocused(solid(style->_focused));
                    override.SetDisabled(solid(style->_disabled));
                }
            }
            else if (auto *border = element->As<UI::Border>())
            {
                if (const auto *style = g_editor_ui_theme.FindBorderStyle("Popup"))
                    border->GetStyleOverride().SetBackground(solid(style->_visual)._background);
            }
            else if (auto *text = element->As<UI::Text>())
                text->GetStyleOverride().SetContentColor(g_editor_ui_theme._colors._text_primary);
            element->InvalidateStyle();
            for (const auto &child: element->GetChildren())
                ApplyBuildDialogTheme(child.get());
        }

        bool IsRunning(EEditorTaskState state)
        {
            return state == EEditorTaskState::kQueued || state == EEditorTaskState::kStarting ||
                   state == EEditorTaskState::kRunning || state == EEditorTaskState::kExitedDraining ||
                   state == EEditorTaskState::kCanceling;
        }

        WString BuildToolPath()
        {
#ifdef AILU_BUILD_ARTIFACT_ROOT
#ifdef _DEBUG
            return (fs::path(ToWChar(AILU_BUILD_ARTIFACT_ROOT)) / L"out/test/bin/x64/debug/AiluBuild.exe").wstring();
#else
            return (fs::path(ToWChar(AILU_BUILD_ARTIFACT_ROOT)) / L"out/test/bin/x64/release/AiluBuild.exe").wstring();
#endif
#else
            return L"AiluBuild.exe";
#endif
        }

        bool ReadProfileNames(const WString &path, Vector<String> &names)
        {
            std::ifstream input(fs::path(path), std::ios::binary);
            if (!input)
                return false;
            rapidjson::Document document;
            rapidjson::IStreamWrapper stream(input);
            document.ParseStream(stream);
            if (!document.IsObject() || !document.HasMember("profiles") || !document["profiles"].IsObject())
                return false;
            for (auto it = document["profiles"].MemberBegin(); it != document["profiles"].MemberEnd(); ++it)
                names.emplace_back(it->name.GetString(), it->name.GetStringLength());
            return true;
        }

        rapidjson::Value *FindProfile(rapidjson::Document &document, const String &profile_name)
        {
            if (!document.IsObject() || !document.HasMember("profiles") || !document["profiles"].IsObject())
                return nullptr;
            auto &profiles = document["profiles"];
            for (auto it = profiles.MemberBegin(); it != profiles.MemberEnd(); ++it)
            {
                if (profile_name == String(it->name.GetString(), it->name.GetStringLength()))
                    return &it->value;
            }
            return nullptr;
        }

        bool ReadProfileAdditionalAssets(const WString &path, const String &profile_name, Vector<String> &assets)
        {
            std::ifstream input(fs::path(path), std::ios::binary);
            if (!input)
                return false;
            rapidjson::Document document;
            rapidjson::IStreamWrapper stream(input);
            document.ParseStream(stream);
            rapidjson::Value *profile = FindProfile(document, profile_name);
            if (profile == nullptr || !profile->IsObject())
                return false;
            assets.clear();
            if (!profile->HasMember("additionalAssets"))
                return true;
            const auto &asset_array = (*profile)["additionalAssets"];
            if (!asset_array.IsArray())
                return false;
            for (const auto &entry : asset_array.GetArray())
            {
                if (!entry.IsString())
                    return false;
                assets.emplace_back(entry.GetString(), entry.GetStringLength());
            }
            return true;
        }

        bool WriteProfileAdditionalAssets(const WString &path, const String &profile_name,
                                          const Vector<String> &assets, String &error)
        {
            std::ifstream input(fs::path(path), std::ios::binary);
            if (!input)
            {
                error = "BuildProfiles.json could not be opened";
                return false;
            }
            rapidjson::Document document;
            rapidjson::IStreamWrapper stream(input);
            document.ParseStream(stream);
            if (document.HasParseError())
            {
                error = "BuildProfiles.json contains invalid JSON";
                return false;
            }
            rapidjson::Value *profile = FindProfile(document, profile_name);
            if (profile == nullptr || !profile->IsObject())
            {
                error = "Selected profile is missing or invalid";
                return false;
            }

            rapidjson::Value asset_array(rapidjson::kArrayType);
            for (const String &asset : assets)
            {
                rapidjson::Value value;
                value.SetString(asset.data(), static_cast<rapidjson::SizeType>(asset.size()), document.GetAllocator());
                asset_array.PushBack(value, document.GetAllocator());
            }
            if (profile->HasMember("additionalAssets"))
                (*profile)["additionalAssets"].Swap(asset_array);
            else
            {
                rapidjson::Value key("additionalAssets", document.GetAllocator());
                profile->AddMember(key, asset_array, document.GetAllocator());
            }

            rapidjson::StringBuffer buffer;
            rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
            document.Accept(writer);
            const fs::path profile_path(path);
            fs::path temporary_path = profile_path;
            temporary_path += L".tmp";
            {
                std::ofstream output(temporary_path, std::ios::binary | std::ios::trunc);
                if (!output)
                {
                    error = "Temporary BuildProfiles.json could not be created";
                    return false;
                }
                output.write(buffer.GetString(), static_cast<std::streamsize>(buffer.GetSize()));
                if (!output)
                {
                    error = "Temporary BuildProfiles.json could not be written";
                    output.close();
                    std::error_code remove_error;
                    fs::remove(temporary_path, remove_error);
                    return false;
                }
            }
            if (!::MoveFileExW(temporary_path.c_str(), profile_path.c_str(),
                               MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                error = std::format("BuildProfiles.json replace failed ({})", ::GetLastError());
                std::error_code remove_error;
                fs::remove(temporary_path, remove_error);
                return false;
            }
            return true;
        }

        void AddButton(UI::HorizontalBox *row, const char *label, UI::Button *&button, f32 width)
        {
            button = row->AddChild<UI::Button>(label);
            button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
                .Size({width, 0.0f});
        }

        WString DefaultOutputDirectory(const Project &project, const String &profile_name)
        {
            return (fs::path(project.BuildDirectory()) / L"Windows-x64" / ToWChar(profile_name)).wstring();
        }

        fs::path PreparePlayerRunCopy(const fs::path &package_path, const fs::path &run_root, const std::atomic_bool &cancel)
        {
            const auto check_cancel = [&cancel]() { if (cancel.load()) throw std::runtime_error("Run copy canceled"); };
            check_cancel();
            const fs::path relative = fs::absolute(run_root).lexically_normal().lexically_relative(fs::absolute(package_path).lexically_normal());
            if (!relative.empty() && *relative.begin() != L"..")
                throw std::runtime_error("Run copy must be outside the published package");
            for (auto parent : {fs::absolute(run_root), fs::absolute(package_path)})
            {
                while (!parent.empty())
                {
                    const DWORD attributes = ::GetFileAttributesW(parent.c_str());
                    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u)
                        throw std::runtime_error("Linked package/run root is unsupported");
                    const auto next = parent.parent_path();
                    if (next == parent) break;
                    parent = next;
                }
            }
            std::ifstream input(package_path / L"player.json", std::ios::binary);
            rapidjson::Document config;
            rapidjson::IStreamWrapper stream(input);
            config.ParseStream(stream);
            if (!config.IsObject() || !config.HasMember("version") || !config["version"].IsInt() || config["version"].GetInt() != 1)
                throw std::runtime_error("Invalid Player launch config");
            const fs::path run_path = run_root / ToWChar(Guid::Generate().ToString());
            fs::create_directories(run_path);
            try
            {
                for (const auto &entry : fs::recursive_directory_iterator(package_path))
                {
                    check_cancel();
                    if ((::GetFileAttributesW(entry.path().c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) != 0u)
                        throw std::runtime_error("Linked package entry is unsupported");
                    const fs::path destination = run_path / entry.path().lexically_relative(package_path);
                    if (entry.is_directory()) fs::create_directories(destination);
                    else fs::copy_file(entry.path(), destination);
                }
                check_cancel();
                const String user_data_root = ToChar((run_path / L"UserData").wstring());
                rapidjson::Value value;
                value.SetString(user_data_root.data(), static_cast<rapidjson::SizeType>(user_data_root.size()), config.GetAllocator());
                if (config.HasMember("userDataRoot")) config["userDataRoot"].Swap(value);
                else config.AddMember("userDataRoot", value, config.GetAllocator());
                rapidjson::StringBuffer buffer;
                rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
                config.Accept(writer);
                const fs::path temporary = run_path / L"player.json.run.tmp";
                std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
                output.write(buffer.GetString(), static_cast<std::streamsize>(buffer.GetSize()));
                output.close();
                if (!output || !::MoveFileExW(temporary.c_str(), (run_path / L"player.json").c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                    throw std::runtime_error("Could not write private Player launch config");
                check_cancel();
                return run_path;
            }
            catch (const std::exception &error)
            {
                std::error_code cleanup_error;
                const fs::path cleanup_path = fs::weakly_canonical(run_path, cleanup_error);
                const fs::path cleanup_root = fs::weakly_canonical(run_root, cleanup_error);
                if (!cleanup_error && cleanup_path.parent_path() == cleanup_root)
                    fs::remove_all(cleanup_path, cleanup_error); // Only this operation's fresh GUID child, verified against the explicit run root.
                else
                    throw std::runtime_error("PARTIAL_RUN_COPY: " + ToChar(run_path.wstring()) + "; unsafe cleanup target");
                if (cleanup_error)
                    throw std::runtime_error("PARTIAL_RUN_COPY: " + ToChar(run_path.wstring()) + "; " + error.what());
                throw;
            }
        }

        String TruncateForBuildWindow(const String &text, size_t max_characters)
        {
            if (text.size() <= max_characters)
                return text;
            if (max_characters <= 3u)
                return text.substr(0u, max_characters);
            return text.substr(0u, max_characters - 3u) + "...";
        }
    }

    BuildWindow::BuildWindow() : DockWindow("Build Profiles", {720.0f, 510.0f})
    {
        BuildUI();
        RefreshProfiles();
    }

    BuildWindow::~BuildWindow()
    {
        _lifetime.reset();
        if (_run_copy_cancel) _run_copy_cancel->store(true);
    }

    void BuildWindow::Update(f32 dt)
    {
        DockWindow::Update(dt);
        PollTask();
        PollRunCopy();
        if (_output_input != nullptr && _output_path_view != nullptr)
            _output_input->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                .Size({std::max(_output_path_view->GetViewportSize().x, _output_input->TextRectSize().x + 8.0f), 24.0f});
        if (_player_input != nullptr && _player_path_view != nullptr)
            _player_input->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                .Size({std::max(_player_path_view->GetViewportSize().x, _player_input->TextRectSize().x + 8.0f), 24.0f});
    }

    void BuildWindow::BuildUI()
    {
        auto *root = _content_root->AddChild<UI::VerticalBox>();
        root->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        auto *profile_row = root->AddChild<UI::HorizontalBox>();
        profile_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 30.0f});
        auto *profile_label = profile_row->AddChild<UI::Text>("Profile");
        profile_label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({80.0f, 0.0f});
        _profile_dropdown = profile_row->AddChild<UI::Dropdown>();
        _profile_dropdown->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _profile_dropdown->_on_selected_changed += [this](i32)
        {
            if (_summary_text != nullptr && _profile_dropdown->GetSelectedIndex() >= 0)
            {
                _summary_text->SetText("Selected profile: " + _profile_dropdown->GetSelectedText(), false);
                if (!_output_path_explicit && ProjectManager::Get().HasOpenedProject())
                {
                    const Project &project = ProjectManager::Get().CurrentProject();
                    _output_input->SetContent(
                        ToChar(DefaultOutputDirectory(project, _profile_dropdown->GetSelectedText())), false);
                }
                RefreshAdditionalAssets();
            }
        };

        auto *additional_assets_row = root->AddChild<UI::HorizontalBox>();
        additional_assets_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 30.0f});
        additional_assets_row->AddChild<UI::Text>("Runtime Widgets")->GetSlotAs<UI::LinearSlot>()
            .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill).Size({120.0f, 0.0f});
        _widget_asset_dropdown = additional_assets_row->AddChild<UI::ObjectAssetDropdown>(WidgetAsset::StaticType());
        _widget_asset_dropdown->SetAllowNone(true);
        _widget_asset_dropdown->SetStyleId("Editor.PropertyDropdown");
        _widget_asset_dropdown->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill)
            .Margin(UI::Padding(2.0f, 1.0f, 4.0f, 1.0f));
        UI::Button *add_widget_asset = nullptr;
        AddButton(additional_assets_row, "Add", add_widget_asset, 60.0f);
        add_widget_asset->OnMouseClick() += [this](UI::UIEvent &event)
        {
            if (_widget_asset_dropdown == nullptr || _profile_dropdown == nullptr ||
                _widget_asset_dropdown->GetSelectedGuid().IsEmpty())
            {
                SetStatus("Select a WidgetAsset to add");
                event._is_handled = true;
                return;
            }
            const String asset_guid = _widget_asset_dropdown->GetSelectedGuid().ToString();
            if (std::find(_additional_assets.begin(), _additional_assets.end(), asset_guid) != _additional_assets.end())
            {
                SetStatus("WidgetAsset is already in additionalAssets");
                event._is_handled = true;
                return;
            }
            _additional_assets.push_back(asset_guid);
            String error;
            if (!SaveAdditionalAssets(error))
            {
                _additional_assets.pop_back();
                SetStatus(error);
            }
            else
            {
                RefreshAdditionalAssets();
                SetStatus("WidgetAsset added to additionalAssets");
            }
            event._is_handled = true;
        };

        auto *additional_assets_scroll = root->AddChild<UI::ScrollView>();
        additional_assets_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill)
            .Margin(UI::Padding(0.0f, 2.0f, 0.0f, 4.0f));
        _additional_assets_list = additional_assets_scroll->AddChild<UI::VerticalBox>();
        _additional_assets_list->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);

        auto *output_row = root->AddChild<UI::HorizontalBox>();
        output_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 30.0f});
        output_row->AddChild<UI::Text>("Output")->GetSlotAs<UI::LinearSlot>()
            .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill).Size({80.0f, 0.0f});
        output_row->GetSlot()->Size({0.0f, 36.0f});
        _output_path_view = output_row->AddChild<UI::ScrollView>();
        _output_path_view->GetStyleOverride().SetContentPadding(UI::Padding(0.0f));
        _output_path_view->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill)
            .Margin(UI::Padding(0.0f, 0.0f, 4.0f, 0.0f));
        _output_input = _output_path_view->AddChild<UI::InputBlock>();
        _output_input->SetCommitLogEnabled(false);
        _output_input->_on_content_changed += [this](const String &) { _output_path_explicit = true; };
        AddButton(output_row, "Browse...", _browse_output_button, 90.0f);
        _browse_output_button->OnMouseClick() += [this](UI::UIEvent &event)
        {
            BrowseOutputDirectory();
            event._is_handled = true;
        };

        _prebuilt_player_checkbox = EditorPopup::AddCheckBoxRow(root, "Use prebuilt Player", false);
        auto *player_row = root->AddChild<UI::HorizontalBox>();
        player_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 30.0f});
        player_row->AddChild<UI::Text>("Player")->GetSlotAs<UI::LinearSlot>()
            .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill).Size({80.0f, 0.0f});
        player_row->GetSlot()->Size({0.0f, 36.0f});
        _player_path_view = player_row->AddChild<UI::ScrollView>();
        _player_path_view->GetStyleOverride().SetContentPadding(UI::Padding(0.0f));
        _player_path_view->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill)
            .Margin(UI::Padding(0.0f, 0.0f, 4.0f, 0.0f));
        _player_input = _player_path_view->AddChild<UI::InputBlock>();
        _player_input->SetCommitLogEnabled(false);
        _player_input->SetInteractiveEnabled(false);
        AddButton(player_row, "Browse...", _browse_player_button, 90.0f);
        _browse_player_button->SetInteractiveEnabled(false);
        _prebuilt_player_checkbox->_on_click += [this](bool checked)
        {
            _player_input->SetInteractiveEnabled(checked);
            _browse_player_button->SetInteractiveEnabled(checked);
        };
        _browse_player_button->OnMouseClick() += [this](UI::UIEvent &event)
        {
            BrowsePlayerExecutable();
            event._is_handled = true;
        };

        _private_run_checkbox = EditorPopup::AddCheckBoxRow(root, "Private run copy (Build && Run)", false);

        _target_text = root->AddChild<UI::Text>("Target: Windows x64 | Configuration: from profile");
        _target_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 28.0f});
        _summary_text = root->AddChild<UI::Text>("Build uses the saved project profile and CLI closure.");
        _summary_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 28.0f});

        auto *button_row = root->AddChild<UI::HorizontalBox>();
        button_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 30.0f});
        AddButton(button_row, "Build", _build_button, 82.0f);
        AddButton(button_row, "Build && Run", _build_run_button, 104.0f);
        AddButton(button_row, "Cancel", _cancel_button, 82.0f);
        AddButton(button_row, "Open Folder", _open_folder_button, 104.0f);
        _build_button->OnMouseClick() += [this](UI::UIEvent &event) { ConfirmSavedBuild(false); event._is_handled = true; };
        _build_run_button->OnMouseClick() += [this](UI::UIEvent &event) { ConfirmSavedBuild(true); event._is_handled = true; };
        _cancel_button->OnMouseClick() += [this](UI::UIEvent &event) { CancelBuild(); event._is_handled = true; };
        _open_folder_button->OnMouseClick() += [this](UI::UIEvent &event)
        {
            OpenPublishedFolder();
            event._is_handled = true;
        };

        _status_text = root->AddChild<UI::Text>("Idle");
        _status_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 28.0f});
    }

    void BuildWindow::RefreshProfiles()
    {
        _profile_names.clear();
        if (!ProjectManager::Get().HasOpenedProject())
        {
            SetStatus("No project is open");
            return;
        }
        const Project &project = ProjectManager::Get().CurrentProject();
        const WString profile_path = (fs::path(project.ConfigDirectory()) / L"BuildProfiles.json").wstring();
        if (!ReadProfileNames(profile_path, _profile_names))
        {
            SetStatus("BuildProfiles.json missing or invalid: " + ToChar(profile_path));
            return;
        }
        if (_profile_names.empty())
        {
            SetStatus("No profiles in BuildProfiles.json: " + ToChar(profile_path));
            return;
        }
        _profile_dropdown->SetItems(_profile_names);
        _profile_dropdown->SetSelectedIndex(0, false);
        _summary_text->SetText("Selected profile: " + _profile_names.front(), false);
        RefreshAdditionalAssets();
        if (!_output_path_explicit)
            _output_input->SetContent(ToChar(DefaultOutputDirectory(project, _profile_names.front())), false);
    }

    void BuildWindow::RefreshAdditionalAssets()
    {
        _additional_assets.clear();
        if (_additional_assets_list != nullptr)
            _additional_assets_list->ClearChildren();
        if (_widget_asset_dropdown != nullptr)
            _widget_asset_dropdown->SetInteractiveEnabled(ProjectManager::Get().HasOpenedProject() &&
                                                           _profile_dropdown != nullptr &&
                                                           _profile_dropdown->GetSelectedIndex() >= 0);
        if (!ProjectManager::Get().HasOpenedProject() || _profile_dropdown == nullptr ||
            _profile_dropdown->GetSelectedIndex() < 0)
            return;

        const Project &project = ProjectManager::Get().CurrentProject();
        const WString profile_path = (fs::path(project.ConfigDirectory()) / L"BuildProfiles.json").wstring();
        const String profile_name = _profile_dropdown->GetSelectedText();
        if (!ReadProfileAdditionalAssets(profile_path, profile_name, _additional_assets))
        {
            SetStatus("Failed to read additionalAssets for profile " + profile_name);
            return;
        }
        if (_additional_assets_list == nullptr)
            return;

        for (u32 index = 0u; index < _additional_assets.size(); ++index)
        {
            const String asset_uri = _additional_assets[index];
            String label = asset_uri;
            const Guid guid(asset_uri);
            if (!guid.IsEmpty())
            {
                const AssetPath &asset_path = ResourceMgr::Get().GuidToAssetPath(guid);
                if (!asset_path.empty())
                    label = asset_uri + "  |  " + asset_path;
            }
            auto *row = _additional_assets_list->AddChild<UI::HorizontalBox>();
            row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                .Size({0.0f, 24.0f});
            auto *asset_label = row->AddChild<UI::Text>(TruncateForBuildWindow(label, 96u));
            asset_label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            UI::Button *remove_button = nullptr;
            AddButton(row, "Remove", remove_button, 68.0f);
            remove_button->OnMouseClick() += [this, index, profile_name](UI::UIEvent &event)
            {
                if (_profile_dropdown == nullptr || _profile_dropdown->GetSelectedText() != profile_name ||
                    index >= _additional_assets.size())
                {
                    event._is_handled = true;
                    return;
                }
                const String removed_asset = _additional_assets[index];
                _additional_assets.erase(_additional_assets.begin() + index);
                String error;
                if (!SaveAdditionalAssets(error))
                {
                    _additional_assets.insert(_additional_assets.begin() + index, removed_asset);
                    SetStatus(error);
                }
                else
                {
                    RefreshAdditionalAssets();
                    SetStatus("WidgetAsset removed from additionalAssets");
                }
                event._is_handled = true;
            };
        }
    }

    bool BuildWindow::SaveAdditionalAssets(String &error)
    {
        if (_build_task_id != 0u)
        {
            auto *editor = EditorApp::GetEditor();
            auto *task_service = editor == nullptr ? nullptr : editor->GetTaskService();
            if (task_service != nullptr && IsRunning(task_service->GetStatus(_build_task_id)._state))
            {
                error = "Runtime assets cannot change while a build is running";
                return false;
            }
        }
        if (!ProjectManager::Get().HasOpenedProject() || _profile_dropdown == nullptr ||
            _profile_dropdown->GetSelectedIndex() < 0)
        {
            error = "No build profile is selected";
            return false;
        }
        const Project &project = ProjectManager::Get().CurrentProject();
        const WString profile_path = (fs::path(project.ConfigDirectory()) / L"BuildProfiles.json").wstring();
        return WriteProfileAdditionalAssets(profile_path, _profile_dropdown->GetSelectedText(), _additional_assets, error);
    }

    void BuildWindow::BrowseOutputDirectory()
    {
        if (!ProjectManager::Get().HasOpenedProject())
        {
            SetStatus("No project is open");
            return;
        }
        const WString current_path = _output_input == nullptr ? WString{} : ToWChar(_output_input->GetContent());
        const Project &project = ProjectManager::Get().CurrentProject();
        const WString initial_path = current_path.empty() ? project.BuildDirectory() : current_path;
        Microsoft::WRL::ComPtr<IFileDialog> dialog;
        HRESULT result = ::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                             IID_PPV_ARGS(&dialog));
        if (FAILED(result))
        {
            SetStatus("Failed to create output directory picker");
            return;
        }

        DWORD options = 0u;
        if (FAILED(dialog->GetOptions(&options)) || FAILED(dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM)) ||
            FAILED(dialog->SetTitle(L"Select build output directory")))
        {
            SetStatus("Failed to configure output directory picker");
            return;
        }

        Microsoft::WRL::ComPtr<IShellItem> initial_folder;
        if (SUCCEEDED(::SHCreateItemFromParsingName(initial_path.c_str(), nullptr, IID_PPV_ARGS(&initial_folder))))
            dialog->SetFolder(initial_folder.Get());

        const HWND owner_window = static_cast<HWND>(Application::Get().GetWindow().GetNativeWindowPtr());
        result = dialog->Show(owner_window);
        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
            return;
        if (FAILED(result))
        {
            SetStatus("Failed to open output directory picker");
            return;
        }

        Microsoft::WRL::ComPtr<IShellItem> selected;
        PWSTR selected_path = nullptr;
        if (FAILED(dialog->GetResult(&selected)) ||
            FAILED(selected->GetDisplayName(SIGDN_FILESYSPATH, &selected_path)))
        {
            if (selected_path != nullptr)
                ::CoTaskMemFree(selected_path);
            SetStatus("Failed to read selected output directory");
            return;
        }
        if (_output_input != nullptr)
            _output_input->SetContent(ToChar(WString(selected_path)));
        ::CoTaskMemFree(selected_path);
    }

    void BuildWindow::BrowsePlayerExecutable()
    {
        Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
        if (FAILED(::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        {
            SetStatus("Failed to create Player picker");
            return;
        }
        const COMDLG_FILTERSPEC filters[] = {{L"Player executable", L"*.exe"}};
        dialog->SetFileTypes(1u, filters);
        dialog->SetTitle(L"Select prebuilt x64 Player.exe");
        DWORD options = 0u;
        if (FAILED(dialog->GetOptions(&options)) || FAILED(dialog->SetOptions(options | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM)))
        {
            SetStatus("Failed to configure Player picker");
            return;
        }
        const HWND owner_window = static_cast<HWND>(Application::Get().GetWindow().GetNativeWindowPtr());
        const HRESULT result = dialog->Show(owner_window);
        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
            return;
        Microsoft::WRL::ComPtr<IShellItem> selected_item;
        PWSTR selected_path = nullptr;
        if (FAILED(result) || FAILED(dialog->GetResult(&selected_item)) ||
            FAILED(selected_item->GetDisplayName(SIGDN_FILESYSPATH, &selected_path)))
        {
            SetStatus("Failed to select Player executable");
            return;
        }
        _player_input->SetContent(ToChar(WString(selected_path)));
        ::CoTaskMemFree(selected_path);
    }

    void BuildWindow::ConfirmSavedBuild(bool run_after_build)
    {
        const std::weak_ptr<int> lifetime = _lifetime;
        const Vector2f popup_pos = Input::GetMousePos(Application::Get().GetWindowPtr());
        EditorPopup::ShowDialogAt(popup_pos, "BuildSavedSnapshot", "Build saved version", {440.0f, 148.0f},
            [](UI::VerticalBox *content, UI::Text *)
            {
                content->AddChild<UI::Text>("Build reads saved files from disk.");
                content->AddChild<UI::Text>("Unsaved scene and asset changes are excluded.");
                content->AddChild<UI::Text>("No files will be saved or discarded automatically.");
            },
            {{"Build saved version", [this, lifetime, run_after_build]() -> std::optional<String>
                {
                    if (!lifetime.expired())
                        StartBuild(run_after_build);
                    return {};
                }},
             {"Cancel", []() -> std::optional<String> { return {}; }}},
            []()
            {
                if (auto *popup = UI::UIManager::Get()->GetPopupWidget())
                    ApplyBuildDialogTheme(popup->Root());
            });
    }

    void BuildWindow::StartBuild(bool run_after_build)
    {
        if (_run_copy_future.valid()) { SetStatus("A private run copy is still being prepared"); return; }
        auto *editor = EditorApp::GetEditor();
        auto *task_service = editor == nullptr ? nullptr : editor->GetTaskService();
        if (task_service == nullptr)
        {
            SetStatus("Editor task service is unavailable");
            return;
        }
        if (_build_task_id != 0u && IsRunning(task_service->GetStatus(_build_task_id)._state))
        {
            SetStatus("A build is already running");
            return;
        }
        if (!ProjectManager::Get().HasOpenedProject())
        {
            SetStatus("No project is open");
            return;
        }
        if (_profile_dropdown == nullptr || _profile_names.empty())
        {
            SetStatus("No build profile is available");
            return;
        }
        const String profile_name = _profile_dropdown->GetSelectedText();
        if (profile_name.empty() || profile_name == "null")
        {
            SetStatus("Select a build profile first");
            return;
        }
        const Project &project = ProjectManager::Get().CurrentProject();
        EditorTaskRequest request;
        request._mode = EEditorTaskLaunchMode::kDirect;
        request._executable = BuildToolPath();
        request._working_directory = project.RootDirectory();
        request._label = run_after_build ? "Build and Run" : "Build";
        request._arguments = {L"build", L"--project", project.ProjectFilePath(), L"--profile", ToWChar(profile_name),
                              L"--events=jsonl"};
        if (_output_input != nullptr && !_output_input->GetContent().empty())
        {
            request._arguments.push_back(L"--output");
            request._arguments.push_back(ToWChar(_output_input->GetContent()));
        }
        if (_prebuilt_player_checkbox != nullptr && _prebuilt_player_checkbox->IsChecked())
        {
            const String player = _player_input == nullptr ? String{} : _player_input->GetContent();
            if (player.empty() || !fs::is_regular_file(fs::path(ToWChar(player))))
            {
                SetStatus("Select an existing prebuilt x64 Player.exe");
                return;
            }
            request._arguments.insert(request._arguments.end(), {L"--no-build-player", L"--player", ToWChar(player)});
        }
        String error;
        _build_task_id = task_service->StartTask(request, error);
        if (_build_task_id == 0u)
        {
            SetStatus(error.empty() ? "Failed to start AiluBuild" : error);
            return;
        }
        _last_transcript_line_id = 0u;
        _last_task_revision = 0u;
        _report_path.clear();
        _last_diagnostic.clear();
        _package_path.clear();
        _published_player_path.clear();
        _run_after_build = run_after_build;
        _task_finalized = false;
        _progress = EditorApp::GetEditor()->GetProgressService().BeginTask(request._label, 0u, true);
        LOG_INFO("AiluBuild started: snapshot=saved-files-on-disk profile={} output={}", profile_name,
                 _output_input == nullptr ? String{} : _output_input->GetContent());
        SetStatus("Build started");
    }

    void BuildWindow::CancelBuild()
    {
        if (_run_copy_future.valid() && _run_copy_cancel) { _run_copy_cancel->store(true); SetStatus("Run copy cancel requested"); return; }
        auto *task_service = EditorApp::GetEditor()->GetTaskService();
        if (task_service == nullptr || _build_task_id == 0u)
            return;
        const EditorTaskStatus status = task_service->GetStatus(_build_task_id);
        if (IsRunning(status._state))
        {
            task_service->CancelTask(_build_task_id);
            _progress.SetMessage("cancel requested");
            SetStatus("cancel requested");
        }
    }

    void BuildWindow::PollTask()
    {
        if (_build_task_id == 0u)
            return;
        auto *task_service = EditorApp::GetEditor()->GetTaskService();
        if (task_service == nullptr)
            return;
        const EditorTaskStatus status = task_service->GetStatus(_build_task_id);
        if (status._revision != _last_task_revision)
        {
            _last_task_revision = status._revision;
            ConsumeEvents();
        }
        if (_progress.IsCancellationRequested() && IsRunning(status._state))
            task_service->CancelTask(_build_task_id);
        if (!_task_finalized && !IsRunning(status._state))
        {
            _task_finalized = true;
            if (status._state == EEditorTaskState::kSucceeded)
            {
                _progress.Complete();
                LOG_INFO("AiluBuild finished: succeeded");
                if (ResolvePublishedPackage())
                {
                    LOG_INFO("AiluBuild output executable: {}", ToChar(_published_player_path));
                }
                else
                {
                    LOG_ERROR("AiluBuild succeeded but the output executable could not be resolved");
                }
                SetStatus("Build succeeded");
                if (_run_after_build && !_published_player_path.empty())
                    LaunchPublishedPlayer();
            }
            else if (status._state == EEditorTaskState::kCanceled)
            {
                _progress.Cancel();
                LOG_INFO("AiluBuild finished: canceled");
                SetStatus("Build canceled");
            }
            else
            {
                const String error = !_last_diagnostic.empty()
                    ? _last_diagnostic
                    : (status._error.empty() ? "AiluBuild failed" : status._error);
                if (_last_diagnostic.empty())
                    LOG_ERROR("Build failed: {}", error);
                LOG_ERROR("AiluBuild finished: failed{}", status._has_exit_code
                    ? " (exit code " + std::to_string(status._exit_code) + ")" : String{});
                _progress.Fail("Build failed");
                SetStatus("Build failed");
            }
        }
    }

    void BuildWindow::ConsumeEvents()
    {
        const auto *task_service = EditorApp::GetEditor()->GetTaskService();
        const TerminalTranscript *transcript = task_service == nullptr ? nullptr : task_service->GetTranscript(_build_task_id);
        if (transcript == nullptr)
            return;
        for (const auto &line : transcript->Lines())
        {
            if (line._id <= _last_transcript_line_id)
                continue;
            _last_transcript_line_id = line._id;
            constexpr StringView kPrefix = "AILUBUILD_EVENT:";
            if (!line._text.starts_with(kPrefix))
            {
                if (!line._text.empty())
                    LOG_INFO("AiluBuild: {}", line._text);
                continue;
            }
            rapidjson::Document document;
            document.Parse(line._text.c_str() + kPrefix.size());
            if (!document.IsObject() || !document.HasMember("kind") || !document["kind"].IsString())
                continue;
            const String kind(document["kind"].GetString(), document["kind"].GetStringLength());
            if (document.HasMember("report") && document["report"].IsString())
                _report_path.assign(document["report"].GetString(), document["report"].GetStringLength());
            if (kind == "finished")
            {
                const bool success = document.HasMember("success") && document["success"].IsBool() &&
                                     document["success"].GetBool();
                const i32 exit_code = document.HasMember("exitCode") && document["exitCode"].IsInt()
                    ? document["exitCode"].GetInt() : -1;
                LOG_INFO("AiluBuild finished event: success={} exit_code={}", success, exit_code);
            }
            if (kind == "diagnostic")
            {
                _last_diagnostic = document.HasMember("code") && document["code"].IsString()
                    ? String(document["code"].GetString(), document["code"].GetStringLength()) + ": "
                    : String{};
                if (document.HasMember("message") && document["message"].IsString())
                    _last_diagnostic += String(document["message"].GetString(), document["message"].GetStringLength());
                if (document.HasMember("source") && document["source"].IsString() &&
                    document["source"].GetStringLength() > 0u)
                    _last_diagnostic += " [" +
                        String(document["source"].GetString(), document["source"].GetStringLength()) + "]";
                LOG_ERROR("Build failed: {}", _last_diagnostic);
            }
            if (kind == "progress")
            {
                const u64 completed = document.HasMember("completed") && document["completed"].IsUint64()
                    ? document["completed"].GetUint64() : 0u;
                const u64 total = document.HasMember("total") && document["total"].IsUint64()
                    ? document["total"].GetUint64() : 0u;
                if (total != 0u)
                    _progress.SetTotal(total);
                _progress.SetCompleted(completed);
                if (document.HasMember("stage") && document["stage"].IsString())
                {
                    const String stage(document["stage"].GetString(), document["stage"].GetStringLength());
                    _progress.SetMessage(stage);
                    const String message = document.HasMember("message") && document["message"].IsString()
                        ? String(document["message"].GetString(), document["message"].GetStringLength()) : String{};
                    LOG_INFO("AiluBuild progress: stage={} completed={}/{} message={}", stage, completed, total, message);
                }
            }
        }
    }

    bool BuildWindow::ResolvePublishedPackage()
    {
        if (_report_path.empty())
        {
            LOG_ERROR("AiluBuild succeeded but the build report path is missing");
            return false;
        }
        std::ifstream input(fs::path(ToWChar(_report_path)), std::ios::binary);
        rapidjson::Document report;
        rapidjson::IStreamWrapper stream(input);
        report.ParseStream(stream);
        if (!report.IsObject() || !report.HasMember("package") || !report["package"].IsString())
        {
            LOG_ERROR("AiluBuild report does not contain a valid package path: {}", _report_path);
            return false;
        }
        _package_path = ToWChar(String(report["package"].GetString(), report["package"].GetStringLength()));
        std::error_code error;
        _published_player_path.clear();
        for (const auto &entry : fs::directory_iterator(fs::path(_package_path), error))
        {
            if (entry.path().extension() == L".exe")
            {
                _published_player_path = entry.path().wstring();
                break;
            }
        }
        if (_published_player_path.empty() || error)
        {
            LOG_ERROR(L"AiluBuild package does not contain an executable: {}", _package_path);
            return false;
        }
        return true;
    }

    void BuildWindow::LaunchPublishedPlayer()
    {
        if (_published_player_path.empty() && !ResolvePublishedPackage())
        {
            SetStatus("Build succeeded");
            return;
        }
        if (_private_run_checkbox != nullptr && _private_run_checkbox->IsChecked())
        {
            const fs::path package(_package_path);
            const fs::path run_root = fs::path(ProjectManager::Get().CurrentProject().SavedDirectory()) / L"BuildRuns";
            _run_copy_cancel = MakeRef<std::atomic_bool>(false);
            const auto cancel = _run_copy_cancel;
            _run_copy_player_name = fs::path(_published_player_path).filename().wstring();
            _run_copy_future = Core::ThreadPool::Get().Enqueue("Prepare Player run copy", [package, run_root, cancel]()
            {
                return PreparePlayerRunCopy(package, run_root, *cancel).wstring();
            });
            SetStatus("Preparing private Player run copy");
            return;
        }
        LaunchPlayerAt(_published_player_path, _package_path);
    }

    void BuildWindow::PollRunCopy()
    {
        if (!_run_copy_future.valid() || _run_copy_future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        try
        {
            const fs::path run(_run_copy_future.get());
            if (_run_copy_cancel && _run_copy_cancel->load())
            {
                LOG_INFO(L"Completed run copy retained without launching after cancellation: {}", run.wstring());
                SetStatus("Private Player run canceled");
                _run_copy_cancel.reset();
                return;
            }
            const WString executable = (run / _run_copy_player_name).wstring();
            LOG_INFO(L"Player run copy: executable={} cwd={} userDataRoot={}", executable, run.wstring(), (run / L"UserData").wstring());
            LaunchPlayerAt(executable, run.wstring());
        }
        catch (const std::exception &error)
        {
            LOG_ERROR("Private Player run copy did not launch: {}", error.what());
            SetStatus(_run_copy_cancel && _run_copy_cancel->load() ? "Private Player run canceled" : "Private Player run copy failed");
        }
        _run_copy_cancel.reset();
    }

    void BuildWindow::LaunchPlayerAt(const WString &executable, const WString &working_directory)
    {
        EditorTaskRequest request;
        request._mode = EEditorTaskLaunchMode::kDirect;
        request._executable = executable;
        request._working_directory = working_directory;
        request._label = "Build Player Run";
        String start_error;
        const u64 run_task_id = EditorApp::GetEditor()->GetTaskService()->StartTask(request, start_error);
        SetStatus(run_task_id == 0u ? (start_error.empty() ? "Failed to launch Player" : start_error) : "Player launched");
    }

    void BuildWindow::OpenPublishedFolder()
    {
        if (_package_path.empty() && !ResolvePublishedPackage())
        {
            SetStatus("No published package is available");
            return;
        }
        EditorTaskRequest request;
        request._mode = EEditorTaskLaunchMode::kDirect;
        request._executable = L"explorer.exe";
        request._arguments = {_package_path};
        request._working_directory = _package_path;
        request._label = "Open Build Folder";
        String error;
        EditorApp::GetEditor()->GetTaskService()->StartTask(request, error);
        if (!error.empty())
            SetStatus(error);
    }

    void BuildWindow::SetStatus(const String &status)
    {
        if (_status_text != nullptr)
            _status_text->SetText(TruncateForBuildWindow(status, 112u), false);
    }
}
