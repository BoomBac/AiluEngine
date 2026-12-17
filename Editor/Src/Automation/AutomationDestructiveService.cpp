#include "Automation/AutomationDestructiveService.h"

#include "Automation/AutomationCommand.h"
#include "Automation/AutomationDestructiveCommands.h"
#include "Automation/AutomationTransaction.h"
#include "Scene/Scene.h"

namespace Ailu
{
    namespace Editor
    {
        using namespace SceneManagement;

        void AutomationDestructiveService::Register(EditorAutomationRegistry &registry)
        {
            {
                AutomationMethodDesc desc;
                desc._name = "scene.delete_entity";
                desc._description = "Permanently delete an entity and its subtree (destructive, not undoable).";
                desc._permission = EAutomationPermission::kDestructiveWrite;
                desc._input_schema.AddParam("entity_guid", "Persistent guid of the entity.", EAutomationValueType::kGuid, true);
                registry.Register("scene.delete_entity", std::move(desc), HandleDeleteEntity);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "scene.save";
                desc._description = "Save the active scene asset to disk.";
                desc._permission = EAutomationPermission::kDestructiveWrite;
                desc._input_schema.AddParam("expected_scene_guid", "Optional active Scene identity guard.", EAutomationValueType::kGuid);
                desc._input_schema.AddParam("expected_scene_revision", "Optional scene edit revision guard.", EAutomationValueType::kInteger);
                registry.Register("scene.save", std::move(desc), HandleSaveScene);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.delete";
                desc._description = "Delete an asset from the project (destructive, not undoable).";
                desc._permission = EAutomationPermission::kDestructiveWrite;
                desc._input_schema.AddParam("asset_guid", "Persistent guid of the asset.", EAutomationValueType::kGuid, true);
                registry.Register("asset.delete", std::move(desc), HandleDeleteAsset);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.reimport";
                desc._description = "Reimport an asset from its source file (destructive).";
                desc._permission = EAutomationPermission::kDestructiveWrite;
                desc._input_schema.AddParam("asset_guid", "Persistent guid of the asset.", EAutomationValueType::kGuid, true);
                registry.Register("asset.reimport", std::move(desc), HandleReimportAsset);
            }
        }

        AutomationResult AutomationDestructiveService::HandleDeleteEntity(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto guid_it = arguments.find("entity_guid");
            if (guid_it == arguments.end())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "entity_guid is required");
            const Guid scene_guid = SceneMgr::Get().ActiveScene() != nullptr ? SceneMgr::Get().ActiveScene()->AssetGuid() : Guid{};
            return ExecuteManaged(MakeScope<DeleteEntityCommand>(scene_guid, Guid(guid_it->second.AsString())));
        }

        AutomationResult AutomationDestructiveService::HandleSaveScene(EditorAutomationContext &, const AutomationObject &arguments)
        {
            AutomationTransaction scene_guard;
            String error;
            if (!ParseSceneGuard(arguments, scene_guard, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
            const auto guard = CheckSceneGuard(scene_guard, SceneMgr::Get().ActiveScene());
            if (!guard._success)
                return CommandResultToAutomation(guard);
            return ExecuteManaged(MakeScope<SaveSceneCommand>());
        }

        AutomationResult AutomationDestructiveService::HandleDeleteAsset(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto guid_it = arguments.find("asset_guid");
            if (guid_it == arguments.end())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "asset_guid is required");
            return ExecuteManaged(MakeScope<AssetDeleteCommand>(Guid(guid_it->second.AsString())));
        }

        AutomationResult AutomationDestructiveService::HandleReimportAsset(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto guid_it = arguments.find("asset_guid");
            if (guid_it == arguments.end())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "asset_guid is required");
            return ExecuteManaged(MakeScope<AssetReimportCommand>(Guid(guid_it->second.AsString())));
        }
    }// namespace Editor
}// namespace Ailu
