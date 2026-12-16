#include "Framework/Common/Log.h"
#include <optional>
#include "Framework/Common/Profiler.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "UI/Icon.h"
#include "UI/Widget.h"
#include "Widgets/AssetBrowser.h"
#include "EditorApp.h"
#include "Common/EditorTheme.h"
#include "EditorApp.h"
#include "Framework/Common/Allocator.hpp"

#include "Animation/AnimationControllerAsset.h"
#include "Animation/Clip.h"
#include "Assets/AssetTypeRegistry.h"
#include "Assets/PrefabAsset.h"
#include "Assets/ScriptAsset.h"
#include "Audio/Audio.h"
#include "Audio/AudioClip.h"
#include "Common/EditorPopup.h"
#include "Common/EditorIconButton.h"
#include "Dock/DockManager.h"
#include "Editors/ProjectSettingsEditor.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/Path.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Platform/Platform.h"
#include "Objects/JsonArchive.h"
#include "Project/ProjectManager.h"
#include "Render/2D/Sprite.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"
#include "Scene/Scene.h"
#include "UI/Basic.h"
#include "UI/UIRenderer.h"
#include "UI/Container.h"
#include "UI/DragDrop.h"
#include "UI/TextRenderer.h"
#include "UI/TreeView.h"
#include "Widgets/AssetEditorRegistry.h"
#include "Vfx/VfxAsset.h"

#include <algorithm>
#include <cctype>
#include <memory>
#include <thread>
#if AL_PLATFORM_WINDOWS
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#endif
#include <tuple>

namespace Ailu
{
    namespace Editor
    {
        using namespace UI;
        namespace
        {
            class AssetTileImage final : public UI::Image
            {
            public:
                AssetTileImage() : _atlas(LoadEditorIconAtlas()) {}
                bool _folder = false;
                EEditorIcon _asset_icon = EEditorIcon::None;
                bool _selected = false;
                bool _hovered = false;
                bool _grid = true;
            private:
                void RenderImpl(UI::UIRenderer &renderer) override
                {
                    const auto &colors = g_editor_ui_theme._colors;
                    const auto *folder_style = _folder ? g_editor_ui_theme.FindBorderStyle("Editor.FolderTile") : nullptr;
                    if (_grid)
                    {
                        if (_selected)
                        {
                            UI::UIBrush ring;
                            ring._type = UI::EUIBrushType::kColor;
                            ring._tint = colors._surface_pressed;
                            renderer.DrawQuad({_arrange_rect.x - 3.0f, _arrange_rect.y - 3.0f,
                                               _arrange_rect.z + 6.0f, _arrange_rect.w + 6.0f}, _matrix, ring, Vector4f(11.0f));
                        }
                        UI::UIControlVisual card;
                        card._background._type = UI::EUIBrushType::kColor;
                        card._background._tint = folder_style != nullptr ? folder_style->_visual._background._tint : colors._surface;
                        if (_hovered) card._background._tint = colors._surface_hovered;
                        card._border_color = _selected ? colors._accent :
                            folder_style != nullptr ? folder_style->_visual._border_color : colors._border;
                        card._border_width = Vector4f(1.0f);
                        card._corner_radius = Vector4f(8.0f);
                        renderer.DrawVisual(_arrange_rect, _matrix, card, this);
                    }
                    if (_folder || _asset_icon != EEditorIcon::None)
                    {
                        const Vector4f icon_rect{_arrange_rect.x + (_arrange_rect.z - 20.0f) * 0.5f,
                                                 _arrange_rect.y + (_arrange_rect.w - 20.0f) * 0.5f, 20.0f, 20.0f};
                        const Color icon_color = _selected ? colors._accent :
                            folder_style != nullptr ? folder_style->_visual._content_color : colors._text_disabled;
                        DrawEditorIcon(renderer, _atlas.get(), _folder ? EEditorIcon::Folder : _asset_icon, icon_rect, _matrix,
                                       _folder ? icon_color : (_selected ? colors._accent : colors._text_primary));
                    }
                    else
                    {
                        UI::ImageDrawOptions options;
                        options._transform = _matrix;
                        options._uv_rect = _uv_rect;
                        options._tint = _tint_color;
                        Vector4f image_rect = _content_rect;
                        if (_grid)
                        {
                            const f32 inset = std::min(8.0f, image_rect.z * 0.18f);
                            image_rect.x += inset; image_rect.y += inset;
                            image_rect.z -= inset * 2.0f; image_rect.w -= inset * 2.0f;
                        }
                        renderer.DrawImage(GetTexture(), image_rect, options);
                    }
                }
                Ref<Render::Texture2D> _atlas;
            };

            class AssetNameText final : public UI::Text
            {
            private:
                void RenderImpl(UI::UIRenderer &renderer) override
                {
                    const auto *visual = GetCurrentVisual();
                    renderer.DrawVisual(_arrange_rect, _matrix, *visual, this);
                    const Vector2f text_size = UI::TextRenderer::CalculateTextSize(GetText(), FontSize());
                    renderer.DrawText(GetText(), {_arrange_rect.x + (_arrange_rect.z - text_size.x) * 0.5f,
                                                  _arrange_rect.y + (_arrange_rect.w - FontSize()) * 0.5f},
                                      _matrix, FontSize(), visual->_content_color);
                }
            };

            constexpr f32 kIconLabelHeight = 22.0f;
            constexpr f32 kIconCellMinWidth = 68.0f;
            constexpr f32 kIconCellGap = 0.0f;
            constexpr f32 kIconCellPadding = 4.0f;
            constexpr f32 kListRowHeight = 24.0f;
            constexpr f32 kListIconSize = 18.0f;
            constexpr f32 kListTextLeftPadding = 6.0f;
            AudioHandle s_audio_preview_handle;

            bool IsKeyDownNow(EKey key)
            {
                return Input::IsKeyDown(key) || Input::IsKeyDownAccurate(key);
            }

            String FitTextToWidth(const String &text, f32 max_width, f32 font_size)
            {
                if (text.empty() || max_width <= 0.0f)
                    return {};
                if (UI::TextRenderer::CalculateTextSize(text, font_size).x <= max_width)
                    return text;

                constexpr const char *kEllipsis = "...";
                const f32 ellipsis_width = UI::TextRenderer::CalculateTextSize(kEllipsis, font_size).x;
                if (ellipsis_width > max_width)
                    return {};

                u64 left = 0u;
                u64 right = text.size();
                while (left < right)
                {
                    const u64 mid = (left + right + 1u) / 2u;
                    const String candidate = text.substr(0u, mid) + kEllipsis;
                    if (UI::TextRenderer::CalculateTextSize(candidate, font_size).x <= max_width)
                        left = mid;
                    else
                        right = mid - 1u;
                }
                return text.substr(0u, left) + kEllipsis;
            }

            bool IsWorldOutlineEntityDrag(const DragPayload &payload)
            {
                if (payload._type != EDragType::kTreeItem || payload._data == nullptr)
                    return false;
                const auto *tree_payload = static_cast<const TreeViewDragPayload *>(payload._data);
                auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
                return tree_payload != nullptr && tree_payload->_source_tree != nullptr &&
                       tree_payload->_source_tree->Name() == "WorldOutlineTree" && scene != nullptr &&
                       scene->IsValidEntity(static_cast<ECS::Entity>(tree_payload->_item));
            }

            bool PlayAudioClipAsset(Guid asset)
            {
                if (!AssetSystem::Get().Database().Find(asset) || AssetSystem::Get().Database().Find(asset)->_type != StaticClass<AudioClip>())
                {
                    return false;
                }
                if (!AssetSystem::Get().LoadSnapshot<AudioClip>(asset))
                    return false;

                if (s_audio_preview_handle.IsValid())
                    Audio::Stop(s_audio_preview_handle);

                AudioPlayOptions options;
                options._bus = EAudioBus::kUi;
                options._volume = 1.0f;
                s_audio_preview_handle = Audio::Play(asset, options);
                return s_audio_preview_handle.IsValid();
            }

            void StopAudioPreview()
            {
                if (!s_audio_preview_handle.IsValid())
                    return;
                Audio::Stop(s_audio_preview_handle);
                s_audio_preview_handle = AudioHandle::Invalid();
            }

            UI::UIElement *GetEntryContent(UI::UIElement *root)
            {
                if (root == nullptr)
                    return nullptr;
                UI::UIElement *canvas = root->ChildAt(0u);
                if (canvas != nullptr && canvas->As<UI::Canvas>() != nullptr)
                    return canvas->ChildAt(0u);
                return canvas;
            }

            UI::Text *GetEntryText(UI::UIElement *root)
            {
                UI::UIElement *content = GetEntryContent(root);
                if (content == nullptr)
                    return nullptr;
                for (const auto &child: content->GetChildren())
                {
                    if (auto *text = child->As<UI::Text>(); text != nullptr)
                        return text;
                }
                return nullptr;
            }

            UI::Button *AddSubAssetToggle(UI::Canvas *canvas, bool is_list_view, bool is_expanded,
                                          std::function<void()> on_toggle)
            {
                if (canvas == nullptr)
                    return nullptr;

                auto toggle = canvas->AddChild<UI::IconButton>(is_list_view ? (is_expanded ? UI::EUIIcon::ChevronUp : UI::EUIIcon::ChevronDown)
                    : (is_expanded ? UI::EUIIcon::ChevronLeft : UI::EUIIcon::ChevronRight));
                toggle->Name("SubAssetToggle");
                toggle->GetSlotAs<UI::CanvasSlot>().Size({18.0f, 18.0f});

                UI::UIBrush transparent_brush;
                transparent_brush._type = UI::EUIBrushType::kColor;
                transparent_brush._tint = Colors::kTransparent;
                UI::UIControlVisual normal;
                normal._background = transparent_brush;
                normal._content_color = Colors::kGray;
                UI::UIControlVisual hovered = normal;
                hovered._background._tint = Color(0.25f, 0.25f, 0.25f, 0.8f);
                hovered._content_color = Colors::kWhite;
                toggle->GetStyleOverride().SetNormal(normal);
                toggle->GetStyleOverride().SetHovered(hovered);
                toggle->GetStyleOverride().SetPressed(hovered);
                toggle->GetStyleOverride().SetMinSize({0.0f, 0.0f});
                toggle->GetStyleOverride().SetPadding(Padding(0.0f));
                toggle->GetStyleOverride().SetFontSize(14.0f);
                toggle->OnMouseDown() += [](UI::UIEvent &e)
                {
                    e._is_handled = true;
                };
                toggle->OnMouseClick() += [on_toggle = std::move(on_toggle)](UI::UIEvent &e)
                {
                    on_toggle();
                    e._is_handled = true;
                };
                return toggle;
            }
        }// namespace

        AssetBrowser::AssetBrowser() : DockWindow("Asset Browser"), _import_controller(EditorApp::GetEditor()->GetProgressService())
        {
            _sv = _content_root->AddChild<UI::SplitView>();
            _sv->SetRatio(_split_ratio);
            _sv->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            _sv->SetPadding(UI::Padding(_content_root->Thickness()));
            _sv->InvalidateLayout();
            auto left = _sv->AddChild<UI::VerticalBox>();
            left->SetPadding(UI::Padding(2.0f));
            left->InvalidateLayout();
            _directory_tree_data_source = AL_NEW_TAG(EMemoryTag::kEditor, DirectoryTreeDataSource);
            _directory_tree = left->AddChild<UI::TreeView>();
            _directory_tree->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).CrossAlignment(UI::EAlignment::kFill);
            _directory_tree->SetDataSource(_directory_tree_data_source);
            _directory_tree->_row_height = 20.0f;
            _directory_tree->_on_selection_changed += [this](UI::TreeItemId item)
            {
                if (item == UI::kInvalidTreeItemId || _directory_tree_data_source == nullptr)
                    return;
                NavigateToPath(_directory_tree_data_source->GetPath(item));
            };
            _directory_tree->SetExternalCanDropCallback([this](const DragPayload &payload, UI::TreeItemId item)
            {
                return item != UI::kInvalidTreeItemId && _directory_tree_data_source != nullptr &&
                       CanAcceptAssetDrag(payload) && fs::is_directory(_directory_tree_data_source->GetPath(item));
            });
            _directory_tree->SetExternalDropCallback([this](const DragPayload &payload, UI::TreeItemId item, Vector2f pos)
            {
                if (item == UI::kInvalidTreeItemId || _directory_tree_data_source == nullptr)
                    return;
                ShowAssetTransferDialog(payload, _directory_tree_data_source->GetPath(item), pos);
            });

            _right = _sv->AddChild<UI::VerticalBox>();
            _right->SetPadding(UI::Padding(2.0f, 2.0f, 0.0f, 0.0f));
            _right->InvalidateLayout();
            _on_size_change += [this](Vector2f new_size)
            {
                auto t = _content_root->Thickness();
                _sv->GetSlot()->Size({new_size.x, new_size.y - TitleContentOffset()});
            };
            auto roots = _content.GetRoots();
            _current_path = roots.empty() ? fs::path(AssetSystem::Get().EngineResRootPath()) : roots.front()._sys_path;
            _navigation_bar = MakeRef<UI::HorizontalBox>();
            auto *header = static_cast<UI::HorizontalBox *>(_right->AddChild(_navigation_bar));
            header->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 24.0f});
            auto back_btn = header->AddChild<EditorIconButton>(EEditorIcon::ChevronLeft);
            back_btn->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({22.0f, 22.0f});
            back_btn->SetStyleId("Editor.IconButton");
            back_btn->Name("AssetBrowserBack");
            back_btn->OnMouseClick() += [&](UI::UIEvent &e)
            {
                const fs::path parent_path = _current_path.parent_path();
                if (auto root = _content.FindRoot(_current_path); root.has_value() && _content.IsInsideRoot(parent_path))
                    NavigateToPath(parent_path);
                e._is_handled = true;
            };
            if (ProjectManager::Get().HasOpenedProject())
            {
                auto project_settings_btn = header->AddChild<UI::Button>("Project");
                _project_settings_button = project_settings_btn;
                project_settings_btn->Name("AssetBrowserProjectSettings");
                project_settings_btn->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                    .Size({64.0f, 22.0f});
                project_settings_btn->SetStyleId("Editor.IconButton");
                project_settings_btn->OnMouseClick() += [](UI::UIEvent &event)
                {
                    auto editor = MakeRef<ProjectSettingsEditor>();
                    editor->Open();
                    DockManager::Get().AddDock(editor);
                    event._is_handled = true;
                };
            }
            _path_bar = header->AddChild<UI::HorizontalBox>();
            _path_bar->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
            _path_title = _path_bar->AddChild<UI::Text>("Current Path");
            _path_title->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
            _path_title->_horizontal_align = EAlignment::kLeft;
            _path_title->SetPadding(Padding(4.0f, 0.0f, 4.0f, 0.0f));

            _view_controls = MakeRef<UI::HorizontalBox>();
            auto *controls = static_cast<UI::HorizontalBox *>(_right->AddChild(_view_controls));
            controls->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 24.0f});
            _search_label = controls->AddChild<UI::Text>("Search");
            _search_label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({42.0f, 22.0f});
            _search_label->_color = g_editor_ui_theme._colors._text_disabled;
            _search_label->FontSize(10.0f);
            _search_button = controls->AddChild<EditorIconButton>(EEditorIcon::Search);
            _search_button->SetStyleId("Editor.IconButton");
            _search_button->Name("AssetBrowserSearchFocus");
            _search_button->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({22.0f, 22.0f});
            _search_button->SetVisibility(UI::EVisibility::kCollapsed);
            _search_button->OnMouseClick() += [this](UI::UIEvent &event)
            {
                _search_input->RequestFocus();
                event._is_handled = true;
            };
            _search_input = controls->AddChild<UI::InputBlock>();
            _search_input->Name("AssetBrowserSearch");
            _search_input->SetPlaceholder("Search");
            _search_input->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 22.0f}).FillRate(1.0f);
            _search_input->SetStyleId("Editor.PropertyInput");
            _search_input->_on_content_changed += [this](String value)
            {
                fs::path selected_asset_directory;
                if (!_search_text.empty() && value.empty())
                {
                    for (const auto &selected_entry: _selected_entries)
                    {
                        if (const auto record = AssetSystem::Get().Database().Find(selected_entry._asset))
                        {
                            selected_asset_directory = fs::path(AssetSystem::GetResSysPath(record->_uri)).parent_path();
                            break;
                        }
                    }
                }
                String lowered = std::move(value);
                std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char c)
                {
                    return static_cast<char>(std::tolower(c));
                });
                _search_text = std::move(lowered);
                if (!selected_asset_directory.empty())
                    NavigateToPath(selected_asset_directory);
                _content_dirty = true;
            };
            _search_input->SetContent("", false);
            _grid_view_button = controls->AddChild<EditorIconButton>(EEditorIcon::Tiles);
            _grid_view_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({42.0f, 22.0f});
            _grid_view_button->SetStyleId("Editor.IconButton");
            _grid_view_button->Name("AssetBrowserGridMode");
            _grid_view_button->OnMouseClick() += [this](UI::UIEvent &e) { SetListView(false); e._is_handled = true; };
            _list_view_button = controls->AddChild<EditorIconButton>(EEditorIcon::Menu);
            _list_view_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({42.0f, 22.0f});
            _list_view_button->SetStyleId("Editor.IconButton");
            _list_view_button->Name("AssetBrowserListMode");
            _list_view_button->OnMouseClick() += [this](UI::UIEvent &e) { SetListView(true); e._is_handled = true; };
            _icon_area = _right->AddChild<UI::ScrollView>();
            _icon_area->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).CrossAlignment(UI::EAlignment::kFill);
            auto *footer = _right->AddChild<UI::HorizontalBox>();
            footer->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 24.0f});
            footer->SetPadding(UI::Padding(8.0f, 0.0f, 8.0f, 0.0f));
            _asset_count_label = footer->AddChild<UI::Text>();
            _asset_count_label->Name("AssetBrowserItemCount");
            _asset_count_label->FontSize(9.0f);
            _asset_count_label->SetFontRole(UI::EUIFontRole::kMonospace);
            _asset_count_label->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kFill).Margin(UI::Padding(0.0f, 0.0f, 10.0f, 0.0f));
            _icon_size_label = footer->AddChild<UI::Text>("Size");
            _icon_size_label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({30.0f, 22.0f});
            _icon_size_label->_color = g_editor_ui_theme._colors._text_disabled;
            _icon_size_label->FontSize(10.0f);
            _icon_size_slider = footer->AddChild<UI::Slider>();
            _icon_size_slider->Name("AssetBrowserIconSize");
            _icon_size_slider->SetStyleId("Editor.AssetZoom");
            _icon_size_slider->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({74.0f, 22.0f});
            _icon_size_slider->_range = {44.0f, 128.0f};
            _icon_size_slider->SetValue(_icon_size);
            _icon_size_slider->_on_value_change += [this](f32 value)
            {
                _icon_size = value;
                _layout_dirty = true;
            };
            _selected_path_title = footer->AddChild<UI::Text>();
            _selected_path_title->Name("AssetBrowserSelectionPath");
            _selected_path_title->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                .Size({0.0f, 20.0f});
            _selected_path_title->_color = Colors::kGray;
            _selected_path_title->_horizontal_align = EAlignment::kLeft;
            _selected_path_title->SetPadding(UI::Padding(4.0f, 0.0f, 4.0f, 0.0f));
            footer->MoveChild(_selected_path_title, 1u);
            _selected_path_title->FontSize(9.0f);
            _selected_path_title->SetFontRole(UI::EUIFontRole::kMonospace);
            UpdateViewModeButtons();
            _icon_content = _icon_area->AddChild<UI::Canvas>();
            _icon_content->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kAuto);
            const auto blank_context_handler = [this](UI::UIEvent &e)
            {
                if (e._target != _icon_area && e._target != _icon_content)
                    return;
                if (e._key_code == EKey::kLBUTTON)
                {
                    ClearSelection();
                    e._is_handled = true;
                    return;
                }
                if (e._key_code != EKey::kRBUTTON)
                    return;
                ShowBlankAreaContextMenu(e._mouse_position);
                e._is_handled = true;
            };
            _icon_area->OnMouseDown() += blank_context_handler;
            _icon_content->OnMouseDown() += blank_context_handler;
            _icon_area->OnKeyDown() += [this](UI::UIEvent &e)
            {
                if (e._key_code != EKey::kF2 || _selected_item_root == nullptr || _selected_item_text == nullptr)
                    return;

                if (!_selected_asset.IsEmpty())
                    BeginAssetRename(_selected_asset, _selected_item_root, _selected_item_text);
                else if (!_selected_folder_path.empty())
                    BeginFolderRename(_selected_folder_path, _selected_item_root, _selected_item_text);
                else
                    return;
                e._is_handled = true;
            };
            DropHandler handler;
            handler._can_drop = [this](const DragPayload &payload) -> bool
            {
                return IsWorldOutlineEntityDrag(payload) || CanAcceptAssetDrag(payload);
            };
            handler._on_drop = [this](const DragPayload &payload, f32 x, f32 y)
            {
                if (CanAcceptAssetDrag(payload))
                {
                    ShowAssetTransferDialog(payload, _current_path, {x, y});
                    return;
                }
                if (payload._type != EDragType::kTreeItem || payload._data == nullptr)
                    return;
                const auto *tree_payload = static_cast<const TreeViewDragPayload *>(payload._data);
                if (tree_payload != nullptr && CreatePrefabAsset(static_cast<ECS::Entity>(tree_payload->_item), _current_path))
                    _content_dirty = true;
            };
            _icon_area->SetDropHandler(handler);
            const auto file_drop_handler = [this](UI::UIEvent &e) { HandleFileDrop(e); };
            _content_root->OnFileDrop() += file_drop_handler;
            _right->OnFileDrop() += file_drop_handler;
            _icon_area->OnFileDrop() += file_drop_handler;
            _icon_content->OnFileDrop() += file_drop_handler;

            _import_controller.SetOnImported([this]() { _content_dirty = true; });
        }

        AssetBrowser::~AssetBrowser()
        {
            AL_DELETE(_directory_tree_data_source);
        }

        void AssetBrowser::HandleShortcuts()
        {
            if (!IsFocus() || (_search_input != nullptr && _search_input->IsEditing()))
                return;

            const bool control_down = IsKeyDownNow(EKey::kCONTROL) || IsKeyDownNow(EKey::kLCONTROL) ||
                                      IsKeyDownNow(EKey::kRCONTROL);
            if (control_down && Input::IsKeyJustPressed(EKey::kC))
            {
                CopySelectionToClipboard();
                return;
            }
            if (control_down && Input::IsKeyJustPressed(EKey::kV))
            {
                PasteClipboard();
                return;
            }
            if (Input::IsKeyJustPressed(EKey::kDELETE))
            {
                ShowDeleteSelectionConfirm(Input::GetGlobalMousePos());
                return;
            }
            if (!Input::IsKeyJustPressed(EKey::kF2))
                return;

            if (!_selected_asset.IsEmpty())
                BeginAssetRename(_selected_asset, _selected_item_root, _selected_item_text);
            else if (!_selected_folder_path.empty())
                BeginFolderRename(_selected_folder_path, _selected_item_root, _selected_item_text);
        }

        void AssetBrowser::NavigateToPath(const fs::path &path)
        {
            if (path.empty() || !fs::exists(path) || !fs::is_directory(path))
                return;

            fs::path target_path = path;
            if (!_content.FindRoot(target_path).has_value())
            {
                auto roots = _content.GetRoots();
                target_path = roots.empty() ? fs::path(AssetSystem::Get().EngineResRootPath()) : roots.front()._sys_path;
            }

            _current_path = target_path;
            _directory_selection_dirty = true;
            LOG_INFO("AssetBrowser: navigate to {}", _current_path.string());
            _content_dirty = true;
            _layout_dirty = true;
        }

        void AssetBrowser::RefreshDirectoryTree()
        {
            CpuDiagnosticScope diagnostic_scope("editor.asset_browser_refresh_tree");
            PROFILE_BLOCK_CPU("editor.asset_browser_refresh_tree");
            if (_directory_tree == nullptr || _directory_tree_data_source == nullptr)
                return;

            _directory_tree_data_source->Rebuild();
            _directory_tree->Refresh();
            const UI::TreeItemId current_item = _directory_tree_data_source->FindItemByPath(_current_path);
            if (current_item != UI::kInvalidTreeItemId)
            {
                _directory_tree->ExpandParents(current_item);
                _directory_tree->SetExpanded(current_item, true);
                _directory_tree->SetSelectedItem(current_item, false);
            }
            _directory_tree_dirty = false;
            _directory_selection_dirty = false;
        }

        void AssetBrowser::RefreshContent()
        {
            CpuDiagnosticScope diagnostic_scope("editor.asset_browser_refresh_content");
            PROFILE_BLOCK_CPU("editor.asset_browser_refresh_content");
            if (!fs::exists(_current_path))
            {
                _content_dirty = false;
                return;
            }

            const auto entries = _content.Query(_current_path, _search_text);
            CpuDiagnosticCollector::Count("editor.asset_browser_entries", entries.size());

            _visible_entries.clear();
            _icon_content->ClearChildren();
            ClearSelection();

            for (const auto &entry: entries)
            {
                _visible_entries.push_back(entry);
                if (entry._type == AssetBrowserEntry::EType::kAsset && IsAssetExpanded(entry._record._guid))
                {
                    const auto sub_assets = _content.GetSubAssets(entry._record);
                    _visible_entries.insert(_visible_entries.end(), sub_assets.begin(), sub_assets.end());
                }
            }

            for (const auto &entry: _visible_entries)
            {
                if (entry._type == AssetBrowserEntry::EType::kFolder)
                    CreateFolderWidget(entry);
                else if (entry._type == AssetBrowserEntry::EType::kSubAsset)
                    CreateSubAssetWidget(entry);
                else
                    CreateAssetWidget(entry);
            }

            UpdatePathButtons();
            UpdateSelectedPathDisplay();

            _content_dirty = false;
            _layout_dirty = true;
        }

        std::tuple<Ref<UI::UIElement>, UI::Image *, UI::Text *> AssetBrowser::CreateEntryWidgetRoot(const String &display_name,
                                                                                                     bool is_sub_asset)
        {
            Ref<UI::UIElement> root;
            auto border = MakeRef<UI::Border>();
            border->Thickness(0.0f);
            border->GetStyleOverride().SetBorderWidth(0.0f);
            border->GetStyleOverride().SetBorderColor(Colors::kTransparent);
            UI::UIBrush transparent_brush;
            transparent_brush._type = UI::EUIBrushType::kColor;
            transparent_brush._tint = Colors::kTransparent;
            border->GetStyleOverride().SetBackground(transparent_brush);
            auto canvas = MakeRef<UI::Canvas>();
            border->AddChild(canvas);
            canvas->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            UI::Image *icon = nullptr;
            UI::Text *text = nullptr;
            if (_is_list_view)
            {
                auto hb = MakeRef<UI::HorizontalBox>();
                hb->SetPadding(UI::Padding(2.0f));
                hb->InvalidateLayout();
                icon = hb->AddChild<UI::Image>();
                icon->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                        .Size({kListIconSize, kListIconSize}).Margin({2.0f, 1.0f, 4.0f, 1.0f});
                text = hb->AddChild<UI::Text>();
                text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                        .Size({0.0f, kListRowHeight}).FillRate(1.0f).CrossAlignment(UI::EAlignment::kFill);
                text->_horizontal_align = UI::EAlignment::kLeft;
                text->SetPadding(UI::Padding(kListTextLeftPadding + (is_sub_asset ? 12.0f : 0.0f), 0.0f,
                                             kListTextLeftPadding, 0.0f));
                canvas->AddChild(hb);
            }
            else
            {
                auto vb = MakeRef<UI::VerticalBox>();
                vb->SetPadding(UI::Padding(kIconCellPadding));
                vb->InvalidateLayout();
                icon = vb->AddChild<AssetTileImage>();
                icon->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                        .Size({_icon_size, _icon_size}).CrossAlignment(UI::EAlignment::kCenter);
                text = vb->AddChild<AssetNameText>();
                text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                        .Size({kIconCellMinWidth, kIconLabelHeight}).CrossAlignment(UI::EAlignment::kCenter);
                text->_horizontal_align = UI::EAlignment::kCenter;
                canvas->AddChild(vb);
            }
            root = border;
            root->Name(display_name);
            text->Name(display_name);
            text->SetText(display_name);
            text->_color = g_editor_ui_theme._colors._text_primary;
            text->_vertical_align = UI::EAlignment::kCenter;
            if (!_is_list_view)
                text->SetPadding(UI::Padding(kListTextLeftPadding, 0.0f, kListTextLeftPadding, 0.0f));
            text->InvalidateLayout();
            text->FontSize(10.5f);
            return std::make_tuple(root, icon, text);
        }

        void AssetBrowser::CreateFolderWidget(const AssetBrowserEntry &entry)
        {
            const auto folder_icon =
                    AssetSystem::Get().GetHandle<Texture2D>(EnginePath::kEngineIconPath + "folder.alasset").ResolveMutableSnapshot();
            auto [vb, icon, text] = CreateEntryWidgetRoot(entry._display_name);
            icon->Name(entry._display_name);
            icon->SetTexture(folder_icon.get());
            if (!_is_list_view) static_cast<AssetTileImage *>(icon)->_folder = true;
            const fs::path item_path = entry._sys_path;
            const WString folder_sys_path = item_path.wstring();
            const u32 entry_index = static_cast<u32>(&entry - _visible_entries.data());
            vb->OnMouseDown() += [this, folder_sys_path, item_path, entry_index, item_root = vb.get(), item_text = text](UI::UIEvent &e)
            {
                const bool is_right_button = e._key_code == EKey::kRBUTTON;
                if (!is_right_button || !IsSelected(item_path))
                    SelectFolder(item_path, entry_index, item_root, item_text, !is_right_button);
                if (!is_right_button)
                    return;
                ShowFolderContextMenu(folder_sys_path, e._mouse_position, item_root, item_text);
                e._is_handled = true;
            };
            vb->OnMouseEnter() += [this, item_root = vb.get()](UI::UIEvent &e)
            {
                _hover_item = item_root;
                UpdateEntryVisual(item_root, true);
            };
            vb->OnMouseExit() += [this, item_root = vb.get()](UI::UIEvent &e)
            {
                if (_hover_item == item_root)
                {
                    _hover_item = nullptr;
                    UpdateEntryVisual(item_root, false);
                }
            };
            icon->OnMouseDoubleClick() += [this, item_path](UI::UIEvent &e)
            {
                NavigateToPath(item_path);
            };
            DropHandler folder_drop_handler;
            folder_drop_handler._can_drop = [this](const DragPayload &payload)
            {
                return IsWorldOutlineEntityDrag(payload) || CanAcceptAssetDrag(payload);
            };
            folder_drop_handler._on_drop = [this, item_path](const DragPayload &payload, f32 x, f32 y)
            {
                if (CanAcceptAssetDrag(payload))
                {
                    ShowAssetTransferDialog(payload, item_path, {x, y});
                    return;
                }
                if (payload._type != EDragType::kTreeItem || payload._data == nullptr)
                    return;
                const auto *tree_payload = static_cast<const TreeViewDragPayload *>(payload._data);
                if (tree_payload != nullptr && CreatePrefabAsset(static_cast<ECS::Entity>(tree_payload->_item), item_path))
                    _content_dirty = true;
            };
            vb->SetDropHandler(folder_drop_handler);
            _icon_content->AddChild(vb);
        }

        void AssetBrowser::CreateAssetWidget(const AssetBrowserEntry &entry)
        {
            const AssetRecord record = entry._record;
            const Guid guid = record._guid;
            if (guid.IsEmpty())
            {
                return;
            }
            const String display_name = entry._display_name;
            const fs::path asset_sys_path = entry._sys_path;
            auto [vb, icon, text] = CreateEntryWidgetRoot(display_name);
            const u32 entry_index = static_cast<u32>(&entry - _visible_entries.data());
            const Ref<Object> object = AssetSystem::Get().GetHandle<Object>(guid).ResolveMutableSnapshot();
            Color tint = object ? Colors::kWhite : Colors::kGray;
            icon->Name(record._name);
            icon->_tint_color = tint;
            vb->OnMouseDown() += [this, guid, asset_sys_path, entry_index, item_root = vb.get(), item_text = text](UI::UIEvent &e)
            {
                Guid asset = guid;
                if (!AssetSystem::Get().Database().Find(asset))
                {
                    return;
                }
                const bool is_right_button = e._key_code == EKey::kRBUTTON;
                if (!is_right_button || !IsSelected(asset_sys_path))
                    SelectAsset(asset, entry_index, item_root, item_text, !is_right_button);
                if (!is_right_button)
                    return;
                ShowAssetContextMenu(asset, asset_sys_path, e._mouse_position, item_root, item_text);
                e._is_handled = true;
            };
            if (record._type == VfxAsset::StaticType())
            {
                static_cast<AssetTileImage *>(icon)->_asset_icon = EEditorIcon::Particles;
            }
            else
            {
                icon->SetTexture(AssetTypeRegistry::Get().GetIcon(guid, record._type, object));
            }
            if (!_content.GetSubAssets(record).empty())
            {
                auto *canvas = vb->ChildAt(0u)->As<UI::Canvas>();
                AddSubAssetToggle(canvas, _is_list_view, IsAssetExpanded(guid), [this, guid]()
                {
                    ToggleAssetExpanded(guid);
                });
            }
            vb->OnMouseEnter() += [this, item_root = vb.get()](UI::UIEvent &e)
            {
                _hover_item = item_root;
                UpdateEntryVisual(item_root, true);
            };
            vb->OnMouseExit() += [this, item_root = vb.get()](UI::UIEvent &e)
            {
                if (_hover_item == item_root)
                {
                    _hover_item = nullptr;
                    UpdateEntryVisual(item_root, false);
                }
            };
            const auto open_asset_on_double_click = [this, guid](UI::UIEvent &)
            {
                OpenAsset(guid);
            };
            icon->OnMouseDoubleClick() += open_asset_on_double_click;
            text->OnMouseDoubleClick() += open_asset_on_double_click;
            _icon_content->AddChild(vb);
            {
                icon->OnMouseDown() += [this, guid](UI::UIEvent &e)
                {
                    if (e._key_code != EKey::kLBUTTON)
                        return;
                    _drag_source_guid = guid;
                    _is_dragging = false;
                    _drag_start_pos = e._mouse_position;
                };
                icon->OnMouseMove() += [this, guid, display_name](UI::UIEvent &e)
                {
                    if (_drag_source_guid != guid ||
                        !Input::IsKeyDown(EKey::kLBUTTON) || _is_dragging)
                    {
                        return;
                    }
                    Guid asset = guid;
                    if (!AssetSystem::Get().Database().Find(asset))
                    {
                        return;
                    }
                    f32 dist = Magnitude(e._mouse_position - _drag_start_pos);
                    if (dist > kDragThreshold)
                    {
                        _is_dragging = true;
                        BeginAssetDrag(asset, display_name);
                    }
                };
                icon->OnMouseUp() += [this, guid](UI::UIEvent &)
                {
                    if (_drag_source_guid != guid)
                    {
                        return;
                    }
                    _drag_source_guid = Guid::EmptyGuid();
                    _is_dragging = false;
                };
            }
        }

        void AssetBrowser::CreateSubAssetWidget(const AssetBrowserEntry &entry)
        {
            const Guid owner_guid = entry._record._sub_asset ? entry._record._sub_asset->_owner_guid : Guid::EmptyGuid();
            if (owner_guid.IsEmpty() || entry._sub_asset_guid.IsEmpty())
            {
                return;
            }

            auto [root, icon, text] = CreateEntryWidgetRoot(entry._display_name, true);
            const u32 entry_index = static_cast<u32>(&entry - _visible_entries.data());
            const Ref<Object> sub_asset_object = AssetSystem::Get().GetHandle<Object>(entry._sub_asset_guid).ResolveMutableSnapshot();
            const Type *sub_asset_type = sub_asset_object != nullptr ? sub_asset_object->GetType() : entry._sub_asset_type;
            icon->Name(entry._display_name);
            icon->_tint_color = Colors::kWhite;
            icon->SetTexture(AssetTypeRegistry::Get().GetIcon(entry._sub_asset_guid, sub_asset_type, sub_asset_object));
            root->OnMouseDown() += [this, entry, entry_index, item_root = root.get(), item_text = text](UI::UIEvent &e)
            {
                const bool is_right_button = e._key_code == EKey::kRBUTTON;
                if (!is_right_button || !IsSelected(entry._sys_path, entry._sub_asset_guid))
                    SelectSubAsset(entry, entry_index, item_root, item_text, !is_right_button);
                if (!is_right_button)
                    return;
                Guid owner = entry._record._sub_asset->_owner_guid;
                ShowAssetContextMenu(owner, entry._sys_path, e._mouse_position, item_root, item_text);
                e._is_handled = true;
            };
            root->OnMouseEnter() += [this, item_root = root.get()](UI::UIEvent &e)
            {
                _hover_item = item_root;
                UpdateEntryVisual(item_root, true);
            };
            root->OnMouseExit() += [this, item_root = root.get()](UI::UIEvent &e)
            {
                if (_hover_item == item_root)
                {
                    _hover_item = nullptr;
                    UpdateEntryVisual(item_root, false);
                }
            };
            icon->OnMouseDoubleClick() += [this, owner_guid](UI::UIEvent &e)
            {
                OpenAsset(owner_guid);
                e._is_handled = true;
            };
            _icon_content->AddChild(root);
        }

        void AssetBrowser::SelectFolder(const fs::path &path, u32 index, UI::UIElement *root, UI::Text *text, bool preserve_modifiers)
        {
            SelectEntry(path, Guid::EmptyGuid(), index, root, text, Guid::EmptyGuid(), preserve_modifiers);
        }

        void AssetBrowser::SelectAsset(Guid asset, u32 index, UI::UIElement *root, UI::Text *text, bool preserve_modifiers)
        {
            if (AssetSystem::Get().Database().Find(asset))
                SelectEntry(fs::path(AssetSystem::GetResSysPath(AssetSystem::Get().Database().Find(asset)->_uri)), asset, index, root, text,
                            Guid::EmptyGuid(), preserve_modifiers);
        }

        void AssetBrowser::SelectSubAsset(const AssetBrowserEntry &entry, u32 index, UI::UIElement *root, UI::Text *text,
                                          bool preserve_modifiers)
        {
            const Guid owner_guid = entry._record._sub_asset ? entry._record._sub_asset->_owner_guid : entry._record._guid;
            SelectEntry(entry._sys_path, owner_guid, index, root, text, entry._sub_asset_guid, preserve_modifiers);
        }

        bool AssetBrowser::IsSelected(const fs::path &path, const Guid &sub_asset_guid) const
        {
            return std::any_of(_selected_entries.begin(), _selected_entries.end(), [&path, &sub_asset_guid](const SelectedEntry &entry)
            {
                return entry._path == path && entry._sub_asset_guid == sub_asset_guid;
            });
        }

        void AssetBrowser::UpdateEntryVisual(UI::UIElement *root, bool is_hovered)
        {
            auto *border = root != nullptr ? root->As<UI::Border>() : nullptr;
            if (border == nullptr)
                return;

            const bool is_selected = std::any_of(_selected_entries.begin(), _selected_entries.end(), [root](const SelectedEntry &entry)
            {
                return entry._root == root;
            });
            const auto &colors = g_editor_ui_theme._colors;
            if (!_is_list_view)
            {
                auto *canvas = root->ChildAt(0u);
                auto *tile = canvas != nullptr ? canvas->ChildAt(0u) : nullptr;
                if (tile != nullptr && tile->ChildAt(0u) != nullptr)
                {
                    auto *image = static_cast<AssetTileImage *>(tile->ChildAt(0u));
                    image->_selected = is_selected;
                    image->_hovered = is_hovered;
                    image->InvalidatePaint();
                    auto *label = tile->ChildAt(1u)->As<UI::Text>();
                    UI::UIBrush label_background;
                    label_background._type = UI::EUIBrushType::kColor;
                    label_background._tint = is_selected ? colors._accent : Colors::kTransparent;
                    label->GetStyleOverride().SetBackground(label_background);
                    label->GetStyleOverride().SetCornerRadius(4.0f);
                    label->GetStyleOverride().SetContentColor(is_selected ? Colors::kWhite : colors._text_primary);
                    label->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
                }
                border->GetStyleOverride().SetBorderWidth(0.0f);
                border->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
                return;
            }
            Color background = Colors::kTransparent;
            if (is_selected)
                background = colors._surface_pressed;
            else if (is_hovered)
                background = colors._surface_hovered;
            border->GetStyleOverride().SetBorderColor(is_selected ? colors._accent : Colors::kTransparent);
            border->GetStyleOverride().SetBorderWidth(is_selected ? 1.0f : 0.0f);
            border->GetStyleOverride().SetCornerRadius(8.0f);

            UI::UIBrush brush;
            brush._type = UI::EUIBrushType::kColor;
            brush._tint = background;
            border->GetStyleOverride().SetBackground(brush);
            border->InvalidateStyle(UI::EStyleInvalidation::kPaintOnly);
        }

        void AssetBrowser::SetListView(bool enabled)
        {
            if (_is_list_view == enabled)
                return;
            _is_list_view = enabled;
            _content_dirty = true;
            UpdateViewModeButtons();
        }

        void AssetBrowser::UpdateViewModeButtons()
        {
            const auto &colors = g_editor_ui_theme._colors;
            const auto apply_style = [&colors](UI::Button *button, bool active)
            {
                if (button == nullptr)
                    return;
                const auto make_visual = [&colors](const Color &background)
                {
                    UI::UIControlVisual visual;
                    visual._background._type = UI::EUIBrushType::kColor;
                    visual._background._tint = background;
                    visual._content_color = colors._text_primary;
                    visual._border_color = Colors::kTransparent;
                    visual._border_width = Vector4f::kZero;
                    visual._corner_radius = Vector4f(4.0f);
                    return visual;
                };
                auto &style = button->GetStyleOverride();
                style._normal = make_visual(active ? colors._surface_hovered : Colors::kTransparent);
                style._hovered = make_visual(colors._surface_hovered);
                style._pressed = make_visual(colors._surface_hovered);
                style._focused = style._normal;
                style._padding = Padding(4.0f, 0.0f, 4.0f, 0.0f);
                style._min_size = Vector2f(0.0f, 22.0f);
                style._font_size = 10.0f;
                style._override_mask = (u32)EUIButtonStyleOverride::kNormal | (u32)EUIButtonStyleOverride::kHovered |
                                       (u32)EUIButtonStyleOverride::kPressed | (u32)EUIButtonStyleOverride::kFocused |
                                       (u32)EUIButtonStyleOverride::kPadding | (u32)EUIButtonStyleOverride::kMinSize |
                                       (u32)EUIButtonStyleOverride::kFontSize;
                button->InvalidateStyle();
            };
            apply_style(_grid_view_button, !_is_list_view);
            apply_style(_list_view_button, _is_list_view);
        }
        void AssetBrowser::UpdateSelectionVisuals()
        {
            if (_icon_content == nullptr)
                return;
            for (u32 i = 0u; i < static_cast<u32>(_icon_content->GetChildren().size()); ++i)
            {
                UI::UIElement *root = _icon_content->ChildAt(i);
                UpdateEntryVisual(root, root == _hover_item);
            }
        }

        void AssetBrowser::SyncPrimarySelection()
        {
            _selected_item_root = nullptr;
            _selected_item_text = nullptr;
            _selected_asset = Guid::EmptyGuid();
            _selected_folder_path.clear();
            if (_selected_entries.empty())
            {
                UpdateSelectedPathDisplay();
                return;
            }

            const SelectedEntry *primary = &_selected_entries.back();
            if (_selection_anchor >= 0 && _selection_anchor < static_cast<i32>(_visible_entries.size()))
            {
                const fs::path anchor_path = _visible_entries[_selection_anchor]._sys_path;
                const Guid anchor_sub_asset_guid = _visible_entries[_selection_anchor]._sub_asset_guid;
                for (const auto &entry: _selected_entries)
                {
                    if (entry._path == anchor_path && entry._sub_asset_guid == anchor_sub_asset_guid)
                    {
                        primary = &entry;
                        break;
                    }
                }
            }
            _selected_item_root = primary->_root;
            _selected_item_text = primary->_text;
            _selected_asset = primary->_asset;
            if (_selected_asset.IsEmpty())
                _selected_folder_path = primary->_path.wstring();
            UpdateSelectedPathDisplay();
        }

        void AssetBrowser::SelectEntry(const fs::path &path, Guid asset, u32 index, UI::UIElement *root, UI::Text *text,
                                       const Guid &sub_asset_guid, bool preserve_modifiers)
        {
            const bool control_down = IsKeyDownNow(EKey::kCONTROL) || IsKeyDownNow(EKey::kLCONTROL) ||
                                      IsKeyDownNow(EKey::kRCONTROL);
            const bool shift_down = IsKeyDownNow(EKey::kSHIFT) || IsKeyDownNow(EKey::kLSHIFT) ||
                                    IsKeyDownNow(EKey::kRSHIFT);
            const bool use_control = preserve_modifiers && control_down;
            const bool use_shift = preserve_modifiers && shift_down;
            auto make_entry = [this](u32 entry_index)
            {
                SelectedEntry selected;
                selected._path = _visible_entries[entry_index]._sys_path;
                const AssetRecord &record = _visible_entries[entry_index]._record;
                if (!record._guid.IsEmpty())
                {
                    selected._asset = record._sub_asset ? record._sub_asset->_owner_guid : record._guid;
                }
                selected._sub_asset_guid = _visible_entries[entry_index]._sub_asset_guid;
                selected._root = _icon_content->ChildAt(entry_index);
                selected._text = GetEntryText(selected._root);
                return selected;
            };

            if (use_shift && _selection_anchor >= 0 && _selection_anchor < static_cast<i32>(_visible_entries.size()))
            {
                if (!use_control)
                    _selected_entries.clear();
                const u32 begin = std::min(static_cast<u32>(_selection_anchor), index);
                const u32 end = std::max(static_cast<u32>(_selection_anchor), index);
                for (u32 i = begin; i <= end; ++i)
                {
                    if (!IsSelected(_visible_entries[i]._sys_path, _visible_entries[i]._sub_asset_guid))
                        _selected_entries.push_back(make_entry(i));
                }
            }
            else if (use_control)
            {
                auto it = std::find_if(_selected_entries.begin(), _selected_entries.end(), [&path, &sub_asset_guid](const SelectedEntry &entry)
                {
                    return entry._path == path && entry._sub_asset_guid == sub_asset_guid;
                });
                if (it != _selected_entries.end())
                    _selected_entries.erase(it);
                else
                    _selected_entries.push_back({path, asset, sub_asset_guid, root, text});
                _selection_anchor = static_cast<i32>(index);
            }
            else
            {
                _selected_entries.clear();
                _selected_entries.push_back({path, asset, sub_asset_guid, root, text});
                _selection_anchor = static_cast<i32>(index);
            }

            SyncPrimarySelection();
            UpdateSelectionVisuals();
        }

        bool AssetBrowser::IsAssetExpanded(const Guid &guid) const
        {
            return !guid.IsEmpty() && std::find(_expanded_asset_guids.begin(), _expanded_asset_guids.end(), guid) != _expanded_asset_guids.end();
        }

        void AssetBrowser::ToggleAssetExpanded(const Guid &guid)
        {
            if (guid.IsEmpty())
            {
                return;
            }
            auto it = std::find(_expanded_asset_guids.begin(), _expanded_asset_guids.end(), guid);
            if (it == _expanded_asset_guids.end())
                _expanded_asset_guids.push_back(guid);
            else
                _expanded_asset_guids.erase(it);
            _content_dirty = true;
        }

        void AssetBrowser::ClearSelection()
        {
            _selected_entries.clear();
            _selection_anchor = -1;
            _selected_item_root = nullptr;
            _selected_item_text = nullptr;
            _selected_asset = Guid::EmptyGuid();
            _selected_folder_path.clear();
            UpdateSelectedPathDisplay();
        }

        void AssetBrowser::UpdateSelectedPathDisplay()
        {
            if (_asset_count_label)
                _asset_count_label->SetText(std::format("{} items | {} selected", _visible_entries.size(), _selected_entries.size()));
            if (_selected_path_title == nullptr)
                return;
            if (_selected_entries.empty())
            {
                _selected_path_title->SetText("");
                return;
            }

            const SelectedEntry &first = _selected_entries.front();
            String path;
            if (const auto record = AssetSystem::Get().Database().Find(first._asset))
                path = FormatLogicalAssetPath(record->_uri);
            else
                path = _content.GetAssetDirectory(first._path);
            if (_selected_entries.size() > 1u)
                path += "...";
            _selected_path_title->SetText(path);
        }

        Vector<Guid> AssetBrowser::GetSelectedAssets() const
        {
            Vector<Guid> assets;
            for (const auto &entry: _selected_entries)
            {
                if (AssetSystem::Get().Database().Find(entry._asset) && std::find(assets.begin(), assets.end(), entry._asset) == assets.end())
                    assets.push_back(entry._asset);
            }
            return assets;
        }

        Vector<Guid> AssetBrowser::GetDraggedAssets(const UI::DragPayload &payload) const
        {
            if (payload._type == UI::EDragType::kFile && payload._data == nullptr)
                return {};
            if (payload._type == UI::EDragType::kFile)
            {
                if (payload._data != &_asset_drag_data)
                    return {};
                const auto *drag_data = static_cast<const AssetDragData *>(payload._data);
                return drag_data != nullptr ? drag_data->_assets : Vector<Guid>();
            }
            if (payload._type == UI::EDragType::kMesh || payload._type == UI::EDragType::kScript ||
                payload._type == UI::EDragType::kPrefab || payload._type == UI::EDragType::kTexture ||
                payload._type == UI::EDragType::kMaterial || payload._type == UI::EDragType::kAsset ||
                payload._type == UI::EDragType::kAnimation)
                return payload._asset_guid.IsEmpty() ? Vector<Guid>{} : Vector<Guid>{payload._asset_guid};
            return {};
        }

        bool AssetBrowser::CanAcceptAssetDrag(const UI::DragPayload &payload) const
        {
            const Vector<Guid> assets = GetDraggedAssets(payload);
            return !assets.empty() && std::all_of(assets.begin(), assets.end(), [](Guid asset) { return AssetSystem::Get().Database().Find(asset).has_value(); });
        }

        void AssetBrowser::ShowAssetTransferDialog(const UI::DragPayload &payload, const fs::path &target_directory, Vector2f popup_pos)
        {
            const Vector<Guid> assets = GetDraggedAssets(payload);
            if (assets.empty() || !fs::is_directory(target_directory) || !AssetSystem::Get().Database().Find(assets.front()))
                return;

            const String operation_text = assets.size() == 1u ? AssetSystem::Get().Database().Find(assets.front())->_name : std::format("{} assets", assets.size());
            EditorPopup::ShowDialogAt(popup_pos, "AssetTransferPrompt", "Move or Copy Asset", {300.0f, 128.0f},
                                      [operation_text](UI::VerticalBox *content, UI::Text *)
                                      {
                                          auto *message = content->AddChild<UI::Text>(std::format("Transfer {} to this folder?", operation_text));
                                          message->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
                                          message->_horizontal_align = UI::EAlignment::kCenter;
                                          message->_vertical_align = UI::EAlignment::kCenter;
                                      },
                                      {
                                          {"Move", [this, assets, target_directory]() -> std::optional<String>
                                          {
                                              if (!_operations.MoveAssets(assets, target_directory))
                                                  return String("Move failed.");
                                              _content_dirty = true;
                                              _directory_tree_dirty = true;
                                              return std::nullopt;
                                          }},
                                          {"Copy", [this, assets, target_directory]() -> std::optional<String>
                                          {
                                              if (!_operations.CopyAssets(assets, target_directory))
                                                  return String("Copy failed.");
                                              _content_dirty = true;
                                              return std::nullopt;
                                          }},
                                          {"Cancel", []() -> std::optional<String> { return std::nullopt; }}
                                      });
        }

        void AssetBrowser::BeginAssetDrag(Guid asset, const String &display_name)
        {
            _asset_drag_data._assets = GetSelectedAssets();
            if (_asset_drag_data._assets.empty() && AssetSystem::Get().Database().Find(asset))
                _asset_drag_data._assets.push_back(asset);
            if (_asset_drag_data._assets.empty())
                return;
            UI::DragPayload payload{UI::EDragType::kFile, &_asset_drag_data};
            if (_asset_drag_data._assets.size() == 1u)
            {
                const auto record = AssetSystem::Get().Database().Find(_asset_drag_data._assets.front());
                if (!record)
                    return;
                payload._asset_guid = record->_guid;
                const Type *type = record->_type;
                if (type == StaticClass<Render::Mesh>() || type == StaticClass<Render::SkeletonMesh>())
                    payload._type = UI::EDragType::kMesh;
                else if (type == ScriptAsset::StaticType())
                    payload._type = UI::EDragType::kScript;
                else if (type == PrefabAssetDocument::StaticType())
                    payload._type = UI::EDragType::kPrefab;
                else if (type == Render::Texture2D::StaticType())
                    payload._type = UI::EDragType::kTexture;
                else if (type == Render::Material::StaticType())
                    payload._type = UI::EDragType::kMaterial;
                else if (type == AnimationClip::StaticType() || type == AnimationControllerAsset::StaticType())
                    payload._type = UI::EDragType::kAnimation;
                else
                    payload._type = UI::EDragType::kAsset;
            }
            UI::DragDropManager::Get().BeginDrag(payload, display_name);
        }

        void AssetBrowser::CopySelectionToClipboard()
        {
            _clipboard_assets = GetSelectedAssets();
        }

        void AssetBrowser::PasteClipboard()
        {
            if (_clipboard_assets.empty() || !_operations.CopyAssets(_clipboard_assets, _current_path))
                return;
            _content_dirty = true;
        }

        void AssetBrowser::RefreshContentLayout()
        {
            const Vector2f parent_size = _icon_area->GetViewportSize();
            const f32 cell_width = _is_list_view ? parent_size.x : std::max(kIconCellMinWidth, _icon_size + kIconCellPadding * 2.0f + kIconCellGap);
            const f32 icon_draw_size = _is_list_view ? kListIconSize : std::max(1.0f, _icon_size);
            const f32 cell_height = _is_list_view ? kListRowHeight : icon_draw_size + kIconLabelHeight + kIconCellPadding * 2.0f;
            f32 x = 0.0f;
            f32 y = 0.0f;
            u32 num_per_row = _is_list_view ? 1u : (u32) (parent_size.x / cell_width);
            if (num_per_row == 0u)
                num_per_row = 1u;
            for (u32 i = 0; i < (u32) _icon_content->GetChildren().size(); i++)
            {
                auto child = _icon_content->ChildAt(i);
                child->GetSlotAs<UI::CanvasSlot>().Position({x, y}).Size({cell_width, cell_height});
                auto canvas = child->ChildAt(0u) != nullptr ? child->ChildAt(0u)->As<UI::Canvas>() : nullptr;
                if (canvas == nullptr || canvas->ChildAt(0u) == nullptr)
                    continue;

                auto content = canvas->ChildAt(0u);
                const bool has_toggle = canvas->GetChildren().size() > 1u;
                const f32 toggle_space = _is_list_view && has_toggle ? 20.0f : 0.0f;
                const f32 label_width = _is_list_view ? std::max(0.0f, parent_size.x - kListIconSize -
                                                                    kListTextLeftPadding * 2.0f - 12.0f - toggle_space) :
                                                         std::max(0.0f, cell_width - kIconCellPadding * 2.0f);
                content->GetSlotAs<UI::CanvasSlot>().Position({toggle_space, 0.0f})
                    .Size({std::max(0.0f, cell_width - toggle_space), cell_height});
                if (has_toggle)
                {
                    auto toggle = canvas->ChildAt(1u);
                    const f32 toggle_x = _is_list_view ? 0.0f : std::max(0.0f, cell_width - 20.0f);
                    toggle->GetSlotAs<UI::CanvasSlot>().Position({toggle_x,
                                                                   std::max(0.0f, (cell_height - 18.0f) * 0.5f)}).Size({18.0f, 18.0f});
                }
                if (_is_list_view)
                {
                    if (auto row = content->As<UI::HorizontalBox>(); row != nullptr)
                    {
                        if (auto icon = row->ChildAt(0u); icon != nullptr)
                            icon->GetSlotAs<UI::LinearSlot>().Size({icon_draw_size, icon_draw_size});
                        if (auto text = row->ChildAt(1u)->As<UI::Text>(); text != nullptr)
                        {
                            text->GetSlotAs<UI::LinearSlot>().Size({label_width, kListRowHeight});
                            text->SetText(FitTextToWidth(text->Name(), label_width, text->FontSize()));
                        }
                    }
                }
                else
                {
                    if (auto tile = content->As<UI::VerticalBox>(); tile != nullptr)
                    {
                        if (auto icon = tile->ChildAt(0u); icon != nullptr)
                            icon->GetSlotAs<UI::LinearSlot>().Size({icon_draw_size, icon_draw_size});
                        if (auto text = tile->ChildAt(1u)->As<UI::Text>(); text != nullptr)
                        {
                            const f32 text_width = std::min(label_width,
                                UI::TextRenderer::CalculateTextSize(text->Name(), text->FontSize()).x + kListTextLeftPadding * 2.0f);
                            text->GetSlotAs<UI::LinearSlot>().Size({text_width, kIconLabelHeight});
                            text->SetText(FitTextToWidth(text->Name(), text_width - kListTextLeftPadding * 2.0f, text->FontSize()));
                        }
                    }
                }
                if ((i + 1) % num_per_row == 0)
                {
                    x = 0.0f;
                    y += cell_height;
                }
                else
                {
                    x += cell_width;
                }
            }
            _layout_dirty = false;
        }

        void AssetBrowser::UpdatePathButtons()
        {
            if (_path_bar == nullptr)
                return;

            _path_bar->ClearChildren();
            _path_title = nullptr;
            const auto root = _content.FindRoot(_current_path);
            if (!root.has_value())
            {
                _path_title = _path_bar->AddChild<UI::Text>(_current_path.string());
                _path_title->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 22.0f});
                _path_title->_horizontal_align = EAlignment::kLeft;
                return;
            }

            Vector<std::pair<String, fs::path>> crumbs;
            crumbs.push_back({root->_label, root->_sys_path});
            const String relative_directory = StripLogicalAssetPathScheme(_content.GetAssetDirectory(_current_path));
            if (!relative_directory.empty())
            {
                fs::path walk_path = root->_sys_path;
                for (const auto &part: fs::path(relative_directory))
                {
                    walk_path /= part;
                    crumbs.push_back({part.string(), walk_path});
                }
            }

            if (_toolbar_in_header && crumbs.size() > 1u)
            {
                auto parents = crumbs;
                parents.pop_back();
                auto *ancestors = _path_bar->AddChild<EditorIconButton>(EEditorIcon::More);
                ancestors->Name("AssetBrowserAncestorMenu");
                ancestors->SetStyleId("Editor.IconButton");
                ancestors->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({24.0f, 22.0f});
                ancestors->OnMouseClick() += [this, parents = std::move(parents)](UI::UIEvent &event)
                {
                    Vector<PopupMenuAction> actions;
                    for (const auto &[label, path] : parents)
                        actions.push_back({label, [this, path]() { NavigateToPath(path); }});
                    EditorPopup::ShowActionMenuAt(event._mouse_position, actions);
                    event._is_handled = true;
                };
                const auto current = crumbs.back();
                crumbs = {current};
            }

            for (size_t i = 0u; i < crumbs.size(); ++i)
            {
                auto *button = _path_bar->AddChild<UI::Button>();
                const f32 desired_width = UI::TextRenderer::CalculateTextSize(crumbs[i].first, 12.0f).x + 20.0f;
                const f32 button_width = _toolbar_in_header ? std::clamp(desired_width, 56.0f, 100.0f) :
                                                             std::max(56.0f, desired_width);
                button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({button_width, 22.0f});
                button->SetText(_toolbar_in_header ? FitTextToWidth(crumbs[i].first, button_width - 12.0f, 12.0f) :
                                                    crumbs[i].first);
                if (_toolbar_in_header) button->Name("AssetBrowserCurrentFolder");
                button->SetStyleId("Editor.IconButton");
                button->OnMouseClick() += [this, target_path = crumbs[i].second](UI::UIEvent &e)
                {
                    NavigateToPath(target_path);
                    e._is_handled = true;
                };

                if (i + 1u < crumbs.size())
                {
                    auto *separator = _path_bar->AddChild<UI::Image>();
                    separator->SetTexture(LoadEditorIconAtlas().get());
                    separator->_uv_rect = EditorIconUV(EEditorIcon::ChevronRight);
                    separator->_tint_color = g_editor_ui_theme._colors._text_disabled;
                    separator->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({14.0f, 22.0f});
                    separator->SetInteractiveEnabled(false);
                }
            }
        }

        void AssetBrowser::HandleFileDrop(UI::UIEvent &e)
        {
            if (e._drop_files.empty())
                return;

            _import_controller.QueueFiles(e._drop_files, _current_path, e._mouse_position);
            e._is_handled = true;
        }

        void AssetBrowser::UpdateToolbarPresentation()
        {
            const bool in_header = _is_title_bar_visible && Size().x >= 600.0f;
            const bool wide = Size().x >= 1000.0f;
            const i32 presentation = in_header ? (wide ? 2 : 1) : 0;
            if (_toolbar_presentation == presentation) return;
            _toolbar_presentation = presentation;
            if (_toolbar_in_header != in_header)
            {
                auto *parent = in_header ? static_cast<UI::UIElement *>(_title_actions) : _right;
                parent->AddChild(_navigation_bar);
                parent->AddChild(_view_controls);
                if (!in_header)
                {
                    _right->MoveChild(_navigation_bar.get(), 0u);
                    _right->MoveChild(_view_controls.get(), 1u);
                }
                _toolbar_in_header = in_header;
            }
            SetHeaderActionsVisible(in_header);
            _navigation_bar->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(in_header ? UI::ESizePolicy::kAuto : UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                .Size({0.0f, 24.0f});
            _view_controls->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(in_header ? UI::ESizePolicy::kAuto : UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                .Size({0.0f, 24.0f}).CrossAlignment(UI::EAlignment::kCenter);
            _search_input->SetPlaceholder(in_header ? "Search" : "");
            _search_label->SetVisibility(in_header ? UI::EVisibility::kCollapsed : UI::EVisibility::kVisible);
            _search_button->SetVisibility(in_header ? UI::EVisibility::kVisible : UI::EVisibility::kCollapsed);
            _search_input->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(in_header ? UI::ESizePolicy::kFixed : UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                .Size({in_header ? (wide ? 200.0f : 160.0f) : 0.0f, 22.0f});
            _grid_view_button->GetSlotAs<UI::LinearSlot>().Size({26.0f, 22.0f});
            _list_view_button->GetSlotAs<UI::LinearSlot>().Size({26.0f, 22.0f});
            _icon_size_label->SetVisibility(UI::EVisibility::kVisible);
            _icon_size_slider->GetSlotAs<UI::LinearSlot>().Size({110.0f, 22.0f});
            if (_project_settings_button)
            {
                _project_settings_button->SetText(in_header && wide ? "Project Settings" : "Project");
                _project_settings_button->GetSlotAs<UI::LinearSlot>().Size({in_header && wide ? 98.0f : 64.0f, 22.0f});
            }
            UpdatePathButtons();
        }

        void AssetBrowser::Update(f32 dt)
        {
            DockWindow::Update(dt);
            UpdateToolbarPresentation();
            if (_theme_revision != g_editor_ui_theme.Revision())
            {
                _theme_revision = g_editor_ui_theme.Revision();
                if (_path_title != nullptr) _path_title->_color = g_editor_ui_theme._colors._text_primary;
                for (const auto &child : _path_bar->GetChildren())
                    if (auto *image = dynamic_cast<UI::Image *>(child.get()))
                        image->_tint_color = g_editor_ui_theme._colors._text_disabled;
                if (_selected_path_title != nullptr) _selected_path_title->_color = g_editor_ui_theme._colors._text_disabled;
                if (_search_label != nullptr) _search_label->_color = g_editor_ui_theme._colors._text_disabled;
                if (_icon_size_label != nullptr) _icon_size_label->_color = g_editor_ui_theme._colors._text_disabled;
                if (_asset_count_label != nullptr)
                    _asset_count_label->_color = g_editor_ui_theme._colors._text_disabled;
                for (const auto &child : _icon_content->GetChildren())
                    if (UI::Text *text = GetEntryText(child.get()); text != nullptr) text->_color = g_editor_ui_theme._colors._text_primary;
                UpdateSelectionVisuals();
                UpdateViewModeButtons();
            }

            if (!Input::IsKeyDown(EKey::kLBUTTON))
            {
                _drag_source_guid = Guid::EmptyGuid();
                _is_dragging = false;
            }

            HandleShortcuts();
            AssetTypeRegistry::Get().BeginFrame();
            // Published previews are stable between PreviewRevision changes; live view RTs are not used here.
            _content_widget->SetTextureCacheImageRevision(AssetTypeRegistry::Get().PreviewRevision());

            // 启动时预览可能因为 GPU 资源还没就绪而只能先用静态图标；等它就绪后重建一次，
            // 把图标换成真正的预览（AssetTypeRegistry 在重试成功后会抬高版本号）。
            if (const u32 preview_revision = AssetTypeRegistry::Get().PreviewRevision(); preview_revision != _preview_revision)
            {
                _preview_revision = preview_revision;
                _content_dirty = true;
            }

            if (_directory_tree_dirty)
                RefreshDirectoryTree();
            if (_directory_selection_dirty)
            {
                const auto current_item = _directory_tree_data_source->FindItemByPath(_current_path);
                if (current_item == UI::kInvalidTreeItemId)
                    _directory_tree_dirty = true;
                else
                {
                    _directory_tree->ExpandParents(current_item);
                    _directory_tree->SetExpanded(current_item, true);
                    _directory_tree->SetSelectedItem(current_item, false);
                }
                _directory_selection_dirty = false;
            }


            // 用 ScrollView 真正给 Canvas 的可用视口（有滚动条时要扣掉条宽），
            // 这样列数/省略宽度和实际排布宽度一致；同时滚动条出现/消失也会被发现。
            const Vector2f content_size = _icon_area->GetViewportSize();
            if (content_size.x <= 0.0f || content_size.y <= 0.0f)
                return;

            if (!NearbyEqual(content_size, _last_icon_area_size))
            {
                _last_icon_area_size = content_size;
                _layout_dirty = true;
            }

            if (_content_dirty)
                RefreshContent();

            if (_layout_dirty)
                RefreshContentLayout();
        }

        void AssetBrowser::TickBackground(f32 dt)
        {
            (void) dt;
            _import_controller.Tick();
        }

        void AssetBrowser::OpenAsset(Guid asset)
        {
            if (!AssetSystem::Get().Database().Find(asset))
                return;
            if (AssetEditorRegistry::Get().Open(asset))
                _content_dirty = true;
        }

        void AssetBrowser::BuildCreateAssetActions(Vector<PopupMenuAction> &actions, const fs::path &target_directory, Vector2f popup_pos)
        {
            actions.push_back({"New Folder", [this, popup_pos, target_directory]()
            {
                EditorPopup::ShowTextInputAt(popup_pos, "Create Folder",
                                             _operations.MakeUniqueEntryName(target_directory, "NewFolder", "", true),
                                             [this, target_directory](const String &input) -> std::optional<String>
                                             {
                                                 const String name = TrimNameCopy(input);
                                                 if (auto error = ValidateEntryName(name); error.has_value())
                                                     return error;
                                                 if (!_operations.CreateFolder(target_directory, name))
                                                     return String("Folder already exists.");
                                                 _content_dirty = true;
                                                 _directory_tree_dirty = true;
                                                 return std::nullopt;
                                             });
            }});

            for (const auto &creator: AssetTypeRegistry::Get().Creators())
            {
                if (creator._create_dialog)
                {
                    actions.push_back({creator._menu_name, [this, target_directory, popup_pos, creator]()
                    {
                        creator._create_dialog(target_directory, popup_pos, [this]() { _content_dirty = true; });
                    }});
                }
                else if (creator._create)
                {
                    actions.push_back({creator._menu_name, [this, target_directory, popup_pos, creator]()
                    {
                        EditorPopup::ShowTextInputAt(popup_pos, creator._dialog_title,
                                                     _operations.MakeUniqueEntryName(target_directory, creator._default_name, creator._extension, false),
                                                     [this, target_directory, creator](const String &input) -> std::optional<String>
                                                     {
                                                         const String name = TrimNameCopy(input);
                                                         if (auto error = ValidateEntryName(name); error.has_value())
                                                             return error;
                                                         if (!creator._create(target_directory, name))
                                                             return creator._exists_message;
                                                         _content_dirty = true;
                                                         return std::nullopt;
                                                     });
                    }});
                }
            }
        }

        void AssetBrowser::ShowBlankAreaContextMenu(Vector2f popup_pos)
        {
            Vector<PopupMenuAction> actions;
            Vector<PopupMenuAction> create_actions;
            BuildCreateAssetActions(create_actions, _current_path, popup_pos);
            actions.push_back({"Create", {}, false, std::move(create_actions)});
            if (!_clipboard_assets.empty())
                actions.push_back({"Paste", [this]() { PasteClipboard(); }});
            actions.push_back({"Open in File Explorer", [this]()
            {
                OpenInFileExplorer(_current_path);
            }});
            actions.push_back({"Refresh", [this]() { _content_dirty = true; }});
            EditorPopup::ShowActionMenuAt(popup_pos, actions);
        }

        void AssetBrowser::ShowDeleteSelectionConfirm(Vector2f popup_pos, Guid fallback_asset)
        {
            Vector<Guid> assets = GetSelectedAssets();
            if (assets.empty() && AssetSystem::Get().Database().Find(fallback_asset))
                assets.push_back(fallback_asset);
            if (assets.empty())
                return;

            const String message = assets.size() == 1u ? std::format("Delete asset \"{}\"?", AssetSystem::Get().Database().Find(assets.front())->_name) :
                                                         std::format("Delete {} selected assets?", assets.size());
            EditorPopup::ShowConfirmAt(popup_pos, message, [this, assets]()
            {
                if (_operations.DeleteAssets(assets))
                {
                    ClearSelection();
                    _content_dirty = true;
                }
            });
        }

        void AssetBrowser::ShowFolderContextMenu(const WString &folder_sys_path, Vector2f popup_pos, UI::UIElement *item_root,
                                                 UI::Text *item_text)
        {
            const fs::path folder_path(folder_sys_path);
            const String folder_name = folder_path.filename().string();
            Vector<PopupMenuAction> actions;
            actions.push_back({"Open", [this, folder_sys_path]()
            {
                NavigateToPath(folder_sys_path);
            }});
            actions.push_back({"Open in File Explorer", [this, folder_path]()
            {
                OpenInFileExplorer(folder_path);
            }});
            actions.push_back({"Rename", [this, folder_sys_path, item_root, item_text]()
            {
                BeginFolderRename(folder_sys_path, item_root, item_text);
            }});
            actions.push_back({"Delete", [this, folder_name, folder_path, popup_pos]()
            {
                EditorPopup::ShowConfirmAt(popup_pos, std::format("Delete folder \"{}\"?", folder_name),
                                           [this, folder_path]()
                                           {
                                               if (_operations.DeleteFolder(folder_path))
                                               {
                                                   _content_dirty = true;
                                                   _directory_tree_dirty = true;
                                               }
                                           });
            }, true});
            Vector<PopupMenuAction> create_actions;
            BuildCreateAssetActions(create_actions, folder_path, popup_pos);
            actions.push_back({"Create", {}, false, std::move(create_actions)});
            EditorPopup::ShowActionMenuAt(popup_pos, actions);
        }

        void AssetBrowser::ShowAssetContextMenu(Guid asset, const fs::path &asset_sys_path, Vector2f popup_pos,
                                                UI::UIElement *item_root, UI::Text *item_text)
        {
            if (!AssetSystem::Get().Database().Find(asset))
                return;

            Vector<PopupMenuAction> actions;
            if (AssetEditorRegistry::Get().CanOpen(AssetSystem::Get().Database().Find(asset)->_type))
            {
                actions.push_back({"Open", [this, asset]() { OpenAsset(asset); }});
            }
            actions.push_back({"Open in File Explorer", [this, asset_sys_path]()
            {
                OpenInFileExplorer(asset_sys_path, true);
            }});
            if (AssetSystem::Get().Database().Find(asset)->_type == StaticClass<AudioClip>())
            {
                actions.push_back({"Play Audio", [asset]() { PlayAudioClipAsset(asset); }});
                actions.push_back({"Stop Audio", []() { StopAudioPreview(); }});
            }
            actions.push_back({"Rename", [this, asset, item_root, item_text]()
            {
                BeginAssetRename(asset, item_root, item_text);
            }});
            actions.push_back({"Copy", [this, asset]()
            {
                _clipboard_assets = {asset};
            }});
            actions.push_back({"Delete", [this, asset, popup_pos]()
            {
                ShowDeleteSelectionConfirm(popup_pos, asset);
            }, true});
            EditorPopup::ShowActionMenuAt(popup_pos, actions);
        }

        void AssetBrowser::OpenInFileExplorer(const fs::path &path, bool select_path)
        {
#if AL_PLATFORM_WINDOWS
            if (path.empty())
                return;

            fs::path explorer_path = fs::path(PathUtils::ToPlatformPath(path.wstring()));
            std::error_code path_error;
            if (select_path && !fs::exists(path, path_error))
            {
                if (path_error)
                {
                    LOG_WARNING(L"AssetBrowser: cannot inspect path {}", path.wstring());
                    return;
                }
                explorer_path = path.parent_path();
                select_path = false;
            }
            if (explorer_path.empty())
                return;

            if (select_path)
            {
                const fs::path target_path = explorer_path;
                std::thread([target_path]()
                {
                    const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                    const bool should_uninitialize = com_result == S_OK || com_result == S_FALSE;
                    if (SUCCEEDED(com_result) || com_result == RPC_E_CHANGED_MODE)
                    {
                        PIDLIST_ABSOLUTE item_id_list = ILCreateFromPathW(target_path.c_str());
                        if (item_id_list != nullptr)
                        {
                            const HRESULT select_result = SHOpenFolderAndSelectItems(item_id_list, 0, nullptr, 0);
                            ILFree(item_id_list);
                            if (should_uninitialize)
                                CoUninitialize();
                            if (SUCCEEDED(select_result))
                                return;
                        }
                        else if (should_uninitialize)
                        {
                            CoUninitialize();
                        }
                    }

                    const std::wstring arguments = std::format(L"/select,\"{}\"", target_path.wstring());
                    const HINSTANCE fallback_result = ShellExecuteW(nullptr, L"open", L"explorer.exe", arguments.c_str(),
                                                                     nullptr, SW_SHOWNORMAL);
                    if (reinterpret_cast<INT_PTR>(fallback_result) <= 32)
                        LOG_WARNING(L"AssetBrowser: select path in File Explorer failed, {}", target_path.wstring());
                }).detach();
                return;
            }

            const HINSTANCE result = ShellExecuteW(nullptr, L"open", explorer_path.c_str(), nullptr, nullptr,
                                                    SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(result) <= 32)
                LOG_WARNING(L"AssetBrowser: open path in File Explorer failed, {}", explorer_path.wstring());
#else
            (void)path;
            (void)select_path;
            LOG_WARNING("AssetBrowser: opening paths in File Explorer is only supported on Windows.");
#endif
        }

        void AssetBrowser::BeginFolderRename(const WString &folder_sys_path, UI::UIElement *item_root, UI::Text *item_text)
        {
            if (item_root == nullptr || item_text == nullptr)
                return;

            const String folder_name = fs::path(folder_sys_path).filename().string();
            EditorPopup::BeginInlineTextInput(item_root, item_text, folder_name,
                                              [this, folder_sys_path](const String &input) -> std::optional<String>
                                              {
                                                  const String name = TrimNameCopy(input);
                                                  if (auto error = ValidateEntryName(name); error.has_value())
                                                      return error;
                                                  if (!_operations.RenameFolder(folder_sys_path, name))
                                                      return String("Folder rename failed.");
                                                  _content_dirty = true;
                                                  _directory_tree_dirty = true;
                                                  return std::nullopt;
                                              });
        }

        void AssetBrowser::BeginAssetRename(Guid asset, UI::UIElement *item_root, UI::Text *item_text)
        {
            if (!AssetSystem::Get().Database().Find(asset) || item_root == nullptr || item_text == nullptr)
                return;

            const String asset_name = AssetSystem::Get().Database().Find(asset)->_name;
            EditorPopup::BeginInlineTextInput(item_root, item_text, asset_name,
                                              [this, asset](const String &input) -> std::optional<String>
                                              {
                                                  const String name = TrimNameCopy(input);
                                                  if (auto error = ValidateEntryName(name); error.has_value())
                                                      return error;
                                                  if (!_operations.RenameAsset(asset, name))
                                                      return String("Asset rename failed.");
                                                  _content_dirty = true;
                                                  return std::nullopt;
                                              });
        }

        void AssetBrowser::SaveDockLayoutState(JsonArchive &ar)
        {
            if (_sv)
                _split_ratio = _sv->GetRatio();
            ar.BeginObject("_split_ratio");
            ar << _split_ratio;
            ar.EndObject();
            ar.BeginObject("_is_list_view");
            ar << _is_list_view;
            ar.EndObject();
            ar.BeginObject("_icon_size");
            ar << _icon_size;
            ar.EndObject();
        }

        void AssetBrowser::LoadDockLayoutState(JsonArchive &ar)
        {
            if (ar.HasField("_split_ratio"))
            {
                ar.BeginObject("_split_ratio");
                ar >> _split_ratio;
                ar.EndObject();
            }
            if (ar.HasField("_is_list_view"))
            {
                ar.BeginObject("_is_list_view");
                ar >> _is_list_view;
                ar.EndObject();
            }
            if (ar.HasField("_icon_size"))
            {
                ar.BeginObject("_icon_size");
                ar >> _icon_size;
                ar.EndObject();
                _icon_size = std::clamp(_icon_size, 44.0f, 128.0f);
            }
        }

        void AssetBrowser::OnDockLayoutLoaded()
        {
            if (_sv)
                _sv->SetRatio(_split_ratio);
            if (_icon_size_slider != nullptr)
                _icon_size_slider->SetValue(_icon_size);
            UpdateViewModeButtons();
            _content_dirty = true;
        }
    }// namespace Editor
}// namespace Ailu
