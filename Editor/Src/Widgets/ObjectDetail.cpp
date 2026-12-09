#include "Widgets/ObjectDetail.h"
#include "Framework/Common/Utils.h"
#include "Common/Selection.h"
#include "EditorApp.h"
#include "Common/EditorTheme.h"
#include "Inspector/ComponentEditors/TagComponentEditor.h"
#include "Common/EditorIconButton.h"
#include "Common/EditorPopup.h"
#include "Common/Undo.h"
#include "Framework/Common/AssetSystem.h"
#include "Assets/PrefabAsset.h"
#include "Scene/Scene.h"
#include "Scene/PrefabSystem.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/UIFramework.h"
#include "Objects/JsonArchive.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ReflectedPropertyPanel.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Inspector/PhysicsComponentCommand.h"
#include <cctype>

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
                if (!owner || !g_pCommandMgr) return false;
                if (type == ECS::CRigidBody::StaticComponentTypeId())
                    g_pCommandMgr->ExecuteCommand(MakeScope<PhysicsComponentCommand<ECS::CRigidBody>>(owner, entity, add));
                else if (type == ECS::CCollider::StaticComponentTypeId())
                    g_pCommandMgr->ExecuteCommand(MakeScope<PhysicsComponentCommand<ECS::CCollider>>(owner, entity, add));
                else return false;
                return true;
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
                        enabled_checkbox->_on_click += [&info, entity](bool checked)
                        {
                            auto *scene = SceneMgr::Get().ActiveScene();
                            if (scene == nullptr)
                                return;
                            info._set_enabled(scene->GetRegister(), entity, checked);
                            scene->MarkEdited();
                        };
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
                remove_btn->OnMouseClick() += [this, &info, block, entity](UI::UIEvent &e)
                {
                    auto *scene = SceneMgr::Get().ActiveScene();
                    const auto selection_revision = Selection::Revision();
                    const auto structure_revision = scene->StructureRevision();
                    Vector<PopupMenuAction> actions;
                    actions.push_back({"Remove Component", [this, &info, block, entity, scene, selection_revision, structure_revision]()
                    {
                        if (SceneMgr::Get().ActiveScene() != scene || Selection::Revision() != selection_revision ||
                            scene->StructureRevision() != structure_revision)
                            return;
                        if (entity != ECS::kInvalidEntity)
                        {
                            auto *scene = SceneMgr::Get().ActiveScene();
                            if (scene != nullptr && info._remove_component)
                            {
                                if (!EditPhysicsComponent(*scene, entity, info._component_type, false))
                                {
                                    info._remove_component(scene->GetRegister(), entity);
                                    scene->MarkStructureChanged();
                                }
                            }
                            _needs_rebuild = true;
                        }
                        else
                        {
                            _vb->RemoveChild(block);
                        }
                    }, true});
                    EditorPopup::ShowActionMenuAt(e._mouse_position, actions);
                    e._is_handled = true;
                };
            }

            return block;
        }

        ComponentEditorContext ObjectDetail::BuildContext(const ComponentEditorInfo &info, UI::CollapsibleView *block)
        {
            ComponentEditorContext context;
            context._scene = SceneMgr::Get().ActiveScene();
            context._entity = _selected_entity;
            context._entities = _selected_entities;
            context._is_current = [scene = context._scene, revision = Selection::Revision(),
                                   structure_revision = context._scene->StructureRevision()]
            {
                return SceneMgr::Get().ActiveScene() == scene && Selection::Revision() == revision &&
                    scene->StructureRevision() == structure_revision;
            };
            context._component_info = &info;
            context._content = static_cast<UI::VerticalBox *>(block->GetContent()->AddChild<UI::VerticalBox>());
            context._content->SetPadding(UI::Padding(0.0f));
            context._request_rebuild = [this]()
            {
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
                if (scene == _selected_scene && _selected_entities.size() == 1 && scene != nullptr &&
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
                if (!working || !g_pCommandMgr)
                    return;
                const auto before = CaptureAssetObject(session);
                if (SceneManagement::PrefabSystem::UpdatePrefabDocument(scene, root, *working))
                {
                    const auto after = CaptureAssetObject(session);
                    if (before != after)
                        g_pCommandMgr->ExecuteCommand(MakeScope<AssetSnapshotCommand>(session, before, after, "Apply Prefab"));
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
            auto populate = std::make_shared<std::function<void(const String &)>>();
            *populate = [this, list_view, scene, all_components](const String &query)
            {
                list_view->ClearItems();
                const String lowered_query = StringUtils::ToLowerAscii(query);
                auto &scene_register = scene->GetRegister();
                for (const auto &comp_info : all_components)
                {
                    if (!comp_info._allow_add)
                        continue;
                    if (comp_info._has_component && comp_info._has_component(scene_register, Selection::FirstEntity()))
                        continue;
                    if (StringUtils::ToLowerAscii(comp_info._display_name).find(lowered_query) == String::npos)
                        continue;

                    auto item_text = MakeRef<UI::Text>(comp_info._display_name);
                    item_text->OnMouseClick() += [this, comp_info, scene, revision = Selection::Revision()](UI::UIEvent &e)
                    {
                        if (SceneMgr::Get().ActiveScene() != scene || Selection::Revision() != revision)
                            return;
                        auto entity = Selection::FirstEntity();
                        auto &scene_register = scene->GetRegister();
                        if (comp_info._has_component && !comp_info._has_component(scene_register, entity))
                        {
                            if (!EditPhysicsComponent(*scene, entity, comp_info._component_type, true))
                            {
                                comp_info._add_component(scene_register, entity);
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

            auto *scene = SceneMgr::Get().ActiveScene();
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
            ClearComponentEntries();

            auto *scene = SceneMgr::Get().ActiveScene();
            if (scene == nullptr)
                return;

            _entity_enabled_checkbox->SetChecked(scene->IsEntityEnabled(entity));

            auto &registry = scene->GetRegister();

            for (const ComponentEditorInfo &info : ComponentEditorRegistry::Get().Components())
            {
                if (!info._has_component || !info._has_component(registry, entity))
                    continue;

                if (!std::all_of(_selected_entities.begin(), _selected_entities.end(), [&](ECS::Entity target)
                    { return info._has_component(registry, target); }))
                    continue;

                BuildComponentEntry(info, entity);
            }
        }

        void ObjectDetail::Update(f32 dt)
        {
            DockWindow::Update(dt);
            _content_widget->SetTextureCacheStaticImage(_icon_atlas);
            if (auto *theme = UIManager::Get() != nullptr ? UIManager::Get()->GetTheme() : nullptr;
                theme != nullptr && theme->Revision() != _observed_theme_revision)
            {
                _observed_theme_revision = theme->Revision();
                ApplyEditorTextColor(_name_text, _selected_entities.empty());
                for (ObjectDetailComponentEntry &entry : _component_entries)
                    if (entry._block != nullptr)
                        ApplyEditorPropertyStyles(entry._block->GetContent());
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
                if (!_selected_entities.empty())
                {
                    _selected_entity = ECS::kInvalidEntity;
                    _selected_entities.clear();
                    _selected_scene = nullptr;
                    _name_text->SetText("Name: (No Selection)");
                    ClearComponentEntries();
                }
                return;
            }

            if (_selected_scene != scene || _selected_entities != entities || _needs_rebuild ||
                _scene_structure_revision != scene->StructureRevision())
            {
                _selected_entity = selected;
                _selected_entities = std::move(entities);
                _selected_scene = scene;
                Rebuild(selected);
                _scene_structure_revision = scene->StructureRevision();
                _needs_rebuild = false;
            }

            if (_selected_entities.size() > 1)
                _name_text->SetText(std::format("{} entities selected", _selected_entities.size()));
            else if (auto comp = scene->GetRegister().GetComponent<ECS::TagComponent>(selected); comp != nullptr)
            {
                _name_text->SetText(comp->_name);
            }

            for (ObjectDetailComponentEntry &entry : _component_entries)
            {
                if (entry._custom_editor == nullptr)
                    continue;

                ComponentEditorContext context;
                context._scene = scene;
                context._entity = selected;
                context._entities = _selected_entities;
                context._component_info = entry._component_info;
                context._content = entry._block != nullptr
                    ? static_cast<UI::VerticalBox *>(entry._block->GetContent()->ChildAt(0))
                    : nullptr;
                context._request_rebuild = [this]() { _needs_rebuild = true; };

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
