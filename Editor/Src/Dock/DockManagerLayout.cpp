#include "Framework/Common/Log.h"
#include <chrono>
#include <algorithm>
#include "Framework/Common/StringConversion.h"
#include "DockManagerInternal.h"

namespace Ailu
{
    namespace Editor
    {
        void DockManager::ClearLayoutTree()
        {
            // Popup close callbacks may still refer to controls owned by the layout being released.
            if (auto *manager = UI::UIManager::Get()) manager->ClosePopups();
            CancelFloatWindow();
            ReleaseMouseCapture();
            while (!_float_windows.empty())
            {
                Window *window = _float_windows.back().get();
                CloseFloatWindow(window);
                if (!_float_windows.empty() && _float_windows.back().get() == window)
                    break;
            }

            Vector<DockWindow *> windows;
            std::function<void(DockNode *)> collect = [&](DockNode *node)
            {
                if (node == nullptr)
                    return;
                if (node->_type == DockNode::EType::kLeaf)
                {
                    if (node->_window)
                        windows.push_back(node->_window.get());
                    return;
                }
                if (node->_type == DockNode::EType::kSplit)
                {
                    collect(node->_left.get());
                    collect(node->_right.get());
                    return;
                }
                if (node->_tab)
                {
                    for (const auto &item : *node->_tab)
                    {
                        if (auto window_item = std::dynamic_pointer_cast<DockWindow>(item))
                            windows.push_back(window_item.get());
                        else if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(item))
                            collect(split_item->Node().get());
                    }
                }
            };
            for (auto &[window, nodes] : _float_nodes)
                for (auto &node : nodes)
                    collect(node.get());

            std::sort(windows.begin(), windows.end());
            windows.erase(std::unique(windows.begin(), windows.end()), windows.end());
            if (auto *ui_manager = UI::UIManager::Get())
            {
                for (DockWindow *window : windows)
                {
                    ui_manager->UnRegisterWidget(window->TitleWidget());
                    ui_manager->UnRegisterWidget(window->ContentWidget());
                }
            }

            _float_nodes.clear();
            _roots.clear();
            _window_placement_map.clear();
            _workspace_restore_targets.clear();
            _float_restore_targets.clear();
            _pending_remove_docks.clear();
            _pending_close_windows.clear();
            _focused_node = nullptr;
            _focused_window = nullptr;
            _node_data_array._node_data.clear();
            _node_data_array._window_placements.clear();
            _node_data_array._layout_template.clear();
            _node_data_array._template_root_id = 0xFFFFFFFFu;
            _node_data_array._template_center_right_id = 0xFFFFFFFFu;
            _node_data_array._template_center_id = 0xFFFFFFFFu;
            _next_serialize_node_id = DockNode::s_global_id;
            _default_layout_active = false;
            _default_layout_user_modified = false;
            _default_split_root_id = 0xFFFFFFFFu;
            _default_split_center_right_id = 0xFFFFFFFFu;
            _default_split_center_id = 0xFFFFFFFFu;
        }

        bool DockManager::BuildDefaultLayout()
        {
            Window *main_window = Application::Get().GetWindowPtr();
            if (main_window == nullptr || _main_dock_size.x <= 1.0f || _main_dock_size.y <= 1.0f)
                return false;

            auto outline = CreateDockWindow("Ailu::Editor::WorldOutline");
            auto place_actor = CreateDockWindow("Ailu::Editor::PlaceActor");
            auto output = CreateDockWindow("Ailu::Editor::OutputWindow");
            auto scene_view = CreateDockWindow("Ailu::Editor::SceneView");
            auto game_view = CreateDockWindow("Ailu::Editor::GameView");
            auto asset_browser = CreateDockWindow("Ailu::Editor::AssetBrowser");
            auto object_detail = CreateDockWindow("Ailu::Editor::ObjectDetail");
            auto foliage_panel = CreateDockWindow("Ailu::Editor::FoliageToolPanel");
            if (!outline || !place_actor || !output || !scene_view || !game_view || !asset_browser ||
                !object_detail || !foliage_panel)
                return false;
            // Keep the same titles as the serialized layout so widget names and persistence ids stay stable.
            outline->SetTitle("WorldOutline");
            place_actor->SetTitle("Place Actor");
            output->SetTitle("Output");
            scene_view->SetTitle("SceneView");
            game_view->SetTitle("GameView");
            asset_browser->SetTitle("AssetBrowser");
            object_detail->SetTitle("ObjectDetail");
            foliage_panel->SetTitle("Foliage");

            const Vector4f area = MainDockArea();
            const f32 width = std::max(area.z, 320.0f);
            const f32 height = std::max(area.w, 240.0f);
            // MainDockArea already excludes the Editor rail (EditorLayer offsets its origin).
            const f32 available_width = width;
            f32 left_width = std::clamp(268.0f, 180.0f, available_width * 0.36f);
            f32 right_width = std::clamp(320.0f, 220.0f, available_width * 0.42f);
            if (left_width + right_width + 320.0f > available_width)
            {
                const f32 scale = std::max(0.4f, (available_width - 320.0f) / (left_width + right_width));
                left_width *= scale;
                right_width *= scale;
            }
            const f32 center_width = available_width - left_width - right_width;
            // The workspace tab bar is outside the split content, so the asset default height applies
            // to the content height after that bar, not to the whole dock area.
            const f32 content_height = std::max(1.0f, height - g_editor_style._workspace_tab_height);
            const f32 asset_height = std::clamp(244.0f, 120.0f, std::max(120.0f, content_height * 0.5f));

            auto make_leaf = [main_window](const Ref<DockWindow> &window) -> Ref<DockNode>
            {
                auto node = MakeRef<DockNode>(main_window);
                node->_type = DockNode::EType::kLeaf;
                node->_window = window;
                node->_own_window = main_window;
                node->_is_valid = true;
                node->SetDockedWindowState(true);
                return node;
            };
            auto make_tab = [main_window](const Ref<DockWindow> &first, const Ref<DockWindow> &second) -> Ref<DockNode>
            {
                auto node = MakeRef<DockNode>(main_window);
                node->_type = DockNode::EType::kTab;
                node->_tab = MakeRef<DockTab>();
                node->_own_window = main_window;
                node->_is_valid = true;
                node->_tab->AddTab(first);
                node->_tab->AddTab(second);
                node->_tab->SetActiveIndex(0);
                return node;
            };
            auto make_split = [main_window](Ref<DockNode> first, Ref<DockNode> second, bool vertical, f32 ratio) -> Ref<DockNode>
            {
                auto node = MakeRef<DockNode>(main_window);
                node->_type = DockNode::EType::kSplit;
                node->_is_vertical_split = vertical;
                node->_split_ratio = ratio;
                node->_own_window = main_window;
                node->_left = std::move(first);
                node->_right = std::move(second);
                node->_left->_parent = node.get();
                node->_right->_parent = node.get();
                return node;
            };

            auto scene_tabs = make_tab(scene_view, game_view);
            auto asset_node = make_leaf(asset_browser);
            auto center_column = make_split(scene_tabs, asset_node, false,
                                            (content_height - asset_height) / content_height);
            auto detail_node = make_tab(object_detail, foliage_panel);
            auto center_right = make_split(center_column, detail_node, true,
                                           center_width / std::max(1.0f, center_width + right_width));

            auto outline_node = make_leaf(outline);
            auto place_node = make_leaf(place_actor);
            auto output_node = make_leaf(output);
            auto place_output = make_split(place_node, output_node, false, 0.55f);
            auto left_column = make_split(outline_node, place_output, false, 0.29f);

            auto root = make_split(left_column, center_right, true, left_width / available_width);
            root->_flags = EDockWindowFlag::kFullSize;
            root->_position = area.xy;
            root->_size = area.zw;
            root->SetDockedWindowState(true);
            TryAddFloatNode(root);
            _roots.push_back(root.get());
            root->UpdateLayout(0.0f);
            _default_layout_active = true;
            _default_layout_user_modified = false;
            _default_split_root_id = root->_id;
            _default_split_center_right_id = center_right->_id;
            _default_split_center_id = center_column->_id;
            _layout_revision++;
            LOG_INFO("DockManager: built B-1 default layout at {}x{} (left {} right {} asset {})", width, height,
                     left_width, right_width, asset_height);
            return true;
        }

        void DockManager::ApplyDefaultLayoutRatios()
        {
            if (!_default_layout_active || _default_layout_user_modified)
                return;
            DockNode *root = FindNodeById(_default_split_root_id);
            DockNode *center_right = FindNodeById(_default_split_center_right_id);
            DockNode *center_column = FindNodeById(_default_split_center_id);
            if (root == nullptr || center_right == nullptr || center_column == nullptr)
            {
                _default_layout_active = false;
                return;
            }
            const f32 available_width = std::max(1.0f, _main_dock_size.x);
            const f32 content_height = std::max(1.0f, _main_dock_size.y - g_editor_style._workspace_tab_height);
            f32 left_width = std::clamp(268.0f, 180.0f, available_width * 0.36f);
            f32 right_width = std::clamp(320.0f, 220.0f, available_width * 0.42f);
            if (left_width + right_width + 320.0f > available_width)
            {
                const f32 scale = std::max(0.4f, (available_width - 320.0f) / (left_width + right_width));
                left_width *= scale;
                right_width *= scale;
            }
            const f32 center_width = available_width - left_width - right_width;
            const f32 asset_height = std::clamp(244.0f, 120.0f, std::max(120.0f, content_height * 0.5f));
            root->_split_ratio = left_width / available_width;
            center_right->_split_ratio = center_width / std::max(1.0f, center_width + right_width);
            center_column->_split_ratio = (content_height - asset_height) / content_height;
            root->UpdateLayout(0.0f);
        }

        bool DockManager::SaveLayoutBackup(const WString &path)
        {
            _node_data_array._node_data.clear();
            _next_serialize_node_id = DockNode::s_global_id;
            for (auto &[window, nodes] : _float_nodes)
            {
                for (auto &node : nodes)
                {
                    if (node && node->_is_valid)
                        WriteNodeData(node.get());
                }
            }
            SyncWindowPlacementArray();
            SyncLayoutTemplateData();
            JsonArchive ar;
            for (auto property : DockNodeDataArray::StaticType()->GetProperties())
                property.Serialize(&_node_data_array, ar);
            return ar.Save(path);
        }

        void DockManager::SyncLayoutTemplateData()
        {
            const bool keep_template = _default_layout_active && !_default_layout_user_modified &&
                                       _default_split_root_id != 0xFFFFFFFFu;
            _node_data_array._layout_template = keep_template ? String("b1") : String();
            _node_data_array._template_root_id = keep_template ? _default_split_root_id : 0xFFFFFFFFu;
            _node_data_array._template_center_right_id = keep_template ? _default_split_center_right_id : 0xFFFFFFFFu;
            _node_data_array._template_center_id = keep_template ? _default_split_center_id : 0xFFFFFFFFu;
        }

        bool DockManager::RequestResetDefaultLayout()
        {
            if (_main_dock_size.x <= 1.0f || _main_dock_size.y <= 1.0f)
                return false;
            _is_layout_reset_pending = true;
            return true;
        }

        void DockManager::ApplyLayoutReset()
        {
            if (!_is_layout_reset_pending)
                return;
            _is_layout_reset_pending = false;
            if (EditorApp::GetEditor() != nullptr && EditorApp::GetEditor()->IsBatchMode())
                return;
            ResetDefaultLayout();
        }

        bool DockManager::ResetDefaultLayout(String *out_backup_path)
        {
            if (_main_dock_size.x <= 1.0f || _main_dock_size.y <= 1.0f)
                return false;
            std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
            std::tm local_time{};
            localtime_s(&local_time, &now);
            wchar_t suffix[64]{};
            swprintf_s(suffix, L".backup-%04d%02d%02d-%02d%02d%02d.json", local_time.tm_year + 1900,
                       local_time.tm_mon + 1, local_time.tm_mday, local_time.tm_hour, local_time.tm_min,
                       local_time.tm_sec);
            WString backup_path = _dock_layout_path;
            const size_t dot = backup_path.find_last_of(L'.');
            const size_t slash = backup_path.find_last_of(L"/\\");
            if (dot != WString::npos && (slash == WString::npos || dot > slash))
                backup_path = backup_path.substr(0, dot);
            backup_path += suffix;
            const WString backup_stem = backup_path.substr(0, backup_path.size() - 5u);
            for (u32 index = 1u; FileManager::Exist(Path(backup_path)); ++index)
                backup_path = std::format(L"{}-{}.json", backup_stem, index);
            if (!SaveLayoutBackup(backup_path))
            {
                LOG_ERROR("DockManager: failed to write layout backup {}", ToChar(backup_path));
                return false;
            }
            _last_layout_backup_path = ToChar(backup_path);
            Render::GraphicsContext::Get().WaitForGpu();
            ClearLayoutTree();
            if (!BuildDefaultLayout())
            {
                LOG_ERROR("DockManager: failed to build the default layout after reset");
                return false;
            }
            EnsureMainWorkspaceTabs();
            _layout_revision++;
            if (out_backup_path != nullptr)
                *out_backup_path = ToChar(backup_path);
            LOG_INFO("DockManager: reset layout; previous layout backed up to {}", ToChar(backup_path));
            return true;
        }

        void DockManager::AddDock(Ref<DockWindow> dock)
        {
            UI::UIManager::Get()->RegisterWidget(dock->TitleWidgetRef());
            UI::UIManager::Get()->RegisterWidget(dock->ContentWidgetRef());

            // Native menu activation can temporarily clear focus; new docks still need a valid host window.
            Window *host_window = Application::FocusedWindow();
            auto leaf_node = MakeRef<DockNode>(host_window != nullptr ? host_window : Application::Get().GetWindowPtr());
            leaf_node->_window = dock;
            auto placement_it = _window_placement_map.find(dock->GetDockPersistenceId());
            if (placement_it != _window_placement_map.end())
            {
                const DockWindowPlacement &placement = placement_it->second;
                dock->SetPosition(placement._position);
                dock->SetSize(Max(placement._size, DockWindow::kMinSize));
                leaf_node->_position = dock->Position();
                leaf_node->_size = dock->Size();
                if (placement._is_external_window && leaf_node->_own_window != nullptr &&
                    leaf_node->_own_window != Application::Get().GetWindowPtr())
                {
                    const Vector2f native_size = Max(placement._native_window_size, DockWindow::kMinSize);
                    leaf_node->_own_window->SetPosition(static_cast<i32>(placement._native_window_position.x),
                                                        static_cast<i32>(placement._native_window_position.y));
                    leaf_node->_own_window->SetWindowSize(static_cast<u16>(std::clamp(native_size.x, 1.0f, 65535.0f)),
                                                          static_cast<u16>(std::clamp(native_size.y, 1.0f, 65535.0f)));
                }
            }
            else
            {
                leaf_node->_position = dock->Position();
                leaf_node->_size = dock->Size();
            }
            dock->_on_get_focus += [this](DockWindow* w) {
                RequestFocus(w);
                //LOG_INFO("Focused dock node changed!");
            };
            TryAddFloatNode(leaf_node);
            if (Window *window = leaf_node->_own_window; window != nullptr)
            {
                const Vector4f area = window == Application::Get().GetWindowPtr() ? MainDockArea() :
                    Vector4f{Vector2f::kZero, Vector2f{static_cast<f32>(window->GetWidth()), static_cast<f32>(window->GetHeight())}};
                RecoverFloatingNodePosition(leaf_node.get(), area);
            }
        }

        void DockManager::RemoveDock(DockWindow *dock)
        {
            if (dock == nullptr)
                return;
            std::erase(_pending_remove_docks, dock);

            DockNode *node = FindNodeByWindow(dock);
            if (node == nullptr)
                return;

            // Tree removal may release the last owning reference before this function finishes.
            Ref<DockNode> node_ref = node->shared_from_this();
            CancelFloatWindow();
            ReleaseMouseCapture();
            SaveWindowPlacement(dock, node);
            _workspace_restore_targets.erase(node);
            _float_restore_targets.erase(dock);
            auto detach_from_tab_parent = [&](DockNode *target) -> bool
            {
                DockNode *parent = target->_parent;
                if (parent == nullptr || parent->_type != DockNode::EType::kTab || parent->_tab == nullptr)
                    return false;
                i32 index = 0;
                for (const auto &item : *parent->_tab)
                {
                    if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(item);
                        split_item != nullptr && split_item->Node().get() == target)
                    {
                        parent->_tab->RemoveItemAt(index);
                        target->_parent = nullptr;
                        return true;
                    }
                    ++index;
                }
                return false;
            };
            Window *own_window = node->_own_window;
            UI::UIManager::Get()->UnRegisterWidget(dock->TitleWidget());
            UI::UIManager::Get()->UnRegisterWidget(dock->ContentWidget());
            if (_focused_window == dock)
            {
                _focused_node = nullptr;
                _focused_window = nullptr;
            }

            if (node->_type == DockNode::EType::kLeaf)
            {
                node->_window.reset();
                if (!detach_from_tab_parent(node))
                {
                    if (node->_parent)
                        node->RemoveNode();
                    else
                    {
                        TryRemoveFloatNode(node);
                        std::erase_if(_roots, [node](DockNode *root) -> bool { return root == node; });
                    }
                }
                MarkDeleteNode(node);
            }
            else if (node->_type == DockNode::EType::kTab && node->_tab)
            {
                if (node->_tab->RemoveTab(dock))
                {
                    node->_tab.reset();
                    if (!detach_from_tab_parent(node))
                    {
                        if (node->_parent)
                            node->RemoveNode();
                        else
                        {
                            TryRemoveFloatNode(node);
                            std::erase_if(_roots, [node](DockNode *root) -> bool { return root == node; });
                        }
                    }
                    MarkDeleteNode(node);
                }
            }

            _focused_node = _focused_window ? FindNodeByWindow(_focused_window) : nullptr;
            RequestCleanupWindowIfEmpty(own_window);
        }

        bool DockManager::ActivateDock(StringView type_name)
        {
            DockWindow *target_window = nullptr;
            std::function<bool(DockNode *)> find_window = [&](DockNode *node) -> bool
            {
                if (node == nullptr || !node->_is_valid)
                    return false;
                if (node->_type == DockNode::EType::kLeaf && node->_window && node->_window->GetType()->FullName() == type_name)
                {
                    target_window = node->_window.get();
                    return true;
                }
                if (node->_type == DockNode::EType::kTab && node->_tab)
                {
                    i32 index = 0;
                    for (const auto &item : *node->_tab)
                    {
                        // Prefer a real window deep in the tree over the outer item's primary
                        // window, otherwise activating a panel would only select the Workspace tab.
                        if (auto split_item = std::dynamic_pointer_cast<DockNodeTabItem>(item);
                            split_item && find_window(split_item->Node().get()))
                        {
                            node->_tab->SetActiveIndex(index);
                            return true;
                        }
                        if (auto *window = item->PrimaryWindow(); window != nullptr && window->GetType()->FullName() == type_name)
                        {
                            node->_tab->SetActiveIndex(index);
                            target_window = window;
                            return true;
                        }
                        ++index;
                    }
                }
                return find_window(node->_left.get()) || find_window(node->_right.get());
            };

            for (const auto &[window, nodes] : _float_nodes)
            {
                for (const auto &node : nodes)
                {
                    if (!find_window(node.get()))
                        continue;
                    if (window != nullptr)
                    {
                        const Vector4f area = window == Application::Get().GetWindowPtr() ? MainDockArea() :
                            Vector4f{Vector2f::kZero, Vector2f{static_cast<f32>(window->GetWidth()), static_cast<f32>(window->GetHeight())}};
                        RecoverFloatingNodePosition(node.get(), area);
                    }
                    RequestFocus(target_window);
                    return true;
                }
            }
            return false;
        }

        void DockManager::RequestRemoveDock(DockWindow *dock)
        {
            if (dock == nullptr)
                return;
            if (std::find(_pending_remove_docks.begin(), _pending_remove_docks.end(), dock) != _pending_remove_docks.end())
                return;
            _pending_remove_docks.push_back(dock);
        }

    } // namespace Editor
} // namespace Ailu
