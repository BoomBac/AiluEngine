// T00: Script System Regression Baseline
// Covers: RunString/RunFile, engine bindings, lifecycle, multi-instance,
//         error handling, hot reload baseline, Entity handle API
//
// All instance state verification goes through Lua globals (RunString +
// GetGlobalInt/Bool/Number), avoiding direct sol::table access that would
// pull Lua C API symbols into the test executable.
//
// Usage: ScriptRegression.exe [--verbose]
// Exit code: 0 = all tests passed, 1 = test failure, 2 = Lua backend disabled

#include "Framework/Common/Log.h"
#include "Framework/Common/LogAppender.h"
#include <Framework/Common/Log.h>
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include <Framework/Common/AssetSystem.h>
#include "AssetSystemTestAccess.h"
#include <Framework/Common/TimeMgr.h>
#include <Framework/Common/FileWatcher.h>
#include <Framework/Script/ScriptSystem.h>
#include <Framework/Script/ScriptEntity.h>
#include <Assets/AssetDatabase.h>
#include <Assets/ScriptAsset.h>
#include <Scene/Scene.h>
#include <Physics/2D/Physics2DComponents.h>
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/AnimationComponents.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/Components/AudioComponents.h"
#include "Scene/Components/SpriteComponents.h"
#include <Physics/2D/Physics2DSystem.h>

#include <cmath>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <stdexcept>

namespace fs = std::filesystem;
class ScriptSceneGuard
{
public:
    explicit ScriptSceneGuard(Ailu::SceneManagement::Scene &scene) : _scene(scene) {}
    ~ScriptSceneGuard() { Ailu::ScriptSystem::Get().OnSceneDestroyed(&_scene); }
private:
    Ailu::SceneManagement::Scene &_scene;
};
using namespace Ailu;

// ============================================================================
// Test infrastructure (same style as ScriptSmoke.cpp + Test.cpp)
// ============================================================================
namespace
{
    static bool s_verbose = false;

    struct TestStats
    {
        u32 _passed = 0u;
        u32 _failed = 0u;
    };

    bool Check(bool condition, std::string_view message)
    {
        if (!condition)
        {
            std::cerr << "  FAIL: " << message << std::endl;
            return false;
        }
        if (s_verbose)
            std::cout << "  OK:   " << message << std::endl;
        return true;
    }

    void RunTest(TestStats &stats, const char *name, bool (*test_func)())
    {
        std::cout << "[" << name << "]" << std::endl;
        bool passed = false;
        try
        {
            passed = test_func();
        }
        catch (const std::exception &e)
        {
            std::cerr << "  EXCEPTION: " << e.what() << std::endl;
            passed = false;
        }
        catch (...)
        {
            std::cerr << "  UNKNOWN EXCEPTION" << std::endl;
            passed = false;
        }

        std::cout << "  Result: " << (passed ? "PASS" : "FAIL") << std::endl;
        if (passed)
            ++stats._passed;
        else
            ++stats._failed;
    }

    fs::path ScriptPath(const char *name)
    {
        return fs::path(AILU_SOURCE_ROOT) / "Engine" / "Res" / "Scripts" / name;
    }

    fs::path LuaDeclarationPath()
    {
        return fs::path(AILU_SOURCE_ROOT) / ".ailu" / "lua" / "ailu_engine.lua";
    }

    ECS::ScriptComponent &AddScript(SceneManagement::Scene &scene, ECS::Entity entity, const String &path)
    {
        const Guid script_guid = Guid::Generate();
        AssetCommitEntry candidate;
        candidate._guid = script_guid;
        candidate._object = MakeRef<ScriptAsset>(path);
        if (!Ailu::AssetSystemTestAccess::Registry(AssetSystem::Get()).CommitGroup(script_guid, {std::move(candidate)}, {},
                                                                   EAssetUpdateReason::kInitialLoad)._success)
        {
            throw std::runtime_error("Generated script registration failed");
        }
        return scene.GetRegister().AddComponent<ECS::ScriptComponent>(entity, script_guid);
    }
} // namespace

// ============================================================================
// Test 1: Basic Lua Execution
// ============================================================================
bool TestBasicLua()
{
    auto &ss = ScriptSystem::Get();

    // 1a. RunString: execute code and read back globals
    if (!Check(ss.RunString("reg_runstring_val = 99", "test_runstring"),
               "RunString should succeed"))
        return false;
    if (!Check(ss.GetGlobalInt("reg_runstring_val", -1) == 99,
               "RunString: global should be 99"))
        return false;

    // 1b. time.time binding
    TimeMgr::TickTimeSinceLoad = 42.0f;
    ss.Tick(0.016f);
    if (!Check(ss.RunString("reg_time_val = time.time", "test_time"),
               "RunString for time.time should succeed"))
        return false;
    f64 time_val = ss.GetGlobalNumber("reg_time_val", -1.0);
    if (!Check(std::fabs(time_val - 42.0) < 1e-6,
               "time.time should return " + std::to_string(time_val) + " (expected 42.0)"))
        return false;

    // 1c. time.delta_time binding
    if (!Check(ss.RunString("reg_dt_val = time.delta_time", "test_dt"),
               "RunString for time.delta_time should succeed"))
        return false;
    f64 dt_val = ss.GetGlobalNumber("reg_dt_val", -1.0);
    if (!Check(std::fabs(dt_val - 0.016) < 1e-6,
               "time.delta_time should return " + std::to_string(dt_val) + " (expected 0.016)"))
        return false;

    // 1d. time.fixed_delta_time binding
    if (!Check(ss.RunString("reg_fdt_val = time.fixed_delta_time", "test_fdt"),
               "RunString for time.fixed_delta_time should succeed"))
        return false;

    // 1e. time.render_alpha binding
    if (!Check(ss.RunString("reg_ra_val = time.render_alpha", "test_ra"),
               "RunString for time.render_alpha should succeed"))
        return false;

    // 1f. engine.log_info() binding (should not crash)
    if (!Check(ss.RunString("engine.log_info('T00 regression: basic log test')", "test_log"),
               "engine.log_info() should succeed"))
        return false;

    // 1g. RunFile: load test_basic.lua standalone
    fs::path basic_path = ScriptPath("test_basic.lua");
    if (!Check(fs::exists(basic_path), "test_basic.lua file should exist"))
        return false;
    if (!Check(ss.RunFile(basic_path.string()), "RunFile(test_basic.lua) should succeed"))
        return false;
    if (!Check(ss.GetGlobalBool("test_basic_loaded", false),
               "test_basic.lua: test_basic_loaded should be true"))
        return false;

    return true;
}

// ============================================================================
// Test 2: Script Lifecycle (on_create/on_fixed_update/on_update/on_late_update/on_destroy)
// ============================================================================
bool TestLifecycle()
{
    auto &ss = ScriptSystem::Get();

    // Reset the lifecycle global record
    ss.RunString("lifecycle_record = {}; reg_lc_done = false");

    SceneManagement::Scene scene("RegTest_Lifecycle", false);

    ScriptSceneGuard scene_guard(scene);
    ECS::Entity entity = scene.AddObject("LifecycleEntity");
    if (!Check(entity != ECS::kInvalidEntity, "Entity creation should succeed"))
        return false;

    fs::path script_path = ScriptPath("test_lifecycle.lua");
    if (!Check(fs::exists(script_path), "test_lifecycle.lua should exist"))
        return false;

    auto &comp = AddScript(scene, entity, script_path.string());

    // Drive lifecycle in order
    ss.FixedUpdateComponent(&scene, entity, comp, 0.02f);   // on_create + on_fixed_update
    ss.UpdateComponent(&scene, entity, comp, 0.016f);        // on_update
    ss.LateUpdateComponent(&scene, entity, comp, 0.016f, 0.5f); // on_late_update
    ss.DestroyComponent(&scene, entity, comp);                 // on_destroy

    // Count each event from the global lifecycle_record
    ss.RunString(
        "reg_lc_init = 0; reg_lc_fixed = 0; reg_lc_update = 0; "
        "reg_lc_late = 0; reg_lc_destroy = 0; "
        "reg_lc_order_str = ''; "
        "for _, v in ipairs(lifecycle_record) do "
        "  if v == 'on_create' then reg_lc_init = reg_lc_init + 1 "
        "  elseif v == 'on_fixed_update' then reg_lc_fixed = reg_lc_fixed + 1 "
        "  elseif v == 'on_update' then reg_lc_update = reg_lc_update + 1 "
        "  elseif v == 'on_late_update' then reg_lc_late = reg_lc_late + 1 "
        "  elseif v == 'on_destroy' then reg_lc_destroy = reg_lc_destroy + 1 "
        "  end; "
        "  reg_lc_order_str = reg_lc_order_str .. v .. '|'; "
        "end; "
        "reg_lc_total = #lifecycle_record");

    bool all_ok = true;
    all_ok &= Check(ss.GetGlobalInt("reg_lc_init", -1) == 1,
                    "on_create count: " + std::to_string(ss.GetGlobalInt("reg_lc_init", -1)));
    all_ok &= Check(ss.GetGlobalInt("reg_lc_fixed", -1) == 1,
                    "on_fixed_update count: " + std::to_string(ss.GetGlobalInt("reg_lc_fixed", -1)));
    all_ok &= Check(ss.GetGlobalInt("reg_lc_update", -1) == 1,
                    "on_update count: " + std::to_string(ss.GetGlobalInt("reg_lc_update", -1)));
    all_ok &= Check(ss.GetGlobalInt("reg_lc_late", -1) == 1,
                    "on_late_update count: " + std::to_string(ss.GetGlobalInt("reg_lc_late", -1)));
    all_ok &= Check(ss.GetGlobalInt("reg_lc_destroy", -1) == 1,
                    "on_destroy count: " + std::to_string(ss.GetGlobalInt("reg_lc_destroy", -1)));
    all_ok &= Check(ss.GetGlobalInt("reg_lc_total", -1) == 5,
                    "Total lifecycle events: " + std::to_string(ss.GetGlobalInt("reg_lc_total", -1)));

    // Verify order: on_create first, on_destroy last
    ss.RunString(
        "reg_lc_first_ok = (lifecycle_record[1] == 'on_create'); "
        "reg_lc_last_ok = (lifecycle_record[#lifecycle_record] == 'on_destroy')");
    all_ok &= Check(ss.GetGlobalBool("reg_lc_first_ok", false),
                    "First event should be on_create");
    all_ok &= Check(ss.GetGlobalBool("reg_lc_last_ok", false),
                    "Last event should be on_destroy");

    return all_ok;
}

// ============================================================================
// Test 3: Scene destruction clears Lua event subscriptions
// ============================================================================
bool TestSceneDestroyedClearsSubscriptions()
{
    auto &ss = ScriptSystem::Get();
    const fs::path script_path = ScriptPath("test_input_subscription.lua");
    if (!Check(fs::exists(script_path), "test_input_subscription.lua should exist"))
        return false;

    ss.RunString("reg_input_subscription_count = 0");
    {
        SceneManagement::Scene scene("RegTest_InputSubscription", false);
        ScriptSceneGuard scene_guard(scene);
        const ECS::Entity entity = scene.AddObject("InputSubscriptionEntity");
        auto &component = AddScript(scene, entity, script_path.string());
        ss.FixedUpdateComponent(&scene, entity, component, 0.02f);
        ss.GetInput().NotifyPerformed("Spawn");
        if (!Check(ss.GetGlobalInt("reg_input_subscription_count", -1) == 1,
                   "Initial action subscription should fire once"))
            return false;

        ss.OnSceneDestroyed(&scene);
        ss.GetInput().NotifyPerformed("Spawn");
        if (!Check(ss.GetGlobalInt("reg_input_subscription_count", -1) == 1,
                   "Destroyed scene subscription should not fire"))
            return false;
    }

    {
        SceneManagement::Scene scene("RegTest_InputSubscription_Restart", false);
        ScriptSceneGuard scene_guard(scene);
        const ECS::Entity entity = scene.AddObject("InputSubscriptionEntity");
        auto &component = AddScript(scene, entity, script_path.string());
        ss.FixedUpdateComponent(&scene, entity, component, 0.02f);
        ss.GetInput().NotifyPerformed("Spawn");
        if (!Check(ss.GetGlobalInt("reg_input_subscription_count", -1) == 2,
                   "Restarted scene action subscription should fire once"))
            return false;
        ss.OnSceneDestroyed(&scene);
    }

    return true;
}

// ============================================================================
// Test 4: Multiple Entity Instance State Isolation
// ============================================================================
bool TestMultipleInstance()
{
    auto &ss = ScriptSystem::Get();

    // Reset globals
    ss.RunString("reg_inst_counter_A = -999; reg_inst_counter_B = -999; "
                 "reg_inst_fixed_A = -999; reg_inst_fixed_B = -999");

    SceneManagement::Scene scene("RegTest_MultiInstance", false);

    ScriptSceneGuard scene_guard(scene);

    ECS::Entity entity_a = scene.AddObject("InstanceA");
    ECS::Entity entity_b = scene.AddObject("InstanceB");
    if (!Check(entity_a != ECS::kInvalidEntity && entity_b != ECS::kInvalidEntity,
               "Both entities should be created"))
        return false;

    // Set distinct names for the Lua-side global-key dispatch
    if (auto *tag_a = scene.GetRegister().GetComponent<ECS::TagComponent>(entity_a))
        tag_a->_name = "InstanceA";
    if (auto *tag_b = scene.GetRegister().GetComponent<ECS::TagComponent>(entity_b))
        tag_b->_name = "InstanceB";

    fs::path script_path = ScriptPath("test_instance_state.lua");
    if (!Check(fs::exists(script_path), "test_instance_state.lua should exist"))
        return false;

    AddScript(scene, entity_a, script_path.string());
    AddScript(scene, entity_b, script_path.string());
    auto *comp_a = scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity_a);
    auto *comp_b = scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity_b);
    if (!Check(comp_a != nullptr && comp_b != nullptr, "Script components should be created"))
        return false;

    // Initialize both (on_create runs, sets counter=0 and writes to globals)
    ss.FixedUpdateComponent(&scene, entity_a, *comp_a, 0.02f);
    ss.FixedUpdateComponent(&scene, entity_b, *comp_b, 0.02f);

    // Verify initialization: both counters should be 0
    if (!Check(ss.GetGlobalInt("reg_inst_counter_InstanceA", -999) == 0,
               "Entity A counter init: " + std::to_string(ss.GetGlobalInt("reg_inst_counter_InstanceA", -999))))
        return false;
    if (!Check(ss.GetGlobalInt("reg_inst_counter_InstanceB", -999) == 0,
               "Entity B counter init: " + std::to_string(ss.GetGlobalInt("reg_inst_counter_InstanceB", -999))))
        return false;

    // Update Entity A: 3 times, Entity B: 1 time
    ss.UpdateComponent(&scene, entity_a, *comp_a, 0.016f);
    ss.UpdateComponent(&scene, entity_a, *comp_a, 0.016f);
    ss.UpdateComponent(&scene, entity_a, *comp_a, 0.016f);
    ss.UpdateComponent(&scene, entity_b, *comp_b, 0.016f);

    bool all_ok = true;
    all_ok &= Check(ss.GetGlobalInt("reg_inst_counter_InstanceA", -999) == 3,
                    "Entity A counter after 3 updates: " +
                    std::to_string(ss.GetGlobalInt("reg_inst_counter_InstanceA", -999)));
    all_ok &= Check(ss.GetGlobalInt("reg_inst_counter_InstanceB", -999) == 1,
                    "Entity B counter after 1 update: " +
                    std::to_string(ss.GetGlobalInt("reg_inst_counter_InstanceB", -999)));

    // FixedUpdate counters: both got 1 (from initialization)
    all_ok &= Check(ss.GetGlobalInt("reg_inst_fixed_InstanceA", -999) == 1,
                    "Entity A fixed_counter: " +
                    std::to_string(ss.GetGlobalInt("reg_inst_fixed_InstanceA", -999)));
    all_ok &= Check(ss.GetGlobalInt("reg_inst_fixed_InstanceB", -999) == 1,
                    "Entity B fixed_counter: " +
                    std::to_string(ss.GetGlobalInt("reg_inst_fixed_InstanceB", -999)));

    // Cleanup
    ss.DestroyComponent(&scene, entity_a, *comp_a);
    ss.DestroyComponent(&scene, entity_b, *comp_b);

    return all_ok;
}

// ============================================================================
// Test 5: Shared ScriptPrototype
// ============================================================================
bool TestSharedPrototype()
{
    auto &ss = ScriptSystem::Get();
    ss.RunString("reg_prototype_top_level_count = 0");

    SceneManagement::Scene scene("RegTest_SharedPrototype", false);

    ScriptSceneGuard scene_guard(scene);
    fs::path script_path = ScriptPath("test_prototype.lua");
    if (!Check(fs::exists(script_path), "test_prototype.lua should exist"))
        return false;

    Vector<ECS::Entity> entities;
    entities.reserve(10u);
    Guid shared_script_guid;
    for (u32 index = 0u; index < 10u; ++index)
    {
        const ECS::Entity entity = scene.AddObject(std::format("PrototypeEntity{}", index));
        if (!Check(entity != ECS::kInvalidEntity, "Prototype test entity should be created"))
            return false;
        entities.push_back(entity);
        if (index == 0u)
            shared_script_guid = AddScript(scene, entity, script_path.string())._script_asset;
        else
            scene.GetRegister().AddComponent<ECS::ScriptComponent>(entity, shared_script_guid);
    }

    for (const ECS::Entity entity : entities)
    {
        auto *component = scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity);
        if (!Check(component != nullptr, "Prototype test ScriptComponent should be created"))
            return false;
        ss.FixedUpdateComponent(&scene, entity, *component, 0.02f);
    }

    bool all_ok = Check(ss.GetGlobalInt("reg_prototype_top_level_count", -1) == 1,
                        "Shared ScriptPrototype top-level chunk should execute once for 10 entities");
    for (const ECS::Entity entity : entities)
    {
        auto *component = scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity);
        ss.DestroyComponent(&scene, entity, *component);
    }
    return all_ok;
}

// ============================================================================
// Test 6: Script Facade API
// ============================================================================
bool TestFacadeApi()
{
    auto &ss = ScriptSystem::Get();
    ss.RunString("reg_facade_started = false; reg_facade_position_ok = false; reg_facade_guid_ok = false; reg_facade_find_name_ok = false; "
                 "reg_facade_spawn_safe = false; reg_facade_main_camera_safe = false; reg_facade_time_ok = false; "
                 "reg_facade_input_safe = false; reg_facade_rigidbody_safe = false; reg_facade_raycast_safe = false; "
                 "reg_facade_audio_service_safe = false; "
                 "reg_facade_sprite_ok = false; reg_facade_animator_ok = false; reg_facade_audio_ok = false; "
                 "reg_facade_camera_ok = false; reg_facade_asset_handle_ok = false");

    SceneManagement::Scene scene("RegTest_Facade", false);

    ScriptSceneGuard scene_guard(scene);
    const ECS::Entity entity = scene.AddObject("FacadeEntity");
    fs::path script_path = ScriptPath("test_facade.lua");
    if (!Check(entity != ECS::kInvalidEntity && fs::exists(script_path), "Facade test entity and script should exist"))
        return false;

    scene.GetRegister().AddComponent<ECS::SpriteRendererComponent>(entity);
    scene.GetRegister().AddComponent<ECS::CSkeletonMesh>(entity);
    scene.GetRegister().AddComponent<ECS::AnimatorComponent>(entity);
    scene.GetRegister().AddComponent<ECS::AudioSourceComponent>(entity);
    scene.GetRegister().AddComponent<ECS::CCamera>(entity);
    if (auto *tag = scene.GetRegister().GetComponent<ECS::TagComponent>(entity)) tag->_tag = "MainCamera";
    auto &component = AddScript(scene, entity, script_path.string());
    ss.FixedUpdateComponent(&scene, entity, component, 0.02f);

    bool all_ok = true;
    all_ok &= Check(ss.GetGlobalBool("reg_facade_started", false), "Script facade on_create should execute");
    all_ok &= Check(ss.GetGlobalBool("reg_facade_position_ok", false),
                    "ScriptTransform position property should use the formal Transform API");
    all_ok &= Check(ss.GetGlobalBool("reg_facade_guid_ok", false), "ScriptScene should find an entity by persistent Guid");
    all_ok &= Check(ss.GetGlobalBool("reg_facade_find_name_ok", false), "ScriptScene should find an entity by name");
    all_ok &= Check(ss.GetGlobalBool("reg_facade_spawn_safe", false), "ScriptScene should safely reject an empty prefab");
    all_ok &= Check(ss.GetGlobalBool("reg_facade_asset_handle_ok", false), "Asset handles should hide GUID and path APIs");
    all_ok &= Check(ss.GetGlobalBool("reg_facade_main_camera_safe", false), "ScriptScene should expose the main_camera property");
    all_ok &= Check(ss.GetGlobalBool("reg_facade_time_ok", false), "ScriptTime properties should be available");
    all_ok &= Check(ss.GetGlobalBool("reg_facade_input_safe", false), "ScriptInput should safely handle an absent InputSystem");
    all_ok &= Check(ss.GetGlobalBool("reg_facade_rigidbody_safe", false), "ScriptEntity should expose a safe RigidBody2D facade");
    all_ok &= Check(ss.GetGlobalBool("reg_facade_raycast_safe", false), "ScriptPhysics2D should safely handle an empty raycast");
    all_ok &= Check(ss.GetGlobalBool("reg_facade_audio_service_safe", false),
                    "ScriptAudio should safely reject an empty clip");
    all_ok &= Check(ss.GetGlobalBool("reg_facade_sprite_ok", false), "ScriptEntity should expose the SpriteRenderer facade");
    all_ok &= Check(ss.GetGlobalBool("reg_facade_animator_ok", false), "ScriptEntity should expose the Animator facade");
    all_ok &= Check(ss.GetGlobalBool("reg_facade_audio_ok", false), "ScriptEntity should expose the AudioSource facade");
    all_ok &= Check(ss.GetGlobalBool("reg_facade_camera_ok", false), "ScriptCamera properties should update the real camera");
    ss.DestroyComponent(&scene, entity, component);
    return all_ok;
}

// ============================================================================
// Test 7: AHT-generated LuaLS declarations stay synchronized with bindings
// ============================================================================
bool TestGeneratedLuaDeclarations()
{
    auto &ss = ScriptSystem::Get();
    if (!Check(ss.RunString("reg_t05_render_alpha_binding = time.render_alpha >= 0.0", "test_t05_binding"),
               "Generated ScriptTime binding should be callable"))
        return false;
    if (!Check(ss.GetGlobalBool("reg_t05_render_alpha_binding", false),
               "Generated ScriptTime binding should return a number"))
        return false;

    const fs::path declaration_path = LuaDeclarationPath();
    if (!Check(fs::exists(declaration_path), "AHT should generate .ailu/lua/ailu_engine.lua"))
        return false;
    const fs::path lua_directory = declaration_path.parent_path();
    const auto read_declaration = [](const fs::path &path) {
        std::ifstream declaration_file(path);
        return std::string(std::istreambuf_iterator<char>(declaration_file), {});
    };
    const std::string declaration = read_declaration(declaration_path) +
                                    read_declaration(lua_directory / "scriptengine.lua") +
                                    read_declaration(lua_directory / "scriptentity.lua") +
                                    read_declaration(lua_directory / "scriptcamera.lua") +
                                    read_declaration(lua_directory / "scriptrigidbody2d.lua") +
                                    read_declaration(lua_directory / "scriptscene.lua") +
                                    read_declaration(lua_directory / "scripttime.lua") +
                                    read_declaration(lua_directory / "scriptinput.lua") +
                                    read_declaration(lua_directory / "scriptphysics2d.lua") +
                                    read_declaration(lua_directory / "scriptassetvalue.lua") +
                                    read_declaration(lua_directory / "scriptspriterenderer.lua") +
                                     read_declaration(lua_directory / "scriptanimator.lua") +
                                     read_declaration(lua_directory / "scriptaudiosource.lua") +
                                     read_declaration(lua_directory / "scriptaudio.lua");
    bool all_ok = true;
    all_ok &= Check(declaration.find("function Widget(reference) end") != std::string::npos &&
                        declaration.find("function InputAction(reference) end") != std::string::npos &&
                        declaration.find("---@overload fun(reference: string): ScriptAssetValue") != std::string::npos,
                    "LuaLS asset declarations should expose Widget/Input defaults and optional reference parameters");
    all_ok &= Check(declaration.find("---@class ScriptTime") != std::string::npos,
                    "LuaLS declarations should contain ScriptTime");
    all_ok &= Check(declaration.find("---@type ScriptTime\ntime = {}") != std::string::npos,
                    "LuaLS declarations should contain the generated time global");
    all_ok &= Check(declaration.find("---@type ScriptEngine\nengine = {}") != std::string::npos,
                    "LuaLS declarations should contain the generated engine global");
    all_ok &= Check(declaration.find("---@type ScriptPhysics2D\nphysics2d = {}") != std::string::npos,
                    "LuaLS declarations should contain the generated physics2d global");
    all_ok &= Check(declaration.find("---@type ScriptCamera\ncamera = {}") != std::string::npos,
                    "LuaLS declarations should contain the generated camera global");
    all_ok &= Check(declaration.find("---@type ScriptAudio\naudio = {}") != std::string::npos,
                    "LuaLS declarations should contain the generated audio global");
    all_ok &= Check(declaration.find("function ScriptTime:get_render_alpha() end") != std::string::npos,
                    "LuaLS declarations should contain generated get_render_alpha API");
    all_ok &= Check(declaration.find("---@type ScriptInput\ninput = {}") != std::string::npos,
                    "LuaLS declarations should contain the generated input global");
    all_ok &= Check(declaration.find("---@field rigid_body2d ScriptRigidBody2D|nil") != std::string::npos,
                    "LuaLS declarations should contain ScriptEntity rigidbody2d property");
    all_ok &= Check(declaration.find("---@field velocity Vec2") != std::string::npos,
                    "LuaLS declarations should contain ScriptRigidBody2D velocity property");
    all_ok &= Check(declaration.find("function ScriptRigidBody2D:add_torque(torque) end") != std::string::npos,
                    "LuaLS declarations should contain ScriptRigidBody2D torque API");
    all_ok &= Check(declaration.find("---@return ScriptRaycastHit2D|nil") != std::string::npos,
                    "LuaLS declarations should contain the optional raycast hit result");
    all_ok &= Check(declaration.find("function ScriptPhysics2D.raycast(origin, direction, distance, layer_mask) end") != std::string::npos,
                    "LuaLS declarations should contain ScriptPhysics2D raycast API");
    all_ok &= Check(declaration.find("function ScriptInput:pressed(action_name) end") != std::string::npos,
                    "LuaLS declarations should contain generated input pressed API");
    all_ok &= Check(declaration.find("function ScriptInput:released(action_name) end") != std::string::npos,
                    "LuaLS declarations should contain generated input released API");
    all_ok &= Check(declaration.find("function ScriptInput:down(action_name) end") != std::string::npos,
                    "LuaLS declarations should contain generated input down API");
    all_ok &= Check(declaration.find("function ScriptInput:axis(action_name) end") != std::string::npos,
                    "LuaLS declarations should contain generated input axis API");
    all_ok &= Check(declaration.find("function ScriptInput:axis2(action_name) end") != std::string::npos,
                    "LuaLS declarations should contain generated input axis2 API");
    all_ok &= Check(declaration.find("---@field position Vec3") != std::string::npos,
                    "LuaLS declarations should contain ScriptTransform position property");
    all_ok &= Check(declaration.find("---@field fov number") != std::string::npos &&
                        declaration.find("---@field orthographic_size number") != std::string::npos,
                    "LuaLS declarations should contain ScriptCamera properties");
    all_ok &= Check(declaration.find("---@field sprite ScriptSpriteRenderer|nil") != std::string::npos &&
                        declaration.find("---@field animator ScriptAnimator|nil") != std::string::npos &&
                        declaration.find("---@field audio ScriptAudioSource|nil") != std::string::npos,
                    "LuaLS declarations should contain T08 Entity component facades");
    all_ok &= Check(declaration.find("function ScriptAnimator:play(name) end") != std::string::npos &&
                        declaration.find("---@field speed number") != std::string::npos,
                    "LuaLS declarations should contain ScriptAnimator API");
    all_ok &= Check(declaration.find("function ScriptAudioSource:play() end") != std::string::npos &&
                        declaration.find("---@field volume number") != std::string::npos,
                    "LuaLS declarations should contain ScriptAudioSource API");
    all_ok &= Check(declaration.find("function ScriptSpriteRenderer:set_order(order) end") != std::string::npos &&
                        declaration.find("---@field visible boolean") != std::string::npos &&
                        declaration.find("---@field color Color") != std::string::npos,
                    "LuaLS declarations should contain ScriptSpriteRenderer API");
    all_ok &= Check(declaration.find("---@field valid boolean") != std::string::npos &&
                        declaration.find("function ScriptAssetValue:get_guid() end") == std::string::npos &&
                        declaration.find("function ScriptAssetValue:get_path() end") == std::string::npos,
                    "LuaLS declarations should expose Asset Handle validity without GUID/path strings");
    all_ok &= Check(declaration.find("function ScriptTransform:set_position(position) end") != std::string::npos,
                    "LuaLS declarations should contain generated ScriptTransform position setter");
    all_ok &= Check(declaration.find("function ScriptScene:find(name) end") != std::string::npos,
                    "LuaLS declarations should contain ScriptScene find API");
    all_ok &= Check(declaration.find("function ScriptScene:find_guid(guid) end") != std::string::npos,
                    "LuaLS declarations should contain ScriptScene find_guid API");
    all_ok &= Check(declaration.find("function ScriptScene:spawn(prefab) end") != std::string::npos,
                    "LuaLS declarations should contain ScriptScene spawn API");
    all_ok &= Check(declaration.find("---@field main_camera ScriptCamera") != std::string::npos,
                    "LuaLS declarations should contain ScriptScene main_camera property");
    all_ok &= Check(declaration.find("function ScriptAudio.play_one_shot(clip, position) end") != std::string::npos &&
                        declaration.find("function ScriptAudio.stop_music() end") != std::string::npos,
                    "LuaLS declarations should contain ScriptAudio global APIs");
    all_ok &= Check(declaration.find("function AiluScript:on_create() end") != std::string::npos &&
                        declaration.find("function AiluScript:on_enable() end") != std::string::npos &&
                        declaration.find("function AiluScript:on_fixed_update(dt) end") != std::string::npos &&
                        declaration.find("function AiluScript:on_update(dt) end") != std::string::npos &&
                        declaration.find("function AiluScript:on_late_update(dt, render_alpha) end") != std::string::npos &&
                        declaration.find("function AiluScript:on_disable() end") != std::string::npos &&
                        declaration.find("function AiluScript:on_destroy() end") != std::string::npos &&
                        declaration.find("function AiluScript:on_reload() end") != std::string::npos,
                    "LuaLS declarations should contain the complete lower-snake lifecycle API");
    return all_ok;
}

// ============================================================================
// Test 6: Lua Error Handling
// ============================================================================
bool TestErrorHandling()
{
    auto &ss = ScriptSystem::Get();

    // Reset globals
    ss.RunString("reg_err_init_called = false; reg_err_update_tried = false; "
                 "reg_err_healthy_counter = -1");

    SceneManagement::Scene scene("RegTest_ErrorHandling", false);

    ScriptSceneGuard scene_guard(scene);

    ECS::Entity entity_a = scene.AddObject("ErrorEntity");
    ECS::Entity entity_b = scene.AddObject("HealthyEntity");
    if (!Check(entity_a != ECS::kInvalidEntity && entity_b != ECS::kInvalidEntity,
               "Both entities should be created"))
        return false;

    if (auto *tag_b = scene.GetRegister().GetComponent<ECS::TagComponent>(entity_b))
        tag_b->_name = "HealthyEntity";

    fs::path error_path = ScriptPath("test_error.lua");
    fs::path healthy_path = ScriptPath("test_instance_state.lua");
    if (!Check(fs::exists(error_path) && fs::exists(healthy_path),
               "Test script files should exist"))
        return false;

    AddScript(scene, entity_a, error_path.string());
    AddScript(scene, entity_b, healthy_path.string());
    auto *comp_a = scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity_a);
    auto *comp_b = scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity_b);
    if (!Check(comp_a != nullptr && comp_b != nullptr, "Script components should be created"))
        return false;

    // Initialize both
    ss.FixedUpdateComponent(&scene, entity_a, *comp_a, 0.02f);
    ss.FixedUpdateComponent(&scene, entity_b, *comp_b, 0.02f);

    bool all_ok = true;
    all_ok &= Check(ss.GetGlobalBool("reg_err_init_called", false),
                    "Error script on_create should be called");

    // Update Entity A (error script) — must NOT crash the process
    ss.UpdateComponent(&scene, entity_a, *comp_a, 0.016f);

    // The error script set reg_err_update_tried=true in on_update BEFORE error()
    all_ok &= Check(ss.GetGlobalBool("reg_err_update_tried", false),
                    "Error script on_update should be reached (error() called after flag is set)");

    // Entity B (healthy) must still work normally
    ss.UpdateComponent(&scene, entity_b, *comp_b, 0.016f);
    ss.UpdateComponent(&scene, entity_b, *comp_b, 0.016f);

    all_ok &= Check(ss.GetGlobalInt("reg_inst_counter_HealthyEntity", -1) == 2,
                    "Healthy script counter after 2 updates: " +
                    std::to_string(ss.GetGlobalInt("reg_inst_counter_HealthyEntity", -1)) +
                    " (expected 2) — other script's error must not affect it");

    // Record current baseline behavior: the error script's instance is not
    // fault-isolated. It is still callable, and the error is per-invocation.
    // This is expected behavior for T00.

    // Cleanup
    ss.DestroyComponent(&scene, entity_a, *comp_a);
    ss.DestroyComponent(&scene, entity_b, *comp_b);

    return all_ok;
}

// ============================================================================
// Test 5: Hot Reload Baseline (record current behavior only)
// ============================================================================
bool TestHotReloadBaseline()
{
    auto &ss = ScriptSystem::Get();

    fs::path script_path = ScriptPath("test_basic.lua");
    if (!Check(fs::exists(script_path), "test_basic.lua should exist"))
        return false;

    // Reset global set by test_basic.lua
    ss.RunString("test_basic_loaded = false");

    SceneManagement::Scene scene("RegTest_HotReload", false);

    ScriptSceneGuard scene_guard(scene);
    ECS::Entity entity = scene.AddObject("ReloadEntity");
    if (!Check(entity != ECS::kInvalidEntity, "Entity creation should succeed"))
        return false;

    auto &comp = AddScript(scene, entity, script_path.string());

    // Initialize — triggers LoadComponentInstance which records the file version
    ss.FixedUpdateComponent(&scene, entity, comp, 0.02f);

    bool all_ok = true;
    all_ok &= Check(ss.GetGlobalBool("test_basic_loaded", false),
                    "Script instance should be initialized");

    // 5a. Simulate a file change and verify the hot-reload queue processes
    ss.OnScriptFileChanged(script_path);
    ss.Tick(0.016f); // Process the reload queue

    // Verify engine doesn't crash after reload processing
    all_ok &= Check(true, "Engine survived hot-reload queue processing");

    // 5b. Verify component still works after reload notification
    ss.UpdateComponent(&scene, entity, comp, 0.016f);
    all_ok &= Check(ss.GetGlobalBool("test_basic_loaded", false),
                    "Script instance should still be initialized after hot reload");

    // NOTE: Current implementation triggers RunFile() on reload but does NOT
    // automatically rebuild ScriptComponent instances. Components re-check
    // version in EnsureComponentReady() on the next update cycle.
    // This is the baseline behavior recorded for T08 improvement.

    // Cleanup
    ss.DestroyComponent(&scene, entity, comp);

    return all_ok;
}

bool TestTrackedFilePolling()
{
    const char *root = std::getenv("AILU_SCRIPT_TEST_ROOT");
    const fs::path directory = (root ? fs::path(root) : fs::path("F:/AiluEngine/TestArtifacts/game-creation-toolkit/m2/script-regression")) /
                               Guid::Generate().ToString();
    fs::create_directories(directory);
    const fs::path watched = directory / "watched.lua", unrelated = directory / "unrelated.lua", added = directory / "added.lua";
    const auto write = [](const fs::path &path, const char *source)
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << source;
        file.close();
        return !file.fail();
    };
    if (!Check(write(watched, "return 1") && write(unrelated, "return 1"), "Write watcher fixture"))
        return false;
    FileWatchService watcher;
    watcher.AddDirectory(directory);
    watcher.Snapshot();
    const auto watched_time = fs::last_write_time(watched), unrelated_time = fs::last_write_time(unrelated);
    if (!Check(write(watched, "return 2") && write(unrelated, "return 2"), "Modify both watched files"))
        return false;
    fs::last_write_time(watched, watched_time + std::chrono::seconds(2));
    fs::last_write_time(unrelated, unrelated_time + std::chrono::seconds(2));
    const auto matches = [](const Vector<FileChangeEvent> &events, FileChangeType type, const fs::path &path)
    {
        return events.size() == 1u && events.front()._type == type && fs::path(events.front()._path).filename() == path.filename();
    };
    const Vector<fs::path> watched_files{watched};
    bool ok = Check(matches(watcher.PollFiles(watched_files), FileChangeType::kModified, watched), "Poll only the selected file");
    ok &= Check(matches(watcher.PollChanges(), FileChangeType::kModified, unrelated), "Full poll retains unrelated changes");
    ok &= Check(watcher.PollFiles(watched_files).empty(), "Unchanged selected file emits no event");
    if (!Check(write(added, "return 3"), "Create previously unknown file"))
        return false;
    const Vector<fs::path> added_files{added};
    ok &= Check(matches(watcher.PollFiles(added_files), FileChangeType::kAdded, added), "Unknown file emits Added");
    fs::remove(added);
    ok &= Check(matches(watcher.PollFiles(added_files), FileChangeType::kRemoved, added), "Deleted file emits Removed");
    if (!Check(write(added, "return 4"), "Recreate deleted file"))
        return false;
    ok &= Check(matches(watcher.PollFiles(added_files), FileChangeType::kAdded, added), "Recreated file emits Added");
    ok &= Check(watcher.PollFiles(added_files).empty(), "Unchanged recreated file emits no event");
    return ok;
}

bool TestScriptRenameDispatch()
{
    const char *root = std::getenv("AILU_SCRIPT_TEST_ROOT");
    const fs::path directory = (root ? fs::path(root) : fs::path("F:/AiluEngine/TestArtifacts/game-creation-toolkit/m2/script-regression")) /
                               Guid::Generate().ToString();
    fs::create_directories(directory);
    const fs::path old_path = directory / "old.lua", new_path = directory / "new.lua";
    std::ofstream(old_path, std::ios::binary) << "return {}";
    auto &scripts = ScriptSystem::Get();
    SceneManagement::Scene scene("RegTest_ScriptRename", false);
    ScriptSceneGuard guard(scene);
    const auto entity = scene.AddObject("RenameEntity");
    if (!Check(entity != ECS::kInvalidEntity, "Create rename fixture entity"))
        return false;
    auto &component = AddScript(scene, entity, old_path.string());
    scripts.UpdateComponent(&scene, entity, component, 0.016f);
    const Guid script = component._script_asset;
    if (!Check(scripts.GetScriptReloadStatus(script)._status == "ready", "Load original script before rename"))
        return false;
    FileWatchService watcher;
    watcher.AddDirectory(directory);
    watcher.Snapshot();
    fs::rename(old_path, new_path);
    const auto changes = watcher.PollChanges();
    if (!Check(changes.size() == 1u && changes[0]._type == FileChangeType::kRenamed &&
               fs::path(changes[0]._old_path).filename() == old_path.filename(), "Full poll identifies the rename"))
        return false;
    ResourceReloadService reload;
    FileChangeDispatcher dispatcher;
    dispatcher.SetReloadService(&reload);
    dispatcher.Dispatch(changes[0]);
    const auto status = scripts.GetScriptReloadStatus(script);
    const bool ok = Check(status._status == "failed" && status._message.find("removed") != String::npos,
                          "Rename dispatch notifies the old loaded script path");
    scripts.DestroyComponent(&scene, entity, component);
    return ok;
}

bool TestFileReloadContract()
{
    auto &ss = ScriptSystem::Get();
    const char *root = std::getenv("AILU_SCRIPT_TEST_ROOT");
    const fs::path directory = (root ? fs::path(root) : fs::path("F:/AiluEngine/TestArtifacts/game-creation-toolkit/m2/script-regression")) /
                               Guid::Generate().ToString();
    fs::create_directories(directory);
    const fs::path path = directory / "Reload.lua";
    auto write = [&](const char *source)
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << source;
        return file.good();
    };
    const char *initial = "local S = {}\r\n"
        "function S:on_create() self.state = { count = 0, wide = 9007199254740993 } end\r\n"
        "function S:on_update() self.state.count = self.state.count + 1; reg_m2_sum = (reg_m2_sum or 0) + self.state.count end\r\n"
        "function S:on_reload() reg_m2_reload = (reg_m2_reload or 0) + 1 end\r\n"
        "return S";
    if (!Check(write(initial), "Write private initial source"))
        return false;
    String error;
    ss.RunString("reg_m2_sum = 0; reg_m2_reload = 0; reg_m2_compile_effect = false");
    bool ok = Check(ss.ValidateScriptSource("reg_m2_compile_effect = true; return {}", "compile_only", error), "Compile valid source") &&
              Check(!ss.GetGlobalBool("reg_m2_compile_effect"), "Validation must not execute source") &&
              Check(!ss.ValidateScriptSource("local = ", "bad", error), "Reject syntax error");
    SceneManagement::Scene scene("RegTest_FileReload", false);
    ScriptSceneGuard guard(scene);
    const auto a = scene.AddObject("A");
    const auto b = scene.AddObject("B");
    if (!Check(a != ECS::kInvalidEntity && b != ECS::kInvalidEntity, "Create reload entities"))
        return false;
    const Guid script = AddScript(scene, a, path.string())._script_asset;
    scene.GetRegister().AddComponent<ECS::ScriptComponent>(b, script);
    auto update = [&]()
    {
        ss.UpdateComponent(&scene, a, *scene.GetRegister().GetComponent<ECS::ScriptComponent>(a), 0.016f);
        ss.UpdateComponent(&scene, b, *scene.GetRegister().GetComponent<ECS::ScriptComponent>(b), 0.016f);
    };
    update();
    const auto first = ss.GetScriptReloadStatus(script);
    ok &= Check(first._source_hash == "ab2b6e044b404c59", "Hash raw CRLF bytes without a trailing newline");
    ok &= Check(first._status == "ready" && first._generation > 0u && first._adopted_count == 2u && first._observed_count == 2u,
                "Both instances adopt and observe the initial prototype");
    ok &= Check(write("local = broken"), "Write syntax error");
    ss.OnScriptFileChanged(path);
    ss.Tick(0.016f);
    const auto broken = ss.GetScriptReloadStatus(script);
    ok &= Check(broken._status == "failed" && broken._active_hash == first._active_hash &&
                broken._source_hash != broken._active_hash && !broken._message.empty(), "Syntax failure retains active prototype");
    update();
    ok &= Check(ss.GetGlobalInt("reg_m2_sum") == 6, "Old instances continue after syntax error");
    ok &= Check(write(R"lua(
        local S = {}
        function S:on_create() self.state = { count = 0 } end
        function S:on_reload()
            assert(math.type(self.state.wide) == "integer" and self.state.wide == 9007199254740993)
            reg_m2_reload = reg_m2_reload + 1
        end
        function S:on_update() self.state.count = self.state.count + 10; reg_m2_sum = reg_m2_sum + self.state.count end
        return S
    )lua"), "Write repaired source");
    ss.OnScriptFileChanged(path);
    ss.Tick(0.016f);
    update();
    const auto repaired = ss.GetScriptReloadStatus(script);
    ok &= Check(repaired._status == "ready" && repaired._generation > first._generation && repaired._observed_count == 2u &&
                repaired._source_hash == repaired._active_hash && ss.GetGlobalInt("reg_m2_sum") == 30 &&
                ss.GetGlobalInt("reg_m2_reload") == 2, "Repair preserves independent scalar state");
    ss.OnScriptFileChanged(path);
    ss.Tick(0.016f);
    ok &= Check(ss.GetScriptReloadStatus(script)._generation == repaired._generation && ss.GetGlobalInt("reg_m2_reload") == 2,
                "Duplicate file notification does not reload");
    ss.RunString("reg_m2_global_write = false");
    ok &= Check(write("reg_m2_global_write = true; return {}"), "Write unsafe global candidate");
    ss.OnScriptFileChanged(path);
    ss.Tick(0.016f);
    const auto unsafe = ss.GetScriptReloadStatus(script);
    ok &= Check(unsafe._status == "restart_required" && unsafe._active_hash == repaired._active_hash &&
                !ss.GetGlobalBool("reg_m2_global_write"), "Reject direct global writes during reload");
    ok &= Check(write("local S = {}; function S:on_reload() error('M2_INIT_FAILURE') end; return S"), "Write failing reload");
    ss.OnScriptFileChanged(path);
    ss.Tick(0.016f);
    const auto failed = ss.GetScriptReloadStatus(script);
    ok &= Check(failed._status == "restart_required" && failed._failed_count == 2u &&
                failed._message.find("M2_INIT_FAILURE") != String::npos, "Initialization failure stops affected instances");
    ss.DestroyComponent(&scene, a, *scene.GetRegister().GetComponent<ECS::ScriptComponent>(a));
    ss.DestroyComponent(&scene, b, *scene.GetRegister().GetComponent<ECS::ScriptComponent>(b));
    return ok;
}

// ============================================================================
// Test 6: ScriptEntity API
// ============================================================================
bool TestEntityApi()
{
    auto &ss = ScriptSystem::Get();

    // Reset globals
    ss.RunString("reg_ent_init_ok = false; reg_ent_valid = false; "
                 "reg_ent_pos_x = -999; reg_ent_update_ok = false; "
                 "reg_ent_last_dt = -999");

    SceneManagement::Scene scene("RegTest_EntityApi", false);

    ScriptSceneGuard scene_guard(scene);
    ECS::Entity entity = scene.AddObject("HandleEntity");
    if (!Check(entity != ECS::kInvalidEntity, "Entity creation should succeed"))
        return false;

    if (auto *tag = scene.GetRegister().GetComponent<ECS::TagComponent>(entity))
        tag->_name = "HandleEntity";

    // Set entity position for verification (ScriptTransform::GetLocalPosition reads _local_transform._position)
    if (auto *transform = scene.GetRegister().GetComponent<ECS::TransformComponent>(entity))
    {
        transform->_local_transform._position = Vector3f(1.0f, 2.0f, 3.0f);
    }

    fs::path script_path = ScriptPath("test_basic.lua");
    auto &comp = AddScript(scene, entity, script_path.string());

    // Initialize + first update
    ss.FixedUpdateComponent(&scene, entity, comp, 0.02f);
    ss.UpdateComponent(&scene, entity, comp, 0.016f);

    bool all_ok = true;

    // Check globals set by test_basic.lua's on_create
    all_ok &= Check(ss.GetGlobalBool("reg_ent_init_HandleEntity", false),
                    "Entity handle: on_create should set init flag");
    all_ok &= Check(ss.GetGlobalBool("reg_ent_valid_HandleEntity", false),
                    "Entity handle: is_valid() should return true");
    all_ok &= Check(std::fabs(ss.GetGlobalNumber("reg_ent_pos_x_HandleEntity", -999.0) - 1.0) < 1e-6,
                    "Entity handle: get_position()[1] should be 1.0");

    // Check globals set by test_basic.lua's on_update
    all_ok &= Check(ss.GetGlobalBool("reg_ent_update_HandleEntity", false),
                    "Entity handle: on_update should set update flag");
    all_ok &= Check(std::fabs(ss.GetGlobalNumber("reg_ent_last_dt_HandleEntity", -999.0) - 0.016) < 1e-6,
                    "Entity handle: on_update dt should be 0.016");

    // Verify the current ScriptEntity API.
    ScriptEntity handle;
    handle._scene = &scene;
    handle._entity = entity;
    all_ok &= Check(handle.IsValid(), "ScriptEntity::IsValid() should be true");
    all_ok &= Check(handle.GetName() == "HandleEntity",
                    "ScriptEntity::GetName() should return 'HandleEntity'");
    auto pos = handle.GetTransform().GetLocalPosition();
    all_ok &= Check(std::fabs(pos[0] - 1.0f) < 1e-6f && std::fabs(pos[1] - 2.0f) < 1e-6f,
                    "ScriptEntity::GetTransform().GetLocalPosition() should return (1,2,3)");

    // Verify invalid handle
    ScriptEntity invalid_handle;
    invalid_handle._scene = nullptr;
    invalid_handle._entity = ECS::kInvalidEntity;
    all_ok &= Check(!invalid_handle.IsValid(), "Null ScriptEntity should report invalid");

    // Cleanup
    ss.DestroyComponent(&scene, entity, comp);

    return all_ok;
}

// ============================================================================
// T07: Physics2D callback routing (direct dispatch)
// ============================================================================
bool TestPhysicsCallbackDispatch()
{
    auto &ss = ScriptSystem::Get();

    // Reset the per-entity callback record before instances are created.
    ss.RunString("physics_cb = {}");

    SceneManagement::Scene scene("RegTest_PhysicsDispatch", false);

    ScriptSceneGuard scene_guard(scene);
    ECS::Entity entity_a = scene.AddObject("PcA");
    ECS::Entity entity_b = scene.AddObject("PcB");
    ECS::Entity entity_err = scene.AddObject("PcErr");
    if (!Check(entity_a != ECS::kInvalidEntity && entity_b != ECS::kInvalidEntity && entity_err != ECS::kInvalidEntity,
               "Physics callback entities should be created"))
        return false;

    if (auto *tag_a = scene.GetRegister().GetComponent<ECS::TagComponent>(entity_a)) tag_a->_name = "PcA";
    if (auto *tag_b = scene.GetRegister().GetComponent<ECS::TagComponent>(entity_b)) tag_b->_name = "PcB";
    if (auto *tag_err = scene.GetRegister().GetComponent<ECS::TagComponent>(entity_err)) tag_err->_name = "PcErr";

    for (const ECS::Entity entity : {entity_a, entity_b, entity_err})
    {
        auto &collider = scene.GetRegister().AddComponent<ECS::Collider2DComponent>(entity);
        collider._shapes.emplace_back();
    }

    fs::path script_path = ScriptPath("test_physics_callback.lua");
    fs::path error_path = ScriptPath("test_physics_callback_error.lua");
    if (!Check(fs::exists(script_path) && fs::exists(error_path),
               "Physics callback test scripts should exist"))
        return false;

    AddScript(scene, entity_a, script_path.string());
    AddScript(scene, entity_b, script_path.string());
    AddScript(scene, entity_err, error_path.string());
    auto &comp_a = *scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity_a);
    auto &comp_b = *scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity_b);
    auto &comp_err = *scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity_err);

    // Initialize all instances. No Physics2DSystem exists here, so no bridge is
    // created; DispatchPhysicsContact is driven directly.
    ss.FixedUpdateComponent(&scene, entity_a, comp_a, 0.02f);
    ss.FixedUpdateComponent(&scene, entity_b, comp_b, 0.02f);
    ss.FixedUpdateComponent(&scene, entity_err, comp_err, 0.02f);

    bool all_ok = true;

    // ---- Routing: dispatch one event of each type between A and B ----
    ss.DispatchPhysicsContact(&scene, PhysicsContact2D{EPhysicsContact2DType::kCollisionBegin, entity_a, entity_b,
                                                       0u, 0u, Vector2f(1.0f, 2.0f), Vector2f(0.0f, 1.0f)});
    ss.DispatchPhysicsContact(&scene, PhysicsContact2D{EPhysicsContact2DType::kCollisionEnd, entity_a, entity_b, 0u, 0u});
    ss.DispatchPhysicsContact(&scene, PhysicsContact2D{EPhysicsContact2DType::kTriggerBegin, entity_b, entity_a, 0u, 0u});
    ss.DispatchPhysicsContact(&scene, PhysicsContact2D{EPhysicsContact2DType::kTriggerEnd, entity_b, entity_a, 0u, 0u});

    using ECS::ECollisionChannel2D;
    ss.DispatchPhysicsContact(&scene, PhysicsContact2D{EPhysicsContact2DType::kCollisionBegin, entity_a, entity_b,
                                                       0u, 0u, Vector2f::kZero, Vector2f::kZero,
                                                       ECollisionChannel2D::kPlayer, ECollisionChannel2D::kEnemy});
    ss.DispatchPhysicsContact(&scene, PhysicsContact2D{EPhysicsContact2DType::kCollisionEnd, entity_a, entity_b,
                                                       0u, 0u, Vector2f::kZero, Vector2f::kZero,
                                                       ECollisionChannel2D::kPlayer, ECollisionChannel2D::kEnemy});
    ss.DispatchPhysicsContact(&scene, PhysicsContact2D{EPhysicsContact2DType::kTriggerBegin, entity_a, entity_b,
                                                       0u, 0u, Vector2f::kZero, Vector2f::kZero,
                                                       ECollisionChannel2D::kPlayer, ECollisionChannel2D::kEnemy});
    ss.DispatchPhysicsContact(&scene, PhysicsContact2D{EPhysicsContact2DType::kTriggerEnd, entity_a, entity_b,
                                                       0u, 0u, Vector2f::kZero, Vector2f::kZero,
                                                       ECollisionChannel2D::kPlayer, ECollisionChannel2D::kEnemy});

    ss.RunString(
        "reg_pc_a_col = (physics_cb['PcA'] and physics_cb['PcA'].collision_enter) or 0; "
        "reg_pc_a_col_other_ok = physics_cb['PcA'] and physics_cb['PcA'].collision_other == 'PcB'; "
        "reg_pc_a_col_exit = (physics_cb['PcA'] and physics_cb['PcA'].collision_exit) or 0; "
        "reg_pc_a_col_exit_other_ok = physics_cb['PcA'] and physics_cb['PcA'].collision_exit_other == 'PcB'; "
        "reg_pc_a_hit_x = (physics_cb['PcA'] and physics_cb['PcA'].hit_x) or -999; "
        "reg_pc_a_hit_y = (physics_cb['PcA'] and physics_cb['PcA'].hit_y) or -999; "
        "reg_pc_a_hit_nx = (physics_cb['PcA'] and physics_cb['PcA'].hit_nx) or -999; "
        "reg_pc_a_hit_ny = (physics_cb['PcA'] and physics_cb['PcA'].hit_ny) or -999; "
        "reg_pc_b_col = (physics_cb['PcB'] and physics_cb['PcB'].collision_enter) or 0; "
        "reg_pc_b_col_other_ok = physics_cb['PcB'] and physics_cb['PcB'].collision_other == 'PcA'; "
        "reg_pc_b_col_exit = (physics_cb['PcB'] and physics_cb['PcB'].collision_exit) or 0; "
        "reg_pc_a_trig = (physics_cb['PcA'] and physics_cb['PcA'].trigger_enter) or 0; "
        "reg_pc_a_trig_other_ok = physics_cb['PcA'] and physics_cb['PcA'].trigger_other == 'PcB'; "
        "reg_pc_a_trig_exit = (physics_cb['PcA'] and physics_cb['PcA'].trigger_exit) or 0; "
        "reg_pc_b_trig = (physics_cb['PcB'] and physics_cb['PcB'].trigger_enter) or 0; "
        "reg_pc_b_trig_other_ok = physics_cb['PcB'] and physics_cb['PcB'].trigger_other == 'PcA'; "
        "reg_pc_b_trig_exit = (physics_cb['PcB'] and physics_cb['PcB'].trigger_exit) or 0; "
        "reg_pc_a_filtered_col = (physics_cb['PcA'] and physics_cb['PcA'].filtered_collision_enter) or 0; "
        "reg_pc_a_filtered_col_exit = (physics_cb['PcA'] and physics_cb['PcA'].filtered_collision_exit) or 0; "
        "reg_pc_a_filtered_trig = (physics_cb['PcA'] and physics_cb['PcA'].filtered_trigger_enter) or 0; "
        "reg_pc_a_filtered_trig_exit = (physics_cb['PcA'] and physics_cb['PcA'].filtered_trigger_exit) or 0; "
        "reg_pc_b_filtered_col = (physics_cb['PcB'] and physics_cb['PcB'].filtered_collision_enter) or 0; "
        "reg_pc_b_filtered_col_exit = (physics_cb['PcB'] and physics_cb['PcB'].filtered_collision_exit) or 0; "
        "reg_pc_b_filtered_trig = (physics_cb['PcB'] and physics_cb['PcB'].filtered_trigger_enter) or 0; "
        "reg_pc_b_filtered_trig_exit = (physics_cb['PcB'] and physics_cb['PcB'].filtered_trigger_exit) or 0");

    all_ok &= Check(ss.GetGlobalInt("reg_pc_a_col", -1) == 1,
                    "A collision_enter should fire once: " + std::to_string(ss.GetGlobalInt("reg_pc_a_col", -1)));
    all_ok &= Check(ss.GetGlobalBool("reg_pc_a_col_other_ok", false),
                    "A collision other should be PcB");
    all_ok &= Check(ss.GetGlobalInt("reg_pc_b_col", -1) == 1,
                    "B collision_enter should fire once");
    all_ok &= Check(ss.GetGlobalBool("reg_pc_b_col_other_ok", false),
                    "B collision other should be PcA");
    all_ok &= Check(std::fabs(ss.GetGlobalNumber("reg_pc_a_hit_x", -999.0) - 1.0) < 1e-5 &&
                        std::fabs(ss.GetGlobalNumber("reg_pc_a_hit_y", -999.0) - 2.0) < 1e-5,
                    "collision_enter hit.point should be (1,2)");
    all_ok &= Check(std::fabs(ss.GetGlobalNumber("reg_pc_a_hit_nx", -999.0) - 0.0) < 1e-5 &&
                        std::fabs(ss.GetGlobalNumber("reg_pc_a_hit_ny", -999.0) - 1.0) < 1e-5,
                    "collision_enter hit.normal should be (0,1)");
    all_ok &= Check(ss.GetGlobalInt("reg_pc_a_col_exit", -1) == 1, "A collision_exit should fire once");
    all_ok &= Check(ss.GetGlobalBool("reg_pc_a_col_exit_other_ok", false), "A collision_exit other should be PcB");
    all_ok &= Check(ss.GetGlobalInt("reg_pc_a_trig", -1) == 1, "A trigger_enter should fire once");
    all_ok &= Check(ss.GetGlobalBool("reg_pc_a_trig_other_ok", false), "A trigger_enter other should be PcB");
    all_ok &= Check(ss.GetGlobalInt("reg_pc_a_trig_exit", -1) == 1, "A trigger_exit should fire once");
    all_ok &= Check(ss.GetGlobalInt("reg_pc_b_trig", -1) == 1, "B trigger_enter should fire once");
    all_ok &= Check(ss.GetGlobalBool("reg_pc_b_trig_other_ok", false), "B trigger_enter other should be PcA");
    all_ok &= Check(ss.GetGlobalInt("reg_pc_b_trig_exit", -1) == 1, "B trigger_exit should fire once");
    all_ok &= Check(ss.GetGlobalInt("reg_pc_a_filtered_col", -1) == 1 &&
                        ss.GetGlobalInt("reg_pc_a_filtered_col_exit", -1) == 1 &&
                        ss.GetGlobalInt("reg_pc_a_filtered_trig", -1) == 1 &&
                        ss.GetGlobalInt("reg_pc_a_filtered_trig_exit", -1) == 1,
                    "A should receive all four callbacks when the target channel is Enemy");
    all_ok &= Check(ss.GetGlobalInt("reg_pc_b_filtered_col", -1) == 0 &&
                        ss.GetGlobalInt("reg_pc_b_filtered_col_exit", -1) == 0 &&
                        ss.GetGlobalInt("reg_pc_b_filtered_trig", -1) == 0 &&
                        ss.GetGlobalInt("reg_pc_b_filtered_trig_exit", -1) == 0,
                    "B should reject all four callbacks when the target channel is Player");

    // ---- Faulted script guard: PcErr's on_create errored, so its callbacks must NOT fire ----
    ss.DispatchPhysicsContact(&scene, PhysicsContact2D{EPhysicsContact2DType::kCollisionBegin, entity_err, entity_a,
                                                       0u, 0u, Vector2f(3.0f, 4.0f), Vector2f(1.0f, 0.0f)});
    ss.RunString("reg_pc_err_col = (physics_cb['PcErr'] and physics_cb['PcErr'].collision_enter) or 0");
    all_ok &= Check(ss.GetGlobalInt("reg_pc_err_col", -1) == 0,
                    "Faulted script must not receive collision callbacks");

    // ---- Disabled script guard: disable PcB's ScriptComponent, sync state, dispatch ----
    ss.RunString("reg_pc_a_before_disabled = physics_cb['PcA'].collision_enter");
    const auto a_before_disabled = ss.GetGlobalInt("reg_pc_a_before_disabled", -1);
    scene.GetRegister().SetComponentEnabled<ECS::ScriptComponent>(entity_b, false);
    ss.FixedUpdateComponent(&scene, entity_b, *scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity_b), 0.02f);
    ss.DispatchPhysicsContact(&scene, PhysicsContact2D{EPhysicsContact2DType::kCollisionBegin, entity_a, entity_b,
                                                       0u, 0u, Vector2f(5.0f, 5.0f), Vector2f(0.0f, 1.0f)});
    ss.RunString(
        "reg_pc_a_col2 = (physics_cb['PcA'] and physics_cb['PcA'].collision_enter) or 0; "
        "reg_pc_b_col2 = (physics_cb['PcB'] and physics_cb['PcB'].collision_enter) or 0");
    all_ok &= Check(ss.GetGlobalInt("reg_pc_a_col2", -1) == a_before_disabled + 1,
                    "Enabled A should keep receiving collision callbacks after B is disabled");
    all_ok &= Check(ss.GetGlobalInt("reg_pc_b_col2", -1) == 1,
                    "Disabled script must not receive collision callbacks");

    // ---- Destroyed entity guard: destroy PcB's instance, dispatch, B must not fire ----
    ss.DestroyComponent(&scene, entity_b, *scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity_b));
    ss.DispatchPhysicsContact(&scene, PhysicsContact2D{EPhysicsContact2DType::kCollisionBegin, entity_a, entity_b,
                                                       0u, 0u, Vector2f(6.0f, 6.0f), Vector2f(0.0f, 1.0f)});
    ss.RunString("reg_pc_b_col3 = (physics_cb['PcB'] and physics_cb['PcB'].collision_enter) or 0");
    all_ok &= Check(ss.GetGlobalInt("reg_pc_b_col3", -1) == 1,
                    "Destroyed entity must not receive collision callbacks");

    // ---- Dead entity guard: a stale physics event must not call either side ----
    ss.RunString("reg_pc_a_before_stale = physics_cb['PcA'].collision_enter");
    const auto a_before_stale = ss.GetGlobalInt("reg_pc_a_before_stale", -1);
    const ECS::Entity entity_dead = scene.AddObject("PcDead");
    if (entity_dead != ECS::kInvalidEntity)
    {
        auto &comp_dead = AddScript(scene, entity_dead, script_path.string());
        ss.FixedUpdateComponent(&scene, entity_dead, comp_dead, 0.02f);
        ss.DestroyComponent(&scene, entity_dead, comp_dead);
        scene.GetRegister().Destory(entity_dead);
        const PhysicsContact2D stale_contact{EPhysicsContact2DType::kCollisionBegin, entity_a, entity_dead,
                                             0u, 0u, Vector2f(7.0f, 7.0f), Vector2f(0.0f, 1.0f)};
        ss.DispatchPhysicsContact(&scene, stale_contact);
        ss.RunString("reg_pc_a_col_dead = (physics_cb['PcA'] and physics_cb['PcA'].collision_enter) or 0");
        all_ok &= Check(ss.GetGlobalInt("reg_pc_a_col_dead", -1) == a_before_stale,
                        "Stale collision event must not reach the live entity");
    }
    else
        all_ok &= Check(false, "Dead entity test entity should be created");

    // Cleanup remaining instances
    ss.DestroyComponent(&scene, entity_a, *scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity_a));
    ss.DestroyComponent(&scene, entity_err, *scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity_err));
    return all_ok;
}

// ============================================================================
// T08: Collision channel response and preset rules
// ============================================================================
bool TestCollisionChannelResponses()
{
    using ECS::ECollisionChannel2D;
    using ECS::ECollisionPreset2D;
    using ECS::ECollisionResponse2D;

    bool all_ok = true;
    all_ok &= Check(ECS::ResolveCollisionResponse(ECollisionResponse2D::kBlock, ECollisionResponse2D::kBlock) ==
                        ECollisionResponse2D::kBlock,
                    "Block + Block should resolve to Block");
    all_ok &= Check(ECS::ResolveCollisionResponse(ECollisionResponse2D::kBlock, ECollisionResponse2D::kOverlap) ==
                        ECollisionResponse2D::kOverlap,
                    "Block + Overlap should resolve to Overlap");
    all_ok &= Check(ECS::ResolveCollisionResponse(ECollisionResponse2D::kBlock, ECollisionResponse2D::kIgnore) ==
                        ECollisionResponse2D::kIgnore,
                    "Block + Ignore should resolve to Ignore");

    const ECS::CollisionProfile2D enemy = ECS::MakeCollisionProfile2D(ECollisionPreset2D::kEnemy);
    all_ok &= Check(enemy._object_type == ECollisionChannel2D::kEnemy &&
                        enemy.GetResponse(ECollisionChannel2D::kWorldStatic) == ECollisionResponse2D::kBlock &&
                        enemy.GetResponse(ECollisionChannel2D::kPickup) == ECollisionResponse2D::kIgnore,
                    "Enemy preset should block world and ignore pickups");

    ECS::CollisionProfile2D custom = enemy;
    custom.SetResponse(ECollisionChannel2D::kPlayer, ECollisionResponse2D::kIgnore);
    all_ok &= Check(custom.GetResponse(ECollisionChannel2D::kPlayer) == ECollisionResponse2D::kIgnore,
                    "Custom profile should preserve edited response");

    const ECS::CollisionProfile2D trigger = ECS::MakeCollisionProfile2D(ECollisionPreset2D::kTrigger);
    all_ok &= Check(trigger.GetResponse(ECollisionChannel2D::kWorldStatic) == ECollisionResponse2D::kIgnore &&
                        trigger.GetResponse(ECollisionChannel2D::kEnemy) == ECollisionResponse2D::kOverlap,
                    "Trigger preset should ignore world and overlap enemies");
    return all_ok;
}

// ============================================================================
// T07: Physics2D callback integration through a real Box2D world
// ============================================================================
bool TestPhysicsCallbackIntegration()
{
    auto &ss = ScriptSystem::Get();
    ss.RunString("physics_cb = {}");

    SceneManagement::Scene scene("RegTest_PhysicsIntegration", false);

    ScriptSceneGuard scene_guard(scene);

    ECS::Signature physics_signature;
    physics_signature.set(scene.GetRegister().GetComponentTypeID<ECS::TransformComponent>(), true);
    physics_signature.set(scene.GetRegister().GetComponentTypeID<ECS::Collider2DComponent>(), true);
    auto *physics_system = scene.GetRegister().RegisterSystem<ECS::Physics2DSystem>(physics_signature);
    if (!Check(physics_system != nullptr, "Physics2DSystem should be registered in the test scene"))
        return false;
    Physics2DWorld &world = physics_system->World();

    // Collision pair: dynamic WorldDynamic overlapping static WorldDynamic (both non-trigger).
    ECS::Entity entity_a = scene.AddObject("IntA");
    ECS::Entity entity_b = scene.AddObject("IntB");
    // Trigger pair: static trigger IntC overlapping dynamic IntD.
    ECS::Entity entity_c = scene.AddObject("IntC");
    ECS::Entity entity_d = scene.AddObject("IntD");

    if (auto *tag_a = scene.GetRegister().GetComponent<ECS::TagComponent>(entity_a)) tag_a->_name = "IntA";
    if (auto *tag_b = scene.GetRegister().GetComponent<ECS::TagComponent>(entity_b)) tag_b->_name = "IntB";
    if (auto *tag_c = scene.GetRegister().GetComponent<ECS::TagComponent>(entity_c)) tag_c->_name = "IntC";
    if (auto *tag_d = scene.GetRegister().GetComponent<ECS::TagComponent>(entity_d)) tag_d->_name = "IntD";

    // Components: A and D dynamic (zero gravity), B and C static colliders.
    for (const auto entity : {entity_a, entity_b, entity_c, entity_d})
        scene.GetRegister().AddComponent<ECS::Collider2DComponent>(entity);
    auto &coll_a = *scene.GetRegister().GetComponent<ECS::Collider2DComponent>(entity_a);
    auto &coll_b = *scene.GetRegister().GetComponent<ECS::Collider2DComponent>(entity_b);
    auto &coll_c = *scene.GetRegister().GetComponent<ECS::Collider2DComponent>(entity_c);
    auto &coll_d = *scene.GetRegister().GetComponent<ECS::Collider2DComponent>(entity_d);
    coll_a._preset = ECS::ECollisionPreset2D::kDefault;
    // Keep a deliberately stale profile to verify that the selected preset is authoritative at runtime.
    coll_a._collision_profile = ECS::MakeCollisionProfile2D(ECS::ECollisionPreset2D::kTrigger);
    coll_a._shapes.emplace_back();
    coll_b._shapes.emplace_back();
    ECS::ColliderShape2D trigger_shape;
    trigger_shape._size = Vector2f::kOne;
    trigger_shape._is_trigger = true;
    coll_c._shapes.push_back(trigger_shape);
    coll_d._shapes.emplace_back();

    scene.GetRegister().AddComponent<ECS::RigidBody2DComponent>(entity_a);
    scene.GetRegister().AddComponent<ECS::RigidBody2DComponent>(entity_d);
    auto &rigid_a = *scene.GetRegister().GetComponent<ECS::RigidBody2DComponent>(entity_a);
    auto &rigid_d = *scene.GetRegister().GetComponent<ECS::RigidBody2DComponent>(entity_d);
    rigid_a._gravity_scale = 0.0f;
    rigid_d._gravity_scale = 0.0f;

    // Positions: IntB slightly right of IntA; IntD slightly right of trigger IntC.
    auto *transform_a = scene.GetRegister().GetComponent<ECS::TransformComponent>(entity_a);
    auto *transform_b = scene.GetRegister().GetComponent<ECS::TransformComponent>(entity_b);
    auto *transform_c = scene.GetRegister().GetComponent<ECS::TransformComponent>(entity_c);
    auto *transform_d = scene.GetRegister().GetComponent<ECS::TransformComponent>(entity_d);
    transform_a->_local_transform._position = Vector3f(0.0f, 0.0f, 0.0f);
    transform_b->_local_transform._position = Vector3f(0.5f, 0.0f, 0.0f);
    transform_c->_local_transform._position = Vector3f(0.0f, 2.0f, 0.0f);
    transform_d->_local_transform._position = Vector3f(0.5f, 2.0f, 0.0f);
    // This CPU fixture bypasses TransformSystem; static bodies consume resolved world positions.
    for (auto *transform : {transform_a, transform_b, transform_c, transform_d})
        transform->_position = transform->_local_transform._position;

    fs::path script_path = ScriptPath("test_physics_callback.lua");
    if (!Check(fs::exists(script_path), "test_physics_callback.lua should exist"))
        return false;

    AddScript(scene, entity_a, script_path.string());
    AddScript(scene, entity_b, script_path.string());
    AddScript(scene, entity_c, script_path.string());
    AddScript(scene, entity_d, script_path.string());
    auto &comp_a = *scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity_a);
    auto &comp_b = *scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity_b);
    auto &comp_c = *scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity_c);
    auto &comp_d = *scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity_d);

    // Initializing the scripts also subscribes the per-scene physics bridge
    // (EnsurePhysicsContactBridge) because the Physics2DSystem is registered above.
    ss.FixedUpdateComponent(&scene, entity_a, comp_a, 0.02f);
    ss.FixedUpdateComponent(&scene, entity_b, comp_b, 0.02f);
    ss.FixedUpdateComponent(&scene, entity_c, comp_c, 0.02f);
    ss.FixedUpdateComponent(&scene, entity_d, comp_d, 0.02f);

    // Create the Box2D bodies and simulate one fixed step, then flush contact events.
    std::set<ECS::Entity> bodies{entity_a, entity_b, entity_c, entity_d};
    world.Sync(scene.GetRegister(), bodies);
    world.Step(1.0f / 60.0f);
    world.FlushEvents();

    ss.RunString(
        "reg_pc_int_a = (physics_cb['IntA'] and physics_cb['IntA'].collision_enter) or 0; "
        "reg_pc_int_b = (physics_cb['IntB'] and physics_cb['IntB'].collision_enter) or 0; "
        "reg_pc_int_c = (physics_cb['IntC'] and physics_cb['IntC'].trigger_enter) or 0; "
        "reg_pc_int_d = (physics_cb['IntD'] and physics_cb['IntD'].trigger_enter) or 0");

    bool all_ok = true;
    all_ok &= Check(ss.GetGlobalInt("reg_pc_int_a", -1) >= 1,
                    "Integration: IntA on_collision_enter should fire from the real Box2D contact");
    all_ok &= Check(ss.GetGlobalInt("reg_pc_int_b", -1) >= 1,
                    "Integration: IntB on_collision_enter should fire from the real Box2D contact");
    all_ok &= Check(ss.GetGlobalInt("reg_pc_int_c", -1) >= 1,
                    "Integration: IntC on_trigger_enter should fire from the real Box2D sensor");
    all_ok &= Check(ss.GetGlobalInt("reg_pc_int_d", -1) >= 1,
                    "Integration: IntD on_trigger_enter should fire from the real Box2D sensor");

    for (const ECS::Entity entity : {entity_a, entity_b, entity_c, entity_d})
    {
        if (auto *component = scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity))
            ss.DestroyComponent(&scene, entity, *component);
    }
    return all_ok;
}

// ============================================================================
// Main entry point
// ============================================================================
int main(int argc, char **argv)
{
#if !AILU_ENABLE_LUA_SCRIPTING
    std::cerr << "ScriptRegression requires AILU_ENABLE_LUA_SCRIPTING=ON" << std::endl;
    return 2;
#else
    for (int i = 1; i < argc; ++i)
    {
        std::string_view arg(argv[i]);
        if (arg == "--verbose" || arg == "-v")
            s_verbose = true;
    }

    LogMgr::Init();
    LogMgr::Get().AddAppender(new FileAppender());
    TimeMgr::Init();

    AssetSystem resource_manager;
    SceneManagement::SceneMgr scene_manager;
    ScriptSystem ss;
    if (ss.Initialize() != 0)
    {
        std::cerr << "ScriptSystem::Initialize() failed" << std::endl;
        LogMgr::Shutdown();
        return 1;
    }

    TimeMgr::TickTimeSinceLoad = 12.5f;
    ss.Tick(0.016f);

    std::cout << "========================================" << std::endl;
    std::cout << "  AiluEngine T00 Script Regression" << std::endl;
    std::cout << "========================================" << std::endl;

    TestStats stats{};

    RunTest(stats, "Basic Lua Execution", TestBasicLua);
    RunTest(stats, "Script Lifecycle", TestLifecycle);
    RunTest(stats, "Scene Destroyed Clears Subscriptions", TestSceneDestroyedClearsSubscriptions);
    RunTest(stats, "Multiple Instance Isolation", TestMultipleInstance);
    RunTest(stats, "Shared ScriptPrototype", TestSharedPrototype);
    RunTest(stats, "Script Facade API", TestFacadeApi);
    RunTest(stats, "Generated LuaLS Declarations", TestGeneratedLuaDeclarations);
    RunTest(stats, "Lua Error Handling", TestErrorHandling);
    RunTest(stats, "Hot Reload Baseline", TestHotReloadBaseline);
    RunTest(stats, "File Reload Contract", TestFileReloadContract);
    RunTest(stats, "Tracked File Polling", TestTrackedFilePolling);
    RunTest(stats, "Script Rename Dispatch", TestScriptRenameDispatch);
    RunTest(stats, "Entity API", TestEntityApi);
    RunTest(stats, "Physics Callback Dispatch", TestPhysicsCallbackDispatch);
    RunTest(stats, "Collision Channel Responses", TestCollisionChannelResponses);
    RunTest(stats, "Physics Callback Integration", TestPhysicsCallbackIntegration);

    std::cout << "========================================" << std::endl;
    std::cout << "  Passed: " << stats._passed << " / " << (stats._passed + stats._failed) << std::endl;
    std::cout << "  Failed: " << stats._failed << std::endl;
    std::cout << "========================================" << std::endl;

    ss.Finalize();
    LogMgr::Shutdown();

    if (stats._failed > 0u)
    {
        std::cerr << "ScriptRegression: " << stats._failed << " test(s) FAILED" << std::endl;
        return 1;
    }

    std::cout << "ScriptRegression: ALL TESTS PASSED" << std::endl;
    return 0;
#endif
}
