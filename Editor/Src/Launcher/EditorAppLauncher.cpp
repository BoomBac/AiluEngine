#include "Framework/Common/Log.h"
#include <thread>
#include <chrono>
#include <optional>
#include "Framework/Common/StringConversion.h"
#include "Common/EditorTheme.h"
#include <algorithm>
#include <exception>
#include <format>
#include "EditorApp.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/KeyCode.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/Path.h"
#include "UI/Container.h"
#include "UI/UIFramework.h"
#include "UI/Style/UITheme.h"
#include "UI/Widget.h"
#include "UI/Basic.h"
#include <shobjidl.h>
#include <wrl/client.h>

using namespace Ailu;

namespace Ailu
{
    using namespace Render;
    namespace Editor
    {
        namespace fs = std::filesystem;
        class LauncherRecentList final : public UI::ScrollView
        {
        public:
            Vector2f ScrollOffset() const { return _current_offset; }
            Vector2f TargetOffset() const { return _target_offset; }
            void EnsureElementVisible(UI::UIElement *element)
            {
                if (element == nullptr || element->IsLayoutCollapsed())
                    return;
                const Vector4f item_rect = element->GetArrangeRect();
                const f32 item_top = TransformCoord(_inv_matrix, Vector3f{item_rect.x, item_rect.y, 0.0f}).y;
                const f32 item_bottom = TransformCoord(_inv_matrix, Vector3f{item_rect.x, item_rect.y + item_rect.w, 0.0f}).y;
                const f32 viewport_height = GetScrollViewportSize().y;
                if (viewport_height <= 0.0f)
                    return;
                const f32 top = item_top - _current_offset.y + _target_offset.y;
                const f32 bottom = item_bottom - _current_offset.y + _target_offset.y;
                f32 offset = _target_offset.y;
                if (top < _content_rect.y)
                    offset += _content_rect.y - top;
                else if (bottom > _content_rect.y + viewport_height)
                    offset -= bottom - (_content_rect.y + viewport_height);
                offset = std::clamp(offset, _max_offset.y, 0.0f);
                if (!NearbyEqual(offset, _target_offset.y))
                {
                    _target_offset.y = offset;
                    InvalidateLayout();
                    InvalidatePaint();
                }
            }
        };


            static void CollectFocusableElements(UI::UIElement *element, Vector<UI::UIElement *> &out_elements)
            {
                if (element == nullptr || !element->IsVisible())
                    return;
                if (element->CanReceiveFocus() && element->IsInteractiveEnabled())
                    out_elements.push_back(element);
                for (const auto &child : element->GetChildren())
                    CollectFocusableElements(child.get(), out_elements);
            }


            static void SetLinearSlot(UI::UIElement *element, UI::ESizePolicy horizontal, UI::ESizePolicy vertical,
                               Vector2f size = Vector2f::kZero)
            {
                if (element == nullptr)
                    return;
                if (auto *slot = dynamic_cast<UI::LinearSlot *>(element->GetSlot().get()))
                {
                    slot->SizePolicy(horizontal, vertical);
                    if (vertical == UI::ESizePolicy::kAuto && horizontal == UI::ESizePolicy::kFill)
                        slot->CrossAlignment(UI::EAlignment::kLeft);
                    if (size != Vector2f::kZero)
                        slot->Size(size);
                }
            }


            static bool SendLauncherMouseWheel(bool scroll_down = true)
            {
                INPUT input{};
                input.type = INPUT_MOUSE;
                input.mi.mouseData = static_cast<DWORD>(scroll_down ? -WHEEL_DELTA : WHEEL_DELTA);
                input.mi.dwFlags = MOUSEEVENTF_WHEEL;
                return SendInput(1u, &input, sizeof(INPUT)) == 1u;
            }


            static bool SendLauncherRoutedClick(UI::Widget *widget, UI::UIElement *element)
            {
                if (widget == nullptr || element == nullptr || !element->IsVisible())
                    return false;
                const Vector4f rect = element->GetArrangeRect();
                UI::UIEvent event{};
                event._mouse_position = {rect.x + rect.z * 0.5f, rect.y + rect.w * 0.5f};
                event._key_code = VK_LBUTTON;
                event._type = UI::UIEvent::EType::kMouseDown;
                widget->OnEvent(event);
                event = {};
                event._mouse_position = {rect.x + rect.z * 0.5f, rect.y + rect.w * 0.5f};
                event._key_code = VK_LBUTTON;
                event._type = UI::UIEvent::EType::kMouseUp;
                widget->OnEvent(event);
                return true;
            }


        void EditorApp::RefreshLauncherRecentProjects()
        {
            if (_launcher_recent_store == nullptr || _launcher_recent_content == nullptr)
                return;
            String warning;
            if (!_launcher_recent_store->Load(_launcher_recent_entries, warning))
                warning = "Recent projects could not be loaded.";
            _launcher_recent_item_buttons.clear();
            _launcher_recent_remove_buttons.clear();
            _launcher_recent_item_paths.clear();
            _launcher_selected_recent_index = -1;
            _launcher_recent_content->ClearChildren();
            if (_launcher_recent_entries.empty())
                _launcher_recent_content->AddChild<UI::Text>("No recent projects yet.");
            for (const auto &entry : _launcher_recent_entries)
            {
                const i32 row_index = static_cast<i32>(_launcher_recent_item_buttons.size());
                auto *row = _launcher_recent_content->AddChild<UI::HorizontalBox>();
                SetLinearSlot(row, UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed, {900.0f, 34.0f});
                String label = entry._display_name.empty() ? ToChar(PathUtils::GetFileName(entry._project_file)) : entry._display_name;
                std::error_code error;
                if (!std::filesystem::exists(entry._project_file, error) || error)
                    label += "  (missing)";
                auto *open = row->AddChild<UI::Button>(label);
                SetLinearSlot(open, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {230.0f, 34.0f});
                String project_path = ToChar(entry._project_file);
                if (project_path.size() > 36u)
                    project_path = project_path.substr(0u, 10u) + "..." + project_path.substr(project_path.size() - 23u);
                auto *path_label = row->AddChild<UI::Text>(project_path);
                SetLinearSlot(path_label, UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed, {0.0f, 34.0f});
                const WString project_file = entry._project_file;
                _launcher_recent_item_buttons.push_back(open);
                _launcher_recent_item_paths.push_back(project_file);
                open->OnMouseClick() += [this, row_index](UI::UIEvent &event)
                {
                    if (event._key_code == VK_RETURN)
                        OpenLauncherRecentItem(row_index);
                    else
                        SelectLauncherRecentItem(row_index, false);
                    event._is_handled = true;
                };
                open->OnMouseDoubleClick() += [this, row_index](UI::UIEvent &event)
                {
                    OpenLauncherRecentItem(row_index);
                    event._is_handled = true;
                };
                auto *remove = row->AddChild<UI::Button>("Remove");
                SetLinearSlot(remove, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {88.0f, 34.0f});
                _launcher_recent_remove_buttons.push_back(remove);
                remove->OnMouseClick() += [this, project_file, row_index](UI::UIEvent &event)
                {
                    const bool focus_was_remove = UI::UIManager::Get() != nullptr &&
                        UI::UIManager::Get()->GetFocusedElement() == _launcher_recent_remove_buttons[static_cast<size_t>(row_index)];
                    String error;
                    if (!_launcher_recent_store->Remove(project_file, error) && _launcher_status != nullptr)
                        _launcher_status->SetText(error);
                    RefreshLauncherRecentProjects();
                    if (focus_was_remove && UI::UIManager::Get() != nullptr)
                    {
                        if (!_launcher_recent_item_buttons.empty())
                        {
                            const i32 next_row = std::min(row_index,
                                static_cast<i32>(_launcher_recent_item_buttons.size()) - 1);
                            SelectLauncherRecentItem(next_row, true);
                        }
                        else if (_launcher_input != nullptr)
                        {
                            UI::UIManager::Get()->SetFocus(_launcher_input);
                        }
                    }
                    event._is_handled = true;
                };
            }
            if (!warning.empty() && _launcher_status != nullptr)
                _launcher_status->SetText(warning);
        }


        void EditorApp::SelectLauncherRecentItem(i32 index, bool focus_item)
        {
            if (index < 0 || index >= static_cast<i32>(_launcher_recent_item_buttons.size()))
            {
                _launcher_selected_recent_index = -1;
                for (UI::Button *button : _launcher_recent_item_buttons)
                {
                    if (button != nullptr)
                    {
                        button->GetStyleOverride().ClearOverride(UI::EUIButtonStyleOverride::kNormal);
                        button->InvalidateStyle();
                    }
                }
                return;
            }
            _launcher_selected_recent_index = index;
            const auto *ui_theme = UI::UIManager::Get() != nullptr ? UI::UIManager::Get()->GetTheme() : nullptr;
            for (i32 i = 0; i < static_cast<i32>(_launcher_recent_item_buttons.size()); ++i)
            {
                UI::Button *button = _launcher_recent_item_buttons[static_cast<size_t>(i)];
                if (button == nullptr)
                    continue;
                if (i == index && ui_theme != nullptr)
                {
                    UI::UIControlVisual selected_visual = ui_theme->_button_style._normal;
                    selected_visual._background._type = UI::EUIBrushType::kColor;
                    selected_visual._background._tint = ui_theme->_colors._surface_hovered;
                    selected_visual._border_color = ui_theme->_colors._accent;
                    selected_visual._border_width = Vector4f(1.0f);
                    selected_visual._content_color = ui_theme->_colors._text_primary;
                    button->GetStyleOverride().SetNormal(selected_visual);
                }
                else
                {
                    button->GetStyleOverride().ClearOverride(UI::EUIButtonStyleOverride::kNormal);
                }
                button->InvalidateStyle();
            }
            const WString &project_file = _launcher_recent_item_paths[static_cast<size_t>(index)];
            if (_launcher_input != nullptr)
                _launcher_input->SetContent(ToChar(project_file));
            if (_launcher_status != nullptr)
            {
                std::error_code error;
                if (!std::filesystem::exists(project_file, error) || error)
                    _launcher_status->SetText("Selected recent project is missing on disk (file_missing).");
                else
                {
                    const String &name = _launcher_recent_entries[static_cast<size_t>(index)]._display_name;
                    _launcher_status->SetText(std::format("Selected {}. Double-click, press Enter, or click Open Project.",
                                                          name.empty() ? ToChar(PathUtils::GetFileName(project_file)) : name));
                }
            }
            UI::Button *selected_button = _launcher_recent_item_buttons[static_cast<size_t>(index)];
            if (focus_item && selected_button != nullptr && UI::UIManager::Get() != nullptr)
            {
                UI::UIManager::Get()->SetFocusVisible(true);
                UI::UIManager::Get()->SetFocus(selected_button);
            }
            if (_launcher_recent_list != nullptr && selected_button != nullptr)
                _launcher_recent_list->EnsureElementVisible(selected_button);
        }


        void EditorApp::OpenLauncherRecentItem(i32 index)
        {
            if (index < 0 || index >= static_cast<i32>(_launcher_recent_item_paths.size()))
                return;
            SelectLauncherRecentItem(index, false);
            const WString project_file = _launcher_recent_item_paths[static_cast<size_t>(index)];
            std::error_code error;
            if (!std::filesystem::exists(project_file, error) || error)
            {
                if (_launcher_status != nullptr)
                    _launcher_status->SetText("Preflight failed: The project file does not exist. (file_missing)");
                return;
            }
            HandleLauncherOpen(project_file);
        }


        Vector2f EditorApp::LauncherRecentScrollOffset() const
        {
            return _launcher_recent_list != nullptr ? _launcher_recent_list->ScrollOffset() : Vector2f::kZero;
        }


        Vector2f EditorApp::LauncherRecentTargetOffset() const
        {
            return _launcher_recent_list != nullptr ? _launcher_recent_list->TargetOffset() : Vector2f::kZero;
        }


        void EditorApp::BrowseLauncherProjects()
        {
            Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
            HRESULT result = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                               IID_PPV_ARGS(&dialog));
            if (FAILED(result))
            {
                if (_launcher_status != nullptr)
                    _launcher_status->SetText("Failed to open the project file picker.");
                return;
            }
            const COMDLG_FILTERSPEC filters[] = {{L"Ailu Project", L"*.ailuproject"}, {L"All Files", L"*.*"}};
            dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
            dialog->SetTitle(L"Select an Ailu project");
            const HWND owner = GetWindowPtr() != nullptr ? static_cast<HWND>(GetWindow().GetNativeWindowPtr()) : nullptr;
            result = dialog->Show(owner);
            if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
                return;
            if (FAILED(result))
            {
                if (_launcher_status != nullptr)
                    _launcher_status->SetText("The project file picker failed.");
                return;
            }
            Microsoft::WRL::ComPtr<IShellItem> item;
            PWSTR selected_path = nullptr;
            if (FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &selected_path)))
            {
                if (_launcher_status != nullptr)
                    _launcher_status->SetText("The selected project path could not be read.");
                return;
            }
            const WString project_file(selected_path);
            CoTaskMemFree(selected_path);
            if (_launcher_input != nullptr)
                _launcher_input->SetContent(ToChar(project_file));
            HandleLauncherOpen(project_file);
        }


        void EditorApp::ShowLauncherCreatePage(bool show)
        {
            if (_launcher_browser_page == nullptr || _launcher_create_page == nullptr)
                return;
            _launcher_browser_page->SetVisibility(show ? UI::EVisibility::kCollapsed : UI::EVisibility::kVisible);
            _launcher_create_page->SetVisibility(show ? UI::EVisibility::kVisible : UI::EVisibility::kCollapsed);
            if (auto *manager = UI::UIManager::Get())
            {
                UI::UIElement *next_focus = show
                    ? static_cast<UI::UIElement *>(_launcher_project_name_input)
                    : static_cast<UI::UIElement *>(_launcher_input);
                if (next_focus != nullptr)
                    manager->SetFocus(next_focus);
            }
            if (show && _launcher_create_status != nullptr)
            {
                String error;
                if (!LoadProjectTemplates(_launcher_template_root, _launcher_templates, error))
                {
                    _launcher_create_status->SetText(error);
                    _launcher_create_action->SetInteractiveEnabled(false);
                }
                else if (_launcher_template_picker != nullptr)
                {
                    Vector<String> names;
                    i32 selected_index = 0;
                    for (size_t index = 0; index < _launcher_templates.size(); ++index)
                    {
                        const auto &entry = _launcher_templates[index];
                        names.push_back(entry._name + (entry._is_available ? "" : " (unavailable)"));
                        if (entry._id == _launcher_template_id)
                            selected_index = static_cast<i32>(index);
                    }
                    _launcher_template_picker->SetItems(names);
                    _launcher_template_picker->SetSelectedIndex(-1, false);
                    _launcher_template_picker->SetSelectedIndex(selected_index);
                }
            }
        }


        void EditorApp::UpdateLauncherProjectPathPreview()
        {
            if (_launcher_project_path_preview == nullptr || _launcher_project_parent_input == nullptr ||
                _launcher_project_name_input == nullptr)
                return;
            const WString parent = ToWChar(_launcher_project_parent_input->GetContent());
            const String name = _launcher_project_name_input->GetContent();
            if (parent.empty() || name.empty())
            {
                _launcher_project_path_preview->SetText("Project path: enter a name and parent directory.");
                return;
            }
            const WString path = (fs::path(parent) / fs::path(ToWChar(name))).wstring();
            _launcher_project_path_preview->SetText("Project path: " + ToChar(path));
        }


        void EditorApp::BrowseLauncherProjectParent()
        {
            if (_launcher_project_parent_input == nullptr)
                return;
            const WString current_path = ToWChar(_launcher_project_parent_input->GetContent());
            Microsoft::WRL::ComPtr<IFileDialog> dialog;
            HRESULT result = ::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                                 IID_PPV_ARGS(&dialog));
            if (FAILED(result))
            {
                if (_launcher_create_status != nullptr)
                    _launcher_create_status->SetText("Failed to create the parent directory picker.");
                return;
            }
            DWORD options = 0u;
            if (FAILED(dialog->GetOptions(&options)) ||
                FAILED(dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM)) ||
                FAILED(dialog->SetTitle(L"Choose the parent directory for the new project")))
            {
                if (_launcher_create_status != nullptr)
                    _launcher_create_status->SetText("Failed to configure the parent directory picker.");
                return;
            }
            Microsoft::WRL::ComPtr<IShellItem> initial_folder;
            if (!current_path.empty() && SUCCEEDED(::SHCreateItemFromParsingName(current_path.c_str(), nullptr,
                                                                                   IID_PPV_ARGS(&initial_folder))))
                dialog->SetFolder(initial_folder.Get());
            const HWND owner_window = GetWindowPtr() == nullptr ? nullptr :
                static_cast<HWND>(GetWindow().GetNativeWindowPtr());
            result = dialog->Show(owner_window);
            if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
                return;
            if (FAILED(result))
            {
                if (_launcher_create_status != nullptr)
                    _launcher_create_status->SetText("The parent directory picker failed.");
                return;
            }
            Microsoft::WRL::ComPtr<IShellItem> selected;
            PWSTR selected_path = nullptr;
            if (FAILED(dialog->GetResult(&selected)) || FAILED(selected->GetDisplayName(SIGDN_FILESYSPATH, &selected_path)))
            {
                if (selected_path != nullptr)
                    ::CoTaskMemFree(selected_path);
                if (_launcher_create_status != nullptr)
                    _launcher_create_status->SetText("The selected parent directory could not be read.");
                return;
            }
            _launcher_project_parent_input->SetContent(ToChar(selected_path));
            ::CoTaskMemFree(selected_path);
        }


        void EditorApp::CreateLauncherProject()
        {
            if (_launcher_project_name_input == nullptr || _launcher_project_parent_input == nullptr ||
                _launcher_create_status == nullptr || _launcher_create_in_progress)
                return;
            if (_launcher_create_thread.joinable())
                _launcher_create_thread.join();
            const String project_name = _launcher_project_name_input->GetContent();
            const WString parent_directory = ToWChar(_launcher_project_parent_input->GetContent());
            const Path template_root = _launcher_template_root;
            const String template_id = _launcher_template_id;
            _launcher_create_cancel_requested = false;
            _launcher_create_result_ready = false;
            _launcher_create_result_processed = false;
            _launcher_create_last_succeeded = false;
            _launcher_create_request_count++;
            _launcher_create_in_progress = true;
            _launcher_create_status->SetText("Creating project...");
            if (_launcher_template_picker != nullptr)
                _launcher_template_picker->SetInteractiveEnabled(false);
            _launcher_project_name_input->SetInteractiveEnabled(false);
            _launcher_project_parent_input->SetInteractiveEnabled(false);
            if (_launcher_project_parent_browse != nullptr)
                _launcher_project_parent_browse->SetInteractiveEnabled(false);
            _launcher_create_action->SetInteractiveEnabled(false);
            if (_launcher_create_back_action != nullptr)
                _launcher_create_back_action->SetText("Cancel");
            try
            {
                _launcher_create_thread = std::thread([this, template_root, template_id, parent_directory, project_name]
                {
                    ProjectCreationResult result;
                    try
                    {
                        result = CreateProjectFromTemplate(template_root, template_id, parent_directory, project_name,
                                                           &_launcher_create_cancel_requested);
                    }
                    catch (const std::exception &error)
                    {
                        result._error_code = "creation_exception";
                        result._message = error.what();
                    }
                    catch (...)
                    {
                        result._error_code = "creation_exception";
                        result._message = "Unknown project creation error.";
                    }
                    {
                        std::lock_guard<std::mutex> lock(_launcher_create_result_mutex);
                        _launcher_create_result = std::move(result);
                    }
                    _launcher_create_result_ready.store(true, std::memory_order_release);
                });
            }
            catch (const std::exception &error)
            {
                _launcher_create_in_progress = false;
                _launcher_create_status->SetText(std::format("Unable to start project creation: {}", error.what()));
                if (_launcher_template_picker != nullptr)
                    _launcher_template_picker->SetInteractiveEnabled(true);
                _launcher_project_name_input->SetInteractiveEnabled(true);
                _launcher_project_parent_input->SetInteractiveEnabled(true);
                if (_launcher_project_parent_browse != nullptr)
                    _launcher_project_parent_browse->SetInteractiveEnabled(true);
                _launcher_create_action->SetInteractiveEnabled(true);
                if (_launcher_create_back_action != nullptr)
                    _launcher_create_back_action->SetText("Back");
            }
        }


        void EditorApp::CancelLauncherProjectCreation()
        {
            if (_launcher_create_in_progress)
            {
                _launcher_create_cancel_requested.store(true, std::memory_order_relaxed);
                if (_launcher_create_status != nullptr)
                    _launcher_create_status->SetText("Cancelling project creation...");
                if (_launcher_create_back_action != nullptr)
                    _launcher_create_back_action->SetInteractiveEnabled(false);
                return;
            }
            ShowLauncherCreatePage(false);
        }


        void EditorApp::PollLauncherProjectCreation()
        {
            if (!_launcher_create_in_progress || !_launcher_create_result_ready.load(std::memory_order_acquire))
                return;
            if (_launcher_create_thread.joinable())
                _launcher_create_thread.join();
            std::optional<ProjectCreationResult> result;
            {
                std::lock_guard<std::mutex> lock(_launcher_create_result_mutex);
                result = std::move(_launcher_create_result);
                _launcher_create_result.reset();
            }
            _launcher_create_result_processed = true;
            _launcher_create_in_progress = false;
            _launcher_create_last_succeeded = result.has_value() && result->_succeeded;
            if (_launcher_template_picker != nullptr)
                _launcher_template_picker->SetInteractiveEnabled(true);
            _launcher_project_name_input->SetInteractiveEnabled(true);
            _launcher_project_parent_input->SetInteractiveEnabled(true);
            if (_launcher_project_parent_browse != nullptr)
                _launcher_project_parent_browse->SetInteractiveEnabled(true);
            _launcher_create_action->SetInteractiveEnabled(true);
            if (_launcher_create_back_action != nullptr)
            {
                _launcher_create_back_action->SetInteractiveEnabled(true);
                _launcher_create_back_action->SetText("Back");
            }
            if (!result.has_value())
            {
                _launcher_create_status->SetText("Project creation returned no result.");
                return;
            }
            if (!result->_succeeded)
            {
                const String message = result->_error_code == "cancelled"
                    ? "Project creation cancelled. No project was committed."
                    : std::format("{} ({})", result->_message, result->_error_code);
                _launcher_create_status->SetText(message);
                return;
            }
            if (_launcher_input != nullptr)
                _launcher_input->SetContent(ToChar(result->_project_file));
            if (_launcher_status != nullptr)
                _launcher_status->SetText(std::format("Project created at {}. Select Open Project to continue.",
                                                       ToChar(result->_project_file)));
            ShowLauncherCreatePage(false);
        }


        bool EditorApp::HandleLauncherNavigationKey(u8 key_code)
        {
            const bool tab = key_code == VK_TAB;
            const bool vertical_navigation = key_code == VK_UP || key_code == VK_DOWN;
            const bool edge_navigation = key_code == VK_HOME || key_code == VK_END;
            if (!tab && !vertical_navigation && !edge_navigation)
                return false;
            UI::UIManager *manager = UI::UIManager::Get();
            if (manager == nullptr)
                return false;
            UI::UIElement *focused = manager->GetFocusedElement();
            if (focused == nullptr && tab)
            {
                focused = (_launcher_create_page != nullptr && _launcher_create_page->IsVisible())
                    ? static_cast<UI::UIElement *>(_launcher_project_name_input)
                    : static_cast<UI::UIElement *>(_launcher_input);
            }
            if (vertical_navigation || edge_navigation)
            {
                if (_launcher_browser_page == nullptr || !_launcher_browser_page->IsVisible() ||
                    _launcher_recent_item_buttons.empty())
                    return false;
                bool focus_in_recent_list = false;
                for (UI::UIElement *node = focused; node != nullptr; node = node->GetParent())
                    focus_in_recent_list |= node == _launcher_recent_list;
                if (!focus_in_recent_list)
                {
                    if (key_code == VK_DOWN && focused == _launcher_input)
                    {
                        SelectLauncherRecentItem(0, true);
                        return true;
                    }
                    return false;
                }
                i32 current_row = _launcher_selected_recent_index;
                for (i32 i = 0; i < static_cast<i32>(_launcher_recent_item_buttons.size()); ++i)
                {
                    if (_launcher_recent_item_buttons[static_cast<size_t>(i)] == focused ||
                        (i < static_cast<i32>(_launcher_recent_remove_buttons.size()) &&
                         _launcher_recent_remove_buttons[static_cast<size_t>(i)] == focused))
                    {
                        current_row = i;
                        break;
                    }
                }
                const i32 count = static_cast<i32>(_launcher_recent_item_buttons.size());
                i32 next_row = 0;
                if (key_code == VK_HOME)
                    next_row = 0;
                else if (key_code == VK_END)
                    next_row = count - 1;
                else if (key_code == VK_UP)
                    next_row = current_row < 0 ? 0 : std::max(0, current_row - 1);
                else
                    next_row = current_row < 0 ? 0 : std::min(count - 1, current_row + 1);
                SelectLauncherRecentItem(next_row, true);
                return true;
            }
            UI::UIElement *scope = _launcher_widget != nullptr ? _launcher_widget->Root() : nullptr;
            Vector<UI::UIElement *> candidates;
            CollectFocusableElements(scope, candidates);
            if (candidates.empty())
                return false;
            i32 current_index = -1;
            for (i32 index = 0; index < static_cast<i32>(candidates.size()); ++index)
            {
                if (candidates[static_cast<size_t>(index)] == focused)
                {
                    current_index = index;
                    break;
                }
            }
            if (tab && current_index < 0 && focused == _launcher_input && _launcher_browse_button != nullptr)
            {
                manager->SetFocusVisible(true);
                manager->SetFocus(_launcher_browse_button);
                return true;
            }
            if (current_index < 0)
                current_index = 0;
            const bool backward = Input::IsKeyDown(EKey::kSHIFT) || Input::IsKeyDownAccurate(EKey::kSHIFT);
            const i32 count = static_cast<i32>(candidates.size());
            const i32 next_index = (current_index + (backward ? count - 1 : 1)) % count;
            manager->SetFocusVisible(true);
            UI::UIElement *next_element = candidates[static_cast<size_t>(next_index)];
            manager->SetFocus(next_element);
            if (_launcher_recent_list != nullptr)
            {
                for (UI::UIElement *node = next_element; node != nullptr; node = node->GetParent())
                {
                    if (node == _launcher_recent_list)
                    {
                        _launcher_recent_list->EnsureElementVisible(next_element);
                        break;
                    }
                }
            }
            return true;
        }

        int EditorApp::InitializeLauncherShell(const ApplicationDesc &desc, const ApplicationInitContext &init_ctx)
        {
                _workspace_committed = false;
                _launcher_state = EEditorLauncherState::kBrowsing;
                _launcher_load_stage = EProjectLoadStage::kNone;
                _launcher_theme_overridden = (init_ctx._ui_only_theme_preset != "Dark");
                _launcher_template_root = init_ctx._ui_only_template_root.empty()
                    ? fs::path(AssetSystem::EngineResRootPath()) / L"ProjTemplate"
                    : fs::path(init_ctx._ui_only_template_root);
                _launcher_template_close_smoke_mode = init_ctx._ui_only_template_close_smoke;
                _launcher_template_close_smoke_parent = init_ctx._ui_only_template_create_parent;
                if (GetWindowPtr() != nullptr)
                    GetWindow().SetMinimumClientSize(800u, 560u);
                _editor_config._theme_preset = init_ctx._ui_only_theme_preset;
                InitializeEditorTheme();
                _launcher_widget = MakeRef<UI::Widget>();
                auto root = MakeRef<UI::VerticalBox>();
                _launcher_root = root.get();
                root->SetPadding({48.0f, 36.0f, 48.0f, 36.0f});
                UI::UIBrush shell_background;
                shell_background._type = UI::EUIBrushType::kColor;
                const auto *ui_theme = UI::UIManager::Get()->GetTheme();
                shell_background._tint = ui_theme != nullptr ? ui_theme->_colors._surface : Color(0.12f, 0.12f, 0.12f, 1.0f);
                root->GetStyleOverride().SetBackground(shell_background);
                auto *title_row = root->AddChild<UI::HorizontalBox>();
                SetLinearSlot(title_row, UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed, {900.0f, 40.0f});
                auto *title = title_row->AddChild<UI::Text>("AiluEngine");
                title->FontSize(28.0f);
                SetLinearSlot(title, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                auto *theme_button = title_row->AddChild<UI::Button>(
                    _editor_config._theme_preset == "Light" ? "Switch to Dark" : "Switch to Light");
                _launcher_theme_button = theme_button;
                SetLinearSlot(theme_button, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {150.0f, 32.0f});
                theme_button->OnMouseClick() += [this, theme_button](UI::UIEvent &event)
                {
                    _editor_config._theme_preset = _editor_config._theme_preset == "Light" ? "Dark" : "Light";
                    _launcher_theme_overridden = true;
                    InitializeEditorTheme();
                    if (_launcher_root != nullptr)
                    {
                        const auto *active_theme = UI::UIManager::Get()->GetTheme();
                        UI::UIBrush bg;
                        bg._type = UI::EUIBrushType::kColor;
                        bg._tint = active_theme != nullptr ? active_theme->_colors._surface : Color(0.12f, 0.12f, 0.12f, 1.0f);
                        _launcher_root->GetStyleOverride().SetBackground(bg);
                    }
                    SelectLauncherRecentItem(_launcher_selected_recent_index, false);
                    theme_button->SetText(_editor_config._theme_preset == "Light" ? "Switch to Dark" : "Switch to Light");
                    event._is_handled = true;
                };
                auto *subtitle = root->AddChild<UI::Text>("Select a project to continue");
                subtitle->FontSize(14.0f);
                SetLinearSlot(subtitle, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                auto *browser_page = root->AddChild<UI::VerticalBox>();
                _launcher_browser_page = browser_page;
                SetLinearSlot(browser_page, UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
                auto *project_path = browser_page->AddChild<UI::InputBlock>(String{});
                project_path->SetPlaceholder("Project file path");
                SetLinearSlot(project_path, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {640.0f, 32.0f});
                _launcher_input = project_path;
                auto *action_row = browser_page->AddChild<UI::HorizontalBox>();
                SetLinearSlot(action_row, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {440.0f, 36.0f});
                auto *browse = action_row->AddChild<UI::Button>("Browse...");
                _launcher_browse_button = browse;
                SetLinearSlot(browse, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {132.0f, 36.0f});
                auto *action = action_row->AddChild<UI::Button>("Open Project");
                SetLinearSlot(action, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {160.0f, 36.0f});
                _launcher_action = action;
                auto *cancel_open = action_row->AddChild<UI::Button>("Cancel");
                SetLinearSlot(cancel_open, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {120.0f, 36.0f});
                cancel_open->SetVisibility(UI::EVisibility::kCollapsed);
                cancel_open->OnMouseClick() += [this](UI::UIEvent &event)
                {
                    CancelLauncherOpen();
                    event._is_handled = true;
                };
                _launcher_cancel_load_button = cancel_open;
                auto *status = browser_page->AddChild<UI::Text>("Choose a recent project or browse for an .ailuproject file.");
                SetLinearSlot(status, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                _launcher_status = status;
                project_path->OnKeyDown() += [this](UI::UIEvent &event)
                {
                    if (event._key_code == VK_RETURN)
                    {
                        HandleLauncherOpen(_launcher_input != nullptr ? ToWChar(_launcher_input->GetContent()) : WString{});
                        event._is_handled = true;
                    }
                    else if (event._key_code == VK_ESCAPE)
                    {
                        if (GetWindowPtr() != nullptr)
                            GetWindow().RequestClose();
                        event._is_handled = true;
                    }
                };
                auto *recent_title = browser_page->AddChild<UI::Text>("Recent Projects");
                recent_title->FontSize(18.0f);
                SetLinearSlot(recent_title, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                auto *recent_list = browser_page->AddChild<LauncherRecentList>();
                _launcher_recent_list = recent_list;
                SetLinearSlot(recent_list, UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
                recent_list->SetViewportHeight(280.0f);
                auto recent_content = MakeRef<UI::VerticalBox>();
                _launcher_recent_content = recent_content.get();
                recent_content->SetPadding({0.0f, 0.0f, 18.0f, 0.0f});
                recent_list->AddChild(recent_content);
                auto *new_project_button = browser_page->AddChild<UI::Button>("New Project");
                _launcher_new_project_button = new_project_button;
                SetLinearSlot(new_project_button, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {160.0f, 32.0f});
                auto *create_page = root->AddChild<UI::VerticalBox>();
                _launcher_create_page = create_page;
                create_page->SetVisibility(UI::EVisibility::kCollapsed);
                SetLinearSlot(create_page, UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
                auto *template_label = create_page->AddChild<UI::Text>("Template");
                SetLinearSlot(template_label, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                auto *template_picker = create_page->AddChild<UI::Dropdown>();
                template_picker->Name("Launcher.Template");
                _launcher_template_picker = template_picker;
                SetLinearSlot(template_picker, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {640.0f, 32.0f});
                template_picker->_on_selected_changed += [this](i32 index)
                {
                    if (index < 0 || static_cast<size_t>(index) >= _launcher_templates.size())
                        return;
                    const auto &selected = _launcher_templates[static_cast<size_t>(index)];
                    _launcher_template_id = selected._id;
                    if (_launcher_create_status != nullptr)
                        _launcher_create_status->SetText(selected._is_available ? selected._description : selected._unavailable_reason);
                    if (_launcher_create_action != nullptr)
                        _launcher_create_action->SetInteractiveEnabled(selected._is_available && !_launcher_create_in_progress);
                };
                auto *name_label = create_page->AddChild<UI::Text>("Project name");
                SetLinearSlot(name_label, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                auto *name_input = create_page->AddChild<UI::InputBlock>(String{});
                name_input->SetPlaceholder("Project name");
                SetLinearSlot(name_input, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {640.0f, 32.0f});
                _launcher_project_name_input = name_input;
                auto *parent_label = create_page->AddChild<UI::Text>("Parent directory");
                SetLinearSlot(parent_label, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                auto *parent_row = create_page->AddChild<UI::HorizontalBox>();
                SetLinearSlot(parent_row, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {800.0f, 36.0f});
                auto *parent_input = parent_row->AddChild<UI::InputBlock>(ToChar(Application::GetUserHomePath()));
                parent_input->SetPlaceholder("Parent directory");
                SetLinearSlot(parent_input, UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed, {620.0f, 32.0f});
                _launcher_project_parent_input = parent_input;
                auto *parent_browse = parent_row->AddChild<UI::Button>("Browse...");
                _launcher_project_parent_browse = parent_browse;
                SetLinearSlot(parent_browse, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {132.0f, 32.0f});
                auto *path_preview = create_page->AddChild<UI::Text>("Project path: enter a name");
                SetLinearSlot(path_preview, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                _launcher_project_path_preview = path_preview;
                auto *create_action_row = create_page->AddChild<UI::HorizontalBox>();
                SetLinearSlot(create_action_row, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {360.0f, 36.0f});
                auto *create_action = create_action_row->AddChild<UI::Button>("Create Project");
                _launcher_create_action = create_action;
                SetLinearSlot(create_action, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {168.0f, 32.0f});
                auto *cancel_action = create_action_row->AddChild<UI::Button>("Back");
                _launcher_create_back_action = cancel_action;
                SetLinearSlot(cancel_action, UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed, {120.0f, 32.0f});
                auto *create_status = create_page->AddChild<UI::Text>("Choose a template for the new project.");
                SetLinearSlot(create_status, UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                _launcher_create_status = create_status;
                const auto recent_path = init_ctx._launcher_recent_file_path.empty()
                    ? RecentProjectStore::DefaultPath() : fs::path(init_ctx._launcher_recent_file_path);
                _launcher_recent_store = MakeScope<RecentProjectStore>(recent_path);
                RefreshLauncherRecentProjects();
                action->OnMouseClick() += [this](UI::UIEvent &event)
                {
                    if (_launcher_input != nullptr)
                        HandleLauncherOpen(ToWChar(_launcher_input->GetContent()));
                    event._is_handled = true;
                };
                browse->OnMouseClick() += [this](UI::UIEvent &event)
                {
                    BrowseLauncherProjects();
                    event._is_handled = true;
                };
                new_project_button->OnMouseClick() += [this](UI::UIEvent &event)
                {
                    ShowLauncherCreatePage(true);
                    event._is_handled = true;
                };
                parent_browse->OnMouseClick() += [this](UI::UIEvent &event)
                {
                    BrowseLauncherProjectParent();
                    event._is_handled = true;
                };
                create_action->OnMouseClick() += [this](UI::UIEvent &event)
                {
                    CreateLauncherProject();
                    event._is_handled = true;
                };
                cancel_action->OnMouseClick() += [this](UI::UIEvent &event)
                {
                    CancelLauncherProjectCreation();
                    event._is_handled = true;
                };
                name_input->_on_content_changed += [this](const String &)
                {
                    UpdateLauncherProjectPathPreview();
                };
                parent_input->_on_content_changed += [this](const String &)
                {
                    UpdateLauncherProjectPathPreview();
                };
                UpdateLauncherProjectPathPreview();
                root->OnKeyDown() += [this](UI::UIEvent &event)
                {
                    if (event._key_code <= 0xFFu && HandleLauncherNavigationKey(static_cast<u8>(event._key_code)))
                    {
                        event._is_handled = true;
                        return;
                    }
                    if (event._key_code == VK_RETURN)
                    {
                        UI::UIElement *focused = UI::UIManager::Get() != nullptr
                            ? UI::UIManager::Get()->GetFocusedElement() : nullptr;
                        if (_launcher_create_page != nullptr && _launcher_create_page->IsVisible())
                        {
                            if (auto *button = dynamic_cast<UI::Button *>(focused))
                            {
                                UI::UIEvent submit{};
                                submit._type = UI::UIEvent::EType::kSubmit;
                                submit._target = button;
                                submit._current_target = button;
                                submit._key_code = VK_RETURN;
                                button->OnEvent(submit);
                            }
                            else
                                CreateLauncherProject();
                        }
                        else
                        {
                            const auto item_it = std::find(_launcher_recent_item_buttons.begin(),
                                                           _launcher_recent_item_buttons.end(), focused);
                            if (item_it != _launcher_recent_item_buttons.end())
                            {
                                OpenLauncherRecentItem(static_cast<i32>(
                                    std::distance(_launcher_recent_item_buttons.begin(), item_it)));
                            }
                            else if (auto *button = dynamic_cast<UI::Button *>(focused))
                            {
                                UI::UIEvent submit{};
                                submit._type = UI::UIEvent::EType::kSubmit;
                                submit._target = button;
                                submit._current_target = button;
                                submit._key_code = VK_RETURN;
                                button->OnEvent(submit);
                            }
                            else if (_launcher_input != nullptr)
                            {
                                HandleLauncherOpen(ToWChar(_launcher_input->GetContent()));
                            }
                        }
                        event._is_handled = true;
                    }
                    else if (event._key_code == VK_ESCAPE)
                    {
                        if (_launcher_create_page != nullptr && _launcher_create_page->IsVisible())
                            CancelLauncherProjectCreation();
                        else if (GetWindowPtr() != nullptr)
                            GetWindow().RequestClose();
                        event._is_handled = true;
                    }
                };
                _launcher_widget->AddToWidget(root);
                _launcher_widget->SetSize({static_cast<f32>(desc._window_width), static_cast<f32>(desc._window_height)});
                UI::UIManager::Get()->RegisterWidget(_launcher_widget);
                if (_launcher_input != nullptr && UI::UIManager::Get() != nullptr)
                    UI::UIManager::Get()->SetFocus(_launcher_input);
                LOG_INFO("[LauncherShell] Mounted native UI shell without project services.");
                _launcher_create_poll_handle = _before_update.Subscribe([this]
                {
                    if (IsUIOnlyMode() && _launcher_widget != nullptr && UI::UIManager::Get() != nullptr &&
                        UI::UIManager::Get()->GetFocusedElement() == nullptr)
                    {
                        UI::UIElement *fallback_focus = (_launcher_create_page != nullptr && _launcher_create_page->IsVisible())
                            ? static_cast<UI::UIElement *>(_launcher_project_name_input)
                            : static_cast<UI::UIElement *>(_launcher_input);
                        if (fallback_focus != nullptr)
                            UI::UIManager::Get()->SetFocus(fallback_focus);
                    }
                    PollLauncherProjectCreation();
                });
                if (init_ctx._ui_only_template_close_smoke)
                {
                    _launcher_template_create_smoke_handle = _before_update.Subscribe(
                        [this, parent_directory = init_ctx._ui_only_template_create_parent,
                         template_root = init_ctx._ui_only_template_root]
                    {
                        const u64 frame = GetFrameCount();
                        if (frame == 2u)
                            SendLauncherRoutedClick(_launcher_widget.get(), _launcher_new_project_button);
                        if (frame == 4u)
                        {
                            if (_launcher_project_name_input != nullptr)
                                _launcher_project_name_input->SetContent("Close During Copy");
                            if (_launcher_project_parent_input != nullptr)
                                _launcher_project_parent_input->SetContent(ToChar(parent_directory));
                        }
                        if (frame != 6u)
                            return;

                        SendLauncherRoutedClick(_launcher_widget.get(), _launcher_create_action);
                        const Path slow_source = Path(template_root) / L"empty" / L"Assets" / L"SlowCopy";
                        std::error_code filesystem_error;
                        size_t expected_file_count = 0u;
                        for (std::filesystem::recursive_directory_iterator iterator(slow_source, filesystem_error), end;
                             iterator != end && !filesystem_error; iterator.increment(filesystem_error))
                        {
                            if (iterator->is_regular_file(filesystem_error))
                                ++expected_file_count;
                        }
                        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                        while (!filesystem_error && std::chrono::steady_clock::now() < deadline)
                        {
                            for (const auto &entry : fs::directory_iterator(parent_directory, filesystem_error))
                            {
                                if (!entry.path().filename().wstring().starts_with(L".ailu-create-"))
                                    continue;
                                const Path copied_slow_folder = entry.path() / L"content" / L"Assets" / L"SlowCopy";
                                if (!fs::is_directory(copied_slow_folder, filesystem_error))
                                    continue;
                                size_t copied_file_count = 0u;
                                for (std::filesystem::directory_iterator file(copied_slow_folder, filesystem_error), end;
                                     file != end && !filesystem_error; file.increment(filesystem_error))
                                {
                                    if (file->is_regular_file(filesystem_error))
                                        ++copied_file_count;
                                }
                                if (!filesystem_error && copied_file_count > 0u && copied_file_count < expected_file_count)
                                {
                                    _launcher_template_close_smoke_observed_copy = true;
                                    break;
                                }
                            }
                            if (_launcher_template_close_smoke_observed_copy || filesystem_error)
                                break;
                            std::this_thread::sleep_for(std::chrono::milliseconds(2));
                        }
                        LOG_INFO("[LauncherShell] close_smoke_copy_observed={} expected_files={}",
                                 _launcher_template_close_smoke_observed_copy ? "true" : "false", expected_file_count);
                        GetWindow().RequestClose();
                    });
                }
                _launcher_handoff_poll_handle = _before_update.Subscribe([this] { TickLauncherHandoff(); });
                _launcher_after_update_handle = _after_update.Subscribe([this]
                {
                    if (_launcher_state == EEditorLauncherState::kCommittingWorkspace && _stage_ui_mode_switched)
                        _committing_frame_rendered = true;
                });
                return 0;
                    }

    }
}
