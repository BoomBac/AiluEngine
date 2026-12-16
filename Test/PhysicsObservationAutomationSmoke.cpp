#include "Automation/AutomationPhysicsService.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Guid.h"
#include "Automation/AutomationReadModel.h"
#include "Common/Undo.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Physics/2D/Physics2DSystem.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::ECS;
using namespace Ailu::Editor;
using namespace Ailu::SceneManagement;
namespace fs = std::filesystem;
namespace Ailu::Editor
{
    CommandManager *g_pCommandMgr = nullptr;
}
namespace
{
    u32 s_checks = 0;
    constexpr float kStep = 1.0f / 60.0f;
    void Check(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
        {
            throw std::runtime_error(message);
        }
    }
    void Require(const Physics3DResult &result, const char *message) { Check(bool(result), message); }
    Entity Box(Scene &scene, const Vector3f &position, bool dynamic)
    {
        const auto entity = scene.AddObject("ObservedBody", Guid::Generate(), false);
        scene.GetRegister().GetComponent<TransformComponent>(entity)->SetLocalPosition(position);
        scene.GetRegister().AddComponent<CCollider>(entity);
        if (dynamic)
        {
            auto &rigid = scene.GetRegister().AddComponent<CRigidBody>(entity);
            rigid._mass = 2;
            rigid._gravity_scale = 0;
        }
        return entity;
    }
    AutomationObject Selection(Scene &scene, Entity entity)
    {
        return {{"entity_guids", AutomationValue(AutomationArray{AutomationValue(scene.GetEntityGuid(entity).ToString())})}};
    }
    AutomationObject Read(Scene &scene, Entity entity)
    {
        const auto result = AutomationPhysicsService::Snapshot(&scene, Selection(scene, entity));
        Check(result._success, "domain snapshot failed");
        const auto &bodies = result._data.AsObject().at("bodies").AsArray();
        Check(bodies.size() == 1, "explicit selector should yield one body");
        return bodies.front().AsObject();
    }
    AutomationObject Ray(u32 dimension, u64 epoch)
    {
        return {{"dimension", AutomationValue(dimension)},
                {"kind", AutomationValue("raycast")},
                {"world_epoch", AutomationValue(std::to_string(epoch))},
                {"origin", dimension == 3 ? ToAutomationValue(Vector3f(0, 0, 4)) : ToAutomationValue(Vector2f(0, 4))},
                {"direction", dimension == 3 ? ToAutomationValue(Vector3f(0, 0, -1)) : ToAutomationValue(Vector2f(0, -1))},
                {"max_distance", AutomationValue(10.0f)}};
    }
    void NumericWorld(Physics3DRuntime &runtime)
    {
        Physics3DWorld world;
        Physics3DWorldDesc settings;
        settings._gravity = Vector3f(0);
        Require(world.Initialize(runtime, settings), "zero-gravity World initialize");
        Physics3DBodyDesc description;
        description._motion = EPhysics3DMotion::kDynamic;
        description._mass = 2;
        description._linear_damping = description._angular_damping = 0;
        Physics3DBodyHandle body;
        Require(world.CreateBody(description, body), "numeric body create");
        for (u32 step = 0; step < 60; ++step)
        {
            Require(world.AddForce(body, Vector3f(4, 0, 0), Vector3f(0)), "4N force enqueue");
            Require(world.Step(kStep), "numeric fixed step");
        }
        Vector3f velocity, angular;
        Physics3DPose pose;
        Require(world.ReadVelocity(body, velocity, angular), "numeric velocity read");
        Require(world.ReadPose(body, pose), "numeric pose read");
        Check(std::abs(velocity.x - 2.0f) < 2e-5f, "60 forces of4N on2kg must yield2m/s");
        Check(std::abs(pose._position.x - 61.0f / 60.0f) < 2e-5f, "independent semi-implicit displacement oracle");
        Require(world.Step(kStep), "force consumption step");
        Require(world.ReadVelocity(body, velocity, angular), "post-consumption velocity");
        Check(std::abs(velocity.x - 2.0f) < 2e-5f, "force must not repeat without another command");
        std::cout << "NUMERIC force_N=4 mass_kg=2 dt=1/60 force_calls=60 steps=61 vx=" << velocity.x << '\n';
    }
    void Observe3D(Physics3DRuntime &runtime)
    {
        Scene scene("Observation3D", false);
        scene.SetAssetGuid(Guid::Generate());
        auto *physics = scene.EnablePhysics3D(runtime);
        auto &registry = scene.GetRegister();
        const auto entity = Box(scene, Vector3f(0), true);
        const auto guid = scene.GetEntityGuid(entity);
        const auto before = scene.EditRevision();
        const auto worlds = runtime.GetWorldCount();
        auto body = Read(scene, entity);
        Check(!body.at("body_created").AsBool() && body.at("applied").IsNull(), "unsynchronized body cannot fabricate applied state");
        Check(runtime.GetWorldCount() == worlds && scene.EditRevision() == before, "read cannot synchronize or dirty Scene");
        auto null_snapshot = AutomationPhysicsService::Snapshot(nullptr, {});
        Check(null_snapshot._success && !null_snapshot._data.AsObject().at("available").AsBool(), "null trusted Scene must not fallback");
        const auto empty = AutomationPhysicsService::Snapshot(&scene, {{"entity_guids", AutomationValue(AutomationArray{})}});
        Check(empty._success && empty._data.AsObject().at("bodies").AsArray().empty(), "empty whitelist selects none");
        Check(!AutomationPhysicsService::Snapshot(&scene, {{"max_items", AutomationValue(u64(-1))}})._success, "u64-max limit rejected");
        physics->Synchronize(registry);
        body = Read(scene, entity);
        Check(body.at("body_created").AsBool() && body.at("applied").IsObject(), "synchronized state must be available");
        const auto epoch = physics->GetWorldEpoch();
        Check(epoch != 0, "world epoch must be real");
        const auto revision = scene.EditRevision();
        const auto step = physics->GetStepCount();
        auto query = Ray(3, epoch);
        auto hit = AutomationPhysicsService::Query(&scene, query);
        Check(hit._success && hit._data.AsObject().at("hits").AsArray().size() == 1, "3D ray must hit real body");
        const auto &normal = hit._data.AsObject().at("hits").AsArray().front().AsObject().at("normal").AsArray();
        Check(normal.size() == 3 && normal[2].AsFloat() > 0.9, "3D normal must preserve Z");
        query["kind"] = AutomationValue("spherecast");
        query["radius"] = AutomationValue(0.1f);
        Check(AutomationPhysicsService::Query(&scene, query)._success, "sphere cast failed");
        query["origin"] = ToAutomationValue(Vector3f(0));
        hit = AutomationPhysicsService::Query(&scene, query);
        Check(hit._success && hit._data.AsObject().at("hits").AsArray().front().AsObject().at("initial_overlap").AsBool(), "3D initial overlap contract lost");
        query = {{"dimension", AutomationValue(3u)},
                 {"kind", AutomationValue("overlap_box")},
                 {"world_epoch", AutomationValue(std::to_string(epoch))},
                 {"origin", ToAutomationValue(Vector3f(0))},
                 {"half_extents", ToAutomationValue(Vector3f(1))}};
        hit = AutomationPhysicsService::Query(&scene, query);
        Check(hit._success && hit._data.AsObject().at("hits").AsArray().size() == 1, "overlap must return entity identity");
        Check(scene.EditRevision() == revision && physics->GetStepCount() == step, "runtime queries must not advance or dirty Scene");
        query = Ray(3, epoch);
        query["radius"] = AutomationValue("invalid cross-kind field");
        Check(!AutomationPhysicsService::Query(&scene, query)._success, "ray cannot silently ignore cast-only fields");
        query.erase("radius");
        query["direction"] = ToAutomationValue(Vector3f(0));
        Check(!AutomationPhysicsService::Query(&scene, query)._success, "zero direction rejected");
        query["direction"] = ToAutomationValue(Vector3f(std::numeric_limits<float>::infinity(), 0, 0));
        Check(!AutomationPhysicsService::Query(&scene, query)._success, "nonfinite query rejected");
        query = Ray(3, epoch);
        query["layer_mask"] = AutomationValue(0u);
        hit = AutomationPhysicsService::Query(&scene, query);
        Check(hit._success && hit._data.AsObject().at("hits").AsArray().empty(), "wrong layer mask must give real empty hits");
        AutomationObject assertion{{"kind", AutomationValue("query_hit")}, {"expected", AutomationValue(true)}, {"query", AutomationValue(query)}};
        auto checked = AutomationPhysicsService::Assert(&scene, assertion);
        Check(checked._success && !checked._data.AsObject().at("passed").AsBool(), "bad layer assertion must fail");
        query["layer_mask"] = AutomationValue(~0u);
        assertion["query"] = AutomationValue(query);
        checked = AutomationPhysicsService::Assert(&scene, assertion);
        Check(checked._success && checked._data.AsObject().at("passed").AsBool(), "repair same layer query must pass");
        physics->SetSimulating(true);
        for (u32 index = 0; index < 60; ++index)
        {
            Require(physics->AddForce(registry, entity, Vector3f(4, 0, 0)), "Scene queued force");
            physics->Update(registry, kStep);
        }
        Physics3DBodySnapshot state;
        Require(physics->ReadBodySnapshot(registry, entity, state), "native snapshot must read actual state");
        double expected_velocity = 0, expected_position = 0;
        for (u32 index = 0; index < 60; ++index)
        {
            expected_velocity = (expected_velocity + 2.0 / 60) * (1 - 0.05 / 60);
            expected_position += expected_velocity / 60;
        }
        Check(std::abs(state._linear_velocity.x - expected_velocity) < 2e-5, "Scene default damping independent recurrence");
        Check(std::abs(state._description._pose._position.x - expected_position) < 2e-5 && physics->GetStepCount() == 60,
              "Scene fixed-step count and position oracle");
        registry.SetComponentEnabled<CCollider>(entity, false);
        const auto disabled = Read(scene, entity);
        Check(disabled.at("applied").IsNull() && disabled.at("availability").AsString() == "disabled", "disabled target must not expose default state");
        registry.SetComponentEnabled<CCollider>(entity, true);
        scene.RemoveObject(entity);
        Check(!physics->ReadBodySnapshot(registry, entity, state), "pending-delete identity cannot be observed as a live body");
        scene.PrepareForRender();
        const auto replacement = Box(scene, Vector3f(0), true);
        Check(replacement != entity && scene.FindEntity(guid) == kInvalidEntity, "reuse must preserve full generation identity");
        physics->Synchronize(registry);
        Check(!physics->ReadBodySnapshot(registry, entity, state), "stale full Entity must never alias replacement");
        physics->Clear(registry);
        Check(physics->GetWorldEpoch() == 0, "clear invalidates world epoch");
        physics->Synchronize(registry);
        Check(physics->GetWorldEpoch() != epoch, "recreated world requires new epoch");
        Check(!AutomationPhysicsService::Query(&scene, Ray(3, epoch))._success, "stale epoch query must fail");
        const auto second = Box(scene, Vector3f(0, 0, 3), false);
        const auto bounded = AutomationPhysicsService::Snapshot(&scene, {{"max_items", AutomationValue(1u)}});
        Check(bounded._success && bounded._data.AsObject().at("truncated").AsBool(), "bounded snapshot must report truncation");
        Check(second != replacement, "fixture requires distinct live entities");
        std::cout << "PASS domain3d_read_query_identity_numeric\n";
    }
    class ObservationPrePhysics final : public System
    {
        DECLARE_SYSTEM(ObservationPrePhysics)
    public:
        std::function<void()> _callback;
        void Update(Register &, float) override
        {
            auto callback = std::move(_callback);
            if (callback)
            {
                callback();
            }
        }
        ESystemPhase GetPhase() const override { return ESystemPhase::kPrePhysics; }
        Ref<System> Clone() override { return MakeRef<ObservationPrePhysics>(); }
    };
    void ObserveContacts(Physics3DRuntime &runtime)
    {
        Scene scene("ObservationContacts", false);
        scene.SetAssetGuid(Guid::Generate());
        auto *physics = scene.EnablePhysics3D(runtime);
        auto &registry = scene.GetRegister();
        physics->SetSimulating(true);
        const auto fixed = Box(scene, Vector3f(0), false);
        Entity moving = kInvalidEntity;
        Vector<Physics3DEntityContact> events;
        u64 observer = 0, fixed_subscription = 0, moving_subscription = 0;
        u32 directed = 0;
        Require(physics->ObserveContacts([&](const Physics3DEntityContact &contact) { events.push_back(contact); }, observer), "observer registration");
        Require(physics->Subscribe(registry, fixed, [&](const Physics3DEntityContact &) { ++directed; }, fixed_subscription), "old directed subscription");
        auto *pre = registry.RegisterSystem<ObservationPrePhysics>(Signature{});
        pre->_callback = [&]
        {
            moving = Box(scene, Vector3f(0, 0, 0.8f), true);
            Require(physics->Subscribe(
                            registry, moving, [&](const Physics3DEntityContact &) { ++directed; }, moving_subscription),
                    "new prephysics entity directed subscription");
        };
        Check(physics->IsContactObserverActive(observer) && !physics->IsContactObserverActive(fixed_subscription),
              "observer proof distinguishes all-contact token from old directed subscription");
        scene.FixedUpdate(kStep);
        Check(moving != kInvalidEntity && physics->HasBody(moving) && physics->GetStepCount() == 1,
              "actual prephysics phase creates and simulates body in same step");
        Check(events.size() == 1 && events[0]._type == EPhysics3DContactType::kBegin, "observer sees first contact exactly once");
        Check(directed == 2, "legacy perentity directed contacts still emit both sides");
        Check(events[0]._self < events[0]._other && events[0]._world_epoch == physics->GetWorldEpoch(), "canonical pair and actual epoch");
        const auto first_pose = registry.GetComponent<TransformComponent>(events[0]._self)->GetLocalPosition();
        const auto other_pose = registry.GetComponent<TransformComponent>(events[0]._other)->GetLocalPosition();
        Check(DotProduct(events[0]._normal, other_pose - first_pose) > 0 && std::abs(events[0]._normal.z) > 0.9f,
              "canonical contact normal points from self to other with Z retained");
        const auto old_epoch = events[0]._world_epoch;
        scene.RemoveObject(moving);
        scene.FixedUpdate(kStep);
        bool found_end = false;
        for (const auto &event: events)
        {
            if (event._type == EPhysics3DContactType::kEnd)
            {
                found_end = true;
                Check((event._self == moving || event._other == moving) && event._world_epoch == old_epoch,
                      "End retains deleted full-generation identity and epoch");
            }
        }
        Check(found_end && !registry.IsAlive(moving), "deletion generates actual End without dereferencing dead body");
        const auto replacement = Box(scene, Vector3f(0, 0, 0.8f), true);
        Check(replacement != moving, "contact fixture needs replacement generation");
        u64 stop_observer = 0;
        Require(physics->ObserveContacts([&](const Physics3DEntityContact &) { physics->Stop(registry); }, stop_observer), "stop-callback observer");
        scene.FixedUpdate(kStep);
        Check(!physics->IsSimulating(), "callback Stop interrupts dispatch safely");
        Check(!physics->IsContactObserverActive(observer) && !physics->IsContactObserverActive(stop_observer), "same-world Stop exposes lost observer tokens");
        const auto stopped_count = events.size();
        physics->SetSimulating(true);
        scene.FixedUpdate(kStep);
        Check(events.size() == stopped_count, "Stop invalidates whole-world observers before restart");
        physics->Unsubscribe(observer);
        physics->Unsubscribe(stop_observer);
        physics->Unsubscribe(fixed_subscription);
        physics->Unsubscribe(moving_subscription);
        physics->Clear(registry);
        physics->SetSimulating(true);
        u64 resumed_observer = 0;
        Require(physics->ObserveContacts([&](const Physics3DEntityContact &contact) { events.push_back(contact); }, resumed_observer), "new epoch observer");
        scene.FixedUpdate(kStep);
        Check(physics->GetWorldEpoch() != old_epoch, "rebuild uses distinct contact epoch");
        for (size_t index = stopped_count; index < events.size(); ++index)
        {
            Check(events[index]._world_epoch != old_epoch, "rebuild cannot replay old contact epoch");
        }
        u64 self_token = 0;
        u32 self_count = 0;
        Require(physics->ObserveContacts(
                        [&](const Physics3DEntityContact &)
                        {
                            ++self_count;
                            physics->Unsubscribe(self_token);
                        },
                        self_token),
                "self-unsubscribe observer");
        scene.FixedUpdate(kStep);
        scene.FixedUpdate(kStep);
        Check(self_count == 1, "copied observer callback safely self-unsubscribes");
        const auto before_clone = events.size();
        auto clone = physics->Clone();
        auto *clone_physics = static_cast<Physics3DSystem *>(clone.get());
        clone_physics->Initialize(runtime, scene.SceneRoot(), &scene);
        clone_physics->SetSimulating(true);
        clone_physics->Update(registry, kStep);
        Check(events.size() == before_clone, "Clone never inherits observer callbacks");
        physics->Unsubscribe(resumed_observer);
        std::cout << "PASS contacts_dynamic_prephysics_canonical_end_stop_epoch\n";
    }
    void ObserverExceptionIsolation(Physics3DRuntime &runtime)
    {
        Scene scene("ObserverExceptionIsolation", false);
        auto *physics = scene.EnablePhysics3D(runtime);
        auto &registry = scene.GetRegister();
        physics->SetSimulating(true);
        const auto fixed = Box(scene, Vector3f(0), false);
        Box(scene, Vector3f(0, 0, 0.8f), true);
        u64 throwing_token = 0, normal_token = 0, directed_token = 0;
        u32 observed = 0, directed = 0;
        const auto diagnostics = physics->GetDiagnosticCount();
        Require(physics->ObserveContacts([](const Physics3DEntityContact &) { throw std::runtime_error("controlled observer exception"); }, throwing_token),
                "throwing observer registration");
        Require(physics->ObserveContacts([&](const Physics3DEntityContact &) { ++observed; }, normal_token), "later observer registration");
        Require(physics->Subscribe(registry, fixed, [&](const Physics3DEntityContact &) { ++directed; }, directed_token), "legacy listener registration");
        scene.FixedUpdate(kStep);
        Check(observed == 1 && directed == 1, "ordinary observer exception cannot discard later observer or legacy perentity callback");
        Check(physics->GetDiagnosticCount() > diagnostics && physics->IsSimulating() && !physics->HasSimulationFailed(),
              "ordinary observer exception reports diagnostic without escaping or stopping simulation");
        physics->Unsubscribe(throwing_token);
        physics->Unsubscribe(normal_token);
        physics->Unsubscribe(directed_token);
        std::cout << "PASS observer_exception_isolation_and_diagnostics\n";
    }
    void MotionAndSensors(Physics3DRuntime &runtime)
    {
        {
            Scene scene("ObservedGroundAndKinematic", false);
            auto &registry = scene.GetRegister();
            auto *physics = scene.EnablePhysics3D(runtime);
            physics->SetSimulating(true);
            const auto ground = Box(scene, Vector3f(0, -0.5f, 0), false);
            registry.GetComponent<CCollider>(ground)->_param = Vector3f(5, 0.5f, 5);
            const auto falling = Box(scene, Vector3f(0, 2, 0), true);
            registry.GetComponent<CRigidBody>(falling)->_gravity_scale = 1;
            for (u32 index = 0; index < 180; ++index)
            {
                physics->Update(registry, kStep);
            }
            Physics3DBodySnapshot resting;
            Require(physics->ReadBodySnapshot(registry, falling, resting), "falling body applied readback");
            Check(std::abs(resting._description._pose._position.y - 0.5f) < 0.03f && Magnitude(resting._linear_velocity) < 0.02f,
                  "actual Dynamic box rests on supported Static ground");
            Check(resting._sleeping, "settled Dynamic reports real SDK sleeping state");
            Require(physics->Wake(registry, falling), "queued wake at rest");
            physics->Update(registry, kStep);
            Physics3DBodySnapshot awake;
            Require(physics->ReadBodySnapshot(registry, falling, awake), "awake applied readback");
            Check(!awake._sleeping && Magnitude(awake._linear_velocity) < 0.02f, "awake-at-rest proves sleeping is not inferred from zero velocity");
            const auto kinematic = Box(scene, Vector3f(20, 0, 0), true);
            registry.GetComponent<CRigidBody>(kinematic)->_motion = EPhysics3DMotion::kKinematic;
            physics->Synchronize(registry);
            Require(physics->SetKinematicTarget(registry, kinematic, {Vector3f(20, 0, 0.1f), Quaternion()}), "queued Kinematic target");
            physics->Update(registry, kStep);
            Physics3DBodySnapshot moved;
            Require(physics->ReadBodySnapshot(registry, kinematic, moved), "kinematic actual pose readback");
            Check(moved._description._motion == EPhysics3DMotion::kKinematic && std::abs(moved._description._pose._position.z - 0.1f) < 1e-4f,
                  "Kinematic target reaches real SDK origin pose");
        }
        {
            Scene scene("ObservedTriggerTraversal", false);
            auto &registry = scene.GetRegister();
            auto *physics = scene.EnablePhysics3D(runtime);
            physics->SetSimulating(true);
            const auto sensor = Box(scene, Vector3f(0), false);
            registry.GetComponent<CCollider>(sensor)->_is_trigger = true;
            const auto moving = Box(scene, Vector3f(0, 0, -2), true);
            physics->Synchronize(registry);
            u32 begins = 0, ends = 0;
            u64 token = 0;
            Require(physics->ObserveContacts(
                            [&](const Physics3DEntityContact &contact)
                            {
                                Check(contact._is_trigger, "native sensor observation preserves trigger flag");
                                if (contact._type == EPhysics3DContactType::kBegin)
                                {
                                    ++begins;
                                }
                                if (contact._type == EPhysics3DContactType::kEnd)
                                {
                                    ++ends;
                                }
                            },
                            token),
                    "trigger observer");
            for (u32 index = 0; index < 60; ++index)
            {
                Require(physics->SetVelocity(registry, moving, Vector3f(0, 0, 4), Vector3f(0)), "queued sensor traversal velocity");
                physics->Update(registry, kStep);
            }
            Check(begins == 1 && ends == 1, "actual3D trigger traversal emits one canonical Begin and End");
            physics->Unsubscribe(token);
        }
        std::cout << "PASS actual_ground_sleep_wake_kinematic_trigger_traversal\n";
    }
    void EventLoss2D()
    {
        Scene scene("Actual2DEventLoss", false);
        auto &registry = scene.GetRegister();
        Physics2DWorld world;
        const auto epoch = world.GetEpoch();
        const auto sensor = scene.AddObject("Sensor", Guid::Generate(), false);
        ColliderShape2D sensor_shape;
        sensor_shape._is_trigger = true;
        registry.AddComponent<Collider2DComponent>(sensor)._shapes.push_back(sensor_shape);
        const auto visitor = scene.AddObject("Visitor", Guid::Generate(), false);
        registry.AddComponent<RigidBody2DComponent>(visitor)._gravity_scale = 0;
        registry.AddComponent<Collider2DComponent>(visitor)._shapes.emplace_back();
        world.CreateBody(registry, sensor);
        world.CreateBody(registry, visitor);
        u32 begins = 0;
        const auto token = world._OnContact.Subscribe(
                [&](const PhysicsContact2D &contact)
                {
                    if (contact._type == EPhysicsContact2DType::kTriggerBegin)
                    {
                        ++begins;
                    }
                });
        world.Step(kStep);
        world.FlushEvents();
        Check(begins == 1 && world.GetEventLossCount() == 0, "normal actual2D sensor event has zero loss baseline");
        world.DestroyBody(visitor);
        world.Step(kStep);
        world.FlushEvents();
        Check(world.GetEpoch() == epoch && world.GetEventLossCount() > 0,
              "destroyed real shape loses native End and increments loss count within the same epoch");
        world._OnContact.Unsubscribe(token);
        world.Shutdown();
        Check(world.GetEventLossCount() == 0 && world.GetEpoch() == 0, "shutdown invalidates epoch and loss observation");
        world.Initialize();
        Check(world.GetEpoch() != epoch && world.GetEventLossCount() == 0, "new epoch starts a new zero-loss baseline");
        std::cout << "PASS actual2d_sensor_end_loss_epoch_baseline\n";
    }
    void Observe2D()
    {
        Scene scene("Observation2D", false);
        scene.SetAssetGuid(Guid::Generate());
        auto &registry = scene.GetRegister();
        Signature signature;
        signature.set(registry.GetComponentTypeID<TransformComponent>());
        signature.set(registry.GetComponentTypeID<Collider2DComponent>());
        auto *physics = registry.RegisterSystem<Physics2DSystem>(signature);
        const auto entity = scene.AddObject("Real2D", Guid::Generate(), false);
        auto &rigid = registry.AddComponent<RigidBody2DComponent>(entity);
        rigid._gravity_scale = 0;
        registry.AddComponent<Collider2DComponent>(entity)._shapes.emplace_back();
        physics->World().CreateBody(registry, entity);
        physics->World().SetLinearVelocity(entity, Vector2f(2, 0));
        const auto before = scene.EditRevision();
        const auto body = Read(scene, entity);
        Check(body.at("dimension").AsInt() == 2 && body.at("body_created").AsBool(), "real2D dimension/body");
        const auto &applied = body.at("applied").AsObject();
        Check(applied.at("linear_velocity").AsArray()[0].AsFloat() == 2, "2D reads SDK velocity");
        Check(applied.at("shapes").AsArray().size() == 1 && applied.at("shapes").AsArray()[0].AsObject().at("points").AsArray().size() == 4,
              "2D actual box geometry must have four SDK vertices");
        const auto hit = AutomationPhysicsService::Query(&scene, Ray(2, physics->World().GetEpoch()));
        Check(hit._success && hit._data.AsObject().at("hits").AsArray().size() == 1, "2D runtime ray still works");
        Check(scene.EditRevision() == before, "2D observation cannot dirty Scene");
        registry.AddComponent<CCollider>(entity);
        registry.SetComponentEnabled<CCollider>(entity, false);
        const auto mixed = AutomationPhysicsService::Snapshot(&scene, Selection(scene, entity));
        Check(mixed._success, "mixed disabled3D snapshot");
        bool available_2d = false;
        for (const auto &entry: mixed._data.AsObject().at("bodies").AsArray())
        {
            const auto &value = entry.AsObject();
            if (value.at("dimension").AsInt() == 2)
            {
                available_2d = value.at("configured").AsBool() && value.at("availability").AsString() == "available" && value.at("applied").IsObject();
            }
        }
        Check(available_2d, "disabled3D authoring component cannot invalidate the real enabled2D body");
        const auto mixed_assertion = AutomationPhysicsService::Assert(&scene, {{"kind", AutomationValue("velocity_near")},
                                                                               {"dimension", AutomationValue(2u)},
                                                                               {"entity_guid", AutomationValue(scene.GetEntityGuid(entity).ToString())},
                                                                               {"expected", ToAutomationValue(Vector2f(2, 0))},
                                                                               {"tolerance", AutomationValue(0.001f)}});
        Check(mixed_assertion._success && mixed_assertion._data.AsObject().at("passed").AsBool(),
              "valid2D velocity assertion remains usable with disabled3D metadata");
        registry.RemoveComponent<CCollider>(entity);
        ColliderShape2D unsupported;
        unsupported._type = ECollider2DShape::kPolygon;
        registry.GetComponent<Collider2DComponent>(entity)->_shapes.push_back(unsupported);
        const auto unsupported_body = Read(scene, entity);
        Check(!unsupported_body.at("configured").AsBool() && unsupported_body.at("availability").AsString() == "unsupported",
              "unsupported authored2D geometry cannot masquerade as supported applied body");
        Check(unsupported_body.at("applied").AsObject().at("shapes").AsArray().size() == 1,
              "actual prior SDK geometry remains separate from new unsupported authored shape");
        for (const char *kind: {"velocity_near", "pose_near"})
        {
            const auto &expected = unsupported_body.at("applied").AsObject().at(StringView(kind) == "velocity_near" ? "linear_velocity" : "position");
            const auto assertion = AutomationPhysicsService::Assert(&scene, {{"kind", AutomationValue(kind)},
                                                                             {"dimension", AutomationValue(2u)},
                                                                             {"entity_guid", AutomationValue(scene.GetEntityGuid(entity).ToString())},
                                                                             {"expected", expected},
                                                                             {"tolerance", AutomationValue(0.001f)}});
            Check(assertion._success && !assertion._data.AsObject().at("passed").AsBool(),
                  "unsupported2D near assertion cannot pass merely by matching retained old SDK state");
        }
        const auto epoch = physics->World().GetEpoch();
        physics->World().Shutdown();
        physics->World().Initialize();
        Check(epoch != physics->World().GetEpoch(), "2D World epoch must change on recreation");
        Check(!AutomationPhysicsService::Query(&scene, Ray(2, epoch))._success, "2D stale world query rejected");
        std::cout << "PASS domain2d_actual_state_and_compatibility\n";
    }
}// namespace
int main(int argc, char **argv)
{
    if (argc != 2 || fs::exists(argv[1]))
    {
        std::cerr << "Usage: PhysicsObservationAutomationSmoke <fresh-output>\n";
        return 2;
    }
    fs::create_directories(argv[1]);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int result = 0;
    try
    {
        AssetSystem resources;
        Physics3DRuntime runtime;
        Require(runtime.Initialize(), "runtime initialize");
        NumericWorld(runtime);
        Observe3D(runtime);
        ObserveContacts(runtime);
        MotionAndSensors(runtime);
        ObserverExceptionIsolation(runtime);
        Observe2D();
        EventLoss2D();
        Check(runtime.GetWorldCount() == 0 && Physics3DRuntime::GetSdkErrorCount() == 0, "World cleanup and SDK errors");
        std::ofstream(fs::path(argv[1]) / "report.json") << "{\"checks\":" << s_checks << ",\"failures\":0}\n";
        std::cout << "PhysicsObservationAutomationSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "PhysicsObservationAutomationSmoke FAIL checks=" << s_checks << " message=" << error.what() << '\n';
        result = 1;
    }
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
