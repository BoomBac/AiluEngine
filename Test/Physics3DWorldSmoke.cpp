#include "Physics/3D/Physics3DWorld.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

namespace
{
    using namespace Ailu;
    using Ailu::Math::Vector3f;
    constexpr float kStep = 1.0f / 60.0f;
    constexpr float kPoseTolerance = 1.0e-5f;
    constexpr float kLandingTolerance = 0.03f;
    uint32_t sPassedCases = 0;

    void Check(bool condition, const std::string &message)
    {
        if (!condition) throw std::runtime_error(message);
    }
    void Require(const Physics3DResult &result, const std::string &operation)
    {
        Check(bool(result), operation + ": error=" + std::to_string(unsigned(result._error)) + " " + result._message);
    }
    void ExpectError(const Physics3DResult &result, EPhysics3DError expected, const std::string &operation)
    {
        Check(result._error == expected && !result._message.empty(), operation + ": expected error=" +
            std::to_string(unsigned(expected)) + ", actual=" + std::to_string(unsigned(result._error)) + " " + result._message);
    }
    bool Finite(const Vector3f &value) { return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z); }
    float Distance(const Vector3f &first, const Vector3f &second)
    {
        const double x = double(first.x) - second.x, y = double(first.y) - second.y, z = double(first.z) - second.z;
        return float(std::sqrt(x * x + y * y + z * z));
    }
    // Independent scalar rotation oracle: do not use engine or SDK rotate helpers.
    Vector3f Rotate(const Math::Quaternion &rotation, const Vector3f &vector)
    {
        const double length = std::sqrt(double(rotation.x) * rotation.x + double(rotation.y) * rotation.y +
            double(rotation.z) * rotation.z + double(rotation.w) * rotation.w);
        const double x = rotation.x / length, y = rotation.y / length, z = rotation.z / length, w = rotation.w / length;
        return Vector3f(float((1 - 2 * (y * y + z * z)) * vector.x + 2 * (x * y - z * w) * vector.y + 2 * (x * z + y * w) * vector.z),
            float(2 * (x * y + z * w) * vector.x + (1 - 2 * (x * x + z * z)) * vector.y + 2 * (y * z - x * w) * vector.z),
            float(2 * (x * z - y * w) * vector.x + 2 * (y * z + x * w) * vector.y + (1 - 2 * (x * x + y * y)) * vector.z));
    }
    float DirectionError(const Math::Quaternion &first, const Math::Quaternion &second)
    {
        float error = 0;
        for (const auto &axis : {Vector3f(1, 0, 0), Vector3f(0, 1, 0), Vector3f(0, 0, 1)})
            error = std::max(error, Distance(Rotate(first, axis), Rotate(second, axis)));
        return error;
    }
    Physics3DPose ReadPose(Physics3DWorld &world, Physics3DBodyHandle handle)
    {
        Physics3DPose pose;
        Require(world.ReadPose(handle, pose), "ReadPose");
        Check(Finite(pose._position) && std::isfinite(pose._rotation.x) && std::isfinite(pose._rotation.y) &&
            std::isfinite(pose._rotation.z) && std::isfinite(pose._rotation.w), "Non-finite pose");
        return pose;
    }
    Physics3DBodyHandle Add(Physics3DWorld &world, const Physics3DBodyDesc &desc)
    {
        Physics3DBodyHandle handle;
        Require(world.CreateBody(desc, handle), "CreateBody");
        Check(handle.IsValid(), "Successful CreateBody did not publish handle");
        return handle;
    }
    void AddFloor(Physics3DWorld &world)
    {
        Physics3DBodyDesc floor;
        floor._half_extents = Vector3f(20, 0.5f, 20);
        floor._pose._position.y = -0.5f;
        floor._mass = 0;
        Add(world, floor);
    }
    void CheckNoSdkErrors() { Check(Physics3DRuntime::GetSdkErrorCount() == 0, "Unexpected SDK trace/assert"); }
    void Finish(Physics3DRuntime &runtime, const char *label)
    {
        Check(runtime.GetWorldCount() == 0, std::string(label) + ": worlds remain attached");
        Require(runtime.Shutdown(), "Runtime Shutdown");
        Require(runtime.Shutdown(), "Runtime repeated Shutdown");
        Check(!runtime.IsInitialized(), "Runtime remains initialized after Shutdown");
        Check(Physics3DRuntime::GetLiveSdkAllocationCount() == 0, std::string(label) + ": SDK allocations remain");
        CheckNoSdkErrors();
        std::cout << "ZERO label=" << label << " worlds=" << runtime.GetWorldCount() << " allocations=" <<
            Physics3DRuntime::GetLiveSdkAllocationCount() << " sdk_errors=" << Physics3DRuntime::GetSdkErrorCount() << '\n';
    }
    void Run(const char *name, const std::function<void()> &test)
    {
        test();
        ++sPassedCases;
        std::cout << "PASS case=" << name << '\n';
    }

    void PoseRoundTrips()
    {
        Physics3DRuntime runtime;
        Require(runtime.Initialize(), "Runtime Initialize");
        Physics3DWorldDesc world_desc;
        world_desc._gravity = Vector3f(0);
        Physics3DWorld world;
        Require(world.Initialize(runtime, world_desc), "World Initialize");
        Physics3DBodyDesc desc;
        desc._center = Vector3f(0.2f, -0.4f, 0.7f);
        desc._pose._position = Vector3f(3.125f, -7.25f, 9.5f);
        const auto handle = Add(world, desc);
        float max_direction_error = 0, max_position_error = 0;
        const float half_sqrt = std::sqrt(0.5f);
        const std::array<Math::Quaternion, 6> rotations = {
            Math::Quaternion(half_sqrt, 0, 0, half_sqrt), Math::Quaternion(0, half_sqrt, 0, half_sqrt),
            Math::Quaternion(0, 0, half_sqrt, half_sqrt), Math::Quaternion(1, 2, -3, 4),
            Math::Quaternion(-1, -2, 3, -4), Math::Quaternion(1.0e30f, -2.0e30f, 3.0e30f, 4.0e30f)};
        for (const auto &rotation : rotations)
        {
            auto expected = desc._pose;
            expected._rotation = rotation;
            Require(world.SetPose(handle, expected), "SetPose normalized quaternion");
            const auto actual = ReadPose(world, handle);
            max_direction_error = std::max(max_direction_error, DirectionError(expected._rotation, actual._rotation));
            max_position_error = std::max(max_position_error, Distance(expected._position, actual._position));
        }
        Check(max_direction_error < kPoseTolerance && max_position_error < kPoseTolerance, "Origin/rotation roundtrip tolerance exceeded");
        // Verify that the engine's angle unit agrees with the independent 90-degree basis oracle.
        const auto quarter_turn = Math::Quaternion::AngleAxis(90.0f, Vector3f(0, 0, 1));
        Check(Distance(Rotate(quarter_turn, Vector3f(1, 0, 0)), Vector3f(0, 1, 0)) < kPoseTolerance, "AngleAxis is not degrees");
        std::cout << "NUMERIC pose direction_error=" << max_direction_error << " position_error=" << max_position_error << '\n';
        world.Shutdown();
        world.Shutdown();
        Check(world.GetBodyCount() == 0, "World count after repeated Shutdown");
        Finish(runtime, "pose");
    }

    float SupportHeight(const Physics3DBodyDesc &desc, const Math::Quaternion &rotation)
    {
        if (desc._shape == EPhysics3DShape::kSphere) return desc._radius;
        if (desc._shape == EPhysics3DShape::kBox)
            return std::abs(Rotate(rotation, Vector3f(1, 0, 0)).y) * desc._half_extents.x +
                std::abs(Rotate(rotation, Vector3f(0, 1, 0)).y) * desc._half_extents.y +
                std::abs(Rotate(rotation, Vector3f(0, 0, 1)).y) * desc._half_extents.z;
        const auto axis = desc._capsule_axis == EPhysics3DAxis::kX ? Vector3f(1, 0, 0) :
            desc._capsule_axis == EPhysics3DAxis::kY ? Vector3f(0, 1, 0) : Vector3f(0, 0, 1);
        return desc._radius + desc._cylinder_half_height * std::abs(Rotate(rotation, axis).y);
    }
    void Landing(const char *name, Physics3DBodyDesc desc, uint32_t workers = 0)
    {
        Physics3DRuntime runtime;
        Physics3DRuntimeDesc runtime_desc;
        runtime_desc._worker_count = workers;
        Require(runtime.Initialize(runtime_desc), "Landing runtime Initialize");
        Physics3DWorld world;
        Require(world.Initialize(runtime), "Landing world Initialize");
        AddFloor(world);
        desc._motion = EPhysics3DMotion::kDynamic;
        desc._mass = 2.5f;
        desc._pose._position = Vector3f(0, 4, 0);
        desc._friction = 0.5f;
        desc._restitution = 0;
        const auto handle = Add(world, desc);
        float min_tail_bottom = std::numeric_limits<float>::max(), max_tail_bottom = -min_tail_bottom, max_tail_speed = 0;
        for (uint32_t step = 0; step < 600; ++step)
        {
            Require(world.Step(kStep), "Landing Step");
            const auto pose = ReadPose(world, handle);
            Vector3f linear, angular;
            Require(world.ReadVelocity(handle, linear, angular), "Landing ReadVelocity");
            Check(Finite(linear) && Finite(angular), "Non-finite landing velocity");
            if (step >= 480)
            {
                const float bottom = pose._position.y + Rotate(pose._rotation, desc._center).y - SupportHeight(desc, pose._rotation);
                min_tail_bottom = std::min(min_tail_bottom, bottom);
                max_tail_bottom = std::max(max_tail_bottom, bottom);
                max_tail_speed = std::max(max_tail_speed, Distance(linear, Vector3f(0)));
            }
        }
        Check(min_tail_bottom >= -kLandingTolerance && max_tail_bottom <= kLandingTolerance, std::string(name) + ": theoretical lowest point mismatch");
        Check(max_tail_speed < 0.05f, std::string(name) + ": tail did not settle");
        const auto final_pose = ReadPose(world, handle);
        Check(DirectionError(desc._pose._rotation, final_pose._rotation) < 0.001f, std::string(name) + ": upright shape unexpectedly rotated");
        bool sleeping = false;
        Require(world.IsSleeping(handle, sleeping), "Landing IsSleeping");
        Check(sleeping, std::string(name) + ": resting body did not sleep");
        std::cout << "NUMERIC landing=" << name << " workers=" << workers << " steps=600 tail=120 bottom_min=" << min_tail_bottom <<
            " bottom_max=" << max_tail_bottom << " tail_speed_max=" << max_tail_speed << " origin_y=" << final_pose._position.y <<
            " theoretical_origin_y=" << SupportHeight(desc, final_pose._rotation) - Rotate(final_pose._rotation, desc._center).y << '\n';
        world.Shutdown();
        Finish(runtime, name);
    }
    void Geometry()
    {
        Physics3DBodyDesc desc;
        desc._shape = EPhysics3DShape::kSphere;
        Landing("sphere", desc);
        Landing("sphere_zero_workers", desc, 0);
        desc._center = Vector3f(0.21f, 0.13f, -0.07f);
        Landing("sphere_offset", desc);
        desc._shape = EPhysics3DShape::kBox;
        desc._half_extents = Vector3f(0.4f, 0.7f, 1.1f);
        Landing("box_offset", desc);
        for (const auto &axis : {Vector3f(1, 0, 0), Vector3f(0, 1, 0), Vector3f(0, 0, 1)})
        {
            desc._pose._rotation = Math::Quaternion::AngleAxis(90, axis);
            const auto label = axis.x ? "box_rot90_x" : axis.y ? "box_rot90_y" : "box_rot90_z";
            Landing(label, desc);
        }
        desc._shape = EPhysics3DShape::kCapsule;
        desc._radius = 0.3f;
        desc._cylinder_half_height = 0.65f;
        for (const auto axis : {EPhysics3DAxis::kX, EPhysics3DAxis::kY, EPhysics3DAxis::kZ})
        {
            desc._capsule_axis = axis;
            desc._pose._rotation = axis == EPhysics3DAxis::kX ? Math::Quaternion::AngleAxis(90, Vector3f(0, 0, 1)) :
                axis == EPhysics3DAxis::kY ? Math::Quaternion() : Math::Quaternion::AngleAxis(-90, Vector3f(1, 0, 0));
            Landing(axis == EPhysics3DAxis::kX ? "capsule_x" : axis == EPhysics3DAxis::kY ? "capsule_y" : "capsule_z", desc);
        }
        desc._cylinder_half_height = 0;
        Landing("capsule_zero_cylinder", desc);
    }

    void MotionAndSleep()
    {
        Physics3DRuntime runtime;
        Require(runtime.Initialize(), "Motion runtime Initialize");
        Physics3DWorld world;
        Require(world.Initialize(runtime), "Motion world Initialize");
        Physics3DBodyDesc desc;
        desc._shape = EPhysics3DShape::kSphere;
        desc._pose._position = Vector3f(-12, 3, 0);
        desc._mass = 100;
        const auto fixed = Add(world, desc);
        desc._motion = EPhysics3DMotion::kDynamic;
        desc._pose._position.x = -6;
        const auto falling = Add(world, desc);
        desc._gravity_scale = 0;
        desc._pose._position.x = 0;
        const auto weightless = Add(world, desc);
        desc._gravity_scale = -1;
        desc._pose._position.x = 6;
        const auto rising = Add(world, desc);
        desc._motion = EPhysics3DMotion::kKinematic;
        desc._gravity_scale = 1;
        desc._pose._position.x = 12;
        const auto kinematic = Add(world, desc);
        Require(world.SetVelocity(kinematic, Vector3f(1, 0, 0), Vector3f(0)), "Kinematic SetVelocity");
        for (int step = 0; step < 60; ++step) Require(world.Step(kStep), "Motion Step");
        const auto static_pose = ReadPose(world, fixed), dynamic_pose = ReadPose(world, falling), zero_pose = ReadPose(world, weightless);
        const auto reverse_pose = ReadPose(world, rising), kinematic_pose = ReadPose(world, kinematic);
        Check(Distance(static_pose._position, Vector3f(-12, 3, 0)) < kPoseTolerance, "Static body was integrated by mass/gravity");
        Check(dynamic_pose._position.y < 2 && reverse_pose._position.y > 4, "Dynamic gravity scale/sign not applied");
        Check(Distance(zero_pose._position, Vector3f(0, 3, 0)) < kPoseTolerance, "Zero-gravity body fell");
        Check(std::abs(kinematic_pose._position.y - 3) < kPoseTolerance && std::abs(kinematic_pose._position.x - 13) < 0.0001f,
            "Kinematic velocity or gravity semantics failed");
        ExpectError(world.SetVelocity(fixed, Vector3f(1, 0, 0), Vector3f(0)), EPhysics3DError::kInvalidArgument, "Static SetVelocity");
        Require(world.SetVelocity(weightless, Vector3f(1, 2, 3), Vector3f(0.2f, -0.3f, 0.4f)), "Velocity Set");
        Vector3f linear, angular;
        Require(world.ReadVelocity(weightless, linear, angular), "Velocity Read");
        Check(Distance(linear, Vector3f(1, 2, 3)) < kPoseTolerance && Distance(angular, Vector3f(0.2f, -0.3f, 0.4f)) < kPoseTolerance,
            "World-space COM velocity roundtrip failed");
        std::cout << "NUMERIC motion static_y=" << static_pose._position.y << " dynamic_y=" << dynamic_pose._position.y <<
            " zero_y=" << zero_pose._position.y << " reverse_y=" << reverse_pose._position.y << " kinematic_x=" << kinematic_pose._position.x << '\n';
        world.Shutdown();
        Physics3DWorldDesc no_gravity;
        no_gravity._gravity = Vector3f(0);
        Require(world.Initialize(runtime, no_gravity), "Sleep world Initialize");
        desc = {};
        desc._motion = EPhysics3DMotion::kDynamic;
        const auto sleeper = Add(world, desc);
        desc._pose._position.x = 5;
        desc._allow_sleeping = false;
        const auto awake = Add(world, desc);
        for (int step = 0; step < 180; ++step) Require(world.Step(kStep), "Sleep Step");
        bool is_sleeping = false, is_awake_sleeping = true;
        Require(world.IsSleeping(sleeper, is_sleeping), "IsSleeping enabled");
        Require(world.IsSleeping(awake, is_awake_sleeping), "IsSleeping disabled");
        Check(is_sleeping && !is_awake_sleeping, "Sleep configuration not honored");
        Require(world.SetVelocity(sleeper, Vector3f(1, 0, 0), Vector3f(0), false), "Sleeping SetVelocity no activation");
        Require(world.IsSleeping(sleeper, is_sleeping), "IsSleeping after nonactivating velocity");
        Check(is_sleeping, "Nonactivating SetVelocity unexpectedly woke body");
        Require(world.SetVelocity(sleeper, Vector3f(1, 0, 0), Vector3f(0), true), "Sleeping SetVelocity activation");
        Require(world.IsSleeping(sleeper, is_sleeping), "IsSleeping after activating velocity");
        Check(!is_sleeping, "Activating SetVelocity failed to wake body");
        world.Shutdown();
        Finish(runtime, "motion_sleep");
    }

    void Materials()
    {
        Physics3DRuntime runtime;
        Require(runtime.Initialize(), "Material runtime Initialize");
        Physics3DWorld world;
        Require(world.Initialize(runtime), "Material world Initialize");
        AddFloor(world);
        Physics3DBodyDesc desc;
        desc._motion = EPhysics3DMotion::kDynamic;
        desc._shape = EPhysics3DShape::kSphere;
        desc._pose._position = Vector3f(-5, 2, 0);
        desc._restitution = 0;
        const auto inelastic = Add(world, desc);
        desc._pose._position.x = 5;
        desc._restitution = 0.9f;
        const auto elastic = Add(world, desc);
        bool elastic_contact = false, inelastic_contact = false;
        float elastic_peak = 0, inelastic_peak = 0;
        for (int step = 0; step < 120; ++step)
        {
            Require(world.Step(kStep), "Restitution Step");
            const float elastic_y = ReadPose(world, elastic)._position.y, inelastic_y = ReadPose(world, inelastic)._position.y;
            elastic_contact = elastic_contact || elastic_y < 0.55f;
            inelastic_contact = inelastic_contact || inelastic_y < 0.55f;
            if (elastic_contact) elastic_peak = std::max(elastic_peak, elastic_y);
            if (inelastic_contact) inelastic_peak = std::max(inelastic_peak, inelastic_y);
        }
        Check(elastic_contact && inelastic_contact && elastic_peak > 1.0f && inelastic_peak < 0.56f,
            "Restitution failed independent rebound-height comparison");
        world.Shutdown();
        Require(world.Initialize(runtime), "Friction world Initialize");
        AddFloor(world);
        desc = {};
        desc._motion = EPhysics3DMotion::kDynamic;
        desc._pose._position = Vector3f(-8, 0.5f, -4);
        desc._friction = 0;
        const auto slippery = Add(world, desc);
        desc._pose._position.z = 4;
        desc._friction = 1;
        const auto rough = Add(world, desc);
        Require(world.SetVelocity(slippery, Vector3f(3, 0, 0), Vector3f(0)), "Slippery SetVelocity");
        Require(world.SetVelocity(rough, Vector3f(3, 0, 0), Vector3f(0)), "Rough SetVelocity");
        for (int step = 0; step < 120; ++step) Require(world.Step(kStep), "Friction Step");
        Vector3f slippery_linear, rough_linear, angular;
        Require(world.ReadVelocity(slippery, slippery_linear, angular), "Slippery ReadVelocity");
        Require(world.ReadVelocity(rough, rough_linear, angular), "Rough ReadVelocity");
        Check(slippery_linear.x > 2.0f && std::abs(rough_linear.x) < 0.1f, "Friction failed sliding-speed comparison");
        std::cout << "NUMERIC material elastic_rebound_peak=" << elastic_peak << " inelastic_rebound_peak=" << inelastic_peak <<
            " slippery_vx=" << slippery_linear.x << " rough_vx=" << rough_linear.x << '\n';
        world.Shutdown();
        Finish(runtime, "materials");
    }

    void HandlesAndInvalidParameters()
    {
        Physics3DRuntime runtime, duplicate;
        Physics3DRuntimeDesc invalid_runtime;
        invalid_runtime._worker_count = 2;
        ExpectError(runtime.Initialize(invalid_runtime), EPhysics3DError::kInvalidArgument, "Unsupported SDK workers");
        invalid_runtime._worker_count = 9;
        ExpectError(runtime.Initialize(invalid_runtime), EPhysics3DError::kInvalidArgument, "Invalid worker count");
        invalid_runtime = {};
        invalid_runtime._scratch_bytes = 0;
        ExpectError(runtime.Initialize(invalid_runtime), EPhysics3DError::kInvalidArgument, "Invalid scratch capacity");
        Require(runtime.Shutdown(), "Failed Initialize Shutdown");
        Require(runtime.Initialize(), "Validation runtime Initialize");
        ExpectError(duplicate.Initialize(), EPhysics3DError::kInvalidState, "Second owner");
        Require(duplicate.Shutdown(), "Second owner failed Shutdown");
        ExpectError(runtime.Initialize(), EPhysics3DError::kInvalidState, "Repeated Initialize");
        Physics3DWorld first, second, invalid_world;
        Physics3DWorldDesc desc;
        desc._max_bodies = 1;
        desc._gravity = Vector3f(0);
        Require(first.Initialize(runtime, desc), "First capacity-1 world Initialize");
        Require(second.Initialize(runtime, desc), "Second capacity-1 world Initialize");
        Physics3DBodyDesc body;
        const auto old_handle = Add(first, body), foreign = Add(second, body);
        Check(old_handle._slot == foreign._slot, "Cross-world test needs equal slot indices");
        Require(first.DestroyBody(old_handle), "Destroy old handle");
        const auto current = Add(first, body);
        Check(old_handle._slot == current._slot && old_handle._generation != current._generation, "Stale test did not reuse slot/generation");
        Physics3DPose wrong_pose;
        wrong_pose._position = Vector3f(7, 8, 9);
        ExpectError(first.SetPose(old_handle, wrong_pose), EPhysics3DError::kInvalidHandle, "Stale handle SetPose");
        ExpectError(first.SetVelocity(old_handle, Vector3f(1), Vector3f(0)), EPhysics3DError::kInvalidHandle, "Stale handle SetVelocity");
        ExpectError(first.DestroyBody(old_handle), EPhysics3DError::kInvalidHandle, "Repeated DestroyBody");
        ExpectError(first.SetPose(foreign, wrong_pose), EPhysics3DError::kInvalidHandle, "Cross-world SetPose");
        ExpectError(second.DestroyBody(current), EPhysics3DError::kInvalidHandle, "Cross-world DestroyBody");
        Physics3DBodyHandle output = current;
        ExpectError(first.CreateBody(body, output), EPhysics3DError::kCapacity, "Body capacity exhausted");
        Check(!output.IsValid() && first.GetBodyCount() == 1, "Capacity failure published handle or changed count");
        Check(Distance(ReadPose(first, current)._position, Vector3f(0)) < kPoseTolerance &&
            Distance(ReadPose(second, foreign)._position, Vector3f(0)) < kPoseTolerance, "Bad handle changed surviving body");
        const float nan = std::numeric_limits<float>::quiet_NaN(), infinity = std::numeric_limits<float>::infinity();
        for (const auto delta : {0.0f, -1.0f, nan, infinity})
            ExpectError(first.Step(delta), EPhysics3DError::kInvalidArgument, "Invalid Step delta");
        auto bad_pose = wrong_pose;
        bad_pose._rotation = Math::Quaternion(0, 0, 0, 0);
        ExpectError(first.SetPose(current, bad_pose), EPhysics3DError::kInvalidArgument, "Zero quaternion SetPose");
        bad_pose = wrong_pose;
        bad_pose._position.x = nan;
        ExpectError(first.SetPose(current, bad_pose), EPhysics3DError::kInvalidArgument, "Non-finite SetPose");
        ExpectError(first.SetVelocity(current, Vector3f(nan, 0, 0), Vector3f(0)), EPhysics3DError::kInvalidArgument, "Non-finite SetVelocity");
        desc._max_bodies = 0;
        ExpectError(invalid_world.Initialize(runtime, desc), EPhysics3DError::kInvalidArgument, "Zero world capacity");
        desc = {};
        desc._gravity.y = nan;
        ExpectError(invalid_world.Initialize(runtime, desc), EPhysics3DError::kInvalidArgument, "Non-finite world gravity");
        invalid_world.Shutdown();
        // Free the slot so the validation checks cannot be masked by a capacity failure.
        Require(first.DestroyBody(current), "Destroy validation body");
        const std::array<std::function<void(Physics3DBodyDesc &)>, 17> invalid_bodies = {
            [](auto &value) { value._half_extents.x = 0; }, [](auto &value) { value._half_extents.y = -1; },
            [nan](auto &value) { value._half_extents.z = nan; }, [](auto &value) { value._shape = EPhysics3DShape::kSphere; value._radius = 0; },
            [](auto &value) { value._shape = EPhysics3DShape::kCapsule; value._cylinder_half_height = -1; },
            [](auto &value) { value._shape = EPhysics3DShape::kCapsule; value._capsule_axis = EPhysics3DAxis(255); },
            [](auto &value) { value._motion = EPhysics3DMotion::kDynamic; value._mass = 0; },
            [](auto &value) { value._mass = -1; }, [nan](auto &value) { value._mass = nan; },
            [infinity](auto &value) { value._center.x = infinity; }, [nan](auto &value) { value._pose._position.y = nan; },
            [](auto &value) { value._pose._rotation = Math::Quaternion(0, 0, 0, 0); },
            [nan](auto &value) { value._pose._rotation.w = nan; }, [](auto &value) { value._friction = -1; },
            [](auto &value) { value._restitution = 2; }, [nan](auto &value) { value._gravity_scale = nan; },
            [](auto &value) { value._motion = EPhysics3DMotion(255); }};
        uint32_t index = 0;
        for (const auto &mutate : invalid_bodies)
        {
            auto invalid = body;
            mutate(invalid);
            output = foreign;
            ExpectError(first.CreateBody(invalid, output), EPhysics3DError::kInvalidArgument, "Invalid body " + std::to_string(index++));
            Check(!output.IsValid() && first.GetBodyCount() == 0 && second.GetBodyCount() == 1, "Invalid body left registration/affected other world");
        }
        const auto replacement = Add(first, body);
        Require(first.DestroyBody(replacement), "Capacity reusable after failures");
        first.Shutdown();
        second.Shutdown();
        Check(first.GetBodyCount() == 0 && second.GetBodyCount() == 0, "World body count failed to clear");
        Finish(runtime, "handles_invalid_capacity");
        Require(runtime.Initialize(), "Same runtime reinitialize");
        Finish(runtime, "runtime_reinitialize");
    }

    void DualWorldCycles()
    {
        float worst_tail_error = 0, worst_zero_error = 0;
        for (uint32_t cycle = 0; cycle < 100; ++cycle)
        {
            Physics3DRuntime runtime;
            Require(runtime.Initialize(), "Cycle runtime Initialize");
            Physics3DWorld first, second;
            Require(first.Initialize(runtime), "Cycle first Initialize");
            Physics3DWorldDesc no_gravity;
            no_gravity._gravity = Vector3f(0);
            Require(second.Initialize(runtime, no_gravity), "Cycle second Initialize");
            Check(runtime.GetWorldCount() == 2, "Expected two independent attached worlds");
            AddFloor(first);
            Physics3DBodyDesc body;
            body._shape = EPhysics3DShape::kSphere;
            body._motion = EPhysics3DMotion::kDynamic;
            body._pose._position = Vector3f(0, 3, 0);
            const auto falling = Add(first, body), floating = Add(second, body);
            for (uint32_t step = 0; step < 600; ++step)
            {
                Require(first.Step(kStep), "Cycle gravity Step");
                Require(second.Step(kStep), "Cycle no-gravity Step");
                const auto pose = ReadPose(first, falling), stable = ReadPose(second, floating);
                if (step >= 480) worst_tail_error = std::max(worst_tail_error, std::abs(pose._position.y - 0.5f));
                worst_zero_error = std::max(worst_zero_error, Distance(stable._position, body._pose._position));
            }
            first.Shutdown();
            Check(runtime.GetWorldCount() == 1 && first.GetBodyCount() == 0, "Destroy A affected world attachment accounting");
            for (int step = 0; step < 20; ++step) Require(second.Step(kStep), "Surviving B Step");
            Check(Distance(ReadPose(second, floating)._position, body._pose._position) < kPoseTolerance, "B changed after destroying A");
            second.Shutdown();
            Finish(runtime, "dual_cycle");
            std::cout << "CYCLE index=" << cycle << " worlds=0 bodies_a=" << first.GetBodyCount() << " bodies_b=" << second.GetBodyCount() << '\n';
        }
        Check(worst_tail_error < kLandingTolerance && worst_zero_error < kPoseTolerance, "Dual-world numeric tolerance failed");
        std::cout << "NUMERIC dual_cycles=100 steps_each=600 tail=120 worst_landing_error=" << worst_tail_error <<
            " worst_zero_gravity_error=" << worst_zero_error << '\n';
    }

    void ShutdownAndRetainedState()
    {
        Physics3DRuntime runtime;
        Require(runtime.Initialize(), "Shutdown runtime Initialize");
        Physics3DWorld world;
        Require(world.Initialize(runtime), "Shutdown world Initialize");
        const auto body = Add(world, {});
        ExpectError(runtime.Shutdown(), EPhysics3DError::kInvalidState, "Shutdown with live world");
        Check(runtime.IsInitialized() && runtime.GetWorldCount() == 1, "Rejected Shutdown destroyed SDK state");
        Physics3DBodyHandle output;
        ExpectError(world.CreateBody({}, output), EPhysics3DError::kInvalidState, "Create after BeginShutdown");
        ExpectError(world.Step(kStep), EPhysics3DError::kInvalidState, "Step after BeginShutdown");
        ExpectError(world.SetPose(body, {}), EPhysics3DError::kInvalidState, "SetPose after BeginShutdown");
        Physics3DWorld forbidden;
        ExpectError(forbidden.Initialize(runtime), EPhysics3DError::kInvalidState, "World after BeginShutdown");
        ReadPose(world, body);
        Require(world.DestroyBody(body), "Cleanup body after BeginShutdown");
        runtime.BeginShutdown();
        runtime.Drain();
        world.Shutdown();
        world.Shutdown();
        Finish(runtime, "shutdown_live_world");
        // Exercise caller misordering without relying on Engine/Application lifetime.
        auto retained_owner = std::make_unique<Physics3DRuntime>();
        Require(retained_owner->Initialize(), "Retained owner Initialize");
        Physics3DWorld survivor;
        Require(survivor.Initialize(*retained_owner), "Retained world Initialize");
        const auto retained_body = Add(survivor, {});
        retained_owner.reset();
        Check(Physics3DRuntime::GetLiveSdkAllocationCount() > 0, "SDK state released under surviving world");
        ReadPose(survivor, retained_body);
        ExpectError(survivor.Step(kStep), EPhysics3DError::kInvalidState, "Owner-destroyed world submission");
        Physics3DRuntime denied;
        ExpectError(denied.Initialize(), EPhysics3DError::kInvalidState, "Second owner while orphan world alive");
        survivor.Shutdown();
        Check(Physics3DRuntime::GetLiveSdkAllocationCount() == 0, "Retained state failed to release on last world Shutdown");
        CheckNoSdkErrors();
        Require(denied.Initialize(), "New owner after retained world teardown");
        Finish(denied, "owner_before_world");
    }

    void ScratchOverflow()
    {
        Physics3DRuntime runtime;
        Physics3DRuntimeDesc runtime_desc;
        runtime_desc._scratch_bytes = 16;
        Require(runtime.Initialize(runtime_desc), "Tiny-scratch runtime Initialize");
        Physics3DWorld world;
        Require(world.Initialize(runtime), "Tiny-scratch world Initialize");
        Physics3DBodyDesc desc;
        desc._motion = EPhysics3DMotion::kDynamic;
        desc._pose._position.y = 3;
        const auto handle = Add(world, desc);
        const auto result = world.Step(kStep);
        ExpectError(result, EPhysics3DError::kCapacity, "Scratch overflow Step");
        const auto pose = ReadPose(world, handle);
        Check(pose._position.y < 3 && world.GetBodyCount() == 1, "Scratch overflow did not finish synchronous update safely");
        std::cout << "NUMERIC scratch_bytes=16 origin_y=" << pose._position.y << " result=" << result._message << '\n';
        world.Shutdown();
        Finish(runtime, "scratch_overflow");
    }
}

#ifdef AILU_PHYSICS3D_TEST_FAULTS
namespace
{
    std::atomic<int> sFaultStage = 0;
    std::mutex sGateMutex;
    std::condition_variable sGateCv;
    bool sGateEnabled = false;
    bool sStepEntered = false;
    bool sReleaseStep = false;
}
namespace Ailu
{
    void Physics3DTestCheckpoint(int stage)
    {
        if (stage == sFaultStage.load()) throw std::runtime_error("Injected Physics3D initialization failure stage " + std::to_string(stage));
        if (stage != 4) return;
        std::unique_lock lock(sGateMutex);
        if (!sGateEnabled) return;
        sStepEntered = true;
        sGateCv.notify_all();
        sGateCv.wait(lock, [] { return sReleaseStep; });
    }
}
namespace
{
    void InitializationRollback()
    {
        for (int stage = 1; stage <= 3; ++stage)
        {
            Physics3DRuntime runtime;
            sFaultStage = stage;
            const auto result = runtime.Initialize();
            sFaultStage = 0;
            ExpectError(result, EPhysics3DError::kSdk, "Injected initialization failure");
            Check(result._message.find("stage " + std::to_string(stage)) != std::string::npos, "Fault injection checkpoint was not reached");
            Check(!runtime.IsInitialized() && runtime.GetWorldCount() == 0, "Failed Initialize published partial owner");
            Finish(runtime, "init_rollback");
            Require(runtime.Initialize(), "Recovery Initialize after injected failure");
            Physics3DWorld world;
            Require(world.Initialize(runtime), "Recovery world Initialize");
            Physics3DBodyDesc body;
            body._motion = EPhysics3DMotion::kDynamic;
            Add(world, body);
            Require(world.Step(kStep), "Recovery Step");
            world.Shutdown();
            Finish(runtime, "init_recovery");
            std::cout << "FAULT stage=" << stage << " rollback=PASS recovery=PASS\n";
        }
    }
    void ConcurrentStepAndDrain()
    {
        Physics3DRuntime runtime;
        Require(runtime.Initialize(), "Concurrency runtime Initialize");
        Physics3DWorld first, second;
        Require(first.Initialize(runtime), "Concurrency first Initialize");
        Require(second.Initialize(runtime), "Concurrency second Initialize");
        Physics3DBodyDesc desc;
        desc._motion = EPhysics3DMotion::kDynamic;
        Add(first, desc);
        Add(second, desc);
        {
            std::lock_guard lock(sGateMutex);
            sGateEnabled = true;
            sStepEntered = false;
            sReleaseStep = false;
        }
        Physics3DResult first_result;
        std::thread step_thread([&] { first_result = first.Step(kStep); });
        std::atomic<bool> drain_started = false, drain_finished = false;
        std::thread drain_thread;
        try
        {
            {
                std::unique_lock lock(sGateMutex);
                Check(sGateCv.wait_for(lock, std::chrono::seconds(10), [] { return sStepEntered; }), "Step checkpoint timed out");
            }
            ExpectError(second.Step(kStep), EPhysics3DError::kBusy, "Concurrent cross-world Step");
            ExpectError(first.Step(kStep), EPhysics3DError::kBusy, "Concurrent same-world Step");
            drain_thread = std::thread([&]
            {
                drain_started = true;
                sGateCv.notify_all();
                runtime.Drain();
                drain_finished = true;
                sGateCv.notify_all();
            });
            {
                std::unique_lock lock(sGateMutex);
                Check(sGateCv.wait_for(lock, std::chrono::seconds(10), [&] { return drain_started.load(); }), "Drain thread did not start");
                Check(!sGateCv.wait_for(lock, std::chrono::milliseconds(100), [&] { return drain_finished.load(); }),
                    "Drain returned before synchronous Step completed");
                sReleaseStep = true;
                sGateCv.notify_all();
            }
            step_thread.join();
            drain_thread.join();
            Require(first_result, "Unblocked Step");
            Check(drain_finished, "Drain did not finish after Step release");
        }
        catch (...)
        {
            {
                std::lock_guard lock(sGateMutex);
                sReleaseStep = true;
                sGateCv.notify_all();
            }
            if (step_thread.joinable()) step_thread.join();
            if (drain_thread.joinable()) drain_thread.join();
            throw;
        }
        {
            std::lock_guard lock(sGateMutex);
            sGateEnabled = false;
        }
        Require(second.Step(kStep), "Cross-world Step after release");
        first.Shutdown();
        second.Shutdown();
        Finish(runtime, "concurrent_step_drain");
    }
}
#endif

int main()
{
    std::cout << std::setprecision(9);
    try
    {
        Run("pose_origin_rotations", PoseRoundTrips);
        Run("shape_landing_geometry", Geometry);
        Run("motion_gravity_sleep_velocity", MotionAndSleep);
        Run("material_friction_restitution", Materials);
        Run("handles_invalid_parameters_capacity", HandlesAndInvalidParameters);
        Run("dual_world_100_cycles", DualWorldCycles);
        Run("shutdown_retained_state", ShutdownAndRetainedState);
        Run("scratch_overflow", ScratchOverflow);
#ifdef AILU_PHYSICS3D_TEST_FAULTS
        Run("initialization_rollback", InitializationRollback);
        Run("concurrent_step_drain", ConcurrentStepAndDrain);
#endif
        Check(Physics3DRuntime::GetLiveSdkAllocationCount() == 0, "Final SDK allocation count is nonzero");
        CheckNoSdkErrors();
        std::cout << "PASS Physics3DWorldSmoke cases=" << sPassedCases << " sdk_allocations=0 sdk_errors=0\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL Physics3DWorldSmoke passed_cases=" << sPassedCases << " reason=" << error.what() <<
            " sdk_allocations=" << Physics3DRuntime::GetLiveSdkAllocationCount() << " sdk_errors=" << Physics3DRuntime::GetSdkErrorCount() << '\n';
        return 1;
    }
}
