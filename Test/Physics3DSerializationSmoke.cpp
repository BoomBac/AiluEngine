#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Guid.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "AssetHandlerFixture.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetHandlers.h"
#include "Assets/PrefabAsset.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Project/ProjectManager.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Scene/EntitySerializer.h"
#include "Scene/PrefabSystem.h"
#include <cmath>
#include <crtdbg.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::ECS;
    using namespace Ailu::SceneManagement;
    constexpr float kStep = 1.0f / 60.0f;
    u32 s_passed = 0;

    void Check(bool condition, const String &message)
    {
        if (!condition) throw std::runtime_error(message);
    }
    void Require(const Physics3DResult &result) { Check(bool(result), result._message); }
    String Bytes(const Path &path)
    {
        std::ifstream stream(path, std::ios::binary);
        Check(stream.good(), "read " + PathUtils::ToUtf8(path));
        return String(std::istreambuf_iterator<char>(stream), {});
    }
    template<typename T>
    String Json(T &document)
    {
        JsonArchive archive;
        SerializerWrapper<T>::Serialize(&document, archive);
        return archive.SaveToString();
    }
    template<typename T>
    T Read(const String &text)
    {
        JsonArchive archive;
        Check(archive.LoadFromString(text), "parse fixture JSON");
        T document;
        SerializerWrapper<T>::Deserialize(&document, archive);
        return document;
    }
    template<typename T>
    void Write(const Path &path, T &document)
    {
        Check(!std::filesystem::exists(path), "refuse to overwrite " + PathUtils::ToUtf8(path));
        JsonArchive archive;
        SerializerWrapper<T>::Serialize(&document, archive);
        Check(archive.Save(path), "save fixture");
    }
    TransformComponent &TransformOf(Scene &scene, Entity entity) { return *scene.GetRegister().GetComponent<TransformComponent>(entity); }
    CRigidBody &RigidOf(Scene &scene, Entity entity) { return *scene.GetRegister().GetComponent<CRigidBody>(entity); }
    CCollider &ColliderOf(Scene &scene, Entity entity) { return *scene.GetRegister().GetComponent<CCollider>(entity); }
    void SameConfig(const CRigidBody &first, const CRigidBody &second)
    {
        SceneRigidBodyComponentDocument a, b;
        a.CaptureFrom(first);
        b.CaptureFrom(second);
        Check(Json(a) == Json(b), "all persistent Rigidbody fields round trip");
    }
    void SameConfig(const CCollider &first, const CCollider &second)
    {
        SceneColliderComponentDocument a, b;
        a.CaptureFrom(first);
        b.CaptureFrom(second);
        Check(Json(a) == Json(b), "all persistent Collider fields round trip");
    }
    Entity Add(Scene &scene, const Vector3f &position, bool rigid = true)
    {
        const auto entity = scene.AddObject("physics", Guid::Generate());
        TransformOf(scene, entity).SetLocalPosition(position);
        scene.GetRegister().AddComponent<CCollider>(entity);
        if (rigid) scene.GetRegister().AddComponent<CRigidBody>(entity);
        return entity;
    }
    Entity Configured(Scene &scene)
    {
        const auto entity = Add(scene, Vector3f(0, 4, 0));
        auto &rigid = RigidOf(scene, entity);
        rigid._mass = 2;
        rigid._motion = EPhysics3DMotion::kDynamic;
        rigid._gravity_scale = 0.7f;
        rigid._allow_sleeping = false;
        rigid._continuous = true;
        auto &collider = ColliderOf(scene, entity);
        collider._param = Vector3f(0.5f, 0.75f, 0.5f);
        collider._center = Vector3f(0.2f, 0.1f, 0);
        collider._friction = 0.3f;
        collider._restitution = 0.25f;
        collider._layer = 3;
        collider._mask = 8;
        return entity;
    }
    SceneAssetDocument Document(Scene &scene)
    {
        SceneAssetDocument document;
        document._scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
        document._header._guid = Guid::Generate().ToString();
        document._header._asset_type = "Scene";
        document._header._asset_name = scene.Name();
        for (const auto entity: scene.GetRegister().EntityView<TagComponent>())
            if (!scene.IsSceneRoot(entity)) document._entities.emplace_back(EntitySerializer::BuildEntityDocument(scene, entity));
        return document;
    }
    AssetLoadResult LoadScene(AssetSystem &resources, const Path &path)
    {
        SceneAssetHandler implementation;
        IAssetHandler &handler = implementation;
        AssetLoadContext context;
        context._resource_mgr = &resources;
        const auto record = Test::ReadFixtureRecord(path, "project://physics.almap", SceneAssetDocument::StaticType());
        context._record = &record;
        context._storage = &resources.Storage();
        context._system_path = path;
        auto result = Test::LoadFixtureCandidate(handler, context);
        if (result)
        {
            const auto document = std::dynamic_pointer_cast<SceneAssetDocument>(result._object);
            result._object = document ? SceneMgr::InstantiateDocument(*document, false, &result._error) : nullptr;
        }
        if (!result)
        {
            std::cerr << "Scene fixture load failed path=" << PathUtils::ToUtf8(path) << " error=" << result._error << '\n';
        }
        return result;
    }
    void SaveScene(AssetSystem &resources, const AssetLoadResult &asset, const Path &path)
    {
        AssetRecord record;
        record._guid = asset._document_guid;
        record._uri = "project://physics.almap";
        record._type = SceneAssetDocument::StaticType();
        record._name = asset._name;
        AssetSaveContext context;
        context._record = &record;
        const auto scene = std::dynamic_pointer_cast<Scene>(asset._object);
        auto document = MakeRef<SceneAssetDocument>();
        Check(scene && EntitySerializer::BuildSceneDocument(*scene, *document), "capture explicit physics Scene instance");
        context._snapshot = document;
        context._storage = &resources.Storage();
        context._database = &resources.Database();
        context._registry = &resources.GetAssetRegistry();
        context._system_path = path;
        SceneAssetHandler handler;
        Check(Test::WriteFixtureDocument(path, static_cast<IAssetHandler &>(handler).Save(context)), "production SceneAssetHandler Save");
    }
    Physics3DSystem &Start(Scene &scene, Physics3DRuntime &runtime)
    {
        auto *physics = scene.EnablePhysics3D(runtime);
        scene.SetPhysics3DSimulating(true);
        return *physics;
    }
    void Tick(Scene &scene, u32 steps)
    {
        for (u32 i = 0; i < steps; ++i) scene.FixedUpdate(kStep);
    }
    void NoRuntimeFields(const String &json)
    {
        for (const char *field: {"_velocity", "_angular_velocity", "_force", "_torque", "_inertia", "_world", "_slot", "_generation", "_user_data"})
            Check(json.find(String("\"") + field + "\"") == String::npos, String("runtime field serialized: ") + field);
    }
    void Documents()
    {
        auto rigid = Read<SceneRigidBodyComponentDocument>("{}");
        auto collider = Read<SceneColliderComponentDocument>("{}");
        Check(rigid._physics_schema_version == 0 && collider._physics_schema_version == 0, "absent schema preserves legacy zero initializer");
        CRigidBody rb;
        CCollider col;
        Require(rigid.ApplyTo(rb));
        Require(collider.ApplyTo(col));
        Check(rb._mass == 1 && rb._motion == EPhysics3DMotion::kDynamic && !col._is_trigger && col._param == Vector3f(0.5f), "missing defaults");
        auto entity = Read<SceneEntityDocument>(
                R"({
  "_entity_guid": "01234567-89ab-cdef-0123-456789abcdef",
  "_tag_component": {
    "_name": "legacy"
  },
  "_has_rigidbody_component": true,
  "_rigidbody_component": {
    "_mass": 2
  },
  "_has_collider_component": true,
  "_collider_component": {
    "_type": "kBox",
    "_is_trigger": true,
    "_param": [
      1,
      2,
      3
    ]
  }
})");
        Check(entity._has_rigidbody_component && entity._has_collider_component, "legacy presence flags");
        Require(entity._collider_component.ApplyTo(col));
        Check(!col._is_trigger && col._param == Vector3f(1, 2, 3), "legacy explicit half extents and solid response");
        auto absent = Read<SceneEntityDocument>(
                R"({
  "_entity_guid": "01234567-89ab-cdef-0123-456789abcdef",
  "_tag_component": {},
  "_has_collider_component": false,
  "_collider_component": {}
})");
        Check(!absent._has_collider_component && !absent._has_rigidbody_component, "legacy false wins over subtree; no implicit components");
        auto current = Read<SceneRigidBodyComponentDocument>(R"({"_physics_schema_version":1,"_mass":2})");
        Require(current.ApplyTo(rb));
        Check(rb._mass == 2 && rb._gravity_scale == 1 && rb._allow_sleeping && !rb._continuous, "new missing fields retain stable defaults");
        auto new_collider = Read<SceneColliderComponentDocument>(R"({"_physics_schema_version":1,"_is_trigger":true})");
        Require(new_collider.ApplyTo(col));
        Check(col._is_trigger && col._friction == 0.5f && col._layer == 0 && col._mask == 0xffffffffu, "new trigger/defaults preserved");
        new_collider._param = Vector3f(0.0001f, 0.123456789f, 9999.999f);
        const auto exact = Json(new_collider);
        for (u32 cycle = 0; cycle < 10; ++cycle)
        {
            new_collider = Read<SceneColliderComponentDocument>(Json(new_collider));
            Check(Json(new_collider) == exact, "repeated decimal/minimum-dimension saves cannot drift");
        }
        std::cout << "METRIC missing_schema=0 legacy_half_extents=1,2,3 new_friction=" << col._friction << '\n';
    }
    void SceneRoundTrip(AssetSystem &resources, Physics3DRuntime &runtime, const Path &root)
    {
        Scene source("RoundTrip", false);
        const auto moving = Configured(source);
        const Vector3f authored_scale(2, 3, 4);
        TransformOf(source, moving).SetLocalScale(authored_scale);
        const auto entity_disabled = Add(source, Vector3f(5, 4, 0));
        source.SetEntityEnabled(entity_disabled, false);
        const auto component_disabled = Add(source, Vector3f(10, 4, 0));
        source.GetRegister().SetComponentEnabled<CCollider>(component_disabled, false);
        const auto rigid_disabled = Add(source, Vector3f(15, 4, 0));
        source.GetRegister().SetComponentEnabled<CRigidBody>(rigid_disabled, false);
        const auto no_physics = source.AddObject("no physics");
        const auto static_body = Add(source, Vector3f(20, -1, 0), false);
        RigidOf(source, moving)._velocity = Vector3f(4);
        RigidOf(source, moving)._force = Vector3f(99);
        auto document = Document(source);
        NoRuntimeFields(Json(document));
        Write(root / "new.almap", document);
        const auto golden = Bytes(root / "new.almap");
        auto loaded_asset = LoadScene(resources, root / "new.almap");
        Check(bool(loaded_asset), "production Scene load");
        auto &loaded = *std::dynamic_pointer_cast<Scene>(loaded_asset._object).get();
        const auto moved = loaded.FindEntity(source.GetEntityGuid(moving));
        Check(moved != kInvalidEntity && loaded.AssetGuid().ToString() == document._header._guid, "asset/entity GUID preserved");
        SameConfig(RigidOf(source, moving), RigidOf(loaded, moved));
        SameConfig(ColliderOf(source, moving), ColliderOf(loaded, moved));
        Check(RigidOf(loaded, moved)._velocity == Vector3f(0) && RigidOf(loaded, moved)._force == Vector3f(0), "instantaneous state is not initial state");
        Check(!loaded.IsEntityEnabled(loaded.FindEntity(source.GetEntityGuid(entity_disabled))), "entity enabled state");
        Check(!loaded.GetRegister().IsComponentEnabled<CCollider>(loaded.FindEntity(source.GetEntityGuid(component_disabled))), "component enabled state");
        Check(!loaded.GetRegister().HasComponent<CCollider>(loaded.FindEntity(source.GetEntityGuid(no_physics))), "no physics stays absent");
        Check(!loaded.GetRegister().HasComponent<CRigidBody>(loaded.FindEntity(source.GetEntityGuid(static_body))), "Collider-only stays Static");
        SaveScene(resources, loaded_asset, root / "saved.almap");
        auto second_asset = LoadScene(resources, root / "saved.almap");
        Check(bool(second_asset), "saved scene reload");
        auto &second = *std::dynamic_pointer_cast<Scene>(second_asset._object).get();
        const auto second_moving = second.FindEntity(source.GetEntityGuid(moving));
        SameConfig(RigidOf(loaded, moved), RigidOf(second, second_moving));
        SameConfig(ColliderOf(loaded, moved), ColliderOf(second, second_moving));
        Check(TransformOf(loaded, moved).GetLocalScale() == authored_scale &&
              TransformOf(second, second_moving).GetLocalScale() == authored_scale, "two Scene loads must retain authored Transform scale");
        auto &physics = Start(loaded, runtime);
        Tick(loaded, 1);
        const float expected_v = -9.8f * 0.7f * kStep * (1 - 0.05f * kStep);
        Check(std::abs(RigidOf(loaded, moved)._velocity.y - expected_v) < 0.0001f, "loaded gravity affects production simulation");
        Check(physics.GetBodyCount() == 2, "disabled/missing physics must not create bodies");
        auto &second_physics = Start(second, runtime);
        Tick(second, 1);
        const auto check_scaled = [&](Scene &scene, Entity entity, Physics3DSystem &system)
        {
            Physics3DBodyDesc applied;
            Require(system.ReadBodyDescription(entity, applied));
            Check(applied._half_extents == Vector3f(1, 2.25f, 2) &&
                  SqrMagnitude(applied._center - Vector3f(0.4f, 0.3f, 0)) < 1.0e-12f,
                "loaded collision dimensions/center must apply scale exactly once");
            SameConfig(ColliderOf(source, moving), ColliderOf(scene, entity));
            const auto center = applied._pose._position + applied._pose._rotation * applied._center;
            const auto axis = applied._pose._rotation * Vector3f::kRight;
            Physics3DQueryHit hit;
            Require(system.Raycast(scene.GetRegister(), center + axis * 2, -axis, 2, {}, hit));
            Check(hit._hit && hit._entity == entity && std::abs(hit._distance - 1) < 0.001f,
                "reloaded scaled Box SDK surface disagrees with authored local dimensions");
        };
        check_scaled(loaded, moved, physics);
        check_scaled(second, second_moving, second_physics);
        Check(Bytes(root / "new.almap") == golden, "load/save never rewrites input fixture");
        NoRuntimeFields(Bytes(root / "saved.almap"));
        for (auto motion: {EPhysics3DMotion::kKinematic, EPhysics3DMotion::kStatic})
        {
            RigidOf(loaded, moved)._motion = motion;
            const auto path = root / (motion == EPhysics3DMotion::kStatic ? "static.almap" : "kinematic.almap");
            SaveScene(resources, loaded_asset, path);
            auto motion_asset = LoadScene(resources, path);
            Check(bool(motion_asset), "explicit motion round trip");
            auto &motion_scene = *std::dynamic_pointer_cast<Scene>(motion_asset._object).get();
            const auto motion_entity = motion_scene.FindEntity(source.GetEntityGuid(moving));
            SameConfig(RigidOf(loaded, moved), RigidOf(motion_scene, motion_entity));
            const auto initial = TransformOf(motion_scene, motion_entity).GetLocalPosition();
            Start(motion_scene, runtime);
            Tick(motion_scene, 60);
            Check(TransformOf(motion_scene, motion_entity).GetLocalPosition() == initial, "Static/Kinematic loaded bodies ignore gravity");
        }
        std::cout << "METRIC loaded_gravity_velocity=" << RigidOf(loaded, moved)._velocity.y << " bodies=" << physics.GetBodyCount()
                  << " scale_round_trips=2 scaled_surface_rays=2\n";
    }
    void LegacyAndTriggers(AssetSystem &resources, Physics3DRuntime &runtime, const Path &root)
    {
        for (u32 shape = 0; shape < 5; ++shape)
        {
            Scene source("Legacy", false);
            const auto ground = Add(source, Vector3f(0, -0.5f, 0), false);
            ColliderOf(source, ground)._param = Vector3f(10, 0.5f, 10);
            const auto entity = Add(source, Vector3f(0, 5, 0));
            auto &collider = ColliderOf(source, entity);
            float support = 0.5f;
            if (shape == 1)
            {
                collider._type = EColliderType::kSphere;
                collider._param = Vector3f(0.5f, 0, 0);
            }
            else if (shape >= 2)
            {
                collider._type = EColliderType::kCapsule;
                collider._param = Vector3f(0.25f, 2, float(shape - 2));
                support = shape == 3 ? 1.25f : 0.25f;
            }
            auto document = Document(source);
            for (auto &row: document._entities)
            {
                row._rigidbody_component._physics_schema_version = 0;
                row._collider_component._physics_schema_version = 0;
                row._collider_component._is_trigger = true;
            }
            const auto path = root / ("legacy-" + std::to_string(shape) + ".almap");
            auto legacy_json = Json(document);
            const String schema = "\"_physics_schema_version\": 0,";
            for (auto offset = legacy_json.find(schema); offset != String::npos; offset = legacy_json.find(schema)) legacy_json.erase(offset, schema.size());
            {
                std::ofstream file(path, std::ios::binary);
                file << legacy_json;
                Check(file.good(), "write true schema-absent legacy fixture");
            }
            const auto golden = Bytes(path);
            auto loaded_asset = LoadScene(resources, path);
            Check(bool(loaded_asset), "legacy geometry load");
            auto &loaded = *std::dynamic_pointer_cast<Scene>(loaded_asset._object).get();
            const auto moved = loaded.FindEntity(source.GetEntityGuid(entity));
            Check(!ColliderOf(loaded, moved)._is_trigger, "legacy true migrates to solid");
            RigidOf(loaded, moved)._motion = EPhysics3DMotion::kDynamic;
            auto &physics = Start(loaded, runtime);
            Tick(loaded, 600);
            const float y = TransformOf(loaded, moved).GetLocalPosition().y;
            Check(physics.GetBodyCount() == 2 && std::abs(y - support) < 0.035f, "legacy geometry must land with unchanged dimensions");
            Check(Bytes(path) == golden, "legacy source unchanged");
            SaveScene(resources, loaded_asset, root / ("legacy-saved-" + std::to_string(shape) + ".almap"));
            std::cout << "METRIC legacy_shape=" << shape << " rest_y=" << y << " expected_support=" << support << '\n';
        }
        Scene source("Sensor", false);
        const auto ground = Add(source, Vector3f(0, -0.5f, 0), false);
        ColliderOf(source, ground)._param = Vector3f(10, 0.5f, 10);
        ColliderOf(source, ground)._is_trigger = true;
        const auto moving = Add(source, Vector3f(0, 4, 0));
        auto document = Document(source);
        Write(root / "sensor.almap", document);
        auto asset = LoadScene(resources, root / "sensor.almap");
        Check(bool(asset), "new sensor load");
        auto &loaded = *std::dynamic_pointer_cast<Scene>(asset._object).get();
        const auto entity = loaded.FindEntity(source.GetEntityGuid(moving));
        Start(loaded, runtime);
        Tick(loaded, 120);
        Check(TransformOf(loaded, entity).GetLocalPosition().y < -10, "schema 1 trigger must not apply solid response");
        ColliderOf(loaded, loaded.FindEntity(source.GetEntityGuid(ground)))._is_trigger = false;
        Require(loaded.GetRegister().GetSystem<Physics3DSystem>()->Teleport(loaded.GetRegister(), entity, {Vector3f(0, 4, 0), Quaternion()}));
        Tick(loaded, 240);
        Check(std::abs(TransformOf(loaded, entity).GetLocalPosition().y - 0.5f) < 0.035f, "runtime trigger change rebuilds response");
        std::cout << "METRIC sensor_fall_through=PASS restored_solid_y=" << TransformOf(loaded, entity).GetLocalPosition().y << '\n';
    }
    void Prefabs(AssetSystem &resources, const Path &root)
    {
        auto scene_ref = MakeRef<Scene>("Prefab", false);
        Scene &scene = *scene_ref;
        const auto source = Configured(scene);
        auto prefab = PrefabSystem::CreatePrefabDocument(scene, source);
        Check(bool(prefab), "create prefab");
        prefab->_header._guid = Guid::Generate().ToString();
        const auto local_guid = prefab->_root;
        const auto instance = PrefabSystem::Instantiate(scene, *prefab)._root;
        Check(instance != kInvalidEntity, "instantiate");
        SameConfig(RigidOf(scene, source), RigidOf(scene, instance));
        SameConfig(ColliderOf(scene, source), ColliderOf(scene, instance));
        Check(scene.GetEntityGuid(instance) != scene.GetEntityGuid(source), "Prefab instance scene GUID independent");
        RigidOf(scene, instance)._mass = 7;
        ColliderOf(scene, instance)._friction = 0.9f;
        Check(PrefabSystem::RecordPropertyOverride(scene, instance, CRigidBody::StaticTypeName(), "_mass"), "mass override");
        Check(PrefabSystem::RecordPropertyOverride(scene, instance, CCollider::StaticTypeName(), "_friction"), "friction override");
        auto &rigid_document = prefab->_entities[0]._entity._rigidbody_component;
        rigid_document._motion = "kKinematic";
        rigid_document._gravity_scale = 0.2f;
        rigid_document._allow_sleeping = true;
        rigid_document._continuous = false;
        auto &collider_document = prefab->_entities[0]._entity._collider_component;
        collider_document._type = "kSphere";
        collider_document._param = Vector3f(0.6f, 0, 0);
        collider_document._center = Vector3f(-0.1f, 0.2f, 0.3f);
        collider_document._is_trigger = true;
        collider_document._layer = 31;
        prefab->_entities[0]._entity._collider_component._mask = 16;
        prefab->_entities[0]._entity._collider_component._restitution = 0.6f;
        Check(PrefabSystem::Refresh(scene, instance, *prefab), "refresh with per-field overrides");
        Check(RigidOf(scene, instance)._mass == 7 && RigidOf(scene, instance)._gravity_scale == 0.2f, "Rigidbody override must not freeze sibling fields");
        Check(ColliderOf(scene, instance)._friction == 0.9f && ColliderOf(scene, instance)._mask == 16 && ColliderOf(scene, instance)._restitution == 0.6f,
              "Collider override must not freeze sibling fields");
        CRigidBody expected_rigid;
        CCollider expected_collider;
        Require(rigid_document.ApplyTo(expected_rigid));
        Require(collider_document.ApplyTo(expected_collider));
        expected_rigid._mass = 7;
        expected_collider._friction = 0.9f;
        SameConfig(RigidOf(scene, instance), expected_rigid);
        SameConfig(ColliderOf(scene, instance), expected_collider);
        Check(PrefabSystem::RevertAll(scene, instance, *prefab), "revert all physics properties");
        Check(RigidOf(scene, instance)._mass == 2 && ColliderOf(scene, instance)._friction == 0.3f, "reverted values");
        RigidOf(scene, instance) = CRigidBody{};
        RigidOf(scene, instance)._allow_sleeping = false;
        RigidOf(scene, instance)._continuous = true;
        ColliderOf(scene, instance) = CCollider{};
        for (const char *property: {"_mass", "_motion", "_gravity_scale", "_allow_sleeping", "_continuous"})
            Check(PrefabSystem::RecordPropertyOverride(scene, instance, CRigidBody::StaticTypeName(), property), "record Rigidbody property override");
        for (const char *property: {"_type", "_is_trigger", "_center", "_param", "_friction", "_restitution", "_layer", "_mask"})
            Check(PrefabSystem::RecordPropertyOverride(scene, instance, CCollider::StaticTypeName(), property), "record Collider property override");
        Check(PrefabSystem::RevertAll(scene, instance, *prefab), "revert every persisted physics property");
        Require(rigid_document.ApplyTo(expected_rigid));
        Require(collider_document.ApplyTo(expected_collider));
        SameConfig(RigidOf(scene, instance), expected_rigid);
        SameConfig(ColliderOf(scene, instance), expected_collider);
        scene.GetRegister().SetComponentEnabled<CCollider>(instance, false);
        Check(PrefabSystem::RecordPropertyOverride(scene, instance, CCollider::StaticTypeName(), "_enabled"), "enabled override");
        Check(PrefabSystem::Refresh(scene, instance, *prefab), "refresh enabled override");
        Check(!scene.GetRegister().IsComponentEnabled<CCollider>(instance), "enabled override preserved");
        Check(PrefabSystem::RevertProperty(scene, instance, *prefab, CCollider::StaticTypeName(), "_enabled"), "enabled revert");
        Check(scene.GetRegister().IsComponentEnabled<CCollider>(instance), "enabled restored");
        Check(PrefabSystem::UpdatePrefabDocument(scene, instance, *prefab), "apply via production UpdatePrefabDocument");
        Check(prefab->_root == local_guid && prefab->_entities[0]._guid == local_guid, "Apply preserves prefab local identity");
        AssetRecord prefab_record;
        prefab_record._guid = Guid(prefab->_header._guid);
        prefab_record._type = PrefabAssetDocument::StaticType();
        prefab_record._uri = "project://physics.alasset";
        prefab_record._name = prefab->_header._asset_name;
        PrefabAssetHandler implementation;
        IAssetHandler &handler = implementation;
        AssetSaveContext save;
        save._record = &prefab_record;
        save._snapshot = prefab;
        save._storage = &resources.Storage();
        save._database = &resources.Database();
        save._registry = &resources.GetAssetRegistry();
        save._system_path = AssetSystem::GetResSysPath(prefab_record._uri);
        Check(Test::WriteFixtureDocument(save._system_path, handler.Save(save)), "production Prefab Save");
        const auto registered_prefab = resources.Authoring().RegisterDocument(prefab_record._uri, PrefabAssetDocument::StaticType());
        Check(registered_prefab._success && registered_prefab._guid == prefab_record._guid,
              "register mounted persistent Prefab identity before Scene eager dependency preparation");
        const auto published_prefab = resources.Load<PrefabAssetDocument>(prefab_record._guid);
        Check(published_prefab.IsResolved(), "persistent Scene Prefab dependency loads through the unified pipeline");
        AssetLoadContext load;
        load._resource_mgr = &resources;
        load._record = &prefab_record;
        load._storage = &resources.Storage();
        load._system_path = save._system_path;
        auto loaded = Test::LoadFixtureCandidate(handler, load);
        Check(bool(loaded), "production Prefab Load");
        Scene other("Other", false);
        const auto other_entity = PrefabSystem::Instantiate(other, *std::dynamic_pointer_cast<PrefabAssetDocument>(loaded._object).get())._root;
        Check(other_entity != kInvalidEntity, "loaded prefab instantiate");
        SameConfig(RigidOf(scene, instance), RigidOf(other, other_entity));
        SameConfig(ColliderOf(scene, instance), ColliderOf(other, other_entity));
        NoRuntimeFields(Bytes(save._system_path));
        const auto scene_guid = scene.GetEntityGuid(instance);
        Check(scene_guid != local_guid, "Scene instance identity must differ from Prefab local identity");
        Check(Read<SceneTagComponentDocument>("{\"_name\":\"legacy\"}")._prefab_entity.IsEmpty(),
              "Legacy tag without Prefab identity must retain the empty default");
        Check(prefab->_entities[0]._entity._tag_component._prefab_entity.IsEmpty(), "Prefab definition must not capture source instance membership");
        AssetLoadResult scene_asset;
        scene_asset._document_guid = Guid::Generate();
        scene_asset._object = scene_ref;
        scene_asset._name = scene_ref->Name();
        SaveScene(resources, scene_asset, root / "prefab-instance.almap");
        auto loaded_scene_asset = LoadScene(resources, root / "prefab-instance.almap");
        Check(bool(loaded_scene_asset), "Load persisted Prefab instance Scene");
        auto &loaded_scene = *std::dynamic_pointer_cast<Scene>(loaded_scene_asset._object).get();
        const auto loaded_entity = loaded_scene.FindEntity(scene_guid);
        Check(loaded_entity != kInvalidEntity && loaded_scene.GetRegister().GetComponent<TagComponent>(loaded_entity)->_prefab_entity == local_guid,
              "Scene load lost independent Prefab local identity");
        Check(loaded_scene.PrefabInstances().size() == 1 && loaded_scene.PrefabInstances()[0]._root_entity == scene_guid,
              "Scene load lost Prefab instance root membership");
        RigidOf(loaded_scene, loaded_entity)._mass = 9;
        Check(PrefabSystem::RecordPropertyOverride(loaded_scene, loaded_entity, CRigidBody::StaticTypeName(), "_mass"),
              "Record override after actual Scene reload");
        Check(PrefabSystem::RevertProperty(loaded_scene, loaded_entity, *prefab, CRigidBody::StaticTypeName(), "_mass") &&
              RigidOf(loaded_scene, loaded_entity)._mass == 2, "Revert after actual Scene reload");
        RigidOf(loaded_scene, loaded_entity)._mass = 11;
        Check(PrefabSystem::RecordPropertyOverride(loaded_scene, loaded_entity, CRigidBody::StaticTypeName(), "_mass"), "Record persisted mass override");
        SaveScene(resources, loaded_scene_asset, root / "prefab-instance-override.almap");
        auto second_scene_asset = LoadScene(resources, root / "prefab-instance-override.almap");
        Check(bool(second_scene_asset), "Reload persisted Prefab override");
        auto &second_scene = *std::dynamic_pointer_cast<Scene>(second_scene_asset._object).get();
        const auto second_entity = second_scene.FindEntity(scene_guid);
        Check(second_entity != kInvalidEntity && RigidOf(second_scene, second_entity)._mass == 11 &&
              second_scene.PrefabInstances().size() == 1 && second_scene.PrefabInstances()[0]._overrides.size() == 1,
              "Second Scene reload lost instance configuration/override");
        Check(PrefabSystem::RevertAll(second_scene, second_entity, *prefab) && RigidOf(second_scene, second_entity)._mass == 2 &&
              second_scene.PrefabInstances()[0]._overrides.empty(), "RevertAll after second actual Scene reload");

        std::cout << "METRIC prefab_fields=all override_and_sibling_refresh=PASS apply_guid=preserved\n";
        std::cout << "METRIC prefab_scene_reload=2 local_identity=preserved post_reload_override_revert=PASS legacy_missing_identity=empty\n";
    }
    void PrefabComponentRestoration(AssetSystem &resources)
    {
        Guid first_material_guid = Guid::Generate();
        Guid second_material_guid = Guid::Generate();
        Guid skeleton_mesh_guid = Guid::Generate();
        const auto first_material = MakeRef<Render::Material>(nullptr, "First Prefab material");
        const auto second_material = MakeRef<Render::Material>(nullptr, "Second Prefab material");
        const auto mesh = MakeRef<Render::SkeletonMesh>("Prefab restoration mesh");
        auto register_fixture = [&](Guid &guid, const String &path, const Ref<Object> &object)
        {
            const auto registered = resources.Authoring().Create(path, object);
            Check(registered._success, "register in-memory Prefab asset");
            guid = registered._guid;
            return guid;
        };
        const Guid first_material_asset = register_fixture(first_material_guid, "project://prefab-test/first.alasset", first_material);
        const Guid second_material_asset = register_fixture(second_material_guid, "project://prefab-test/second.alasset", second_material);
        const Guid mesh_asset = register_fixture(skeleton_mesh_guid, "project://prefab-test/mesh.alasset", mesh);

        Scene scene("Prefab component restoration", false);
        PrefabAssetDocument prefab;
        prefab._header._guid = Guid::Generate().ToString();
        prefab._root = Guid::Generate();
        PrefabEntityDocument row;
        row._guid = prefab._root;
        row._name = "Restoration";
        row._entity._tag_component._name = row._name;
        row._entity._has_transform_component = true;
        row._entity._has_camera_component = true;
        row._entity._camera_component._auto_texture_mip_bias = false;
        row._entity._has_postprocess_volume_component = true;
        auto &postprocess_document = row._entity._postprocess_volume_component;
        postprocess_document._is_global = false;
        postprocess_document._priority = 7;
        postprocess_document._blend_weight = 0.4f;
        postprocess_document._blend_distance = 12.0f;
        postprocess_document._settings._tone_mapping._exposure = 0.65f;
        row._entity._disabled_components.emplace_back("PostprocessVolumeComponent");
        row._entity._has_skeleton_mesh_component = true;
        auto &skeleton_document = row._entity._skeleton_mesh_component;
        skeleton_document._mesh_guid = skeleton_mesh_guid.ToString();
        skeleton_document._material_guids = {
            first_material_guid.ToString(), "", second_material_guid.ToString()};
        row._entity._disabled_components.emplace_back("CSkeletonMesh");
        prefab._entities.emplace_back(std::move(row));

        const Entity instance = PrefabSystem::Instantiate(scene, prefab)._root;
        Check(instance != kInvalidEntity, "instantiate Prefab component restoration fixture");
        auto &registry = scene.GetRegister();
        const auto *camera = registry.GetComponent<CCamera>(instance);
        Check(camera != nullptr && !camera->_camera.IsAutoTextureMipBiasEnabled(),
              "Prefab Camera restores disabled automatic mip bias");
        const auto *postprocess = registry.GetComponent<PostprocessVolumeComponent>(instance);
        Check(postprocess != nullptr && !registry.IsComponentEnabled<PostprocessVolumeComponent>(instance) &&
                  !postprocess->_is_global && postprocess->_priority == 7 && postprocess->_blend_weight == 0.4f &&
                  postprocess->_blend_distance == 12.0f && postprocess->_settings._tone_mapping._exposure == 0.65f,
              "Prefab restores Postprocess Volume fields and disabled state");
        const auto *skeleton = registry.GetComponent<CSkeletonMesh>(instance);
        Check(skeleton != nullptr && !registry.IsComponentEnabled<CSkeletonMesh>(instance) &&
                  skeleton->_mesh_guid == skeleton_mesh_guid && skeleton->_p_mesh == mesh &&
                  skeleton->_transformed_aabbs.size() == mesh->SubmeshCount() + 1u && skeleton->_material_guids.size() == 3u &&
                  skeleton->_material_guids[0] == first_material_guid && skeleton->_material_guids[1].IsEmpty() &&
                  skeleton->_material_guids[2] == second_material_guid && skeleton->_p_mats.size() == 3u &&
                  skeleton->_p_mats[0] == first_material && skeleton->_p_mats[1] == nullptr &&
                  skeleton->_p_mats[2] == second_material,
              "Prefab restores Skeleton Mesh material slots including empty slot");

        registry.RemoveComponent<PostprocessVolumeComponent>(instance);
        registry.RemoveComponent<CSkeletonMesh>(instance);
        registry.RemoveComponent<CCamera>(instance);
        Check(PrefabSystem::Refresh(scene, instance, prefab), "Refresh restores missing Prefab components");
        camera = registry.GetComponent<CCamera>(instance);
        postprocess = registry.GetComponent<PostprocessVolumeComponent>(instance);
        skeleton = registry.GetComponent<CSkeletonMesh>(instance);
        Check(camera != nullptr && !camera->_camera.IsAutoTextureMipBiasEnabled() && postprocess != nullptr &&
                  !registry.IsComponentEnabled<PostprocessVolumeComponent>(instance) && postprocess->_priority == 7 &&
                  skeleton != nullptr && !registry.IsComponentEnabled<CSkeletonMesh>(instance) && skeleton->_p_mesh == mesh &&
                  skeleton->_p_mats.size() == 3u && skeleton->_p_mats[0] == first_material &&
                  skeleton->_p_mats[1] == nullptr && skeleton->_p_mats[2] == second_material,
              "Prefab Refresh restores component fields, enabled state, and material slot alignment");

        auto &refreshed_document = prefab._entities[0]._entity;
        refreshed_document._has_postprocess_volume_component = false;
        refreshed_document._has_skeleton_mesh_component = false;
        Check(PrefabSystem::Refresh(scene, instance, prefab), "Refresh removes components absent from Prefab document");
        Check(registry.GetComponent<PostprocessVolumeComponent>(instance) == nullptr &&
                  registry.GetComponent<CSkeletonMesh>(instance) == nullptr &&
                  registry.GetComponent<CCamera>(instance) != nullptr,
              "Prefab Refresh removes only components no longer present in document");
        for (const Guid &asset : {first_material_asset, second_material_asset, mesh_asset})
        {
            resources.Unregister(asset);
        }
    }
    void Clones(Physics3DRuntime &runtime)
    {
        Scene scene("Clone", false);
        const auto source = Configured(scene);
        RigidOf(scene, source)._velocity = Vector3f(3, 0, 0);
        RigidOf(scene, source)._angular_velocity = Vector3f(0, 2, 0);
        RigidOf(scene, source)._force = Vector3f(100);
        RigidOf(scene, source)._torque = Vector3f(50);
        const auto duplicate = EntitySerializer::CloneEntity(scene, source);
        Check(duplicate != kInvalidEntity && scene.GetEntityGuid(source) != scene.GetEntityGuid(duplicate), "duplicate has fresh GUID");
        SameConfig(RigidOf(scene, source), RigidOf(scene, duplicate));
        SameConfig(ColliderOf(scene, source), ColliderOf(scene, duplicate));
        Check(RigidOf(scene, duplicate)._velocity == Vector3f(0) && RigidOf(scene, duplicate)._angular_velocity == Vector3f(0) &&
                      RigidOf(scene, duplicate)._force == Vector3f(0) && RigidOf(scene, duplicate)._torque == Vector3f(0),
              "duplicate resets instantaneous physics state");
        TransformOf(scene, duplicate).SetLocalPosition(Vector3f(10, 4, 0));
        auto &physics = Start(scene, runtime);
        Tick(scene, 1);
        Scene copied(scene);
        auto &copy_physics = *copied.EnablePhysics3D(runtime);
        Check(copy_physics.GetBodyCount() == 0 && runtime.GetWorldCount() == 1, "scene clone carries no World or Body");
        copy_physics.Clear(copied.GetRegister());
        copied.SetPhysics3DSimulating(true);
        RigidOf(copied, source)._mass = 5;
        ColliderOf(copied, source)._friction = 0.8f;
        const auto original_position = TransformOf(scene, source).GetLocalPosition();
        Tick(copied, 60);
        Check(runtime.GetWorldCount() == 2 && physics.GetBodyCount() == 2 && copy_physics.GetBodyCount() == 2, "world/body independence");
        Check(TransformOf(scene, source).GetLocalPosition() == original_position && RigidOf(scene, source)._mass == 2 &&
                      ColliderOf(scene, source)._friction == 0.3f,
              "copy changes/steps cannot mutate original");
        Check(copied.GetEntityGuid(source) == scene.GetEntityGuid(source), "runtime scene clone retains entity GUIDs");
        copied.RemoveObject(source);
        Tick(copied, 1);
        Tick(scene, 1);
        Check(physics.HasBody(source) && !copy_physics.HasBody(source), "copy body removal independent");
        std::cout << "METRIC clone_worlds=2 original_bodies=" << physics.GetBodyCount() << " copied_bodies=" << copy_physics.GetBodyCount() << '\n';
    }
    void CharacterTerrainOwnershipDocuments()
    {
        SceneEntityDocument document;
        document._has_transform_component = true;
        document._has_character_controller_3d_component = true;
        document._has_terrain_component = true;
        document._terrain_component._enable_collision = true;
        Check(!ValidateScenePhysics3DDocument(document), "enabled Character and Terrain collision reject conflicting document ownership");
        document._disabled_components = {"CCharacterController3D"};
        Check(ValidateScenePhysics3DDocument(document), "disabled Character permits Terrain collision document");
        document._disabled_components = {"TerrainComponent"};
        Check(ValidateScenePhysics3DDocument(document), "disabled Terrain component permits Character document");
        document._disabled_components.clear();
        document._terrain_component._enable_collision = false;
        Check(ValidateScenePhysics3DDocument(document), "render-only Terrain permits Character document");
        document._terrain_component._enable_collision = true;
        Check(!ValidateScenePhysics3DDocument(Read<SceneEntityDocument>(Json(document))),
              "serialized Character and Terrain ownership conflict remains rejected after roundtrip");
    }
    void InvalidDocuments(AssetSystem &resources, Physics3DRuntime &runtime, const Path &root)
    {
        Scene source("Invalid", false);
        Configured(source);
        auto valid = Document(source);
        for (u32 index = 0; index < 12; ++index)
        {
            auto bad = Read<SceneAssetDocument>(Json(valid));
            auto &rigid = bad._entities[0]._rigidbody_component;
            auto &collider = bad._entities[0]._collider_component;
            switch (index)
            {
                case 0:
                    collider._param.z = 0;
                    break;
                case 1:
                    collider._type = "unknown";
                    break;
                case 2:
                    rigid._motion = "unknown";
                    break;
                case 3:
                    rigid._mass = 0;
                    break;
                case 4:
                    rigid._physics_schema_version = 2;
                    break;
                case 5:
                    collider._physics_schema_version = 2;
                    break;
                case 6:
                    collider._type = "kCapsule";
                    collider._param.z = 3;
                    break;
                case 7:
                    collider._type = "kCapsule";
                    collider._param.z = 0.5f;
                    break;
                case 8:
                    collider._layer = 32;
                    break;
                case 9:
                    collider._friction = -1;
                    break;
                case 10:
                    collider._restitution = 2;
                    break;
                case 11:
                    rigid._gravity_scale = 101;
                    break;
            }
            const auto path = root / ("invalid-" + std::to_string(index) + ".almap");
            Write(path, bad);
            const auto golden = Bytes(path);
            Check(!LoadScene(resources, path), "invalid scene must fail before creating entities: " + std::to_string(index));
            Check(Bytes(path) == golden && runtime.GetWorldCount() == 0, "invalid input/source unchanged; no partial world");
            PrefabAssetDocument prefab;
            prefab._root = Guid::Generate();
            PrefabEntityDocument row;
            row._guid = prefab._root;
            row._entity = bad._entities[0];
            prefab._entities.push_back(row);
            const auto entity_count = source.EntityNum();
            Check(PrefabSystem::Instantiate(source, prefab)._root == kInvalidEntity && source.EntityNum() == entity_count, "Prefab rejection is atomic");
        }
        const char *fields[] = {"_gravity_scale", "_mask", "_physics_schema_version", "_is_trigger", "_layer"};
        const char *values[] = {"\"bad\"", "-1", "4294967296", "\"true\"", "3.5"};
        for (u32 index = 0; index < 5; ++index)
        {
            auto text = Json(valid);
            const auto field = text.find(String("\"") + fields[index] + "\":");
            Check(field != String::npos, "malformed fixture field exists");
            const auto start = text.find(':', field) + 1;
            const auto end = text.find_first_of(",\n}", start);
            text.replace(start, end - start, String(" ") + values[index]);
            const auto path = root / ("malformed-" + std::to_string(index) + ".almap");
            {
                std::ofstream file(path, std::ios::binary);
                file << text;
                Check(file.good(), "write malformed fixture");
            }
            Check(!LoadScene(resources, path) && Bytes(path) == text, "wrong field types/overflow must not become default configuration");
        }
        auto nonfinite = valid._entities[0]._collider_component;
        nonfinite._param.x = std::numeric_limits<float>::quiet_NaN();
        CCollider sentinel;
        sentinel._friction = 0.7f;
        Check(!nonfinite.ApplyTo(sentinel) && sentinel._friction == 0.7f, "bad conversion must not partially modify target");
        std::cout << "METRIC rejected_scene_and_prefab_fixtures=12 malformed_scalar_fixtures=5 nonfinite_atomic=PASS\n";
    }
}// namespace

int main(int argc, char **argv)
{
    using namespace Ailu;
    _set_error_mode(_OUT_TO_STDERR);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    std::cout << std::unitbuf << std::setprecision(9);
    const Path root = std::filesystem::current_path();
    if (root.wstring().find(L"F:\\AiluEngine\\TestArtifacts\\") != 0)
    {
        std::cerr << "Run from a unique F:/AiluEngine/TestArtifacts task subdirectory\n";
        return 2;
    }
    Allocator::Init();
    LogMgr::Init();
    ProjectManager::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(4u, "AssetSmokeBackground");
    int result = 0;
    const String selected = argc > 1 ? argv[1] : "all";
    try
    {
        Check(ProjectManager::Get().CreateProject(root.wstring(), "PhysicsProject"), "create isolated project");
        auto &project = ProjectManager::Get().CurrentProject();
        std::filesystem::create_directories(root / "Engine");
        std::filesystem::create_directories(root / "Editor");
        AssetSystemInitConfig resource_config;
        resource_config._engine_root = root / "Engine";
        resource_config._editor_root = root / "Editor";
        resource_config._project_root = project.RootDirectory();
        resource_config._project_asset_root = project.AssetDirectory();
        resource_config._project_library_root = project.LibraryDirectory();
        resource_config._project_database_path = resource_config._project_library_root / "AssetDatabase.json";
        resource_config._cache_root = resource_config._project_library_root;
        resource_config._mount_project = true;
        resource_config._cpu_only = true;
        resource_config._validate_builtin_roots = false;
        AssetSystem resources;
        Check(resources.Initialize(resource_config) == 0, "isolated CPU ResourceMgr Initialize");
        Physics3DRuntime runtime;
        Require(runtime.Initialize());
        auto run = [&](const char *name, const std::function<void()> &test)
        {
            if (selected != "all" && selected != name) return;
            test();
            Check(runtime.GetWorldCount() == 0 && Physics3DRuntime::GetSdkErrorCount() == 0, "group world leak or SDK error");
            ++s_passed;
            std::cout << "PASS group=" << name << '\n';
        };
        run("documents", Documents);
        run("character_terrain", CharacterTerrainOwnershipDocuments);
        run("scene", [&] { SceneRoundTrip(resources, runtime, root); });
        run("legacy", [&] { LegacyAndTriggers(resources, runtime, root); });
        run("prefab", [&] { Prefabs(resources, root); });
        run("prefab_components", [&] { PrefabComponentRestoration(resources); });
        run("clone", [&] { Clones(runtime); });
        run("invalid", [&] { InvalidDocuments(resources, runtime, root); });
        Check(s_passed != 0, "unknown test selection");
        Require(runtime.Shutdown());
        Check(Physics3DRuntime::GetLiveSdkAllocationCount() == 0, "SDK allocations retained");
        resources.BeginShutdown();
        resources.Drain();
        resources.ReleaseRuntimeResources();
        std::cout << "ZERO worlds=0 allocations=0 sdk_errors=0\nPASS selected=" << selected << " groups=" << s_passed << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL " << error.what() << '\n';
        result = 1;
    }
    ProjectManager::Shutdown();
    Core::ThreadPool::Shutdown();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
