#include "Animation/RootMotion.h"
#include <algorithm>
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "Assets/AssetLoader.h"
#include "Assets/WidgetAsset.h"
#include "Assets/PrefabAsset.h"
#include "Animation/Clip.h"
#include "Scene/PrefabSystem.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Physics/3D/Physics3DRuntime.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Scene/EntityReference.h"
#include "Scene/EntitySerializer.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/Components/AnimationComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/Components/SpriteComponents.h"
#include "Scene/ComponentManager.h"
#if defined(_WIN32) && defined(_DEBUG)
#include <crtdbg.h>
#endif
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::SceneManagement;
    namespace fs = std::filesystem;
    u32 s_checks = 0u;
    u32 s_component_fault_rejections = 0u;
    u32 s_component_postconstruction_rejections = 0u;
    bool s_save_listener_dirty_preserved = false;
    bool s_scene_hud_metadata_verified = false;
    bool s_animator_roundtrip_verified = false;
    bool s_prefab_refresh_demand_verified = false;
    bool s_scene_binding_channels_verified = false;

    void Require(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
        {
            throw std::runtime_error(message);
        }
    }
#if defined(_WIN32) && defined(_DEBUG)
    thread_local long s_component_fail_after = -1;
    _CRT_ALLOC_HOOK s_previous_component_hook = nullptr;
    int __cdecl RejectComponentAllocation(int operation, void *data, size_t bytes, int kind, long request, const unsigned char *file, int line)
    {
        if (operation == _HOOK_ALLOC && kind != _CRT_BLOCK && s_component_fail_after >= 0 && s_component_fail_after-- == 0)
        {
            s_component_fail_after = -1;
            return 0;
        }
        return s_previous_component_hook ? s_previous_component_hook(operation, data, bytes, kind, request, file, line) : 1;
    }
    struct ComponentAllocationFailureScope
    {
        explicit ComponentAllocationFailureScope(long successful_allocations)
        {
            s_previous_component_hook = _CrtSetAllocHook(RejectComponentAllocation);
            s_component_fail_after = successful_allocations;
        }
        ~ComponentAllocationFailureScope()
        {
            s_component_fail_after = -1;
            _CrtSetAllocHook(s_previous_component_hook);
            s_previous_component_hook = nullptr;
        }
    };
    struct ComponentFailureProbe
    {
        inline static u32 s_live = 0u;
        inline static bool s_candidate_constructed = false;
        u32 _value = 0u;
        explicit ComponentFailureProbe(u32 value = 0u) : _value(value)
        {
            ++s_live;
            if (_value == 99u)
            {
                s_candidate_constructed = true;
            }
        }
        ComponentFailureProbe(const ComponentFailureProbe &other) : ComponentFailureProbe(other._value) {}
        ComponentFailureProbe(ComponentFailureProbe &&other) noexcept : ComponentFailureProbe(other._value) {}
        ComponentFailureProbe &operator=(const ComponentFailureProbe &) = default;
        ComponentFailureProbe &operator=(ComponentFailureProbe &&) noexcept = default;
        ~ComponentFailureProbe() { --s_live; }
    };
#endif
    void CheckComponentAllocationFailures()
    {
#if defined(_WIN32) && defined(_DEBUG)
        bool completed = false;
        for (long allocation = 0; allocation < 32; ++allocation)
        {
            ECS::ComponentManager<ComponentFailureProbe> manager;
            manager.Create(static_cast<ECS::Entity>(1u), 1u);
            ComponentFailureProbe::s_candidate_constructed = false;
            bool failed = false;
            try
            {
                ComponentAllocationFailureScope fault(allocation);
                manager.Create(static_cast<ECS::Entity>(2u), 99u);
            }
            catch (const std::bad_alloc &)
            {
                failed = true;
            }
            // The hook is disarmed before all validation, diagnostics and recovery operations.
            if (failed)
            {
                ++s_component_fault_rejections;
                if (ComponentFailureProbe::s_candidate_constructed)
                {
                    ++s_component_postconstruction_rejections;
                }
                Require(manager.Count() == 1u && manager.ViewEntity().size() == 1u && manager.GetIndex(static_cast<ECS::Entity>(2u)) == -1 &&
                            manager.GetComponent(static_cast<ECS::Entity>(1u))->_value == 1u && ComponentFailureProbe::s_live == 1u,
                        "component allocation failure rolls back component/entity arrays, lookup and candidate lifetime");
                manager.Create(static_cast<ECS::Entity>(3u), 3u);
                Require(manager.Count() == 2u && manager.GetEntity(1u) == static_cast<ECS::Entity>(3u) &&
                            manager.GetComponent(static_cast<ECS::Entity>(3u))->_value == 3u, "component manager remains reusable after failed lookup insertion");
            }
            else
            {
                Require(manager.Count() == 2u && manager.ViewEntity().size() == 2u && manager.GetComponent(static_cast<ECS::Entity>(2u))->_value == 99u,
                        "uninjected component creation commits all parallel structures");
                completed = true;
                break;
            }
        }
        Require(completed && s_component_fault_rejections > 0u && s_component_postconstruction_rejections > 0u && ComponentFailureProbe::s_live == 0u,
                "fault sweep observes both preconstruction and postcomponent lookup failures without leaked probes");
        std::cout << "component_create_fault_rejections=" << s_component_fault_rejections
                  << " postcomponent_rejections=" << s_component_postconstruction_rejections
                  << " allocation_size_exclusions=none scope=single_container_Create_only\n";
#endif
    }
    String Bytes(const Path &path)
    {
        std::ifstream stream(path, std::ios::binary);
        Require(stream.good(), "open isolated fixture");
        return {std::istreambuf_iterator<char>(stream), {}};
    }
    void Write(const Path &path, const String &bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream stream(path, std::ios::binary);
        stream.write(bytes.data(), bytes.size());
        Require(stream.good(), "write isolated fixture");
    }
    void WriteDocument(const Path &path, SceneAssetDocument &document)
    {
        JsonArchive archive;
        document.Serialize(archive);
        Write(path, archive.SaveToString());
    }
    SceneEntityDocument Row(const char *name, const Guid &guid, const Guid &parent = Guid::EmptyGuid(), u32 sibling = 0u)
    {
        SceneEntityDocument row;
        row._entity_guid = guid;
        row._tag_component._name = name;
        row._has_transform_component = true;
        row._transform_component._position = Vector3f(1.25f, 2.5f, 3.75f);
        row._has_hierarchy_component = true;
        row._hierarchy_component._parent_guid = parent;
        row._hierarchy_component._sibling_index = sibling;
        return row;
    }
    SceneAssetDocument Document(const char *name)
    {
        SceneAssetDocument document;
        document._header._guid = Guid::Generate().ToString();
        document._header._asset_type = "Ailu::SceneManagement::Scene";
        document._header._asset_name = name;
        document._scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
        return document;
    }
    void CheckDocumentOnly(AssetSystem &resources)
    {
        auto document = Document("Document only");
        const Guid mesh = Guid::Generate();
        const Guid material = Guid::Generate();
        auto row = Row("Unloaded graphics", Guid::Generate());
        row._has_static_mesh_component = true;
        row._static_mesh_component._mesh_guid = mesh.ToString();
        row._static_mesh_component._material_guids.push_back(material.ToString());
        row._has_script_component = true;
        row._script_component._script_asset = Guid::Generate();
        row._has_rigidbody_component = true;
        row._has_collider_component = true;
        document._entities.push_back(row);
        document._header._dependencies.push_back({mesh, EAssetDependencyType::kRuntime});
        document._header._dependencies.push_back({material, EAssetDependencyType::kRuntime});
        const String uri = "project://Scenes/DocumentOnly.almap";
        const auto path = AssetSystem::GetResSysPath(uri);
        WriteDocument(path, document);
        const String original = Bytes(path);
        const auto before = resources.LoadDiagnostics();
        Physics3DRuntime untouched_physics;
        const auto pin = resources.Load<SceneAssetDocument>(uri);
        const auto loaded = pin.Resolve();
        Require(loaded && loaded->_header._guid == document._header._guid && loaded->_entities.size() == 1u,
                "CPU-only document Load preserves old Scene header GUID and all rows");
        Require(resources.Database().Find(uri)->_type == SceneAssetDocument::StaticType(), "Catalog maps persisted Scene to document runtime type");
        Require(resources.GetAssetRegistry().QueryResident(Scene::StaticType()).empty(), "Registry has no runtime Scene payload");
        Require(resources.GetAssetRegistry().QueryResident(Render::Mesh::StaticType()).empty() &&
                    resources.GetAssetRegistry().QueryResident(Render::Material::StaticType()).empty(),
                "document loading creates no Mesh or Material payload");
        const auto after = resources.LoadDiagnostics();
        Require(after._prepare_count == before._prepare_count + 1u && after._integrate_count == before._integrate_count + 1u &&
                    after._commit_count == before._commit_count + 1u && after._mesh_worker_prepares == before._mesh_worker_prepares &&
                    after._texture_worker_prepares == before._texture_worker_prepares,
                "document request runs only its own unified flight and no entity resource prepare");
        Require(!untouched_physics.IsInitialized() && untouched_physics.GetWorldCount() == 0u,
                "CPU document load does not initialize physics or create a world");
        Require(Bytes(path) == original, "loading old Scene header never rewrites the asset");
        Require(!resources.GetHandle<Render::Mesh>(mesh).IsValid() && !resources.GetHandle<Render::Material>(material).IsValid(),
                "document entity references do not create fake resource identities");
        Require(!SceneMgr::InstantiateDocument(*loaded, false), "explicit instantiation rejects unavailable Required graphics in CPU-only mode");
    }
    void CheckInstancesAndSubset(AssetSystem &resources)
    {
        auto document = Document("Two independent scenes");
        const auto parent_guid = Guid::Generate();
        const auto first_guid = Guid::Generate();
        const auto second_guid = Guid::Generate();
        auto parent = Row("Parent", parent_guid);
        parent._has_environment_component = true;
        parent._environment_component._source = ECS::EEnvironmentSource::kProceduralSky;
        parent._environment_component._intensity = 1.375f;
        auto first = Row("First", first_guid, parent_guid, 0u);
        first._has_sprite_renderer_component = true;
        first._sprite_renderer_component._flip_x = true;
        first._sprite_renderer_component._sorting_layer = 7;
        first._disabled_components.push_back("SpriteRendererComponent");
        first._has_rigidbody_2d_component = true;
        first._rigidbody_2d_component._gravity_scale = 0.375f;
        auto second = Row("Second", second_guid, parent_guid, 1u);
        second._has_camera_component = true;
        second._camera_component._auto_texture_mip_bias = false;
        second._has_rigidbody_component = true;
        ECS::CRigidBody body;
        body._mass = 3.125f;
        second._rigidbody_component.CaptureFrom(body);
        second._has_collider_component = true;
        ECS::CCollider collider;
        collider._param = Vector3f(0.00012345f, 0.375f, 0.625f);
        second._collider_component.CaptureFrom(collider);
        document._entities = {second, parent, first}; // Persistence order differs from hierarchy order.
        const auto before = resources.LoadDiagnostics();
        auto a = SceneMgr::InstantiateDocument(document, false);
        auto b = SceneMgr::InstantiateDocument(document, false);
        Require(a && b && a != b && a->ValidateEntityGuidIndex() && b->ValidateEntityGuidIndex(), "one document creates two valid independent ECS instances");
        const auto a_first = a->FindEntity(first_guid);
        const auto b_first = b->FindEntity(first_guid);
        Require(a_first != ECS::kInvalidEntity && b_first != ECS::kInvalidEntity, "persistent GUID resolves in both instances");
        EntityReference reference{Guid(document._header._guid), first_guid};
        Require(reference.Resolve(*a) == a_first && reference.Resolve(*b) == b_first, "EntityReference resolves through the supplied scene instance");
        auto *a_transform = a->GetRegister().GetComponent<ECS::TransformComponent>(a_first);
        auto *b_transform = b->GetRegister().GetComponent<ECS::TransformComponent>(b_first);
        a_transform->SetLocalPosition(Vector3f(91.0f));
        a->MarkEdited();
        Require(b_transform->GetLocalPosition() == first._transform_component._position && a->EditRevision() != b->EditRevision(),
                "instance transform and edit revision are independent");
        Require(!b->GetRegister().IsComponentEnabled<ECS::SpriteRendererComponent>(b_first), "disabled component remains disabled");
        const auto parent_entity = b->FindEntity(parent_guid);
        const auto *hierarchy = b->GetRegister().GetComponent<ECS::CHierarchy>(parent_entity);
        Require(hierarchy && hierarchy->_first_child == b_first &&
                    b->GetRegister().GetComponent<ECS::CHierarchy>(b_first)->_next_sibling == b->FindEntity(second_guid),
                "parent-first hierarchy preserves sibling order even with shuffled document rows");
        SceneAssetDocument captured;
        Require(EntitySerializer::BuildSceneDocument(*b, captured), "capture explicit complete Scene instance");
        auto round_trip = SceneMgr::InstantiateDocument(captured, false);
        Require(round_trip && round_trip->FindEntity(second_guid) != ECS::kInvalidEntity, "captured document creates a fresh instance with the same GUIDs");
        const auto round_second = round_trip->FindEntity(second_guid);
        Require(round_trip->GetRegister().GetComponent<ECS::CRigidBody>(round_second)->_mass == 3.125f &&
                    round_trip->GetRegister().GetComponent<ECS::CCollider>(round_second)->_param == collider._param,
                "physics values retain round-trip numeric precision");
        a.reset();
        Require(reference.Resolve(*b) == b_first && b->GetRegister().GetComponent<ECS::TransformComponent>(b_first) == b_transform,
                "destroying one instance preserves the other entity and component");
        Scene subset("Subset", false);
        const auto existing = subset.AddObject("Existing parent", parent_guid);
        ResolvedAssetSet assets;
        EntityLoadContext context;
        context._assets = &assets;
        Vector<ECS::Entity> created;
        String error;
        Require(EntitySerializer::InstantiateEntities(subset, std::span<const SceneEntityDocument>(&first, 1u), context, created, &error),
                "subset restores a selected child under an explicitly existing parent");
        Require(created.size() == 1u && subset.FindEntity(first_guid) == created[0] && subset.FindEntity(second_guid) == ECS::kInvalidEntity &&
                    subset.GetRegister().GetComponent<ECS::CHierarchy>(created[0])->_parent == existing,
                "subset creates only requested rows and keeps the existing parent");
        const auto entity_count = subset.EntityView().size();
        const auto edit_revision = subset.EditRevision();
        const auto structure_revision = subset.StructureRevision();
        const Vector<ECS::Entity> expected_output = created;
        const auto reject = [&](Vector<SceneEntityDocument> invalid, const char *message)
        {
            error.clear();
            Require(!EntitySerializer::InstantiateEntities(subset, invalid, context, created, &error) && !error.empty(), message);
            Require(created == expected_output && subset.EntityView().size() == entity_count && subset.EditRevision() == edit_revision &&
                        subset.StructureRevision() == structure_revision && subset.FindEntity(parent_guid) == existing && subset.ValidateEntityGuidIndex(),
                    "failed subset preserves output, other entities, hierarchy, GUID index and revisions");
        };
        reject({first}, "existing Scene GUID collision is rejected");
        auto missing_parent = Row("Missing parent", Guid::Generate(), Guid::Generate());
        reject({missing_parent}, "subset with missing parent is rejected");
        auto duplicate = Row("Duplicate", Guid::Generate());
        reject({duplicate, duplicate}, "duplicate group GUID is rejected before mutation");
        auto cycle_a = Row("Cycle A", Guid::Generate());
        auto cycle_b = Row("Cycle B", Guid::Generate(), cycle_a._entity_guid);
        cycle_a._hierarchy_component._parent_guid = cycle_b._entity_guid;
        reject({cycle_a, cycle_b}, "group parent cycle is rejected before mutation");
        auto invalid_physics = second;
        invalid_physics._entity_guid = Guid::Generate();
        invalid_physics._rigidbody_component._mass = std::numeric_limits<float>::quiet_NaN();
        reject({invalid_physics}, "invalid numeric physics group is rejected before mutation");
        auto unavailable = Row("Unavailable mesh", Guid::Generate());
        unavailable._has_static_mesh_component = true;
        unavailable._static_mesh_component._mesh_guid = Guid::Generate().ToString();
        reject({unavailable}, "unprepared Required snapshot is rejected without synchronous load");
        const Guid unavailable_mesh(unavailable._static_mesh_component._mesh_guid);
        assets._snapshots.push_back({unavailable_mesh, MakeRef<Object>("Wrong resource type")});
        reject({unavailable}, "wrong-typed prepared snapshot is rejected before mutation");
        assets._snapshots.clear();
        const auto prepared_mesh = MakeRef<Render::Mesh>("Prepared mesh with one fallback");
        assets._snapshots.push_back({unavailable_mesh, prepared_mesh});
        const Guid missing_material = Guid::Generate();
        unavailable._static_mesh_component._material_guids = {missing_material.ToString(), missing_material.ToString()};
        assets._embedded_materials[unavailable_mesh] = {MakeRef<Render::Material>(nullptr, "Only first slot fallback"), nullptr};
        reject({unavailable}, "each repeated material slot requires its own real embedded fallback");
        assets._snapshots.clear();
        assets._embedded_materials.clear();
        const auto after = resources.LoadDiagnostics();
        Require(after._prepare_count == before._prepare_count && after._integrate_count == before._integrate_count && after._commit_count == before._commit_count,
                "shared serializer and resource-free instance creation issue no asset loads");
    }
    void CheckHudMetadata(AssetSystem &resources)
    {
        auto widget = MakeRef<WidgetAsset>("CPU Scene HUD");
        widget->SetDesignSize({640.0f, 360.0f});
        auto canvas = MakeRef<UI::Canvas>();
        canvas->Name("M5HudRoot");
        auto *label = canvas->AddChild<UI::Text>("M5 Scene HUD");
        label->Name("M5HudLabel");
        widget->SetRoot(canvas);
        const auto authored = resources.Authoring().CreateAndSave("project://UI/M5CpuHud.alasset", widget);
        Require(authored._success && !authored._guid.IsEmpty(), "CPU-only fixture persists a real WidgetAsset with a named Text control");
        auto document = Document("HUD metadata Scene");
        document._game_ui_asset_guid = authored._guid.ToString();
        document._entities.push_back(Row("HUD actor", Guid::Generate()));
        auto first = SceneMgr::InstantiateDocument(document, false);
        auto second = SceneMgr::InstantiateDocument(document, false);
        Require(first && second && first->GameUIAssetGuid() == authored._guid && second->GameUIAssetGuid() == authored._guid,
                "two independent Scene instances retain the same authored HUD identity as scene metadata");
        SceneAssetDocument captured;
        Require(EntitySerializer::BuildSceneDocument(*second, captured) && captured._game_ui_asset_guid == document._game_ui_asset_guid,
                "explicit Scene capture preserves the scene-level HUD GUID");
        first->SetGameUIAssetGuid(Guid::EmptyGuid());
        first.reset();
        Require(second->GameUIAssetGuid() == authored._guid && document._game_ui_asset_guid == authored._guid.ToString() &&
                    label->GetText() == "M5 Scene HUD", "changing and destroying one Scene does not mutate another HUD identity or its source Widget");
        const String uri = "project://Scenes/HudRoundTrip.almap";
        const auto path = AssetSystem::GetResSysPath(uri);
        WriteDocument(path, captured);
        const auto loaded = resources.Load<SceneAssetDocument>(uri).Resolve();
        Require(loaded && loaded->_game_ui_asset_guid == authored._guid.ToString(), "CPU-only document round-trip retains the scene HUD GUID");
        const auto restored = SceneMgr::InstantiateDocument(*loaded, false);
        Require(restored && restored->GameUIAssetGuid() == authored._guid && resources.GetHandle<WidgetAsset>(authored._guid).ResolveMutableSnapshot() == widget,
                "restoring the captured document preserves HUD metadata and the actual prepared Widget version");
        s_scene_hud_metadata_verified = true;
    }
    Guid SaveCpuAnimationClip(AssetSystem &resources, const String &uri, const String &name)
    {
        auto clip = MakeRef<AnimationClip>();
        clip->Name(name);
        clip->FrameCount(30u);
        clip->Duration(2.5f);
        clip->FrameRate(12.0f);
        clip->FrameDuration(1.0f / 12.0f);
        clip->IsLooping(false);
        const auto saved = resources.Authoring().CreateAndSave(uri, clip);
        Require(saved._success && !saved._guid.IsEmpty() && !resources.Authoring().EditState(saved._guid).IsDirty(),
                "persist a real clean CPU AnimationClip through its production handler");
        return saved._guid;
    }
    void CheckAnimatorRoundTrip(AssetSystem &resources)
    {
        const auto clip_guid = SaveCpuAnimationClip(resources, "project://Animation/M5AnimatorClip.alasset", "M5 Animator Clip");
        auto document = Document("Animator persistence");
        const Guid scene_guid(document._header._guid);
        const auto entity_guid = Guid::Generate();
        auto row = Row("Authored Animator", entity_guid);
        row._has_animator_component = true;
        row._animator_component._controller_guid = "";
        row._animator_component._clip_guid = clip_guid.ToString();
        row._animator_component._speed = 1.625f;
        row._animator_component._play_on_awake = false;
        row._animator_component._root_motion_mode = SerializeRootMotionMode(ERootMotionMode::kInPlace);
        row._disabled_components.push_back("AnimatorComponent");
        document._entities.push_back(row);
        const String uri = "project://Scenes/AnimatorRoundTrip.almap";
        WriteDocument(AssetSystem::GetResSysPath(uri), document);
        const auto loaded = resources.Load<SceneAssetDocument>(uri).Resolve();
        Require(loaded != nullptr, "load Animator Scene document without creating its runtime instance");
        auto instance = SceneMgr::InstantiateDocument(*loaded, false);
        Require(instance && instance->FindEntity(entity_guid) != ECS::kInvalidEntity, "instantiate CPU Animator Scene through the shared restore path");
        const auto assert_instance = [&](const Scene &scene)
        {
            const auto entity = scene.FindEntity(entity_guid);
            const auto *animator = scene.GetRegister().GetComponent<ECS::AnimatorComponent>(entity);
            Require(animator && animator->_controller.IsEmpty() && animator->_clip == clip_guid && animator->_speed == 1.625f &&
                        !animator->_play_on_awake && animator->_root_motion_mode == ERootMotionMode::kInPlace &&
                        !scene.GetRegister().IsComponentEnabled<ECS::AnimatorComponent>(entity),
                    "Animator identity, nondefault speed/play/root motion and disabled state survive restoration");
            Require(animator->_instance == kInvalidAnimationInstanceHandle && !animator->_started,
                    "restored Animator carries no live animation instance or started runtime state");
        };
        assert_instance(*instance);
        SceneAssetDocument captured;
        Require(EntitySerializer::BuildSceneDocument(*instance, captured), "capture the explicit Animator runtime instance");
        const auto assert_document = [&](const SceneAssetDocument &value)
        {
            Require(value._entities.size() == 1u && value._entities[0]._has_animator_component &&
                        value._entities[0]._entity_guid == entity_guid, "captured Animator document retains entity and component identity");
            const auto &fields = value._entities[0]._animator_component;
            const auto &disabled = value._entities[0]._disabled_components;
            Require(fields._controller_guid == row._animator_component._controller_guid && fields._clip_guid == row._animator_component._clip_guid &&
                        fields._speed == row._animator_component._speed && fields._play_on_awake == row._animator_component._play_on_awake &&
                        fields._root_motion_mode == row._animator_component._root_motion_mode &&
                        std::find(disabled.begin(), disabled.end(), "AnimatorComponent") != disabled.end(),
                    "every persistent Animator document field and disabled flag match the authored source");
        };
        assert_document(captured);
        const auto state = resources.Authoring().EditState(scene_guid);
        const auto revision = resources.GetHandle<SceneAssetDocument>(scene_guid).GetRevision();
        Require(resources.Authoring().SaveSceneDocument(scene_guid, MakeRef<SceneAssetDocument>(captured), state._revision, revision),
                "save the explicitly captured Animator document with current edit and published revisions");
        Require(resources.ReloadAsset(scene_guid), "reload the persisted Animator document from its actual file");
        const auto restored_document = resources.GetHandle<SceneAssetDocument>(scene_guid).ResolveMutableSnapshot();
        Require(restored_document != nullptr, "saved Animator document has a registered current version");
        assert_document(*restored_document);
        const auto restored = SceneMgr::InstantiateDocument(*restored_document, false);
        Require(restored != nullptr, "instantiate the saved/reloaded Animator document independently");
        assert_instance(*restored);
        s_animator_roundtrip_verified = true;
        std::cout << "animator_roundtrip=PASS controller=empty clip=registered nondefault_fields=3 disabled=preserved runtime_state=reset\n";
    }
    void CheckPrefabRefreshDemand(AssetSystem &resources)
    {
        const auto clip_a = SaveCpuAnimationClip(resources, "project://Animation/M5PrefabA.alasset", "M5 Prefab Clip A");
        const auto clip_b = SaveCpuAnimationClip(resources, "project://Animation/M5PrefabB.alasset", "M5 Prefab Clip B");
        const auto handle_a = resources.GetHandle<AnimationClip>(clip_a);
        const auto handle_b = resources.GetHandle<AnimationClip>(clip_b);
        const auto dependency_index = static_cast<size_t>(EAssetPinReason::kDependency);
        const auto demand = [&](const auto &handle)
        {
            return resources.GetAssetRegistry().QueryResidency(handle)._counts[dependency_index];
        };
        const auto baseline_a = demand(handle_a);
        const auto baseline_b = demand(handle_b);
        const auto total_baseline_a = resources.GetAssetRegistry().QueryResidency(handle_a)._pin_count;
        const auto total_baseline_b = resources.GetAssetRegistry().QueryResidency(handle_b)._pin_count;
        PrefabAssetDocument prefab;
        prefab._header._guid = Guid::Generate().ToString();
        prefab._header._asset_type = PrefabAssetDocument::StaticType()->FullName();
        prefab._header._asset_name = "Prepared demand prefab";
        prefab._root = Guid::Generate();
        PrefabEntityDocument row;
        row._guid = prefab._root;
        row._name = "Animator owner";
        row._entity = Row("Animator owner", row._guid);
        row._entity._has_animator_component = true;
        row._entity._animator_component._clip_guid = clip_a.ToString();
        row._entity._animator_component._play_on_awake = false;
        row._entity._disabled_components.push_back("AnimatorComponent");
        prefab._entities.push_back(row);
        Scene scene("Prefab demand", false);
        const auto first = PrefabSystem::Instantiate(scene, prefab)._root;
        Require(first != ECS::kInvalidEntity && demand(handle_a) > baseline_a, "actual Prefab instance owns registered Clip dependency demand");
        const auto one_owner_demand = demand(handle_a) - baseline_a;
        const auto second = PrefabSystem::Instantiate(scene, prefab)._root;
        Require(second != ECS::kInvalidEntity && second != first && demand(handle_a) == baseline_a + one_owner_demand * 2u,
                "two independently instantiated Prefab groups retain separate real prepared demand");
        const auto stable_entities = scene.EntityNum();
        for (u32 iteration = 0u; iteration < 8u; ++iteration)
        {
            Require(PrefabSystem::Refresh(scene, first, prefab), "repeat actual Prefab refresh using its temporary component probes");
            scene.FixedUpdate(0.0f);
            Require(scene.EntityNum() == stable_entities && demand(handle_a) == baseline_a + one_owner_demand * 2u &&
                        demand(handle_b) == baseline_b, "successful refresh does not accumulate temporary probe entities or dependency pins");
        }
        Require(PrefabSystem::RecordPropertyOverride(scene, first, ECS::AnimatorComponent::StaticTypeName(), "_clip"),
                "record the first instance's authored Clip override");
        prefab._entities[0]._entity._animator_component._clip_guid = clip_b.ToString();
        Require(PrefabSystem::Refresh(scene, first, prefab), "refresh preserves actual override while incoming source references another Clip");
        scene.FixedUpdate(0.0f);
        Require(scene.GetRegister().GetComponent<ECS::AnimatorComponent>(first)->_clip == clip_a &&
                    demand(handle_a) == baseline_a + one_owner_demand * 2u && demand(handle_b) == baseline_b,
                "effective prepared demand retains actual override and releases incoming-only unused Clip");
        scene.GetRegister().RemoveComponent<ECS::AnimatorComponent>(second);
        Require(PrefabSystem::Refresh(scene, second, prefab), "refresh restores a missing Animator from the changed Clip source");
        scene.FixedUpdate(0.0f);
        Require(scene.GetRegister().GetComponent<ECS::AnimatorComponent>(second)->_clip == clip_b &&
                    demand(handle_a) == baseline_a + one_owner_demand && demand(handle_b) == baseline_b + one_owner_demand,
                "successful source switch releases the old Clip demand and owns the new actual Clip");
        for (u32 iteration = 0u; iteration < 8u; ++iteration)
        {
            Require(PrefabSystem::Refresh(scene, second, prefab), "repeat refresh after changing the actual Clip source");
            scene.FixedUpdate(0.0f);
            Require(demand(handle_a) == baseline_a + one_owner_demand && demand(handle_b) == baseline_b + one_owner_demand &&
                        scene.EntityNum() == stable_entities, "changed-source refresh keeps actual shared resource demand bounded");
        }
        scene.RemoveObject(first);
        scene.FixedUpdate(0.0f);
        Require(!scene.IsValidEntity(first) && demand(handle_a) == baseline_a && demand(handle_b) == baseline_b + one_owner_demand,
                "deleting one actual Prefab root releases only its demand while the other instance stays alive");
        scene.RemoveObject(second);
        scene.FixedUpdate(0.0f);
        Require(!scene.IsValidEntity(second) && demand(handle_a) == baseline_a && demand(handle_b) == baseline_b,
                "deleting the last actual Prefab root releases its prepared demand");
        PrefabAssetDocument detached;
        detached._header = prefab._header;
        detached._root = Guid::Generate();
        PrefabEntityDocument detached_root;
        detached_root._guid = detached._root;
        detached_root._name = "Detach root";
        detached_root._entity = Row("Detach root", detached_root._guid);
        auto detached_child = row;
        detached_child._guid = Guid::Generate();
        detached_child._parent = detached._root;
        detached_child._name = "Detached Animator child";
        detached_child._entity._tag_component._name = detached_child._name;
        detached._entities = {detached_root, detached_child};
        const auto detached_instance = PrefabSystem::Instantiate(scene, detached)._root;
        Require(detached_instance != ECS::kInvalidEntity, "instantiate a root/child group sharing one prepared dependency bundle");
        const auto child = scene.GetRegister().GetComponent<ECS::CHierarchy>(detached_instance)->_first_child;
        Require(child != ECS::kInvalidEntity && PrefabSystem::Unpack(scene, detached_instance) && scene.Reparent(child, scene.SceneRoot(), false),
                "unpack and detach the actual Animator consumer without replacing its resource ownership");
        scene.RemoveObject(detached_instance);
        scene.FixedUpdate(0.0f);
        Require(!scene.IsValidEntity(detached_instance) && scene.IsValidEntity(child) && demand(handle_a) == baseline_a + one_owner_demand,
                "deleting the old root cannot release the surviving detached consumer's demand");
        scene.RemoveObject(child);
        scene.FixedUpdate(0.0f);
        Require(demand(handle_a) == baseline_a && demand(handle_b) == baseline_b &&
                    resources.GetAssetRegistry().QueryResidency(handle_a)._pin_count == total_baseline_a &&
                    resources.GetAssetRegistry().QueryResidency(handle_b)._pin_count == total_baseline_b &&
                    handle_a.IsValid() && handle_b.IsValid() && resources.Database().Find(clip_a) && resources.Database().Find(clip_b),
                "last actual consumer deletion restores exact pin baselines while preserving registered asset identities");
        s_prefab_refresh_demand_verified = true;
        std::cout << "prefab_refresh_demand=PASS refreshes=18 source_switch=preserved override=preserved detached_consumer=preserved "
                     "dependency_pins_returned_to_baseline=1\n";
    }
    void CheckSceneBindingChannels(AssetSystem &resources)
    {
        const auto clip_a = SaveCpuAnimationClip(resources, "project://Animation/M4SceneChannelA.alasset", "M4 Scene channel A");
        const auto clip_b = SaveCpuAnimationClip(resources, "project://Animation/M4SceneChannelB.alasset", "M4 Scene channel B");
        const auto clip_c = SaveCpuAnimationClip(resources, "project://Animation/M4SceneChannelC.alasset", "M4 Scene channel C");
        const auto handle_a = resources.GetHandle<AnimationClip>(clip_a);
        const auto handle_b = resources.GetHandle<AnimationClip>(clip_b);
        const auto handle_c = resources.GetHandle<AnimationClip>(clip_c);
        constexpr size_t kConsumerIndex = static_cast<size_t>(EAssetPinReason::kConsumer);
        const auto consumer = [&](const auto &handle) { return resources.GetAssetRegistry().QueryResidency(handle)._counts[kConsumerIndex]; };
        const auto base_a = consumer(handle_a), base_b = consumer(handle_b), base_c = consumer(handle_c);
        const auto total_a = resources.GetAssetRegistry().QueryResidency(handle_a)._pin_count;
        const auto total_b = resources.GetAssetRegistry().QueryResidency(handle_b)._pin_count;
        const auto total_c = resources.GetAssetRegistry().QueryResidency(handle_c)._pin_count;
        const auto demand = [&](const Guid &guid)
        {
            auto assets = CreateResolvedAssetSet();
            Require(assets && assets.use_count() == 1u && assets->_bindings.empty(),
                    "Engine prepared-owner factory returns a fresh independently owned bundle");
            auto binding = resources.BindAssetReference(guid, EAssetPinReason::kConsumer);
            Require(binding._pin && binding._handle.IsValid(), "Scene channel uses an actual registered owner residency binding");
            assets->_bindings.push_back(std::move(binding));
            return assets;
        };
        const auto pins = [&](u64 a, u64 b, u64 c)
        {
            return consumer(handle_a) == base_a + a && consumer(handle_b) == base_b + b && consumer(handle_c) == base_c + c;
        };
        {
            Scene scene("Independent demand channels", false);
            const auto first = scene.AddObject("First channel consumer", Guid::Generate());
            const auto second = scene.AddObject("Second channel consumer", Guid::Generate());
            const ECS::Entity first_owner[] = {first};
            const ECS::Entity both_owners[] = {first, second};
            scene.RetainAssets(demand(clip_a), first_owner);
            scene.RetainAssets(demand(clip_b), first_owner, "live_link");
            scene.RetainAssets(demand(clip_c), first_owner, "other_feature");
            Require(pins(1u, 1u, 1u), "default and two named Scene demand channels coexist without replacing one another");
            scene.RetainAssets(demand(clip_a), first_owner, "live_link");
            Require(pins(2u, 0u, 1u), "replacing one named Scene channel releases only its old asset demand");
            scene.RetainAssets(demand(clip_b), first_owner);
            Require(pins(1u, 1u, 1u), "legacy default-channel replacement preserves both named Scene demand channels");
            scene.RetainAssets(nullptr, first_owner, "live_link");
            Require(pins(0u, 1u, 1u), "clearing one named Scene channel preserves unrelated default and feature demand");
            scene.RetainAssets(nullptr, first_owner);
            Require(pins(0u, 0u, 1u), "clearing the default Scene channel does not clear an independent feature channel");
            scene.RetainAssets(nullptr, first_owner, "other_feature");
            Require(pins(0u, 0u, 0u), "clearing the final entity channel returns real consumer pins to their original baseline");
            bool rejected_global_channel = false;
            try
            {
                scene.RetainAssets(demand(clip_c), {}, "invalid_global_channel");
            }
            catch (const std::invalid_argument &)
            {
                rejected_global_channel = true;
            }
            Require(rejected_global_channel && pins(0u, 0u, 0u), "named Scene demand requires explicit consumers and leaks no rejected binding");
            scene.RetainAssets(demand(clip_a));
            auto prepared = demand(clip_b);
            std::weak_ptr<ResolvedAssetSet> prepared_owner = prepared;
            scene.RetainAssets(prepared, both_owners, "shared_consumer_bundle");
            Require(prepared.use_count() == 3u, "Scene retains the exact Engine factory owner for both consumers without cloning");
            prepared.reset();
            Require(pins(1u, 1u, 0u), "two Scene consumers may share one prepared binding while legacy global demand remains owned");
            resources.EvictUnused();
            Require(handle_a.ReadState()._state == EAssetLoadState::kReady && handle_b.ReadState()._state == EAssetLoadState::kReady &&
                        pins(1u, 1u, 0u), "forced residency trim respects actual Scene-owned demand without budget or grace changes");
            scene.RemoveObject(first);
            scene.FixedUpdate(0.0f);
            Require(!scene.IsValidEntity(first) && scene.IsValidEntity(second) && pins(1u, 1u, 0u) && !prepared_owner.expired(),
                    "deleting one shared-bundle consumer preserves the surviving actual Scene demand");
            scene.RemoveObject(second);
            scene.FixedUpdate(0.0f);
            Require(!scene.IsValidEntity(second) && pins(1u, 0u, 0u) && prepared_owner.expired(),
                    "deleting the last shared consumer releases its binding while legacy global Scene demand remains");
        }
        Require(pins(0u, 0u, 0u) && resources.GetAssetRegistry().QueryResidency(handle_a)._pin_count == total_a &&
                    resources.GetAssetRegistry().QueryResidency(handle_b)._pin_count == total_b &&
                    resources.GetAssetRegistry().QueryResidency(handle_c)._pin_count == total_c,
                "Scene destruction releases all remaining global/channel ownership and restores exact total pin baselines");
        resources.EvictUnused();
        Require(handle_a.ReadState()._state == EAssetLoadState::kUnloaded && handle_b.ReadState()._state == EAssetLoadState::kUnloaded &&
                    handle_c.ReadState()._state == EAssetLoadState::kUnloaded,
                "assets with no surviving Scene consumer can be normally evicted after the final demand is released");
        s_scene_binding_channels_verified = true;
    }
    void CheckEditing(AssetSystem &resources)
    {
        auto document = Document("Editor source");
        document._header._asset_type = "Scene";
        const auto guid = Guid(document._header._guid);
        const auto actor_guid = Guid::Generate();
        auto actor = Row("Original", actor_guid);
        actor._has_script_component = true;
        actor._has_rigidbody_component = true;
        actor._has_collider_component = true;
        actor._disabled_components = {"ScriptComponent", "CRigidBody", "CCollider"};
        document._entities.push_back(actor);
        const String uri = "project://Scenes/Editing.almap";
        const auto path = AssetSystem::GetResSysPath(uri);
        WriteDocument(path, document);
        SceneMgr manager;
        const auto editor = manager.OpenScene(uri);
        Require(editor && manager.ActiveScene() == editor.get(), "SceneMgr opens a document into its editing instance");
        const auto old_document = resources.GetHandle<SceneAssetDocument>(guid).ResolveMutableSnapshot();
        Require(old_document && static_cast<const Object *>(old_document.get()) != static_cast<const Object *>(editor.get()),
                "Registry document and manager Scene have different ownership and runtime types");
        Require(old_document->_header._asset_type == "Scene", "legacy short Scene header maps to document without spelling rewrite");
        editor->RenameEntity(editor->FindEntity(actor_guid), "Unsaved editor change");
        const auto modified = resources.Authoring().EditState(guid);
        Require(modified.IsDirty() && !resources.Authoring().Save(guid), "generic authoring Save rejects an out-of-date dirty Scene document");
        manager.EnterPlayMode();
        Require(manager.IsPlaying() && manager.ActiveScene() != editor.get(), "Play owns an independent runtime instance");
        auto *play = manager.ActiveScene();
        Require(play->GetRegister().GetComponent<ECS::TagComponent>(play->FindEntity(actor_guid))->_name == "Unsaved editor change",
                "Play clone includes unsaved editing state");
        const auto play_actor = play->FindEntity(actor_guid);
        Require(!play->GetRegister().IsComponentEnabled<ECS::ScriptComponent>(play_actor) &&
                    !play->GetRegister().IsComponentEnabled<ECS::CRigidBody>(play_actor) &&
                    !play->GetRegister().IsComponentEnabled<ECS::CCollider>(play_actor),
                "Play clone preserves disabled Script and Physics components");
        play->RenameEntity(play_actor, "Runtime only");
        Require(!manager.SaveScene(*play), "runtime Play clone cannot overwrite the source Scene asset");
        Require(!manager.OpenScene("project://Scenes/Missing.almap") && manager.ActiveScene() == play && manager.IsPlaying(),
                "failed scene open preserves the active runtime scene and mode");
        manager.ExitPlayMode();
        Require(manager.ActiveScene() == editor.get() &&
                    editor->GetRegister().GetComponent<ECS::TagComponent>(editor->FindEntity(actor_guid))->_name == "Unsaved editor change",
                "Play exit preserves the editing instance and unsaved values");
        Require(manager.SaveScene(*editor), "manager saves its explicit editing instance");
        Require(!resources.Authoring().EditState(guid).IsDirty(), "successful explicit Scene save clears asset dirty state");
        const auto saved = resources.GetHandle<SceneAssetDocument>(guid).ResolveMutableSnapshot();
        Require(saved && saved != old_document && saved->_entities[0]._tag_component._name == "Unsaved editor change" &&
                    old_document->_entities[0]._tag_component._name == "Original", "save publishes new document and retains old exact immutable snapshot");
        const auto dirty_only_revision = editor->EditRevision();
        editor->GetRegister().GetComponent<ECS::TagComponent>(editor->FindEntity(actor_guid))->_name = "Dirty-only authoring change";
        editor->MarkDirty();
        Require(editor->EditRevision() == dirty_only_revision && resources.Authoring().EditState(guid).IsDirty(),
                "legacy MarkDirty-only authoring retains its revision and marks the editing asset dirty");
        Require(manager.SaveAllScenes(), "SaveAllScenes captures dirty-only manager-owned editing changes");
        const auto dirty_only_saved = resources.GetHandle<SceneAssetDocument>(guid).ResolveMutableSnapshot();
        Require(dirty_only_saved && dirty_only_saved->_entities[0]._tag_component._name == "Dirty-only authoring change" &&
                    !resources.Authoring().EditState(guid).IsDirty(), "dirty-only SaveAllScenes publishes the explicit instance values");
        editor->GetRegister().GetComponent<ECS::TagComponent>(editor->FindEntity(actor_guid))->_name = "Captured before callback";
        editor->MarkDirty();
        const auto callback_edit_revision = editor->EditRevision();
        bool callback_fired = false;
        bool callback_observed_committed_document = false;
        const auto listener = resources.AddAssetReloadedListener([&](const Guid &changed)
        {
            if (changed != guid || callback_fired)
            {
                return;
            }
            callback_fired = true;
            const auto published = resources.GetHandle<SceneAssetDocument>(guid).ResolveMutableSnapshot();
            callback_observed_committed_document = published && published->_entities[0]._tag_component._name == "Captured before callback";
            editor->GetRegister().GetComponent<ECS::TagComponent>(editor->FindEntity(actor_guid))->_name = "Callback dirty edit";
            editor->MarkDirty();
        });
        const bool callback_save_succeeded = manager.SaveScene(*editor);
        resources.RemoveAssetReloadedListener(listener);
        Require(callback_save_succeeded && callback_fired && callback_observed_committed_document,
                "Scene save listener observes the committed captured document before making its own edit");
        const auto callback_saved = resources.GetHandle<SceneAssetDocument>(guid).ResolveMutableSnapshot();
        Require(callback_saved && callback_saved->_entities[0]._tag_component._name == "Captured before callback" &&
                    Bytes(path).find("Captured before callback") != String::npos && Bytes(path).find("Callback dirty edit") == String::npos,
                "first save persists exactly its pre-notification capture, not a later callback edit");
        Require(editor->EditRevision() == callback_edit_revision && editor->HasUnsavedEdits() && resources.Authoring().EditState(guid).IsDirty() &&
                    editor->GetRegister().GetComponent<ECS::TagComponent>(editor->FindEntity(actor_guid))->_name == "Callback dirty edit",
                "MarkDirty-only save callback preserves dirty instance and Catalog state despite unchanged Scene edit revision");
        Require(!resources.Authoring().Save(guid), "generic Save cannot silently overwrite a callback-dirty Scene with its prior document");
        Require(manager.SaveAllScenes(), "next SaveAllScenes captures the remaining callback edit");
        const auto callback_final = resources.GetHandle<SceneAssetDocument>(guid).ResolveMutableSnapshot();
        Require(callback_final && callback_final->_entities[0]._tag_component._name == "Callback dirty edit" && !editor->HasUnsavedEdits() &&
                    !resources.Authoring().EditState(guid).IsDirty() && callback_saved->_entities[0]._tag_component._name == "Captured before callback",
                "second save publishes callback values, clears dirty state and leaves the old exact snapshot unchanged");
        s_save_listener_dirty_preserved = true;
        Require(saved->_header._asset_type == "Scene", "explicit editing-instance save preserves original compatible Scene type spelling");
        const auto saved_bytes = Bytes(path);
        manager.EnterSimulateMode();
        Require(manager.IsSimulating(), "Simulate still uses the manager editing workflow");
        manager.ExitSimulateMode();
        Require(!manager.IsSimulating() && manager.ActiveScene() == editor.get() && Bytes(path) == saved_bytes,
                "Simulate exit does not implicitly save or replace the asset");
        Require(resources.ReloadAsset(guid), "explicit document reload succeeds without replacing ECS");
        Require(manager.ActiveScene() == editor.get() &&
                    resources.GetHandle<SceneAssetDocument>(guid).ResolveMutableSnapshot()->_entities[0]._tag_component._name == "Callback dirty edit",
                "document reload preserves callback-saved values and does not silently replace the open editing instance");
        Require(!manager.SaveScene(*editor), "save rejects document publication conflict until an explicit safe reopen");
        SceneShutdownContext shutdown;
        manager.ShutdownScenes(shutdown);
    }
}

int main(int argc, char **argv)
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    if (argc != 2)
    {
        return 2;
    }
    const auto root = fs::absolute(argv[1]).lexically_normal();
    if (!root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(root))
    {
        return 2;
    }
    fs::create_directories(root);
    fs::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(4u, "SceneAssetSeparationBackground");
    int result = 0;
    try
    {
        AssetSystemInitConfig config;
        config._engine_root = root / "Engine";
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        Write(config._engine_root / "assetdb.alasset", "{\"assets\":[]}");
        fs::create_directories(config._project_asset_root);
        fs::create_directories(config._project_library_root);
        CheckComponentAllocationFailures();
        AssetSystem resources;
        Require(resources.Initialize(config) == 0, "CPU-only ResourceMgr initializes without GraphicsContext");
        CheckDocumentOnly(resources);
        CheckInstancesAndSubset(resources);
        CheckHudMetadata(resources);
        CheckAnimatorRoundTrip(resources);
        CheckPrefabRefreshDemand(resources);
        CheckEditing(resources);
        CheckSceneBindingChannels(resources);
        resources.BeginShutdown();
        resources.Drain();
        resources.ReleaseRuntimeResources();
        std::ofstream report(root / "result.json", std::ios::binary);
        report << "{\"milestone\":\"M5\",\"passed\":true,\"checks\":" << (s_checks + 1u)
               << ",\"component_fault_rejections\":" << s_component_fault_rejections
               << ",\"component_postconstruction_rejections\":" << s_component_postconstruction_rejections
               << ",\"animator_roundtrip_verified\":" << (s_animator_roundtrip_verified ? "true" : "false")
               << ",\"prefab_refresh_demand_verified\":" << (s_prefab_refresh_demand_verified ? "true" : "false")
               << ",\"scene_binding_channels_verified\":" << (s_scene_binding_channels_verified ? "true" : "false")
               << ",\"scene_hud_metadata_verified\":" << (s_scene_hud_metadata_verified ? "true" : "false")
               << ",\"save_listener_dirty_preserved\":" << (s_save_listener_dirty_preserved ? "true" : "false")
               << ",\"component_fault_size_exclusions\":false,\"scope\":\"CPU document-only flight, independent instances, hierarchy/subset rejection, explicit editor save and Play/Simulate\"}";
        Require(report.good(), "persist independent M5 CPU oracle");
        std::cout << "SceneAssetSeparationSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "SceneAssetSeparationSmoke FAIL checks=" << s_checks << ": " << error.what() << '\n';
        result = 1;
    }
    Core::ThreadPool::Shutdown();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
