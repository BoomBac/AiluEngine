#include "Framework/Common/Allocator.hpp"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Physics/3D/Physics3D.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <vector>

namespace
{
    using namespace Ailu;
    using namespace Ailu::ECS;
    using namespace Ailu::SceneManagement;
    constexpr float kStep = 1.0f / 60.0f;
    constexpr float kTolerance = 1.0e-4f;
    uint32_t s_passed_cases = 0;

    void Check(bool condition, const std::string &message)
    {
        if (!condition) throw std::runtime_error(message);
    }
    void Require(const Physics3DResult &result, const std::string &operation)
    {
        Check(bool(result), operation + ": error=" + std::to_string(unsigned(result._error)) + " " + result._message);
    }
    void Error(const Physics3DResult &result, EPhysics3DError expected, const char *operation)
    {
        Check(result._error == expected && !result._message.empty(), std::string(operation) + ": wrong/missing diagnostic " + result._message);
    }
    float Distance(const Vector3f &first, const Vector3f &second)
    {
        const double x = double(first.x) - second.x, y = double(first.y) - second.y, z = double(first.z) - second.z;
        return float(std::sqrt(x * x + y * y + z * z));
    }
    float Damped(float velocity) { return velocity * (1.0f - 0.05f * kStep); }
    void Near(float actual, float expected, float tolerance, const char *label)
    {
        Check(std::abs(actual - expected) <= tolerance, std::string(label) + ": actual=" + std::to_string(actual) +
            " expected=" + std::to_string(expected));
    }
    Physics3DBodyHandle Add(Physics3DWorld &world, const Physics3DBodyDesc &desc)
    {
        Physics3DBodyHandle handle;
        Require(world.CreateBody(desc, handle), "CreateBody");
        return handle;
    }
    void Initialize(Physics3DWorld &world, Physics3DRuntime &runtime, const Vector3f &gravity = Vector3f(0))
    {
        Physics3DWorldDesc desc;
        desc._gravity = gravity;
        Require(world.Initialize(runtime, desc), "World Initialize");
    }
    Vector3f Velocity(Physics3DWorld &world, Physics3DBodyHandle body)
    {
        Vector3f linear, angular;
        Require(world.ReadVelocity(body, linear, angular), "ReadVelocity");
        return linear;
    }
    std::vector<Physics3DContactEvent> Events(Physics3DWorld &world)
    {
        std::vector<Physics3DContactEvent> result;
        Require(world.DrainEvents(result), "DrainEvents");
        for (size_t index = 0; index < result.size(); ++index)
        {
            const auto &event = result[index];
            Check(event._entity_a < event._entity_b, "Pair is not in full-Entity canonical order");
            Check(event._world_epoch != 0, "Contact event has no world epoch");
            if (index > 0)
            {
                const auto &previous = result[index - 1];
                Check(previous._entity_a < event._entity_a || (previous._entity_a == event._entity_a && previous._entity_b <= event._entity_b),
                    "Events are not stably sorted by full Entity pair");
            }
        }
        return result;
    }
    void Count(const std::vector<Physics3DContactEvent> &events, std::array<uint32_t, 3> &counts)
    {
        for (const auto &event : events)
        {
            const auto index = event._type == EPhysics3DContactType::kBegin ? 0u : event._type == EPhysics3DContactType::kStay ? 1u : 2u;
            ++counts[index];
        }
    }

    void WorldControl(Physics3DRuntime &runtime)
    {
        Physics3DWorld world;
        Initialize(world, runtime);
        Physics3DBodyDesc desc;
        desc._motion = EPhysics3DMotion::kDynamic;
        desc._mass = 2;
        desc._user_data = 1;
        desc._linear_damping = desc._angular_damping = 0;
        const auto body = Add(world, desc);
        Require(world.AddImpulse(body, Vector3f(2, 0, 0)), "Impulse 2 N*s");
        Near(Velocity(world, body).x, 1, kTolerance, "Impulse/mass");
        Require(world.Step(kStep), "Impulse step");
        Near(Velocity(world, body).x, 1, kTolerance, "Impulse did not repeat");
        Require(world.SetVelocity(body, Vector3f(0), Vector3f(0)), "Reset velocity");
        Require(world.AddForce(body, Vector3f(120, 0, 0), Vector3f(0)), "One step force 120 N");
        Require(world.Step(kStep), "Force step");
        const float force_velocity = Velocity(world, body).x;
        Near(force_velocity, 1, kTolerance, "Force dt/mass");
        Require(world.Step(kStep), "Force consumption next step");
        Near(Velocity(world, body).x, 1, kTolerance, "Force repeated after consumption");
        Require(world.AddForce(body, Vector3f(0), Vector3f(0, 12, 0)), "Torque 12 N*m");
        Require(world.Step(kStep), "Torque step");
        Vector3f linear, angular;
        Require(world.ReadVelocity(body, linear, angular), "Torque readback");
        // A 2 kg cube of edge 1 m has I_y = m * (1^2 + 1^2) / 12 = 1/3 kg*m^2.
        Near(angular.y, 0.6f, 2.0e-4f, "Torque / geometric inertia");
        Require(world.Wake(body), "Wake Dynamic");
        bool sleeping = true;
        Require(world.IsSleeping(body, sleeping), "Awake readback");
        Check(!sleeping, "Wake left body asleep");
        Physics3DBodyDesc fixed;
        fixed._user_data = 2;
        fixed._pose._position = Vector3f(10, 0, 0);
        const auto static_body = Add(world, fixed);
        Check(!world.AddImpulse(static_body, Vector3f(2, 0, 0)), "Static accepted impulse");
        Check(!world.AddForce(static_body, Vector3f(2, 0, 0), Vector3f(0)), "Static accepted force");
        Error(world.AddImpulse(body, Vector3f(std::numeric_limits<float>::quiet_NaN(), 0, 0)), EPhysics3DError::kInvalidArgument,
            "Nonfinite impulse");
        Require(world.DestroyBody(body), "Destroy control body");
        Error(world.AddImpulse(body, Vector3f(1, 0, 0)), EPhysics3DError::kInvalidHandle, "Stale impulse");
        std::cout << "NUMERIC control mass_kg=2 impulse_ns=2 force_n=120 dt=" << kStep << " force_vx=" << force_velocity
                  << " torque_y_rad_s=" << angular.y << " damping=0\n";
    }

    void WorldQueries(Physics3DRuntime &runtime)
    {
        Physics3DWorld world;
        Initialize(world, runtime);
        Physics3DBodyDesc desc;
        desc._user_data = (uint64_t(2) << 32) | 9;
        desc._layer = 3;
        const auto body = Add(world, desc);
        Physics3DQueryFilter filter;
        Physics3DQueryHit hit;
        Require(world.Raycast(Vector3f(-2, 0, 0), Vector3f(7, 0, 0), 5, filter, hit), "Known raycast");
        Check(hit._hit && hit._entity == desc._user_data, "Ray nearest entity mismatch");
        Near(hit._distance, 1.5f, kTolerance, "Ray distance");
        Check(Distance(hit._point, Vector3f(-0.5f, 0, 0)) <= kTolerance && Distance(hit._normal, Vector3f(-1, 0, 0)) <= kTolerance,
            "Ray surface point/normal mismatch");
        Require(world.SphereCast(Vector3f(-2, 0, 0), 0.25f, Vector3f(5, 0, 0), 5, filter, hit), "Known sphere cast");
        Check(hit._hit && !hit._initial_overlap && hit._entity == desc._user_data, "Sphere cast nearest entity/initial mismatch");
        Near(hit._distance, 1.25f, 2.0e-4f, "Sphere cast distance");
        Check(Distance(hit._normal, Vector3f(-1, 0, 0)) <= 2.0e-4f, "Sphere cast surface normal mismatch");
        Require(world.SphereCast(Vector3f(0), 0.25f, Vector3f(1, 0, 0), 5, filter, hit), "Initial sphere overlap");
        Check(hit._hit && hit._initial_overlap && hit._distance == 0 && hit._normal == Vector3f(0), "Initial overlap contract mismatch");
        Require(world.Raycast(Vector3f(0), Vector3f(1, 0, 0), 5, filter, hit), "Inside ray");
        Check(hit._hit && hit._distance == 0 && hit._normal == Vector3f(0), "Inside ray contract mismatch");
        Require(world.Raycast(Vector3f(-2, 3, 0), Vector3f(1, 0, 0), 5, filter, hit), "Legal miss");
        Check(!hit._hit, "Legal miss returned hit");
        filter._layer_mask = 0;
        Require(world.Raycast(Vector3f(-2, 0, 0), Vector3f(1, 0, 0), 5, filter, hit), "Mask zero");
        Check(!hit._hit, "Mask zero returned hit");
        filter._layer_mask = 1u << 2;
        Require(world.Raycast(Vector3f(-2, 0, 0), Vector3f(1, 0, 0), 5, filter, hit), "Mask rejected layer");
        Check(!hit._hit, "Query accepted wrong layer");
        filter._layer_mask = 1u << 3;
        filter._exclude_entity = desc._user_data;
        Require(world.Raycast(Vector3f(-2, 0, 0), Vector3f(1, 0, 0), 5, filter, hit), "Self exclusion");
        Check(!hit._hit, "Query self exclusion lost full generation");
        filter._exclude_entity = (uint64_t(1) << 32) | 9;
        Require(world.Raycast(Vector3f(-2, 0, 0), Vector3f(1, 0, 0), 5, filter, hit), "Other generation exclusion");
        Check(hit._hit, "Self exclusion compared index without generation");
        filter = {};
        Error(world.Raycast(Vector3f(-2, 0, 0), Vector3f(0), 5, filter, hit), EPhysics3DError::kInvalidArgument, "Zero ray direction");
        Error(world.Raycast(Vector3f(-2, 0, 0), Vector3f(1, 0, 0), -1, filter, hit), EPhysics3DError::kInvalidArgument, "Negative ray length");
        Error(world.Raycast(Vector3f(std::numeric_limits<float>::infinity(), 0, 0), Vector3f(1, 0, 0), 5, filter, hit),
            EPhysics3DError::kInvalidArgument, "Nonfinite ray origin");
        Error(world.SphereCast(Vector3f(-2, 0, 0), -0.25f, Vector3f(1, 0, 0), 5, filter, hit),
            EPhysics3DError::kInvalidArgument, "Negative cast radius");
        Physics3DPose overlap;
        std::vector<uint64_t> overlaps;
        Error(world.OverlapBox(overlap, Vector3f(-1, 1, 1), filter, overlaps), EPhysics3DError::kInvalidArgument, "Negative overlap half extent");
        desc._user_data = 10;
        const auto tie_body = Add(world, desc);
        Require(world.Raycast(Vector3f(-2, 0, 0), Vector3f(1, 0, 0), 5, filter, hit), "Distance tie");
        Check(hit._hit && hit._entity == 10, "Nearest distance tie not resolved by full Entity");
        Require(world.SphereCast(Vector3f(-2, 0, 0), 0.25f, Vector3f(1, 0, 0), 5, filter, hit), "Sphere distance tie");
        Check(hit._hit && hit._entity == 10, "Sphere distance tie not resolved by Entity");
        Require(world.OverlapBox(overlap, Vector3f(1), filter, overlaps), "Known overlap");
        Check(overlaps.size() == 2 && overlaps[0] == 10 && overlaps[1] == ((uint64_t(2) << 32) | 9),
            "Overlap is not unique and sorted by full Entity");
        Require(world.DestroyBody(tie_body), "Remove tie body");
        Require(world.DestroyBody(body), "Remove query body");
        desc._user_data = 11;
        desc._is_trigger = true;
        Add(world, desc);
        Require(world.Raycast(Vector3f(-2, 0, 0), Vector3f(1, 0, 0), 5, filter, hit), "Default trigger exclusion");
        Check(!hit._hit, "Default query included trigger");
        filter._include_triggers = true;
        Require(world.Raycast(Vector3f(-2, 0, 0), Vector3f(1, 0, 0), 5, filter, hit), "Explicit trigger inclusion");
        Check(hit._hit && hit._entity == 11, "Explicit query omitted trigger");
        std::cout << "NUMERIC query ray_distance=1.5 sphere_distance=1.25 inside_distance=0 initial_overlap=1 sorted_entities=2\n";
    }

    void WorldFilters(Physics3DRuntime &runtime)
    {
        Physics3DWorld world;
        Initialize(world, runtime);
        Physics3DBodyDesc sensor;
        sensor._is_trigger = true;
        sensor._user_data = 20;
        sensor._layer = 3;
        sensor._mask = 1u << 4;
        Add(world, sensor);
        Physics3DBodyDesc moving;
        moving._motion = EPhysics3DMotion::kDynamic;
        moving._user_data = 30;
        moving._layer = 4;
        moving._mask = 1u << 3;
        auto body = Add(world, moving);
        Require(world.Step(kStep), "Filtered sensor initial step");
        auto events = Events(world);
        Check(events.size() == 1 && events[0]._type == EPhysics3DContactType::kBegin && events[0]._is_trigger, "Accepted pair has no single Begin");
        Require(world.SetLayerCollision(4, 3, false), "Disable reversed matrix entry");
        Require(world.Step(kStep), "Disabled matrix refresh");
        events = Events(world);
        Check(events.size() == 1 && events[0]._type == EPhysics3DContactType::kEnd, "Matrix disable did not end existing pair next step");
        Require(world.Step(kStep), "Disabled matrix remains off");
        Check(Events(world).empty(), "Disabled matrix retained contact");
        Require(world.SetLayerCollision(3, 4, true), "Re-enable symmetric matrix");
        Require(world.Step(kStep), "Enabled matrix refresh");
        events = Events(world);
        Check(events.size() == 1 && events[0]._type == EPhysics3DContactType::kBegin, "Matrix enable did not refresh sleeping pair");
        Require(world.DestroyBody(body), "Remove filtered Dynamic");
        Events(world);
        moving._user_data = 31;
        moving._mask = 0;
        body = Add(world, moving);
        Require(world.Step(kStep), "One-sided mask rejects");
        Check(Events(world).empty(), "Pair ignored Dynamic mask");
        // Query masks are independent from the body's simulation mask.
        Physics3DQueryFilter query;
        query._layer_mask = 1u << 4;
        Physics3DQueryHit hit;
        Require(world.Raycast(Vector3f(-2, 0, 0), Vector3f(1, 0, 0), 5, query, hit), "Query independent from pair mask");
        Check(hit._hit && hit._entity == 31, "Query incorrectly used simulation mask");
        Require(world.DestroyBody(body), "Remove zero-mask Dynamic");
        moving._user_data = 32;
        moving._layer = 5;
        moving._mask = 1u << 3;
        Add(world, moving);
        Require(world.Step(kStep), "One-sided sensor mask rejects");
        Check(Events(world).empty(), "Pair ignored Static sensor mask");
        Error(world.SetLayerCollision(32, 0, true), EPhysics3DError::kInvalidArgument, "Out of range layer");
        std::cout << "NUMERIC filter symmetric_matrix_refresh=2 one_sided_mask_rejections=2 query_mask_independent=1\n";
    }

    void WorldEvents(Physics3DRuntime &runtime)
    {
        {
            Physics3DWorld world, control;
            Initialize(world, runtime);
            Initialize(control, runtime);
            Physics3DBodyDesc sensor;
            sensor._is_trigger = true;
            sensor._user_data = 1;
            Add(world, sensor);
            Physics3DBodyDesc moving;
            moving._motion = EPhysics3DMotion::kDynamic;
            moving._shape = EPhysics3DShape::kSphere;
            moving._radius = 0.2f;
            moving._pose._position = Vector3f(-2, 0, 0);
            moving._user_data = 2;
            const auto body = Add(world, moving), reference = Add(control, moving);
            Require(world.SetVelocity(body, Vector3f(4, 0, 0), Vector3f(0)), "Trigger entry velocity");
            Require(control.SetVelocity(reference, Vector3f(4, 0, 0), Vector3f(0)), "Control velocity");
            std::array<uint32_t, 3> counts{};
            float max_velocity_error = 0;
            for (uint32_t step = 0; step < 150; ++step)
            {
                Require(world.Step(kStep), "Trigger traversal step");
                Require(control.Step(kStep), "Free traversal step");
                const auto events = Events(world);
                Check(events.size() <= 1, "One pair emitted duplicate events in one step");
                for (const auto &event : events) Check(event._is_trigger, "Trigger event marked solid");
                Count(events, counts);
                max_velocity_error = std::max(max_velocity_error, Distance(Velocity(world, body), Velocity(control, reference)));
            }
            Check(counts[0] == 1 && counts[1] > 0 && counts[2] == 1, "Trigger traversal Begin/Stay/End count mismatch");
            Check(max_velocity_error <= kTolerance, "Sensor changed Dynamic no-gravity velocity");
            std::cout << "NUMERIC trigger begin=" << counts[0] << " stay=" << counts[1] << " end=" << counts[2]
                      << " free_velocity_max_error=" << max_velocity_error << '\n';
        }
        {
            Physics3DWorld world;
            Initialize(world, runtime, Vector3f(0, -9.8f, 0));
            Physics3DBodyDesc floor;
            floor._user_data = 10;
            floor._pose._position = Vector3f(0, -0.5f, 0);
            floor._half_extents = Vector3f(5, 0.5f, 5);
            Add(world, floor);
            Physics3DBodyDesc moving;
            moving._user_data = 20;
            moving._motion = EPhysics3DMotion::kDynamic;
            moving._pose._position = Vector3f(0, 2, 0);
            const auto body = Add(world, moving);
            std::array<uint32_t, 3> counts{};
            uint32_t tail_stays = 0;
            for (uint32_t step = 0; step < 600; ++step)
            {
                Require(world.Step(kStep), "Sleeping contact step");
                const auto events = Events(world);
                Check(events.size() <= 1, "Multi-point floor contact emitted duplicate pair events");
                Count(events, counts);
                for (const auto &event : events)
                {
                    if (step >= 480 && event._type == EPhysics3DContactType::kStay) ++tail_stays;
                    if (event._type != EPhysics3DContactType::kEnd)
                        Check(event._normal.y > 0.99f, "Canonical floor-to-box contact normal not A to B");
                }
            }
            bool sleeping = false;
            Require(world.IsSleeping(body, sleeping), "Resting contact sleeping");
            Check(sleeping && tail_stays == 120 && counts[0] == 1 && counts[2] == 0, "Sleeping pair lost Stay or repeated Begin");
            Physics3DPose resting_pose;
            Require(world.ReadPose(body, resting_pose), "Read sleeping pose");
            auto distant_pose = resting_pose;
            distant_pose._position.x = 20;
            Require(world.SetPose(body, distant_pose, false), "Non-activating sleeping teleport");
            Require(world.Step(kStep), "Sleeping teleport boundary");
            auto ended = Events(world);
            Check(ended.size() == 1 && ended[0]._type == EPhysics3DContactType::kEnd, "Sleeping teleport retained phantom pair Stay");
            Require(world.SetPose(body, resting_pose, true), "Return sleeping body to floor");
            Require(world.Step(kStep), "Returned contact boundary");
            auto restarted = Events(world);
            Check(restarted.size() == 1 && restarted[0]._type == EPhysics3DContactType::kBegin, "Returned body failed to restart pair");
            Require(world.DestroyBody(body), "Destroy sleeping pair body");
            Require(world.Step(kStep), "Destroyed contact boundary");
            ended = Events(world);
            Check(ended.size() == 1 && ended[0]._type == EPhysics3DContactType::kEnd, "Destroyed pair did not end exactly once");
            Require(world.Step(kStep), "Destroyed contact next step");
            Check(Events(world).empty(), "Destroyed pair emitted repeated End");
            world.CancelEvents();
            Check(Events(world).empty(), "CancelEvents retained queued events");
            std::cout << "NUMERIC sleep begin=" << counts[0] << " stay=" << counts[1] << " sleeping_tail_stays=" << tail_stays
                      << " delete_end=" << ended.size() << '\n';
        }
        {
            Physics3DWorld world;
            Physics3DWorldDesc small_world;
            small_world._gravity = Vector3f(0);
            small_world._max_bodies = 2;
            small_world._max_body_pairs = small_world._max_contact_constraints = 2;
            Require(world.Initialize(runtime, small_world), "Small event stream world Initialize");
            Physics3DBodyDesc sensor;
            sensor._user_data = 1;
            sensor._is_trigger = true;
            sensor._half_extents = Vector3f(100, 1, 1);
            Add(world, sensor);
            Physics3DBodyDesc moving;
            moving._user_data = 2;
            moving._motion = EPhysics3DMotion::kDynamic;
            moving._allow_sleeping = false;
            moving._linear_damping = 0;
            const auto body = Add(world, moving);
            Require(world.SetVelocity(body, Vector3f(1, 0, 0), Vector3f(0)), "Overflow movement oracle");
            uint32_t overflow_step = 0;
            for (uint32_t step = 1; step <= 256; ++step)
            {
                const auto result = world.Step(kStep); // Intentionally do not drain: the bounded event stream must fail explicitly.
                if (result._error == EPhysics3DError::kCapacity)
                {
                    Check(!result._message.empty(), "Event capacity failure omitted diagnostic");
                    overflow_step = step;
                    break;
                }
                Require(result, "Undrained event stream Step");
            }
            Check(overflow_step != 0, "Undrained event stream did not report bounded capacity failure within 256 steps");
            Physics3DPose failed_pose, rejected_pose;
            Require(world.ReadPose(body, failed_pose), "Read possibly advanced capacity failure pose");
            Check(failed_pose._position.x > 0, "Overflow movement oracle never advanced");
            Error(world.Step(kStep), EPhysics3DError::kInvalidState, "Step after event stream failure");
            Require(world.ReadPose(body, rejected_pose), "Read rejected Step pose");
            Check(Distance(failed_pose._position, rejected_pose._position) == 0, "Poisoned stream Step advanced world again");
            std::vector<Physics3DContactEvent> failed_events;
            Error(world.DrainEvents(failed_events), EPhysics3DError::kCapacity, "Drain failed event stream");
            Check(failed_events.empty(), "Failed event stream published a partial event count as usable");
            world.CancelEvents();
            Error(world.Step(kStep), EPhysics3DError::kInvalidState, "Cancellation must not recover lost event history");
            Require(world.ReadPose(body, rejected_pose), "Read cancelled poisoned world pose");
            Check(Distance(failed_pose._position, rejected_pose._position) == 0, "CancelEvents revived poisoned world advancement");
            world.Shutdown();
            Require(world.Initialize(runtime, small_world), "Reinitialize failed event stream world");
            Add(world, sensor);
            Add(world, moving);
            Require(world.Step(kStep), "Rebuilt event stream Step");
            const auto recovered = Events(world);
            Check(recovered.size() == 1 && recovered[0]._type == EPhysics3DContactType::kBegin,
                "Rebuilt world did not recover clean Begin event stream");
            Error(world.ReadPose(body, rejected_pose), EPhysics3DError::kInvalidHandle, "Rebuilt world stale body handle");
            std::cout << "NUMERIC event_capacity bodies=2 pairs=2 contacts=2 overflow_step=" << overflow_step
                      << " poisoned_step_advancement=0 cancellation_recovery=0 rebuilt_begin=" << recovered.size() << '\n';
        }
    }

    void WorldCcd(Physics3DRuntime &runtime)
    {
        std::array<float, 2> positions{};
        for (size_t mode = 0; mode < 2; ++mode)
        {
            Physics3DWorld world;
            Initialize(world, runtime);
            Physics3DBodyDesc wall;
            wall._user_data = 1;
            wall._half_extents = Vector3f(0.05f, 5, 5);
            Add(world, wall);
            Physics3DBodyDesc sphere;
            sphere._user_data = 2;
            sphere._motion = EPhysics3DMotion::kDynamic;
            sphere._shape = EPhysics3DShape::kSphere;
            sphere._radius = 0.1f;
            sphere._pose._position = Vector3f(-1, 0, 0);
            sphere._restitution = 0;
            sphere._continuous = mode != 0;
            const auto body = Add(world, sphere);
            Require(world.SetVelocity(body, Vector3f(100, 0, 0), Vector3f(0)), "CCD initial velocity");
            Require(world.Step(kStep), "CCD crossing step");
            Physics3DPose pose;
            Require(world.ReadPose(body, pose), "CCD pose");
            positions[mode] = pose._position.x;
            if (mode != 0) Check(pose._position.x + sphere._radius <= wall._half_extents.x + 0.01f, "CCD sphere crossed wall far side");
        }
        std::cout << "NUMERIC ccd wall_half_thickness=0.05 sphere_radius=0.1 initial_x=-1 speed=100 dt=" << kStep
                  << " off_x=" << positions[0] << " on_x=" << positions[1] << '\n';
    }

    TransformComponent &TransformOf(Scene &scene, Entity entity) { return *scene.GetRegister().GetComponent<TransformComponent>(entity); }
    CRigidBody &RigidOf(Scene &scene, Entity entity) { return *scene.GetRegister().GetComponent<CRigidBody>(entity); }
    Physics3DSystem &PhysicsOf(Scene &scene) { return *scene.GetRegister().GetSystem<Physics3DSystem>(); }
    Entity AddBox(Scene &scene, const Vector3f &position, bool dynamic = true)
    {
        const auto entity = scene.AddObject("GameplaySmoke", Guid::Generate(), false);
        TransformOf(scene, entity).SetLocalPosition(position);
        scene.GetRegister().AddComponent<CCollider>(entity);
        if (dynamic) scene.GetRegister().AddComponent<CRigidBody>(entity)._gravity_scale = 0;
        return entity;
    }
    void Start(Scene &scene, Physics3DRuntime &runtime)
    {
        scene.EnablePhysics3D(runtime);
        scene.SetPhysics3DSimulating(true);
    }
    class PreProbe final : public System
    {
        DECLARE_SYSTEM(PreProbe)
    public:
        std::function<void()> _callback;
        void Update(Register &, float) override { auto callback = std::move(_callback); _callback = {}; if (callback) callback(); }
        ESystemPhase GetPhase() const override { return ESystemPhase::kPrePhysics; }
        Ref<System> Clone() override { return MakeRef<PreProbe>(); }
    };
    class PostProbe final : public System
    {
        DECLARE_SYSTEM(PostProbe)
    public:
        std::function<void()> _callback;
        void Update(Register &, float) override { auto callback = std::move(_callback); _callback = {}; if (callback) callback(); }
        ESystemPhase GetPhase() const override { return ESystemPhase::kPostPhysics; }
        Ref<System> Clone() override { return MakeRef<PostProbe>(); }
    };

    void SceneControl(Physics3DRuntime &runtime)
    {
        Scene scene("GameplayControls", false);
        Start(scene, runtime);
        auto &r = scene.GetRegister();
        const auto dynamic = AddBox(scene, Vector3f(0));
        RigidOf(scene, dynamic)._mass = 2;
        const auto fixed = AddBox(scene, Vector3f(10, 0, 0), false);
        const auto kinematic = AddBox(scene, Vector3f(20, 0, 0));
        RigidOf(scene, kinematic)._motion = EPhysics3DMotion::kKinematic;
        scene.FixedUpdate(kStep);
        auto *pre = r.RegisterSystem<PreProbe>(Signature{});
        auto *post = r.RegisterSystem<PostProbe>(Signature{});
        pre->_callback = [&] { Require(Physics3D::AddForce(scene, dynamic, Vector3f(120, 0, 0)), "PrePhysics force"); };
        post->_callback = [&] { Require(Physics3D::AddImpulse(scene, dynamic, Vector3f(2, 0, 0)), "PostPhysics impulse"); };
        scene.FixedUpdate(kStep);
        const float first = RigidOf(scene, dynamic)._velocity.x;
        Near(first, Damped(1), kTolerance, "PrePhysics force current step / PostPhysics impulse deferred");
        scene.FixedUpdate(kStep);
        const float second = RigidOf(scene, dynamic)._velocity.x;
        Near(second, Damped(first + 1), kTolerance, "PostPhysics impulse next step");
        scene.FixedUpdate(kStep);
        Near(RigidOf(scene, dynamic)._velocity.x, Damped(second), kTolerance, "One-shot control replay");
        Check(!Physics3D::AddForce(scene, fixed, Vector3f(1, 0, 0)), "Facade Static accepted force");
        Check(!Physics3D::AddImpulse(scene, kinematic, Vector3f(1, 0, 0)), "Facade Kinematic accepted impulse");
        Check(!Physics3D::SetVelocity(scene, kinematic, Vector3f(1, 0, 0), Vector3f(0)), "Dynamic setter accepted Kinematic");
        Physics3DPose target;
        target._position = Vector3f(20.2f, 0, 0);
        Require(Physics3D::SetKinematicTarget(scene, kinematic, target), "Kinematic target");
        scene.FixedUpdate(kStep);
        Near(TransformOf(scene, kinematic).GetLocalPosition().x, target._position.x, 1.0e-3f, "Kinematic target position");
        target._position = Vector3f(30, 0, 0);
        Require(Physics3D::Teleport(scene, dynamic, target, true), "Facade teleport");
        scene.FixedUpdate(kStep);
        Near(TransformOf(scene, dynamic).GetLocalPosition().x, 30, kTolerance, "Teleport reset velocity");
        Require(Physics3D::AddTorque(scene, dynamic, Vector3f(0, 12, 0)), "Facade torque");
        scene.FixedUpdate(kStep);
        Near(RigidOf(scene, dynamic)._angular_velocity.y, Damped(0.6f), 2.0e-4f, "Facade torque inertia");
        Require(Physics3D::SetVelocity(scene, dynamic, Vector3f(0), Vector3f(0)), "Reset before off-center force");
        const auto point = TransformOf(scene, dynamic).GetLocalPosition() + Vector3f(0, 1, 0);
        Require(Physics3D::AddForceAtPosition(scene, dynamic, Vector3f(120, 0, 0), point), "World-space off-center force");
        scene.FixedUpdate(kStep);
        Vector3f linear, angular;
        Require(Physics3D::GetVelocity(scene, dynamic, linear, angular), "Facade velocity readback");
        Near(linear.x, Damped(1), kTolerance, "Off-center force translation");
        Near(angular.z, Damped(-6), 2.0e-4f, "Off-center force world-space lever arm");
        Require(Physics3D::Wake(scene, dynamic), "Facade wake");
        const auto removed = AddBox(scene, Vector3f(40, 0, 0));
        scene.FixedUpdate(kStep);
        scene.RemoveObject(removed);
        scene.FixedUpdate(kStep);
        Check(!r.IsAlive(removed) && !Physics3D::AddImpulse(scene, removed, Vector3f(1, 0, 0)), "Deleted Entity accepted control");
        scene.SetPhysics3DSimulating(false);
        Check(!Physics3D::AddForce(scene, dynamic, Vector3f(120, 0, 0)), "Edit mode accepted force");
        Check(!Physics3D::AddImpulse(scene, dynamic, Vector3f(2, 0, 0)), "Edit mode accepted impulse");
        Physics3DQueryFilter filter;
        Physics3DQueryHit hit;
        Require(Physics3D::Raycast(scene, Vector3f(8, 0, 0), Vector3f(1, 0, 0), 4, filter, hit), "Edit mode query");
        Check(hit._hit && hit._entity == fixed, "Edit mode query did not synchronize collider");
        r.SetComponentEnabled<CCollider>(fixed, false);
        Require(Physics3D::Raycast(scene, Vector3f(8, 0, 0), Vector3f(1, 0, 0), 4, filter, hit), "Disabled collider query");
        Check(!hit._hit, "Disabled collider remained in query");
        scene.SetPhysics3DSimulating(true);
        scene.FixedUpdate(kStep);
        Near(RigidOf(scene, dynamic)._velocity.x, 0, kTolerance, "Rejected edit-mode commands accumulated");
        std::cout << "NUMERIC scene_control pre_force_vx=" << first << " next_step_impulse_vx=" << second
                  << " phase_one_shots=2 edit_rejections=2 disabled_query=1\n";
    }

    void SceneEvents(Physics3DRuntime &runtime)
    {
        Scene scene("GameplayEventDeletion", false);
        Start(scene, runtime);
        auto &r = scene.GetRegister();
        const auto sensor = AddBox(scene, Vector3f(0), false);
        r.GetComponent<CCollider>(sensor)->_is_trigger = true;
        const auto moving = AddBox(scene, Vector3f(0));
        std::vector<Physics3DEntityContact> sensor_events, moving_events;
        uint64_t sensor_token = 0, moving_token = 0;
        bool event_impulse_queued = false, event_impulse_ok = false;
        Require(Physics3D::Subscribe(scene, sensor, [&](const Physics3DEntityContact &event) { sensor_events.push_back(event); }, sensor_token),
            "Subscribe sensor");
        Require(Physics3D::Subscribe(scene, moving, [&](const Physics3DEntityContact &event)
        {
            moving_events.push_back(event);
            if (event._type == EPhysics3DContactType::kBegin && !event_impulse_queued)
            {
                event_impulse_queued = true;
                event_impulse_ok = bool(Physics3D::AddImpulse(scene, moving, Vector3f(2, 0, 0)));
            }
        }, moving_token),
            "Subscribe Dynamic");
        scene.FixedUpdate(kStep);
        Check(sensor_events.size() == 1 && moving_events.size() == 1, "Contact did not dispatch to both live entities");
        Check(sensor_events[0]._type == EPhysics3DContactType::kBegin && sensor_events[0]._self == sensor && sensor_events[0]._other == moving,
            "Sensor receiver Entity/type mismatch");
        Check(moving_events[0]._self == moving && moving_events[0]._other == sensor &&
            Distance(sensor_events[0]._normal, -moving_events[0]._normal) < kTolerance, "Receiver normal is not reversed");
        Check(event_impulse_ok, "Contact callback impulse was rejected");
        Near(RigidOf(scene, moving)._velocity.x, 0, kTolerance, "Contact callback impulse applied during completed Step");
        scene.FixedUpdate(kStep);
        Near(RigidOf(scene, moving)._velocity.x, Damped(2), kTolerance, "Contact callback impulse omitted next Step");
        Check(sensor_events.size() == 2 && sensor_events.back()._type == EPhysics3DContactType::kStay && moving_events.size() == 2,
            "Pair Stay dispatch mismatch");
        r.SetComponentEnabled<CCollider>(moving, false);
        scene.FixedUpdate(kStep);
        Check(sensor_events.size() == 3 && sensor_events.back()._type == EPhysics3DContactType::kEnd, "Disabled pair omitted survivor End");
        Check(moving_events.size() == 2, "Disabled receiver was called");
        scene.FixedUpdate(kStep);
        Check(sensor_events.size() == 3, "Disabled pair repeated End");
        r.SetComponentEnabled<CCollider>(moving, true);
        scene.FixedUpdate(kStep);
        Check(sensor_events.back()._type == EPhysics3DContactType::kBegin && moving_events.back()._type == EPhysics3DContactType::kBegin,
            "Re-enabled collider did not Begin new pair");
        Physics3D::Unsubscribe(scene, sensor_token);
        bool deletion_requested = false;
        uint32_t recursive_callbacks = 0;
        Require(Physics3D::Subscribe(scene, sensor, [&](const Physics3DEntityContact &event)
        {
            sensor_events.push_back(event);
            if (event._type != EPhysics3DContactType::kStay || deletion_requested) return;
            deletion_requested = true;
            const auto steps = PhysicsOf(scene).GetStepCount();
            scene.RemoveObject(moving);
            scene.FixedUpdate(kStep); // Recursive simulation must be rejected without advancing or invalidating dispatch.
            if (PhysicsOf(scene).GetStepCount() != steps) ++recursive_callbacks;
        }, sensor_token), "Subscribe deleting callback");
        scene.FixedUpdate(kStep);
        Check(deletion_requested && recursive_callbacks == 0, "Event callback recursively simulated world");
        scene.FixedUpdate(kStep);
        Check(!r.IsAlive(moving), "Callback deletion did not reach safe Scene boundary");
        Check(sensor_events.back()._type == EPhysics3DContactType::kEnd, "Callback deletion omitted survivor End");
        const auto moving_count = moving_events.size();
        Entity replacement = kInvalidEntity;
        uint32_t reuse_attempts = 0;
        // Register returns freed indices through a FIFO after its preallocated unused slots. Create transform-only fillers,
        // retaining them until the deleted slot is reached; immediate deletion would append more entries to that queue.
        for (; reuse_attempts < kMaxEntityCapacity; ++reuse_attempts)
        {
            const auto candidate = scene.AddObject("ReuseFiller", Guid::Generate(), false);
            if (EntityIndex(candidate) == EntityIndex(moving)) { replacement = candidate; break; }
        }
        Check(replacement != kInvalidEntity && replacement != moving, "Fixture did not reuse entity slot with new generation");
        r.AddComponent<CCollider>(replacement);
        r.AddComponent<CRigidBody>(replacement)._gravity_scale = 0;
        scene.FixedUpdate(kStep);
        Check(moving_events.size() == moving_count, "Old-generation listener received replacement contact");
        Check(sensor_events.back()._other == replacement && sensor_events.back()._type == EPhysics3DContactType::kBegin,
            "Surviving listener lost replacement full Entity");
        const auto before_stop = sensor_events.size();
        scene.SetPhysics3DSimulating(false);
        scene.FixedUpdate(kStep);
        Check(sensor_events.size() == before_stop, "Scene stop dispatched teardown contact");
        std::cout << "NUMERIC scene_events disabled_end=1 callback_delete_end=1 recursive_steps=0 generation_isolation=1 teardown_callbacks=0"
                  << " reuse_attempts=" << reuse_attempts + 1 << " old_entity=" << moving << " new_entity=" << replacement << '\n';
        {
            Scene failed_scene("GameplayEventFailureLatch", false);
            Start(failed_scene, runtime);
            auto &failed_register = failed_scene.GetRegister();
            auto &physics = PhysicsOf(failed_scene);
            const auto failed_sensor = AddBox(failed_scene, Vector3f(0), false);
            failed_register.GetComponent<CCollider>(failed_sensor)->_is_trigger = true;
            AddBox(failed_scene, Vector3f(0));
            uint64_t failure_token = 0;
            uint32_t failing_callbacks = 0;
            Require(Physics3D::Subscribe(failed_scene, failed_sensor, [&](const Physics3DEntityContact &)
            {
                ++failing_callbacks;
                throw std::bad_alloc(); // Exercise the dispatch allocation-failure boundary without exhausting process memory.
            }, failure_token), "Subscribe allocation-failing handler");
            failed_scene.FixedUpdate(kStep);
            Check(failing_callbacks == 1 && physics.HasSimulationFailed() && !physics.IsSimulating(),
                "Dispatch allocation failure did not latch simulation off after one callback");
            Check(!physics.GetDiagnostic(kInvalidEntity).empty(), "Latched dispatch failure omitted world diagnostic");
            const auto failure_steps = physics.GetStepCount();
            physics.SetSimulating(true);
            Check(!physics.IsSimulating(), "SetSimulating revived a failed event stream");
            failed_scene.FixedUpdate(kStep);
            Check(physics.GetStepCount() == failure_steps && failing_callbacks == 1, "Failed System advanced/replayed callback");
            physics.Clear(failed_register);
            Check(!physics.HasSimulationFailed() && physics.GetBodyCount() == 0, "Clear did not reset failed world lifecycle");
            physics.SetSimulating(true);
            failed_scene.FixedUpdate(kStep);
            Check(physics.IsSimulating() && !physics.HasSimulationFailed() && physics.GetStepCount() == failure_steps + 1 &&
                physics.GetBodyCount() == 2, "Explicit Clear/rebuild did not recover simulation");
            Check(failing_callbacks == 1, "World rebuild retained a subscription from the failed world epoch");
            std::cout << "NUMERIC event_failure_latch callbacks=" << failing_callbacks
                      << " restart_without_clear=0 poisoned_steps=0 explicit_rebuild_recovery=1 stale_subscriptions=0\n";
        }
    }

    struct ManagerCleanup
    {
        SceneMgr &_manager;
        ~ManagerCleanup() { SceneShutdownContext context; _manager.ShutdownScenes(context); }
    };
    void SceneSwitch(Physics3DRuntime &runtime)
    {
        SceneMgr manager(&runtime);
        ManagerCleanup cleanup{manager};
        auto source = MakeRef<Scene>("GameplaySwitchSource", false);
        auto destination = MakeRef<Scene>("GameplaySwitchDestination", false);
        const auto sensor = AddBox(*source, Vector3f(0), false);
        source->GetRegister().GetComponent<CCollider>(sensor)->_is_trigger = true;
        AddBox(*source, Vector3f(0));
        manager.OpenTemporaryScene(source);
        manager.EnterSimulateMode();
        uint64_t token = 0;
        uint32_t begins = 0, after_switch = 0;
        bool retained_during_callback = false;
        Require(Physics3D::Subscribe(*source, sensor, [&](const Physics3DEntityContact &event)
        {
            if (event._type != EPhysics3DContactType::kBegin) { ++after_switch; return; }
            ++begins;
            manager.OpenTemporaryScene(destination);
            retained_during_callback = manager.ActiveScene() == source.get() && PhysicsOf(*source).GetBodyCount() == 2;
        }, token), "Subscribe scene-switch callback");
        manager.FixedUpdate(kStep);
        Check(begins == 1 && retained_during_callback, "Scene switch destroyed/swapped world on callback stack");
        Check(manager.ActiveScene() == destination.get(), "Deferred scene switch did not apply after FixedUpdate");
        manager.ReleaseRetiredRuntimeScene();
        manager.FixedUpdate(kStep);
        Check(after_switch == 0 && PhysicsOf(*source).GetBodyCount() == 0, "Retired scene retained stale events/body");
        std::cout << "NUMERIC scene_switch begin=1 retained_on_callback=1 switched_after_boundary=1 stale_callbacks=0\n";
    }
}

int main(int argc, char **argv)
{
    std::cout << std::unitbuf << std::setprecision(9);
    const std::string selected = argc > 1 ? argv[1] : "all";
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int result = 0;
    try
    {
        AssetSystem resources;
        Physics3DRuntime runtime;
        Require(runtime.Initialize(), "Runtime Initialize");
        const auto run = [&](const char *name, const std::function<void()> &test)
        {
            if (selected != "all" && selected != name) return;
            test();
            Check(runtime.GetWorldCount() == 0, std::string(name) + ": world leak");
            Check(Physics3DRuntime::GetSdkErrorCount() == 0, std::string(name) + ": SDK diagnostic error");
            ++s_passed_cases;
            std::cout << "PASS case=" << name << '\n';
        };
        run("control", [&] { WorldControl(runtime); });
        run("query", [&] { WorldQueries(runtime); });
        run("filter", [&] { WorldFilters(runtime); });
        run("events", [&] { WorldEvents(runtime); });
        run("ccd", [&] { WorldCcd(runtime); });
        run("scene-control", [&] { SceneControl(runtime); });
        run("scene-events", [&] { SceneEvents(runtime); });
        run("scene-switch", [&] { SceneSwitch(runtime); });
        Check(s_passed_cases != 0, "Unknown case selection");
        Require(runtime.Shutdown(), "Runtime Shutdown");
        Check(Physics3DRuntime::GetLiveSdkAllocationCount() == 0, "SDK allocation leak");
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
