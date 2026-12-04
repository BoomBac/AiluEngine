#include "Automation/AutomationUIService.h"

#include "Assets/WidgetAsset.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationJson.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/ResourceMgr.h"
#include "UI/WidgetEditing.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <set>

namespace Ailu::Editor
{
    namespace
    {
        AutomationValue ReadUIJson(const String &json)
        {
            AutomationValue value;
            AutomationJson::Read(json, value);
            return value;
        }

        AutomationResult UIFailure(const Vector<WidgetValidationDiagnostic> &diagnostics)
        {
            AutomationError error = AutomationError::Make("ui_validation_failed", "Widget authoring validation failed");
            AutomationArray details;
            for (const auto &diagnostic : diagnostics)
            {
                details.emplace_back(AutomationObject{{"code", AutomationValue(diagnostic._code)}, {"severity", AutomationValue("error")},
                    {"message", AutomationValue(diagnostic._message)}, {"target", AutomationValue(diagnostic._element_path)},
                    {"expected", AutomationValue(diagnostic._expected_type)}, {"actual", AutomationValue(diagnostic._actual_type)}});
            }
            error._details.emplace("diagnostics", AutomationValue(std::move(details)));
            return AutomationResult::Fail(std::move(error));
        }

        bool UIFields(const AutomationObject &arguments, std::initializer_list<const char *> allowed)
        {
            for (const auto &[key, value] : arguments)
            {
                (void)value;
                if (std::find(allowed.begin(), allowed.end(), key) == allowed.end())
                {
                    return false;
                }
            }
            return true;
        }

        Asset *FindUIAsset(const AutomationObject &arguments)
        {
            const auto guid = arguments.find("asset_guid");
            const auto path = arguments.find("asset_path");
            if ((guid == arguments.end()) == (path == arguments.end()))
            {
                return nullptr;
            }
            auto &resources = ResourceMgr::Get();
            Asset *asset = nullptr;
            if (guid != arguments.end() && guid->second.IsString() && Guid(guid->second.AsString()).IsValid())
            {
                asset = resources.GetAsset(Guid(guid->second.AsString()));
            }
            else if (path != arguments.end() && path->second.IsString())
            {
                asset = resources.GetAsset(path->second.AsString());
            }
            if (asset == nullptr || asset->_asset_type != WidgetAsset::StaticType())
            {
                return nullptr;
            }
            if (asset->_p_obj == nullptr)
            {
                resources.Load<WidgetAsset>(asset->_asset_path);
            }
            return asset->As<WidgetAsset>() != nullptr ? asset : nullptr;
        }

        AutomationResult ReadUIPatchSource(const AutomationObject &arguments, Asset *&asset)
        {
            if (!UIFields(arguments, {"asset_guid", "asset_path", "expected_revision", "operations"}))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unknown UI patch field");
            }
            const auto revision = arguments.find("expected_revision");
            const auto operations = arguments.find("operations");
            if (revision == arguments.end() || !revision->second.IsInt() || revision->second.AsInt(-1) < 0 ||
                operations == arguments.end() || !operations->second.IsArray())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Patch requires expected_revision and an operations array");
            }
            asset = FindUIAsset(arguments);
            if (asset == nullptr || asset->_domain != EAssetDomain::kProject)
            {
                return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "Select one registered project WidgetAsset GUID or path");
            }
            if (asset->GetRevision() != revision->second.AsUInt() || asset->IsDirty())
            {
                return AutomationResult::Fail("asset_revision_conflict",
                                              "Widget revision changed or its editor copy has unsaved changes; save or discard first");
            }
            String uri;
            std::filesystem::path path;
            String error;
            if (!ResourceMgr::Get().ResolveWritableAssetPath(asset->_asset_path, uri, path, error))
            {
                return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, error);
            }
            return AutomationResult::Ok();
        }

        AutomationObject UIAssetResult(const Asset &asset)
        {
            const auto handle = ResourceMgr::Get().GetOrCreateAssetHandle<Object>(asset.GetGuid());
            return {{"source", AutomationValue("authored")}, {"asset_guid", AutomationValue(asset.GetGuid().ToString())},
                {"asset_path", AutomationValue(asset._asset_path)}, {"revision", AutomationValue(asset.GetRevision())},
                {"snapshot_revision", AutomationValue(handle.GetRevision())}, {"dirty", AutomationValue(asset.IsDirty())},
                {"widget", ReadUIJson(SerializeWidgetAuthoringBody(*asset.As<WidgetAsset>()))}};
        }

        void CollectUINodes(const AutomationValue &node, std::map<String, String> &nodes)
        {
            const auto &object = node.AsObject();
            const String guid = ReadStringMember(object, "_guid");
            nodes.emplace(guid, AutomationJson::Write(node));
            const auto children = object.find("_children");
            if (children != object.end())
            {
                for (const auto &child : children->second.AsArray())
                {
                    CollectUINodes(child, nodes);
                }
            }
        }

        AutomationValue UIDiff(const WidgetAsset &before, const WidgetAsset &after)
        {
            std::map<String, String> old_nodes, new_nodes;
            const auto old_body = ReadUIJson(SerializeWidgetAuthoringBody(before));
            const auto new_body = ReadUIJson(SerializeWidgetAuthoringBody(after));
            CollectUINodes(old_body.AsObject().at("_root"), old_nodes);
            CollectUINodes(new_body.AsObject().at("_root"), new_nodes);
            AutomationArray added, removed, changed;
            for (const auto &[guid, json] : old_nodes)
            {
                if (!new_nodes.contains(guid))
                {
                    removed.emplace_back(guid);
                }
                else if (new_nodes.at(guid) != json)
                {
                    changed.emplace_back(guid);
                }
            }
            for (const auto &[guid, json] : new_nodes)
            {
                (void)json;
                if (!old_nodes.contains(guid))
                {
                    added.emplace_back(guid);
                }
            }
            return AutomationValue(AutomationObject{{"added_guids", AutomationValue(std::move(added))},
                {"removed_guids", AutomationValue(std::move(removed))}, {"changed_guids", AutomationValue(std::move(changed))}});
        }

        void CollectUIDependencies(const AutomationValue &value, std::set<Guid> &guids)
        {
            if (value.IsObject())
            {
                for (const auto &[key, child] : value.AsObject())
                {
                    if (key == "_texture_guid" && child.IsString() && Guid(child.AsString()).IsValid())
                    {
                        guids.insert(Guid(child.AsString()));
                    }
                    else
                    {
                        CollectUIDependencies(child, guids);
                    }
                }
            }
            else if (value.IsArray())
            {
                for (const auto &child : value.AsArray())
                {
                    CollectUIDependencies(child, guids);
                }
            }
        }

        class WidgetPatchCommand final : public IEditorCommand
        {
        public:
            WidgetPatchCommand(Asset &asset, Ref<WidgetAsset> after)
                : _guid(asset.GetGuid()), _before(std::dynamic_pointer_cast<WidgetAsset>(asset._p_obj)), _after(std::move(after)),
                  _expected_revision(asset.GetRevision()), _expected_snapshot(ResourceMgr::Get().GetOrCreateAssetHandle<Object>(_guid).GetRevision())
            {
            }

            EditorCommandResult Validate(EditorCommandContext &) override
            {
                const Asset *asset = ResourceMgr::Get().GetAsset(_guid);
                if (asset == nullptr || asset->_asset_type != WidgetAsset::StaticType())
                {
                    return {false, AutomationErrors::kAssetNotFound, "Widget no longer exists"};
                }
                const auto &expected = _undone ? _before : _after;
                if ((!_executed && (asset->IsDirty() || asset->GetRevision() != _expected_revision ||
                     ResourceMgr::Get().GetOrCreateAssetHandle<Object>(_guid).GetRevision() != _expected_snapshot)) ||
                    (_executed && SerializeWidgetAuthoringBody(*asset->As<WidgetAsset>()) != SerializeWidgetAuthoringBody(*expected)))
                {
                    return {false, "asset_revision_conflict", "Widget changed outside this command"};
                }
                return {true, {}, {}};
            }

            EditorCommandResult Execute(EditorCommandContext &) override { return Apply(_after, false); }
            EditorCommandResult Undo(EditorCommandContext &) override { return Apply(_before, true); }
            StringView Name() const override { return "WidgetPatch"; }

        private:
            EditorCommandResult Apply(const Ref<WidgetAsset> &snapshot, bool undone)
            {
                EditorCommandContext context;
                const auto validation = Validate(context);
                if (!validation._success)
                {
                    return validation;
                }
                Asset *asset = ResourceMgr::Get().GetAsset(_guid);
                Vector<WidgetValidationDiagnostic> diagnostics;
                const String body = SerializeWidgetAuthoringBody(*snapshot);
                if (!ValidateWidgetAuthoringJson(body, {}, diagnostics))
                {
                    return {false, "ui_validation_failed", "Widget resources or content are no longer valid"};
                }
                auto candidate = MakeRef<WidgetAsset>(snapshot->Name());
                candidate->SetDesignSize(snapshot->DesignSize());
                candidate->SetRoot(CloneUIElementTree(snapshot->RootRef()));
                std::set<Guid> guids;
                CollectUIDependencies(ReadUIJson(body), guids);
                Vector<AssetDependency> dependencies;
                for (const Guid &guid : guids)
                {
                    dependencies.emplace_back(guid, EAssetDependencyType::kRuntime);
                }
                String error;
                if (!ResourceMgr::Get().PublishEditedAsset(asset, candidate, asset->GetRevision(),
                    ResourceMgr::Get().GetOrCreateAssetHandle<Object>(_guid).GetRevision(), error, dependencies))
                {
                    return {false, "asset_revision_conflict", error};
                }
                _executed = true;
                _undone = undone;
                return {true, {}, {}};
            }

            Guid _guid;
            Ref<WidgetAsset> _before;
            Ref<WidgetAsset> _after;
            u64 _expected_revision = 0u;
            u64 _expected_snapshot = 0u;
            bool _executed = false;
            bool _undone = false;
        };
    }

    void AutomationUIService::Register(EditorAutomationRegistry &registry)
    {
        for (const char *method : {"ui.describe", "ui.inspect_asset", "ui.validate", "ui.patch"})
        {
            AutomationMethodDesc descriptor;
            descriptor._name = method;
            descriptor._description = "WidgetAsset native authoring; authored trees are separate from preview and runtime state.";
            descriptor._permission = descriptor._name == "ui.patch" ? EAutomationPermission::kDestructiveWrite : EAutomationPermission::kReadOnly;
            descriptor._run_mode = descriptor._name == "ui.patch" ? EAutomationRunMode::kEdit : EAutomationRunMode::kAny;
            if (descriptor._name != "ui.describe")
            {
                descriptor._input_schema.AddParam("asset_guid", "Existing WidgetAsset GUID; use exactly one GUID or path.", EAutomationValueType::kGuid);
                descriptor._input_schema.AddParam("asset_path", "Existing WidgetAsset logical URI.", EAutomationValueType::kString);
            }
            if (descriptor._name == "ui.validate" || descriptor._name == "ui.patch")
            {
                descriptor._input_schema.AddParam("expected_revision", "Required asset.inspect revision when operations are present.",
                                                  EAutomationValueType::kInteger, descriptor._name == "ui.patch");
                descriptor._input_schema.AddParam("operations", "GUID-based add/remove/reparent/reorder/rename/set_property/set_slot operations.",
                                                  EAutomationValueType::kObject, descriptor._name == "ui.patch", true);
            }
            if (descriptor._name == "ui.validate")
            {
                descriptor._input_schema.AddParam("widget", "New draft using existing _design_size and _root fields; exclusive with patch arguments.",
                                                  EAutomationValueType::kObject);
            }
            const String name = descriptor._name;
            AutomationHandler handler = name == "ui.describe" ? Describe : name == "ui.inspect_asset" ? InspectAsset : name == "ui.validate" ? Validate : Patch;
            registry.Register(name, std::move(descriptor), std::move(handler));
        }
    }

    AutomationResult AutomationUIService::Describe(EditorAutomationContext &, const AutomationObject &arguments)
    {
        if (!arguments.empty())
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "ui.describe accepts no fields");
        }
        return AutomationResult::Ok(ReadUIJson(DescribeWidgetAuthoringSchema()));
    }

    AutomationResult AutomationUIService::InspectAsset(EditorAutomationContext &, const AutomationObject &arguments)
    {
        if (!UIFields(arguments, {"asset_guid", "asset_path"}))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unknown UI inspection field");
        }
        Asset *asset = FindUIAsset(arguments);
        if (asset == nullptr)
        {
            return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "Select exactly one existing WidgetAsset GUID or path");
        }
        return AutomationResult::Ok(AutomationValue(UIAssetResult(*asset)));
    }

    AutomationResult AutomationUIService::Validate(EditorAutomationContext &, const AutomationObject &arguments)
    {
        Vector<WidgetValidationDiagnostic> diagnostics;
        const auto draft = arguments.find("widget");
        if (draft != arguments.end())
        {
            if (arguments.size() != 1u || !draft->second.IsObject())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Draft validation accepts only one widget object");
            }
            if (!ValidateWidgetAuthoringJson(AutomationJson::Write(draft->second), {}, diagnostics))
            {
                return UIFailure(diagnostics);
            }
            return AutomationResult::Ok(AutomationValue(AutomationObject{{"valid", AutomationValue(true)}, {"source", AutomationValue("authored")}}));
        }
        Asset *asset = nullptr;
        const auto checked = ReadUIPatchSource(arguments, asset);
        if (!checked._success)
        {
            return checked;
        }
        auto candidate = PrepareWidgetAssetPatch(*asset->As<WidgetAsset>(), AutomationJson::Write(arguments.at("operations")), diagnostics);
        if (candidate == nullptr)
        {
            return UIFailure(diagnostics);
        }
        auto result = UIAssetResult(*asset);
        result.emplace("valid", AutomationValue(true));
        result.emplace("diff", UIDiff(*asset->As<WidgetAsset>(), *candidate));
        result["widget"] = ReadUIJson(SerializeWidgetAuthoringBody(*candidate));
        return AutomationResult::Ok(AutomationValue(std::move(result)));
    }

    AutomationResult AutomationUIService::Patch(EditorAutomationContext &, const AutomationObject &arguments)
    {
        Asset *asset = nullptr;
        const auto checked = ReadUIPatchSource(arguments, asset);
        if (!checked._success)
        {
            return checked;
        }
        Vector<WidgetValidationDiagnostic> diagnostics;
        auto candidate = PrepareWidgetAssetPatch(*asset->As<WidgetAsset>(), AutomationJson::Write(arguments.at("operations")), diagnostics);
        if (candidate == nullptr)
        {
            return UIFailure(diagnostics);
        }
        const AutomationValue diff = UIDiff(*asset->As<WidgetAsset>(), *candidate);
        if (SerializeWidgetAuthoringBody(*asset->As<WidgetAsset>()) == SerializeWidgetAuthoringBody(*candidate))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Patch does not change the Widget");
        }
        const Guid guid = asset->GetGuid();
        const auto applied = EditorCommandManager::Get().ExecuteCommand(MakeScope<WidgetPatchCommand>(*asset, std::move(candidate)));
        if (!applied._success)
        {
            return CommandResultToAutomation(applied);
        }
        asset = ResourceMgr::Get().GetAsset(guid);
        if (asset == nullptr)
        {
            return AutomationResult::Ok(AutomationValue(AutomationObject{{"committed", AutomationValue(true)}, {"saved", AutomationValue(false)},
                {"asset_guid", AutomationValue(guid.ToString())}, {"asset_removed_after_publication", AutomationValue(true)}, {"diff", diff}}));
        }
        auto result = UIAssetResult(*asset);
        result.emplace("diff", diff);
        result.emplace("committed", AutomationValue(true));
        result.emplace("saved", AutomationValue(false));
        return AutomationResult::Ok(AutomationValue(std::move(result)));
    }
}