#include "Framework/Common/Log.h"
#include "DockManagerInternal.h"
#include "Framework/Common/Allocator.hpp"

namespace Ailu
{
    namespace Editor
    {
        static DockManager *g_pDockMgr = nullptr;

        void DockManager::Init()
        {
            AL_ASSERT(g_pDockMgr == nullptr);
            g_pDockMgr = AL_NEW_TAG(EMemoryTag::kEditor, DockManager);
            if (UI::UIRenderer::Get() != nullptr)
            {
                UI::UIRenderer::Get()->SetOverlayDrawCallback([]()
                {
                    DockManager::Get().DrawFloatingShadow();
                    DockManager::Get().DrawFloatingPreview();
                });
            }
        }
        void DockManager::Shutdown()
        {
            if (UI::UIRenderer::Get() != nullptr)
                UI::UIRenderer::Get()->SetOverlayDrawCallback(nullptr);
            DockManager *dock_manager = g_pDockMgr;
            g_pDockMgr = nullptr;
            AL_DELETE(dock_manager);
        }
        bool DockManager::IsInitialized()
        {
            return g_pDockMgr != nullptr;
        }

        DockManager &DockManager::Get()
        {
            return *g_pDockMgr;
        }

        DockManager::DockManager()
        {
            _window_resize_handle = Application::Get()._on_window_resize += [this](Window* w,Vector2f size)
            {
                for (auto &n: _roots)
                {
                    if (n->_own_window == w)
                    {
                        const Vector4f area = (w == &Application::Get().GetWindow()) ? MainDockArea() : Vector4f{Vector2f::kZero, size};
                        n->_position = area.xy;
                        n->_size = area.zw;
                    }
                }
            };
            const auto &startup_layout_path = EditorApp::GetEditor()->StartupDockLayoutPath();
            _dock_layout_path = startup_layout_path.empty() ? (EditorApp::GetUserStateDirectory() / L"dock_layout.json").wstring() : startup_layout_path;
            JsonArchive ar;
            ar.Load(std::filesystem::is_regular_file(_dock_layout_path) ? _dock_layout_path : EditorApp::GetEditorRootPath() + L"dock_layout.json");
            for (auto p: DockNodeDataArray::StaticType()->GetProperties())
                p.Deserialize(&_node_data_array, ar);
            MigrateGraphicsAnalyzerLayout(_node_data_array);
            for (const auto &placement : _node_data_array._window_placements)
            {
                if (!placement._dock_id.empty())
                    _window_placement_map[placement._dock_id] = placement;
            }
            HashMap<u32, Ref<DockNode>> nodes_by_id;
            u32 max_node_id = 0u;
            for (const auto &n : _node_data_array._node_data)
            {
                max_node_id = std::max(max_node_id, n._id);
                auto node = MakeRef<DockNode>(Application::Get().GetWindowPtr());
                node->_id = n._id;
                node->_position = n._position;
                node->_size = n._size;
                node->_flags = n._flags;
                node->_is_vertical_split = n._is_vertical_split;
                node->_split_ratio = n._split_ratio;
                node->_type = static_cast<DockNode::EType>(n._type);

                if (node->_type == DockNode::EType::kLeaf)
                {
                    auto t = Type::Find(n._type_id);
                    if (!t)
                    {
                        LOG_ERROR("DockManager::DockManager: can't find type {}", n._type_id);
                        continue;
                    }
                    auto w = std::shared_ptr<DockWindow>(t->CreateInstance<DockWindow>());
                    w->SetTitle(n._title);
                    w->SetPosition(n._position);
                    w->SetSize(n._size);
                    w->_on_get_focus += [this](DockWindow *w)
                    {
                        RequestFocus(w);
                        //LOG_INFO("Focused dock node change to {}", _focused_node && _focused_node->_window ? _focused_node->_window->GetTitle() : "split/tab node");
                    };
                    //same with AddDock
                    UI::UIManager::Get()->RegisterWidget(w->TitleWidgetRef());
                    UI::UIManager::Get()->RegisterWidget(w->ContentWidgetRef());
                    LoadDockLayoutState(w.get(), n._window_state);
                    node->_window = w;
                }
                else if (node->_type == DockNode::EType::kTab)
                {
                    node->_tab = MakeRef<DockTab>();
                }
                else if (node->_type != DockNode::EType::kSplit)
                {
                    LOG_WARNING("DockManager::DockManager: {} unknown node type {}", n._title, n._type);
                    continue;
                }
                nodes_by_id[n._id] = node;
            }
            DockNode::s_global_id = std::max(DockNode::s_global_id, max_node_id + 1u);

            auto attach_split_child = [](DockNode *parent, const Ref<DockNode> &child)
            {
                if (parent == nullptr || child == nullptr)
                    return;
                child->_parent = parent;
                const bool place_left = parent->_is_vertical_split
                                             ? child->_position.x <= parent->_position.x + parent->_size.x * parent->_split_ratio
                                             : child->_position.y <= parent->_position.y + parent->_size.y * parent->_split_ratio;
                if (place_left)
                {
                    if (!parent->_left)
                        parent->_left = child;
                    else
                        parent->_right = child;
                }
                else
                {
                    if (!parent->_right)
                        parent->_right = child;
                    else
                        parent->_left = child;
                }
            };

            for (const auto &n : _node_data_array._node_data)
            {
                auto node_it = nodes_by_id.find(n._id);
                if (node_it == nodes_by_id.end())
                    continue;
                auto node = node_it->second;
                if (n._parent_id == UINT32_MAX)
                    continue;

                auto parent_it = nodes_by_id.find(n._parent_id);
                if (parent_it == nodes_by_id.end())
                {
                    LOG_WARNING("DockManager::DockManager: missing parent {} for node {}", n._parent_id, n._id);
                    continue;
                }
                auto parent = parent_it->second;
                if (parent->_type == DockNode::EType::kSplit)
                {
                    attach_split_child(parent.get(), node);
                }
                else if (parent->_type == DockNode::EType::kTab)
                {
                    node->_parent = parent.get();
                    if (node->_type == DockNode::EType::kLeaf && node->_window)
                    {
                        parent->_tab->AddTab(node->_window);
                    }
                    else
                    {
                        parent->_tab->AddTabItem(MakeRef<DockNodeTabItem>(node));
                    }
                }
            }

            for (const auto &n : _node_data_array._node_data)
            {
                if (n._parent_id != UINT32_MAX)
                    continue;
                auto node_it = nodes_by_id.find(n._id);
                if (node_it == nodes_by_id.end())
                    continue;
                auto node = node_it->second;
                if (n._window_id != 0)
                {
                    auto window = CreateNewWindow(n._title.empty() ? "DockWindow" : n._title,
                                                  (u16) n._window_size.x,
                                                  (u16) n._window_size.y,
                                                  true);
                    node->SetOwnWindow(window);
                    window->SetPosition((i32) n._window_position.x, (i32) n._window_position.y);
                }
                else
                {
                    node->SetOwnWindow(Application::Get().GetWindowPtr());
                }
                if ((node->_flags & EDockWindowFlag::kFullSize) != 0u)
                {
                    const Vector4f area = node->_own_window == &Application::Get().GetWindow() ? MainDockArea() : Vector4f{Vector2f::kZero, Vector2f{(f32) node->_own_window->GetWidth(), (f32) node->_own_window->GetHeight()}};
                    node->_position = area.xy;
                    node->_size = area.zw;
                }
                TryAddFloatNode(node);
                if (node->_flags & EDockWindowFlag::kFullSize)
                    _roots.push_back(node.get());
            }

            for (const auto &n : _node_data_array._node_data)
            {
                if (n._type != (u32) DockNode::EType::kTab || n._tab_id.empty())
                    continue;
                auto node_it = nodes_by_id.find(n._id);
                if (node_it == nodes_by_id.end() || !node_it->second->_tab || node_it->second->_tab->TabCount() == 0)
                    continue;
                const i32 max_index = node_it->second->_tab->TabCount() - 1;
                const i32 active_index = std::clamp((i32) std::atoi(n._tab_id.c_str()), 0, max_index);
                node_it->second->_tab->SetActiveIndex(active_index);
            }
            for (auto &[window, nodes] : _float_nodes)
                NormalizeWindowWidgetOrder(window);
            _pending_default_layout = _node_data_array._node_data.empty() || _roots.empty();
            if (_node_data_array._layout_template == "b1" && !_pending_default_layout)
            {
                _default_layout_active = true;
                _default_layout_user_modified = false;
                _default_split_root_id = _node_data_array._template_root_id;
                _default_split_center_right_id = _node_data_array._template_center_right_id;
                _default_split_center_id = _node_data_array._template_center_id;
            }
        }

        DockManager::~DockManager()
        {
            if (Application::Instance() != nullptr && _window_resize_handle != Delegate<Window *, Vector2f>::kInvalidHandle)
            {
                Application::Get()._on_window_resize -= _window_resize_handle;
                _window_resize_handle = Delegate<Window *, Vector2f>::kInvalidHandle;
            }
            const bool can_persist = EditorApp::GetEditor() != nullptr && EditorApp::GetEditor()->CanPersistWorkspace();
            if (can_persist)
            {
                _node_data_array._node_data.clear();
                _next_serialize_node_id = DockNode::s_global_id;
                for (auto& it: _float_nodes)
                {
                    auto &[w, nodes] = it;
                    for (auto& n : nodes)
                    {
                        if (n && n->_is_valid)
                            WriteNodeData(n.get());
                    }
                }
                SyncWindowPlacementArray();
                SyncLayoutTemplateData();
                JsonArchive ar;
                for (auto p : DockNodeDataArray::StaticType()->GetProperties())
                {
                    p.Serialize(&_node_data_array, ar);
                }
                ar.Save(_dock_layout_path);
            }
            // Native destruction emits focus/close messages synchronously. Stop callbacks before
            // member teardown, and release render contexts while their Window pointers are still valid.
            for (const auto &window : _float_windows)
                window->SetEventHandler([](Event &) {});
            for (const auto &window : _float_windows)
                Render::GraphicsContext::Get().UnRegisterWindow(window.get());
        }

    } // namespace Editor
} // namespace Ailu
