#include <algorithm>
#include "Framework/Common/StringUtils.h"
#include "Widgets/ObjectDetail.h"
#include "Assets/AssetEditor.h"
#include "Dock/DockManager.h"
#include "Common/Selection.h"
#include "EditorApp.h"
#include "Common/EditorTheme.h"
#include "Inspector/ComponentEditors/TagComponentEditor.h"
#include "Common/EditorIconButton.h"
#include "Common/EditorPopup.h"
#include "Common/Undo.h"
#include "Automation/AutomationCommand.h"
#include "Common/SceneStreamingAuthoring.h"
#include "Framework/Common/AssetSystem.h"
#include "Assets/PrefabAsset.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/PrefabSystem.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/UIFramework.h"
#include "UI/Widget.h"
#include "Objects/JsonArchive.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ReflectedPropertyPanel.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "UI/UIRenderer.h"
#include "UI/Style/UITheme.h"
#include "Inspector/PhysicsComponentCommand.h"
#include <cctype>
#include <chrono>

namespace Ailu
{
    using namespace UI;
    using SceneManagement::SceneMgr;
    namespace Editor
    {
        namespace
        {
            bool EditPhysicsComponent(SceneManagement::Scene &scene, ECS::Entity entity, ECS::ComponentTypeId type, bool add)
            {
                const auto owner = std::dynamic_pointer_cast<SceneManagement::Scene>(scene.SharedFromThis());
                if (!owner) return false;
                if (type == ECS::CRigidBody::StaticComponentTypeId())
                    return EditorCommandManager::Get().ExecuteCommand(
                        MakeScope<PhysicsComponentCommand<ECS::CRigidBody>>(owner, entity, add))._success;
                if (type == ECS::CCollider::StaticComponentTypeId())
                    return EditorCommandManager::Get().ExecuteCommand(
                        MakeScope<PhysicsComponentCommand<ECS::CCollider>>(owner, entity, add))._success;
                return false;
            }

            class ComponentDisclosureButton final : public UI::Button
            {
            public:
                explicit ComponentDisclosureButton(UI::CollapsibleView *block)
                    : UI::Button(""), _block(block), _atlas(LoadEditorIconAtlas())
                {
                    Name("ComponentDisclosure");
                    SetStyleId("Editor.IconButton");
                    OnMouseClick() += [this](UI::UIEvent &event)
                    {
                        _block->SetCollapsed(!_block->IsCollapsed());
                        event._is_handled = true;
                    };
                }
                void Update(f32 dt) override
                {
                    UI::Button::Update(dt);
                    if (_collapsed != _block->IsCollapsed())
                    {
                        _collapsed = _block->IsCollapsed();
                        InvalidatePaint();
                    }
                }
            private:
                void RenderImpl(UI::UIRenderer &renderer) override
                {
                    const auto *visual = GetCurrentVisual();
                    renderer.DrawVisual(_arrange_rect, _matrix, *visual, this);
                    const Vector4f rect{_arrange_rect.x + (_arrange_rect.z - 12.0f) * 0.5f,
                                        _arrange_rect.y + (_arrange_rect.w - 12.0f) * 0.5f, 12.0f, 12.0f};
                    DrawEditorIcon(renderer, _atlas.get(), _block->IsCollapsed() ? EEditorIcon::ChevronRight :
                                   EEditorIcon::ChevronDown, rect, _matrix, visual->_content_color);
                }
                UI::CollapsibleView *_block;
                Ref<Render::Texture2D> _atlas;
                bool _collapsed = false;
            };

            const char *StreamingPolicyName(EEntityStreamingPolicy policy)
            {
                switch (policy)
                {
                case EEntityStreamingPolicy::kAlwaysLoaded: return "Always Loaded";
                case EEntityStreamingPolicy::kDistance: return "Distance";
                case EEntityStreamingPolicy::kManual: return "Manual";
                default: return "Inherit";
                }
            }

            const char *StreamingPolicySourceName(SceneManagement::EStreamingPolicySource source)
            {
                switch (source)
                {
                case SceneManagement::EStreamingPolicySource::kScene: return "Scene default";
                case SceneManagement::EStreamingPolicySource::kConfigurationGroup: return "Configuration group";
                case SceneManagement::EStreamingPolicySource::kEntityOverride: return "Entity override";
                case SceneManagement::EStreamingPolicySource::kRequiredResident: return "Required resident";
                default: return "Unknown";
                }
            }

            UI::CollapsibleView *BuildSceneStreamingSection(UI::VerticalBox *parent, SceneManagement::Scene &scene,
                                                            const Vector<ECS::Entity> &selected_entities)
            {
                if (selected_entities.empty())
                    return nullptr;
                auto *block = parent->AddChild<UI::CollapsibleView>("Scene Streaming");
                block->SetStyleId("Editor.SectionHeader");
                block->GetSlotAs<UI::LinearSlot>().Margin(UI::Padding(0.0f, 2.0f, 0.0f, 2.0f))
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                auto *content = static_cast<UI::VerticalBox *>(block->GetContent()->AddChild<UI::VerticalBox>());
                content->SetPadding(UI::Padding(6.0f, 2.0f, 6.0f, 4.0f));

                Vector<Guid> selected_guids;
                selected_guids.reserve(selected_entities.size());
                for (ECS::Entity entity : selected_entities)
                {
                    if (const Guid *guid = scene.FindEntityGuid(entity))
                        selected_guids.push_back(*guid);
                }
                Vector<SceneStreamingRootView> roots;
                String error;
                if (!SceneStreamingAuthoring::DescribeRoots(scene, selected_guids, roots, &error))
                {
                    AddInfoRow(content, "Streaming")->SetText(error.empty() ? "Unable to resolve streaming groups" : error, false);
                    return block;
                }

                const bool one_policy = !roots.empty() && std::all_of(roots.begin() + 1, roots.end(), [&](const auto &root)
                { return root._effective_policy == roots.front()._effective_policy; });
                const bool one_source = !roots.empty() && std::all_of(roots.begin() + 1, roots.end(), [&](const auto &root)
                { return root._policy_source == roots.front()._policy_source; });
                const bool one_group = !roots.empty() && std::all_of(roots.begin() + 1, roots.end(), [&](const auto &root)
                { return root._configuration_group_guid == roots.front()._configuration_group_guid; });
                u32 entity_count = 0u;
                for (const auto &root : roots)
                    entity_count += root._entity_count;
                AddInfoRow(content, "Selection")->SetText(std::format("{} streaming groups | {} entities", roots.size(), entity_count), false);
                if (!roots.empty())
                {
                    AddInfoRow(content, "Effective Policy")->SetText(one_policy ? StreamingPolicyName(roots.front()._effective_policy) : "Mixed", false);
                    AddInfoRow(content, "Policy Source")->SetText(one_source ? StreamingPolicySourceName(roots.front()._policy_source) : "Mixed", false);
                    if (one_group && !roots.front()._configuration_group_guid.IsEmpty())
                        AddInfoRow(content, "Configuration Group")->SetText(roots.front()._configuration_group_name, false);
                    else if (!one_group)
                        AddInfoRow(content, "Configuration Group")->SetText("Mixed", false);

                    Vector<String> reasons;
                    for (const auto &root : roots)
                    {
                        if (!root._policy_reason.empty() &&
                            std::find(reasons.begin(), reasons.end(), root._policy_reason) == reasons.end())
                            reasons.push_back(root._policy_reason);
                    }
                    if (!reasons.empty())
                        AddInfoRow(content, "Resident Reason")->SetText(roots.size() == 1u ? reasons.front() :
                            std::format("{} residency reason(s); inspect groups in Scene Settings", reasons.size()), false);

                    if (roots.size() == 1u)
                    {
                        AddInfoRow(content, "Group Root")->SetText(std::format("{} ({})", roots.front()._name,
                            roots.front()._root_guid.ToString()), false);
                        if (roots.front()._effective_policy == EEntityStreamingPolicy::kDistance)
                        {
                            AddInfoRow(content, "Load / Unload")->SetText(std::format("{:.1f} / {:.1f}",
                                roots.front()._load_distance, roots.front()._unload_distance), false);
                            AddInfoRow(content, "Bounds")->SetText(roots.front()._bounds_valid ? "Baked" : "Missing", false);
                        }
                    }
                }
                auto *open_settings = AddButtonRow(content, "Settings", "Open Scene Settings");
                open_settings->OnMouseClick() += [](UI::UIEvent &event)
                {
                    DockManager::Get().EnsureDockVisible("Ailu::Editor::SceneSettingsWindow");
                    event._is_handled = true;
                };
                return block;
            }

            Vector<ECS::ComponentTypeId> CollectComponentSignature(const SceneManagement::Scene &scene,
                                                                   const Vector<ECS::Entity> &entities)
            {
                Vector<ECS::ComponentTypeId> types;
                if (entities.empty())
                    return types;
                auto &registry = const_cast<ECS::Register &>(scene.GetRegister());
                for (const ComponentEditorInfo &info : ComponentEditorRegistry::Get().Components())
                {
                    if (!info._has_component)
                        continue;
                    if (std::all_of(entities.begin(), entities.end(), [&](ECS::Entity target)
                        { return info._has_component(registry, target); }))
                        types.push_back(info._component_type);
                }
                return types;
            }

            Vector<Guid> CollectSelectedRootGuids(const SceneManagement::Scene &scene,
                                                  const Vector<ECS::Entity> &entities)
            {
                Vector<Guid> root_guids;
                root_guids.reserve(entities.size());
                const auto &registry = scene.GetRegister();
                for (ECS::Entity current : entities)
                {
                    u32 guard = 0u;
                    while (scene.IsValidEntity(current))
                    {
                        const auto *hierarchy = registry.GetComponent<ECS::CHierarchy>(current);
                        if (hierarchy == nullptr || hierarchy->_parent == ECS::kInvalidEntity ||
                            scene.IsSceneRoot(hierarchy->_parent))
                            break;
                        current = hierarchy->_parent;
                        if (++guard > scene.EntityNum() + 1u)
                            break;
                    }
                    const Guid *guid = scene.FindEntityGuid(current);
                    root_guids.push_back(guid != nullptr ? *guid : Guid::EmptyGuid());
                }
                return root_guids;
            }

        }// namespace

        UI::CollapsibleView *ObjectDetail::CreateComponentBlock(const ComponentEditorInfo &info, ECS::Entity entity, bool allow_remove, UI::CheckBox *&enabled_checkbox)
        {
            auto block = _vb->AddChild<UI::CollapsibleView>(info._display_name);
            block->SetStyleId("Editor.SectionHeader");
            block->GetSlotAs<UI::LinearSlot>().Margin(UI::Padding(0.0f, 2.0f, 0.0f, 2.0f))
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);

            if (auto *header_box = static_cast<UI::LinearBox *>(block->GetHeader()))
            {
                if (auto *title_widget = header_box->ChildAt(0))
                    title_widget->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);

                auto *disclosure = header_box->AddChild<ComponentDisclosureButton>(block);
                disclosure->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill).Size({18.0f, 24.0f});
                header_box->MoveChild(disclosure, 0u);

                // Physics enablement uses the same undo/Prefab transaction as the configuration rows.
                if (_selected_entities.size() == 1 && info._is_enableable && info._is_enabled && info._set_enabled &&
                    info._component_type != ECS::CRigidBody::StaticComponentTypeId() && info._component_type != ECS::CCollider::StaticComponentTypeId())
                {
                    enabled_checkbox = header_box->AddChild<UI::CheckBox>();
                    enabled_checkbox->SetSwitchAppearance(true);
                    enabled_checkbox->SetChecked(info._is_enabled(SceneMgr::Get().ActiveScene()->GetRegister(), entity));
                    enabled_checkbox->GetSlotAs<UI::LinearSlot>()
                        .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                        .Size({30.0f, UI::CollapsibleView::s_header_height});
                    // Camera binds its header switch through the same InspectorField as multi-selection.
                    if (info._component_type != ECS::CCamera::StaticComponentTypeId())
                    {
                        auto is_current = MakeIsCurrentPredicate(&info);
                        enabled_checkbox->_on_click += [&info, entity, scene = _selected_scene, is_current](bool checked)
                        {
                            if (!is_current() || scene == nullptr)
                                return;
                            info._set_enabled(scene->GetRegister(), entity, checked);
                            scene->MarkEdited();
                        };
                    }
                }
            }

            if (allow_remove && info._allow_remove)
            {
                auto *header_box = static_cast<UI::LinearBox *>(block->GetHeader());
                auto *remove_btn = header_box->AddChild<EditorIconButton>(EEditorIcon::More);
                remove_btn->Name("ComponentActions");
                remove_btn->SetStyleId("Editor.IconButton");
                remove_btn->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                    .Size({30.0f, UI::CollapsibleView::s_header_height});
                Weak<UI::CollapsibleView> weak_block = std::dynamic_pointer_cast<UI::CollapsibleView>(block->SharedFromThis());
                remove_btn->OnMouseClick() += [this, &info, weak_block, entity](UI::UIEvent &e)
                {
                    auto *scene = SceneMgr::Get().ActiveScene();
                    if (scene == nullptr)
                        return;
                    auto is_current = MakeIsCurrentPredicate(&info);
                    const u64 non_streaming_rev = scene->NonStreamingStructureRevision();
                    const u64 expected_generation = _rebuild_guard ? *_rebuild_guard : 0u;
                    Weak<u64> weak_guard = _rebuild_guard;
                    Vector<PopupMenuAction> actions;
                    actions.push_back({"Remove Component", [this, &info, weak_block, entity, scene, is_current, non_streaming_rev, weak_guard, expected_generation]()
                    {
                        const auto guard = weak_guard.lock();
                        if (!guard || *guard != expected_generation || !is_current() ||
                            scene->NonStreamingStructureRevision() != non_streaming_rev)
                            return;
                        if (entity != ECS::kInvalidEntity)
                        {
                            if (info._remove_component)
                            {
                                if (!EditPhysicsComponent(*scene, entity, info._component_type, false))
                                {
                                    info._remove_component(scene->GetRegister(), entity);
                                    scene->MarkStructureChanged();
                                }
                            }
                            _needs_rebuild = true;
                        }
                        else if (auto locked_block = weak_block.lock())
                        {
                            _vb->RemoveChild(locked_block.get());
                        }
                    }, true});
                    EditorPopup::ShowActionMenuAt(e._mouse_position, actions);
                    e._is_handled = true;
                };
            }

            return block;
        }

        std::function<bool()> ObjectDetail::MakeIsCurrentPredicate(const ComponentEditorInfo *info) const
        {
            SceneManagement::Scene *scene = _selected_scene;
            const ObjectId scene_id = _selected_scene_id;
            const std::weak_ptr<SceneManagement::SceneLifetimeReference> scene_lifetime = _selected_scene_lifetime;
            const u64 selection_revision = Selection::Revision();
            const Vector<ECS::Entity> entities = _selected_entities;
            const Weak<u64> weak_guard = _rebuild_guard;
            const u64 expected_generation = _rebuild_guard ? *_rebuild_guard : 0u;
            return [scene, scene_id, scene_lifetime, selection_revision, entities, info, weak_guard, expected_generation]()
            {
                const auto guard = weak_guard.lock();
                if (!guard || *guard != expected_generation)
                    return false;
                const auto lifetime = scene_lifetime.lock();
                if (scene == nullptr || !lifetime || lifetime->_scene != scene || scene->ID() != scene_id ||
                    SceneMgr::Get().ActiveScene() != scene || Selection::Revision() != selection_revision ||
                    entities.empty())
                    return false;
                auto &registry = scene->GetRegister();
                for (ECS::Entity entity : entities)
                {
                    if (!scene->IsValidEntity(entity))
                        return false;
                    if (info != nullptr && info->_has_component && !info->_has_component(registry, entity))
                        return false;
                }
                return true;
            };
        }

        ComponentEditorContext ObjectDetail::BuildContext(const ComponentEditorInfo &info, UI::CollapsibleView *block)
        {
            ComponentEditorContext context;
            context._scene = _selected_scene != nullptr ? _selected_scene : SceneMgr::Get().ActiveScene();
            context._entity = _selected_entity;
            context._entities = _selected_entities;
            context._is_current = MakeIsCurrentPredicate(&info);
            context._component_info = &info;
            context._content = static_cast<UI::VerticalBox *>(block->GetContent()->AddChild<UI::VerticalBox>());
            context._content->SetPadding(UI::Padding(0.0f));
            const Weak<u64> weak_guard = _rebuild_guard;
            const u64 expected_generation = _rebuild_guard ? *_rebuild_guard : 0u;
            context._request_rebuild = [this, weak_guard, expected_generation]()
            {
                const auto guard = weak_guard.lock();
                if (guard && *guard == expected_generation)
                    _needs_rebuild = true;
            };
            return context;
        }

        ObjectDetail::ObjectDetail() : DockWindow("Object Detail"), _icon_atlas(LoadEditorIconAtlas())
        {
            auto *root_layout = _content_root->AddChild<UI::VerticalBox>();
            root_layout->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            _root = root_layout->AddChild<UI::ScrollView>();
            _root->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            _vb = _root->AddChild<UI::VerticalBox>();
            _vb->SetPadding(UI::Padding(8.0f, 6.0f, 8.0f, 8.0f));
            _vb->InvalidateLayout();
            auto name_row = _vb->AddChild<UI::HorizontalBox>();
            _entity_enabled_checkbox = name_row->AddChild<UI::CheckBox>();
            _entity_enabled_checkbox->SetSwitchAppearance(true);
            _entity_enabled_checkbox->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                    .Size({30.0f, UI::CollapsibleView::s_header_height});
            _entity_enabled_checkbox->_on_click += [this](bool checked)
            {
                auto *scene = SceneMgr::Get().ActiveScene();
                const auto lifetime = _selected_scene_lifetime.lock();
                if (scene != nullptr && scene == _selected_scene && lifetime && lifetime->_scene == scene &&
                    scene->ID() == _selected_scene_id && _selected_entities.size() == 1 &&
                    scene->IsValidEntity(_selected_entity))
                    scene->SetEntityEnabled(_selected_entity, checked);
            };
            _name_text = name_row->AddChild<UI::Text>("Name");
            _name_text->SetFontRole(UI::EUIFontRole::kEmphasis);
            ApplyEditorTextColor(_name_text);
            _name_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            _add_component_button = root_layout->AddChild<EditorIconButton>(EEditorIcon::Plus, "Add Component");
            _add_component_button->SetStyleId("Editor.AddComponent");
            _single_entity_buttons.push_back(_add_component_button);
            _add_component_button->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                .Size({0.0f, 28.0f}).Margin(UI::Padding(12.0f, 8.0f, 12.0f, 10.0f));
            _add_component_button->OnMouseClick() += [this](UI::UIEvent &e)
            {
                ShowAddComponentPopup(e._current_target);
                e._is_handled = true;
            };
            auto *prefab_actions = _vb->AddChild<UI::HorizontalBox>();
            auto *unpack_button = prefab_actions->AddChild<UI::Button>();
            unpack_button->SetText("Unpack");
            ApplyEditorButtonStyle(unpack_button);
            _single_entity_buttons.push_back(unpack_button);
            _prefab_buttons.push_back(unpack_button);
            unpack_button->SetVisibility(UI::EVisibility::kCollapsed);
            unpack_button->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kFixed)
                    .Size({52.0f, UI::CollapsibleView::s_header_height});
            unpack_button->OnMouseClick() += [this](UI::UIEvent &e)
            {
                auto *scene = SceneMgr::Get().ActiveScene();
                if (_selected_entities.size() == 1 && scene != nullptr && _selected_entity != ECS::kInvalidEntity &&
                    SceneManagement::PrefabSystem::Unpack(*scene, _selected_entity))
                    _needs_rebuild = true;
                e._is_handled = true;
            };
            auto add_prefab_action = [this, prefab_actions](StringView text, auto &&action)
            {
                auto *button = prefab_actions->AddChild<UI::Button>();
                button->SetText(String(text));
                ApplyEditorButtonStyle(button);
                _single_entity_buttons.push_back(button);
                _prefab_buttons.push_back(button);
                button->SetVisibility(UI::EVisibility::kCollapsed);
                button->GetSlotAs<UI::LinearSlot>()
                        .SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kFixed)
                        .Size({52.0f, UI::CollapsibleView::s_header_height});
                button->OnMouseClick() += [this, action = std::forward<decltype(action)>(action)](UI::UIEvent &e)
                {
                    auto *scene = SceneMgr::Get().ActiveScene();
                    if (_selected_entities.size() == 1 && scene != nullptr && _selected_entity != ECS::kInvalidEntity)
                    {
                        const Guid *root_guid = scene->FindEntityGuid(_selected_entity);
                        if (root_guid != nullptr)
                        {
                            const auto it = std::find_if(scene->PrefabInstances().begin(), scene->PrefabInstances().end(),
                                                         [root_guid](const SceneManagement::PrefabInstance &instance)
                                                         { return instance._root_entity == *root_guid; });
                            if (it != scene->PrefabInstances().end() && !it->_prefab_asset.IsEmpty())
                            {
                                AssetSystem::Get().LoadSnapshot<PrefabAssetDocument>(it->_prefab_asset);
                                if (Ref<PrefabAssetDocument> prefab = AssetSystem::Get().GetHandle<PrefabAssetDocument>(it->_prefab_asset).ResolveMutableSnapshot())
                                {
                                    action(*scene, _selected_entity, *prefab);
                                    _needs_rebuild = true;
                                }
                            }
                        }
                    }
                    e._is_handled = true;
                };
            };
            auto *refresh_button = prefab_actions->AddChild<UI::Button>();
            refresh_button->SetText("Refresh");
            ApplyEditorButtonStyle(refresh_button);
            _single_entity_buttons.push_back(refresh_button);
            _prefab_buttons.push_back(refresh_button);
            refresh_button->SetVisibility(UI::EVisibility::kCollapsed);
            refresh_button->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kFixed)
                    .Size({52.0f, UI::CollapsibleView::s_header_height});
            refresh_button->OnMouseClick() += [this](UI::UIEvent &e)
            {
                if (auto *scene = SceneMgr::Get().ActiveScene(); _selected_entities.size() == 1 && scene != nullptr &&
                    _selected_entity != ECS::kInvalidEntity &&
                    SceneManagement::PrefabSystem::Refresh(*scene, _selected_entity))
                    _needs_rebuild = true;
                e._is_handled = true;
            };
            add_prefab_action("Revert All", [](SceneManagement::Scene &scene, ECS::Entity root, const PrefabAssetDocument &prefab)
            { SceneManagement::PrefabSystem::RevertAll(scene, root, prefab); });
            add_prefab_action("Apply", [](SceneManagement::Scene &scene, ECS::Entity root, PrefabAssetDocument &prefab)
            {
                const Guid guid = AssetSystem::Get().GetAssetGuid(&prefab);
                auto session = AssetSystem::Get().Authoring().BeginEdit(guid);
                auto working = session ? std::dynamic_pointer_cast<PrefabAssetDocument>(session->_working) : nullptr;
                if (!working)
                    return;
                const auto before = CaptureAssetObject(session);
                if (SceneManagement::PrefabSystem::UpdatePrefabDocument(scene, root, *working))
                {
                    const auto after = CaptureAssetObject(session);
                    if (before != after)
                        EditorCommandManager::Get().ExecuteCommand(
                            MakeScope<AssetSnapshotCommand>(session, before, after, "Apply Prefab"));
                }
            });
            _vb->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);

            _selection_subscription = Selection::on_selection_changed += [this]()
            {
                _needs_rebuild = true;
            };
        }
        ObjectDetail::~ObjectDetail()
        {
            if (_rebuild_guard)
                *_rebuild_guard = 0u;
            Selection::on_selection_changed.Unsubscribe(_selection_subscription);
            ClearComponentEntries();
            if (EditorApp::GetEditor() && EditorApp::GetEditor()->CanPersistWorkspace())
            {
                JsonArchive ar;
                ar << *_content_widget;
                ar.Save((EditorApp::GetUserStateDirectory() / L"ObjectDetailLayout.json").wstring());
            }
        }

        void ObjectDetail::ShowAddComponentPopup(UI::UIElement *anchor)
        {
            auto *scene = SceneMgr::Get().ActiveScene();
            if (_selected_entities.size() != 1 || _selected_entity == ECS::kInvalidEntity || scene == nullptr || anchor == nullptr)
                return;

            auto popup = MakeRef<UI::VerticalBox>();
            popup->Name("AddComponentPopup");
            popup->SetPadding(UI::Padding(4.0f));

            auto search = popup->AddChild<UI::InputBlock>("Search components...");
            search->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                    .Size({300.0f, 28.0f});

            auto list_view = popup->AddChild<UI::ListView>();
            list_view->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                    .Size({300.0f, 240.0f});
            list_view->SetViewportHeight(240.0f);

            const auto &all_components = ComponentEditorRegistry::Get().Components();
            const ObjectId scene_id = scene->ID();
            const std::weak_ptr<SceneManagement::SceneLifetimeReference> scene_lifetime = scene->LifetimeReference();
            const u64 selection_revision = Selection::Revision();
            const ECS::Entity target_entity = _selected_entity;
            const Weak<u64> weak_guard = _rebuild_guard;
            const u64 expected_generation = _rebuild_guard ? *_rebuild_guard : 0u;
            auto populate = std::make_shared<std::function<void(const String &)>>();
            *populate = [this, list_view, scene, scene_id, scene_lifetime, selection_revision, target_entity,
                         weak_guard, expected_generation, all_components](const String &query)
            {
                const auto lifetime = scene_lifetime.lock();
                if (!lifetime || lifetime->_scene != scene || scene->ID() != scene_id ||
                    SceneMgr::Get().ActiveScene() != scene || !scene->IsValidEntity(target_entity))
                    return;
                list_view->ClearItems();
                const String lowered_query = StringUtils::ToLowerAscii(query);
                auto &scene_register = scene->GetRegister();
                for (const auto &comp_info : all_components)
                {
                    if (!comp_info._allow_add)
                        continue;
                    if (comp_info._has_component && comp_info._has_component(scene_register, target_entity))
                        continue;
                    if (StringUtils::ToLowerAscii(comp_info._display_name).find(lowered_query) == String::npos)
                        continue;

                    auto item_text = MakeRef<UI::Text>(comp_info._display_name);
                    item_text->OnMouseClick() += [this, comp_info, scene, scene_id, scene_lifetime, selection_revision,
                                                  target_entity, weak_guard, expected_generation](UI::UIEvent &e)
                    {
                        const auto lifetime = scene_lifetime.lock();
                        const auto guard = weak_guard.lock();
                        if (!guard || *guard != expected_generation || !lifetime || lifetime->_scene != scene ||
                            scene->ID() != scene_id || SceneMgr::Get().ActiveScene() != scene ||
                            Selection::Revision() != selection_revision || !scene->IsValidEntity(target_entity))
                            return;
                        auto &scene_register = scene->GetRegister();
                        if (comp_info._has_component && !comp_info._has_component(scene_register, target_entity))
                        {
                            if (!EditPhysicsComponent(*scene, target_entity, comp_info._component_type, true))
                            {
                                comp_info._add_component(scene_register, target_entity);
                                scene->MarkStructureChanged();
                            }
                            _needs_rebuild = true;
                        }
                        UI::UIManager::Get()->HidePopup();
                        e._is_handled = true;
                    };
                    list_view->AddItem(item_text);
                }
            };
            search->_on_content_changed += [populate](String query)
            {
                (*populate)(query);
            };
            (*populate)(String{});

            const auto abs_rect = anchor->GetArrangeRect();
            popup->GetSlot()->Size({308.0f, 280.0f});
            Vector2f show_pos = abs_rect.xy;
            show_pos.y += abs_rect.w;
            UI::UIManager::Get()->ShowPopupAt(show_pos.x, show_pos.y, popup);
        }

        void ObjectDetail::ClearComponentEntries()
        {
            if (_rebuild_guard)
                ++(*_rebuild_guard);
            if (_streaming_block != nullptr)
            {
                _vb->RemoveChild(_streaming_block);
                _streaming_block = nullptr;
            }
            for (auto &entry : _component_entries)
            {
                // Custom editors must dismiss owner popups before dropdown controls are detached/destroyed.
                entry._custom_editor.reset();
                if (entry._block != nullptr)
                {
                    _vb->RemoveChild(entry._block);
                }
            }
            _component_entries.clear();
        }

        void ObjectDetail::BuildComponentEntry(const ComponentEditorInfo &info, ECS::Entity entity)
        {
            ObjectDetailComponentEntry entry;
            entry._component_info = &info;

            auto *scene = _selected_scene != nullptr ? _selected_scene : SceneMgr::Get().ActiveScene();
            if (scene == nullptr)
                return;

            UI::CheckBox *enabled_checkbox = nullptr;
            entry._block = CreateComponentBlock(info, entity, _selected_entities.size() == 1 && info._allow_remove, enabled_checkbox);

            entry._custom_editor = ComponentEditorRegistry::Get().CreateEditor(info, _selected_entities.size() > 1);
            if (entry._custom_editor != nullptr)
            {
                auto context = BuildContext(info, entry._block);
                context._enabled_checkbox = enabled_checkbox;
                auto *tag_editor = dynamic_cast<TagComponentEditor *>(entry._custom_editor.get());
                if (_selected_entities.size() == 1 && tag_editor != nullptr)
                {
                    entry._block->GetHeader()->SetVisibility(UI::EVisibility::kCollapsed);
                    entry._block->SetStyleId("Editor.ObjectMetadata");
                    _vb->MoveChild(entry._block, 1u);
                    tag_editor->BuildCompact(context);
                }
                else
                    entry._custom_editor->Build(context);
            }
            else if (info._reflection_type != nullptr)
            {
                auto context = BuildContext(info, entry._block);
                void *instance = context.ComponentInstance();
                if (instance != nullptr)
                {
                    entry._reflected_panel = MakeScope<ReflectedPropertyPanel>();
                    ReflectedPropertyPanel::BuildArgs args;
                    args._type = info._reflection_type;
                    args._instance = instance;
                    args._resolve_instance = [context]() -> void *
                    {
                        return context.IsCurrent() ? context.ComponentInstance() : nullptr;
                    };
                    args._parent = context._content;
                    args._on_property_changed = [context](const PropertyInfo &)
                    {
                        context.MarkSceneDirty();
                    };
                    entry._reflected_panel->Build(args);
                }
            }

            ApplyEditorPropertyStyles(entry._block->GetContent());
            _component_entries.emplace_back(std::move(entry));
        }

        void ObjectDetail::Rebuild(ECS::Entity entity)
        {
            const auto rebuild_begin = std::chrono::steady_clock::now();
            ClearComponentEntries();

            auto *scene = _selected_scene != nullptr ? _selected_scene : SceneMgr::Get().ActiveScene();
            if (scene == nullptr)
                return;

            _entity_enabled_checkbox->SetChecked(scene->IsEntityEnabled(entity));

            auto &registry = scene->GetRegister();
            _streaming_block = BuildSceneStreamingSection(_vb, *scene, _selected_entities);
            _streaming_authoring_revision = scene->StreamingAuthoringRevision();
            ++_metrics._streaming_section_rebuild_count;

            _selected_component_types.clear();
            for (const ComponentEditorInfo &info : ComponentEditorRegistry::Get().Components())
            {
                if (!info._has_component || !info._has_component(registry, entity))
                    continue;

                if (!std::all_of(_selected_entities.begin(), _selected_entities.end(), [&](ECS::Entity target)
                    { return info._has_component(registry, target); }))
                    continue;

                _selected_component_types.push_back(info._component_type);
                BuildComponentEntry(info, entity);
            }
            _selected_root_guids = CollectSelectedRootGuids(*scene, _selected_entities);
            ++_metrics._rebuild_count;
            _metrics._last_rebuild_ms =
                std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - rebuild_begin).count();
        }

        void ObjectDetail::Update(f32 dt)
        {
            DockWindow::Update(dt);
            _content_widget->SetTextureCacheStaticImage(_icon_atlas);
            if (_content_widget != nullptr && _content_widget->_visibility != UI::EVisibility::kVisible)
            {
                _was_hidden = true;
                ++_metrics._hidden_skip_count;
                return;
            }
            if (_was_hidden)
                _was_hidden = false;

            if (auto *theme = UIManager::Get() != nullptr ? UIManager::Get()->GetTheme() : nullptr;
                theme != nullptr && theme->Revision() != _observed_theme_revision)
            {
                _observed_theme_revision = theme->Revision();
                ApplyEditorTextColor(_name_text, _selected_entities.empty());
                for (ObjectDetailComponentEntry &entry : _component_entries)
                    if (entry._block != nullptr)
                        ApplyEditorPropertyStyles(entry._block->GetContent());
                if (_streaming_block != nullptr)
                    ApplyEditorPropertyStyles(_streaming_block->GetContent());
            }

            auto *scene = SceneMgr::Get().ActiveScene();
            Vector<ECS::Entity> entities;
            if (scene != nullptr)
                for (auto entity : Selection::SelectedEntities())
                    if (scene->IsValidEntity(entity))
                        entities.push_back(entity);
            const ECS::Entity selected = entities.empty() ? ECS::kInvalidEntity : entities.front();
            const bool single_selection = entities.size() == 1;
            _entity_enabled_checkbox->SetInteractiveEnabled(single_selection);
            for (auto *button : _single_entity_buttons)
                button->SetInteractiveEnabled(single_selection);
            bool selected_prefab_root = false;
            if (single_selection && scene != nullptr)
            {
                const Guid *selected_guid = scene->FindEntityGuid(selected);
                if (selected_guid != nullptr)
                    selected_prefab_root = std::any_of(scene->PrefabInstances().begin(), scene->PrefabInstances().end(),
                        [selected_guid](const SceneManagement::PrefabInstance &instance)
                        { return instance._root_entity == *selected_guid && !instance._prefab_asset.IsEmpty(); });
            }
            for (auto *button : _prefab_buttons)
                button->SetVisibility(selected_prefab_root ? UI::EVisibility::kVisible : UI::EVisibility::kCollapsed);
            if (selected == ECS::kInvalidEntity)
            {
                if (!_selected_entities.empty() || _selected_scene != nullptr)
                {
                    _selected_entity = ECS::kInvalidEntity;
                    _selected_entities.clear();
                    _selected_component_types.clear();
                    _selected_root_guids.clear();
                    _selected_scene = nullptr;
                    _selected_scene_id = {};
                    _selected_scene_lifetime.reset();
                    _scene_structure_revision = 0u;
                    _scene_non_streaming_structure_revision = 0u;
                    _name_text->SetText("Name: (No Selection)");
                    ClearComponentEntries();
                }
                return;
            }

            const bool scene_changed = _selected_scene != scene || scene->ID() != _selected_scene_id ||
                                       _selected_scene_lifetime.expired();
            const bool selection_changed = _selected_entities != entities;
            const bool structure_changed = !scene_changed && scene->StructureRevision() != _scene_structure_revision;
            const bool non_streaming_structure_changed =
                !scene_changed && scene->NonStreamingStructureRevision() != _scene_non_streaming_structure_revision;

            bool component_set_changed = false;
            bool root_set_changed = false;
            if (!scene_changed && !selection_changed && (structure_changed || non_streaming_structure_changed))
            {
                component_set_changed = CollectComponentSignature(*scene, entities) != _selected_component_types;
                if (!component_set_changed && non_streaming_structure_changed)
                    root_set_changed = CollectSelectedRootGuids(*scene, entities) != _selected_root_guids;
            }

            if (scene_changed || selection_changed || _needs_rebuild || component_set_changed)
            {
                _selected_entity = selected;
                _selected_entities = std::move(entities);
                _selected_scene = scene;
                _selected_scene_id = scene->ID();
                _selected_scene_lifetime = scene->LifetimeReference();
                Rebuild(selected);
                _scene_structure_revision = scene->StructureRevision();
                _scene_non_streaming_structure_revision = scene->NonStreamingStructureRevision();
                _needs_rebuild = false;
            }
            else if (structure_changed || non_streaming_structure_changed)
            {
                _scene_structure_revision = scene->StructureRevision();
                _scene_non_streaming_structure_revision = scene->NonStreamingStructureRevision();
            }

            // Refresh authored metadata after Undo/Redo, root reparent, or Agent edits without rebuilding component editors.
            if (_streaming_block != nullptr &&
                (root_set_changed || _streaming_authoring_revision != scene->StreamingAuthoringRevision()))
            {
                const auto &children = _vb->GetChildren();
                const auto found = std::find_if(children.begin(), children.end(), [this](const auto &child)
                                               { return child.get() == _streaming_block; });
                const u32 index = static_cast<u32>(std::distance(children.begin(), found));
                _vb->RemoveChild(_streaming_block);
                _streaming_block = BuildSceneStreamingSection(_vb, *scene, _selected_entities);
                _vb->MoveChild(_streaming_block, index);
                _streaming_authoring_revision = scene->StreamingAuthoringRevision();
                _selected_root_guids = CollectSelectedRootGuids(*scene, _selected_entities);
                ++_metrics._streaming_section_rebuild_count;
            }

            String next_name;
            if (_selected_entities.size() > 1)
                next_name = std::format("{} entities selected", _selected_entities.size());
            else if (auto comp = scene->GetRegister().GetComponent<ECS::TagComponent>(selected); comp != nullptr)
                next_name = comp->_name;
            if (!next_name.empty() && _name_text->GetText() != next_name)
                _name_text->SetText(next_name);

            const bool single_enabled = scene->IsEntityEnabled(selected);
            if (_entity_enabled_checkbox->IsChecked() != single_enabled)
                _entity_enabled_checkbox->SetChecked(single_enabled, false);

            ++_metrics._refresh_count;
            for (ObjectDetailComponentEntry &entry : _component_entries)
            {
                if (entry._custom_editor == nullptr)
                    continue;

                ComponentEditorContext context;
                context._scene = scene;
                context._entity = selected;
                context._entities = _selected_entities;
                context._component_info = entry._component_info;
                context._is_current = MakeIsCurrentPredicate(entry._component_info);
                context._content = entry._block != nullptr
                    ? static_cast<UI::VerticalBox *>(entry._block->GetContent()->ChildAt(0))
                    : nullptr;
                const Weak<u64> weak_guard = _rebuild_guard;
                const u64 expected_generation = _rebuild_guard ? *_rebuild_guard : 0u;
                context._request_rebuild = [this, weak_guard, expected_generation]()
                {
                    const auto guard = weak_guard.lock();
                    if (guard && *guard == expected_generation)
                        _needs_rebuild = true;
                };

                if (entry._custom_editor->NeedsRebuild(context))
                {
                    _needs_rebuild = true;
                    break;
                }

                entry._custom_editor->Refresh(context);
            }
        }
    }// namespace Editor
}// namespace Ailu
