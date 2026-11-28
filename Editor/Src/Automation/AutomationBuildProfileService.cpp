#include "Automation/AutomationBuildProfileService.h"

#include "BuildPipeline/BuildProfileStore.h"
#include "Project/ProjectManager.h"
#include "Scene/Scene.h"

namespace Ailu::Editor
{
    void RegisterBuildProfileMethods(EditorAutomationRegistry &registry)
    {
        for (bool write : {false, true})
        {
            AutomationMethodDesc desc;
            desc._name = write ? "build.profile_roots.set" : "build.profile_roots.get";
            desc._description = write ? "Replace one profile's supplemental roots; ordinary references remain owned by assets."
                                      : "Read a profile's supplemental asset URI/GUID roots.";
            desc._permission = write ? EAutomationPermission::kSafeWrite : EAutomationPermission::kReadOnly;
            desc._run_mode = write ? EAutomationRunMode::kEdit : EAutomationRunMode::kAny;
            desc._input_schema.AddParam("profile", "Existing BuildProfiles.json profile name.", EAutomationValueType::kString, true);
            if (write)
                desc._input_schema.AddParam("assets", "Additional asset URI/GUID roots. Empty removes only this profile's supplements.",
                                            EAutomationValueType::kString, true, true);
            const String method = desc._name;
            registry.Register(method, std::move(desc), [write](EditorAutomationContext &, const AutomationObject &arguments)
            {
                const auto &scene_manager = SceneManagement::SceneMgr::Get();
                if (write && (scene_manager.IsPlaying() || scene_manager.IsSimulating()))
                    return AutomationResult::Fail(AutomationErrors::kEditorInPlayMode, "Build profile roots cannot change during Play or Simulate mode");
                if (!ProjectManager::Get().HasOpenedProject())
                    return AutomationResult::Fail("project_not_open", "Open a project before editing build profiles");
                const auto &project = ProjectManager::Get().CurrentProject();
                if (write && project.IsReadOnly())
                    return AutomationResult::Fail("project_read_only", "Build profile roots cannot change in a read-only project");
                const String name = arguments.at("profile").AsString();
                const Path path = Path(project.ConfigDirectory()) / L"BuildProfiles.json";
                Vector<String> assets;
                String error;
                if (write)
                {
                    for (const auto &entry : arguments.at("assets").AsArray()) assets.push_back(entry.AsString());
                    if (!Build::BuildProfileStore::WriteAdditionalAssets(path, name, assets, error))
                        return AutomationResult::Fail("build_profile_write_failed", error);
                }
                if (!Build::BuildProfileStore::ReadAdditionalAssets(path, name, assets, error))
                    return AutomationResult::Fail("build_profile_read_failed", error);
                AutomationArray roots;
                for (const auto &asset : assets) roots.emplace_back(AutomationValue(asset));
                return AutomationResult::Ok(AutomationValue(AutomationObject{{"profile", AutomationValue(name)},
                                                                            {"assets", AutomationValue(std::move(roots))}}));
            });
        }
    }
}
