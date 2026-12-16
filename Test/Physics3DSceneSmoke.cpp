#include "Framework/Common/Allocator.hpp"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Guid.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Common/AssetSystem.h"
#include "Physics/2D/Physics2DComponents.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Physics/2D/Physics2DWorld.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Physics/3D/Physics3DAuthoring.h"
#include "Scene/Scene.h"
#include <algorithm>
#include <array>
#include <cmath>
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
    constexpr float kTolerance = 1.0e-3f;
    uint32_t s_passed_cases = 0;

    void Check(bool condition, const String &message)
    {
        if (!condition) throw std::runtime_error(message);
    }
    void Require(const Physics3DResult &result, const String &operation)
    {
        Check(bool(result), operation + ": " + result._message);
    }
    float Distance(const Vector3f &first, const Vector3f &second)
    {
        const double x = double(first.x) - second.x, y = double(first.y) - second.y, z = double(first.z) - second.z;
        return float(std::sqrt(x * x + y * y + z * z));
    }
    float DampedVelocity(float velocity, float force = 0, float delta_time = kStep, float mass = 1)
    {
        return (velocity + force * delta_time / mass) * std::max(0.0f, 1.0f - 0.05f * delta_time);
    }
    float FreeTravel(float initial_velocity, uint32_t steps, float delta_time)
    {
        float position = 0;
        for (uint32_t step = 0; step < steps; ++step)
        {
            initial_velocity = DampedVelocity(initial_velocity, 0, delta_time);
            position += initial_velocity * delta_time;
        }
        return position;
    }
    TransformComponent &TransformOf(Scene &scene, Entity entity)
    {
        auto *transform = scene.GetRegister().GetComponent<TransformComponent>(entity);
        Check(transform != nullptr, "Transform missing for entity " + std::to_string(entity));
        return *transform;
    }
    CRigidBody &RigidOf(Scene &scene, Entity entity)
    {
        auto *rigid_body = scene.GetRegister().GetComponent<CRigidBody>(entity);
        Check(rigid_body != nullptr, "Rigidbody missing for entity " + std::to_string(entity));
        return *rigid_body;
    }
    Physics3DSystem &PhysicsOf(Scene &scene)
    {
        auto *physics = scene.GetRegister().GetSystem<Physics3DSystem>();
        Check(physics != nullptr, "Scene did not register production Physics3DSystem");
        return *physics;
    }
    Entity AddBox(Scene &scene, const Vector3f &position, bool rigid_body = true,
        EPhysics3DMotion motion = EPhysics3DMotion::kDynamic, const Vector3f &half_extents = Vector3f(0.5f), bool attach = false)
    {
        const auto entity = scene.AddObject("PhysicsSmoke", Guid::Generate(), attach);
        TransformOf(scene, entity).SetLocalPosition(position);
        scene.GetRegister().AddComponent<CCollider>(entity)._param = half_extents;
        if (rigid_body) scene.GetRegister().AddComponent<CRigidBody>(entity)._motion = motion;
        return entity;
    }
    void Tick(Scene &scene, uint32_t steps)
    {
        for (uint32_t step = 0; step < steps; ++step) scene.FixedUpdate(kStep);
    }
    void Start(Scene &scene, Physics3DRuntime &runtime)
    {
        scene.EnablePhysics3D(runtime);
        scene.SetPhysics3DSimulating(true);
    }
    void CheckPosition(Scene &scene, Entity entity, const Vector3f &expected, float tolerance, const String &message)
    {
        const auto actual = TransformOf(scene, entity).GetLocalPosition();
        Check(Distance(actual, expected) <= tolerance, message + ": actual=(" + std::to_string(actual.x) + "," +
            std::to_string(actual.y) + "," + std::to_string(actual.z) + ")");
    }
    void Run(const char *name, const std::function<void()> &test)
    {
        test();
        ++s_passed_cases;
        std::cout << "PASS case=" << name << '\n';
    }

    class PrePhysicsProbe final : public System
    {
        DECLARE_SYSTEM(PrePhysicsProbe)
    public:
        std::function<void(Register &)> _callback;
        void Update(Register &r, float) override
        {
            auto callback = std::move(_callback);
            _callback = {};
            if (callback) callback(r);
        }
        ESystemPhase GetPhase() const override { return ESystemPhase::kPrePhysics; }
        Ref<System> Clone() override { return MakeRef<PrePhysicsProbe>(); }
    };
    struct SceneManagerCleanup
    {
        SceneMgr &_manager;
        ~SceneManagerCleanup()
        {
            SceneShutdownContext context;
            _manager.ShutdownScenes(context);
        }
    };

    void Lifecycle(Physics3DRuntime &runtime)
    {
        Scene scene("PhysicsLifecycle", false);
        Start(scene, runtime);
        auto &r = scene.GetRegister();
        auto &physics = PhysicsOf(scene);
        const auto floor = AddBox(scene, Vector3f(0, -0.5f, 0), false, EPhysics3DMotion::kStatic, Vector3f(5, 0.5f, 5));
        const auto falling = AddBox(scene, Vector3f(0, 4, 0));
        Tick(scene, 600);
        Check(physics.GetBodyCount() == 2 && physics.HasBody(floor), "Collider-only floor missing");
        const float landing_y = TransformOf(scene, falling).GetLocalPosition().y;
        Check(std::abs(landing_y - 0.5f) < 0.03f, "Dynamic ECS body did not land on collider-only floor");
        Check(std::abs(RigidOf(scene, falling)._velocity.y) < 0.01f, "Landed body still falling");
        std::cout << "METRIC lifecycle landing_y=" << landing_y << " steps=" << physics.GetStepCount() << '\n';
        TransformOf(scene, floor).SetLocalPosition(Vector3f(50, -0.5f, 0));
        Tick(scene, 30);
        Check(TransformOf(scene, falling).GetLocalPosition().y < 0.3f, "Moving static floor did not wake resting dynamic body");
        TransformOf(scene, floor).SetLocalPosition(Vector3f(0, -0.5f, 0));
        Physics3DPose reset_pose;
        reset_pose._position = Vector3f(0, 4, 0);
        Require(physics.Teleport(r, falling, reset_pose, true), "Reset falling body for floor deletion");
        Tick(scene, 600);
        Check(std::abs(TransformOf(scene, falling).GetLocalPosition().y - 0.5f) < 0.03f, "Deletion fixture did not settle");
        scene.RemoveObject(floor);
        Tick(scene, 30);
        Check(!r.IsAlive(floor) && !physics.HasBody(floor), "Scene.RemoveObject did not delete static body at fixed boundary");
        Check(TransformOf(scene, falling).GetLocalPosition().y < 0.3f, "Deleting static floor did not wake resting dynamic body");

        const auto platform = AddBox(scene, Vector3f(10, -0.5f, 0), true, EPhysics3DMotion::kKinematic, Vector3f(2, 0.5f, 2));
        const auto rider = AddBox(scene, Vector3f(10, 2, 0));
        Tick(scene, 180);
        for (uint32_t step = 0; step < 60; ++step)
        {
            TransformOf(scene, platform).SetLocalPosition(Vector3f(10, -0.5f + float(step + 1) / 30.0f, 0));
            scene.FixedUpdate(kStep);
        }
        Check(TransformOf(scene, rider).GetLocalPosition().y > 2.2f, "Kinematic target did not physically lift dynamic rider");
        std::cout << "METRIC lifecycle kinematic_rider_y=" << TransformOf(scene, rider).GetLocalPosition().y << '\n';

        const auto moving = AddBox(scene, Vector3f(20, 4, 0));
        RigidOf(scene, moving)._gravity_scale = 0;
        RigidOf(scene, moving)._velocity = Vector3f(3, 0, 0);
        scene.FixedUpdate(kStep);
        const auto before_rebuild = TransformOf(scene, moving).GetLocalPosition();
        const auto velocity_before_rebuild = RigidOf(scene, moving)._velocity.x;
        auto &collider = *r.GetComponent<CCollider>(moving);
        collider._param = Vector3f(0.75f);
        collider._center = Vector3f(0.25f, 0, 0);
        RigidOf(scene, moving)._mass = 2;
        scene.GetRegister().GetComponent<CCollider>(moving)->_friction = 0.7f;
        scene.GetRegister().GetComponent<CCollider>(moving)->_restitution = 0.3f;
        scene.FixedUpdate(kStep);
        Check(std::abs(RigidOf(scene, moving)._velocity.x - DampedVelocity(velocity_before_rebuild)) < kTolerance,
            "Dynamic rebuild lost current velocity");
        Check(TransformOf(scene, moving).GetLocalPosition().x > before_rebuild.x, "Dynamic rebuild lost pose/motion");
        const auto shape_velocity = RigidOf(scene, moving)._velocity.x;
        collider._type = EColliderType::kSphere;
        scene.FixedUpdate(kStep);
        Check(std::abs(RigidOf(scene, moving)._velocity.x - DampedVelocity(shape_velocity)) < kTolerance,
            "Changing shape lost Dynamic velocity");
        RigidOf(scene, moving)._motion = EPhysics3DMotion::kKinematic;
        RigidOf(scene, moving)._force = Vector3f(1000, 0, 0);
        scene.FixedUpdate(kStep);
        Check(RigidOf(scene, moving)._force == Vector3f(0), "Motion change retained old force");
        r.SetComponentEnabled<CRigidBody>(moving, false);
        scene.FixedUpdate(kStep);
        Check(!physics.HasBody(moving), "Disabled Rigidbody body retained");
        r.SetComponentEnabled<CRigidBody>(moving, true);
        scene.FixedUpdate(kStep);
        Check(physics.HasBody(moving), "Re-enabled Rigidbody body not rebuilt");
        r.RemoveComponent<CRigidBody>(moving);
        scene.FixedUpdate(kStep);
        Check(physics.HasBody(moving), "Removing Rigidbody must retain collider-only static body");
        const auto static_position = TransformOf(scene, moving).GetLocalPosition();
        Tick(scene, 10);
        CheckPosition(scene, moving, static_position, kTolerance, "Collider-only body moved");
        TransformOf(scene, moving).SetLocalPosition(Vector3f(25, 4, 0));
        scene.FixedUpdate(kStep);
        CheckPosition(scene, moving, Vector3f(25, 4, 0), kTolerance, "Static edit was not retained");

        r.SetComponentEnabled<CCollider>(moving, false);
        scene.FixedUpdate(kStep);
        Check(!physics.HasBody(moving), "Disabled Collider body retained");
        r.SetComponentEnabled<CCollider>(moving, true);
        scene.FixedUpdate(kStep);
        Check(physics.HasBody(moving), "Re-enabled Collider body not rebuilt");
        scene.SetEntityEnabled(moving, false);
        scene.FixedUpdate(kStep);
        Check(!physics.HasBody(moving), "Disabled entity body retained");
        scene.SetEntityEnabled(moving, true);
        scene.FixedUpdate(kStep);
        Check(physics.HasBody(moving), "Re-enabled entity body not rebuilt");
        r.SetComponentEnabled<TransformComponent>(moving, false);
        scene.FixedUpdate(kStep);
        Check(!physics.HasBody(moving), "Disabled Transform body retained");
        r.SetComponentEnabled<TransformComponent>(moving, true);
        scene.FixedUpdate(kStep);
        r.RemoveComponent<CCollider>(moving);
        scene.FixedUpdate(kStep);
        Check(!physics.HasBody(moving), "Removed Collider body retained");
        r.Destroy(falling);
        scene.FixedUpdate(kStep);
        Check(!physics.HasBody(falling), "Destroyed entity body retained");

        Scene other("PhysicsIndependent", false);
        Start(other, runtime);
        const auto other_body = AddBox(other, Vector3f(0, 6, 0));
        Tick(other, 30);
        const auto other_position = TransformOf(other, other_body).GetLocalPosition();
        Tick(scene, 20);
        CheckPosition(other, other_body, other_position, 0, "Stepping A changed B");
        const auto first_steps = physics.GetStepCount();
        Tick(other, 20);
        Check(physics.GetStepCount() == first_steps, "Stepping B advanced A");
        Check(TransformOf(other, other_body).GetLocalPosition().y < other_position.y, "Independent world stopped progressing");
        Check(PhysicsOf(other).GetBodyCount() == 1, "Worlds share entity/body mappings");
    }

    void EntityReuse(Physics3DRuntime &runtime)
    {
        Scene scene("PhysicsEntityReuse", false);
        Start(scene, runtime);
        auto &r = scene.GetRegister();
        auto &physics = PhysicsOf(scene);
        const auto old_entity = AddBox(scene, Vector3f(0, 10, 0));
        RigidOf(scene, old_entity)._gravity_scale = 0;
        scene.FixedUpdate(kStep);
        Require(physics.AddForce(r, old_entity, Vector3f(1000, 0, 0)), "Queue force before destroy");
        r.Destroy(old_entity);
        Entity replacement = kInvalidEntity;
        for (uint32_t attempt = 0; attempt < 1024; ++attempt)
        {
            const auto entity = scene.AddObject("ReuseCandidate", Guid::Generate(), false);
            if (EntityIndex(entity) == EntityIndex(old_entity))
            {
                replacement = entity;
                break;
            }
        }
        Check(replacement != kInvalidEntity && replacement != old_entity, "Test did not exercise same slot with a new generation");
        TransformOf(scene, replacement).SetLocalPosition(Vector3f(7, 9, 0));
        r.AddComponent<CCollider>(replacement)._param = Vector3f(0.5f);
        r.AddComponent<CRigidBody>(replacement)._gravity_scale = 0;
        Tick(scene, 3);
        Check(!physics.HasBody(old_entity) && physics.HasBody(replacement) && physics.GetBodyCount() == 1,
            "Full Entity generation was not used by mapping");
        CheckPosition(scene, replacement, Vector3f(7, 9, 0), kTolerance, "Old entity force reached replacement generation");
        Check(!physics.AddForce(r, old_entity, Vector3f(1, 0, 0)), "Dead-generation command accepted");
        std::cout << "METRIC entity-reuse index=" << EntityIndex(old_entity) << " old_generation=" << EntityGeneration(old_entity)
                  << " new_generation=" << EntityGeneration(replacement) << '\n';
    }

    struct ScheduleResult
    {
        Vector3f _position = Vector3f(0);
        uint64_t _steps = 0;
        float _remainder = 0;
    };
    // This is Application::UpdateScenes' 60 Hz / four-step / fmod policy, feeding the production Scene entry point.
    uint32_t FeedFrame(Scene &scene, float delta_time, float &accumulator, uint64_t &input_step, Entity body)
    {
        accumulator += delta_time;
        uint32_t fixed_steps = 0;
        while (accumulator >= kStep && fixed_steps < 4)
        {
            if (input_step == 30) Require(PhysicsOf(scene).AddForce(scene.GetRegister(), body, Vector3f(60, 0, 0)), "Scheduled force");
            scene.FixedUpdate(kStep);
            accumulator -= kStep;
            ++fixed_steps;
            ++input_step;
        }
        if (fixed_steps == 4 && accumulator >= kStep) accumulator = std::fmod(accumulator, kStep);
        return fixed_steps;
    }
    ScheduleResult RunSchedule(Physics3DRuntime &runtime, uint32_t outer_hz)
    {
        Scene scene("PhysicsSchedule", false);
        Start(scene, runtime);
        const auto body = AddBox(scene, Vector3f(0, 10, 0));
        RigidOf(scene, body)._gravity_scale = 0;
        RigidOf(scene, body)._velocity = Vector3f(2, 0, 0);
        float accumulator = 0;
        uint64_t input_step = 0;
        const double duration = 2.005;
        const uint32_t full_frames = uint32_t(duration * outer_hz);
        for (uint32_t frame = 0; frame < full_frames; ++frame)
            FeedFrame(scene, 1.0f / float(outer_hz), accumulator, input_step, body);
        FeedFrame(scene, float(duration - double(full_frames) / outer_hz), accumulator, input_step, body);
        return {TransformOf(scene, body).GetLocalPosition(), PhysicsOf(scene).GetStepCount(), accumulator};
    }

    void FixedStep(Physics3DRuntime &runtime)
    {
        std::array<ScheduleResult, 3> schedules;
        const std::array<uint32_t, 3> rates{30, 60, 144};
        for (size_t index = 0; index < rates.size(); ++index)
        {
            schedules[index] = RunSchedule(runtime, rates[index]);
            Check(schedules[index]._steps == 120, "Outer schedule did not execute 120 identical fixed steps");
            Check(Distance(schedules[index]._position, schedules[0]._position) < kTolerance, "Outer frame rate changed simulation");
            std::cout << "METRIC fixed-step outer_hz=" << rates[index] << " steps=" << schedules[index]._steps
                      << " x=" << schedules[index]._position.x << " remainder=" << schedules[index]._remainder << '\n';
        }
        {
            Scene scene("PhysicsDroppedTime", false);
            Start(scene, runtime);
            const auto body = AddBox(scene, Vector3f(0, 10, 0));
            RigidOf(scene, body)._gravity_scale = 0;
            RigidOf(scene, body)._velocity = Vector3f(6, 0, 0);
            float accumulator = 0;
            uint64_t input_step = 0;
            Check(FeedFrame(scene, 0.5f, accumulator, input_step, body) == 4, "Overrun did not cap at four fixed steps");
            Check(accumulator < kStep && PhysicsOf(scene).GetStepCount() == 4, "Overrun backlog was not dropped");
            Check(std::abs(TransformOf(scene, body).GetLocalPosition().x - FreeTravel(6, 4, kStep)) < kTolerance,
                "Dropped time was simulated");
            std::cout << "METRIC fixed-step overrun_steps=4 remainder=" << accumulator << '\n';
        }
        for (const float scale : {0.0f, 0.5f, 1.0f, 2.0f})
        {
            TimeMgr::s_time_scale = scale;
            Scene scene("PhysicsTimeScale", false);
            Start(scene, runtime);
            const auto body = AddBox(scene, Vector3f(0, 10, 0));
            RigidOf(scene, body)._gravity_scale = 0;
            RigidOf(scene, body)._velocity = Vector3f(6, 0, 0);
            Tick(scene, 60);
            const float x = TransformOf(scene, body).GetLocalPosition().x;
            const float expected = FreeTravel(6, 60, kStep * scale);
            Check(std::abs(x - expected) < kTolerance, "Time scale was omitted or applied twice");
            Check(PhysicsOf(scene).GetStepCount() == (scale == 0 ? 0u : 60u), "Zero-scale Step(0) or unexpected step count");
            std::cout << "METRIC fixed-step time_scale=" << scale << " x=" << x << " steps=" << PhysicsOf(scene).GetStepCount() << '\n';
        }
        TimeMgr::s_time_scale = 1;
        {
            Scene scene("PhysicsCommands", false);
            Start(scene, runtime);
            auto &r = scene.GetRegister();
            auto &physics = PhysicsOf(scene);
            auto *probe = r.RegisterSystem<PrePhysicsProbe>(Signature{});
            const auto removed = AddBox(scene, Vector3f(100, 10, 0));
            const auto forced = AddBox(scene, Vector3f(0, 10, 0));
            RigidOf(scene, forced)._gravity_scale = 0;
            Entity created = kInvalidEntity;
            probe->_callback = [&](Register &registry)
            {
                Check(physics.HasBody(forced), "Structure was not synchronized before PrePhysics");
                scene.RemoveObject(removed);
                created = AddBox(scene, Vector3f(20, 10, 0));
                RigidOf(scene, created)._gravity_scale = 0;
                Require(physics.AddForce(registry, forced, Vector3f(60, 0, 0)), "PrePhysics force");
                Require(physics.AddForce(registry, created, Vector3f(120, 0, 0)), "PrePhysics new-body force");
            };
            scene.FixedUpdate(kStep);
            Check(!physics.HasBody(removed) && physics.HasBody(created) && physics.GetBodyCount() == 2,
                "PrePhysics creation/deletion did not affect this step");
            scene.UpdateRenderTransforms(1.0f); // Finish the creation frame; its deliberate history reset must not mask later ordinary movement.
            float expected_velocity = DampedVelocity(0, 60);
            Check(std::abs(RigidOf(scene, forced)._velocity.x - expected_velocity) < kTolerance, "Force was not consumed exactly once");
            Check(std::abs(RigidOf(scene, created)._velocity.x - DampedVelocity(0, 120)) < kTolerance,
                "New-body queued force missed creation step");
            scene.FixedUpdate(kStep);
            expected_velocity = DampedVelocity(expected_velocity);
            Check(std::abs(RigidOf(scene, forced)._velocity.x - expected_velocity) < kTolerance, "One-step force was replayed next step");
            Check(RigidOf(scene, forced)._force == Vector3f(0), "Consumed legacy force was retained");
            RigidOf(scene, forced)._force = Vector3f(60, 0, 0);
            scene.FixedUpdate(kStep);
            expected_velocity = DampedVelocity(expected_velocity, 60);
            Check(std::abs(RigidOf(scene, forced)._velocity.x - expected_velocity) < kTolerance,
                "Legacy AddForce input was lost or consumed twice");
            scene.FixedUpdate(kStep);
            auto &transform = TransformOf(scene, forced);
            const auto current = transform.GetLocalPosition();
            const auto previous = transform._prev_position;
            Check(current.x > previous.x, "Normal physics movement reset interpolation history");
            scene.UpdateRenderTransforms(0.5f);
            Check(std::abs(transform._render_position.x - (current.x + previous.x) * 0.5f) < kTolerance,
                "Render interpolation does not interpolate fixed snapshots");
            CheckPosition(scene, forced, current, 0, "Render interpolation changed local physics pose");
            scene.FixedUpdate(kStep);
            Check(TransformOf(scene, forced).GetLocalPosition().x > current.x, "Render interpolation fed back into simulation");
            TransformOf(scene, forced).SetLocalPosition(Vector3f(50, 10, 0));
            physics.SetPaused(true);
            scene.FixedUpdate(kStep);
            scene.UpdateRenderTransforms(0.25f);
            CheckPosition(scene, forced, Vector3f(50, 10, 0), kTolerance, "External Dynamic setter was not treated as teleport");
            Check(std::abs(TransformOf(scene, forced)._render_position.x - 50) < kTolerance, "Teleport interpolated through old position");
            Physics3DPose pose;
            pose._position = Vector3f(60, 10, 0);
            Require(physics.Teleport(r, forced, pose, true), "Explicit teleport");
            scene.FixedUpdate(kStep);
            scene.UpdateRenderTransforms(0.5f);
            CheckPosition(scene, forced, pose._position, kTolerance, "Explicit teleport position");
            Check(std::abs(TransformOf(scene, forced)._render_position.x - 60) < kTolerance, "Explicit teleport retained interpolation history");
            Check(Distance(RigidOf(scene, forced)._velocity, Vector3f(0)) < kTolerance, "Teleport clear_velocity failed");
            const auto paused_steps = physics.GetStepCount();
            Tick(scene, 10);
            Check(physics.GetStepCount() == paused_steps, "Paused physics advanced");
            const auto single_position = TransformOf(scene, created).GetLocalPosition();
            const auto single_velocity = RigidOf(scene, created)._velocity.x;
            TimeMgr::s_time_scale = 0;
            physics.RequestSingleStep();
            Tick(scene, 10);
            Check(physics.GetStepCount() == paused_steps + 1, "Single-step advanced other than once");
            CheckPosition(scene, created, single_position + Vector3f(DampedVelocity(single_velocity) * kStep, 0, 0), kTolerance,
                "Paused single-step did not advance exactly one unscaled fixed delta");
            TimeMgr::s_time_scale = 1;
        }
        {
            Scene scene("PhysicsControlBoundaries", false);
            Start(scene, runtime);
            auto &r = scene.GetRegister();
            auto &physics = PhysicsOf(scene);
            const auto body = AddBox(scene, Vector3f(0, 10, 0));
            RigidOf(scene, body)._gravity_scale = 0;
            RigidOf(scene, body)._velocity = Vector3f(2, 0, 0);
            RigidOf(scene, body)._angular_velocity = Vector3f(0, 1, 0);
            scene.FixedUpdate(kStep);
            Require(physics.AddForce(r, body, Vector3f(60, 0, 0), Vector3f(0, 60, 0)), "Queue before motion transition");
            RigidOf(scene, body)._force = Vector3f(120, 0, 0);
            RigidOf(scene, body)._torque = Vector3f(0, 120, 0);
            RigidOf(scene, body)._motion = EPhysics3DMotion::kKinematic;
            physics.SetPaused(true);
            scene.FixedUpdate(kStep);
            Check(RigidOf(scene, body)._velocity == Vector3f(0) && RigidOf(scene, body)._angular_velocity == Vector3f(0) &&
                RigidOf(scene, body)._force == Vector3f(0) && RigidOf(scene, body)._torque == Vector3f(0),
                "Motion transition retained velocity, angular velocity, force or torque");
            Check(!physics.AddForce(r, body, Vector3f(60, 0, 0)), "Kinematic AddForce was accepted");
            RigidOf(scene, body)._motion = EPhysics3DMotion::kDynamic;
            physics.SetPaused(false);
            scene.FixedUpdate(kStep);
            Check(RigidOf(scene, body)._velocity == Vector3f(0) && RigidOf(scene, body)._angular_velocity == Vector3f(0),
                "Motion transition replayed old pending command");
            RigidOf(scene, body)._motion = EPhysics3DMotion::kStatic;
            scene.FixedUpdate(kStep);
            Check(!physics.AddForce(r, body, Vector3f(60, 0, 0)), "Static AddForce was accepted");

            const auto missing_transform = AddBox(scene, Vector3f(20, 10, 0));
            const auto missing_collider = AddBox(scene, Vector3f(40, 10, 0));
            scene.FixedUpdate(kStep);
            Physics3DPose pose;
            pose._position = Vector3f(50, 10, 0);
            r.RemoveComponent<TransformComponent>(missing_transform);
            Check(!physics.Teleport(r, missing_transform, pose), "Teleport accepted just-removed Transform");
            r.RemoveComponent<CCollider>(missing_collider);
            Check(!physics.Teleport(r, missing_collider, pose), "Teleport accepted just-removed Collider");
            scene.FixedUpdate(kStep);
            Check(!physics.HasBody(missing_transform) && !physics.HasBody(missing_collider), "Invalid teleport targets retained bodies");

            const auto angular = AddBox(scene, Vector3f(100, 10, 0));
            RigidOf(scene, angular)._gravity_scale = 0;
            scene.FixedUpdate(kStep);
            Require(physics.AddForce(r, angular, Vector3f(0), Vector3f(0, 1.0e6f, 0)), "Torque to SDK angular clamp");
            scene.FixedUpdate(kStep);
            const float angular_speed = RigidOf(scene, angular)._angular_velocity.y;
            Check(angular_speed > 47 && angular_speed < 47.125f, "Angular fixture did not reach the SDK 15*pi angular clamp");
            scene.FixedUpdate(kStep);
            Check(physics.HasBody(angular) && physics.GetDiagnostic(angular).empty(), "SDK angular readback was rejected as external velocity");
            const auto kinematic = AddBox(scene, Vector3f(200, 10, 0), true, EPhysics3DMotion::kKinematic);
            scene.FixedUpdate(kStep);
            TransformOf(scene, kinematic).SetLocalPosition(Vector3f(220, 10, 0));
            scene.FixedUpdate(kStep);
            const float kinematic_speed = RigidOf(scene, kinematic)._velocity.x;
            Check(kinematic_speed > 500, "Kinematic fixture did not exceed Dynamic external velocity limit");
            scene.FixedUpdate(kStep);
            Check(physics.HasBody(kinematic) && physics.GetDiagnostic(kinematic).empty(), "Kinematic target readback was rejected as external velocity");
            std::cout << "METRIC control-boundaries sdk_angular_speed=" << angular_speed << " kinematic_speed=" << kinematic_speed << '\n';
        }
        {
            Scene scene("PhysicsTinyDelta", false);
            Start(scene, runtime);
            auto &physics = PhysicsOf(scene);
            const auto body = AddBox(scene, Vector3f(0, 10, 0));
            RigidOf(scene, body)._gravity_scale = 0;
            scene.FixedUpdate(kStep);
            Require(physics.AddForce(scene.GetRegister(), body, Vector3f(60, 0, 0)), "Pending force before tiny delta");
            RigidOf(scene, body)._force = Vector3f(30, 0, 0);
            const auto previous_steps = physics.GetStepCount();
            TimeMgr::s_time_scale = 1.0e-6f;
            Tick(scene, 3);
            Check(physics.GetStepCount() == previous_steps && !physics.GetDiagnostic(kInvalidEntity).empty(),
                "Subminimum positive scaled delta counted a step or lacked diagnostic");
            Check(RigidOf(scene, body)._force == Vector3f(30, 0, 0), "Rejected scaled delta consumed legacy force");
            CheckPosition(scene, body, Vector3f(0, 10, 0), 0, "Rejected scaled delta moved body");
            TimeMgr::s_time_scale = 1;
            scene.FixedUpdate(kStep);
            const float first_velocity = DampedVelocity(0, 90);
            Check(std::abs(RigidOf(scene, body)._velocity.x - first_velocity) < kTolerance,
                "Restored valid delta lost or duplicated pending force");
            scene.FixedUpdate(kStep);
            Check(std::abs(RigidOf(scene, body)._velocity.x - DampedVelocity(first_velocity)) < kTolerance,
                "Pending force replayed after valid delta consumed it");
            std::cout << "METRIC fixed-step tiny_scaled_delta=" << kStep * 1.0e-6f << " rejected_steps=3 resumed_steps="
                      << physics.GetStepCount() - previous_steps << '\n';
        }
    }

    void ModeRestore(Physics3DRuntime &runtime)
    {
        SceneMgr manager(&runtime);
        SceneManagerCleanup cleanup{manager};
        auto source = MakeRef<Scene>("PhysicsModes", false);
        const auto authored = AddBox(*source, Vector3f(0, 5, 0));
        const auto authored_guid = source->GetEntityGuid(authored);
        manager.OpenTemporaryScene(source);
        manager.FixedUpdate(kStep);
        auto &source_physics = PhysicsOf(*source);
        Check(source_physics.GetStepCount() == 0, "Temporary edit scene advanced without simulation mode");
        const auto authored_body_count = source_physics.GetBodyCount();
        for (uint32_t iteration = 0; iteration < 100; ++iteration)
        {
            manager.EnterPlayMode();
            Check(manager.IsPlaying() && manager.ActiveScene() != source.get(), "Play did not activate runtime clone");
            auto &active = *manager.ActiveScene();
            auto &physics = PhysicsOf(active);
            Check(&physics != &source_physics, "Play clone shared its physics System");
            const auto runtime_entity = active.FindEntity(authored_guid);
            Check(runtime_entity != kInvalidEntity, "Play clone lost persistent identity");
            manager.FixedUpdate(kStep);
            Check(physics.HasBody(runtime_entity) && TransformOf(active, runtime_entity).GetLocalPosition().y < 5,
                "Play clone did not rebuild and simulate bodies");
            manager.SetPhysics3DPaused(true);
            const auto paused_steps = physics.GetStepCount();
            manager.FixedUpdate(kStep);
            Check(physics.GetStepCount() == paused_steps, "SceneMgr pause failed");
            manager.RequestPhysics3DStep();
            manager.FixedUpdate(kStep);
            manager.FixedUpdate(kStep);
            Check(physics.GetStepCount() == paused_steps + 1, "SceneMgr single-step did not consume exactly once");
            Require(physics.AddForce(active.GetRegister(), runtime_entity, Vector3f(1000, 0, 0)), "Queue force before Stop");
            manager.ExitPlayMode();
            manager.ReleaseRetiredRuntimeScene();
            Check(!manager.IsPlaying() && manager.ActiveScene() == source.get(), "Stop did not restore authored scene");
            CheckPosition(*source, authored, Vector3f(0, 5, 0), 0, "Play changed authored transform");
            Check(source_physics.GetBodyCount() == authored_body_count, "Play body leaked into authored scene");
            manager.SetPhysics3DPaused(false);
        }
        for (uint32_t iteration = 0; iteration < 100; ++iteration)
        {
            const auto first = AddBox(*source, Vector3f(10, 3, 0));
            const auto middle = AddBox(*source, Vector3f(12, 4, 0));
            const auto last = AddBox(*source, Vector3f(14, 5, 0));
            manager.EnterSimulateMode();
            Check(manager.IsSimulating(), "Simulate mode was not entered");
            manager.FixedUpdate(kStep);
            source->GetRegister().Destroy(middle);
            const auto added = AddBox(*source, Vector3f(16, 8, 0));
            for (uint32_t step = 0; step < 4; ++step) manager.FixedUpdate(kStep);
            const auto added_position = TransformOf(*source, added).GetLocalPosition();
            Require(source_physics.AddForce(source->GetRegister(), first, Vector3f(1000, 0, 0)), "Queue force before ExitSimulate");
            manager.ExitSimulateMode();
            Check(!manager.IsSimulating() && !source->GetRegister().IsAlive(middle), "ExitSimulate resurrected deleted entity");
            CheckPosition(*source, first, Vector3f(10, 3, 0), 0, "First survivor restored wrong snapshot");
            CheckPosition(*source, last, Vector3f(14, 5, 0), 0, "Last survivor restored deleted-middle snapshot");
            CheckPosition(*source, added, added_position, 0, "New entity was rolled back by array index");
            Check(source_physics.GetBodyCount() == 0, "ExitSimulate retained bodies");
            for (const auto entity : {authored, first, last, added})
            {
                Check(RigidOf(*source, entity)._velocity == Vector3f(0) && RigidOf(*source, entity)._force == Vector3f(0),
                    "ExitSimulate retained velocity/force");
            }
            source->GetRegister().Destroy(first);
            source->GetRegister().Destroy(last);
            source->GetRegister().Destroy(added);
        }
        CheckPosition(*source, authored, Vector3f(0, 5, 0), 0, "Repeated Simulate changed original pose");
        const auto snapshot_victim = AddBox(*source, Vector3f(30, 5, 0));
        manager.EnterSimulateMode();
        manager.FixedUpdate(kStep);
        source->GetRegister().Destroy(snapshot_victim);
        Entity snapshot_replacement = kInvalidEntity;
        for (uint32_t attempt = 0; attempt < 1024; ++attempt)
        {
            const auto candidate = source->AddObject("SnapshotGeneration", Guid::Generate(), false);
            if (EntityIndex(candidate) == EntityIndex(snapshot_victim))
            {
                snapshot_replacement = candidate;
                TransformOf(*source, candidate).SetLocalPosition(Vector3f(40, 7, 0));
                break;
            }
        }
        Check(snapshot_replacement != kInvalidEntity && snapshot_replacement != snapshot_victim,
            "Simulate snapshot fixture did not reuse deleted slot");
        manager.ExitSimulateMode();
        CheckPosition(*source, snapshot_replacement, Vector3f(40, 7, 0), 0,
            "Simulate restored old-generation snapshot into replacement entity");
        auto alternate = MakeRef<Scene>("PhysicsAlternate", false);
        AddBox(*alternate, Vector3f(0, 9, 0));
        manager.OpenTemporaryScene(alternate);
        manager.ReleaseRetiredRuntimeScene();
        manager.FixedUpdate(kStep);
        Check(PhysicsOf(*alternate).GetStepCount() == 0, "Temporary scene switch auto-started simulation");
        manager.EnterSimulateMode();
        manager.FixedUpdate(kStep);
        manager.ExitSimulateMode();
        SceneShutdownContext context;
        manager.ShutdownScenes(context);
        std::cout << "METRIC mode-restore play_stop_cycles=100 simulate_exit_cycles=100 bodies_after_stop="
                  << source_physics.GetBodyCount() << '\n';
    }

    void InvalidTransform(Physics3DRuntime &runtime)
    {
        Scene scene("PhysicsInvalid", false);
        Start(scene, runtime);
        auto &r = scene.GetRegister();
        auto &physics = PhysicsOf(scene);
        const auto valid = AddBox(scene, Vector3f(0, 10, 0));
        const auto scaled = AddBox(scene, Vector3f(5, 10, 0));
        TransformOf(scene, scaled).SetLocalScale(Vector3f(0, 1, 1));
        const auto invalid_number = AddBox(scene, Vector3f(std::numeric_limits<float>::quiet_NaN(), 10, 0));
        const auto invalid_shape = AddBox(scene, Vector3f(15, 10, 0));
        r.GetComponent<CCollider>(invalid_shape)->_param.x = -1;
        const auto parent = scene.AddObject("TransformedParent", Guid::Generate(), false);
        TransformOf(scene, parent).SetLocalPosition(Vector3f(1, 0, 0));
        const auto child = AddBox(scene, Vector3f(20, 10, 0));
        Check(scene.Reparent(child, parent, false), "Parent fixture could not be constructed");
        const auto conflict = AddBox(scene, Vector3f(25, 10, 0));
        r.AddComponent<RigidBody2DComponent>(conflict);
        r.AddComponent<Collider2DComponent>(conflict);
        scene.FixedUpdate(kStep);
        Check(physics.GetBodyCount() == 1 && physics.HasBody(valid), "Invalid transform/configuration created 3D body");
        for (const auto entity : {scaled, invalid_number, invalid_shape, child, conflict})
        {
            Check(!physics.HasBody(entity) && !physics.GetDiagnostic(entity).empty(), "Rejected entity has no diagnostic");
            std::cout << "DIAGNOSTIC entity=" << entity << " message=" << physics.GetDiagnostic(entity) << '\n';
        }
        const auto diagnostics = physics.GetDiagnosticCount();
        const auto valid_y = TransformOf(scene, valid).GetLocalPosition().y;
        Tick(scene, 20);
        Check(physics.GetDiagnosticCount() == diagnostics, "Unchanged invalid input emitted repeated diagnostics");
        Check(TransformOf(scene, valid).GetLocalPosition().y < valid_y, "Invalid neighbors stopped legal body simulation");
        TransformOf(scene, scaled).SetLocalScale(Vector3f(1));
        scene.FixedUpdate(kStep);
        Check(physics.HasBody(scaled), "Repairing unsupported scale did not create body");
        TransformOf(scene, scaled).SetLocalScale(Vector3f(-1, 1, 1));
        scene.FixedUpdate(kStep);
        Check(!physics.HasBody(scaled), "Invalidating existing body's scale retained old body");
        r.SetComponentEnabled<Collider2DComponent>(conflict, false);
        r.SetComponentEnabled<RigidBody2DComponent>(conflict, false);
        scene.FixedUpdate(kStep);
        Check(physics.HasBody(conflict), "Disabled 2D physics still conflicts with 3D");
        r.SetComponentEnabled<Collider2DComponent>(conflict, true);
        r.SetComponentEnabled<RigidBody2DComponent>(conflict, true);
        scene.FixedUpdate(kStep);
        Check(!physics.HasBody(conflict), "Enabling 2D conflict did not remove existing 3D body");
        {
            Scene root_scene("PhysicsInvalidRoot", false);
            Start(root_scene, runtime);
            const auto attached = AddBox(root_scene, Vector3f(0, 4, 0), true, EPhysics3DMotion::kDynamic, Vector3f(0.5f), true);
            TransformOf(root_scene, root_scene.SceneRoot()).SetLocalPosition(Vector3f(1, 0, 0));
            root_scene.FixedUpdate(kStep);
            Check(!PhysicsOf(root_scene).HasBody(attached) && !PhysicsOf(root_scene).GetDiagnostic(attached).empty(),
                "Nonidentity explicit scene root was accepted");
            std::cout << "DIAGNOSTIC scene_root message=" << PhysicsOf(root_scene).GetDiagnostic(attached) << '\n';
        }
        std::cout << "METRIC invalid-transform deduplicated_count=" << diagnostics << '\n';
        {
            Scene input_scene("PhysicsInvalidInputs", false);
            Start(input_scene, runtime);
            auto &input_physics = PhysicsOf(input_scene);
            const float invalid_number = std::numeric_limits<float>::quiet_NaN();
            const std::array<Vector3f, 4> linear_inputs{Vector3f(invalid_number, 0, 0), Vector3f(501, 0, 0), Vector3f(0), Vector3f(0)};
            const std::array<Vector3f, 4> angular_inputs{Vector3f(0), Vector3f(0), Vector3f(0, invalid_number, 0), Vector3f(0, 48, 0)};
            for (size_t index = 0; index < linear_inputs.size(); ++index)
            {
                const auto entity = AddBox(input_scene, Vector3f(float(index) * 10, 10, 0));
                RigidOf(input_scene, entity)._gravity_scale = 0;
                RigidOf(input_scene, entity)._velocity = linear_inputs[index];
                RigidOf(input_scene, entity)._angular_velocity = angular_inputs[index];
                input_scene.FixedUpdate(kStep);
                Check(!input_physics.HasBody(entity) && !input_physics.GetDiagnostic(entity).empty(), "Invalid initial velocity published body");
                RigidOf(input_scene, entity)._velocity = RigidOf(input_scene, entity)._angular_velocity = Vector3f(0);
                input_scene.FixedUpdate(kStep);
                Check(input_physics.HasBody(entity) && input_physics.GetDiagnostic(entity).empty(), "Repairing initial velocity did not create body");
                RigidOf(input_scene, entity)._velocity = linear_inputs[index];
                RigidOf(input_scene, entity)._angular_velocity = angular_inputs[index];
                input_scene.FixedUpdate(kStep);
                Check(!input_physics.HasBody(entity) && !input_physics.GetDiagnostic(entity).empty(), "Invalid external velocity retained body");
                RigidOf(input_scene, entity)._velocity = RigidOf(input_scene, entity)._angular_velocity = Vector3f(0);
                input_scene.FixedUpdate(kStep);
                Check(input_physics.HasBody(entity), "Repairing external velocity did not recreate body");
            }
            const auto nonunit_rotation = AddBox(input_scene, Vector3f(50, 10, 0));
            TransformOf(input_scene, nonunit_rotation).SetLocalRotation(Quaternion(0, 0, 0, 2));
            input_scene.FixedUpdate(kStep);
            Check(!input_physics.HasBody(nonunit_rotation) && !input_physics.GetDiagnostic(nonunit_rotation).empty(),
                "Scene Transform silently normalized nonunit quaternion");
            TransformOf(input_scene, nonunit_rotation).SetLocalRotation(Quaternion());
            input_scene.FixedUpdate(kStep);
            Check(input_physics.HasBody(nonunit_rotation), "Repairing nonunit quaternion did not create body");
            std::cout << "METRIC invalid-inputs initial_velocity_rejections=4 external_velocity_rejections=4 nonunit_rotation_rejections=1\n";
        }
    }

    void EditPreview(Physics3DRuntime &runtime)
    {
        auto source = MakeRef<Scene>("PhysicsEditPreview", false);
        Scene &scene = *source;
        SceneMgr manager(&runtime);
        SceneManagerCleanup cleanup{manager};
        manager.OpenTemporaryScene(source);
        auto &r = scene.GetRegister();
        const auto entity = AddBox(scene, Vector3f(3, 4, 5), true, EPhysics3DMotion::kKinematic);
        const auto rotation = Quaternion::AngleAxis(90, Vector3f::kForward);
        TransformOf(scene, entity).SetLocalRotation(rotation);
        auto *collider = r.GetComponent<CCollider>(entity);
        collider->_center = Vector3f(0.25f, 0.5f, -0.75f);
        collider->_param = Vector3f(0.4f, 0.6f, 0.8f);
        manager.LateUpdate(0, 0); // No fixed step or explicit EnablePhysics3D: exercise the real edit-mode owner injection.
        auto &physics = PhysicsOf(scene);
        Physics3DBodyDesc applied;
        Require(physics.ReadBodyDescription(entity, applied), "Read applied Box preview");
        Check(applied._half_extents == collider->_param && applied._center == collider->_center, "Applied Box dimensions/center mismatch");
        const auto original_half_extents = applied._half_extents;
        collider->_param = Vector3f(0.9f);
        Require(physics.ReadBodyDescription(entity, applied), "Read before edit synchronization");
        Check(applied._half_extents == original_half_extents, "Read-only preview consumed pending component edit");
        TransformOf(scene, entity).SetLocalPosition(Vector3f(6, 7, 8));
        manager.LateUpdate(0, 0);
        Require(physics.ReadBodyDescription(entity, applied), "Read edited Kinematic pose without stepping");
        Check(Distance(applied._pose._position, Vector3f(6, 7, 8)) < 1.0e-5f && physics.GetStepCount() == 0,
            "Edit-mode Kinematic target did not update without simulation");
        const Vector3f local_axes[3] = {Vector3f::kRight, Vector3f::kUp, Vector3f::kForward};
        uint32_t ray_checks = 0;
        const auto check_ray = [&](const Vector3f &axis, float extent)
        {
            Require(physics.ReadBodyDescription(entity, applied), "Read geometry preview before SDK oracle");
            const auto center = applied._pose._position + applied._pose._rotation * applied._center;
            const auto direction = applied._pose._rotation * axis;
            Physics3DQueryFilter filter;
            filter._include_triggers = true;
            Physics3DQueryHit hit;
            Require(physics.Raycast(r, center + direction * (extent + 1), -direction, 2, filter, hit), "Ray at applied preview surface");
            Check(hit._hit && hit._entity == entity && std::abs(hit._distance - 1) < 1.0e-3f,
                "Preview dimensions/center/rotation disagree with actual SDK surface");
            ++ray_checks;
        };
        check_ray(Vector3f::kRight, 0.9f);
        collider->_type = EColliderType::kSphere;
        collider->_param = Vector3f(0.3f, 0, 0);
        collider->_is_trigger = true;
        physics.Synchronize(r);
        Require(physics.ReadBodyDescription(entity, applied), "Read Sphere sensor preview");
        Check(applied._shape == EPhysics3DShape::kSphere && applied._is_trigger, "Sensor preview lost shape/response state");
        check_ray(Vector3f::kUp, 0.3f);
        collider->_is_trigger = false;
        collider->_type = EColliderType::kCapsule;
        for (uint32_t axis = 0; axis != 3; ++axis)
        {
            collider->_param = Vector3f(0.3f, 1.2f, float(axis));
            physics.Synchronize(r);
            Require(physics.ReadBodyDescription(entity, applied), "Read Capsule preview");
            Check(applied._shape == EPhysics3DShape::kCapsule && uint32_t(applied._capsule_axis) == axis &&
                  std::abs(applied._cylinder_half_height - 0.6f) < 1.0e-6f, "Capsule axis/cylinder height conversion mismatch");
            check_ray(local_axes[axis], 0.9f);
        }
        collider->_param.y = 0;
        physics.Synchronize(r);
        check_ray(Vector3f::kRight, 0.3f);
        TransformOf(scene, entity).SetLocalScale(Vector3f(0));
        physics.Synchronize(r);
        Check(!physics.ReadBodyDescription(entity, applied) && !physics.GetDiagnostic(entity).empty(),
            "Invalid scaled collider still published normal preview geometry");
        TransformOf(scene, entity).SetLocalScale(Vector3f(1));
        physics.Synchronize(r);
        physics.SetSimulating(true);
        physics.SetPaused(true);
        const auto previous_position = TransformOf(scene, entity).GetLocalPosition();
        TransformOf(scene, entity).SetLocalPosition(Vector3f(9, 10, 11));
        physics.Synchronize(r);
        Require(physics.ReadBodyDescription(entity, applied), "Read paused Kinematic preview");
        Check(Distance(applied._pose._position, previous_position) < 1.0e-5f, "Paused Kinematic target moved collision pose before a step");
        std::cout << "METRIC edit-preview sdk_surface_rays=" << ray_checks << " position_tolerance=1e-5 surface_tolerance=1e-3 steps="
                  << physics.GetStepCount() << '\n';
    }

    void ScaleGeometry(Physics3DRuntime &runtime)
    {
        Scene scene("PhysicsScaleGeometry", false);
        scene.EnablePhysics3D(runtime);
        auto &r = scene.GetRegister();
        auto &physics = PhysicsOf(scene);
        const auto entity = AddBox(scene, Vector3f(3, 8, -4), false);
        const auto rotation = Quaternion::AngleAxis(90, Vector3f::kForward);
        TransformOf(scene, entity).SetLocalRotation(rotation);
        auto *collider = r.GetComponent<CCollider>(entity);
        collider->_center = Vector3f(0.25f, -0.5f, 0.75f);
        const Vector3f local_axes[3] = {Vector3f::kRight, Vector3f::kUp, Vector3f::kForward};
        uint32_t ray_checks = 0, shape_checks = 0;
        const auto check_shape = [&](EColliderType type, const Vector3f &param, const Vector3f &scale, const Vector3f &expected_extents,
                                     float expected_radius = 0, float expected_segment_half_height = 0)
        {
            collider->_type = type;
            collider->_param = param;
            TransformOf(scene, entity).SetLocalScale(scale);
            physics.Synchronize(r);
            Physics3DBodyDesc applied;
            Require(physics.ReadBodyDescription(entity, applied), "Read scaled applied shape");
            // Independent expected dimensions below are also used for SDK surface rays; never derive the oracle from applied config.
            const Vector3f expected_local_center(0.25f * scale.x, -0.5f * scale.y, 0.75f * scale.z);
            Check(Distance(applied._center, expected_local_center) < 1.0e-6f, "Scale did not affect collider center exactly once");
            if (type == EColliderType::kBox)
                Check(Distance(applied._half_extents, expected_extents) < 1.0e-6f, "Scaled Box dimensions mismatch");
            else
                Check(std::abs(applied._radius - expected_radius) < 1.0e-6f, "Scaled round-shape radius mismatch");
            if (type == EColliderType::kCapsule)
                Check(std::abs(applied._cylinder_half_height - expected_segment_half_height) < 1.0e-6f,
                    "Scaled Capsule segment height mismatch");
            const auto center = Vector3f(3, 8, -4) + rotation * expected_local_center;
            for (uint32_t axis = 0; axis < 3; ++axis)
            {
                for (float sign : {-1.0f, 1.0f})
                {
                    const auto direction = rotation * (local_axes[axis] * sign);
                    Physics3DQueryHit hit;
                    Require(physics.Raycast(r, center + direction * (expected_extents[axis] + 1), -direction, 2, {}, hit),
                        "Ray at independently expected scaled surface");
                    Check(hit._hit && hit._entity == entity && std::abs(hit._distance - 1) < kTolerance,
                        "Scaled center/dimensions/axis/rotation disagree with SDK collision surface");
                    ++ray_checks;
                }
            }
            Check(collider->_param == param && collider->_center == Vector3f(0.25f, -0.5f, 0.75f),
                "Synchronization overwrote authored local Collider parameters");
            Check(TransformOf(scene, entity).GetLocalScale() == scale && physics.GetStepCount() == 0,
                "Read-only scaled preview changed Transform scale or advanced simulation");
            ++shape_checks;
        };
        check_shape(EColliderType::kBox, Vector3f(0.4f, 0.6f, 0.8f), Vector3f(1), Vector3f(0.4f, 0.6f, 0.8f));
        check_shape(EColliderType::kBox, Vector3f(0.4f, 0.6f, 0.8f), Vector3f(0.5f), Vector3f(0.2f, 0.3f, 0.4f));
        check_shape(EColliderType::kBox, Vector3f(0.4f, 0.6f, 0.8f), Vector3f(2), Vector3f(0.8f, 1.2f, 1.6f));
        check_shape(EColliderType::kBox, Vector3f(0.4f, 0.6f, 0.8f), Vector3f(2, 3, 4), Vector3f(0.8f, 1.8f, 3.2f));
        check_shape(EColliderType::kSphere, Vector3f(0.3f, 0, 0), Vector3f(2), Vector3f(0.6f), 0.6f);
        check_shape(EColliderType::kSphere, Vector3f(0.3f, 0, 0), Vector3f(0.5f), Vector3f(0.15f), 0.15f);
        check_shape(EColliderType::kSphere, Vector3f(0.3f, 0, 0), Vector3f(2, 3, 4), Vector3f(1.2f), 1.2f);
        for (uint32_t axis = 0; axis < 3; ++axis)
        {
            Vector3f unit_extents(0.3f);
            unit_extents[axis] = 0.9f;
            check_shape(EColliderType::kCapsule, Vector3f(0.3f, 1.2f, float(axis)), Vector3f(1), unit_extents, 0.3f, 0.6f);
            Vector3f extents(0.6f);
            extents[axis] = 1.8f;
            check_shape(EColliderType::kCapsule, Vector3f(0.3f, 1.2f, float(axis)), Vector3f(2), extents, 0.6f, 1.2f);
        }
        check_shape(EColliderType::kCapsule, Vector3f(0.3f, 1.2f, 0), Vector3f(2, 3, 4), Vector3f(1.8f, 1.2f, 1.2f), 1.2f, 0.6f);
        check_shape(EColliderType::kCapsule, Vector3f(0.3f, 1.2f, 1), Vector3f(2, 3, 4), Vector3f(1.2f, 2.7f, 1.2f), 1.2f, 1.5f);
        check_shape(EColliderType::kCapsule, Vector3f(0.3f, 1.2f, 2), Vector3f(2, 3, 4), Vector3f(0.9f, 0.9f, 3.6f), 0.9f, 2.7f);
        check_shape(EColliderType::kCapsule, Vector3f(0.3f, 1.2f, 0), Vector3f(0.1f, 4, 3), Vector3f(1.2f), 1.2f, 0);
        check_shape(EColliderType::kCapsule, Vector3f(0.3f, 0, 1), Vector3f(2), Vector3f(0.6f), 0.6f, 0);
        check_shape(EColliderType::kCapsule, Vector3f(0.3f, 1.2f, 1), Vector3f(0.5f), Vector3f(0.15f, 0.45f, 0.15f), 0.15f, 0.3f);
        std::cout << "METRIC scale-geometry configurations=" << shape_checks << " sdk_surface_rays=" << ray_checks
                  << " surface_tolerance=1e-3 steps=" << physics.GetStepCount() << '\n';
    }

    void ScaleDynamics(Physics3DRuntime &runtime)
    {
        Scene scene("PhysicsScaleDynamics", false);
        Start(scene, runtime);
        auto &r = scene.GetRegister();
        auto &physics = PhysicsOf(scene);
        const auto unit = AddBox(scene, Vector3f(-10, 10, 0));
        const auto scaled = AddBox(scene, Vector3f(10, 10, 0));
        for (auto entity : {unit, scaled})
        {
            RigidOf(scene, entity)._gravity_scale = 0;
            RigidOf(scene, entity)._mass = 2;
        }
        TransformOf(scene, scaled).SetLocalScale(Vector3f(2));
        physics.Synchronize(r);
        for (auto entity : {unit, scaled})
            Require(physics.AddForce(r, entity, Vector3f(6, 0, 0), Vector3f(0, 0, 1)), "Force/torque on scaled mass");
        scene.FixedUpdate(kStep);
        Vector3f unit_linear, unit_angular, scaled_linear, scaled_angular;
        Require(physics.GetVelocity(r, unit, unit_linear, unit_angular), "Unit body velocity");
        Require(physics.GetVelocity(r, scaled, scaled_linear, scaled_angular), "Scaled body velocity");
        const float expected_linear = DampedVelocity(0, 6, kStep, 2);
        const float expected_unit_angular = DampedVelocity(0, 1, kStep, 1.0f / 3.0f); // Izz = m * (hx^2 + hy^2) / 3.
        Check(std::abs(unit_linear.x - expected_linear) < 1.0e-5f && Distance(unit_linear, scaled_linear) < 1.0e-5f,
            "Scale changed configured total mass or force response");
        Check(std::abs(unit_angular.z - expected_unit_angular) < 1.0e-5f &&
              std::abs(scaled_angular.z - expected_unit_angular * 0.25f) < 1.0e-5f, "Scaled shape inertia did not grow quadratically");
        const auto position = TransformOf(scene, scaled).GetLocalPosition();
        const auto rotation = TransformOf(scene, scaled).GetLocalRotation();
        TransformOf(scene, scaled).SetLocalScale(Vector3f(3));
        physics.SetPaused(true);
        physics.Synchronize(r);
        Vector3f rebuilt_linear, rebuilt_angular;
        Require(physics.GetVelocity(r, scaled, rebuilt_linear, rebuilt_angular), "Velocity after scale rebuild");
        Check(Distance(rebuilt_linear, scaled_linear) < 1.0e-6f && Distance(rebuilt_angular, scaled_angular) < 1.0e-6f,
            "Same-motion scale rebuild lost current velocities");
        Check(TransformOf(scene, scaled).GetLocalPosition() == position && TransformOf(scene, scaled).GetLocalRotation() == rotation,
            "Scale rebuild changed body origin pose");
        Check(r.GetComponent<CCollider>(scaled)->_param == Vector3f(0.5f) && RigidOf(scene, scaled)._mass == 2,
            "Scale rebuild overwrote authored dimensions/mass");
        Require(physics.SetVelocity(r, scaled, Vector3f(0), Vector3f(0)), "Clear rebuilt-body velocity");
        Require(physics.AddForce(r, scaled, Vector3f(6, 0, 0), Vector3f(0, 0, 1)), "Force/torque after scale rebuild");
        physics.SetPaused(false);
        scene.FixedUpdate(kStep);
        Require(physics.GetVelocity(r, scaled, rebuilt_linear, rebuilt_angular), "Rebuilt shape response");
        Check(std::abs(rebuilt_linear.x - expected_linear) < 1.0e-5f &&
              std::abs(rebuilt_angular.z - expected_unit_angular / 9) < 1.0e-5f, "Scale edit did not recalculate inertia at configured mass");
        Check(TransformOf(scene, scaled).GetLocalScale() == Vector3f(3), "Dynamic writeback erased authored scale");
        std::cout << "METRIC scale-dynamics unit_angular=" << unit_angular.z << " scale2_angular=" << scaled_angular.z
                  << " scale3_angular=" << rebuilt_angular.z << " mass=2 velocity_tolerance=1e-5\n";
    }

    void ScaleInvalid(Physics3DRuntime &runtime)
    {
        Scene scene("PhysicsScaleInvalid", false);
        scene.EnablePhysics3D(runtime);
        auto &r = scene.GetRegister();
        auto &physics = PhysicsOf(scene);
        const auto entity = AddBox(scene, Vector3f(0), false);
        auto *collider = r.GetComponent<CCollider>(entity);
        uint32_t rejection_checks = 0;
        const auto check_rejection = [&](const Vector3f &scale)
        {
            TransformOf(scene, entity).SetLocalScale(scale);
            physics.Synchronize(r);
            Check(!physics.HasBody(entity) && !physics.GetDiagnostic(entity).empty(), "Invalid scale/dimensions retained collision body");
            const auto diagnostic_count = physics.GetDiagnosticCount();
            physics.Synchronize(r);
            Check(physics.GetDiagnosticCount() == diagnostic_count, "Unchanged invalid scale repeated diagnostic");
            ++rejection_checks;
        };
        const auto repair = [&]
        {
            collider->_type = EColliderType::kBox;
            collider->_param = Vector3f(0.5f);
            collider->_center = Vector3f(0);
            TransformOf(scene, entity).SetLocalScale(Vector3f(2, 3, 4));
            physics.Synchronize(r);
            Check(physics.HasBody(entity) && physics.GetDiagnostic(entity).empty(), "Repair did not recreate scaled body/clear diagnostic");
        };
        repair();
        for (uint32_t axis = 0; axis < 3; ++axis)
        {
            for (float invalid : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
            {
                Vector3f scale(1);
                scale[axis] = invalid;
                check_rejection(scale);
                repair();
            }
        }
        check_rejection(Vector3f(1.0e-5f)); // Effective Box half extent below the World lower bound.
        repair();
        check_rejection(Vector3f(std::numeric_limits<float>::max())); // Finite scale, out-of-range effective dimensions.
        repair();
        collider->_center = Vector3f(6000, 0, 0);
        check_rejection(Vector3f(2));
        repair();
        collider->_type = EColliderType::kSphere;
        collider->_param = Vector3f(6000, 0, 0);
        check_rejection(Vector3f(2, 1, 1));
        repair();
        collider->_type = EColliderType::kCapsule;
        collider->_param = Vector3f(1, 12000, 1);
        check_rejection(Vector3f(1, 2, 1));
        repair();
        collider->_param = Vector3f(-1, 0.5f, 0.5f);
        check_rejection(Vector3f(2));
        repair();
        collider->_type = EColliderType::kCapsule;
        collider->_param = Vector3f(1, -1, 1); // A positive final total height must not conceal an invalid authored segment.
        check_rejection(Vector3f(1));
        repair();
        std::cout << "METRIC scale-invalid rejections=" << rejection_checks << " repair=PASS diagnostic_dedup=PASS\n";
    }

    void Authoring(Physics3DRuntime &runtime)
    {
        Scene scene("Authoring", false);
        auto &r = scene.GetRegister();
        const Entity entity = scene.AddObject("OffCenterMesh", Guid::Generate(), false);
        TransformOf(scene, entity).SetLocalScale(Vector3f(2, 3, 4));
        const Vector3f minimum(-3, -1, 2), maximum(1, 5, 4);
        const auto revision = scene.EditRevision();
        Physics3DAuthoringConfiguration candidate;
        candidate._collider._layer = 7;
        candidate._collider._friction = 0.8f;
        Physics3DConfigurationDiagnostic diagnostic;
        Physics3DBodyDesc proposed;
        for (auto shape : {EColliderType::kBox, EColliderType::kSphere, EColliderType::kCapsule})
        {
            Require(Physics3DAuthoring::FitCollider(minimum, maximum, shape, 0.1f, -1, candidate._collider), "Fit local bounds");
            Check(candidate._collider._center == Vector3f(-1, 2, 3), "Fit center must use local bounds");
            Check(candidate._collider._layer == 7 && candidate._collider._friction == 0.8f, "Fit changed unrelated configuration");
            // Independent corner oracle: point-to-axis-segment distance for the conservative capsule.
            for (int corner = 0; corner < 8; ++corner)
            {
                Vector3f point;
                for (int component = 0; component < 3; ++component)
                    point[component] = ((corner & (1 << component)) ? maximum[component] : minimum[component]) - candidate._collider._center[component];
                if (shape == EColliderType::kBox)
                {
                    for (int component = 0; component < 3; ++component)
                        Check(std::abs(point[component]) <= candidate._collider._param[component], "Box lost a bounds corner");
                }
                else
                {
                    if (shape == EColliderType::kCapsule)
                    {
                        const int axis = int(candidate._collider._param.z);
                        point[axis] -= std::clamp(point[axis], -candidate._collider._param.y * 0.5f, candidate._collider._param.y * 0.5f);
                    }
                    Check(Distance(point, Vector3f(0)) <= candidate._collider._param.x + kTolerance, "Round fit lost a bounds corner");
                }
            }
            Require(Physics3DAuthoring::Describe(r, entity, scene.SceneRoot(), proposed, diagnostic, &candidate), "Describe fit candidate");
            Check(proposed._center == Vector3f(-2, 6, 12), "Fit center was scaled twice");
            if (shape == EColliderType::kBox)
                Check(Distance(proposed._half_extents, Vector3f(4.2f, 9.3f, 4.4f)) < kTolerance, "Box applied scale mismatch");
            if (shape == EColliderType::kSphere)
                Check(std::abs(proposed._radius - std::sqrt(2.1f * 2.1f + 3.1f * 3.1f + 1.1f * 1.1f) * 4) < kTolerance,
                      "Sphere applied scale mismatch");
            if (shape == EColliderType::kCapsule)
            {
                Check(candidate._collider._param.y == 6.2f && candidate._collider._param.z == 1, "Capsule axis/segment mismatch");
                const float radius = std::sqrt(2.1f * 2.1f + 1.1f * 1.1f);
                Check(std::abs(proposed._radius - radius * 4) < kTolerance, "Capsule radial scale mismatch");
                Check(std::abs(proposed._cylinder_half_height - ((3.1f + radius) * 3 - radius * 4)) < kTolerance,
                      "Capsule cylinder scale mismatch");
            }
            Check(!r.HasComponent<CCollider>(entity) && scene.EditRevision() == revision && runtime.GetWorldCount() == 0,
                  "Preview mutated ECS/revision or allocated a World");
            r.AddComponent<CCollider>(entity) = candidate._collider;
            scene.EnablePhysics3D(runtime);
            PhysicsOf(scene).Synchronize(r);
            Physics3DBodyDesc applied;
            Require(PhysicsOf(scene).ReadBodyDescription(entity, applied), "Read actual applied fit");
            Check(applied._center == proposed._center && applied._half_extents == proposed._half_extents && applied._radius == proposed._radius &&
                  applied._cylinder_half_height == proposed._cylinder_half_height, "Preview differs from actual native applied geometry");
            PhysicsOf(scene).Clear(r);
            r.RemoveComponent<CCollider>(entity);
        }
        const auto original = candidate._collider;
        for (float invalid : {-1.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
        {
            Check(!Physics3DAuthoring::FitCollider(minimum, maximum, EColliderType::kBox, invalid, -1, candidate._collider), "Invalid padding accepted");
            Check(candidate._collider._param == original._param && candidate._collider._center == original._center, "Failed fit modified configuration");
        }
        Check(!Physics3DAuthoring::FitCollider(maximum, minimum, EColliderType::kBox, 0, -1, candidate._collider), "Inverted bounds accepted");
        Check(!Physics3DAuthoring::FitCollider(minimum, minimum, EColliderType::kBox, 0, -1, candidate._collider), "Empty bounds accepted");
        Check(!Physics3DAuthoring::FitCollider(Vector3f(0), Vector3f(1e30f), EColliderType::kSphere, 0, -1, candidate._collider), "Overflow bounds accepted");
        for (int axis = 0; axis < 3; ++axis)
        {
            Require(Physics3DAuthoring::FitCollider(minimum, maximum, EColliderType::kCapsule, 0, axis, candidate._collider), "Explicit capsule axis");
            Check(candidate._collider._param.z == axis, "Explicit capsule axis ignored");
        }
        Require(Physics3DAuthoring::FitCollider(Vector3f(0), Vector3f(1, 0, 1), EColliderType::kBox, 0, -1, candidate._collider), "Flat bounds");
        Check(candidate._collider._param.y == 0.0001f, "Flat bounds minimum dimension mismatch");
        const auto reject = [&](const char *code)
        {
            proposed._mass = 123;
            Check(!Physics3DAuthoring::Describe(r, entity, scene.SceneRoot(), proposed, diagnostic, &candidate), "Invalid candidate accepted");
            Check(diagnostic._code == code && !diagnostic._suggestion.empty(), "Structured diagnostic mismatch: " + diagnostic._code);
            Check(proposed._mass == 123 && !PhysicsOf(scene).HasBody(entity), "Failed preview published partial output/body");
        };
        TransformOf(scene, entity).SetLocalScale(Vector3f(-1, 1, 1));
        reject("invalid_scale");
        TransformOf(scene, entity).SetLocalScale(Vector3f(1));
        r.AddComponent<Collider2DComponent>(entity);
        reject("dimension_conflict");
        r.RemoveComponent<Collider2DComponent>(entity);
        r.AddComponent<CCollider>(entity);
        r.SetComponentEnabled<CCollider>(entity, false);
        reject("disabled");
        r.SetComponentEnabled<CCollider>(entity, true);
        const auto parent = scene.AddObject("Parent", Guid::Generate(), false);
        Require(Physics3DResult{scene.Reparent(entity, parent, false) ? EPhysics3DError::kNone : EPhysics3DError::kInvalidState, ""}, "Parent test setup");
        reject("unsupported_parent");
        scene.Detach(entity, false);
        candidate._has_rigidbody = true;
        candidate._rigidbody._mass = 0;
        candidate._rigidbody._motion = EPhysics3DMotion::kDynamic;
        reject("invalid_body_description");
        candidate._rigidbody._motion = EPhysics3DMotion::kStatic;
        Require(Physics3DAuthoring::Describe(r, entity, scene.SceneRoot(), proposed, diagnostic, &candidate), "Final cross-field Static+zero mass");
        Check(diagnostic._code.empty(), "Successful describe retained a previous diagnostic");
        std::cout << "METRIC authoring local_corner_oracle=PASS native_applied=PASS preview_no_world=PASS structured_diagnostics=PASS\n";
    }

    void Physics2DRegression()
    {
        Scene scene("Physics2DRegression", false);
        auto &r = scene.GetRegister();
        const auto entity = scene.AddObject("Box2D", Guid::Generate(), false);
        TransformOf(scene, entity).SetLocalPosition(Vector3f(0, 10, 0));
        r.AddComponent<RigidBody2DComponent>(entity);
        r.AddComponent<Collider2DComponent>(entity)._shapes.emplace_back();
        Physics2DWorld world;
        world.Initialize();
        Check(world.IsInitialized(), "Box2D initialization regressed");
        world.CreateBody(r, entity);
        Check(world.IsValidBody(entity), "Box2D body creation regressed");
        for (uint32_t step = 0; step < 60; ++step) world.Step(kStep);
        world.SyncTransforms(r);
        const float y = world.GetPosition(entity).y;
        Check(y > 4 && y < 6, "Box2D free fall regressed");
        Check(std::abs(TransformOf(scene, entity).GetLocalPosition().y - y) < kTolerance, "Box2D Transform sync regressed");
        world.DestroyBody(entity);
        Check(!world.IsValidBody(entity), "Box2D deletion regressed");
        world.Shutdown();
        std::cout << "METRIC physics2d y_after_60_steps=" << y << '\n';
    }
}

int main(int argc, char **argv)
{
    std::cout << std::unitbuf << std::setprecision(9);
    const String selected = argc > 1 ? argv[1] : "all";
    if (selected != "all" && selected != "lifecycle" && selected != "entity-reuse" && selected != "fixed-step" &&
        selected != "mode-restore" && selected != "invalid-transform" && selected != "physics2d" && selected != "edit-preview" &&
        selected != "scale" && selected != "authoring")
    {
        std::cerr << "Usage: Physics3DSceneSmoke [all|lifecycle|entity-reuse|fixed-step|mode-restore|invalid-transform|"
                     "physics2d|edit-preview|scale|authoring]\n";
        return 2;
    }
    // The runner selects an F:/AiluEngine/TestArtifacts task directory as its working directory before LogMgr creates its log.
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int result = 0;
    try
    {
        AssetSystem resources; // Scene dirty tracking needs the existing facade, without loading assets or a renderer.
        Physics3DRuntime runtime;
        Require(runtime.Initialize(), "Physics runtime Initialize");
        const auto run = [&](const char *name, const std::function<void()> &test)
        {
            if (selected == "all" || selected == name)
            {
                Run(name, test);
                Check(runtime.GetWorldCount() == 0, String(name) + ": scene world leaked after test scope");
                Check(Physics3DRuntime::GetSdkErrorCount() == 0, String(name) + ": SDK reported an error");
            }
        };
        run("lifecycle", [&] { Lifecycle(runtime); });
        run("entity-reuse", [&] { EntityReuse(runtime); });
        run("fixed-step", [&] { FixedStep(runtime); });
        run("mode-restore", [&] { ModeRestore(runtime); });
        run("invalid-transform", [&] { InvalidTransform(runtime); });
        run("physics2d", Physics2DRegression);
        run("authoring", [&] { Authoring(runtime); });
        run("edit-preview", [&] { EditPreview(runtime); });
        run("scale", [&] { ScaleGeometry(runtime); ScaleDynamics(runtime); ScaleInvalid(runtime); });
        Require(runtime.Shutdown(), "Physics runtime Shutdown");
        Check(Physics3DRuntime::GetLiveSdkAllocationCount() == 0, "SDK allocation leak after all scenes were destroyed");
        std::cout << "ZERO worlds=" << runtime.GetWorldCount() << " allocations=" << Physics3DRuntime::GetLiveSdkAllocationCount()
                  << " sdk_errors=" << Physics3DRuntime::GetSdkErrorCount() << '\n';
        std::cout << "PASS selected=" << selected << " groups=" << s_passed_cases << '\n';
    }
    catch (const std::exception &exception)
    {
        std::cerr << "FAIL selected=" << selected << " message=" << exception.what() << '\n';
        result = 1;
    }
    TimeMgr::s_time_scale = 1;
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
