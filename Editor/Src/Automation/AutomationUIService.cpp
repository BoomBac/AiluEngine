#include "Automation/AutomationUIService.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"

#include "Assets/WidgetAsset.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationJson.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/AssetSystem.h"
#include "UI/WidgetEditing.h"
#include "UI/WidgetObservation.h"
#include "UI/Basic.h"
#include "Scene/Scene.h"
#include "Gameplay/GameplayRunSession.h"
#include <charconv>
#include <cmath>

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

        std::optional<AssetRecord> FindUIAsset(const AutomationObject &arguments)
        {
            const auto guid = arguments.find("asset_guid");
            const auto path = arguments.find("asset_path");
            if ((guid == arguments.end()) == (path == arguments.end()))
                return std::nullopt;
            auto &resources = AssetSystem::Get();
            std::optional<AssetRecord> asset;
            if (guid != arguments.end() && guid->second.IsString() && Guid(guid->second.AsString()).IsValid())
                asset = resources.Database().Find(Guid(guid->second.AsString()));
            else if (path != arguments.end() && path->second.IsString())
                asset = resources.Database().Find(path->second.AsString());
            if (!asset || asset->_type != WidgetAsset::StaticType())
                return std::nullopt;
            const auto loaded = resources.Load<WidgetAsset>(asset->_guid);
            return loaded.IsResolved() ? asset : std::nullopt;
        }

        AutomationResult ReadUIPatchSource(const AutomationObject &arguments, std::optional<AssetRecord> &asset)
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
            if (!asset || asset->_domain != EAssetDomain::kProject)
            {
                return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "Select one registered project WidgetAsset GUID or path");
            }
            const auto state = AssetSystem::Get().Authoring().EditState(asset->_guid);
            if (state._revision != revision->second.AsUInt() || state.IsDirty())
            {
                return AutomationResult::Fail("asset_revision_conflict",
                                              "Widget revision changed or its editor copy has unsaved changes; save or discard first");
            }
            String uri;
            std::filesystem::path path;
            String error;
            if (!AssetSystem::Get().Authoring().ResolveWritablePath(asset->_uri, uri, path, error))
            {
                return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, error);
            }
            return AutomationResult::Ok();
        }

        AutomationObject UIAssetResult(const AssetRecord &asset)
        {
            const auto handle = AssetSystem::Get().GetHandle<Object>(asset._guid);
            return {{"source", AutomationValue("authored")}, {"asset_guid", AutomationValue(asset._guid.ToString())},
                {"asset_path", AutomationValue(asset._uri)}, {"revision", AutomationValue(AssetSystem::Get().Authoring().EditState(asset._guid)._revision)},
                {"snapshot_revision", AutomationValue(handle.GetRevision())}, {"dirty", AutomationValue(AssetSystem::Get().Authoring().EditState(asset._guid).IsDirty())},
                {"widget", ReadUIJson(SerializeWidgetAuthoringBody(*AssetSystem::Get().GetHandle<WidgetAsset>(asset._guid).ResolveMutableSnapshot()))}};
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

        class WidgetPatchCommand final : public IEditorCommand
        {
        public:
            WidgetPatchCommand(const AssetRecord &asset, Ref<WidgetAsset> after)
                : _guid(asset._guid), _asset_pin(AssetSystem::Get().PinAsset(_guid, EAssetPinReason::kEditSession)),
                  _before(AssetSystem::Get().GetHandle<WidgetAsset>(asset._guid).ResolveMutableSnapshot()), _after(std::move(after)),
                  _expected_revision(AssetSystem::Get().Authoring().EditState(asset._guid)._revision),
                  _expected_snapshot(AssetSystem::Get().GetHandle<Object>(_guid).GetRevision())
            {
            }

            EditorCommandResult Validate(EditorCommandContext &) override
            {
                const auto asset = AssetSystem::Get().Database().Find(_guid);
                if (!asset || asset->_type != WidgetAsset::StaticType())
                {
                    return {false, AutomationErrors::kAssetNotFound, "Widget no longer exists"};
                }
                const auto &expected = _undone ? _before : _after;
                const auto current = AssetSystem::Get().GetHandle<WidgetAsset>(_guid).ResolveMutableSnapshot();
                const auto state = AssetSystem::Get().Authoring().EditState(_guid);
                if (!current || !expected || (!_executed && (state.IsDirty() || state._revision != _expected_revision ||
                     AssetSystem::Get().GetHandle<Object>(_guid).GetRevision() != _expected_snapshot)) ||
                    (_executed && SerializeWidgetAuthoringBody(*current) != SerializeWidgetAuthoringBody(*expected)))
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
                Vector<WidgetValidationDiagnostic> diagnostics;
                const String body = SerializeWidgetAuthoringBody(*snapshot);
                if (!ValidateWidgetAuthoringJson(body, {}, diagnostics))
                {
                    return {false, "ui_validation_failed", "Widget resources or content are no longer valid"};
                }
                auto candidate = MakeRef<WidgetAsset>(snapshot->Name());
                candidate->SetDesignSize(snapshot->DesignSize());
                candidate->SetRoot(CloneUIElementTree(snapshot->RootRef()));
                String error;
                if (!AssetSystem::Get().Authoring().PublishEditedAsset(_guid, candidate, AssetSystem::Get().Authoring().EditState(_guid)._revision,
                    AssetSystem::Get().GetHandle<Object>(_guid).GetRevision(), error))
                {
                    return {false, "asset_revision_conflict", error};
                }
                _executed = true;
                _undone = undone;
                return {true, {}, {}};
            }

            Guid _guid;
            AssetResidencyPin _asset_pin;
            Ref<WidgetAsset> _before;
            Ref<WidgetAsset> _after;
            u64 _expected_revision = 0u;
            u64 _expected_snapshot = 0u;
            bool _executed = false;
            bool _undone = false;
        };
    }

    void AutomationUIService::Register(EditorAutomationRegistry &registry, GameplayRunSession *session)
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
        for (const char *method : {"ui.inspect_style", "ui.copy_template", "ui.apply_style"})
        {
            AutomationMethodDesc descriptor;
            descriptor._name = method;
            const bool inspect = descriptor._name == "ui.inspect_style", copy_template = descriptor._name == "ui.copy_template";
            descriptor._description = "Copy/bake existing persisted Widget styles or template subtrees; no linked references or global theme changes.";
            descriptor._permission = inspect ? EAutomationPermission::kReadOnly : EAutomationPermission::kDestructiveWrite;
            descriptor._run_mode = inspect ? EAutomationRunMode::kAny : EAutomationRunMode::kEdit;
            descriptor._input_schema.AddParam("asset_guid", "Existing target WidgetAsset GUID; exactly one GUID or path.", EAutomationValueType::kGuid);
            descriptor._input_schema.AddParam("asset_path", "Existing target WidgetAsset logical URI; exclusive with asset_guid.",
                EAutomationValueType::kString);
            if (!copy_template)
            {
                descriptor._input_schema.AddParam("element_guid", "Existing authored target element GUID.", EAutomationValueType::kGuid, true);
            }
            if (!inspect)
            {
                descriptor._input_schema.AddParam("expected_revision", "Exact target asset edit revision; same contract as ui.patch.",
                    EAutomationValueType::kInteger, true);
                descriptor._input_schema.AddParam("source_asset_guid", "Existing immutable source WidgetAsset GUID.", EAutomationValueType::kGuid, true);
                descriptor._input_schema.AddParam("source_revision", "Exact source edit revision: unsigned integer or decimal string.",
                    EAutomationValueType::kAny, true);
                descriptor._input_schema.AddParam("source_element_guid", "Source subtree or persisted style element GUID.", EAutomationValueType::kGuid, true);
            }
            if (copy_template)
            {
                descriptor._input_schema.AddParam("parent_guid", "Existing target container GUID.", EAutomationValueType::kGuid, true);
                descriptor._input_schema.AddParam("index", "Destination child insertion index.", EAutomationValueType::kInteger, true).SetRange(0.0, 16384.0);
                descriptor._input_schema.AddParam("slot", "Complete destination parent-owned slot, using ui.describe child_slot schema.",
                    EAutomationValueType::kObject, true);
            }
            AutomationHandler handler = inspect ? InspectStyle : copy_template ? CopyTemplate : ApplyStyle;
            registry.Register(method, std::move(descriptor), std::move(handler));
        }
        for (const char *method : {"ui.inspect", "ui.validate_layout", "ui.interact"})
        {
            AutomationMethodDesc descriptor;
            descriptor._name = method;
            descriptor._description = "Bounded native runtime observation, isolated preview layout or semantic routed input; never advances frames.";
            descriptor._permission = descriptor._name == "ui.interact" ? EAutomationPermission::kSafeWrite : EAutomationPermission::kReadOnly;
            descriptor._run_mode = EAutomationRunMode::kAny;
            if (descriptor._name == "ui.inspect" || descriptor._name == "ui.validate_layout")
            {
                descriptor._input_schema.AddParam("asset_guid", "Registered WidgetAsset GUID selector.", EAutomationValueType::kGuid);
            }
            if (descriptor._name == "ui.inspect")
            {
                descriptor._input_schema.AddParam("source", "runtime; authored and preview use their dedicated methods.", EAutomationValueType::kString);
                descriptor._input_schema.AddParam("owner", "scene (default active Scene) or persistent (explicit global owner).",
                    EAutomationValueType::kString);
                descriptor._input_schema.AddParam("max_items", "Widget bound 1..128, default 64.", EAutomationValueType::kInteger);
                descriptor._input_schema.AddParam("max_elements", "Element bound 1..1024, total budget 1024.", EAutomationValueType::kInteger);
                descriptor._input_schema.AddParam("widget_handle", "Full u32 index/generation; exclusive Widget selectors.", EAutomationValueType::kObject);
                descriptor._input_schema.AddParam("widget_handles", "At most 128 full handles; empty selects none.",
                    EAutomationValueType::kObject, false, true);
                descriptor._input_schema.AddParam("widget_name", "Exact unambiguous runtime template name.", EAutomationValueType::kString);
                descriptor._input_schema.AddParam("element_guid", "Authored element GUID; exclusive with element_path.", EAutomationValueType::kGuid);
                descriptor._input_schema.AddParam("element_path", "Exact child index path; requires exactly one Widget.", EAutomationValueType::kString);
            }
            else if (descriptor._name == "ui.validate_layout")
            {
                descriptor._input_schema.AddParam("asset_path", "Registered WidgetAsset URI; exclusive with asset_guid.", EAutomationValueType::kString);
                descriptor._input_schema.AddParam("profiles",
                    "1..16 profiles: width/height 1..4096, scale_mode, reference_resolution, match, dpi, mock_values.",
                    EAutomationValueType::kObject, true, true);
            }
            else
            {
                descriptor._input_schema.AddParam("widget_handle", "Full u32 index/generation.", EAutomationValueType::kObject, true);
                descriptor._input_schema.AddParam("expected_layout_revision", "Exact completed revision as integer or unsigned decimal string.",
                    EAutomationValueType::kAny, true);
                descriptor._input_schema.AddParam("action", "pointer_click, focus, navigate, submit or cancel; synchronous native route.",
                    EAutomationValueType::kString, true);
                descriptor._input_schema.AddParam("element_guid", "Authored target GUID for click/focus.", EAutomationValueType::kGuid);
                descriptor._input_schema.AddParam("direction", "navigate only: previous/next/up/down/left/right.", EAutomationValueType::kString);
                descriptor._input_schema.AddParam("run_id", "Required active caller run ID; outside-run omission is explicit.", EAutomationValueType::kString);
                descriptor._input_schema.AddParam("run_instance", "Required opaque instance token from active gameplay.status; unique on every Start.",
                    EAutomationValueType::kGuid);
            }
            for (auto &parameter : descriptor._input_schema._params)
            {
                if (parameter._name == "widget_handle" || parameter._name == "widget_handles")
                {
                    parameter.AddField("index", "Slot index u32.", EAutomationValueType::kInteger, true).SetRange(0.0, 4294967295.0);
                    parameter.AddField("generation", "Live generation u32.", EAutomationValueType::kInteger, true).SetRange(1.0, 4294967295.0);
                }
                else if (parameter._name == "profiles")
                {
                    parameter.AddField("width", "Target physical pixels.", EAutomationValueType::kInteger, true).SetRange(1.0, 4096.0);
                    parameter.AddField("height", "Target physical pixels; total at most 8388608.", EAutomationValueType::kInteger, true).SetRange(1.0, 4096.0);
                    parameter.AddField("scale_mode", "Native scaler.", EAutomationValueType::kString)._enum_values =
                        {"expand", "letterbox", "scale_with_screen_size", "constant_pixel_size"};
                    parameter.AddField("reference_resolution", "Two positive finite design units.", EAutomationValueType::kVector);
                    parameter.AddField("match", "Width/height log interpolation.", EAutomationValueType::kFloat).SetRange(0.0, 1.0);
                    parameter.AddField("dpi", "Host metadata; game pixels are not multiplied by DPI.", EAutomationValueType::kFloat).SetRange(0.5, 4.0);
                    auto &mock = parameter.AddField("mock_values", "At most 128 clone-only updates.", EAutomationValueType::kObject, false, true);
                    mock.AddField("element_guid", "Unique authored target GUID.", EAutomationValueType::kGuid, true);
                    mock.AddField("text", "Text/Button, at most 4096 bytes.", EAutomationValueType::kString);
                    mock.AddField("value", "ProgressBar normalized value.", EAutomationValueType::kFloat).SetRange(0.0, 1.0);
                    mock.AddField("visible", "Clone visibility.", EAutomationValueType::kBool);
                }
            }
            if (descriptor._name == "ui.inspect")
            {
                registry.Register(method, std::move(descriptor), [session](EditorAutomationContext &context, const AutomationObject &arguments)
                {
                    if (session != nullptr && session->IsStepInProgress())
                    {
                        return AutomationResult::Fail("not_ready", "UI inspection requires a completed gameplay step");
                    }
                    return InspectRuntime(context, arguments);
                });
            }
            else if (descriptor._name == "ui.validate_layout")
            {
                registry.Register(method, std::move(descriptor), ValidateLayout);
            }
            else
            {
                registry.Register(method, std::move(descriptor), [session](EditorAutomationContext &context, const AutomationObject &arguments)
                    { return Interact(context, arguments, session); });
            }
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
        auto asset = FindUIAsset(arguments);
        if (!asset)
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
        std::optional<AssetRecord> asset;
        const auto checked = ReadUIPatchSource(arguments, asset);
        if (!checked._success)
        {
            return checked;
        }
        auto candidate = PrepareWidgetAssetPatch(*AssetSystem::Get().GetHandle<WidgetAsset>(asset->_guid).ResolveMutableSnapshot(), AutomationJson::Write(arguments.at("operations")), diagnostics);
        if (candidate == nullptr)
        {
            return UIFailure(diagnostics);
        }
        auto result = UIAssetResult(*asset);
        result.emplace("valid", AutomationValue(true));
        result.emplace("diff", UIDiff(*AssetSystem::Get().GetHandle<WidgetAsset>(asset->_guid).ResolveMutableSnapshot(), *candidate));
        result["widget"] = ReadUIJson(SerializeWidgetAuthoringBody(*candidate));
        return AutomationResult::Ok(AutomationValue(std::move(result)));
    }

    AutomationResult AutomationUIService::Patch(EditorAutomationContext &, const AutomationObject &arguments)
    {
        std::optional<AssetRecord> asset;
        const auto checked = ReadUIPatchSource(arguments, asset);
        if (!checked._success)
        {
            return checked;
        }
        Vector<WidgetValidationDiagnostic> diagnostics;
        auto candidate = PrepareWidgetAssetPatch(*AssetSystem::Get().GetHandle<WidgetAsset>(asset->_guid).ResolveMutableSnapshot(), AutomationJson::Write(arguments.at("operations")), diagnostics);
        if (candidate == nullptr)
        {
            return UIFailure(diagnostics);
        }
        const AutomationValue diff = UIDiff(*AssetSystem::Get().GetHandle<WidgetAsset>(asset->_guid).ResolveMutableSnapshot(), *candidate);
        if (SerializeWidgetAuthoringBody(*AssetSystem::Get().GetHandle<WidgetAsset>(asset->_guid).ResolveMutableSnapshot()) == SerializeWidgetAuthoringBody(*candidate))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Patch does not change the Widget");
        }
        const Guid guid = asset->_guid;
        const auto applied = EditorCommandManager::Get().ExecuteCommand(MakeScope<WidgetPatchCommand>(*asset, std::move(candidate)));
        if (!applied._success)
        {
            return CommandResultToAutomation(applied);
        }
        asset = AssetSystem::Get().Database().Find(guid);
        if (!asset)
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
namespace Ailu::Editor
{
    namespace
    {
        using Value = AutomationValue;
        using ObjectValue = AutomationObject;
        using ArrayValue = AutomationArray;

        Value UIVector(Vector2f value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) ? Value(ArrayValue{Value(value.x), Value(value.y)}) : Value(nullptr);
        }
        Value UIRect(Vector4f value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z) && std::isfinite(value.w) ?
                Value(ArrayValue{Value(value.x), Value(value.y), Value(value.z), Value(value.w)}) : Value(nullptr);
        }
        Value UIHandle(UI::GameUIHandle handle)
        {
            return handle.IsValid() ? Value(ObjectValue{{"index", Value(handle._index)}, {"generation", Value(handle._generation)}}) : Value(nullptr);
        }
        Value UIElementHandle(UI::GameUIElementHandle handle)
        {
            return Value(ObjectValue{{"widget", UIHandle(handle._widget)}, {"element_guid", Value(handle._element.ToString())}});
        }
        Value UIObservationDiagnostics(const Vector<UI::UIObservationDiagnostic> &diagnostics)
        {
            ArrayValue result;
            for (const auto &diagnostic : diagnostics)
            {
                ObjectValue item{{"code", Value(diagnostic._code)}, {"severity", Value(diagnostic._severity)},
                    {"message", Value(diagnostic._message)}, {"target", Value(diagnostic._path)},
                    {"element_guid", Value(diagnostic._element.ToString())}, {"suggestion", Value(diagnostic._suggestion)}};
                if (diagnostic._has_rects)
                {
                    item.emplace("actual", UIRect(diagnostic._actual));
                    item.emplace("expected", UIRect(diagnostic._expected));
                }
                result.emplace_back(Value(std::move(item)));
            }
            return Value(std::move(result));
        }
        bool UIUnsigned(const Value &value, u64 &out, bool allow_string = false)
        {
            if (value.IsInt())
            {
                if (const auto *signed_value = std::get_if<i64>(&value.StorageRef()); signed_value != nullptr && *signed_value < 0)
                {
                    return false;
                }
                out = value.AsUInt();
                return true;
            }
            if (allow_string && value.IsString())
            {
                const auto text = value.AsString();
                if (text.empty())
                {
                    return false;
                }
                const auto parsed = std::from_chars(text.data(), text.data() + text.size(), out);
                return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
            }
            return false;
        }
        bool UIReadHandle(const Value &value, UI::GameUIHandle &handle)
        {
            if (!value.IsObject() || !UIFields(value.AsObject(), {"index", "generation"}) || value.AsObject().size() != 2u)
            {
                return false;
            }
            const auto &object = value.AsObject();
            u64 index = 0u, generation = 0u;
            if (!UIUnsigned(object.at("index"), index) || !UIUnsigned(object.at("generation"), generation) ||
                index >= UI::GameUIHandle::kInvalidIndex || generation == 0u || generation > UINT32_MAX)
            {
                return false;
            }
            handle = {static_cast<u32>(index), static_cast<u32>(generation)};
            return true;
        }
        bool UIReadBound(const ObjectValue &arguments, const char *name, u32 &out, u32 maximum)
        {
            const auto field = arguments.find(name);
            if (field == arguments.end())
            {
                return true;
            }
            u64 value = 0u;
            if (!UIUnsigned(field->second, value) || value == 0u || value > maximum)
            {
                return false;
            }
            out = static_cast<u32>(value);
            return true;
        }
        bool UIReadVector(const Value &value, Vector2f &out)
        {
            if (!value.IsArray() || value.AsArray().size() != 2u)
            {
                return false;
            }
            const auto &items = value.AsArray();
            if (!items[0].IsNumber() || !items[1].IsNumber())
            {
                return false;
            }
            const f64 x = items[0].AsFloat(), y = items[1].AsFloat();
            if (!std::isfinite(x) || !std::isfinite(y) || x <= 0.0 || y <= 0.0 || x > 16383.0 || y > 16383.0)
            {
                return false;
            }
            out = {static_cast<f32>(x), static_cast<f32>(y)};
            return true;
        }
        String UIScaleName(UI::EGameUIScaleMode mode)
        {
            switch (mode)
            {
            case UI::EGameUIScaleMode::kConstantPixelSize: return "constant_pixel_size";
            case UI::EGameUIScaleMode::kScaleWithScreenSize: return "scale_with_screen_size";
            case UI::EGameUIScaleMode::kLetterbox: return "letterbox";
            default: return "expand";
            }
        }
    }

    AutomationValue AutomationUIService::LayoutValue(const UI::WidgetLayoutObservation &layout)
    {
        ArrayValue elements;
        for (const auto &element : layout._elements)
        {
            ObjectValue item{{"guid", Value(element._guid.ToString())}, {"parent_guid", Value(element._parent.ToString())},
                {"child_index", Value(element._child_index)}, {"name", Value(element._name)}, {"type", Value(element._type)},
                {"path", Value(element._path)}, {"role", Value(element._role)}, {"visible", Value(element._visible)},
                {"enabled", Value(element._enabled)}, {"focusable", Value(element._focusable)}, {"focused", Value(element._focused)},
                {"hit_test_visible", Value(element._hit_test_visible)}, {"geometry_available", Value(element._geometry_available)},
                {"text", element._has_text ? Value(element._text) : Value(nullptr)}, {"text_truncated", Value(element._text_truncated)},
                {"value", element._has_value ? Value(element._value) : Value(nullptr)}, {"value_units", Value(element._value_units)},
                {"value_range", element._has_value ? Value(ArrayValue{Value(element._value_min), Value(element._value_max)}) : Value(nullptr)},
                {"checked", element._has_checked ? Value(element._checked) : Value(nullptr)},
                {"occlusion", Value("unknown")}, {"interactable", !layout._input_enabled ? Value(false) :
                    element._probe_reachable ? Value(true) : Value(nullptr)}};
            if (element._geometry_available)
            {
                ArrayValue quad, matrix;
                for (Vector2f corner : element._logical_quad)
                {
                    quad.push_back(UIVector(corner));
                }
                for (u32 row = 0u; row < 4u; ++row)
                {
                    for (u32 column = 0u; column < 4u; ++column)
                    {
                        matrix.emplace_back(Value(element._world_transform[row][column]));
                    }
                }
                item.emplace("geometry", Value(ObjectValue{{"local_rect", UIRect(element._local_rect)},
                    {"logical_bounds", UIRect(element._logical_bounds)}, {"logical_quad", Value(std::move(quad))},
                    {"world_matrix_row_major", Value(std::move(matrix))}, {"pixel_rect", UIRect(element._pixel_rect)},
                    {"window_rect", layout._has_window_mapping ? UIRect(element._window_rect) : Value(nullptr)},
                    {"pixel_clip", element._clip_known ? UIRect(element._pixel_clip) : Value(nullptr)},
                    {"intentional_clip", Value(element._intentional_clip)}}));
                item.emplace("hit_probe", Value(ObjectValue{{"known", Value(element._probe_known)},
                    {"reachable_at_point", element._probe_known ? Value(element._probe_reachable) : Value(nullptr)},
                    {"window_point", layout._has_window_mapping ? UIVector(element._probe_window_point) : Value(nullptr)},
                    {"surface_input_point", layout._has_window_mapping ? Value(nullptr) : UIVector(element._probe_window_point)},
                    {"hit_guid", Value(element._probe_hit.ToString())},
                    {"basis", Value("native_hit_test_at_sampled_point; not physical Editor occlusion proof")}}));
            }
            else
            {
                item.emplace("geometry", Value(nullptr));
                item.emplace("hit_probe", Value(nullptr));
            }
            item.emplace("text_metrics", element._has_text_metrics ? UIVector(element._text_size) : Value(nullptr));
            elements.emplace_back(Value(std::move(item)));
        }
        return Value(ObjectValue{{"available", Value(layout._available)}, {"reason", Value(layout._reason)},
            {"layout_ready", Value(layout._layout._ready)}, {"interaction_enabled", Value(layout._input_enabled)},
            {"layout_revision", Value(std::to_string(layout._layout._revision))},
            {"frame_index", layout._layout._has_frame_index ? Value(std::to_string(layout._layout._frame_index)) : Value(nullptr)},
            {"layout_size", UIVector(layout._layout_size)}, {"pixel_size", UIVector(layout._pixel_size)}, {"scale", UIVector(layout._scale)},
            {"offset", UIVector(layout._offset)}, {"host_window_rect", layout._has_window_mapping ? UIRect(layout._host_rect) : Value(nullptr)},
            {"content_scale", Value(layout._content_scale)},
            {"coordinate_contract", Value("local rect + world matrix -> logical quad -> viewport scale/offset -> output pixels -> host window pixels")},
            {"elements", Value(std::move(elements))}, {"diagnostics", UIObservationDiagnostics(layout._diagnostics)}, {"truncated", Value(layout._truncated)}});
    }

    static AutomationResult ReadRuntimeUI(const ObjectValue &arguments, const SceneManagement::Scene *trusted_runtime_scene, bool persistent_only)
    {
        if (!UIFields(arguments, {"max_items", "max_elements", "widget_handles"}))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unknown UI snapshot field");
        }
        UI::GameUIObservationRequest request;
        request._scene = trusted_runtime_scene;
        request._persistent_only = persistent_only;
        if (!UIReadBound(arguments, "max_items", request._max_widgets, 128u) || !UIReadBound(arguments, "max_elements", request._max_elements, 1024u))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "max_items must be 1..128 and max_elements 1..1024");
        }
        if (const auto handles = arguments.find("widget_handles"); handles != arguments.end())
        {
            if (!handles->second.IsArray() || handles->second.AsArray().size() > 128u)
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "widget_handles must contain at most128 full handles");
            }
            request._has_widget_whitelist = true;
            for (const Value &value : handles->second.AsArray())
            {
                UI::GameUIHandle handle;
                if (!UIReadHandle(value, handle))
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Each widget handle requires exact u32 index/generation");
                }
                request._widget_handles.push_back(handle);
            }
        }
        if ((!persistent_only && (trusted_runtime_scene == nullptr || trusted_runtime_scene != SceneManagement::SceneMgr::Get().ActiveScene())) ||
            UI::GameUIService::Get() == nullptr)
        {
            return AutomationResult::Ok(Value(ObjectValue{{"available", Value(false)}, {"reason", Value("not_ready")},
                {"diagnostics", Value(ArrayValue{})}, {"truncated", Value(false)}, {"widgets", Value(ArrayValue{})}}));
        }
        const auto observed = UI::GameUIService::Get()->Inspect(request);
        if (!observed._available && observed._reason != "not_ready")
        {
            return AutomationResult::Fail(observed._reason, "Native UI observation rejected the request");
        }
        ArrayValue widgets;
        for (const auto &widget : observed._widgets)
        {
            ObjectValue item{{"handle", UIHandle(widget._handle)}, {"asset_guid", Value(widget._asset_guid.ToString())}, {"name", Value(widget._name)},
                {"source", Value("runtime")}, {"ownership", Value(widget._ownership == UI::EGameUIOwnership::kScene ? "scene" : "persistent")},
                {"layer", Value(widget._layer == UI::EGameUILayer::kHud ? "hud" : widget._layer == UI::EGameUILayer::kScreen ? "screen" : "popup")},
                {"visible", Value(widget._visible)}, {"blocking", Value(widget._blocking)}, {"design_size", UIVector(widget._design_size)},
                {"scaler", Value(ObjectValue{{"mode", Value(UIScaleName(widget._scaler._mode))},
                    {"reference_resolution", UIVector(widget._scaler._reference_resolution)}, {"match", Value(widget._scaler._match_width_or_height)}})},
                {"origin_asset_revision", widget._has_origin_revision ? Value(std::to_string(widget._origin_asset_revision)) : Value(nullptr)},
                {"origin_snapshot_revision", widget._has_origin_revision ? Value(std::to_string(widget._origin_snapshot_revision)) : Value(nullptr)},
                {"layout", AutomationUIService::LayoutValue(widget._tree)}};
            widgets.emplace_back(Value(std::move(item)));
        }
        return AutomationResult::Ok(Value(ObjectValue{{"available", Value(observed._available)}, {"reason", Value(observed._reason)},
            {"diagnostics", UIObservationDiagnostics(observed._diagnostics)}, {"truncated", Value(observed._truncated)},
            {"widgets", Value(std::move(widgets))}}));
    }
}

namespace Ailu::Editor
{
    AutomationResult AutomationUIService::Snapshot(EditorAutomationContext &, const ObjectValue &arguments,
                                                   const SceneManagement::Scene *trusted_runtime_scene)
    {
        return ReadRuntimeUI(arguments, trusted_runtime_scene, false);
    }

    AutomationResult AutomationUIService::PreparePreview(const WidgetAsset &asset, const ObjectValue &profile, Ref<UI::Widget> &widget,
                                                         bool execute_isolated_layout)
    {
        widget.reset();
        if (!UIFields(profile, {"width", "height", "scale_mode", "reference_resolution", "match", "dpi", "mock_values"}) ||
            !profile.contains("width") || !profile.contains("height"))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Preview requires width/height and only declared profile fields");
        }
        u32 width = 0u, height = 0u;
        if (!UIReadBound(profile, "width", width, 4096u) || !UIReadBound(profile, "height", height, 4096u) ||
            static_cast<u64>(width) * height > 8388608u)
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Preview dimensions must be 1..4096 and at most8388608 pixels");
        }
        UI::GameUIScalerConfig scaler;
        if (const auto mode = profile.find("scale_mode"); mode != profile.end())
        {
            if (!mode->second.IsString())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "scale_mode must be a supported native scaler name");
            }
            const auto value = mode->second.AsString();
            if (value == "constant_pixel_size")
            {
                scaler._mode = UI::EGameUIScaleMode::kConstantPixelSize;
            }
            else if (value == "scale_with_screen_size")
            {
                scaler._mode = UI::EGameUIScaleMode::kScaleWithScreenSize;
            }
            else if (value == "letterbox")
            {
                scaler._mode = UI::EGameUIScaleMode::kLetterbox;
            }
            else if (value != "expand")
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unknown scale_mode");
            }
        }
        if (const auto reference = profile.find("reference_resolution"); reference != profile.end() &&
            !UIReadVector(reference->second, scaler._reference_resolution))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "reference_resolution must be two finite positive native design units");
        }
        if (const auto match = profile.find("match"); match != profile.end())
        {
            if (!match->second.IsNumber() || !std::isfinite(match->second.AsFloat()) || match->second.AsFloat() < 0.0 || match->second.AsFloat() > 1.0)
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "match must be finite in0..1");
            }
            scaler._match_width_or_height = static_cast<f32>(match->second.AsFloat());
        }
        f64 dpi = 1.0;
        if (const auto requested_dpi = profile.find("dpi"); requested_dpi != profile.end())
        {
            if (!requested_dpi->second.IsNumber() || !std::isfinite(requested_dpi->second.AsFloat()) ||
                requested_dpi->second.AsFloat() < 0.5 || requested_dpi->second.AsFloat() > 4.0)
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "dpi must be finite in0.5..4");
            }
            dpi = requested_dpi->second.AsFloat();
        }
        const auto diagnostics = UI::InspectWidgetAssetDiagnostics(asset);
        if (std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto &item) { return item._severity == "error"; }))
        {
            auto error = AutomationError::Make("ui_validation_failed", "Invalid native Widget asset");
            error._details.emplace("diagnostics", UIObservationDiagnostics(diagnostics));
            return AutomationResult::Fail(std::move(error));
        }
        auto clone = asset.CreateInstance();
        if (clone == nullptr || clone->Root() == nullptr)
        {
            return AutomationResult::Fail("not_ready", "Widget preview clone is unavailable");
        }
        const Vector2f pixels{static_cast<f32>(width), static_cast<f32>(height)};
        const auto transform = UI::GameUIService::ComputeViewportTransform(pixels, asset.DesignSize(), scaler);
        clone->SetParent(nullptr);
        clone->SetInputWindow(nullptr);
        // The render role uses existing viewport projection/raster scaling; the preview never enters live service slots.
        clone->SetGameUI(true);
        clone->SetSize(transform._layout_size);
        clone->SetViewportTransform(transform._scale, transform._offset);
        clone->SetInputViewport({0.0f, 0.0f, pixels.x, pixels.y}, pixels);
        clone->BindOutput(nullptr);
        clone->_is_receive_event = false;
        if (const auto mocks = profile.find("mock_values"); mocks != profile.end())
        {
            if (!mocks->second.IsArray() || mocks->second.AsArray().size() > 128u)
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "mock_values must be a bounded array");
            }
            std::set<Guid> seen;
            for (const Value &mock : mocks->second.AsArray())
            {
                if (!mock.IsObject() || !UIFields(mock.AsObject(), {"element_guid", "text", "value", "visible"}))
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unknown mock field");
                }
                const auto &fields = mock.AsObject();
                if (!fields.contains("element_guid") || !fields.at("element_guid").IsString())
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "Mock requires an authored element GUID");
                }
                const Guid guid(fields.at("element_guid").AsString());
                UI::UIElement *element = guid.IsValid() ? clone->Root()->FindChildByGuid(guid) : nullptr;
                if (element == nullptr || !seen.insert(guid).second)
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "Mock element is missing or duplicated");
                }
                if (const auto text = fields.find("text"); text != fields.end())
                {
                    if (!text->second.IsString() || text->second.AsString().size() > 4096u)
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Mock text must be at most4096 bytes");
                    }
                    if (auto *label = dynamic_cast<UI::Text *>(element); label != nullptr)
                    {
                        label->SetText(text->second.AsString(), false);
                    }
                    else if (auto *button = dynamic_cast<UI::Button *>(element); button != nullptr)
                    {
                        button->SetText(text->second.AsString(), false);
                    }
                    else
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidType, "Mock text target is not Text/Button");
                    }
                }
                if (const auto value = fields.find("value"); value != fields.end())
                {
                    auto *progress = dynamic_cast<UI::ProgressBar *>(element);
                    if (progress == nullptr || !value->second.IsNumber() || !std::isfinite(value->second.AsFloat()) ||
                        value->second.AsFloat() < 0.0 || value->second.AsFloat() > 1.0)
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Mock value requires ProgressBar and a finite normalized value");
                    }
                    progress->SetValue(static_cast<f32>(value->second.AsFloat()));
                }
                if (const auto visible = fields.find("visible"); visible != fields.end())
                {
                    if (!visible->second.IsBool())
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Mock visibility must be boolean");
                    }
                    element->SetVisible(visible->second.AsBool());
                }
            }
        }
        clone->Root()->InvalidateLayout(true);
        if (execute_isolated_layout)
        {
            for (u32 pass = 0u; pass < 4u && !clone->CompletedLayout()._ready; ++pass)
            {
                clone->PreUpdate(0.0f);
                clone->Update(0.0f);
            }
        }
        widget = std::move(clone);
        return AutomationResult::Ok(Value(ObjectValue{{"width", Value(width)}, {"height", Value(height)},
            {"scale_mode", Value(UIScaleName(scaler._mode))}, {"reference_resolution", UIVector(scaler._reference_resolution)},
            {"match", Value(scaler._match_width_or_height)}, {"host_dpi", Value(dpi)},
            {"dpi_application", Value("Game UI uses viewport raster scale; host DPI is not multiplied into layout or output pixels")},
            {"source", Value("preview")}, {"rendered", Value(false)}, {"diagnostics", UIObservationDiagnostics(diagnostics)}}));
    }

    AutomationResult AutomationUIService::ValidateLayout(EditorAutomationContext &, const ObjectValue &arguments)
    {
        if (!UIFields(arguments, {"asset_guid", "asset_path", "profiles"}) || !arguments.contains("profiles") ||
            !arguments.at("profiles").IsArray() || arguments.at("profiles").AsArray().empty() || arguments.at("profiles").AsArray().size() > 16u)
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Expected asset identity and1..16 isolated layout profiles");
        }
        auto asset = FindUIAsset(arguments);
        if (!asset)
        {
            return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "Widget asset is unavailable");
        }
        ArrayValue profiles;
        bool valid = true;
        for (const Value &profile : arguments.at("profiles").AsArray())
        {
            if (!profile.IsObject())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Each layout profile must be an object");
            }
            Ref<UI::Widget> preview;
            auto prepared = PreparePreview(*AssetSystem::Get().GetHandle<WidgetAsset>(asset->_guid).ResolveMutableSnapshot(), profile.AsObject(), preview, true);
            if (!prepared._success)
            {
                return prepared;
            }
            auto result = prepared._data.AsObject();
            auto layout = UI::InspectWidgetLayout(*preview, {static_cast<f32>(result.at("width").AsUInt()),
                                                            static_cast<f32>(result.at("height").AsUInt())}, 1024u);
            const bool profile_valid = layout._available && layout._layout._ready && !layout._truncated &&
                std::none_of(layout._diagnostics.begin(), layout._diagnostics.end(), [](const auto &item) { return item._severity == "error"; });
            valid = valid && profile_valid;
            result.emplace("valid", Value(profile_valid));
            result.emplace("layout_execution", Value("isolated_cpu_layout; not a render/frame advancement"));
            result.emplace("layout", LayoutValue(layout));
            profiles.emplace_back(Value(std::move(result)));
        }
        return AutomationResult::Ok(Value(ObjectValue{{"asset_guid", Value(asset->_guid.ToString())},
            {"asset_revision", Value(std::to_string(AssetSystem::Get().Authoring().EditState(asset->_guid)._revision))}, {"valid", Value(valid)}, {"profiles", Value(std::move(profiles))}}));
    }
}

namespace Ailu::Editor
{
    AutomationResult AutomationUIService::InspectRuntime(EditorAutomationContext &context, const ObjectValue &arguments)
    {
        if (!UIFields(arguments, {"source", "owner", "max_items", "max_elements", "widget_handle", "widget_handles", "asset_guid", "widget_name",
                                  "element_guid", "element_path"}))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unknown runtime UI inspection field");
        }
        if (arguments.contains("source") && (!arguments.at("source").IsString() || arguments.at("source").AsString() != "runtime"))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                "Use ui.inspect_asset for authored data or ui.preview_inspect for isolated previews");
        }
        const bool persistent_only = arguments.contains("owner") && arguments.at("owner").IsString() &&
            arguments.at("owner").AsString() == "persistent";
        if (arguments.contains("owner") && (!arguments.at("owner").IsString() ||
            (arguments.at("owner").AsString() != "scene" && !persistent_only)))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "owner must be scene or persistent");
        }
        u32 selector_count = 0u;
        for (const char *key : {"widget_handle", "widget_handles", "asset_guid", "widget_name"})
        {
            selector_count += arguments.contains(key) ? 1u : 0u;
        }
        if (selector_count > 1u || (arguments.contains("element_guid") && arguments.contains("element_path")))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Use one Widget selector and one element selector");
        }
        ObjectValue query;
        for (const char *key : {"max_items", "max_elements", "widget_handles"})
        {
            if (arguments.contains(key))
            {
                query.emplace(key, arguments.at(key));
            }
        }
        if (arguments.contains("widget_handle"))
        {
            query.emplace("widget_handles", Value(ArrayValue{arguments.at("widget_handle")}));
        }
        const auto *scene = persistent_only ? nullptr : SceneManagement::SceneMgr::Get().ActiveScene();
        auto *service = UI::GameUIService::Get();
        if (arguments.contains("asset_guid") || arguments.contains("widget_name"))
        {
            const bool by_asset = arguments.contains("asset_guid");
            const Value &selector = arguments.at(by_asset ? "asset_guid" : "widget_name");
            if (!selector.IsString() || selector.AsString().empty() || (by_asset && !Guid(selector.AsString()).IsValid()))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Selector requires a nonempty name or valid asset GUID");
            }
            if (service == nullptr || (!persistent_only && scene == nullptr))
            {
                return AutomationResult::Fail("not_ready", "Runtime UI owner is unavailable");
            }
            if (service->WidgetCount() > 128u)
            {
                return AutomationResult::Fail("capacity", "Use an explicit full Widget handle when more than128 instances are active");
            }
            UI::GameUIObservationRequest selection;
            selection._scene = scene;
            selection._persistent_only = persistent_only;
            selection._max_widgets = 128u;
            selection._max_elements = 1u;
            const auto candidates = service->Inspect(selection);
            ArrayValue matches;
            for (const auto &candidate : candidates._widgets)
            {
                if (by_asset ? candidate._asset_guid == Guid(selector.AsString()) : candidate._name == selector.AsString())
                {
                    matches.push_back(UIHandle(candidate._handle));
                }
            }
            if (matches.size() != 1u)
            {
                return AutomationResult::Fail(matches.empty() ? "widget_not_found" : "ambiguous_widget", "Resolve the runtime instance by full handle");
            }
            query.emplace("widget_handles", Value(std::move(matches)));
        }
        auto observed = ReadRuntimeUI(query, scene, persistent_only);
        if (!observed._success)
        {
            return observed;
        }
        auto result = observed._data.AsObject();
        result.emplace("source", Value("runtime"));
        result.emplace("owner", Value(persistent_only ? "persistent" : "scene"));
        result.emplace("scene_guid", scene != nullptr ? Value(scene->AssetGuid().ToString()) : Value(nullptr));
        if (arguments.contains("element_guid") || arguments.contains("element_path"))
        {
            const bool by_guid = arguments.contains("element_guid");
            const Value &selector = arguments.at(by_guid ? "element_guid" : "element_path");
            if (!selector.IsString() || selector.AsString().empty() || (by_guid && !Guid(selector.AsString()).IsValid()))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Element selector must be a valid GUID or exact index path");
            }
            const auto &widgets = result.at("widgets").AsArray();
            if (widgets.size() != 1u)
            {
                return AutomationResult::Fail("ambiguous_widget", "Element selection requires exactly one runtime Widget");
            }
            auto widget = widgets[0].AsObject();
            auto layout = widget.at("layout").AsObject();
            ArrayValue matches;
            for (const Value &element : layout.at("elements").AsArray())
            {
                const auto &fields = element.AsObject();
                if (fields.at(by_guid ? "guid" : "path").AsString() == selector.AsString())
                {
                    matches.push_back(element);
                }
            }
            if (layout.at("truncated").AsBool())
            {
                return AutomationResult::Fail("truncated", "Cannot prove element identity from a truncated tree; increase max_elements within native bounds");
            }
            if (matches.size() != 1u)
            {
                return AutomationResult::Fail(matches.empty() ? "element_not_found" : "ambiguous_element",
                    "Element selector must identify exactly one element");
            }
            layout["elements"] = Value(std::move(matches));
            widget["layout"] = Value(std::move(layout));
            result["widgets"] = Value(ArrayValue{Value(std::move(widget))});
        }
        return AutomationResult::Ok(Value(std::move(result)));
    }
}

namespace Ailu::Editor
{
    AutomationResult AutomationUIService::Interact(EditorAutomationContext &, const ObjectValue &arguments, GameplayRunSession *session)
    {
        if (session != nullptr && session->IsStepInProgress())
        {
            return AutomationResult::Fail("not_ready", "UI interaction requires a completed gameplay step");
        }
        if (!UIFields(arguments, {"widget_handle", "element_guid", "expected_layout_revision", "action", "direction", "run_id", "run_instance"}) ||
            !arguments.contains("widget_handle") || !arguments.contains("expected_layout_revision") || !arguments.contains("action"))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Full widget_handle, expected_layout_revision and action are required");
        }
        auto *service = UI::GameUIService::Get();
        if (service == nullptr)
        {
            return AutomationResult::Fail("not_ready", "Game UI owner is unavailable");
        }
        UI::GameUIInteractionRequest request;
        if (!UIReadHandle(arguments.at("widget_handle"), request._target._widget) ||
            !UIUnsigned(arguments.at("expected_layout_revision"), request._expected_layout_revision, true) ||
            request._expected_layout_revision == 0u || !arguments.at("action").IsString())
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Malformed widget identity/layout revision/action");
        }
        request._action = arguments.at("action").AsString();
        if (const auto element = arguments.find("element_guid"); element != arguments.end())
        {
            if (!element->second.IsString() || !Guid(element->second.AsString()).IsValid())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "element_guid must identify an authored element");
            }
            request._target._element = Guid(element->second.AsString());
        }
        if (request._action == "navigate")
        {
            const auto direction = arguments.find("direction");
            if (direction == arguments.end() || !direction->second.IsString())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "navigate requires an explicit direction");
            }
            const std::map<String, UI::EUINavigation> directions{{"previous", UI::EUINavigation::kPrevious}, {"next", UI::EUINavigation::kNext},
                {"up", UI::EUINavigation::kUp}, {"down", UI::EUINavigation::kDown}, {"left", UI::EUINavigation::kLeft}, {"right", UI::EUINavigation::kRight}};
            const auto found = directions.find(direction->second.AsString());
            if (found == directions.end())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unsupported navigation direction");
            }
            request._direction = found->second;
        }
        else if (arguments.contains("direction"))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "direction applies only to navigate");
        }
        const bool in_run = session != nullptr && session->HasActiveRun();
        if (in_run)
        {
            if (!arguments.contains("run_id") || !arguments.at("run_id").IsString() || arguments.at("run_id").AsString() != session->Status()._run_id ||
                !arguments.contains("run_instance") || !arguments.at("run_instance").IsString() ||
                arguments.at("run_instance").AsString() != session->Status()._run_instance || session->RuntimeScene() == nullptr)
            {
                return AutomationResult::Fail("run_identity_conflict", "Interaction must match this exact run instance and its actual runtime Scene");
            }
            UI::GameUIObservationRequest ownership;
            ownership._scene = session->RuntimeScene();
            ownership._has_widget_whitelist = true;
            ownership._widget_handles = {request._target._widget};
            ownership._max_elements = 1u;
            const auto checked = service->Inspect(ownership);
            if (!checked._available)
            {
                return AutomationResult::Fail(checked._reason, "Interaction Widget does not belong to this run");
            }
        }
        else if (arguments.contains("run_id") || arguments.contains("run_instance"))
        {
            return AutomationResult::Fail(AutomationErrors::kGameplayNotRunning, "No matching active run");
        }
        const String request_run_id = in_run ? session->Status()._run_id : String{};
        const String request_run_instance = in_run ? session->Status()._run_instance : String{};
        const u64 request_step = in_run ? session->CurrentStep() : 0u;
        const auto receipt = service->Interact(request);
        return AutomationResult::Ok(Value(ObjectValue{{"receipt_id", Value(std::to_string(receipt._receipt_id))},
            {"applied", Value(receipt._applied)}, {"consumed", Value(receipt._consumed)}, {"blocking", Value(receipt._blocking)},
            {"clicked", Value(receipt._clicked)}, {"reason", Value(receipt._reason)}, {"route", Value(receipt._route)},
            {"target", UIElementHandle(receipt._target)}, {"hit", UIElementHandle(receipt._hit)}, {"focus", UIElementHandle(receipt._focus)},
            {"window_point", UIVector(receipt._window_point)}, {"layout_revision", Value(std::to_string(receipt._layout_revision))},
            {"frame_index", Value(std::to_string(receipt._frame_index))}, {"execution", Value("synchronous_owner_input_route; no frame advancement")},
            {"run_id", in_run ? Value(request_run_id) : Value(nullptr)},
            {"run_instance", in_run ? Value(request_run_instance) : Value(nullptr)},
            {"applied_step", in_run ? Value(std::to_string(request_step)) : Value(nullptr)}}));
    }

    AutomationResult AutomationUIService::AssertOne(EditorAutomationContext &, const ObjectValue &assertion, const GameplayRunSession &session)
    {
        if (session.IsStepInProgress())
        {
            return AutomationResult::Fail("not_ready", "UI assertions require a completed gameplay step");
        }
        if (!UIFields(assertion, {"type", "run_id", "run_instance", "scene_guid", "scene_revision", "step_index", "widget_handle", "element_guid",
                                  "visible", "focused", "text", "value", "tolerance", "units", "layout_revision", "frame_index",
                                  "event_type", "after_sequence", "receipt_id"}) ||
            !assertion.contains("type") || !assertion.at("type").IsString() || !assertion.contains("run_id") || !assertion.at("run_id").IsString() ||
            !assertion.contains("run_instance") || !assertion.at("run_instance").IsString() ||
            !assertion.contains("scene_guid") || !assertion.at("scene_guid").IsString() || !assertion.contains("step_index") ||
            !assertion.contains("scene_revision") || !assertion.contains("widget_handle"))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "UI assertions require type/run/run_instance/Scene/revision/step/Widget identities");
        }
        u64 step = 0u, scene_revision = 0u;
        if (!UIUnsigned(assertion.at("step_index"), step, true) || !UIUnsigned(assertion.at("scene_revision"), scene_revision, true))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Invalid assertion step or Scene revision");
        }
        const auto *scene = session.RuntimeScene();
        const auto &status = session.Status();
        if (scene == nullptr || assertion.at("run_id").AsString() != status._run_id ||
            assertion.at("run_instance").AsString() != status._run_instance || assertion.at("scene_guid").AsString() != status._scene_guid ||
            step != status._step_index || scene_revision != scene->EditRevision())
        {
            return AutomationResult::Fail("run_identity_conflict", "UI assertion does not match the current actual run instance/Scene/step");
        }
        auto *service = UI::GameUIService::Get();
        UI::GameUIHandle handle;
        if (service == nullptr || !UIReadHandle(assertion.at("widget_handle"), handle))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "A valid complete Widget handle is required");
        }
        Guid element_guid;
        if (assertion.contains("element_guid"))
        {
            if (!assertion.at("element_guid").IsString() || !Guid(assertion.at("element_guid").AsString()).IsValid())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "Invalid assertion element GUID");
            }
            element_guid = Guid(assertion.at("element_guid").AsString());
        }
        const auto finish = [](bool passed, String code, String message)
        {
            return AutomationResult::Ok(Value(ObjectValue{{"passed", Value(passed)}, {"code", Value(std::move(code))},
                {"message", Value(std::move(message))}}));
        };
        const String type = assertion.at("type").AsString();
        std::set<String> allowed{"type", "run_id", "run_instance", "scene_guid", "scene_revision", "step_index", "widget_handle",
                                 "layout_revision", "frame_index"};
        if (type == "ui_widget_visible")
        {
            allowed.insert("visible");
        }
        else if (type == "ui_layout_valid")
        {
        }
        else if (type == "ui_text_equals" || type == "ui_value_near" || type == "ui_focus" || type == "ui_event_occurred")
        {
            allowed.insert("element_guid");
            if (!element_guid.IsValid())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "This UI assertion requires an authored element GUID");
            }
            if (type == "ui_text_equals")
            {
                allowed.insert("text");
            }
            else if (type == "ui_focus")
            {
                allowed.insert("focused");
            }
            else if (type == "ui_value_near")
            {
                allowed.insert({"value", "tolerance", "units"});
            }
            else
            {
                allowed.insert({"event_type", "after_sequence", "receipt_id"});
            }
        }
        else
        {
            return AutomationResult::Fail("unsupported", "Unknown UI assertion type");
        }
        for (const auto &[key, value] : assertion)
        {
            if (!allowed.contains(key))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Field does not apply to this UI assertion type");
            }
        }
        const bool has_layout_token = assertion.contains("layout_revision") || assertion.contains("frame_index");
        u64 expected_layout = 0u, expected_frame = 0u;
        if ((has_layout_token || type == "ui_layout_valid") && (!assertion.contains("layout_revision") || !assertion.contains("frame_index") ||
            !UIUnsigned(assertion.at("layout_revision"), expected_layout, true) || !UIUnsigned(assertion.at("frame_index"), expected_frame, true)))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Both explicit widget layout/frame tokens are required when supplied");
        }
        if (type == "ui_event_occurred")
        {
            if (!session.IsUIObservationEnabled())
            {
                return AutomationResult::Fail("not_ready", "Start the run with observe_domains:[ui] before observing UI events");
            }
            if (session.EventsTruncated())
            {
                return AutomationResult::Fail("truncated", "Cannot assert against a truncated run event queue");
            }
            u64 after = 0u, receipt = 0u;
            if (!element_guid.IsValid() || !assertion.contains("after_sequence") || !UIUnsigned(assertion.at("after_sequence"), after, true) ||
                !assertion.contains("event_type") || !assertion.at("event_type").IsString() || assertion.at("event_type").AsString() != "click" ||
                (assertion.contains("receipt_id") && !UIUnsigned(assertion.at("receipt_id"), receipt, true)))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Event assertion requires element GUID, click and after_sequence");
            }
            UI::GameUIObservationRequest ownership;
            ownership._scene = scene;
            ownership._has_widget_whitelist = true;
            ownership._widget_handles = {handle};
            ownership._max_elements = 1u;
            const auto selected = service->Inspect(ownership);
            if (selected._widgets.size() != 1u)
            {
                return AutomationResult::Fail(selected._reason.empty() ? "not_ready" : selected._reason, "Event target no longer belongs to this run");
            }
            bool layout_conflict = false;
            for (const auto &event : session.Events())
            {
                if (event._domain == "ui" && event._sequence > after && event._ui_event.has_value())
                {
                    const auto &value = *event._ui_event;
                    if (value._source._widget == handle && value._source._element == element_guid && value._type == "click" &&
                        value._scene_guid == scene->AssetGuid() && value._scene_instance_id == scene->ID() &&
                        (!assertion.contains("receipt_id") || value._receipt_id == receipt))
                    {
                        if (has_layout_token && (!value._layout_ready || expected_layout != value._layout_revision || expected_frame != value._frame_index))
                        {
                            layout_conflict = true;
                            continue;
                        }
                        return finish(true, {}, {});
                    }
                }
            }
            if (layout_conflict)
            {
                return AutomationResult::Fail("layout_revision_conflict", "Recorded UI events do not match the supplied layout/frame tokens");
            }
            return finish(false, "ui_event_missing", "No matching actual native UI event was recorded after the requested sequence");
        }
        UI::GameUIObservationRequest request;
        request._scene = scene;
        request._has_widget_whitelist = true;
        request._widget_handles = {handle};
        request._max_elements = type == "ui_widget_visible" ? 1u : 1024u;
        const auto observed = service->Inspect(request);
        if (!observed._available || observed._widgets.size() != 1u)
        {
            return AutomationResult::Fail(observed._reason.empty() ? "not_ready" : observed._reason, "Widget is not available in this actual run");
        }
        const auto &widget = observed._widgets[0];
        const auto &stamp = widget._tree._layout;
        if (has_layout_token && (!stamp._ready || expected_layout != stamp._revision || !stamp._has_frame_index || expected_frame != stamp._frame_index))
        {
            return AutomationResult::Fail("layout_revision_conflict", "Widget layout is incomplete or supplied tokens are stale");
        }
        if (type == "ui_widget_visible")
        {
            if (!assertion.contains("visible") || !assertion.at("visible").IsBool())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "visible must be boolean");
            }
            return finish(widget._visible == assertion.at("visible").AsBool(), "ui_visibility_mismatch", "Actual Widget visibility comparison");
        }
        if (widget._tree._truncated)
        {
            return AutomationResult::Fail("truncated", "The selected UI tree or text value is truncated");
        }
        if (type == "ui_layout_valid")
        {
            const bool valid = std::none_of(widget._tree._diagnostics.begin(), widget._tree._diagnostics.end(),
                                            [](const auto &diagnostic) { return diagnostic._severity == "error"; });
            return finish(valid, "ui_layout_invalid", "Actual transformed geometry diagnostic comparison");
        }
        const UI::UIElementObservation *element = nullptr;
        for (const auto &candidate : widget._tree._elements)
        {
            if (candidate._guid == element_guid)
            {
                if (element != nullptr)
                {
                    return AutomationResult::Fail("ambiguous_element", "Duplicated authored element GUID");
                }
                element = &candidate;
            }
        }
        if (element == nullptr)
        {
            return AutomationResult::Fail("element_not_found", "Element does not exist in this complete selected tree");
        }
        if (type == "ui_text_equals")
        {
            if (!assertion.contains("text") || !assertion.at("text").IsString())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "text must be an exact string");
            }
            if (!element->_has_text)
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidType, "Selected element has no native text value");
            }
            return finish(element->_text == assertion.at("text").AsString(), "ui_text_mismatch", "Actual native text comparison");
        }
        if (type == "ui_focus")
        {
            if (!assertion.contains("focused") || !assertion.at("focused").IsBool())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "focused must be boolean");
            }
            return finish(element->_focused == assertion.at("focused").AsBool(), "ui_focus_mismatch", "Actual UIManager focus comparison");
        }
        if (type == "ui_value_near")
        {
            if (!assertion.contains("value") || !assertion.at("value").IsNumber() || !std::isfinite(assertion.at("value").AsFloat()) ||
                !assertion.contains("tolerance") || !assertion.at("tolerance").IsNumber() || !std::isfinite(assertion.at("tolerance").AsFloat()) ||
                assertion.at("tolerance").AsFloat() < 0.0 || !assertion.contains("units") || !assertion.at("units").IsString() ||
                assertion.at("units").AsString() != element->_value_units || assertion.at("value").AsFloat() < element->_value_min ||
                assertion.at("value").AsFloat() > element->_value_max ||
                assertion.at("tolerance").AsFloat() > static_cast<f64>(element->_value_max) - element->_value_min)
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                    "Value comparison requires a finite in-range value, nonnegative tolerance within the range and exact native units");
            }
            if (!element->_has_value || !std::isfinite(element->_value))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidType, "Selected element has no finite native numeric value");
            }
            return finish(std::abs(element->_value - assertion.at("value").AsFloat()) <= assertion.at("tolerance").AsFloat(),
                "ui_value_mismatch", "Actual native value comparison with explicit units");
        }
        return AutomationResult::Fail("unsupported", "Unknown UI assertion type");
    }
}


namespace Ailu::Editor
{
    AutomationResult AutomationUIService::InspectStyle(EditorAutomationContext &, const AutomationObject &arguments)
    {
        if (!UIFields(arguments, {"asset_guid", "asset_path", "element_guid"}) || !arguments.contains("element_guid") ||
            !arguments.at("element_guid").IsString() || !Guid(arguments.at("element_guid").AsString()).IsValid())
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Select one WidgetAsset and an authored element GUID");
        }
        auto asset = FindUIAsset(arguments);
        if (!asset)
        {
            return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "Widget style source is unavailable");
        }
        Vector<WidgetValidationDiagnostic> diagnostics;
        const String style = InspectWidgetStyle(*AssetSystem::Get().GetHandle<WidgetAsset>(asset->_guid).ResolveMutableSnapshot(), Guid(arguments.at("element_guid").AsString()), diagnostics);
        if (style.empty())
        {
            return UIFailure(diagnostics);
        }
        auto result = ReadUIJson(style).AsObject();
        result.emplace("asset_guid", AutomationValue(asset->_guid.ToString()));
        result.emplace("asset_revision", AutomationValue(std::to_string(AssetSystem::Get().Authoring().EditState(asset->_guid)._revision)));
        result.emplace("source", AutomationValue("authored"));
        return AutomationResult::Ok(AutomationValue(std::move(result)));
    }

    AutomationResult AutomationUIService::CopyTemplate(EditorAutomationContext &context, const AutomationObject &arguments)
    {
        return Reuse(context, arguments, true);
    }

    AutomationResult AutomationUIService::ApplyStyle(EditorAutomationContext &context, const AutomationObject &arguments)
    {
        return Reuse(context, arguments, false);
    }

    AutomationResult AutomationUIService::Reuse(EditorAutomationContext &context, const AutomationObject &arguments, bool copy_template)
    {
        const bool valid_fields = copy_template ?
            UIFields(arguments, {"asset_guid", "asset_path", "expected_revision", "source_asset_guid", "source_revision", "source_element_guid",
                                 "parent_guid", "index", "slot"}) :
            UIFields(arguments, {"asset_guid", "asset_path", "expected_revision", "source_asset_guid", "source_revision", "source_element_guid",
                                 "element_guid"});
        const auto valid_guid = [&](const char *field)
        {
            return arguments.contains(field) && arguments.at(field).IsString() && Guid(arguments.at(field).AsString()).IsValid();
        };
        u64 source_revision = 0u, insertion_index = 0u;
        if (!valid_fields || !valid_guid("source_asset_guid") || !valid_guid("source_element_guid") ||
            !arguments.contains("source_revision") || !UIUnsigned(arguments.at("source_revision"), source_revision, true) ||
            !valid_guid(copy_template ? "parent_guid" : "element_guid") ||
            (copy_template && (!arguments.contains("index") || !UIUnsigned(arguments.at("index"), insertion_index, false) || insertion_index > 16384u ||
                !arguments.contains("slot") || !arguments.at("slot").IsObject())))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Invalid copy source, authored element identity, index or destination slot");
        }
        AutomationObject patch_arguments;
        for (const char *key : {"asset_guid", "asset_path", "expected_revision"})
        {
            if (arguments.contains(key))
            {
                patch_arguments.emplace(key, arguments.at(key));
            }
        }
        patch_arguments.emplace("operations", AutomationValue(AutomationArray{}));
        std::optional<AssetRecord> destination;
        const auto checked = ReadUIPatchSource(patch_arguments, destination);
        if (!checked._success)
        {
            return checked;
        }
        const Guid destination_guid = destination->_guid;
        const auto destination_object = std::dynamic_pointer_cast<WidgetAsset>(AssetSystem::Get().GetHandle<WidgetAsset>(destination->_guid).ResolveMutableSnapshot());
        const auto destination_snapshot = AssetSystem::Get().GetHandle<Object>(destination_guid).GetRevision();
        const Guid source_guid(arguments.at("source_asset_guid").AsString());
        if (source_guid == destination_guid)
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Copy source and destination must be different assets; source remains immutable");
        }
        auto source = FindUIAsset({{"asset_guid", AutomationValue(source_guid.ToString())}});
        if (!source)
        {
            return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "Source WidgetAsset is unavailable");
        }
        const auto source_state = AssetSystem::Get().Authoring().EditState(source->_guid);
        if (source_state._revision != source_revision || source_state.IsDirty())
        {
            return AutomationResult::Fail("asset_revision_conflict", "Copy source revision changed or has an unsaved editor copy");
        }
        const auto source_object = std::dynamic_pointer_cast<WidgetAsset>(AssetSystem::Get().GetHandle<WidgetAsset>(source->_guid).ResolveMutableSnapshot());
        const auto source_snapshot = AssetSystem::Get().GetHandle<Object>(source_guid).GetRevision();
        const Guid source_element(arguments.at("source_element_guid").AsString());
        Vector<WidgetValidationDiagnostic> diagnostics;
        String operations, mapping;
        const bool prepared = copy_template ?
            PrepareWidgetTemplateCopy(*source_object, source_element, *destination_object, Guid(arguments.at("parent_guid").AsString()),
                static_cast<u32>(insertion_index), AutomationJson::Write(arguments.at("slot")), operations, mapping, diagnostics) :
            PrepareWidgetStyleCopy(*source_object, source_element, *destination_object, Guid(arguments.at("element_guid").AsString()), operations, diagnostics);
        if (!prepared)
        {
            return UIFailure(diagnostics);
        }
        source = AssetSystem::Get().Database().Find(source_guid);
        const auto refreshed_source_state = AssetSystem::Get().Authoring().EditState(source_guid);
        if (!source || AssetSystem::Get().GetHandle<WidgetAsset>(source_guid).ResolveMutableSnapshot() != source_object ||
            refreshed_source_state._revision != source_revision || refreshed_source_state.IsDirty() ||
            AssetSystem::Get().GetHandle<Object>(source_guid).GetRevision() != source_snapshot)
        {
            return AutomationResult::Fail("asset_revision_conflict", "Copy source changed while preparing the immutable snapshot");
        }
        destination = AssetSystem::Get().Database().Find(destination_guid);
        if (!destination || AssetSystem::Get().GetHandle<WidgetAsset>(destination->_guid).ResolveMutableSnapshot() != destination_object ||
            AssetSystem::Get().GetHandle<Object>(destination_guid).GetRevision() != destination_snapshot)
        {
            return AutomationResult::Fail("asset_revision_conflict", "Copy destination snapshot changed while preparing the operation");
        }
        patch_arguments["operations"] = ReadUIJson(operations);
        const bool changed = !patch_arguments.at("operations").AsArray().empty();
        AutomationResult result;
        if (changed)
        {
            result = Patch(context, patch_arguments);
        }
        else
        {
            const auto rechecked = ReadUIPatchSource(patch_arguments, destination);
            if (!rechecked._success)
            {
                return rechecked;
            }
            auto unchanged = UIAssetResult(*destination);
            unchanged.emplace("committed", AutomationValue(false));
            unchanged.emplace("saved", AutomationValue(false));
            result = AutomationResult::Ok(AutomationValue(std::move(unchanged)));
        }
        if (!result._success)
        {
            return result;
        }
        auto value = result._data.AsObject();
        value.emplace("changed", AutomationValue(changed));
        value.emplace("mode", AutomationValue("copy_baked"));
        value.emplace("source_provenance", AutomationValue(AutomationObject{{"asset_guid", AutomationValue(source_guid.ToString())},
            {"asset_revision", AutomationValue(std::to_string(source_revision))}, {"snapshot_revision", AutomationValue(std::to_string(source_snapshot))},
            {"element_guid", AutomationValue(source_element.ToString())}}));
        if (copy_template)
        {
            value.emplace("guid_map", ReadUIJson(mapping));
        }
        else
        {
            value.emplace("precedence", AutomationValue("local_override > copied_preset > current_theme_default"));
        }
        return AutomationResult::Ok(AutomationValue(std::move(value)));
    }
}
