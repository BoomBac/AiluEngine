#pragma once
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"

#include "Assets/Documents/SceneDocuments.h"
#include "Objects/JsonArchive.h"
#include "Physics/3D/Physics3D.h"
#include "Scene/EntitySerializer.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <stdexcept>

namespace Ailu::Tests::Physics3DDelivery
{
    using ECS::SystemTypeId;
    constexpr float kStep = 1.0f / 60.0f;
    constexpr u32 kSteps = 600;
    constexpr u32 kBodyCount = 19;
    constexpr const char *kSceneGuid = "6f81b4c3-9c89-4155-b360-000000000005";
    constexpr const char *kCubeGuid = "6f81b4c3-9c89-4155-b360-000000000011";
    constexpr const char *kSphereGuid = "6f81b4c3-9c89-4155-b360-000000000012";
    constexpr const char *kCapsuleGuid = "6f81b4c3-9c89-4155-b360-000000000013";
    constexpr const char *kMaterialGuid = "6f81b4c3-9c89-4155-b360-000000000014";

    inline void Check(bool condition, const String &message)
    {
        if (!condition) throw std::runtime_error(message);
    }
    inline void Require(const Physics3DResult &result) { Check(bool(result), result._message); }
    inline ECS::TransformComponent &TransformOf(SceneManagement::Scene &scene, ECS::Entity entity)
    {
        auto *transform = scene.GetRegister().GetComponent<ECS::TransformComponent>(entity);
        Check(transform != nullptr, "Delivery fixture Transform missing");
        return *transform;
    }
    inline ECS::Entity Find(SceneManagement::Scene &scene, const String &name)
    {
        for (auto entity : scene.GetRegister().EntityView<ECS::TagComponent>())
            if (scene.GetRegister().GetComponent<ECS::TagComponent>(entity)->_name == name) return entity;
        throw std::runtime_error("Delivery fixture entity missing: " + name);
    }
    inline SceneAssetDocument CreateDocument()
    {
        using namespace ECS;
        SceneManagement::Scene scene("JoltDelivery", false);
        auto &reg = scene.GetRegister();
        scene.AddObject("UI_Edit_A", Guid::Generate());
        scene.AddObject("UI_Edit_B", Guid::Generate());
        auto add = [&](const String &name, const Vector3f &position, const Vector3f &half_extents, bool moving = false)
        {
            const auto entity = scene.AddObject(name, Guid::Generate());
            TransformOf(scene, entity).SetLocalPosition(position);
            reg.AddComponent<CCollider>(entity)._param = half_extents;
            if (moving) reg.AddComponent<CRigidBody>(entity);
            return entity;
        };
        add("Ground", {0, -0.5f, 0}, {5, 0.5f, 5});
        for (u32 index = 0; index < 5; ++index) add("Stack" + std::to_string(index), {0, 0.5f + float(index) * 1.02f, 0}, Vector3f(0.5f), true);
        const auto sphere = add("Sphere", {-3, 2, 0}, Vector3f(0.5f), true);
        reg.GetComponent<CCollider>(sphere)->_type = EColliderType::kSphere;
        const auto capsule = add("Capsule", {3, 2, 0}, {0.3f, 0.8f, 1}, true);
        reg.GetComponent<CCollider>(capsule)->_type = EColliderType::kCapsule;
        add("PlatformGround", {12, -0.5f, 0}, {4, 0.5f, 3});
        const auto platform = add("Platform", {12, 0.25f, 0}, {2, 0.25f, 2}, true);
        reg.GetComponent<CRigidBody>(platform)->_motion = EPhysics3DMotion::kKinematic;
        add("Rider", {12, 1, 0}, Vector3f(0.5f), true);
        const auto sensor = add("Sensor", {20, 1, 0}, {0.5f, 1, 1});
        auto &sensor_collider = *reg.GetComponent<CCollider>(sensor);
        sensor_collider._is_trigger = true;
        sensor_collider._layer = 3;
        sensor_collider._mask = 1u << 3;
        const auto runner = add("SensorRunner", {18, 1, 0}, Vector3f(0.25f), true);
        reg.GetComponent<CRigidBody>(runner)->_gravity_scale = 0;
        reg.GetComponent<CCollider>(runner)->_layer = 3;
        reg.GetComponent<CCollider>(runner)->_mask = 1u << 3;
        const auto filter_floor = add("FilterGround", {30, -0.5f, 0}, {2, 0.5f, 2});
        const auto filter_solid = add("FilterSolid", {29, 3, 0}, Vector3f(0.5f), true);
        const auto filter_ignored = add("FilterIgnored", {31, 3, 0}, Vector3f(0.5f), true);
        for (auto entity : {filter_floor, filter_solid})
        {
            reg.GetComponent<CCollider>(entity)->_layer = 1;
            reg.GetComponent<CCollider>(entity)->_mask = 1u << 1;
        }
        reg.GetComponent<CCollider>(filter_ignored)->_layer = 2;
        reg.GetComponent<CCollider>(filter_ignored)->_mask = 1u << 2;
        add("CcdWall", {40, 1, 0}, {0.01f, 1, 1});
        const auto ccd = add("CcdSphere", {39, 1, 0}, Vector3f(0.1f), true);
        reg.GetComponent<CCollider>(ccd)->_type = EColliderType::kSphere;
        reg.GetComponent<CRigidBody>(ccd)->_gravity_scale = 0;
        reg.GetComponent<CRigidBody>(ccd)->_continuous = true;
        add("QueryTarget", {50, 1, 0}, Vector3f(0.5f));
        const auto camera = scene.AddObject("DeliveryCamera", Guid::Generate());
        reg.GetComponent<TagComponent>(camera)->_tag = "MainCamera";
        TransformOf(scene, camera).SetLocalPosition({20, 15, -40});
        reg.AddComponent<CCamera>(camera);

        SceneAssetDocument document;
        document._header._guid = kSceneGuid;
        document._header._asset_type = "Ailu::SceneManagement::Scene";
        document._header._asset_name = "JoltDelivery";
        document._scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
        for (auto entity : reg.EntityView<TagComponent>())
            if (!scene.IsSceneRoot(entity)) document._entities.push_back(SceneManagement::EntitySerializer::BuildEntityDocument(scene, entity));
        for (auto &entity : document._entities)
            if (entity._has_camera_component)
            {
                entity._camera_component._type = "kPerspective";
                entity._camera_component._aspect = 16.0f / 9.0f;
                entity._camera_component._local_forward = Math::Normalize(Vector3f(0, -0.3f, 1));
            }
        Vector<SceneEntityDocument> visuals;
        for (const auto &entity : document._entities)
        {
            if (!entity._has_collider_component || entity._collider_component._is_trigger) continue;
            SceneEntityDocument visual;
            visual._entity_guid = Guid::Generate();
            visual._tag_component._name = entity._tag_component._name + "_Visual";
            visual._has_transform_component = visual._has_hierarchy_component = visual._has_static_mesh_component = true;
            visual._hierarchy_component._parent_guid = entity._entity_guid;
            visual._static_mesh_component._material_guids = {kMaterialGuid};
            const auto &collider = entity._collider_component;
            if (collider._type == "kSphere")
            {
                visual._static_mesh_component._mesh_guid = kSphereGuid;
                visual._transform_component._scale = Vector3f(collider._param.x * 2);
            }
            else if (collider._type == "kCapsule") visual._static_mesh_component._mesh_guid = kCapsuleGuid;
            else
            {
                visual._static_mesh_component._mesh_guid = kCubeGuid;
                visual._transform_component._scale = collider._param * 2;
            }
            visuals.push_back(std::move(visual));
        }
        document._entities.insert(document._entities.end(), visuals.begin(), visuals.end());
        SceneEntityDocument light;
        light._entity_guid = Guid::Generate();
        light._tag_component._name = "DeliveryLight";
        light._has_transform_component = light._has_light_component = true;
        light._light_component._type = "kDirectional";
        light._light_component._light_schema_version = 1;
        light._light_component._light._light_color = Vector4f(1);
        light._light_component._light._intensity = 3;
        light._light_component._light._intensity_unit = "kUnitlessLegacy";
        document._entities.push_back(std::move(light));
        return document;
    }

    class PrePhysics final : public ECS::System
    {
        DECLARE_SYSTEM(PrePhysics)
    public:
        std::function<void()> _callback;
        void Update(ECS::Register &, float) override { if (_callback) _callback(); }
        ECS::ESystemPhase GetPhase() const override { return ECS::ESystemPhase::kPrePhysics; }
        Ref<ECS::System> Clone() override { return MakeRef<PrePhysics>(); }
    };
    class PostPhysics final : public ECS::System
    {
        DECLARE_SYSTEM(PostPhysics)
    public:
        std::function<void()> _callback;
        void Update(ECS::Register &, float) override { if (_callback) _callback(); }
        ECS::ESystemPhase GetPhase() const override { return ECS::ESystemPhase::kPostPhysics; }
        Ref<ECS::System> Clone() override { return MakeRef<PostPhysics>(); }
    };

    // Both the CPU runner and real Player attach these probes to the asset-loaded production Scene.
    // The Player keeps Application's fixed-step scheduler; no alternate World or accumulator is used here.
    class Runner
    {
    public:
        Runner(SceneManagement::Scene &scene, const std::filesystem::path &output) : _scene(scene), _output(output)
        {
            std::filesystem::create_directories(output);
            Check(!std::filesystem::exists(output / "physics-steps.csv"), "Refuse to overwrite a prior delivery trace");
            _trace.open(output / "physics-steps.csv");
            Check(_trace.good(), "Cannot create fixed-step trace");
            _trace << std::setprecision(9) << "step,stack0,stack1,stack2,stack3,stack4,sphere_y,capsule_y,platform_x,rider_x,ccd_x\n";
            for (u32 index = 0; index < 5; ++index)
            {
                _stack[index] = Find(scene, "Stack" + std::to_string(index));
                _minimum[index] = std::numeric_limits<float>::max();
                _maximum[index] = std::numeric_limits<float>::lowest();
            }
            auto &reg = scene.GetRegister();
            _pre = reg.RegisterSystem<PrePhysics>({});
            _post = reg.RegisterSystem<PostPhysics>({});
            _pre->_callback = [this] { Before(); };
            _post->_callback = [this] { After(); };
            Require(Physics3D::Subscribe(_scene, Find(scene, "Sensor"), [this](const Physics3DEntityContact &event)
            {
                Check(event._is_trigger, "Sensor dispatched a solid event");
                ++_contacts[static_cast<u32>(event._type)];
            }, _subscription));
        }
        ~Runner()
        {
            _pre->_callback = {};
            _post->_callback = {};
            Physics3D::Unsubscribe(_scene, _subscription);
        }
        bool Done() const { return _steps == kSteps; }
        u32 Steps() const { return _steps; }
        std::function<void()> _on_complete;
        void Validate()
        {
            Check(Done(), "Delivery fixture did not complete exactly 600 fixed steps");
            auto *physics = _scene.GetRegister().GetSystem<ECS::Physics3DSystem>();
            Check(physics && physics->GetBodyCount() == kBodyCount, "Delivery fixture body count changed");
            std::ofstream summary(_output / "physics-summary.csv");
            Check(summary.good(), "Cannot create physics summary");
            summary << std::setprecision(9) << "name,y,tail_peak_to_peak,final_speed\n";
            for (u32 index = 0; index < 5; ++index)
            {
                const float height = Position(_stack[index]).y;
                const auto velocity = _scene.GetRegister().GetComponent<ECS::CRigidBody>(_stack[index])->_velocity;
                const float speed = std::sqrt(velocity.x * velocity.x + velocity.y * velocity.y + velocity.z * velocity.z);
                summary << "Stack" << index << ',' << height << ',' << _maximum[index] - _minimum[index] << ',' << speed << '\n';
                Check(height >= 0.47f + float(index) * 0.94f && height <= 0.53f + float(index) * 1.03f, "Stack lost height/order");
                Check(_maximum[index] - _minimum[index] < 0.03f, "Stack tail peak-to-peak >= 0.03 m");
                Check(speed < 0.05f, "Stack final speed >= 0.05 m/s");
            }
            Check(Position(Find(_scene, "Sphere")).y >= 0.47f, "Sphere fell through ground");
            Check(Position(Find(_scene, "Capsule")).y >= 0.65f, "Capsule fell through ground");
            Check(Position(Find(_scene, "Rider")).y >= 0.95f, "Kinematic platform lost rider");
            Check(_contacts[0] == 1 && _contacts[1] > 0 && _contacts[2] == 1, "Sensor Begin/Stay/End mismatch");
            Check(Position(Find(_scene, "FilterSolid")).y >= 0.47f, "Matching filter did not collide");
            Check(Position(Find(_scene, "FilterIgnored")).y < -1, "Excluded filter unexpectedly collided");
            Check(Position(Find(_scene, "CcdSphere")).x <= 39.91f, "CCD sphere crossed thin wall");
            Physics3DQueryHit hit;
            Require(Physics3D::Raycast(_scene, {50, 5, 0}, {0, -1, 0}, 10, {}, hit));
            Check(hit._hit && hit._entity == Find(_scene, "QueryTarget") && std::abs(hit._distance - 3.5f) < 0.001f, "Raycast mismatch");
            const float ray_distance = hit._distance;
            Require(Physics3D::SphereCast(_scene, {50, 5, 0}, 0.25f, {0, -1, 0}, 10, {}, hit));
            Check(hit._hit && hit._entity == Find(_scene, "QueryTarget") && std::abs(hit._distance - 3.25f) < 0.001f, "SphereCast mismatch");
            summary << "sensor_begin," << _contacts[0] << ",0,0\nsensor_stay," << _contacts[1] << ",0,0\nsensor_end," << _contacts[2]
                    << ",0,0\nray_distance," << ray_distance << ",0,0\nsphere_cast_distance," << hit._distance << ",0,0\nbody_count," << kBodyCount << ",0,0\n";
            Check(Physics3DRuntime::GetSdkErrorCount() == 0, "SDK error during delivery fixture");
            _trace.flush();
            Check(_trace.good() && summary.good(), "Physics evidence write failed");
        }
    private:
        Vector3f Position(ECS::Entity entity) { return TransformOf(_scene, entity).GetLocalPosition(); }
        void Before()
        {
            if (Done()) return;
            if (_steps == 0)
            {
                Require(Physics3D::SetVelocity(_scene, Find(_scene, "SensorRunner"), {2, 0, 0}));
                Require(Physics3D::SetVelocity(_scene, Find(_scene, "CcdSphere"), {100, 0, 0}));
            }
            Physics3DPose target;
            target._position = {12 + std::sin(float(_steps + 1) * kStep) * 0.75f, 0.25f, 0};
            Require(Physics3D::SetKinematicTarget(_scene, Find(_scene, "Platform"), target));
        }
        void After()
        {
            if (Done()) return;
            const auto *physics = _scene.GetRegister().GetSystem<ECS::Physics3DSystem>();
            Check(physics && physics->GetStepCount() == _steps + 1, "Fixed-step counter skipped or simulation failed");
            Check(physics->GetBodyCount() == kBodyCount, "Body count changed during delivery simulation");
            for (auto entity : _scene.GetRegister().EntityView<ECS::CCollider>())
            {
                const auto position = Position(entity);
                Check(std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z), "Nonfinite body position");
            }
            ++_steps;
            _trace << _steps;
            for (u32 index = 0; index < 5; ++index)
            {
                const auto position = Position(_stack[index]);
                Check(std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z), "Nonfinite stack position");
                Check(position.y >= 0.47f, "Stack body crossed ground");
                if (_steps > kSteps - 120)
                {
                    _minimum[index] = std::min(_minimum[index], position.y);
                    _maximum[index] = std::max(_maximum[index], position.y);
                }
                _trace << ',' << position.y;
            }
            _trace << ',' << Position(Find(_scene, "Sphere")).y << ',' << Position(Find(_scene, "Capsule")).y
                   << ',' << Position(Find(_scene, "Platform")).x << ',' << Position(Find(_scene, "Rider")).x
                   << ',' << Position(Find(_scene, "CcdSphere")).x << '\n';
            if (Done() && _on_complete) _on_complete();
        }
        SceneManagement::Scene &_scene;
        std::filesystem::path _output;
        std::ofstream _trace;
        PrePhysics *_pre = nullptr;
        PostPhysics *_post = nullptr;
        std::array<ECS::Entity, 5> _stack{};
        std::array<float, 5> _minimum{}, _maximum{};
        std::array<u32, 3> _contacts{};
        u64 _subscription = 0;
        u32 _steps = 0;
    };
}
