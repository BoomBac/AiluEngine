#include "Physics/3D/Physics3D.h"
#include "Framework/Script/ScriptPhysics3D.h"
#include "Framework/Script/ScriptSystem.h"
#include "Scene/Scene.h"

static_assert(AILU_ENABLE_LUA_SCRIPTING == 0);

// Also compile a consumer against the public C++ API without any Lua types or headers.
void Physics3DNoLuaCompileProbe(Ailu::SceneManagement::Scene &scene, Ailu::ECS::Entity entity)
{
    Ailu::Physics3D::AddImpulse(scene, entity, Ailu::Vector3f(1, 0, 0));
    Ailu::Physics3DQueryHit hit;
    Ailu::Physics3D::Raycast(scene, Ailu::Vector3f(0), Ailu::Vector3f(1, 0, 0), 10, {}, hit);
}
