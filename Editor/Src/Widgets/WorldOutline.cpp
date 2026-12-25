#include "Scene/SceneCommand.h"
#include "Framework/Common/Log.h"
#include <optional>
#include "Framework/Common/StringUtils.h"
#include "Framework/Common/Profiler.h"
#include "Assets/AssetEditor.h"
#include "UI/Icon.h"
#include "Widgets/WorldOutline.h"
#include "Common/Selection.h"
#include "Common/EditorIconButton.h"
#include "Common/Undo.h"
#include "Automation/AutomationCommand.h"
#include "Common/EditorPopup.h"
#include "Common/CameraControllers.h"
#include "EditorApp.h"
#include "Assets/PrefabAsset.h"
#include "Assets/WidgetAsset.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Events/Event.h"
#include "Render/Camera.h"
#include "Scene/PrefabSystem.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Matrix.hpp"
#include "Framework/Math/Guid.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/SceneStreamingSystem.h"
#include "UI/TreeView.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/ObjectAssetDropdown.h"
#include "UI/UIFramework.h"
#include "UI/Style/UITheme.h"
#include "Platform/Clipboard.h"
#include <cctype>

namespace Ailu
{
    namespace Editor
    {
        using Render::Camera;
        using namespace UI;
        using SceneManagement::SceneMgr;
        using SceneManagement::Scene;

        namespace
        {
            class SetSceneHudAssetCommand final : public IEditorCommand
            {
            public:
                SetSceneHudAssetCommand(Scene &scene, Guid asset_guid)
                    : _lifetime(scene.LifetimeReference()), _scene_guid(scene.AssetGuid()),
                      _before(scene.GameUIAssetGuid()), _after(std::move(asset_guid))
                {
                }

                EditorCommandResult Validate(EditorCommandContext &context) override
                {
                    const auto lifetime = _lifetime.lock();
                    Scene *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
                    if (scene == nullptr || scene->AssetGuid() != _scene_guid ||
                        (context._scene != nullptr && context._scene != scene))
                        return {false, "scene_revision_conflict", "The original Scene is unavailable"};
                    return {true, {}, {}};
                }
                EditorCommandResult Execute(EditorCommandContext &) override { return Apply(_after); }
                EditorCommandResult Undo(EditorCommandContext &) override { return Apply(_before); }
                StringView Name() const override { return "Set Scene HUD Asset"; }

            private:
                EditorCommandResult Apply(const Guid &asset_guid)
                {
                    const auto lifetime = _lifetime.lock();
                    Scene *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
                    if (scene == nullptr || scene->AssetGuid() != _scene_guid)
                        return {false, "scene_revision_conflict", "The original Scene is unavailable"};
                    if (scene->GameUIAssetGuid() == asset_guid)
                        return {true, {}, {}};
                    scene->SetGameUIAssetGuid(asset_guid);
                    scene->MarkEdited();
                    return {true, {}, {}};
                }

                std::weak_ptr<SceneManagement::SceneLifetimeReference> _lifetime;
                Guid _scene_guid = Guid::EmptyGuid();
                Guid _before = Guid::EmptyGuid();
                Guid _after = Guid::EmptyGuid();
            };
        }

        // =========================================================================
        // SceneTreeDataSource
        // =========================================================================
        class WorldOutline::SceneTreeDataSource final : public ITreeViewDataSource
        {
        public:
            void SetScene(Scene* scene)
            {
                _scene = scene;
                RebuildSearchMatches();
            }

            void SetSearch(const String &query)
            {
                _search_query = StringUtils::ToLowerAscii(query);
                RebuildSearchMatches();
            }

            bool HasSearch() const { return !_search_query.empty(); }

            std::unordered_set<TreeItemId> GetSearchExpansionItems() const
            {
                std::unordered_set<TreeItemId> expanded_items;
                if (!_scene || _search_query.empty())
                    return expanded_items;

                for (TreeItemId item : _search_matches)
                {
                    ECS::Entity current = ToEntity(item);
                    std::unordered_set<ECS::Entity> visited;
                    for (u32 depth = 0u; depth < 256u && visited.insert(current).second; ++depth)
                    {
                        const auto *hierarchy = _scene->GetRegister().GetComponent<ECS::CHierarchy>(current);
                        if (hierarchy == nullptr || hierarchy->_parent == ECS::kInvalidEntity ||
                            _scene->IsSceneRoot(hierarchy->_parent))
                            break;
                        current = hierarchy->_parent;
                        expanded_items.insert(ToTreeItem(current));
                    }
                }
                return expanded_items;
            }

            static TreeItemId ToTreeItem(ECS::Entity e)
            {
                return static_cast<TreeItemId>(e);
            }
            static ECS::Entity ToEntity(TreeItemId id)
            {
                return static_cast<ECS::Entity>(id);
            }

            Vector<TreeItemId> GetRootItems() const override
            {
                Vector<TreeItemId> roots;
                if (!_scene) return roots;
                const ECS::Entity scene_root = _scene->SceneRoot();
                const auto *root_hierarchy = _scene->GetRegister().GetComponent<ECS::CHierarchy>(scene_root);
                if (root_hierarchy == nullptr)
                    return roots;
                auto &reg = _scene->GetRegister();
                std::unordered_set<ECS::Entity> visited;
                const u32 max_count = _scene->EntityNum() + 1u;
                ECS::Entity child = root_hierarchy->_first_child;
                for (u32 count = 0u; child != ECS::kInvalidEntity && count < max_count; ++count)
                {
                    if (!visited.insert(child).second)
                    {
                        LOG_WARNING("SceneTreeDataSource: root sibling cycle detected at entity {}", child);
                        break;
                    }
                    if (IsVisible(child) && reg.IsAlive(child) && !_scene->IsSceneRoot(child) &&
                        reg.HasComponent<ECS::CHierarchy>(child))
                        roots.push_back(ToTreeItem(child));
                    const auto *child_hierarchy = reg.GetComponent<ECS::CHierarchy>(child);
                    child = child_hierarchy != nullptr ? child_hierarchy->_next_sibling : ECS::kInvalidEntity;
                }
                return roots;
            }

            Vector<TreeItemId> GetChildren(TreeItemId parent) const override
            {
                Vector<TreeItemId> children;
                auto entity = ToEntity(parent);
                if (!_scene || !_scene->IsValidEntity(entity)) return children;

                auto& reg = _scene->GetRegister();
                auto* hier = reg.GetComponent<ECS::CHierarchy>(entity);
                if (!hier || hier->_children_num == 0) return children;

                std::unordered_set<ECS::Entity> visited;
                const u32 max_count = _scene->EntityNum() + 1u;
                ECS::Entity child = hier->_first_child;
                for (u32 count = 0u; child != ECS::kInvalidEntity && count < max_count; ++count)
                {
                    if (!visited.insert(child).second)
                    {
                        LOG_WARNING("SceneTreeDataSource: cycle detected at entity {}", child);
                        break;
                    }
                    if (IsVisible(child) && reg.IsAlive(child) && reg.HasComponent<ECS::CHierarchy>(child))
                        children.push_back(ToTreeItem(child));
                    auto* child_hier = reg.GetComponent<ECS::CHierarchy>(child);
                    ECS::Entity next = (child_hier ? child_hier->_next_sibling : ECS::kInvalidEntity);
                    child = next;
                }
                return children;
            }

            TreeItemId GetParent(TreeItemId item) const override
            {
                auto entity = ToEntity(item);
                if (!_scene || !_scene->IsValidEntity(entity)) return kInvalidTreeItemId;

                auto* hier = _scene->GetRegister().GetComponent<ECS::CHierarchy>(entity);
                if (!hier || hier->_parent == ECS::kInvalidEntity) return kInvalidTreeItemId;
                if (_scene->IsSceneRoot(hier->_parent)) return kInvalidTreeItemId;
                if (!_scene->IsValidEntity(hier->_parent))
                {
                    LOG_WARNING("SceneTreeDataSource: parent {} of {} is not alive", hier->_parent, entity);
                    return kInvalidTreeItemId;
                }
                return ToTreeItem(hier->_parent);
            }

            TreeItemPresentation GetPresentation(TreeItemId item) const override
            {
                TreeItemPresentation result;
                auto entity = ToEntity(item);
                if (_scene && _scene->IsValidEntity(entity))
                {
                    auto* tag = _scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
                    result._label = tag && !tag->_name.empty() ? tag->_name : "<Unnamed>";
                    result._icon = _icon_atlas.get();
                    const auto icon = _scene->GetRegister().GetComponent<ECS::LightComponent>(entity) != nullptr
                        ? EEditorIcon::Light : EEditorIcon::Cube;
                    result._icon_uv_rect = EditorIconUV(icon);
                    result._draggable = true;
                    result._drop_target = true;
                    auto *ui_manager = UIManager::Get();
                    auto *theme = ui_manager != nullptr ? ui_manager->GetTheme() : nullptr;
                    if (theme != nullptr)
                    {
                        result._text_color = theme->_colors._text_primary;
                        result._icon_color = theme->_colors._text_disabled;
                        if (!_scene->IsEntityEnabled(entity))
                            result._text_color = theme->_colors._text_disabled;
                        if (tag != nullptr && !tag->_prefab_entity.IsEmpty())
                            result._text_color = theme->_colors._accent;
                    }
                }
                else
                {
                    result._label = "<Invalid>";
                }
                result._selectable = true;
                result._draggable = true;
                result._drop_target = true;
                return result;
            }

            bool IsValid(TreeItemId item) const override
            {
                auto entity = ToEntity(item);
                return _scene && _scene->IsValidEntity(entity) && !_scene->IsSceneRoot(entity);
            }

        private:
            bool IsVisible(ECS::Entity entity) const
            {
                return _search_query.empty() || _search_matches.contains(ToTreeItem(entity));
            }

            void RebuildSearchMatches()
            {
                _search_matches.clear();
                if (_scene == nullptr || _search_query.empty())
                    return;

                auto &reg = _scene->GetRegister();
                Vector<ECS::Entity> pending;
                const auto *root_hierarchy = reg.GetComponent<ECS::CHierarchy>(_scene->SceneRoot());
                if (root_hierarchy == nullptr)
                    return;

                const u32 max_entities = _scene->EntityNum() + 1u;
                std::unordered_set<ECS::Entity> visited;
                ECS::Entity child = root_hierarchy->_first_child;
                for (u32 count = 0u; child != ECS::kInvalidEntity && count < max_entities; ++count)
                {
                    if (!visited.insert(child).second)
                        break;
                    pending.push_back(child);
                    const auto *hierarchy = reg.GetComponent<ECS::CHierarchy>(child);
                    child = hierarchy != nullptr ? hierarchy->_next_sibling : ECS::kInvalidEntity;
                }

                visited.clear();
                while (!pending.empty() && visited.size() < max_entities)
                {
                    const ECS::Entity entity = pending.back();
                    pending.pop_back();
                    if (!visited.insert(entity).second || !_scene->IsValidEntity(entity) || _scene->IsSceneRoot(entity))
                        continue;

                    const auto *tag = reg.GetComponent<ECS::TagComponent>(entity);
                    const String lowered_name = StringUtils::ToLowerAscii(tag != nullptr ? tag->_name : String{});
                    if (lowered_name.find(_search_query) != String::npos)
                        _search_matches.insert(ToTreeItem(entity));

                    const auto *hierarchy = reg.GetComponent<ECS::CHierarchy>(entity);
                    if (hierarchy == nullptr)
                        continue;
                    std::unordered_set<ECS::Entity> sibling_visited;
                    child = hierarchy->_first_child;
                    for (u32 count = 0u; child != ECS::kInvalidEntity && count < max_entities; ++count)
                    {
                        if (!sibling_visited.insert(child).second)
                            break;
                        pending.push_back(child);
                        const auto *child_hierarchy = reg.GetComponent<ECS::CHierarchy>(child);
                        child = child_hierarchy != nullptr ? child_hierarchy->_next_sibling : ECS::kInvalidEntity;
                    }
                }

                Vector<TreeItemId> matches(_search_matches.begin(), _search_matches.end());
                for (TreeItemId item : matches)
                {
                    ECS::Entity current = ToEntity(item);
                    for (u32 depth = 0u; depth < 256u; ++depth)
                    {
                        const auto *hierarchy = reg.GetComponent<ECS::CHierarchy>(current);
                        if (hierarchy == nullptr || hierarchy->_parent == ECS::kInvalidEntity ||
                            _scene->IsSceneRoot(hierarchy->_parent))
                            break;
                        current = hierarchy->_parent;
                        _search_matches.insert(ToTreeItem(current));
                    }
                }
            }

            Ref<Render::Texture2D> _icon_atlas = LoadEditorIconAtlas();
            Scene* _scene = nullptr;
            String _search_query;
            std::unordered_set<TreeItemId> _search_matches;
        };

        // =========================================================================
        // WorldOutline
        // =========================================================================
        WorldOutline::WorldOutline() : DockWindow("WorldOutline")
        {
            _data_source = MakeScope<SceneTreeDataSource>();
            _icon_atlases = {LoadEditorIconAtlas(), UI::LoadUIIconAtlas()};
            BuildUI();
            BindTreeEvents();

            // Initial scene
            auto* scene = SceneMgr::Get().ActiveScene();
            if (scene)
            {
                _observed_scene = scene;
                _observed_scene_id = scene->ID();
                _observed_scene_lifetime = scene->LifetimeReference();
                _data_source->SetScene(scene);
                _tree_view->SetDataSource(_data_source.get());
                _observed_structure_revision = scene->StructureRevision();
                _observed_non_streaming_structure_revision = scene->NonStreamingStructureRevision();
                _observed_edit_revision = scene->EditRevision();
                UpdateSceneTitle(scene);
                SyncGameUIAuthoring(scene);
            }
            else
            {
                UpdateSceneTitle(nullptr);
            }
        }

        WorldOutline::~WorldOutline()
        {
            if (_tree_view)
                _tree_view->SetDataSource(nullptr);
        }

        void WorldOutline::BuildUI()
        {
            auto* vb = _content_root->AddChild<VerticalBox>();
            vb->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);

            // Toolbar
            auto* toolbar = vb->AddChild<HorizontalBox>();
            toolbar->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size(Vector2f(0.0f, 28.0f));

            _back_button = toolbar->AddChild<UI::IconButton>(UI::EUIIcon::ChevronLeft);
            _back_button->SetStyleId("Editor.IconButton");
            _back_button->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size(Vector2f(24.0f, 22.0f))
                    .Margin(Padding(2.0f, 0.0f, 0.0f, 0.0f));
            _back_button->OnMouseClick() += [this](UIEvent& e)
            {
                ExitTemporaryPrefabScene();
                e._is_handled = true;
            };
            _back_button->SetVisible(false);

            _scene_title = toolbar->AddChild<Text>("No Scene");
            _scene_title->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            _scene_title->_color = UIManager::Get()->GetTheme()->_colors._text_primary;
            _scene_title->GetSlotAs<LinearSlot>().Margin(Padding(4.0f, 0.0f, 0.0f, 0.0f));

            _add_button = toolbar->AddChild<EditorIconButton>(EEditorIcon::Plus);
            if (auto *theme = UIManager::Get()->GetTheme();
                theme != nullptr && theme->FindButtonStyle("Editor.ToolbarButtonOutlined") != nullptr)
                _add_button->SetStyleId("Editor.ToolbarButtonOutlined");
            else
                _add_button->SetStyleId("Editor.IconButton");
            _add_button->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size(Vector2f(24.0f, 22.0f))
                    .Margin(Padding(2.0f, 0.0f, 4.0f, 0.0f));
            _add_button->OnMouseClick() += [this](UIEvent& e)
            {
                auto* scene = SceneMgr::Get().ActiveScene();
                if (scene)
                {
                    auto new_entity = scene->AddObject("GameObject");
                    Selection::SetSelection(new_entity);
                }
            };

            auto *game_ui_row = vb->AddChild<HorizontalBox>();
            game_ui_row->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed)
                .Size(Vector2f(0.0f, 24.0f));
            auto *game_ui_label = game_ui_row->AddChild<Text>("Scene HUD");
            game_ui_label->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFill)
                .Size(Vector2f(72.0f, 0.0f)).Margin(Padding(8.0f, 0.0f, 4.0f, 0.0f));
            _game_ui_asset_dropdown = game_ui_row->AddChild<ObjectAssetDropdown>(WidgetAsset::StaticType());
            _game_ui_asset_dropdown->SetAllowNone(true);
            _game_ui_asset_dropdown->SetStyleId("Editor.PropertyDropdown");
            _game_ui_asset_dropdown->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill)
                .Margin(Padding(2.0f, 1.0f, 4.0f, 1.0f));
            _game_ui_asset_dropdown->_on_object_asset_selected += [this](const Guid &guid, const Ref<Object> &)
            {
                Scene *scene = SceneMgr::Get().ActiveScene();
                auto &scene_mgr = SceneMgr::Get();
                if (scene == nullptr || scene_mgr.IsPlaying() || scene_mgr.IsSimulating() || scene_mgr.IsTemporaryScene())
                    return;
                if (scene->GameUIAssetGuid() != guid)
                    EditorCommandManager::Get().ExecuteCommand(MakeScope<SetSceneHudAssetCommand>(*scene, guid));
            };

            auto *search_row = vb->AddChild<HorizontalBox>();
            search_row->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed)
                .Size(Vector2f(0.0f, 24.0f));
            auto *search_label = search_row->AddChild<EditorIconButton>(EEditorIcon::Search);
            search_label->SetStyleId("Editor.IconButton");
            search_label->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFill)
                .Size(Vector2f(24.0f, 0.0f)).Margin(Padding(8.0f, 0.0f, 0.0f, 0.0f));
            _search_input = search_row->AddChild<InputBlock>();
            _search_input->Name("WorldOutlineSearch");
            search_label->OnMouseClick() += [this](UIEvent &event)
            {
                _search_input->RequestFocus();
                event._is_handled = true;
            };
            _search_input->SetContent("");
            _search_input->SetPlaceholder("Search");
            _search_input->SetStyleId("Editor.PropertyInput");
            _search_input->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed)
                .Size(Vector2f(0.0f, 22.0f)).Margin(Padding(2.0f, 0.0f, 2.0f, 0.0f));
            _search_input->_on_content_changed += [this](String value)
            {
                const bool starting_search = _search_text.empty() && !value.empty();
                if (starting_search)
                {
                    _expanded_items_before_search.clear();
                    if (SceneMgr::Get().ActiveScene() != nullptr)
                    {
                        Vector<TreeItemId> pending = _data_source->GetRootItems();
                        std::unordered_set<TreeItemId> visited;
                        while (!pending.empty())
                        {
                            const TreeItemId item = pending.back();
                            pending.pop_back();
                            if (!visited.insert(item).second)
                                continue;
                            if (_tree_view->IsExpanded(item))
                                _expanded_items_before_search.insert(item);
                            const auto children = _data_source->GetChildren(item);
                            pending.insert(pending.end(), children.begin(), children.end());
                        }
                    }
                    _has_expansion_snapshot = true;
                }

                _search_text = std::move(value);
                _data_source->SetSearch(_search_text);
                if (_search_text.empty())
                {
                    if (_has_expansion_snapshot)
                        _tree_view->SetExpandedItems(_expanded_items_before_search);
                    else
                        _tree_view->Refresh();
                    _expanded_items_before_search.clear();
                    _has_expansion_snapshot = false;
                }
                else
                {
                    _tree_view->SetExpandedItems(_data_source->GetSearchExpansionItems());
                }
            };
            _search_input->OnKeyDown() += [this](UIEvent &event)
            {
                if (event._key_code == EKey::kESCAPE && !_search_text.empty())
                {
                    _search_input->SetContent("");
                    event._is_handled = true;
                }
            };

            auto *column_header = vb->AddChild<Text>("#    NAME");
            column_header->Name("OutlineColumnHeader");
            column_header->FontSize(10.0f);
            column_header->SetFontRole(UI::EUIFontRole::kMonospace);
            column_header->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed)
                .Size({0.0f, 20.0f}).Margin(Padding(12.0f, 3.0f, 0.0f, 2.0f));
            // TreeView
            _tree_view = vb->AddChild<TreeView>();
            _tree_view->Name("WorldOutlineTree");
            _tree_view->SetStyleId("Editor.SecondaryTree");
            _tree_view->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            _tree_view->SetMultiSelectEnabled(true);
            _tree_view->SetShowRowNumbers(true);
        }

        void WorldOutline::BindTreeEvents()
        {
            _tree_view->_on_selection_changed += [this](TreeItemId)
            {
                auto* scene = SceneMgr::Get().ActiveScene();
                if (!scene)
                    return;

                List<ECS::Entity> selected_entities;
                for (TreeItemId selected_item : _tree_view->GetSelectedItems())
                {
                    auto selected_entity = SceneTreeDataSource::ToEntity(selected_item);
                    if (scene->IsValidEntity(selected_entity))
                        selected_entities.push_back(selected_entity);
                }

                const List<ECS::Entity> previous_entities = Selection::SelectedEntities();
                if (previous_entities == selected_entities)
                    return;
                for (ECS::Entity previous_entity : previous_entities)
                    Selection::RemoveSlection(previous_entity);
                for (ECS::Entity selected_entity : selected_entities)
                    Selection::AddSelection(selected_entity);
            };

            _tree_view->_on_item_double_clicked += [this](TreeItemId item)
            {
                FocusCameraOnEntity(SceneTreeDataSource::ToEntity(item));
            };

            _tree_view->OnKeyDown() += [this](UIEvent &e)
            {
                if (e._key_code != EKey::kF2)
                    return;

                auto item = _tree_view->GetSelectedItem();
                auto *scene = SceneMgr::Get().ActiveScene();
                auto entity = SceneTreeDataSource::ToEntity(item);
                if (scene != nullptr && scene->IsValidEntity(entity))
                    BeginEntityRename(entity);
                e._is_handled = true;
            };

            _tree_view->_on_item_context_menu += [this](TreeItemId item, Vector2f pos)
            {
                auto entity = SceneTreeDataSource::ToEntity(item);
                auto* scene = SceneMgr::Get().ActiveScene();
                if (scene && scene->IsValidEntity(entity))
                    ShowEntityContextMenu(entity, pos);
            };

            // Drag callbacks
            _tree_view->SetCanDragCallback([](TreeItemId item) -> bool
            {
                auto* scene = SceneMgr::Get().ActiveScene();
                return scene && scene->IsValidEntity(SceneTreeDataSource::ToEntity(item));
            });

            _tree_view->SetCanDropCallback([](TreeView*, TreeItemId src, TreeItemId tgt) -> bool
            {
                if (src == tgt) return false;
                auto* scene = SceneMgr::Get().ActiveScene();
                if (!scene) return false;
                auto src_entity = SceneTreeDataSource::ToEntity(src);
                if (!scene->IsValidEntity(src_entity)) return false;
                if (tgt != kInvalidTreeItemId)
                {
                    auto tgt_entity = SceneTreeDataSource::ToEntity(tgt);
                    if (!scene->IsValidEntity(tgt_entity)) return false;
                    if (scene->IsDescendantOf(tgt_entity, src_entity)) return false;
                }
                return true;
            });

            _tree_view->SetDropCallback([this](TreeView*, TreeItemId src, TreeItemId tgt)
            {
                OnDropAction(nullptr, src, tgt);
            });
        }

        void WorldOutline::FlushTreeChanges(Scene *scene, bool structure_changed, bool edited)
        {
            if (scene == nullptr)
                return;

            const u64 prev_structure_rev = _observed_structure_revision;
            _observed_structure_revision = scene->StructureRevision();
            _observed_non_streaming_structure_revision = scene->NonStreamingStructureRevision();
            _observed_edit_revision = scene->EditRevision();

            if (_data_source->HasSearch())
            {
                _data_source->SetSearch(_search_text);
                _tree_view->SetExpandedItems(_data_source->GetSearchExpansionItems());
                if (structure_changed || edited)
                {
                    ++_metrics._full_refresh_count;
                    _tree_view->Refresh();
                }
                return;
            }

            if (structure_changed)
            {
                SceneManagement::SceneStructureDelta scene_delta;
                if (scene->QueryStructureDelta(prev_structure_rev, scene_delta) && !scene_delta._requires_full_refresh)
                {
                    TreeIncrementalUpdate inc;
                    inc._added_items.reserve(scene_delta._added_entities.size());
                    for (ECS::Entity e : scene_delta._added_entities)
                        inc._added_items.push_back(SceneTreeDataSource::ToTreeItem(e));
                    inc._removed_items.reserve(scene_delta._removed_entities.size());
                    for (ECS::Entity e : scene_delta._removed_entities)
                        inc._removed_items.push_back(SceneTreeDataSource::ToTreeItem(e));
                    inc._reparented_items.reserve(scene_delta._reparented_entities.size());
                    for (ECS::Entity e : scene_delta._reparented_entities)
                        inc._reparented_items.push_back(SceneTreeDataSource::ToTreeItem(e));
                    ++_metrics._incremental_apply_count;
                    _tree_view->ApplyIncrementalUpdate(inc);
                    if (edited && !Application::Get()._is_playing_mode)
                        _tree_view->RefreshVisibleRowPresentations();
                }
                else
                {
                    ++_metrics._full_refresh_count;
                    _tree_view->Refresh();
                }
            }
            else if (edited && !Application::Get()._is_playing_mode)
            {
                ++_metrics._presentation_refresh_count;
                _tree_view->RefreshVisibleRowPresentations();
            }
        }

        void WorldOutline::Update(f32 dt)
        {
            CpuDiagnosticScope diagnostic_scope("editor.world_outline_update");
            PROFILE_BLOCK_CPU("editor.world_outline_update");
            DockWindow::Update(dt);
            if (_content_widget != nullptr && _content_widget->_visibility != EVisibility::kVisible)
            {
                _was_hidden = true;
                ++_metrics._hidden_skip_count;
                return;
            }
            if (_content_widget != nullptr)
                _content_widget->SetTextureCacheStaticImages(_icon_atlases);
            if (auto *theme = UIManager::Get() != nullptr ? UIManager::Get()->GetTheme() : nullptr;
                theme != nullptr && theme->Revision() != _observed_theme_revision)
            {
                _observed_theme_revision = theme->Revision();
                ++_metrics._full_refresh_count;
                _tree_view->Refresh();
            }
            if (IsFocus() && Input::IsKeyJustPressed(EKey::kF2))
            {
                auto item = _tree_view->GetSelectedItem();
                auto *scene = SceneMgr::Get().ActiveScene();
                auto entity = SceneTreeDataSource::ToEntity(item);
                if (scene != nullptr && scene->IsValidEntity(entity))
                    BeginEntityRename(entity);
            }
            auto* scene = SceneMgr::Get().ActiveScene();
            const bool scene_changed = (scene != _observed_scene) ||
                (scene != nullptr && (scene->ID() != _observed_scene_id ||
                                      scene->LifetimeReference().lock() != _observed_scene_lifetime.lock()));

            if (scene_changed)
            {
                _observed_scene = scene;
                _observed_scene_id = scene ? scene->ID() : ObjectId{};
                _observed_scene_lifetime = scene ? scene->LifetimeReference() : std::weak_ptr<SceneManagement::SceneLifetimeReference>{};
                _search_text.clear();
                _search_input->SetContent("");
                _data_source->SetSearch({});
                _expanded_items_before_search.clear();
                _has_expansion_snapshot = false;
                _pending_streaming_refresh = false;
                _streaming_refresh_elapsed = 0.0f;
                _data_source->SetScene(scene);
                _tree_view->SetDataSource(scene ? _data_source.get() : nullptr);
                ++_metrics._full_refresh_count;
                _observed_structure_revision = scene ? scene->StructureRevision() : 0;
                _observed_non_streaming_structure_revision = scene ? scene->NonStreamingStructureRevision() : 0;
                _observed_edit_revision = scene ? scene->EditRevision() : 0;
                if (scene)
                {
                    UpdateSceneTitle(scene);
                    SyncSelectionFromEngine();
                }
                else
                {
                    UpdateSceneTitle(nullptr);
                }
            }
            else if (scene)
            {
                static constexpr f32 kStreamingRefreshThrottleSeconds = 0.15f;
                const u64 structure_rev = scene->StructureRevision();
                const u64 non_streaming_rev = scene->NonStreamingStructureRevision();
                const u64 edit_rev = scene->EditRevision();
                const bool non_streaming_changed = non_streaming_rev != _observed_non_streaming_structure_revision;
                const bool streaming_changed = (structure_rev != _observed_structure_revision) && !non_streaming_changed;
                const bool edited = edit_rev != _observed_edit_revision;
                // Play-mode scripts rewrite transforms every frame, and each write bumps the edit
                // revision. Rebuilding all rows for those runtime mutations costs more than the frame
                // they describe, so while playing the tree only follows structural changes.
                const bool needs_immediate_edit = edited && !Application::Get()._is_playing_mode;
                if (streaming_changed)
                {
                    _pending_streaming_refresh = true;
                    ++_metrics._streaming_batches_seen;
                }
                if (non_streaming_changed || needs_immediate_edit)
                {
                    FlushTreeChanges(scene, non_streaming_changed || _pending_streaming_refresh, needs_immediate_edit);
                    _pending_streaming_refresh = false;
                    _streaming_refresh_elapsed = 0.0f;
                }
                else if (_pending_streaming_refresh)
                {
                    _streaming_refresh_elapsed += dt;
                    auto *streaming = SceneMgr::Get().Streaming();
                    const bool settled = (streaming == nullptr || streaming->IsSettled());
                    if (_was_hidden || settled || _streaming_refresh_elapsed >= kStreamingRefreshThrottleSeconds)
                    {
                        FlushTreeChanges(scene, true, false);
                        _pending_streaming_refresh = false;
                        _streaming_refresh_elapsed = 0.0f;
                        if (streaming != nullptr && !settled)
                            ++_metrics._throttled_flush_count;
                        else
                            ++_metrics._settle_flush_count;
                    }
                    else
                    {
                        ++_metrics._coalesced_skip_count;
                    }
                }
                else if (edited)
                {
                    _observed_edit_revision = edit_rev;
                }
            }
            _was_hidden = false;
            UpdateSceneTitle(scene);
            SyncGameUIAuthoring(scene);

            u64 sel_rev = Selection::Revision();
            if (sel_rev != _observed_selection_revision)
            {
                if (_pending_streaming_refresh && scene != nullptr)
                {
                    FlushTreeChanges(scene, true, false);
                    _pending_streaming_refresh = false;
                    _streaming_refresh_elapsed = 0.0f;
                }
                _observed_selection_revision = sel_rev;
                SyncSelectionFromEngine();
            }

            if (IsFocus() && Input::IsKeyJustPressed(EKey::kF) &&
                (Input::IsKeyDown(EKey::kCONTROL) || Input::IsKeyDown(EKey::kLCONTROL) ||
                 Input::IsKeyDown(EKey::kRCONTROL)))
            {
                _search_input->RequestFocus();
                _search_input->SetCursorToEnd();
            }
        }

        void WorldOutline::SyncSelectionFromEngine()
        {
            auto* scene = SceneMgr::Get().ActiveScene();
            if (!scene)
            {
                _tree_view->ClearSelection(false);
            }
            else
            {
                Vector<TreeItemId> selected_items;
                for (ECS::Entity entity : Selection::SelectedEntities())
                {
                    if (!scene->IsValidEntity(entity))
                        continue;
                    const TreeItemId item = SceneTreeDataSource::ToTreeItem(entity);
                    selected_items.push_back(item);
                    _tree_view->ExpandParents(item);
                }
                _tree_view->SetSelectedItems(selected_items, false);
                if (!selected_items.empty())
                    _tree_view->ScrollItemIntoView(selected_items.front());
            }
        }

        void WorldOutline::ShowEntityContextMenu(ECS::Entity entity, Vector2f position)
        {
            auto* scene = SceneMgr::Get().ActiveScene();
            if (!scene) return;

            auto& reg = scene->GetRegister();
            auto* tag = reg.GetComponent<ECS::TagComponent>(entity);
            String entity_name = tag ? tag->_name : "Entity";
            bool has_parent = false;
            if (auto* hier = reg.GetComponent<ECS::CHierarchy>(entity))
                has_parent = (hier->_parent != ECS::kInvalidEntity && !scene->IsSceneRoot(hier->_parent));

            Vector<ECS::Entity> selected_entities;
            for (TreeItemId selected_item : _tree_view->GetSelectedItems())
            {
                const ECS::Entity selected_entity = SceneTreeDataSource::ToEntity(selected_item);
                if (scene->IsValidEntity(selected_entity))
                    selected_entities.push_back(selected_entity);
            }
            bool context_entity_selected = false;
            for (ECS::Entity selected_entity : selected_entities)
            {
                if (selected_entity == entity)
                {
                    context_entity_selected = true;
                    break;
                }
            }
            if (!context_entity_selected)
                selected_entities.push_back(entity);

            Vector<PopupMenuAction> actions;

            actions.push_back({"Rename", [this, entity]() { BeginEntityRename(entity); }});

            actions.push_back({"Duplicate", [scene, selected_entities]()
            {
                Vector<ECS::Entity> duplicate_roots;
                for (ECS::Entity selected_entity : selected_entities)
                {
                    if (!scene->IsValidEntity(selected_entity))
                        continue;

                    bool has_selected_ancestor = false;
                    for (ECS::Entity potential_ancestor : selected_entities)
                    {
                        if (potential_ancestor != selected_entity &&
                            scene->IsDescendantOf(selected_entity, potential_ancestor))
                        {
                            has_selected_ancestor = true;
                            break;
                        }
                    }
                    if (!has_selected_ancestor)
                        duplicate_roots.push_back(selected_entity);
                }

                Vector<ECS::Entity> duplicated_entities;
                for (ECS::Entity duplicate_root : duplicate_roots)
                {
                    const ECS::Entity duplicated_entity = scene->DuplicateEntity(duplicate_root);
                    if (duplicated_entity != ECS::kInvalidEntity)
                        duplicated_entities.push_back(duplicated_entity);
                }

                for (ECS::Entity selected_entity : selected_entities)
                    Selection::RemoveSlection(selected_entity);
                for (ECS::Entity duplicated_entity : duplicated_entities)
                    Selection::AddSelection(duplicated_entity);
            }});

            actions.push_back({selected_entities.size() > 1u ? "Copy Entity GUIDs" : "Copy Entity GUID",
                               [scene, selected_entities]()
            {
                String guids;
                for (ECS::Entity selected_entity : selected_entities)
                {
                    if (!scene->IsValidEntity(selected_entity))
                        continue;
                    if (!guids.empty())
                        guids.push_back('\n');
                    guids += scene->GetEntityGuid(selected_entity).ToString();
                }
                Clipboard::SetText(guids);
            }});

            actions.push_back({"Create Empty Child", [scene, entity]()
            {
                auto child = scene->AddObject("GameObject");
                scene->Reparent(child, entity);
                Selection::SetSelection(child);
            }});

            if (reg.HasComponent<ECS::CCamera>(entity))
            {
                actions.push_back({"Align View to Camera", [scene, entity]()
                {
                    if (!scene->IsValidEntity(entity))
                        return;

                    auto &register_ref = scene->GetRegister();
                    auto *transform = register_ref.GetComponent<ECS::TransformComponent>(entity);
                    auto *camera_component = register_ref.GetComponent<ECS::CCamera>(entity);
                    auto *editor = EditorApp::GetEditor();
                    Render::Camera *scene_camera = editor != nullptr ? editor->GetSceneCamera() : nullptr;
                    if (transform == nullptr || camera_component == nullptr || scene_camera == nullptr)
                        return;

                    const Matrix4x4f &world_matrix = transform->GetWorldMatrix();
                    auto &camera = camera_component->_camera;
                    camera.Position(Vector3f(world_matrix[3][0], world_matrix[3][1], world_matrix[3][2]));
                    camera.Rotation(transform->GetRotation());
                    camera.RecalculateMatrix(true);
                    editor->GetSceneCameraController().SnapTo(camera);
                }});

                actions.push_back({"Align Camera to View", [scene, entity]()
                {
                    if (!scene->IsValidEntity(entity))
                        return;

                    auto &register_ref = scene->GetRegister();
                    auto *transform = register_ref.GetComponent<ECS::TransformComponent>(entity);
                    auto *editor = EditorApp::GetEditor();
                    Render::Camera *scene_camera = editor != nullptr ? editor->GetSceneCamera() : nullptr;
                    if (transform == nullptr || scene_camera == nullptr)
                        return;

                    Vector3f local_position = scene_camera->Position();
                    Quaternion local_rotation = scene_camera->Rotation();
                    if (auto *hierarchy = register_ref.GetComponent<ECS::CHierarchy>(entity);
                        hierarchy != nullptr && hierarchy->_parent != ECS::kInvalidEntity &&
                        !scene->IsSceneRoot(hierarchy->_parent) && scene->IsValidEntity(hierarchy->_parent))
                    {
                        if (auto *parent_transform = register_ref.GetComponent<ECS::TransformComponent>(hierarchy->_parent))
                        {
                            const Matrix4x4f local_matrix = MatrixTranslation(local_position) *
                                                            Math::MatrixInverse(parent_transform->GetWorldMatrix());
                            local_position = Vector3f(local_matrix[3][0], local_matrix[3][1], local_matrix[3][2]);
                            local_rotation = local_rotation * Quaternion::Inverse(parent_transform->GetRotation());
                        }
                    }

                    const bool position_changed = transform->SetLocalPosition(local_position);
                    const bool rotation_changed = transform->SetLocalRotation(local_rotation);
                    if (position_changed || rotation_changed)
                    {
                        transform->ResetRenderInterpolation();
                        scene->MarkEdited();
                    }
                }});
            }

            if (has_parent)
            {
                actions.push_back({"Detach", [scene, entity]()
                {
                    scene->Detach(entity, true);
                }});
            }

            // The confirmation may outlive both the scene and the original ECS handles.
            Vector<Guid> delete_ids;
            for (auto selected : selected_entities) delete_ids.push_back(scene->GetEntityGuid(selected));
            const auto delete_scene = scene->LifetimeReference();
            actions.push_back({"Delete", [delete_scene, delete_ids, entity_name]()
            {
                const String message = delete_ids.size() > 1u
                    ? std::format("Delete {} selected entities?", delete_ids.size())
                    : std::format("Delete '{}'?", entity_name);
                EditorPopup::ShowConfirmAt(Input::GetGlobalMousePos(),
                    message,
                    [delete_scene, delete_ids]()
                    {
                        auto owner = delete_scene.lock();
                        if (!owner || !owner->_scene || owner->_scene != SceneMgr::Get().ActiveScene()) return;
                        Vector<ECS::Entity> entities;
                        for (const auto &id : delete_ids) entities.push_back(owner->_scene->FindEntity(id));
                        DeleteEntitiesWithUndo(*owner->_scene, entities);
                    }, "Delete");
            }, true});

            EditorPopup::ShowActionMenuAt(position, actions);
        }

        void WorldOutline::UpdateSceneTitle(Scene *scene)
        {
            const bool is_temporary_prefab = SceneMgr::Get().IsTemporaryPrefabScene();
            if (_back_button != nullptr && is_temporary_prefab != _last_is_temporary_prefab)
                _back_button->SetVisible(is_temporary_prefab);
            _last_is_temporary_prefab = is_temporary_prefab;
            if (_scene_title == nullptr)
                return;

            if (scene == nullptr)
            {
                if (_last_scene_title_has_scene || _last_scene_title_text != "No Scene")
                {
                    _last_scene_title_has_scene = false;
                    _last_scene_title_text = "No Scene";
                    _scene_title->SetText(_last_scene_title_text);
                    if (auto *theme = UIManager::Get() != nullptr ? UIManager::Get()->GetTheme() : nullptr)
                        _scene_title->_color = theme->_colors._text_disabled;
                }
                return;
            }

            String title = scene->Name();
            if (is_temporary_prefab && SceneMgr::Get().HasTemporarySceneEdits())
                title.push_back('*');
            const String next_text = std::format("{}  {} objects", title, scene->EntityNum());
            if (!_last_scene_title_has_scene || _last_scene_title_text != next_text)
            {
                _last_scene_title_has_scene = true;
                _last_scene_title_text = next_text;
                _scene_title->SetText(_last_scene_title_text);
                if (auto *theme = UIManager::Get() != nullptr ? UIManager::Get()->GetTheme() : nullptr)
                    _scene_title->_color = theme->_colors._text_primary;
            }
        }

        void WorldOutline::SyncGameUIAuthoring(Scene *scene)
        {
            if (_game_ui_asset_dropdown == nullptr)
                return;
            const auto &scene_mgr = SceneMgr::Get();
            const bool can_edit = scene != nullptr && !scene_mgr.IsPlaying() && !scene_mgr.IsSimulating() &&
                                  !scene_mgr.IsTemporaryScene();
            if (can_edit != _last_can_edit_game_ui)
            {
                _last_can_edit_game_ui = can_edit;
                _game_ui_asset_dropdown->SetInteractiveEnabled(can_edit);
            }
            const Guid selected_guid = scene != nullptr ? scene->GameUIAssetGuid() : Guid::EmptyGuid();
            if (_game_ui_asset_dropdown->GetSelectedGuid() != selected_guid)
                _game_ui_asset_dropdown->SetSelectedGuid(selected_guid, false);
        }

        void WorldOutline::ExitTemporaryPrefabScene()
        {
            auto &scene_mgr = SceneMgr::Get();
            if (!scene_mgr.IsTemporaryPrefabScene())
                return;

            Scene *scene = scene_mgr.ActiveScene();
            if (scene != nullptr && scene_mgr.HasTemporarySceneEdits())
            {
                const Guid &asset_guid = scene_mgr.TemporaryPrefabAssetGuid();
                const String &asset_path = AssetSystem::Get().GuidToAssetPath(asset_guid);
                auto session = AssetSystem::Get().Authoring().BeginEdit(asset_guid);
                auto prefab = session ? std::dynamic_pointer_cast<PrefabAssetDocument>(session->_working) : nullptr;
                if (!prefab || !SceneManagement::PrefabSystem::UpdatePrefabDocument(*scene, scene_mgr.TemporaryPrefabRootEntity(), *prefab))
                {
                    LOG_ERROR("WorldOutline: failed to update prefab document before leaving prefab edit mode");
                }
                else if (!AssetSystem::Get().Authoring().Save(*session))
                {
                    LOG_ERROR("WorldOutline: failed to save prefab asset {}", asset_path);
                }
            }

            Selection::RemoveSlection();
            scene_mgr.CloseTemporaryScene();
        }

        void WorldOutline::BeginEntityRename(ECS::Entity entity)
        {
            auto *scene = SceneMgr::Get().ActiveScene();
            if (scene == nullptr || !scene->IsValidEntity(entity))
                return;

            auto *tag = scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
            String initial = tag ? tag->_name : "";
            const TreeItemId item = SceneTreeDataSource::ToTreeItem(entity);
            _tree_view->ExpandParents(item);
            auto *row = _tree_view->RealizeRowForItem(item);
            if (row == nullptr || row->ChildAt(0u) == nullptr)
                return;

            auto *row_layout = row->ChildAt(0u)->As<HorizontalBox>();
            if (row_layout == nullptr || row_layout->GetChildren().empty())
                return;

            auto *label = row_layout->ChildAt(static_cast<u32>(row_layout->GetChildren().size() - 1u))->As<Text>();
            if (label == nullptr)
                return;

            const ObjectId scene_id = scene->ID();
            const auto scene_lifetime = scene->LifetimeReference();
            EditorPopup::BeginInlineTextInput(row_layout, label, initial,
                [scene, scene_id, scene_lifetime, entity](const String& value) -> std::optional<String>
                {
                    const auto locked_scene = scene_lifetime.lock();
                    auto *active_scene = SceneMgr::Get().ActiveScene();
                    if (locked_scene == nullptr || locked_scene->_scene != scene || active_scene != scene ||
                        scene->ID() != scene_id || !scene->IsValidEntity(entity))
                        return String("Target entity is no longer valid.");
                    String name = value;
                    size_t b = 0, e = name.size();
                    while (b < e && std::isspace(static_cast<unsigned char>(name[b]))) ++b;
                    while (e > b && std::isspace(static_cast<unsigned char>(name[e - 1]))) --e;
                    name = name.substr(b, e - b);
                    if (name.empty()) return String("Name cannot be empty.");
                    if (name.size() > 256) return String("Name too long (max 256).");
                    scene->RenameEntity(entity, name);
                    return std::nullopt;
                });
        }

        void WorldOutline::FocusCameraOnEntity(ECS::Entity entity)
        {
            auto* scene = SceneMgr::Get().ActiveScene();
            if (!scene || scene != _observed_scene || !scene->IsValidEntity(entity)) return;

            auto& reg = scene->GetRegister();
            auto* transform = reg.GetComponent<ECS::TransformComponent>(entity);
            if (!transform) return;

            Vector3f target_pos = transform->_local_transform._position;
            f32 distance = 2.0f;

            if (auto* sm = reg.GetComponent<ECS::StaticMeshComponent>(entity))
            {
                if (!sm->_transformed_aabbs.empty())
                    distance = sm->_transformed_aabbs[0].Diagon() * 1.1f;
            }

            auto& cam_controller = dynamic_cast<EditorApp&>(Application::Get()).GetSceneCameraController();
            if (Camera::sCurrent)
            {
                target_pos += -Camera::sCurrent->Forward() * distance;
                cam_controller.SetTargetPosition(target_pos, true);
            }
        }

        void WorldOutline::OnDropAction(UI::TreeView*, u64 source_item, u64 target_item)
        {
            auto* scene = SceneMgr::Get().ActiveScene();
            if (!scene) return;

            auto src_entity = SceneTreeDataSource::ToEntity(source_item);
            if (!scene->IsValidEntity(src_entity)) return;

            ECS::Entity new_parent = ECS::kInvalidEntity;
            if (target_item != UI::kInvalidTreeItemId)
            {
                new_parent = SceneTreeDataSource::ToEntity(target_item);
                if (!scene->IsValidEntity(new_parent))
                    return;
            }

            EditorCommandManager::Get().ExecuteCommand(MakeScope<SceneQueuedCommand>(
                *scene,
                MakeScope<SceneManagement::ReparentSceneCommand>(src_entity, new_parent, true)));

            _observed_structure_revision = scene->StructureRevision();
            _observed_non_streaming_structure_revision = scene->NonStreamingStructureRevision();
            _observed_edit_revision = scene->EditRevision();
            _pending_streaming_refresh = false;
            ++_metrics._full_refresh_count;
            _tree_view->Refresh();
            _tree_view->SetSelectedItem(source_item, false);
        }

    }// namespace Editor
}// namespace Ailu
