#include "Assets/AssetEditor.h"
#include "Framework/Math/Guid.h"
#include "Assets/ScriptAsset.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "AssetSystemTestAccess.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Script/ScriptSystem.h"
#include "Physics/3D/Physics3D.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/Components/ScriptComponents.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::ECS;
namespace fs = std::filesystem;
namespace
{
    u32 s_checks = 0;
    constexpr float kStep = 1.0f / 60;
    void Check(bool value, const char *message)
    {
        ++s_checks;
        if (!value)
        {
            throw std::runtime_error(message);
        }
    }
    void Require(const Physics3DResult &result, const char *message) { Check(bool(result), message); }
    String Source(u32 version)
    {
        return "local kVersion = " + std::to_string(version) + R"lua(
local fixture = {}
function fixture:on_create()
    reload_version = kVersion
    self.character = physics3d.character(self.entity)
    saved_character = self.character
    create_count = (create_count or 0) + 1
end
function fixture:on_fixed_update(dt)
    local state = physics3d.character_state(self.character)
    observed_ground = state.contacts_available and state.grounded
    physics3d.move_character(self.character, Vec3(char_move_x or 0,0,0), char_jump or false)
    fixed_calls = (fixed_calls or 0) + 1
end
function fixture:on_destroy()
    destroy_count = (destroy_count or 0) + 1
end
return fixture
)lua";
    }
    void Run(const fs::path &output)
    {
        AssetSystem resources;
        ScriptSystem scripts;
        Check(scripts.Initialize() == 0, "ScriptSystem initialize");
#if AILU_ENABLE_LUA_SCRIPTING
        Physics3DRuntime runtime;
        Require(runtime.Initialize(), "Runtime initialize");
        auto scene = MakeRef<SceneManagement::Scene>("CharacterScript", false);
        const auto ground = scene->AddObject("Ground", Guid::Generate(), false);
        scene->GetRegister().GetComponent<TransformComponent>(ground)->SetLocalPosition({0, -0.5f, 0});
        scene->GetRegister().AddComponent<CCollider>(ground)._param = {20, 0.5f, 20};
        const auto actor = scene->AddObject("Character", Guid::Generate(), false);
        scene->GetRegister().AddComponent<CCharacterController3D>(actor);
        auto *physics = scene->EnablePhysics3D(runtime);
        scene->SetPhysics3DSimulating(true);
        physics->Synchronize(scene->GetRegister());
        const auto path = output / "character_fixture.lua";
        std::ofstream(path) << Source(1);
        const Guid guid = Guid::Generate();
        AssetCommitEntry candidate;
        candidate._guid = guid;
        candidate._object = MakeRef<ScriptAsset>(path.string());
        Check(Ailu::AssetSystemTestAccess::Registry(resources).CommitGroup(guid, {std::move(candidate)}, {}, EAssetUpdateReason::kInitialLoad)._success,
              "publish explicit runtime-only Script fixture through the existing Registry path");
        auto &component = scene->GetRegister().AddComponent<ECS::ScriptComponent>(actor, guid);
        scripts.UpdateComponent(scene.get(), actor, component, 0);
        Check(scripts.RunString("char_move_x=2; char_jump=false"), "Set fixture movement intent");
        for (u32 step = 0; step < 60; ++step)
        {
            scripts.FixedUpdateComponent(scene.get(), actor, *scene->GetRegister().GetComponent<ECS::ScriptComponent>(actor), kStep);
            scene->FixedUpdate(kStep);
        }
        Physics3DCharacterSnapshot snapshot;
        Require(Physics3D::ReadCharacterSnapshot(*scene, actor, snapshot), "Read actual Lua-driven character");
        Check(scripts.GetGlobalInt("fixed_calls") == 60 && snapshot._updates == 60, "Lua intent and native consumption once per fixed step");
        Check(std::abs(snapshot._description._pose._position.x - 2) < 0.06f && snapshot.IsGrounded(), "Lua velocity command uses real native movement/support");
        Check(scripts.GetGlobalBool("observed_ground"), "Lua state reads SDK grounded state");
        scene->GetRegister().GetComponent<TransformComponent>(actor)->SetLocalPosition({10, 0.2f, 0});
        physics->Synchronize(scene->GetRegister());
        Check(scripts.RunString("local s=physics3d.character_state(saved_character); incomplete_nil=not s.contacts_available and s.grounded==nil and "
                                "s.blocked==nil and s.support==nil and s.triggers==nil and s.position~=nil and s.velocity~=nil"),
              "Incomplete contact read does not manufacture false/nil support proof");
        Check(scripts.GetGlobalBool("incomplete_nil"), "Lua numeric state available, contact predicates unavailable as nil");
        scene->GetRegister().GetComponent<TransformComponent>(actor)->SetLocalPosition(snapshot._description._pose._position);
        physics->Synchronize(scene->GetRegister());
        Check(scripts.RunString("invalid_intent_rejected = not pcall(function() physics3d.move_character(saved_character,Vec3(0,1,0),false) end)"),
              "Lua invalid horizontal input handled explicitly");
        Check(scripts.GetGlobalBool("invalid_intent_rejected"), "Lua invalid input cannot mutate native state");
        Check(scripts.RunString("char_move_x=0"), "Release movement");
        const auto stopped = snapshot._description._pose._position.x;
        for (u32 step = 0; step < 30; ++step)
        {
            scripts.FixedUpdateComponent(scene.get(), actor, *scene->GetRegister().GetComponent<ECS::ScriptComponent>(actor), kStep);
            scene->FixedUpdate(kStep);
        }
        Require(Physics3D::ReadCharacterSnapshot(*scene, actor, snapshot), "Released Lua state");
        Check(std::abs(snapshot._description._pose._position.x - stopped) < 0.01f, "Lua release is not sticky");
        scene->GetRegister().GetComponent<TransformComponent>(actor)->SetLocalPosition({2, 5, 0});
        physics->Synchronize(scene->GetRegister());
        scripts.FixedUpdateComponent(scene.get(), actor, *scene->GetRegister().GetComponent<ECS::ScriptComponent>(actor), kStep);
        scene->FixedUpdate(kStep);
        Check(scripts.RunString("local s=physics3d.character_state(saved_character); airborne_proven=s.contacts_available and not s.contacts_truncated and "
                                "s.grounded==false and s.support==nil and s.position.y>4"),
              "Read actual Lua airborne state after explicit teleport and one real update");
        Check(scripts.GetGlobalBool("airborne_proven"), "Lua proves airborne false-grounded with complete evidence and absent support");
        const auto creates_before_reload = scripts.GetGlobalInt("create_count");
        const auto destroys_before_reload = scripts.GetGlobalInt("destroy_count");
        std::ofstream(path) << Source(2);
        scripts.OnScriptFileChanged(path);
        scripts.Tick(0);
        scripts.FixedUpdateComponent(scene.get(), actor, *scene->GetRegister().GetComponent<ECS::ScriptComponent>(actor), kStep);
        scene->FixedUpdate(kStep);
        std::cout << "RELOAD_COUNTERS create_before=" << creates_before_reload << " create_after=" << scripts.GetGlobalInt("create_count")
                  << " destroy_before=" << destroys_before_reload << " destroy_after=" << scripts.GetGlobalInt("destroy_count") << '\n';
        Check(scripts.GetGlobalInt("reload_version") == 2 && scripts.GetGlobalInt("create_count") >= 2 &&
                      scripts.GetGlobalInt("create_count") == creates_before_reload + 1 && scripts.GetGlobalInt("destroy_count") == destroys_before_reload,
              "Reload drains once and uses fallback on_create without explicit-destruction callback");
        Check(physics->GetCharacterCount() == 1, "Reload retains the same Scene-owned character capacity");
        scripts.DestroyComponent(scene.get(), actor, component);
        std::cout << "UNLOAD_COUNTERS destroy_before=" << destroys_before_reload << " destroy_after=" << scripts.GetGlobalInt("destroy_count") << '\n';
        Check(scripts.GetGlobalInt("destroy_count") == destroys_before_reload + 1, "Explicit component destruction invokes on_destroy exactly once");
        scene->GetRegister().RemoveComponent<ECS::ScriptComponent>(actor);
        const auto before_unload_steps = scripts.GetGlobalInt("fixed_calls");
        for (u32 step = 0; step < 10; ++step)
        {
            scene->FixedUpdate(kStep);
        }
        Check(scripts.GetGlobalInt("fixed_calls") == before_unload_steps, "No Lua update after component unload");
        scene->RemoveObject(actor);
        scene->PrepareForRender();
        physics->Synchronize(scene->GetRegister());
        Check(physics->GetCharacterCount() == 0, "Deleted entity releases native character");
        Check(scripts.RunString("expired_character = not saved_character:is_valid(); expired_control = not pcall(function() "
                                "physics3d.move_character(saved_character,Vec3(0,0,0),false) end)"),
              "Expired weak/full-entity Lua reference queried safely");
        Check(scripts.GetGlobalBool("expired_character") && scripts.GetGlobalBool("expired_control"),
              "Old Lua identity cannot control replacement/deleted entity");
        scripts.OnSceneDestroyed(scene.get());
        scene.reset();
        Require(runtime.Shutdown(), "Runtime shutdown");
        Check(Physics3DRuntime::GetLiveSdkAllocationCount() == 0 && Physics3DRuntime::GetSdkErrorCount() == 0, "Native character cleanup");
#else
        Check(!scripts.IsEnabled(), "Scripting-disabled path stays disabled");
#endif
        scripts.Finalize();
    }
}// namespace
int main(int argc, char **argv)
{
    if (argc != 2 || !fs::path(argv[1]).is_absolute() || fs::exists(argv[1]))
    {
        std::cerr << "Usage: Physics3DCharacterScriptSmoke <fresh-absolute-output>\n";
        return 2;
    }
    const fs::path output = argv[1];
    fs::create_directories(output);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int code = 0;
    try
    {
        Run(output);
        std::ofstream(output / "report.json") << "{\"checks\":" << s_checks << ",\"failures\":0}\n";
        std::cout << "Physics3DCharacterScriptSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "Physics3DCharacterScriptSmoke FAIL checks=" << s_checks << " message=" << error.what() << '\n';
        code = 1;
    }
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return code;
}
