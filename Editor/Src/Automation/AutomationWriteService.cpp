#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetDatabase.h"
#include "Automation/AutomationWriteService.h"

#include "Automation/AutomationCommand.h"
#include "Automation/AutomationPhysicsService.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/AutomationSceneCommands.h"
#include "Automation/AutomationTransaction.h"
#include "Common/Selection.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Assets/PrefabAsset.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Transform.h"
#include "Framework/Math/Guid.h"
#include "Scene/Components/MeshComponents.h"
#include "Assets/WidgetAsset.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <cctype>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            using namespace SceneManagement;

            AutomationResult ExecuteValidatedSceneMutation(const char *operation, const AutomationObject &arguments)
            {
                AutomationTransaction transaction;
                AutomationTransactionOperation item;
                item._operation = operation;
                item._arguments = arguments;
                transaction._operations.push_back(std::move(item));
                return ExecuteManaged(MakeScope<TransactionCommand>(std::move(transaction), BuildDefaultTransactionBuilders()));
            }

            Guid ActiveSceneGuid()
            {
                const Scene *scene = SceneMgr::Get().ActiveScene();
                return scene != nullptr ? scene->AssetGuid() : Guid{};
            }

            bool ValidPlacementVector(const AutomationObject &arguments, const char *key, size_t count)
            {
                const auto found = arguments.find(key);
                if (found == arguments.end())
                {
                    return true;
                }
                if (!found->second.IsArray() || found->second.AsArray().size() != count)
                {
                    return false;
                }
                for (const auto &number: found->second.AsArray())
                {
                    if (!number.IsNumber() || !std::isfinite(static_cast<f32>(number.AsFloat())))
                    {
                        return false;
                    }
                }
                return true;
            }

            class PlaceMeshCommand final : public IEditorCommand
            {
            public:
                PlaceMeshCommand(Scene &scene, Guid mesh_guid, Guid entity_guid, String name, Transform transform, u64 revision, bool select)
                    : _lifetime(scene.LifetimeReference()), _scene(&scene), _scene_guid(scene.AssetGuid()), _mesh_guid(std::move(mesh_guid)),
                      _entity_guid(std::move(entity_guid)), _name(std::move(name)), _transform(transform), _expected_revision(revision), _select(select)
                {
                }

                EditorCommandResult Validate(EditorCommandContext &context) override
                {
                    const auto lifetime = _lifetime.lock();
                    if (lifetime == nullptr || lifetime->_scene != _scene || context._scene != _scene)
                    {
                        return {false, AutomationErrors::kSceneRevisionConflict, "The original placement Scene is no longer active"};
                    }
                    auto &scenes = SceneMgr::Get();
                    if (Application::Instance() != nullptr && !Application::IsMainThread())
                    {
                        return {false, AutomationErrors::kInvalidArgument, "Mesh placement requires the main thread"};
                    }
                    if (scenes.ActiveScene() != _scene || scenes.IsTemporaryScene() || scenes.IsPlaying() || scenes.IsSimulating())
                    {
                        return {false, AutomationErrors::kEditorInPlayMode, "Mesh placement requires the active authored Edit Scene"};
                    }
                    const auto asset = AssetSystem::Get().Database().Find(_scene_guid);
                    if (_scene->AssetGuid() != _scene_guid || !asset || asset->_domain != EAssetDomain::kProject ||
                        asset->_type != SceneAssetDocument::StaticType())
                    {
                        return {false, AutomationErrors::kSceneNotFound, "Placement Scene is not its registered project asset instance"};
                    }
                    if (!_executed && _scene->EditRevision() != _expected_revision)
                    {
                        return {false, AutomationErrors::kSceneRevisionConflict, "Scene edit revision changed before placement"};
                    }
                    return {true, {}, {}};
                }

                EditorCommandResult Execute(EditorCommandContext &context) override
                {
                    auto checked = Validate(context);
                    if (!checked._success)
                    {
                        return checked;
                    }
                    const auto existing = _scene->FindEntity(_entity_guid);
                    if (existing != ECS::kInvalidEntity)
                    {
                        return {false, _scene->IsEntityPendingDelete(existing) ? AutomationErrors::kEditorNotReady : AutomationErrors::kSceneRevisionConflict,
                                "Placement identity still exists; pending Undo removal completes at the next Scene deletion boundary"};
                    }
                    if (_select && !Selection::IsActive())
                    {
                        return {false, AutomationErrors::kEditorNotReady, "Editor selection is temporarily disabled"};
                    }
                    auto &resources = AssetSystem::Get();
                    const auto asset = resources.Database().Find(_mesh_guid);
                    if (!asset || asset->_type != Render::Mesh::StaticType())
                    {
                        return {false, AutomationErrors::kInvalidType, "Mesh must be a registered static Mesh asset"};
                    }
                    const auto demand = resources.PinAsset(_mesh_guid);
                    const auto ready = resources.GetHandle<Render::Mesh>(_mesh_guid).ResolveMutableSnapshot();
                    const auto mesh = ready ? ready : resources.LoadSnapshot<Render::Mesh>(_mesh_guid);
                    if (mesh == nullptr || mesh->SubmeshCount() == 0 || mesh->GetVertexCount() == 0 ||
                        mesh->BoundBox().size() != static_cast<size_t>(mesh->SubmeshCount()) + 1u)
                    {
                        return {false, AutomationErrors::kEditorNotReady, "Mesh geometry and complete submesh bounds must be loaded"};
                    }
                    for (const auto &bounds: mesh->BoundBox())
                    {
                        for (u16 axis = 0; axis < 3; ++axis)
                        {
                            if (!std::isfinite(bounds._min[axis]) || !std::isfinite(bounds._max[axis]) || bounds._min[axis] > bounds._max[axis])
                            {
                                return {false, AutomationErrors::kInvalidArgument, "Mesh contains invalid bounds"};
                            }
                        }
                    }
                    Vector<Ref<Render::Material>> materials;
                    for (u16 slot = 0; slot < mesh->SubmeshCount(); ++slot)
                    {
                        Ref<Render::Material> material;
                        for (const auto &imported : mesh->GetCacheMaterials())
                        {
                            if (imported._slot != slot)
                                continue;
                            if (!imported._asset_guid.IsEmpty())
                                material = resources.GetHandle<Render::Material>(imported._asset_guid).ResolveMutableSnapshot();
                            if (material)
                                break;
                            const String local_id = Render::GetImportedMaterialLocalId(imported);
                            for (const auto &child_guid : resources.Database().Children(_mesh_guid))
                            {
                                const auto child = resources.Database().Find(child_guid);
                                if (child && child->_sub_asset && child->_type == Render::Material::StaticType() &&
                                    child->_sub_asset->_local_id == local_id)
                                {
                                    material = resources.GetHandle<Render::Material>(child_guid).ResolveMutableSnapshot();
                                    break;
                                }
                            }
                            break;
                        }
                        if (material == nullptr)
                        {
                            material = Render::Material::s_checker.lock();
                        }
                        if (material == nullptr)
                        {
                            return {false, AutomationErrors::kEditorNotReady, "Mesh material or Editor checker fallback is not ready"};
                        }
                        materials.push_back(std::move(material));
                    }
                    // Resource loading may invoke publication callbacks; recheck the original Scene before any mutation.
                    checked = Validate(context);
                    if (!checked._success)
                    {
                        return checked;
                    }
                    _created_entity = _scene->AddObject(_name.empty() ? mesh->Name() : _name, _entity_guid);
                    auto &registry = _scene->GetRegister();
                    auto &component = registry.AddComponent<ECS::StaticMeshComponent>(_created_entity);
                    component._mesh_guid = _mesh_guid;
                    component._p_mesh = mesh;
                    for (const auto &material : materials)
                        component._material_guids.push_back(resources.GetAssetGuid(material.get()));
                    component._p_mats = std::move(materials);
                    component._transformed_aabbs.resize(mesh->SubmeshCount() + 1u);
                    registry.GetComponent<ECS::TransformComponent>(_created_entity)->SetLocalTransform(_transform);
                    _executed = true;
                    _undone = false;
                    if (_select)
                    {
                        Selection::RemoveSlection();
                        Selection::SetSelection(_created_entity);
                    }
                    return {true, {}, {}};
                }

                EditorCommandResult Undo(EditorCommandContext &context) override
                {
                    const auto checked = Validate(context);
                    if (!checked._success)
                    {
                        return checked;
                    }
                    if (!_executed || _undone || _scene->FindEntity(_entity_guid) != _created_entity || _scene->IsEntityPendingDelete(_created_entity))
                    {
                        return {false, AutomationErrors::kSceneRevisionConflict, "Placed entity was removed or replaced outside this command"};
                    }
                    Selection::RemoveSlection(_created_entity);
                    _scene->RemoveObject(_created_entity);
                    _scene->MarkEdited();
                    _undone = true;
                    return {true, {}, {}};
                }

                StringView Name() const override { return "PlaceMesh"; }

            private:
                std::weak_ptr<SceneLifetimeReference> _lifetime;
                Scene *_scene = nullptr;
                Guid _scene_guid;
                Guid _mesh_guid;
                Guid _entity_guid;
                String _name;
                Transform _transform;
                u64 _expected_revision = 0u;
                ECS::Entity _created_entity = ECS::kInvalidEntity;
                bool _select = true;
                bool _executed = false;
                bool _undone = false;
            };

            bool IsCanonicalHudGuid(const AutomationValue &value)
            {
                if (!value.IsString())
                {
                    return false;
                }
                const String text = value.AsString();
                const Guid guid(text);
                return text.size() == 36u && guid.IsValid() && guid.ToString() == text;
            }

            EditorCommandResult CheckAuthoredHudScene(Scene *scene)
            {
                auto &scenes = SceneMgr::Get();
                if (Application::Instance() != nullptr && !Application::IsMainThread())
                {
                    return {false, AutomationErrors::kInvalidArgument, "Scene HUD editing requires the main thread"};
                }
                if (scene == nullptr || scenes.ActiveScene() != scene || scenes.IsTemporaryScene() || scenes.IsPlaying() || scenes.IsSimulating())
                {
                    return {false, AutomationErrors::kEditorInPlayMode, "Scene HUD editing requires the active authored Edit Scene"};
                }
                const auto asset = AssetSystem::Get().Database().Find(scene->AssetGuid());
                if (!asset || asset->_domain != EAssetDomain::kProject || asset->_type != SceneAssetDocument::StaticType())
                {
                    return {false, AutomationErrors::kSceneNotFound, "Active Scene is not its registered project asset instance"};
                }
                return {true, {}, {}};
            }

            class SetSceneHudCommand final : public IEditorCommand
            {
            public:
                SetSceneHudCommand(Scene &scene, Guid after, u64 revision)
                    : _lifetime(scene.LifetimeReference()), _scene(&scene), _scene_guid(scene.AssetGuid()), _before(scene.GameUIAssetGuid()),
                      _after(std::move(after)), _expected_revision(revision)
                {
                }

                EditorCommandResult Validate(EditorCommandContext &) override
                {
                    const auto lifetime = _lifetime.lock();
                    if (lifetime == nullptr || lifetime->_scene != _scene)
                    {
                        return {false, AutomationErrors::kSceneRevisionConflict, "The original Scene instance no longer exists"};
                    }
                    const auto checked = CheckAuthoredHudScene(_scene);
                    if (!checked._success)
                    {
                        return checked;
                    }
                    if (_scene->AssetGuid() != _scene_guid || (!_executed && _scene->EditRevision() != _expected_revision) ||
                        (_executed && _scene->GameUIAssetGuid() != (_undone ? _before : _after)))
                    {
                        return {false, AutomationErrors::kSceneRevisionConflict, "Scene identity, revision or HUD changed outside this command"};
                    }
                    return {true, {}, {}};
                }

                EditorCommandResult Execute(EditorCommandContext &context) override { return Apply(context, _after, false); }
                EditorCommandResult Undo(EditorCommandContext &context) override { return Apply(context, _before, true); }
                StringView Name() const override { return "SetSceneHud"; }

            private:
                EditorCommandResult Apply(EditorCommandContext &context, const Guid &guid, bool undone)
                {
                    const auto checked = Validate(context);
                    if (!checked._success)
                    {
                        return checked;
                    }
                    if (guid.IsValid())
                    {
                        const auto asset = AssetSystem::Get().Database().Find(guid);
                        if (!asset || asset->_type != WidgetAsset::StaticType())
                        {
                            return {false, AutomationErrors::kAssetNotFound, "HUD must reference an existing WidgetAsset"};
                        }
                    }
                    _scene->SetGameUIAssetGuid(guid);
                    _scene->MarkEdited();
                    _executed = true;
                    _undone = undone;
                    return {true, {}, {}};
                }

                std::weak_ptr<SceneLifetimeReference> _lifetime;
                Scene *_scene = nullptr;
                Guid _scene_guid;
                Guid _before;
                Guid _after;
                u64 _expected_revision = 0u;
                bool _executed = false;
                bool _undone = false;
            };

            AutomationResult SetSceneHud(EditorAutomationContext &, const AutomationObject &arguments)
            {
                for (const auto &[key, value] : arguments)
                {
                    (void)value;
                    if (key != "scene_guid" && key != "expected_scene_revision" && key != "widget_asset_guid" && key != "clear")
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unknown scene.set_hud field: " + key);
                    }
                }
                const auto scene_it = arguments.find("scene_guid");
                const auto revision_it = arguments.find("expected_scene_revision");
                const auto widget_it = arguments.find("widget_asset_guid");
                const auto clear_it = arguments.find("clear");
                if (scene_it == arguments.end() || !IsCanonicalHudGuid(scene_it->second) || revision_it == arguments.end() ||
                    !revision_it->second.IsInt() || revision_it->second.AsInt(-1) < 0 ||
                    (clear_it != arguments.end() && !clear_it->second.IsBool()))
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                  "Expected canonical scene_guid, nonnegative scene revision and boolean clear");
                }
                const bool clear = clear_it != arguments.end() && clear_it->second.AsBool();
                if ((clear && widget_it != arguments.end()) || (!clear && (widget_it == arguments.end() || !IsCanonicalHudGuid(widget_it->second))))
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Supply exactly one canonical widget_asset_guid or clear:true");
                }
                Scene *scene = SceneMgr::Get().ActiveScene();
                const auto checked = CheckAuthoredHudScene(scene);
                if (!checked._success)
                {
                    return CommandResultToAutomation(checked);
                }
                if (scene->AssetGuid() != Guid(scene_it->second.AsString()) || scene->EditRevision() != revision_it->second.AsUInt())
                {
                    return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict, "Scene identity or revision changed");
                }
                const Guid after = clear ? Guid::EmptyGuid() : Guid(widget_it->second.AsString());
                if (after.IsValid())
                {
                    const auto asset = AssetSystem::Get().Database().Find(after);
                    if (!asset || asset->_type != WidgetAsset::StaticType())
                    {
                        return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "HUD must reference an existing WidgetAsset");
                    }
                }
                const Guid before = scene->GameUIAssetGuid();
                const bool changed = before != after;
                if (changed)
                {
                    const auto applied = EditorCommandManager::Get().ExecuteCommand(MakeScope<SetSceneHudCommand>(*scene, after, scene->EditRevision()));
                    if (!applied._success)
                    {
                        return CommandResultToAutomation(applied);
                    }
                }
                return AutomationResult::Ok(AutomationValue(AutomationObject{{"scene_guid", AutomationValue(scene->AssetGuid().ToString())},
                    {"before_widget_asset_guid", AutomationValue(before.ToString())}, {"widget_asset_guid", AutomationValue(after.ToString())},
                    {"scene_revision", AutomationValue(scene->EditRevision())}, {"changed", AutomationValue(changed)}}));
            }
        }// namespace

        void AutomationWriteService::Register(EditorAutomationRegistry &registry)
        {
            {
                AutomationMethodDesc desc;
                desc._name = "scene.set_hud";
                desc._description = "Bind or clear the authored Scene HUD through a revision-checked undoable command; saving is separate.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._run_mode = EAutomationRunMode::kEdit;
                desc._input_schema.AddParam("scene_guid", "Exact active authored Scene GUID.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("expected_scene_revision", "Required current Scene edit revision.", EAutomationValueType::kInteger, true);
                desc._input_schema.AddParam("widget_asset_guid", "Existing WidgetAsset GUID, exclusive with clear:true.", EAutomationValueType::kGuid);
                desc._input_schema.AddParam("clear", "Explicitly clear the Scene HUD.", EAutomationValueType::kBool);
                registry.Register("scene.set_hud", std::move(desc), SetSceneHud);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "scene.set_property";
                desc._description = "Write a component/entity property through an undoable command.";
                desc._permission = EAutomationPermission::kSafeWrite;
                AutomationParamDesc &target = desc._input_schema.AddParam(
                    "target", "Target reference: {kind, scene_guid, entity_guid, component_type}.", EAutomationValueType::kObject, true);
                target.AddField("kind", "component (default), entity, asset, object or project.", EAutomationValueType::kString);
                target.AddField("scene_guid", "Scene asset guid.", EAutomationValueType::kGuid);
                target.AddField("entity_guid", "Persistent entity guid.", EAutomationValueType::kGuid);
                target.AddField("asset_guid", "Persistent asset guid.", EAutomationValueType::kGuid);
                target.AddField("component_type", "Stable component type name.", EAutomationValueType::kString);
                target.AddField("object_type", "Stable object type name.", EAutomationValueType::kString);
                desc._input_schema.AddParam("property_path", "Stable property path (e.g. _local_transform._position).", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("value", "New JSON value, validated by the target property writer.", EAutomationValueType::kAny, true);
                desc._input_schema.AddParam("expected_scene_revision", "Optional scene edit revision for conflict detection.", EAutomationValueType::kInteger);
                registry.Register("scene.set_property", std::move(desc), HandleSetProperty);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.set_property";
                desc._description = "Write a reflected asset property through an undoable command.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("asset_guid", "Persistent guid of the asset.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("property_path", "Reflected property name.", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("value", "New property value.", EAutomationValueType::kObject, true);
                registry.Register("asset.set_property", std::move(desc), HandleAssetSetProperty);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "scene.rename_entity";
                desc._description = "Rename an entity by guid (undoable).";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("entity_guid", "Persistent guid of the entity.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("new_name", "New entity name.", EAutomationValueType::kString, true);
                registry.Register("scene.rename_entity", std::move(desc), HandleRenameEntity);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "scene.add_component";
                desc._description = "Add a component by stable type name (undoable).";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("entity_guid", "Persistent guid of the entity.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("component_type", "Stable component type name.", EAutomationValueType::kString, true);
                registry.Register("scene.add_component", std::move(desc), HandleAddComponent);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "scene.remove_component";
                desc._description = "Remove a component by stable type name (undoable).";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("entity_guid", "Persistent guid of the entity.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("component_type", "Stable component type name.", EAutomationValueType::kString, true);
                registry.Register("scene.remove_component", std::move(desc), HandleRemoveComponent);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "scene.create_entity";
                desc._description = "Create an empty entity in the active scene (undoable). Returns its guid.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("name", "Entity name.", EAutomationValueType::kString);
                desc._output_schema.AddParam("entity_guid", "Persistent GUID of the actual created entity.", EAutomationValueType::kGuid, true);
                desc._output_schema.AddParam("scene_guid", "Owning active scene GUID.", EAutomationValueType::kGuid, true);
                registry.Register("scene.create_entity", std::move(desc), HandleCreateEntity);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "scene.place_mesh";
                desc._description = "Place a registered static Mesh in the authored Edit Scene. Undo deletion completes at the next Scene safe point.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._run_mode = EAutomationRunMode::kEdit;
                desc._input_schema.AddParam("scene_guid", "Active registered project Scene GUID.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("expected_scene_revision", "Required current edit revision.", EAutomationValueType::kInteger, true);
                desc._input_schema.AddParam("mesh_guid", "Existing static Mesh GUID; mutually exclusive with mesh_path.", EAutomationValueType::kGuid);
                desc._input_schema.AddParam("mesh_path", "Existing engine:// or project:// Mesh URI.", EAutomationValueType::kString);
                desc._input_schema.AddParam("name", "Optional entity name (up to 256 bytes).", EAutomationValueType::kString);
                desc._input_schema.AddParam("position", "Finite local xyz position; defaults to zero.", EAutomationValueType::kVector);
                desc._input_schema.AddParam("rotation", "Unit xyzw quaternion; defaults to identity.", EAutomationValueType::kQuaternion);
                desc._input_schema.AddParam("scale", "Finite positive local xyz scale; defaults to one.", EAutomationValueType::kVector);
                desc._input_schema.AddParam("select_created", "Select the new native entity; defaults to true.", EAutomationValueType::kBool);
                registry.Register("scene.place_mesh", std::move(desc), HandlePlaceMesh);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "scene.instantiate_prefab";
                desc._description = "Instantiate an existing Prefab under the Scene root as one undoable transaction; returns actual root GUID. "
                    "Optional position/rotation/scale are world transforms and require a translation-only Scene root; omitted fields retain authored values. "
                    "Supports ordinary static or dynamic Prefabs. Does not save the Scene.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._run_mode = EAutomationRunMode::kEdit;
                desc._strict_input = true;
                desc._input_schema.AddParam("scene_guid", "Required active persistent Scene GUID.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("prefab_guid", "Required existing PrefabAssetDocument GUID.", EAutomationValueType::kGuid, true);
                auto &revision = desc._input_schema.AddParam("expected_scene_revision", "Required current Scene integer edit revision.",
                    EAutomationValueType::kInteger, true);
                revision.SetRange(0, 9007199254740991.0);
                for (const auto *name : {"position", "rotation", "scale"})
                {
                    auto &field = desc._input_schema.AddParam(name, "Optional world XYZ meters, XYZW unit quaternion, or positive XYZ scale.",
                        EAutomationValueType::kFloat, false, true);
                    field._min_items = field._max_items = StringView(name) == "rotation" ? 4u : 3u;
                    field.SetRange(StringView(name) == "scale" ? 0.001 : -1e7, StringView(name) == "scale" ? 1000.0 : 1e7);
                }
                for (const auto *name : {"entity_guid", "scene_guid", "prefab_guid"})
                    desc._output_schema.AddParam(name, "Actual persistent identity.", EAutomationValueType::kGuid, true);
                desc._output_schema.AddParam("scene_revision", "Current Scene integer edit revision.", EAutomationValueType::kInteger, true);
                registry.Register("scene.instantiate_prefab", std::move(desc), [](EditorAutomationContext &, const AutomationObject &arguments)
                {
                    auto *resources = AssetSystem::TryGet();
                    if (!resources || !resources->Database().IsOwnerThread())
                        return AutomationResult::Fail("unsupported_mode", "Prefab creation requires the existing main asset owner thread");
                    auto *scene = SceneMgr::Get().ActiveScene();
                    const auto valid_guid = [](const Guid &guid)
                    {
                        const auto &text = guid.ToString();
                        if (text.size() != 36u)
                            return false;
                        for (size_t index = 0u; index < text.size(); ++index)
                        {
                            const bool separator = index == 8u || index == 13u || index == 18u || index == 23u;
                            if ((separator && text[index] != '-') || (!separator && !std::isxdigit(static_cast<unsigned char>(text[index]))))
                                return false;
                        }
                        return true;
                    };
                    const Guid scene_guid(ReadStringMember(arguments, "scene_guid")), prefab_guid(ReadStringMember(arguments, "prefab_guid"));
                    if (!scene || !valid_guid(scene_guid) || scene->AssetGuid() != scene_guid)
                        return AutomationResult::Fail(AutomationErrors::kSceneNotFound, "scene_guid must select the active Scene");
                    if (SceneMgr::Get().IsPlaying() || SceneMgr::Get().IsSimulating())
                        return AutomationResult::Fail(AutomationErrors::kEditorInPlayMode, "Prefab authoring requires Edit mode");
                    const auto revision = arguments.at("expected_scene_revision").AsUInt();
                    if (revision != scene->EditRevision())
                        return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict, "Scene edit revision changed before Prefab creation");
                    const auto record = resources->Database().Find(prefab_guid);
                    if (!valid_guid(prefab_guid) || !record || record->_type != PrefabAssetDocument::StaticType())
                        return AutomationResult::Fail(AutomationErrors::kAssetReferenceMissing, "Prefab GUID metadata is missing or wrong type");
                    const auto prefab = resources->LoadSnapshot<PrefabAssetDocument>(prefab_guid);
                    if (!prefab || prefab->_entities.empty() || prefab->_entities.size() > 1024u)
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Prefab must load successfully and contain 1..1024 entities");
                    const auto source_revision = resources->GetHandle<PrefabAssetDocument>(prefab_guid).GetRevision();
                    AutomationArray identities;
                    Guid root_guid;
                    for (const auto &row : prefab->_entities)
                    {
                        const auto guid = Guid::Generate();
                        identities.emplace_back(guid.ToString());
                        if (row._guid == prefab->_root)
                            root_guid = guid;
                    }
                    if (root_guid.IsEmpty())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Prefab has no valid root identity");
                    Vector3f parent_translation = Vector3f::kZero;
                    const bool has_world_transform = arguments.contains("position") || arguments.contains("rotation") || arguments.contains("scale");
                    if (has_world_transform)
                    {
                        const auto *root = scene->GetRegister().GetComponent<ECS::TransformComponent>(scene->SceneRoot());
                        if (root)
                        {
                            const auto &local = root->_local_transform;
                            const auto &rotation = local._rotation;
                            if (local._scale != Vector3f::kOne || !std::isfinite(rotation.x) || !std::isfinite(rotation.y) ||
                                !std::isfinite(rotation.z) || !std::isfinite(rotation.w) || std::abs(rotation.x) > 1e-6f ||
                                std::abs(rotation.y) > 1e-6f || std::abs(rotation.z) > 1e-6f || std::abs(std::abs(rotation.w) - 1.0f) > 1e-6f)
                                return AutomationResult::Fail("invalid_transform", "World placement requires identity Scene-root rotation/scale");
                            parent_translation = local._position;
                            if (!std::isfinite(parent_translation.x) || !std::isfinite(parent_translation.y) || !std::isfinite(parent_translation.z))
                                return AutomationResult::Fail("invalid_transform", "Scene-root translation must be finite");
                        }
                    }
                    if (const auto it = arguments.find("rotation"); it != arguments.end())
                    {
                        const auto &values = it->second.AsArray();
                        f64 norm = 0.0;
                        for (const auto &value : values)
                            norm += value.AsFloat() * value.AsFloat();
                        if (!std::isfinite(norm) || std::abs(norm - 1.0) > 1e-4)
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "rotation must be a finite XYZW unit quaternion");
                    }
                    AutomationTransaction transaction;
                    transaction._has_expected_scene_revision = true;
                    transaction._expected_scene_revision = revision;
                    AutomationTransactionOperation instantiate;
                    instantiate._operation = "scene.instantiate_prefab";
                    instantiate._arguments = {{"prefab_guid", AutomationValue(prefab_guid.ToString())},
                        {"expected_prefab_revision", AutomationValue(source_revision)}, {"requested_guids", AutomationValue(std::move(identities))}};
                    transaction._operations.emplace_back(std::move(instantiate));
                    for (const auto *name : {"position", "rotation", "scale"})
                    {
                        const auto it = arguments.find(name);
                        if (it == arguments.end())
                            continue;
                        auto value = it->second;
                        if (StringView(name) == "position")
                            value = ToAutomationValue(ToVector3f(value) - parent_translation);
                        AutomationTransactionOperation property;
                        property._operation = "scene.set_property";
                        property._arguments = {{"target", AutomationValue(AutomationObject{{"entity_guid", AutomationValue(root_guid.ToString())},
                            {"component_type", AutomationValue("Ailu.ECS.TransformComponent")}})},
                            {"property_path", AutomationValue(String("_local_transform._") + name)}, {"value", std::move(value)}};
                        transaction._operations.emplace_back(std::move(property));
                    }
                    if (SceneMgr::Get().ActiveScene() != scene || scene->EditRevision() != revision ||
                        resources->GetHandle<PrefabAssetDocument>(prefab_guid).GetRevision() != source_revision)
                        return AutomationResult::Fail(AutomationErrors::kRecipeConflict, "Scene or Prefab source changed before commit");
                    const auto applied = ExecuteManaged(MakeScope<TransactionCommand>(std::move(transaction), BuildDefaultTransactionBuilders()));
                    if (!applied._success)
                        return applied;
                    return AutomationResult::Ok(AutomationValue(AutomationObject{{"entity_guid", AutomationValue(root_guid.ToString())},
                        {"scene_guid", AutomationValue(scene_guid.ToString())}, {"prefab_guid", AutomationValue(prefab_guid.ToString())},
                        {"scene_revision", AutomationValue(scene->EditRevision())}}));
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "scene.reparent_entity";
                desc._description = "Reparent an entity under another (undoable).";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("entity_guid", "Persistent guid of the entity.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("new_parent_guid", "Persistent guid of the new parent; omit to detach to root.", EAutomationValueType::kGuid);
                registry.Register("scene.reparent_entity", std::move(desc), HandleReparentEntity);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "editor.undo";
                desc._description = "Undo the last automation command.";
                desc._permission = EAutomationPermission::kSafeWrite;
                registry.Register("editor.undo", std::move(desc), HandleUndo);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "editor.redo";
                desc._description = "Redo the last undone automation command.";
                desc._permission = EAutomationPermission::kSafeWrite;
                registry.Register("editor.redo", std::move(desc), HandleRedo);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "editor.preview_transaction";
                desc._description = "Validate a transaction and return an operation summary without applying it.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("expected_scene_revision", "Optional scene edit revision for conflict detection.", EAutomationValueType::kInteger);
                AutomationParamDesc &operations = desc._input_schema.AddParam(
                    "operations", "Array of {operation, temporary_id, arguments}.", EAutomationValueType::kObject, true, true);
                operations.AddField("operation", "Transaction operation name.", EAutomationValueType::kString, true);
                operations.AddField("temporary_id", "Identifier referenced later as $id.", EAutomationValueType::kString);
                operations.AddField("arguments", "Operation-specific arguments.", EAutomationValueType::kObject);
                registry.Register("editor.preview_transaction", std::move(desc), HandlePreviewTransaction);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "editor.apply_transaction";
                desc._description = "Apply a transaction as a single undo unit; report incomplete rollback with structured recovery details.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("expected_scene_revision", "Optional scene edit revision for conflict detection.", EAutomationValueType::kInteger);
                AutomationParamDesc &operations = desc._input_schema.AddParam(
                    "operations", "Array of {operation, temporary_id, arguments}.", EAutomationValueType::kObject, true, true);
                operations.AddField("operation", "Transaction operation name.", EAutomationValueType::kString, true);
                operations.AddField("temporary_id", "Identifier referenced later as $id.", EAutomationValueType::kString);
                operations.AddField("arguments", "Operation-specific arguments.", EAutomationValueType::kObject);
                registry.Register("editor.apply_transaction", std::move(desc), HandleApplyTransaction);
            }
        }

        AutomationResult AutomationWriteService::HandleSetProperty(EditorAutomationContext &, const AutomationObject &arguments)
        {
            Scene *scene = SceneMgr::Get().ActiveScene();
            if (scene == nullptr)
                return AutomationResult::Fail(AutomationErrors::kSceneNotOpen, "no scene is open");

            const auto target_it = arguments.find("target");
            if (target_it == arguments.end() || !target_it->second.IsObject())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "target is required");
            const AutomationTargetRef target = ParseTarget(target_it->second.AsObject());
            if (target._entity_guid.IsEmpty() || target._component_type.empty())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "target needs entity_guid and component_type");

            const auto path_it = arguments.find("property_path");
            const auto value_it = arguments.find("value");
            if (path_it == arguments.end() || value_it == arguments.end())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "property_path and value are required");

            if (const auto revision_it = arguments.find("expected_scene_revision"); revision_it != arguments.end())
            {
                if (revision_it->second.AsUInt() != scene->EditRevision())
                    return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict,
                                                  "scene edit revision changed since the request was prepared");
            }

            if (AutomationPhysicsService::AffectsPhysics(target._component_type))
                return ExecuteValidatedSceneMutation("scene.set_property", arguments);
            return ExecuteManaged(MakeScope<SetPropertyCommand>(target, path_it->second.AsString(), value_it->second));
        }

        AutomationResult AutomationWriteService::HandleAssetSetProperty(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto guid_it = arguments.find("asset_guid");
            const auto path_it = arguments.find("property_path");
            const auto value_it = arguments.find("value");
            if (guid_it == arguments.end() || path_it == arguments.end() || value_it == arguments.end())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "asset_guid, property_path and value are required");

            AutomationTargetRef target;
            target._kind = EAutomationTargetKind::kAsset;
            target._asset_guid = Guid(guid_it->second.AsString());
            if (target._asset_guid.IsEmpty() || !target._asset_guid.IsValid())
                return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "asset_guid is invalid");

            return ExecuteManaged(MakeScope<SetPropertyCommand>(target, path_it->second.AsString(), value_it->second));
        }

        AutomationResult AutomationWriteService::HandleRenameEntity(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto guid_it = arguments.find("entity_guid");
            const auto name_it = arguments.find("new_name");
            if (guid_it == arguments.end() || name_it == arguments.end())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "entity_guid and new_name are required");

            AutomationTargetRef target;
            target._kind = EAutomationTargetKind::kComponent;
            target._entity_guid = Guid(guid_it->second.AsString());
            target._component_type = "Ailu.ECS.TagComponent";
            return ExecuteManaged(MakeScope<SetPropertyCommand>(target, "_name", name_it->second));
        }

        AutomationResult AutomationWriteService::HandleAddComponent(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto guid_it = arguments.find("entity_guid");
            const auto type_it = arguments.find("component_type");
            if (guid_it == arguments.end() || type_it == arguments.end())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "entity_guid and component_type are required");

            if (AutomationPhysicsService::AffectsPhysics(type_it->second.AsString()))
                return ExecuteValidatedSceneMutation("scene.add_component", arguments);
            const Guid scene_guid = SceneMgr::Get().ActiveScene() != nullptr ? SceneMgr::Get().ActiveScene()->AssetGuid() : Guid{};
            return ExecuteManaged(MakeScope<AddComponentCommand>(scene_guid, Guid(guid_it->second.AsString()), type_it->second.AsString()));
        }

        AutomationResult AutomationWriteService::HandleRemoveComponent(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto guid_it = arguments.find("entity_guid");
            const auto type_it = arguments.find("component_type");
            if (guid_it == arguments.end() || type_it == arguments.end())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "entity_guid and component_type are required");

            if (AutomationPhysicsService::AffectsPhysics(type_it->second.AsString()))
                return ExecuteValidatedSceneMutation("scene.remove_component", arguments);
            const Guid scene_guid = SceneMgr::Get().ActiveScene() != nullptr ? SceneMgr::Get().ActiveScene()->AssetGuid() : Guid{};
            return ExecuteManaged(MakeScope<RemoveComponentCommand>(scene_guid, Guid(guid_it->second.AsString()), type_it->second.AsString()));
        }

        AutomationResult AutomationWriteService::HandleUndo(EditorAutomationContext &, const AutomationObject &)
        {
            return CommandResultToAutomation(EditorCommandManager::Get().Undo());
        }

        AutomationResult AutomationWriteService::HandleRedo(EditorAutomationContext &, const AutomationObject &)
        {
            return CommandResultToAutomation(EditorCommandManager::Get().Redo());
        }

        AutomationResult AutomationWriteService::HandleCreateEntity(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const Guid scene_guid = ActiveSceneGuid();
            const String name = ReadStringMember(arguments, "name");
            auto result = ExecuteManaged(MakeScope<CreateEntityCommand>(scene_guid, name));
            if (result._success)
                result._data = AutomationValue(AutomationObject{{"entity_guid", result._data}, {"scene_guid", AutomationValue(scene_guid.ToString())}});
            return result;
        }

        AutomationResult AutomationWriteService::HandlePlaceMesh(EditorAutomationContext &, const AutomationObject &arguments)
        {
            if (Application::Instance() != nullptr && !Application::IsMainThread())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Mesh placement requires the main thread");
            }
            for (const auto &[key, value]: arguments)
            {
                (void) value;
                if (key != "scene_guid" && key != "expected_scene_revision" && key != "mesh_guid" && key != "mesh_path" && key != "name" && key != "position" &&
                    key != "rotation" && key != "scale" && key != "select_created")
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unknown mesh placement field: " + key);
                }
            }
            for (const char *key: {"scene_guid", "mesh_guid", "mesh_path", "name"})
            {
                const auto value = arguments.find(key);
                if (value != arguments.end() && !value->second.IsString())
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, String(key) + " must be a string");
                }
            }
            if (const auto value = arguments.find("select_created"); value != arguments.end() && !value->second.IsBool())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "select_created must be a boolean");
            }
            Scene *scene = SceneMgr::Get().ActiveScene();
            const Guid scene_guid(ReadStringMember(arguments, "scene_guid"));
            const auto revision = arguments.find("expected_scene_revision");
            if (!scene_guid.IsValid() || scene == nullptr || scene->AssetGuid() != scene_guid)
            {
                return AutomationResult::Fail(AutomationErrors::kSceneNotFound, "Select the active authored Scene GUID");
            }
            if (revision == arguments.end() || !revision->second.IsInt() || revision->second.AsInt(-1) < 0)
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "expected_scene_revision must be a nonnegative integer");
            }
            if (!ValidPlacementVector(arguments, "position", 3) || !ValidPlacementVector(arguments, "rotation", 4) ||
                !ValidPlacementVector(arguments, "scale", 3))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Placement transforms require finite xyz / xyzw arrays");
            }
            Transform transform;
            if (const auto value = arguments.find("position"); value != arguments.end())
            {
                transform._position = ToVector3f(value->second);
            }
            if (const auto value = arguments.find("rotation"); value != arguments.end())
            {
                transform._rotation = ToQuaternion(value->second);
            }
            if (const auto value = arguments.find("scale"); value != arguments.end())
            {
                transform._scale = ToVector3f(value->second);
            }
            f64 rotation_length = 0.0;
            for (u16 axis = 0; axis < 4; ++axis)
            {
                rotation_length += static_cast<f64>(transform._rotation[axis]) * transform._rotation[axis];
            }
            const String name = ReadStringMember(arguments, "name");
            if (std::abs(rotation_length - 1.0) > 0.0001 || transform._scale.x <= 0.0f || transform._scale.y <= 0.0f || transform._scale.z <= 0.0f ||
                name.size() > 256u || name.find('\0') != String::npos)
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Placement needs a unit quaternion, positive scale and a bounded name");
            }
            const auto mesh_guid_value = arguments.find("mesh_guid");
            const auto mesh_path_value = arguments.find("mesh_path");
            if ((mesh_guid_value == arguments.end()) == (mesh_path_value == arguments.end()))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Select exactly one mesh_guid or mesh_path");
            }
            auto &resources = AssetSystem::Get();
            std::optional<AssetRecord> asset;
            if (mesh_guid_value != arguments.end())
            {
                const Guid mesh_guid(mesh_guid_value->second.AsString());
                if (!mesh_guid.IsValid())
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "Invalid Mesh GUID");
                }
                asset = resources.Database().Find(mesh_guid);
            }
            else
            {
                const String path = mesh_path_value->second.AsString();
                if ((!path.starts_with("engine://") && !path.starts_with("project://")) || AssetSystem::NormalizeAssetPath(path) != path)
                {
                    return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, "Mesh path must be a registered engine:// or project:// URI");
                }
                asset = resources.Database().Find(path);
            }
            if (!asset || asset->_type != Render::Mesh::StaticType())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidType, "Select an existing registered static Mesh asset");
            }
            const Guid mesh_guid = asset->_guid;
            const Guid entity_guid = Guid::Generate();
            const auto select_value = arguments.find("select_created");
            const bool select_created = select_value == arguments.end() || select_value->second.AsBool();
            const auto result =
                    ExecuteManaged(MakeScope<PlaceMeshCommand>(*scene, mesh_guid, entity_guid, name, transform, revision->second.AsUInt(), select_created));
            if (!result._success)
            {
                return result;
            }
            const auto &selected_entities = Selection::SelectedEntities();
            const bool selected = std::find(selected_entities.begin(), selected_entities.end(), scene->FindEntity(entity_guid)) != selected_entities.end();
            return AutomationResult::Ok(AutomationValue(AutomationObject{{"source", AutomationValue("authored")},
                                                                         {"scene_guid", AutomationValue(scene_guid.ToString())},
                                                                         {"entity_guid", AutomationValue(entity_guid.ToString())},
                                                                         {"mesh_guid", AutomationValue(mesh_guid.ToString())},
                                                                         {"scene_revision", AutomationValue(scene->EditRevision())},
                                                                         {"selected", AutomationValue(selected)}}));
        }

        AutomationResult AutomationWriteService::HandleReparentEntity(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto guid_it = arguments.find("entity_guid");
            if (guid_it == arguments.end())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "entity_guid is required");
            return ExecuteValidatedSceneMutation("scene.reparent_entity", arguments);
        }

        AutomationResult AutomationWriteService::HandlePreviewTransaction(EditorAutomationContext &, const AutomationObject &arguments)
        {
            AutomationTransaction transaction;
            String error;
            if (!ParseTransaction(arguments, transaction, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, error);

            const HashMap<String, TransactionOperationBuilder> builders = BuildDefaultTransactionBuilders();
            Scene *scene = SceneMgr::Get().ActiveScene();
            if (scene == nullptr)
                return AutomationResult::Fail(AutomationErrors::kSceneNotOpen, "no scene is open");
            if (transaction._has_expected_scene_revision && transaction._expected_scene_revision != scene->EditRevision())
                return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict,
                                              "scene edit revision changed since the request was prepared");

            AutomationArray summary;
            HashMap<String, String> declared_temp_ids;
            for (const AutomationTransactionOperation &operation : transaction._operations)
            {
                AutomationObject entry;
                entry.emplace("operation", AutomationValue(operation._operation));
                if (!operation._temporary_id.empty())
                    entry.emplace("temporary_id", AutomationValue(operation._temporary_id));
                if (!builders.contains(operation._operation))
                    return AutomationResult::Fail(AutomationErrors::kActionNotFound,
                                                  std::format("unknown transaction operation '{}'", operation._operation));
                entry.emplace("valid", AutomationValue(true));
                if (!operation._temporary_id.empty())
                    declared_temp_ids.emplace(operation._temporary_id, operation._operation);
                summary.emplace_back(AutomationValue(std::move(entry)));
            }

            AutomationObject result;
            result.emplace("scene_guid", AutomationValue(scene->AssetGuid().ToString()));
            result.emplace("scene_edit_revision", AutomationValue(scene->EditRevision()));
            result.emplace("operations", AutomationValue(std::move(summary)));
            result.emplace("apply_required", AutomationValue(true));
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }

        AutomationResult AutomationWriteService::HandleApplyTransaction(EditorAutomationContext &, const AutomationObject &arguments)
        {
            AutomationTransaction transaction;
            String error;
            if (!ParseTransaction(arguments, transaction, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, error);

            return ExecuteManaged(MakeScope<TransactionCommand>(std::move(transaction), BuildDefaultTransactionBuilders()));
        }
    }// namespace Editor
}// namespace Ailu
