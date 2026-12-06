#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Physics/3D/Physics3DWorld.h"
#include <algorithm>
#include <cmath>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::Math;
namespace fs = std::filesystem;
namespace
{
    uint32_t s_checks = 0;
    constexpr float kDt = 1.0f / 60;
    void Check(bool value, const char *message)
    {
        ++s_checks;
        if (!value)
        {
            throw std::runtime_error(message);
        }
    }
    void Require(const Physics3DResult &result, const char *message)
    {
        ++s_checks;
        if (!result)
        {
            throw std::runtime_error(std::string(message) + ": " + result._message);
        }
    }
    struct Fixture
    {
        Physics3DWorld _world;
        explicit Fixture(Physics3DRuntime &runtime, uint32_t capacity = 64)
        {
            Physics3DWorldDesc description;
            description._max_characters = capacity;
            Require(_world.Initialize(runtime, description), "World initialize");
        }
        Physics3DBodyHandle Box(uint64_t entity, Vector3f position, Vector3f half_extents, bool sensor = false, uint8_t layer = 0, uint32_t mask = ~0u,
                                float slope = 0)
        {
            Physics3DBodyDesc description;
            description._user_data = entity;
            description._pose._position = position;
            description._pose._rotation = Quaternion::AngleAxis(slope, Vector3f::kForward);
            description._half_extents = half_extents;
            description._is_trigger = sensor;
            description._layer = layer;
            description._mask = mask;
            Physics3DBodyHandle handle;
            Require(_world.CreateBody(description, handle), "Static fixture Box");
            return handle;
        }
        Physics3DCharacterHandle Character(Vector3f position = Vector3f(0), uint8_t layer = 0, float max_slope = 45)
        {
            Physics3DCharacterDesc description;
            description._pose._position = position;
            description._user_data = 100;
            description._layer = layer;
            description._max_slope_degrees = max_slope;
            Physics3DCharacterHandle handle;
            Require(_world.CreateCharacter(description, handle), "Character create");
            return handle;
        }
        Physics3DCharacterSnapshot Read(Physics3DCharacterHandle handle)
        {
            Physics3DCharacterSnapshot snapshot;
            Require(_world.ReadCharacterSnapshot(handle, snapshot), "Character readback");
            return snapshot;
        }
        void Tick(Physics3DCharacterHandle handle, Vector3f velocity, uint32_t count = 1, bool jump = false)
        {
            for (uint32_t index = 0; index < count; ++index)
            {
                Require(_world.Step(kDt), "Ordinary World fixed step");
                Require(_world.UpdateCharacter(handle, {velocity, jump && index == 0}, kDt), "Character native fixed step");
            }
        }
        void Ground() { Box(1, {0, -0.5f, 0}, {100, 0.5f, 100}); }
    };
    void FlatJumpAndCeiling(Physics3DRuntime &runtime)
    {
        Fixture fixture(runtime);
        fixture.Ground();
        auto character = fixture.Character({0, 0.2f, 0});
        fixture.Tick(character, Vector3f(0), 60);
        auto snapshot = fixture.Read(character);
        Check(snapshot.IsGrounded() && snapshot._support_entity == 1 && snapshot._ground_normal.y > 0.99f, "Native static support identity/normal");
        Check(std::abs(snapshot._description._pose._position.y) < 0.04f, "Resting feet match origin, not capsule center");
        Check(fixture._world.GetBodyCount() == 1 && fixture._world.GetCharacterCount() == 1, "No hidden/proxy body");
        fixture.Tick(character, {2, 0, 0}, 60);
        snapshot = fixture.Read(character);
        Check(std::abs(snapshot._description._pose._position.x - 2) < 0.06f && snapshot.IsGrounded(), "Flat fixed horizontal velocity");
        const auto stopped_x = snapshot._description._pose._position.x;
        fixture.Tick(character, Vector3f(0), 30);
        snapshot = fixture.Read(character);
        Check(std::abs(snapshot._description._pose._position.x - stopped_x) < 0.01f && std::abs(snapshot._velocity.x) < 0.01f,
              "Absent intent stops XZ without sticky previous input");
        fixture.Tick(character, Vector3f(0), 20, true);
        snapshot = fixture.Read(character);
        Check(!snapshot.IsGrounded() && snapshot._description._pose._position.y > 0.7f, "Grounded jump rises under single gravity integration");
        Check(snapshot._contacts_available && !snapshot._contacts_truncated && snapshot._ground_state == EPhysics3DGroundState::kInAir &&
                      snapshot._support_entity == 0,
              "Actual airborne World snapshot has complete proof and engine-empty support identity");
        fixture.Tick(character, Vector3f(0), 100);
        Check(fixture.Read(character).IsGrounded(), "Jump lands");
        fixture.Box(2, {2, 2.3f, 0}, {2, 0.15f, 2});
        float maximum_y = -100;
        for (uint32_t step = 0; step < 90; ++step)
        {
            fixture.Tick(character, Vector3f(0), 1, step == 0);
            maximum_y = std::max(maximum_y, fixture.Read(character)._description._pose._position.y);
        }
        Check(maximum_y > 0.1f && maximum_y < 0.4f, "Ceiling blocks capsule top at native origin height");
        Check(fixture.Read(character).IsGrounded(), "Ceiling jump returns to ground");
        std::cout << "PASS flat_release_jump_ceiling max_y=" << maximum_y << '\n';
    }
    void WallsStepsAndSlope(Physics3DRuntime &runtime, const fs::path &output, bool diagnostic_steps_only = false)
    {
        if (!diagnostic_steps_only)
        {
            Fixture fixture(runtime);
            fixture.Ground();
            fixture.Box(2, {2, 2, 0}, {0.1f, 2, 10});
            auto character = fixture.Character();
            fixture.Tick(character, {2, 0, 2}, 60);
            const auto snapshot = fixture.Read(character);
            Check(snapshot._description._pose._position.x < 1.65f && snapshot._description._pose._position.z > 1.8f && snapshot._blocked,
                  "Actual wall contact blocks X and permits diagonal Z slide");
            // A vertical wall can remove the into-wall component; it cannot add tangential travel beyond 2m/s * 60/60s.
            Check(snapshot._description._pose._position.z <= 2.0f * kDt * 60 + 0.08f,
                  "Diagonal vertical-wall slide cannot gain tangential speed from stair correction");
        }
        for (float height: {0.2f, 1.0f})
        {
            Fixture fixture(runtime);
            fixture.Ground();
            fixture.Box(2, {2, height * 0.5f, 0}, {0.5f, height * 0.5f, 3});
            auto character = fixture.Character();
            float highest = 0;
            std::ofstream rows(output / (height < 0.3f ? "legacy-step-low.csv" : "legacy-step-high.csv"));
            rows << "step,x,y,z,dx,dy,dz,vx,vy,vz,highest,ground_state,normal_x,normal_y,normal_z,support_entity,grounded,blocked,contacts_available,"
                    "contacts_truncated,trigger_count,updates\n";
            rows << std::setprecision(9);
            auto previous = fixture.Read(character);
            for (uint32_t step = 0; step < 120; ++step)
            {
                fixture.Tick(character, {2, 0, 0});
                const auto current = fixture.Read(character);
                const auto &position = current._description._pose._position;
                const auto delta = position - previous._description._pose._position;
                highest = std::max(highest, position.y);
                rows << step + 1 << ',' << position.x << ',' << position.y << ',' << position.z << ',' << delta.x << ',' << delta.y << ',' << delta.z << ','
                     << current._velocity.x << ',' << current._velocity.y << ',' << current._velocity.z << ',' << highest << ','
                     << static_cast<uint32_t>(current._ground_state) << ',' << current._ground_normal.x << ',' << current._ground_normal.y << ','
                     << current._ground_normal.z << ',' << current._support_entity << ',' << current.IsGrounded() << ',' << current._blocked << ','
                     << current._contacts_available << ',' << current._contacts_truncated << ',' << current._trigger_entities.size() << ',' << current._updates
                     << '\n';
                previous = current;
            }
            rows.close();
            const auto snapshot = fixture.Read(character);
            std::cout << std::setprecision(9) << "STAIR_CHECKPOINT height=" << height << " x=" << snapshot._description._pose._position.x
                      << " y=" << snapshot._description._pose._position.y << " z=" << snapshot._description._pose._position.z << " highest=" << highest
                      << " vx=" << snapshot._velocity.x << " vy=" << snapshot._velocity.y << " ground_state=" << static_cast<uint32_t>(snapshot._ground_state)
                      << " normal=" << snapshot._ground_normal.x << ',' << snapshot._ground_normal.y << ',' << snapshot._ground_normal.z
                      << " support=" << snapshot._support_entity << " grounded=" << snapshot.IsGrounded() << " blocked=" << snapshot._blocked
                      << " complete=" << snapshot._contacts_available << " truncated=" << snapshot._contacts_truncated << " updates=" << snapshot._updates
                      << std::endl;
            if (height < 0.3f)
            {
                Check(snapshot._description._pose._position.x > 3.8f && highest > 0.15f, "Native ExtendedUpdate walks allowed step");
            }
            else
            {
                Check(snapshot._description._pose._position.x < 1.25f && snapshot._blocked, "Step above configured height remains blocked");
            }
        }
        if (diagnostic_steps_only)
        {
            return;
        }
        for (float maximum_slope: {45.0f, 20.0f})
        {
            Fixture fixture(runtime);
            fixture.Box(1, {0, 0, 0}, {20, 0.1f, 20}, false, 0, ~0u, 30);
            auto character = fixture.Character({0, 0.3f, 0}, 0, maximum_slope);
            fixture.Tick(character, Vector3f(0), 20);
            const auto snapshot = fixture.Read(character);
            if (maximum_slope > 30)
            {
                Check(snapshot.IsGrounded() && snapshot._ground_normal.y > 0.85f, "Walkable slope uses actual SDK support normal");
                fixture.Tick(character, {2, 0, 0}, 60);
                Check(fixture.Read(character)._description._pose._position.y > 0.8f, "Walkable slope permits uphill movement");
            }
            else
            {
                Check(!snapshot.IsGrounded() && snapshot._ground_state == EPhysics3DGroundState::kOnSteepGround,
                      "Too-steep slope is explicitly not walkable ground");
            }
        }
        std::cout << "PASS wall_slide_steps_and_slope\n";
    }
    void SupportRefreshBoundaries(Physics3DRuntime &runtime)
    {
        Fixture fixture(runtime);
        auto floor = fixture.Box(1, {0, -0.5f, 0}, {10, 0.5f, 8});
        const auto character = fixture.Character({0, 0.2f, 0});
        fixture.Tick(character, Vector3f(0), 30);
        Check(fixture.Read(character).IsGrounded(), "Support-refresh baseline is actual native floor contact");
        Require(fixture._world.SetPose(floor, {{0, -3.5f, 0}, {}}), "Move actual supporting geometry away");
        Check(!fixture.Read(character)._contacts_available, "Geometry edit invalidates proof without advancing");
        fixture.Tick(character, Vector3f(0));
        auto snapshot = fixture.Read(character);
        Check(snapshot._contacts_available && !snapshot._contacts_truncated && !snapshot.IsGrounded() && snapshot._support_entity == 0,
              "Geometry edit refreshes actual support before the next update");
        Require(fixture._world.SetPose(floor, {{0, -0.5f, 0}, {}}), "Restore actual supporting geometry");
        fixture.Tick(character, Vector3f(0), 30);
        Check(fixture.Read(character).IsGrounded(), "Restored native floor provides real support");
        Require(fixture._world.DestroyBody(floor), "Retire actual support BodyID");
        Check(!fixture.Read(character)._contacts_available, "Deleted support cannot retain complete proof");
        fixture.Tick(character, Vector3f(0));
        snapshot = fixture.Read(character);
        Check(snapshot._contacts_available && !snapshot.IsGrounded() && snapshot._support_entity == 0, "Retired support is not dereferenced or reused");
        floor = fixture.Box(2, {0, -0.5f, 0}, {10, 0.5f, 8});
        fixture.Tick(character, Vector3f(0), 30);
        snapshot = fixture.Read(character);
        Check(snapshot.IsGrounded() && snapshot._support_entity == 2, "Recreated floor has its new owned body identity");
        Require(fixture._world.TeleportCharacter(character, {{0, 4, 0}, {}}), "Teleport away from restored support");
        Check(!fixture.Read(character)._contacts_available, "Teleport invalidates support proof immediately");
        fixture.Tick(character, Vector3f(0));
        snapshot = fixture.Read(character);
        Check(snapshot._contacts_available && !snapshot._contacts_truncated && !snapshot.IsGrounded() && snapshot._support_entity == 0,
              "Teleport refreshes support without inventing grounded or empty incomplete evidence");
    }
    void LowStepBaseline(Physics3DRuntime &runtime, const fs::path &output)
    {
        // Public CombatSandbox native geometry; no Scene, Lua, Animator, input smoothing or altered stair settings.
        std::ofstream summary(output / "low-step-summary.json");
        summary << std::setprecision(9) << "{\"tolerance_m\":0.08,\"expected_y\":0.2,\"cases\":[";
        bool all_passed = true;
        bool first_case = true;
        Vector3f no_yaw_position(0);
        for (uint32_t case_index = 0; case_index < 7; ++case_index)
        {
            const float speed = case_index == 1 ? 2.0f : 1.0f;
            const bool nearby_sensor = case_index == 2;
            const bool native_yaw = case_index == 3;
            const double initial_yaw_degrees = case_index == 4 ? 90.0 : (case_index == 5 ? -90.0 : (case_index == 6 ? 180.0 : 0.0));
            Fixture fixture(runtime);
            fixture.Box(1, {0, -0.5f, 0}, {10, 0.5f, 8});
            fixture.Box(2, {1.5f, 0.1f, 2}, {0.5f, 0.1f, 0.6f});
            fixture.Box(3, {4, 1.5f, 0}, {0.25f, 1.5f, 3});
            fixture.Box(4, {0, 0.9f, -2.5f}, {0.5f, 0.9f, 0.5f}, true, 2);
            fixture.Box(5, {1, 0.5f, 0}, {0.5f, 0.5f, 0.5f}, true, 3);
            if (nearby_sensor)
            {
                // Overlaps the capsule's upper portion during the stair transition, outside its supporting volume; no solid response.
                fixture.Box(6, {1.2f, 1.5f, 2}, {0.6f, 0.2f, 0.6f}, true, 2);
            }
            Physics3DCharacterDesc description;
            description._pose._position = {0, 0.2f, 0};
            const double initial_yaw = initial_yaw_degrees * std::acos(-1.0) / 180.0;
            description._pose._rotation = Quaternion(0, static_cast<float>(std::sin(initial_yaw * 0.5)), 0, static_cast<float>(std::cos(initial_yaw * 0.5)));
            description._user_data = 100;
            description._layer = 1;
            description._radius = 0.3f;
            description._cylinder_half_height = 0.5f;
            description._center = {0, 0.8f, 0};
            description._step_height = 0.3f;
            description._max_slope_degrees = 45;
            description._gravity = 9.81f;
            description._max_speed = 2;
            description._jump_speed = 5;
            Physics3DCharacterHandle character;
            Require(fixture._world.CreateCharacter(description, character), "Low-step actual character configuration");
            const char *file_name =
                    native_yaw ? "low-step-speed1-native-yaw.csv"
                               : (nearby_sensor ? "low-step-speed1-nearby-sensor.csv" : (speed == 1 ? "low-step-speed1.csv" : "low-step-speed2.csv"));
            if (case_index >= 4)
            {
                file_name = case_index == 4 ? "low-step-speed1-static-plus90.csv"
                                            : (case_index == 5 ? "low-step-speed1-static-minus90.csv" : "low-step-speed1-static180.csv");
            }
            std::ofstream rows(output / file_name);
            rows << "step,native_yaw,intent_x,intent_z,x,y,z,dx,dy,dz,vx,vy,vz,ground_state,"
                    "normal_x,normal_y,normal_z,support_entity,blocked,contacts_available,contacts_truncated,"
                    "trigger_count,sensor6,updates,rotation_x,rotation_y,rotation_z,rotation_w\n";
            rows << std::setprecision(9);
            auto previous = fixture.Read(character);
            Physics3DCharacterSnapshot approach;
            bool complete = true;
            bool sensor_seen = false;
            bool sensor_stair_seen = false;
            for (uint32_t step = 1; step <= 150; ++step)
            {
                if (native_yaw && (step == 31 || step == 91))
                {
                    auto pose = previous._description._pose;
                    // Same signed yaw/quaternion as Lua math.atan(-facing_x, -facing_z), preserving the current native origin.
                    const double yaw = step == 31 ? std::atan2(-0.0, -1.0) : std::atan2(-1.0, -0.0);
                    pose._rotation = Quaternion(0, static_cast<float>(std::sin(yaw * 0.5)), 0, static_cast<float>(std::cos(yaw * 0.5)));
                    Require(fixture._world.TeleportCharacter(character, pose), "Actual System default clear-velocity yaw teleport at fixed31/91");
                }
                const Vector3f intent = step <= 30 ? Vector3f(0) : (step <= 90 ? Vector3f(0, 0, 2) : Vector3f(speed, 0, 0));
                fixture.Tick(character, intent);
                const auto current = fixture.Read(character);
                const auto &position = current._description._pose._position;
                const auto delta = position - previous._description._pose._position;
                const auto &velocity = current._velocity;
                const bool sensor_overlap = std::find(current._trigger_entities.begin(), current._trigger_entities.end(), 6) != current._trigger_entities.end();
                rows << step << ',' << native_yaw << ',' << intent.x << ',' << intent.z << ',' << position.x << ',' << position.y << ',' << position.z << ','
                     << delta.x << ',' << delta.y << ',' << delta.z << ',' << velocity.x << ',' << velocity.y << ',' << velocity.z << ','
                     << static_cast<uint32_t>(current._ground_state) << ',' << current._ground_normal.x << ',' << current._ground_normal.y << ','
                     << current._ground_normal.z << ',' << current._support_entity << ',' << current._blocked << ',' << current._contacts_available << ','
                     << current._contacts_truncated << ',' << current._trigger_entities.size() << ',' << sensor_overlap << ',' << current._updates << ','
                     << current._description._pose._rotation.x << ',' << current._description._pose._rotation.y << ',' << current._description._pose._rotation.z
                     << ',' << current._description._pose._rotation.w << '\n';
                sensor_seen |= sensor_overlap;
                sensor_stair_seen |= sensor_overlap && step > 90 && position.y > 0.02f && position.x < 1;
                complete &= current._contacts_available && !current._contacts_truncated && current._updates == step;
                if (step == 90)
                {
                    approach = current;
                }
                previous = current;
            }
            rows.close();
            const auto &start = approach._description._pose._position;
            const auto &position = previous._description._pose._position;
            if (case_index == 0)
            {
                no_yaw_position = position;
            }
            const bool yaw_reference_checked = case_index >= 3;
            const bool yaw_invariant = !yaw_reference_checked ||
                                       (std::abs(position.x - no_yaw_position.x) <= 0.08f && std::abs(position.y - no_yaw_position.y) <= 0.08f &&
                                        std::abs(position.z - no_yaw_position.z) <= 0.08f);
            const bool baseline = std::abs(start.x) <= 0.08f && std::abs(start.y) <= 0.08f && std::abs(start.z - 2) <= 0.08f && approach.IsGrounded();
            const bool passed = baseline && complete && std::abs(position.x - speed) <= 0.08f && std::abs(position.y - 0.2f) <= 0.08f &&
                                std::abs(position.z - 2) <= 0.08f && previous.IsGrounded() && previous._support_entity == 2 && sensor_seen == nearby_sensor &&
                                sensor_stair_seen == nearby_sensor && yaw_invariant;
            summary << (first_case ? "" : ",") << "{\"speed_m_s\":" << speed << ",\"initial_yaw_degrees\":" << initial_yaw_degrees
                    << ",\"yaw_reference_checked\":" << (yaw_reference_checked ? "true" : "false")
                    << ",\"yaw_invariant\":" << (yaw_invariant ? "true" : "false") << ",\"native_yaw\":" << (native_yaw ? "true" : "false") << ",\"nearby_sensor\":" << (nearby_sensor ? "true" : "false")
                    << ",\"sensor_seen\":" << (sensor_seen ? "true" : "false") << ",\"sensor_stair_seen\":" << (sensor_stair_seen ? "true" : "false")
                    << ",\"expected_x\":" << speed << ",\"x\":" << position.x << ",\"y\":" << position.y << ",\"z\":" << position.z
                    << ",\"vx\":" << previous._velocity.x << ",\"vy\":" << previous._velocity.y << ",\"support\":" << previous._support_entity
                    << ",\"grounded\":" << (previous.IsGrounded() ? "true" : "false") << ",\"blocked\":" << (previous._blocked ? "true" : "false")
                    << ",\"approach_baseline\":" << (baseline ? "true" : "false") << ",\"complete\":" << (complete ? "true" : "false")
                    << ",\"passed\":" << (passed ? "true" : "false") << '}';
            first_case = false;
            all_passed &= passed;
        }
        summary << "]}\n";
        summary.close();
        Check(all_passed, "Locked low-step position/support oracle at one and two metres per second");
    }
    void FloorSideSensorInvariant(Physics3DRuntime &runtime, const fs::path &output)
    {
        Fixture fixture(runtime);
        fixture.Box(1, {0, -0.5f, 0}, {10, 0.5f, 8});
        // Side contact on the capsule, above the bottom-sphere supporting plane. The sensor supplies no solid step or landing.
        fixture.Box(2, {1, 1, 0}, {0.3f, 0.4f, 0.8f}, true, 2);
        const auto character = fixture.Character({0, 0.2f, 0}, 1);
        fixture.Tick(character, Vector3f(0), 30);
        auto previous = fixture.Read(character);
        bool passed = previous.IsGrounded() && previous._support_entity == 1;
        bool entered = false;
        bool exited = false;
        float maximum_y = 0;
        float maximum_dx_error = 0;
        std::ofstream rows(output / "floor-side-sensor.csv");
        rows << "step,x,y,z,dx,dy,dz,vx,vy,vz,ground_state,support_entity,grounded,blocked,contacts_available,contacts_truncated,sensor2,updates\n";
        rows << std::setprecision(9);
        for (uint32_t step = 1; step <= 60; ++step)
        {
            fixture.Tick(character, {2, 0, 0});
            const auto current = fixture.Read(character);
            const auto &position = current._description._pose._position;
            const auto delta = position - previous._description._pose._position;
            const bool overlaps = std::find(current._trigger_entities.begin(), current._trigger_entities.end(), 2) != current._trigger_entities.end();
            exited |= entered && !overlaps;
            entered |= overlaps;
            maximum_y = std::max(maximum_y, std::abs(position.y));
            maximum_dx_error = std::max(maximum_dx_error, std::abs(delta.x - 2 * kDt));
            passed &= current._contacts_available && !current._contacts_truncated && current.IsGrounded() && current._support_entity == 1 &&
                      !current._blocked && current._updates == step + 30 && std::abs(position.x - 2 * kDt * step) < 0.01f && std::abs(position.y) < 0.04f &&
                      std::abs(position.z) < 0.01f && std::abs(delta.x - 2 * kDt) < 1.0e-4f;
            rows << step << ',' << position.x << ',' << position.y << ',' << position.z << ',' << delta.x << ',' << delta.y << ',' << delta.z << ','
                 << current._velocity.x << ',' << current._velocity.y << ',' << current._velocity.z << ',' << static_cast<uint32_t>(current._ground_state)
                 << ',' << current._support_entity << ',' << current.IsGrounded() << ',' << current._blocked << ',' << current._contacts_available << ','
                 << current._contacts_truncated << ',' << overlaps << ',' << current._updates << '\n';
            previous = current;
        }
        rows.close();
        passed &= entered && exited;
        std::ofstream summary(output / "floor-side-sensor-summary.json");
        summary << std::setprecision(9) << "{\"expected_x\":2,\"expected_y\":0,\"x\":" << previous._description._pose._position.x
                << ",\"y\":" << previous._description._pose._position.y << ",\"maximum_abs_y\":" << maximum_y << ",\"maximum_dx_error\":" << maximum_dx_error
                << ",\"entered\":" << (entered ? "true" : "false") << ",\"exited\":" << (exited ? "true" : "false")
                << ",\"passed\":" << (passed ? "true" : "false") << "}\n";
        summary.close();
        Check(passed, "Floor side sensor only overlaps without stair displacement, speed gain or false support");
    }
    void AirFilterMovement(Physics3DRuntime &runtime, const fs::path &output)
    {
        // Same geometry/filter/start/intent as the public fault replay, without Scene, Lua or renderer.
        std::ofstream summary(output / "air-filter-summary.json");
        summary << std::setprecision(9) << "{\"expected_x\":302,\"tolerance_m\":0.06,\"cases\":[";
        bool all_passed = true;
        bool first_case = true;
        for (const bool sensor: {false, true})
        {
            Fixture fixture(runtime);
            Require(fixture._world.SetLayerCollision(0, 1, false), "Actual fault matrix excludes floor and wall from layer1 character");
            fixture.Box(1, {300, -0.5f, 0}, {10, 0.5f, 5}, false, 0);
            fixture.Box(4, {304, 1.5f, 0}, {0.25f, 1.5f, 3}, false, 0);
            if (sensor)
            {
                fixture.Box(3, {301, 1, 0}, {0.3f, 1, 1}, true, 2);
            }
            const auto character = fixture.Character({300, 0.2f, 0}, 1);
            std::ofstream rows(output / (sensor ? "air-filter-with-sensor.csv" : "air-filter-without-sensor.csv"));
            rows << "step,x,y,z,dx,dy,dz,vx,vy,vz,ground_state,support_entity,blocked,contacts_available,contacts_truncated,trigger_count,sensor3,updates\n";
            rows << std::setprecision(9);
            auto previous = fixture.Read(character);
            bool complete = true;
            bool no_solid_contact = true;
            bool sensor_entered = false;
            bool sensor_exited = false;
            for (uint32_t step = 1; step <= 60; ++step)
            {
                fixture.Tick(character, {2, 0, 0});
                auto current = fixture.Read(character);
                const auto &position = current._description._pose._position;
                const auto delta = position - previous._description._pose._position;
                const auto &velocity = current._velocity;
                const bool overlaps = std::find(current._trigger_entities.begin(), current._trigger_entities.end(), 3) != current._trigger_entities.end();
                rows << step << ',' << position.x << ',' << position.y << ',' << position.z << ',' << delta.x << ',' << delta.y << ',' << delta.z << ','
                     << velocity.x << ',' << velocity.y << ',' << velocity.z << ',' << static_cast<uint32_t>(current._ground_state) << ','
                     << current._support_entity << ',' << current._blocked << ',' << current._contacts_available << ',' << current._contacts_truncated << ','
                     << current._trigger_entities.size() << ',' << overlaps << ',' << current._updates << '\n';
                sensor_entered |= overlaps;
                sensor_exited |= sensor_entered && !overlaps;
                complete &= current._contacts_available && !current._contacts_truncated;
                no_solid_contact &= !current._blocked && current._support_entity == 0 && current._ground_state == EPhysics3DGroundState::kInAir;
                previous = std::move(current);
            }
            rows.close();
            const auto &position = previous._description._pose._position;
            const bool passed = complete && no_solid_contact && previous._updates == 60 && std::abs(position.x - 302) < 0.06f && std::abs(position.z) < 0.01f &&
                                position.y < -3 && (sensor ? sensor_entered && sensor_exited : !sensor_entered);
            if (!first_case)
            {
                summary << ',';
            }
            summary << "{\"with_sensor\":" << (sensor ? "true" : "false") << ",\"x\":" << position.x << ",\"y\":" << position.y << ",\"z\":" << position.z
                    << ",\"complete\":" << (complete ? "true" : "false") << ",\"no_solid_contact\":" << (no_solid_contact ? "true" : "false")
                    << ",\"sensor_entered\":" << (sensor_entered ? "true" : "false") << ",\"sensor_exited\":" << (sensor_exited ? "true" : "false")
                    << ",\"passed\":" << (passed ? "true" : "false") << '}';
            first_case = false;
            all_passed &= passed;
            std::cout << "AIR_FILTER sensor=" << sensor << " x=" << position.x << " y=" << position.y << " complete=" << complete
                      << " no_solid_contact=" << no_solid_contact << " passed=" << passed << '\n';
        }
        {
            Fixture fixture(runtime);
            fixture.Box(3, {301, 1, 0}, {0.3f, 1, 1}, true, 2);
            Physics3DCharacterDesc description;
            description._pose._position = {301, 0.2f, 0};
            description._gravity = 0;
            description._layer = 1;
            description._user_data = 100;
            Physics3DCharacterHandle character;
            Require(fixture._world.CreateCharacter(description, character), "Stationary zero-gravity character starts inside native sensor");
            fixture.Tick(character, Vector3f(0));
            const auto current = fixture.Read(character);
            const bool overlaps = std::find(current._trigger_entities.begin(), current._trigger_entities.end(), 3) != current._trigger_entities.end();
            const bool passed = SqrMagnitude(current._description._pose._position - description._pose._position) < 1e-12f &&
                                SqrMagnitude(current._velocity) < 1e-12f && current._updates == 1 && current._contacts_available &&
                                !current._contacts_truncated && overlaps && current._ground_state == EPhysics3DGroundState::kInAir &&
                                current._support_entity == 0 && !current.IsGrounded();
            summary << ",{\"kind\":\"stationary_zero_gravity_sensor\",\"x\":" << current._description._pose._position.x
                    << ",\"y\":" << current._description._pose._position.y << ",\"trigger3\":" << (overlaps ? "true" : "false")
                    << ",\"complete\":" << (current._contacts_available ? "true" : "false")
                    << ",\"truncated\":" << (current._contacts_truncated ? "true" : "false") << ",\"support\":" << current._support_entity
                    << ",\"grounded\":" << (current.IsGrounded() ? "true" : "false") << ",\"passed\":" << (passed ? "true" : "false") << '}';
            std::cout << "AIR_FILTER stationary_sensor trigger=" << overlaps << " complete=" << current._contacts_available << " passed=" << passed << '\n';
            all_passed &= passed;
        }
        summary << "]}\n";
        summary.close();
        Check(all_passed, "Sensor movement and stationary membership preserve actual nonblocking native contact semantics");
    }
    void SensorsLayersAndLifetime(Physics3DRuntime &runtime)
    {
        Fixture fixture(runtime, 2);
        fixture.Ground();
        fixture.Box(2, {2, 1, 0}, {0.4f, 1, 1}, true);
        auto character = fixture.Character(Vector3f(0), 1);
        bool entered = false, exited = false;
        for (uint32_t step = 0; step < 120; ++step)
        {
            fixture.Tick(character, {2, 0, 0});
            const auto snapshot = fixture.Read(character);
            const bool overlaps = std::find(snapshot._trigger_entities.begin(), snapshot._trigger_entities.end(), 2) != snapshot._trigger_entities.end();
            Check(snapshot._contacts_available && !snapshot._contacts_truncated, "Sensor membership requires complete current native contact state");
            entered |= overlaps;
            exited |= entered && !overlaps;
        }
        Check(entered && exited && fixture.Read(character)._description._pose._position.x > 3.8f, "Native sensor overlap does not block movement");
        std::array<uint32_t, 32> masks;
        Require(fixture._world.ReadLayerCollisionMasks(masks), "Read runtime matrix");
        auto invalid_masks = masks;
        invalid_masks[1] &= ~1u;
        Check(!fixture._world.SetLayerCollisionMasks(invalid_masks), "Asymmetric matrix refused atomically");
        std::array<uint32_t, 32> unchanged;
        Require(fixture._world.ReadLayerCollisionMasks(unchanged), "Matrix read after invalid edit");
        Check(unchanged == masks, "Invalid matrix leaves old state unchanged");
        Check(fixture.Read(character)._contacts_available, "Completed native update supplies contact proof");
        Require(fixture._world.SetLayerCollisionMasks(masks), "Identical matrix no-op");
        Check(fixture.Read(character)._contacts_available, "Identical matrix retains existing contact proof");
        Require(fixture._world.SetLayerCollision(0, 1, false), "Injected actual layer fault");
        Check(!fixture.Read(character)._contacts_available, "Changed pair filter invalidates proof before any new step");
        Require(fixture._world.TeleportCharacter(character, {{0, 0.2f, 0}, {}}), "Teleport for filter test");
        Check(!fixture.Read(character)._contacts_available, "Teleport cannot report old grounded/support/contact evidence");
        fixture.Tick(character, Vector3f(0), 60);
        Check(fixture.Read(character)._description._pose._position.y < -1 && !fixture.Read(character).IsGrounded(), "Faulted matrix fails ground oracle");
        Require(fixture._world.SetLayerCollisionMasks(masks), "Repair original matrix");
        Check(!fixture.Read(character)._contacts_available, "Changed complete matrix invalidates proof without implicit synchronization");
        Require(fixture._world.TeleportCharacter(character, {{0, 0.2f, 0}, {}}), "Teleport for repaired replay");
        fixture.Tick(character, Vector3f(0), 60);
        Check(fixture.Read(character).IsGrounded(), "Same fixed replay ground oracle passes after real repair");
        const auto second = fixture.Character({10, 0, 0});
        Physics3DCharacterHandle sentinel{123, 456, 789};
        Check(!fixture._world.CreateCharacter({}, sentinel) && sentinel._world == 123 && sentinel._generation == 456, "Capacity leaves output unchanged");
        Require(fixture._world.DestroyCharacter(second), "Destroy second character");
        Check(!fixture._world.DestroyCharacter(second), "Old character generation rejects repeated destroy");
        const auto replacement = fixture.Character({10, 0, 0});
        Check(second._slot == replacement._slot && second._generation != replacement._generation, "Slot reuse changes generation");
        Physics3DCharacterSnapshot preserved;
        preserved._world_epoch = 123;
        Check(!fixture._world.ReadCharacterSnapshot(second, preserved) && preserved._world_epoch == 123, "Stale read preserves output");
        Physics3DCharacterIntent invalid;
        invalid._horizontal_velocity = {0, 1, 0};
        Check(!fixture._world.UpdateCharacter(character, invalid, kDt), "Intent Y rejected");
        invalid._horizontal_velocity = {7, 0, 0};
        Check(!fixture._world.UpdateCharacter(character, invalid, kDt), "Speed above authoring limit rejected without clamping");
        fixture._world.Shutdown();
        Require(fixture._world.Initialize(runtime), "New World epoch");
        Check(!fixture._world.ReadCharacterSnapshot(character, preserved), "Old World handle cannot revive");
        Check(fixture._world.GetCharacterCount() == 0, "World shutdown releases all virtual characters");
        Physics3DCharacterDesc bad;
        bad._radius = std::numeric_limits<float>::quiet_NaN();
        Check(!Physics3DWorld::ValidateCharacterDescription(bad), "Nonfinite character config rejected without SDK creation");
        Physics3DCollisionConfig configuration;
        Require(Physics3DWorld::ValidateCollisionConfig(configuration), "Default named configuration");
        configuration._names[1] = configuration._names[0];
        Check(!Physics3DWorld::ValidateCollisionConfig(configuration), "Duplicate layer name refused");
        std::cout << "PASS sensors_layer_fault_repair_capacity_generation_epoch\n";
    }
}// namespace
int main(int argc, char **argv)
{
    const std::string mode = argc == 3 ? argv[2] : "";
    const bool focused = mode == "air-filter" || mode == "low-step" || mode == "stair-diagnostic";
    if ((argc != 2 && !focused) || !fs::path(argv[1]).is_absolute() || fs::exists(argv[1]))
    {
        std::cerr << "Usage: Physics3DCharacterSmoke <fresh-absolute-output> [air-filter|low-step|stair-diagnostic]\n";
        return 2;
    }
    fs::create_directories(argv[1]);
    Allocator::Init();
    LogMgr::Init();
    if (mode == "stair-diagnostic")
    {
        LogMgr::Get().AddAppender(new FileAppender);
    }
    int result = 0;
    try
    {
        Physics3DRuntime runtime;
        Require(runtime.Initialize(), "Runtime initialize");
        if (mode == "stair-diagnostic")
        {
            // Temporary diagnostic order: preserve both original failing groups' evidence before rethrowing the first original assertion.
            std::exception_ptr original_failure;
            try
            {
                WallsStepsAndSlope(runtime, fs::path(argv[1]), true);
            }
            catch (const std::exception &error)
            {
                if (std::string(error.what()) != "Native ExtendedUpdate walks allowed step" &&
                    std::string(error.what()) != "Step above configured height remains blocked")
                {
                    throw;// Do not continue a diagnostic batch after unexpected API, allocation or SDK failure.
                }
                std::cerr << "STAIR_DIAGNOSTIC legacy original failure: " << error.what() << std::endl;
                original_failure = std::current_exception();
            }
            try
            {
                LowStepBaseline(runtime, fs::path(argv[1]));
            }
            catch (const std::exception &error)
            {
                if (std::string(error.what()) != "Locked low-step position/support oracle at one and two metres per second")
                {
                    throw;
                }
                std::cerr << "STAIR_DIAGNOSTIC low-step original failure: " << error.what() << std::endl;
                if (!original_failure)
                {
                    original_failure = std::current_exception();
                }
            }
            try
            {
                FloorSideSensorInvariant(runtime, fs::path(argv[1]));
            }
            catch (const std::exception &error)
            {
                if (std::string(error.what()) != "Floor side sensor only overlaps without stair displacement, speed gain or false support")
                {
                    throw;
                }
                std::cerr << "STAIR_DIAGNOSTIC floor-side-sensor original failure: " << error.what() << std::endl;
                if (!original_failure)
                {
                    original_failure = std::current_exception();
                }
            }
            if (original_failure)
            {
                std::rethrow_exception(original_failure);
            }
        }
        else
        {
            if (!focused)
            {
                FlatJumpAndCeiling(runtime);
                WallsStepsAndSlope(runtime, fs::path(argv[1]));
                SensorsLayersAndLifetime(runtime);
            }
            if (mode != "low-step")
            {
                AirFilterMovement(runtime, fs::path(argv[1]));
            }
            if (mode != "air-filter")
            {
                LowStepBaseline(runtime, fs::path(argv[1]));
                SupportRefreshBoundaries(runtime);
                FloorSideSensorInvariant(runtime, fs::path(argv[1]));
            }
        }
        Check(runtime.GetWorldCount() == 0, "All character Worlds released before runtime shutdown");
        Require(runtime.Shutdown(), "Runtime shutdown");
        Check(Physics3DRuntime::GetLiveSdkAllocationCount() == 0 && Physics3DRuntime::GetSdkErrorCount() == 0, "SDK cleanup and no native assertion");
        std::ofstream(fs::path(argv[1]) / "report.json") << "{\"checks\":" << s_checks << ",\"failures\":0}\n";
        std::cout << "Physics3DCharacterSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "Physics3DCharacterSmoke FAIL checks=" << s_checks << " error=" << error.what() << '\n';
        result = 1;
    }
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
