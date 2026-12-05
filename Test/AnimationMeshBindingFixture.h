#pragma once

#include "AnimationRuntimeFixture.h"
#include "Automation/AutomationAdapter.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/AutomationSceneCommands.h"
#include "Automation/AutomationTransaction.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Render/Material.h"

namespace Ailu::Tests::AnimationMeshBindingFixture
{
    using namespace Ailu::Editor;
    using namespace Ailu::Tests::AnimationRuntimeFixture;
    using Value = AutomationValue;

    inline bool Same(const ECS::CSkeletonMesh &left, const ECS::CSkeletonMesh &right)
    {
        if (left._p_mesh != right._p_mesh || left._mesh_guid != right._mesh_guid || left._p_mats != right._p_mats ||
            left._material_guids != right._material_guids || left._motion_vector_type != right._motion_vector_type ||
            left._transformed_aabbs.size() != right._transformed_aabbs.size())
            return false;
        for (size_t index = 0u; index < left._transformed_aabbs.size(); ++index)
        {
            if (left._transformed_aabbs[index]._min != right._transformed_aabbs[index]._min ||
                left._transformed_aabbs[index]._max != right._transformed_aabbs[index]._max)
                return false;
        }
        return true;
    }

    inline void RunBindingChecks(const Assets &assets)
    {
        const String type(ECS::CSkeletonMesh::StaticTypeName());
        AutomationAdapterRegistry::Get().Initialize();
        auto &components = ComponentEditorRegistry::Get();
        if (components.Find(ECS::CSkeletonMesh::StaticComponentTypeId()) == nullptr)
            components.Register<ECS::CSkeletonMesh>("Skeleton Mesh", "Rendering", 250);
        const auto *adapter = AutomationAdapterRegistry::Get().Resolve(type);
        Check(adapter != nullptr && ComponentDescriptorRegistry::Get().Find(type) != nullptr,
              "public component adapter resolves the narrow native SkeletonMesh descriptor");
        auto original_mesh = MakeRef<Render::SkeletonMesh>("BindingOriginalMetadata");
        original_mesh->SetSkeletonAsset(assets._skeleton, assets._skeleton_object);
        auto target_mesh = MakeRef<Render::SkeletonMesh>("BindingTargetMetadata");
        target_mesh->SetSkeletonAsset(assets._skeleton, assets._skeleton_object);
        // Empty geometry supplies only registered type/reference metadata. No renderability or image acceptance is claimed by this CPU fixture.
        const Guid original_guid = Save("BindingOriginalMetadata", original_mesh);
        const Guid target_guid = Save("BindingTargetMetadata", target_mesh);
        auto &resources = ResourceMgr::Get();
        const auto target_handle = resources.GetOrCreateAssetHandle<Render::SkeletonMesh>(target_guid);
        Check(resources.GetAssetRegistry().GetState(target_handle) == EAssetLoadState::kReady && target_handle.Resolve().get() == target_mesh.get() &&
              resources.GetAsset(target_guid)->_p_obj.get() == target_mesh.get(), "metadata fixture has an exact ready published owning mesh identity");
        Check(resources.Load<Render::SkeletonMesh>(target_guid) == nullptr && target_handle.Resolve().get() == target_mesh.get(),
              "ordinary CPU-only mesh Load remains graphics-unavailable and does not replace the published metadata Ref");
        auto scene = MakeRef<SceneManagement::Scene>("BindingScene", false);
        Asset *scene_asset = ResourceMgr::Get().CreateAsset("project://Runtime/BindingScene.almap", scene, false);
        Check(scene_asset != nullptr, "native binding Scene is registered as a real asset");
        scene->SetAssetGuid(scene_asset->GetGuid());
        Check(scene->AssetGuid() == scene_asset->GetGuid(), "native binding commands have an actual registered Scene identity");
        const auto entity = scene->AddObject("BoundActor");
        auto &registry = scene->GetRegister();
        ECS::CSkeletonMesh original;
        original._p_mesh = original_mesh;
        original._mesh_guid = Guid::EmptyGuid();
        original._p_mats = {MakeRef<Render::Material>()};
        original._material_guids = {Guid::Generate()};
        original._transformed_aabbs = {AABB(Vector3f(-2.0f), Vector3f(3.0f))};
        original._motion_vector_type = ECS::EMotionVectorType::kForceZero;
        registry.AddComponent<ECS::CSkeletonMesh>(entity) = original;
        const auto mesh = [&]() -> ECS::CSkeletonMesh & { return *registry.GetComponent<ECS::CSkeletonMesh>(entity); };
        for (const Value &invalid : {Value(assets._sprites[0u].ToString()), Value(Guid::Generate().ToString()), Value("malformed"), Value{}, Value(true)})
        {
            Check(!adapter->WriteProperty(type, &mesh(), "_mesh_guid", invalid)._success && Same(mesh(), original),
                  "wrong-type/unknown/malformed/null/boolean mesh assignment leaves the complete component untouched");
        }
        Check(adapter->WriteProperty(type, &mesh(), "_mesh_guid", Value(target_guid.ToString()))._success &&
              mesh()._p_mesh == target_mesh && mesh()._mesh_guid == target_guid, "valid public typed GUID commits the exact ready published SkeletonMesh Ref");
        auto assigned = original;
        assigned._p_mesh = target_mesh;
        assigned._mesh_guid = target_guid;
        Check(Same(mesh(), assigned), "mesh binding preserves all materials, bounds and motion settings");
        Check(adapter->WriteProperty(type, &mesh(), "_mesh_guid", Value(""))._success && mesh()._p_mesh == nullptr && mesh()._mesh_guid.IsEmpty(),
              "explicit empty GUID string clears both native mesh reference and persistent identity");
        mesh() = original;
        AutomationTargetRef target;
        target._kind = EAutomationTargetKind::kComponent;
        target._scene_guid = scene->AssetGuid();
        target._entity_guid = scene->GetEntityGuid(entity);
        target._component_type = type;
        EditorCommandContext context;
        context._scene = scene.get();
        SetPropertyCommand empty_guid(target, "_mesh_guid", Value(target_guid.ToString()));
        Check(empty_guid.Execute(context)._success && mesh()._p_mesh == target_mesh && empty_guid.Undo(context)._success && Same(mesh(), original),
              "Undo restores a nonnull original owning Ref even when its original GUID field was empty");
        const String original_uri = ResourceMgr::Get().GetAsset(original_guid)->_asset_path;
        auto replacement_asset = MakeScope<Asset>(original_guid, Render::SkeletonMesh::StaticType(), original_uri);
        auto replacement_mesh = MakeRef<Render::SkeletonMesh>("PublishedReplacementMetadata");
        replacement_mesh->SetSkeletonAsset(assets._skeleton, assets._skeleton_object);
        replacement_asset->_p_obj = replacement_mesh;
        Check(ResourceMgr::Get().RegisterAsset(std::move(replacement_asset), true) != nullptr &&
              ResourceMgr::Get().GetOrCreateAssetHandle<Render::SkeletonMesh>(original_guid).Resolve().get() == replacement_mesh.get(),
              "real same-GUID publication replaces the registry object independently from a retained consumer Ref");
        original._mesh_guid = original_guid;
        mesh() = original;
        SetPropertyCommand retained(target, "_mesh_guid", Value(target_guid.ToString()));
        Check(retained.Execute(context)._success && retained.Undo(context)._success && Same(mesh(), original) && mesh()._p_mesh != replacement_mesh,
              "Undo restores the exact retained old Ref rather than reloading the new object behind the same GUID");
        const u64 edit_before = scene->EditRevision();
        const u64 asset_before = scene_asset->GetRevision();
        const u64 saved_before = scene_asset->GetSavedRevision();
        const bool dirty_before = scene_asset->IsDirty();
        AutomationTransaction transaction;
        transaction._operations.push_back({"bind", {}, {}});
        transaction._operations.push_back({"reject", {}, {}});
        HashMap<String, TransactionOperationBuilder> builders;
        builders.emplace("bind", [target, target_guid](const AutomationObject &) -> Scope<IEditorCommand>
            { return MakeScope<SetPropertyCommand>(target, "_mesh_guid", Value(target_guid.ToString())); });
        builders.emplace("reject", [target, wrong = assets._sprites[0u]](const AutomationObject &) -> Scope<IEditorCommand>
            { return MakeScope<SetPropertyCommand>(target, "_mesh_guid", Value(wrong.ToString())); });
        TransactionCommand failed(std::move(transaction), std::move(builders));
        const auto rolled_back = failed.Execute(context);
        Check(!rolled_back._success && rolled_back._details.contains("state_restored") && rolled_back._details.at("state_restored").AsBool() &&
              rolled_back._details.at("rollback_failures").AsArray().empty() && Same(mesh(), original) && scene->EditRevision() == edit_before &&
              scene_asset->GetRevision() == asset_before && scene_asset->GetSavedRevision() == saved_before && scene_asset->IsDirty() == dirty_before,
              "actual mid-transaction wrong-type failure restores the exact Ref/GUID/all component values and Scene/asset revisions/dirty state");
        registry.SetComponentEnabled<ECS::CSkeletonMesh>(entity, false);
        RemoveComponentCommand removed(scene->AssetGuid(), target._entity_guid, type);
        Check(removed.Execute(context)._success && !registry.HasComponent<ECS::CSkeletonMesh>(entity), "generic native Remove removes the real component");
        Check(removed.Undo(context)._success && registry.HasComponent<ECS::CSkeletonMesh>(entity) && Same(mesh(), original) &&
              !registry.IsComponentEnabled<ECS::CSkeletonMesh>(entity), "Remove Undo restores the complete owning component plus disabled state");
        const auto added_entity = scene->AddObject("AddCheck");
        AddComponentCommand added(scene->AssetGuid(), scene->GetEntityGuid(added_entity), type);
        Check(added.Execute(context)._success && registry.HasComponent<ECS::CSkeletonMesh>(added_entity) && added.Undo(context)._success &&
              !registry.HasComponent<ECS::CSkeletonMesh>(added_entity), "generic native Add/Undo uses the existing component editor registration");
        registry.SetComponentEnabled<ECS::CSkeletonMesh>(entity, true);
        SetPropertyCommand changed(target, "_mesh_guid", Value(target_guid.ToString()));
        Check(changed.Execute(context)._success, "identity regression first executes a real typed mesh change");
        scene->RemoveObject(entity);
        Check(!changed.Undo(context)._success && mesh()._p_mesh == target_mesh,
              "pending-delete entity cannot receive stale owning mesh restoration");
        scene->PrepareForRender();
        const auto replacement_entity = scene->AddObject("GenerationReplacement", target._entity_guid);
        Check(replacement_entity != entity, "persistent entity GUID reuse creates a different full Entity generation");
        auto &new_component = registry.AddComponent<ECS::CSkeletonMesh>(replacement_entity);
        new_component = assigned;
        Check(!changed.Undo(context)._success && Same(*registry.GetComponent<ECS::CSkeletonMesh>(replacement_entity), assigned),
              "old SetProperty Undo cannot overwrite a new generation sharing the same persistent GUID");
        AutomationTargetRef new_target = target;
        new_target._entity_guid = scene->GetEntityGuid(replacement_entity);
        RemoveComponentCommand removed_generation(scene->AssetGuid(), new_target._entity_guid, type);
        Check(removed_generation.Execute(context)._success, "generation Remove regression captures a real full component");
        scene->RemoveObject(replacement_entity);
        scene->PrepareForRender();
        const auto last_entity = scene->AddObject("ThirdGeneration", new_target._entity_guid);
        Check(last_entity != replacement_entity && !removed_generation.Undo(context)._success &&
              !registry.HasComponent<ECS::CSkeletonMesh>(last_entity), "old Remove Undo cannot add its component to a new generation with the same GUID");
        auto &last_component = registry.AddComponent<ECS::CSkeletonMesh>(last_entity);
        last_component = original;
        AutomationTargetRef last_target = target;
        last_target._entity_guid = scene->GetEntityGuid(last_entity);
        SetPropertyCommand scene_change(last_target, "_mesh_guid", Value(target_guid.ToString()));
        Check(scene_change.Execute(context)._success, "Scene-instance regression executes before replacing the owning Scene");
        RemoveComponentCommand remove_scene(scene->AssetGuid(), last_target._entity_guid, type);
        Check(remove_scene.Execute(context)._success, "Scene-instance Remove regression captures before replacing its owner");
        const Guid old_scene_guid = scene->AssetGuid();
        const String scene_uri = scene_asset->_asset_path;
        auto other_scene = MakeRef<SceneManagement::Scene>("SameGuidSceneReplacement", false);
        other_scene->SetAssetGuid(old_scene_guid);
        const auto other_entity = other_scene->AddObject("SameGuidActor", last_target._entity_guid);
        auto other_asset = MakeScope<Asset>(old_scene_guid, SceneManagement::Scene::StaticType(), scene_uri);
        other_asset->_p_obj = other_scene;
        Check(ResourceMgr::Get().RegisterAsset(std::move(other_asset), true) != nullptr && other_scene->AssetGuid() == old_scene_guid,
              "new actual Scene instance is registered under the old persistent Scene GUID");
        EditorCommandContext other_context;
        other_context._scene = other_scene.get();
        Check(!remove_scene.Undo(other_context)._success && !other_scene->GetRegister().HasComponent<ECS::CSkeletonMesh>(other_entity),
              "old Remove Undo refuses a different Scene instance even when Scene and entity GUIDs both match");
        other_scene->GetRegister().AddComponent<ECS::CSkeletonMesh>(other_entity) = assigned;
        Check(!scene_change.Undo(other_context)._success &&
              Same(*other_scene->GetRegister().GetComponent<ECS::CSkeletonMesh>(other_entity), assigned),
              "old SetProperty Undo refuses a different Scene instance without touching its owning binding");


        auto bounds_scene = MakeRef<SceneManagement::Scene>("DerivedSkeletonBounds", false);
        const auto bounds_entity = bounds_scene->AddObject("PublicBoundedMesh");
        auto &bounds_registry = bounds_scene->GetRegister();
        auto &bounds_component = bounds_registry.AddComponent<ECS::CSkeletonMesh>(bounds_entity);
        auto *bounds_transform = bounds_registry.GetComponent<ECS::TransformComponent>(bounds_entity);
        Check(bounds_transform != nullptr && bounds_transform->SetLocalPosition(Vector3f(3.0f, 4.0f, 5.0f)),
              "bounds regression uses a real Scene Transform with independently declared translation");
        Check(adapter->WriteProperty(type, &bounds_component, "_mesh_guid", Value(target_guid.ToString()))._success &&
              bounds_component._transformed_aabbs.empty(), "public mesh writer changes only the owning pair, leaving derived bounds to Scene preparation");
        const AABB first_bounds[]{AABB(Vector3f(-1.0f), Vector3f(1.0f)), AABB(Vector3f(0.0f), Vector3f(2.0f))};
        target_mesh->SetBounds(std::span<const AABB>(first_bounds, 2u));
        bounds_scene->PrepareForRender();
        Check(bounds_component._transformed_aabbs.size() == 2u &&
              bounds_component._transformed_aabbs[0u]._min == Vector3f(2.0f, 3.0f, 4.0f) &&
              bounds_component._transformed_aabbs[0u]._max == Vector3f(4.0f, 5.0f, 6.0f) &&
              bounds_component._transformed_aabbs[1u]._min == Vector3f(3.0f, 4.0f, 5.0f) &&
              bounds_component._transformed_aabbs[1u]._max == Vector3f(5.0f, 6.0f, 7.0f),
              "actual PrepareForRender sizes an initially empty skeletal bounds cache and writes both translated boxes");
        const AABB grown_bounds[]{first_bounds[0u], first_bounds[1u], AABB(Vector3f(-2.0f), Vector3f(0.0f))};
        target_mesh->SetBounds(std::span<const AABB>(grown_bounds, 3u));
        Check(bounds_transform->SetLocalPosition(Vector3f(7.0f, 8.0f, 9.0f)), "bounds regression changes the actual Transform before the next frame");
        bounds_scene->PrepareForRender();
        Check(bounds_component._transformed_aabbs.size() == 3u &&
              bounds_component._transformed_aabbs[0u]._min == Vector3f(6.0f, 7.0f, 8.0f) &&
              bounds_component._transformed_aabbs[2u]._min == Vector3f(5.0f, 6.0f, 7.0f) &&
              bounds_component._transformed_aabbs[2u]._max == Vector3f(7.0f, 8.0f, 9.0f),
              "actual PrepareForRender grows the cache with mesh bounds and refreshes existing plus new transformed values");
        const AABB smaller_bounds[]{AABB(Vector3f(-2.0f), Vector3f(3.0f))};
        target_mesh->SetBounds(std::span<const AABB>(smaller_bounds, 1u));
        bounds_scene->PrepareForRender();
        Check(bounds_component._transformed_aabbs.size() == 1u &&
              bounds_component._transformed_aabbs[0u]._min == Vector3f(5.0f, 6.0f, 7.0f) &&
              bounds_component._transformed_aabbs[0u]._max == Vector3f(10.0f, 11.0f, 12.0f),
              "actual PrepareForRender shrinks the cache and replaces its remaining transformed box");
        target_mesh->SetBounds(std::span<const AABB>{});
        bounds_scene->PrepareForRender();
        Check(bounds_component._transformed_aabbs.empty(), "actual PrepareForRender drops stale cached boxes when the same mesh has no bounds");
        // The registry now publishes replacement_mesh for original_guid; bind that real current object explicitly.
        replacement_mesh->SetBounds(std::span<const AABB>(first_bounds, 2u));
        Check(adapter->WriteProperty(type, &bounds_component, "_mesh_guid", Value(original_guid.ToString()))._success &&
              bounds_component._p_mesh == replacement_mesh && bounds_component._transformed_aabbs.empty(),
              "public same-type mesh replacement preserves the pair-only contract before derived synchronization");
        bounds_scene->PrepareForRender();
        Check(bounds_component._transformed_aabbs.size() == 2u &&
              bounds_component._transformed_aabbs[1u]._min == Vector3f(7.0f, 8.0f, 9.0f) &&
              bounds_component._transformed_aabbs[1u]._max == Vector3f(9.0f, 10.0f, 11.0f),
              "actual PrepareForRender synchronizes bounds after a real public mesh replacement without GPU Apply");
    }
}
