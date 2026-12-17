#include "Framework/Common/Allocator.hpp"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "AssetSystemTestAccess.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Script/ScriptPhysics3D.h"
#include "Framework/Script/ScriptSystem.h"
#include "Framework/Script/ScriptEntity.h"
#include "Assets/ScriptAsset.h"
#include "Physics/3D/Physics3D.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/Components/ScriptComponents.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Ailu;
namespace
{
    void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
}
int main()
{
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int exit_code = 0;
    try
    {
        AssetSystem resources;
        ScriptSystem scripts;
        Check(scripts.Initialize() == 0, "ScriptSystem initialize");
#if AILU_ENABLE_LUA_SCRIPTING
        Physics3DRuntime runtime;
        Check(bool(runtime.Initialize()), "Physics runtime initialize");
        auto scene = MakeRef<SceneManagement::Scene>("Physics3DScript", false);
        scene->EnablePhysics3D(runtime);
        scene->SetPhysics3DSimulating(true);
        const auto entity = scene->AddObject("Mover");
        scene->GetRegister().AddComponent<ECS::CCollider>(entity);
        auto &rigid = scene->GetRegister().AddComponent<ECS::CRigidBody>(entity);
        rigid._gravity_scale = 0;
        rigid._mass = 2;
        const auto sensor = scene->AddObject("Sensor");
        auto &collider = scene->GetRegister().AddComponent<ECS::CCollider>(sensor);
        collider._is_trigger = true;
        scene->GetRegister().GetComponent<ECS::TransformComponent>(sensor)->SetLocalPosition(Vector3f(1.5f, 0, 0));
        const auto script_path = std::filesystem::absolute("physics3d_fixture.lua");
        std::ofstream(script_path) << R"lua(
local fixture = {}
function fixture:on_create()
    saved_body = physics3d.body(self.entity)
    begin_count, stay_count, end_count = 0, 0, 0
    token = physics3d.on_contact(saved_body, function(kind, other, normal, point, trigger)
        assert(trigger)
        if kind == 'begin' then begin_count = begin_count + 1 end
        if kind == 'stay' then stay_count = stay_count + 1 end
        if kind == 'end' then end_count = end_count + 1 end
    end)
    assert(token ~= 0)
    local hit = physics3d.raycast(saved_body, Vec3(-2,0,0), Vec3(2,0,0), 5, 0xffffffff, false, false)
    assert(hit.hit and math.abs(hit.distance - 1.5) < 0.0001 and hit.normal.x < -0.99)
    local sphere = physics3d.sphere_cast(saved_body, Vec3(0,0,0), 0.2, Vec3(1,0,0), 5, 0xffffffff, false, false)
    assert(sphere.hit and sphere.initial_overlap and sphere.distance == 0)
    local overlaps = physics3d.overlap_box(saved_body, Vec3(0,0,0), Quaternion(), Vec3(0.5,0.5,0.5), 0xffffffff, false, false)
    assert(#overlaps == 1 and overlaps[1]:is_valid())
    physics3d.add_impulse(saved_body, Vec3(2,0,0))
    physics3d.add_torque(saved_body, Vec3(0,0,0))
    physics3d.wake(saved_body)
    query_ok = true
end
return fixture
)lua";
        const auto guid = Guid::Generate();
        AssetCommitEntry candidate;
        candidate._guid = guid;
        candidate._object = MakeRef<ScriptAsset>(script_path.string());
        Check(Ailu::AssetSystemTestAccess::Registry(resources).CommitGroup(guid, {std::move(candidate)}, {}, EAssetUpdateReason::kInitialLoad)._success,
              "isolated Lua fixture publishes one Registry snapshot without an unrelated runtime pool");
        auto &component = scene->GetRegister().AddComponent<ECS::ScriptComponent>(entity, guid);
        scripts.FixedUpdateComponent(scene.get(), entity, component, 1.0f / 60);
        Check(scripts.GetGlobalBool("query_ok"), "Lua query/control binding");
        for (int step = 0; step < 240; ++step) scene->FixedUpdate(1.0f / 60);
        Check(scripts.GetGlobalInt("begin_count") == 1 && scripts.GetGlobalInt("end_count") == 1 &&
            scripts.GetGlobalInt("stay_count") > 0, "Lua begin/stay/end oracle");
        std::cout << "METRIC script begin=" << scripts.GetGlobalInt("begin_count") << " stay=" << scripts.GetGlobalInt("stay_count")
                  << " end=" << scripts.GetGlobalInt("end_count") << '\n';
        scripts.DestroyComponent(scene.get(), entity, component);
        Check(bool(Physics3D::Teleport(*scene, entity, {{1.5f, 0, 0}, {}}, true)), "teleport after script unload");
        scene->FixedUpdate(1.0f / 60);
        Check(scripts.GetGlobalInt("begin_count") == 1, "No callback after script unload");
        scripts.OnSceneDestroyed(scene.get());
        scene.reset();
        Check(scripts.RunString("assert(not saved_body:is_valid()); expired_ok = not pcall(function() physics3d.wake(saved_body) end)"),
            "expired weak Scene reference");
        Check(scripts.GetGlobalBool("expired_ok"), "expired reference rejects control");
        Check(bool(runtime.Shutdown()), "Physics runtime shutdown");
        Check(Physics3DRuntime::GetLiveSdkAllocationCount() == 0 && Physics3DRuntime::GetSdkErrorCount() == 0, "SDK cleanup");
        std::cout << "PASS script queries/control/events/unload/expired-scene\n";
        {
            // Play clones are raw-owned. The reference must work without shared_from_this and expire on shutdown/destruction.
            SceneManagement::Scene raw_scene("RawPlayOwner", false);
            const auto raw_entity = raw_scene.AddObject("RawBody");
            raw_scene.GetRegister().AddComponent<ECS::CCollider>(raw_entity);
            ScriptEntity script_entity;
            script_entity._scene = &raw_scene;
            script_entity._entity = raw_entity;
            const auto body = ScriptPhysics3DBody::FromEntity(script_entity);
            Check(body.IsValid(), "Raw-owned Scene physics reference");
            SceneManagement::Scene copied_scene(raw_scene);
            script_entity._scene = &copied_scene;
            const auto copied_body = ScriptPhysics3DBody::FromEntity(script_entity);
            Check(copied_body.IsValid(), "Copied raw Play Scene body reference");
            const auto copied_reference = copied_scene.LifetimeReference().lock();
            const auto raw_reference = raw_scene.LifetimeReference().lock();
            Check(copied_reference && raw_reference && copied_reference != raw_reference && copied_reference->_scene == &copied_scene,
                "Copied Scene must have independent lifetime identity");
            SceneManagement::SceneShutdownContext context;
            copied_scene.Shutdown(context);
            Check(!copied_body.IsValid(), "Copied raw Play Scene reference survives shutdown");
            Check(body.IsValid(), "Copied Scene shutdown invalidated source identity");
            raw_scene.Shutdown(context);
            Check(!body.IsValid() && raw_scene.LifetimeReference().expired(), "Shutdown invalidates reference without resurrection");
        }
        std::cout << "PASS raw-play-owner/copy/shutdown reference\n";
#else
        Check(!scripts.IsEnabled(), "Lua disabled remains disabled");
        ScriptPhysics3DBody reference;
        Check(!reference.IsValid(), "Lua-free runtime reference");
        std::cout << "PASS scripting-disabled public path\n";
#endif
        scripts.Finalize();
    }
    catch (const std::exception &error) { std::cerr << "FAIL " << error.what() << '\n'; exit_code = 1; }
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return exit_code;
}
