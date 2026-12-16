#include <set>
#include "Framework/Common/AssetSystem.h"
#include "AssetSystemTestAccess.h"
#include "Framework/Common/Log.h"
#include "Render/Material.h"
#include "Render/Shader.h"
#include "Objects/Object.h"
#include <iostream>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::Render;

class TestShader final : public Shader
{
public:
    const std::set<Material *> &MaterialReferences() const { return _reference_mats; }
};

static void Require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

int main()
{
    try
    {
        struct LogScope
        {
            LogScope() { LogMgr::Init(); LogMgr::Get().SetOutputLevel(ELogLevel::kFatal); }
            ~LogScope() { LogMgr::Shutdown(); }
        } log_scope;
        AssetSystem resources;
        auto &registry = Ailu::AssetSystemTestAccess::Registry(resources);
        const Guid shader_guid = Guid::Generate();
        auto handle = registry.GetOrCreateHandle<Shader>(shader_guid);
        for (u32 iteration = 0; iteration < 32; ++iteration)
        {
            auto old_shader = MakeRef<TestShader>();
            const ObjectId old_shader_id = old_shader->ID();
            std::weak_ptr<TestShader> old_weak = old_shader;
            Require(registry.Publish(handle, old_shader, {}), "initial publish failed");
            Material material(old_shader.get(), "LifetimeSmoke");
            material.SetShaderGuid(shader_guid);
            auto new_shader = MakeRef<TestShader>();
            const ObjectId new_shader_id = new_shader->ID();
            Require(new_shader_id != old_shader_id && ObjectRegister::Get().Find(new_shader_id) == new_shader.get(),
                    "reloaded shader must have a distinct registered ObjectId");
            Require(registry.Publish(handle, new_shader, {}), "reload publish failed");
            old_shader.reset();
            Require(!old_weak.expired(), "bound old shader died before material refresh");
            material.RefreshAssetReferences();
            Require(material.GetShader() == new_shader.get(), "material did not resolve published shader");
            Require(old_weak.expired(), "old shader retained after refresh");
            Require(ObjectRegister::Get().Find(old_shader_id) == nullptr && ObjectRegister::Get().Find(new_shader_id) == new_shader.get(),
                    "retiring the old shader must unregister only its own ObjectId");

            auto override_shader = MakeRef<TestShader>();
            std::weak_ptr<TestShader> override_weak = override_shader;
            material.SetActiveShader(override_shader.get());
            override_shader.reset();
            Require(!override_weak.expired(), "active override shader was not retained");
            {
                Material copy(material);
                Material moved(std::move(copy));
                Material assigned(nullptr, "Assigned");
                assigned = material;
                Material move_assigned(nullptr, "MoveAssigned");
                move_assigned = std::move(assigned);
                auto active = override_weak.lock();
                Require(active->MaterialReferences().size() == 3, "move left stale material registrations");
                Require(active->MaterialReferences().contains(&material) && active->MaterialReferences().contains(&moved)
                            && active->MaterialReferences().contains(&move_assigned), "registered material addresses are incorrect");
            }
            Require(override_weak.lock()->MaterialReferences().size() == 1, "destruction did not unregister copies");
            material.SetActiveShader(nullptr);
            Require(override_weak.expired(), "active override retained after detach");
            material.ChangeShader(nullptr);
        }
        std::cout << "MaterialShaderLifetimeSmoke passed: 32 reload/refresh, override, copy, move and teardown cycles\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
