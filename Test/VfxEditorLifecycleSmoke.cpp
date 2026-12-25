#include "VfxEditorLifecycleSmoke.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#if defined(AILU_ENABLE_EDITOR_TEST_HARNESSES) && AILU_ENABLE_EDITOR_TEST_HARNESSES
#include "VfxEditorTimelineSmoke.h"
#include "VfxComponentEditorSmoke.h"
#include "VfxAssetEditorControlsSmoke.h"
#include "VfxMeshEditorSmoke.h"
#include "VfxTrailEditorSmoke.h"
#include "VfxParameterEditorSmoke.h"
#include "VfxChildEditorSmoke.h"
#include "Vfx/VfxCompositionAutomation.h"
#include "Vfx/VfxParameterAutomation.h"
#include "Assets/AssetTypeRegistry.h"
#include "Assets/VfxAuthoring.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationService.h"
#include "Dock/DockManager.h"
#include "EditorApp.h"
#include "Editors/VfxAssetEditor.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/AssetSystem.h"
#include "Project/ProjectManager.h"
#include "Render/Texture.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/UIFramework.h"
#include "UI/Widget.h"
#include "Widgets/AssetEditorRegistry.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <unordered_set>

namespace Ailu::Editor
{
    struct VfxEditorLifecycleProbe
    {
        static AutomationValue Particles(VfxAssetEditor &editor, u64 instance_serial = 0u)
        {
            VfxParticleObservation observation;
            String error;
            if (!editor._preview || !editor._preview->Observe(observation, error, instance_serial))
            {
                return AutomationValue(nullptr);
            }
            const auto vector2 = [](const Vector2f &v) { return AutomationValue(AutomationArray{AutomationValue(v.x), AutomationValue(v.y)}); };
            const auto vector3 = [](const Vector3f &v)
            { return AutomationValue(AutomationArray{AutomationValue(v.x), AutomationValue(v.y), AutomationValue(v.z)}); };
            const auto vector4 = [](const Vector4f &v)
            { return AutomationValue(AutomationArray{AutomationValue(v.x), AutomationValue(v.y), AutomationValue(v.z), AutomationValue(v.w)}); };
            return AutomationValue(AutomationObject{{"available", AutomationValue(observation._available)},
                                                     {"sampled", AutomationValue(observation._sampled)},
                                                     {"nonfinite_count", AutomationValue(observation._nonfinite_count)},
                                                     {"bounds", AutomationValue(AutomationObject{{"min", vector3(observation._position_min)},
                                                                                                  {"max", vector3(observation._position_max)}})},
                                                     {"velocity_min", vector3(observation._velocity_min)}, {"velocity_max", vector3(observation._velocity_max)},
                                                     {"size_min", vector2(observation._size_min)}, {"size_max", vector2(observation._size_max)},
                                                     {"color_min", vector4(observation._color_min)}, {"color_max", vector4(observation._color_max)},
                                                     {"age_min", AutomationValue(observation._age_min)}, {"age_max", AutomationValue(observation._age_max)},
                                                     {"lifetime_min", AutomationValue(observation._lifetime_min)},
                                                     {"lifetime_max", AutomationValue(observation._lifetime_max)}});
        }

        static AutomationValue Observe(VfxAssetEditor &editor)
        {
            const auto *widget = editor.ContentWidget();
            const auto status = editor.PreviewStatus();
            AutomationArray controls, child_observations;
            u64 triggers = 0u;
            for (const auto &request: editor._control_requests)
            {
                AutomationObject control{{"action", AutomationValue(request._action)},
                                         {"event_id", AutomationValue(request._event_id.ToString())}, {"time", AutomationValue(request._time)},
                                         {"parameter_index", AutomationValue(request._parameter_index)}};
                if (request._action == "parameter" && request._parameter_index < editor._parameter_requests.size())
                {
                    const auto &parameter = editor._parameter_requests[request._parameter_index];
                    AutomationValue value;
                    if (!parameter._value_json.empty())
                        AutomationJson::Read(parameter._value_json, value);
                    control.emplace("parameter_id", AutomationValue(parameter._parameter_id.ToString()));
                    control.emplace("parameter_value", std::move(value));
                }
                controls.emplace_back(std::move(control));
                triggers += request._action == "trigger" ? 1u : 0u;
            }
            for (const auto &child: status._runtime._children)
                child_observations.emplace_back(AutomationObject{{"instance_serial", AutomationValue(child._instance_serial)},
                                                                 {"observation", Particles(editor, child._instance_serial)}});
            AutomationObject result{{"parameters", VfxParameterValues(status._runtime._parameters)},
                                    {"parameter_requests", AutomationValue(static_cast<u64>(editor._parameter_requests.size()))},
                                    {"control_requests", AutomationValue(static_cast<u64>(editor._control_requests.size()))},
                                    {"trigger_requests", AutomationValue(triggers)}, {"queued_controls", AutomationValue(std::move(controls))},
                                    {"child_observations", AutomationValue(std::move(child_observations))},
                                    {"capture_id", AutomationValue(editor._capture_id)}, {"capture_age", AutomationValue(editor._capture_age)},
                                    {"settle_frames", AutomationValue(editor._settle_frames)},
                                    {"last_preview_frame", AutomationValue(editor._last_preview_frame)},
                                    {"application_frame", AutomationValue(Application::Get().GetFrameCount())},
                                    {"theme_revision", AutomationValue(editor._theme_revision)},
                                    {"widget_needs_update", AutomationValue(widget && widget->NeedsUpdate())},
                                    {"widget_visible", AutomationValue(widget && widget->_visibility == UI::EVisibility::kVisible)},
                                    {"preview_rebind_pending", AutomationValue(editor._rebind_pending)},
                                    {"emitter_velocity", AutomationValue(AutomationArray{AutomationValue(editor._settings._emitter_velocity.x),
                                                        AutomationValue(editor._settings._emitter_velocity.y),
                                                        AutomationValue(editor._settings._emitter_velocity.z)})}};
            AppendVfxCompositionFields(result, status._runtime);
            result["preview_stale"] = AutomationValue(status._stale);
            result["editor_conflict"] = AutomationValue(editor._conflict);
            result["editor_revision"] = AutomationValue(editor._revision);
            result["editor_snapshot_revision"] = AutomationValue(editor._snapshot_revision);
            AutomationArray pins;
            if (editor._preview)
            {
                for (const auto &pin: editor._preview->GetPinnedAssets())
                {
                    const auto handle = AssetSystem::Get().GetHandle<VfxAsset>(pin._asset_guid);
                    pins.emplace_back(AutomationObject{{"asset_guid", AutomationValue(pin._asset_guid.ToString())},
                            {"snapshot_revision", AutomationValue(pin._snapshot_revision)},
                            {"current_revision", AutomationValue(handle.GetRevision())}, {"current_valid", AutomationValue(handle.IsValid())}});
                }
            }
            result["pinned_assets"] = AutomationValue(std::move(pins));
            return AutomationValue(std::move(result));
        }
    };
}

namespace Ailu::Tests::VfxEditorLifecycleSmoke
{
    bool HoldRequested()
    {
        const char *value = std::getenv("AILU_VFX_EDITOR_HOLD");
        return value != nullptr && StringView(value) == "1";
    }

    namespace
    {
        namespace fs = std::filesystem;
        using namespace Editor;
        using Value = AutomationValue;
        using Body = AutomationObject;
        using Array = AutomationArray;

        bool Within(const fs::path &path, const fs::path &parent)
        {
            const auto relative = path.lexically_relative(parent);
            return !relative.empty() && !relative.is_absolute() && *relative.begin() != ".." && path != parent;
        }

        Value Float4(const Vector4f &value) { return Value(Array{Value(value.x), Value(value.y), Value(value.z), Value(value.w)}); }

        Body ObserveElement(UI::UIElement &element)
        {
            Body result{{"name", Value(element.Name())},
                        {"id", Value(element.ID())},
                        {"type", Value(element.GetType()->FullName())},
                        {"rect", Float4(element.GetArrangeRect())},
                        {"visible", Value(element.IsVisible())},
                        {"enabled", Value(element.IsInteractiveEnabled())},
                        {"state_visible", Value(element.IsStateVisible())}};
            if (const auto *visual = element.GetPresentedVisual())
            {
                result.emplace("presented_content_color", Float4(visual->_content_color));
            }
            if (auto *input = dynamic_cast<UI::InputBlock *>(&element))
            {
                result.emplace("text", Value(input->GetContent()));
            }
            else if (auto *text = dynamic_cast<UI::Text *>(&element))
            {
                result.emplace("text", Value(text->GetText()));
            }
            if (auto *image = dynamic_cast<UI::Image *>(&element))
            {
                result.emplace("tint_color", Float4(image->_tint_color));
                result.emplace("uv_rect", Float4(image->_uv_rect));
                if (auto *texture = image->GetTexture())
                {
                    const auto handle = texture->Handle();
                    result.emplace("texture", Value(Body{{"id", Value(texture->ID())},
                                                         {"name", Value(texture->Name())},
                                                         {"width", Value(static_cast<u32>(texture->Width()))},
                                                         {"height", Value(static_cast<u32>(texture->Height()))},
                                                         {"handle_index", Value(handle._index)},
                                                         {"handle_generation", Value(handle._generation)},
                                                         {"ready", Value(texture->IsReady())},
                                                         {"upload_revision", Value(texture->UploadRevision())}}));
                }
                else
                {
                    result.emplace("texture", Value(nullptr));
                }
            }
            if (auto *scroll = dynamic_cast<UI::ScrollView *>(&element))
            {
                result.emplace("scroll_clip", Float4(scroll->InspectScrollClipRect()));
            }
            return result;
        }

        void RegisterHeldEditor(EditorAutomationRegistry &registry, const Ref<VfxAssetEditor> &editor)
        {
            const Weak<VfxAssetEditor> weak_editor = editor;
            auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
            const auto scene_lifetime = scene->LifetimeReference();
            const Guid asset_guid = editor->GetAssetGuid();
            AutomationMethodDesc desc;
            desc._name = "test.vfx_editor";
            desc._description = "Debug HOLD fixture only: inspect real VFX controls or invoke their UI callbacks. "
                                "Synthetic events are not native input acceptance.";
            desc._permission = EAutomationPermission::kExternalEffect;
            auto &action = desc._input_schema.AddParam("action", "inspect, click, set_text or scroll", EAutomationValueType::kEnum, true);
            action._enum_values = {"inspect", "click", "set_text", "scroll"};
            desc._input_schema.AddParam("name", "Exact stable control Name; omitted inspect lists Vfx controls", EAutomationValueType::kString);
            desc._input_schema.AddParam("text", "InputBlock text; set_text only", EAutomationValueType::kString);
            desc._input_schema.AddParam("delta", "ScrollView synthetic wheel delta, finite [-10000,10000]", EAutomationValueType::kFloat);
            registry.Register(
                    "test.vfx_editor", std::move(desc),
                    [weak_editor, scene_lifetime, asset_guid](EditorAutomationContext &context, const Body &arguments)
                    {
                        for (const auto permission: {EAutomationPermission::kReadOnly, EAutomationPermission::kSafeWrite,
                                                     EAutomationPermission::kDestructiveWrite, EAutomationPermission::kExternalEffect})
                        {
                            if (context._policy == nullptr || !context._policy->Has(permission))
                            {
                                return AutomationResult::Fail("permission_denied", "The held fixture requires the trusted all-permissions host");
                            }
                        }
                        const auto owner = weak_editor.lock();
                        const auto lifetime = scene_lifetime.lock();
                        auto *active_scene = SceneManagement::SceneMgr::Get().ActiveScene();
                        if (!Application::IsMainThread() || !owner || !owner->HasAsset() || owner->GetAssetGuid() != asset_guid || !lifetime ||
                            lifetime->_scene != active_scene || active_scene == nullptr || Application::Get().GetWindowPtr() == nullptr ||
                            owner->ContentWidget() == nullptr || owner->ContentWidget()->Parent() != Application::Get().GetWindowPtr())
                        {
                            return AutomationResult::Fail("test_fixture_unavailable",
                                                          "The held editor, original Scene and main native Window must remain live");
                        }
                        const auto found_action = arguments.find("action");
                        if (found_action == arguments.end() || !found_action->second.IsString())
                        {
                            return AutomationResult::Fail("invalid_argument", "action is required");
                        }
                        const String action = found_action->second.AsString();
                        for (const auto &[key, value]: arguments)
                        {
                            (void) value;
                            const bool allowed =
                                    key == "action" || key == "name" || (action == "set_text" && key == "text") || (action == "scroll" && key == "delta");
                            if (!allowed)
                            {
                                return AutomationResult::Fail("invalid_argument", "Unknown field for this fixture action: " + key);
                            }
                        }
                        if (action != "inspect" && action != "click" && action != "set_text" && action != "scroll")
                        {
                            return AutomationResult::Fail("invalid_argument", "Unknown fixture action");
                        }
                        const auto found_name = arguments.find("name");
                        const String name = found_name == arguments.end() ? String{} : found_name->second.AsString();
                        if ((found_name != arguments.end() && (!found_name->second.IsString() || name.empty())) || (action != "inspect" && name.empty()))
                        {
                            return AutomationResult::Fail("invalid_argument", "A nonempty exact control name is required for mutations");
                        }
                        Vector<Ref<UI::UIElement>> matches;
                        Array controls;
                        const auto visit = [&](auto &&self, UI::UIElement *node) -> void
                        {
                            if (node == nullptr)
                            {
                                return;
                            }
                            if (!name.empty() && node->Name() == name)
                            {
                                matches.push_back(std::dynamic_pointer_cast<UI::UIElement>(node->SharedFromThis()));
                            }
                            if (node->Name().starts_with("Vfx.") && controls.size() < 512u)
                            {
                                controls.emplace_back(Value(ObserveElement(*node)));
                            }
                            for (const auto &child: node->GetChildren())
                            {
                                self(self, child.get());
                            }
                        };
                        visit(visit, owner->ContentWidget()->Root());
                        if ((!name.empty() && matches.size() != 1u) || (action != "inspect" && matches.empty()))
                        {
                            return AutomationResult::Fail("test_control_not_found", "Exact control Name must resolve to one current element");
                        }
                        bool handled = false;
                        if (action != "inspect")
                        {
                            auto &element = *matches.front();
                            if (!element.IsVisible() || !element.IsStateVisible() || !element.IsInteractiveEnabled())
                            {
                                return AutomationResult::Fail("test_control_unavailable", "The selected control is hidden or disabled");
                            }
                            if (action == "set_text")
                            {
                                auto *input = dynamic_cast<UI::InputBlock *>(&element);
                                const auto text = arguments.find("text");
                                if (input == nullptr || text == arguments.end() || !text->second.IsString() || text->second.AsString().size() > 4096u)
                                {
                                    return AutomationResult::Fail("invalid_argument", "set_text requires one InputBlock and text of at most 4096 bytes");
                                }
                                input->SetContent(text->second.AsString());
                                handled = true;
                            }
                            else
                            {
                                UI::UIEvent event{};
                                event._type = action == "click" ? UI::UIEvent::EType::kMouseClick : UI::UIEvent::EType::kMouseScroll;
                                event._key_code = static_cast<u32>(EKey::kLBUTTON);
                                event._target = &element;
                                event._current_target = &element;
                                const auto rect = element.GetArrangeRect();
                                event._mouse_position = {rect.x + rect.z * 0.5f, rect.y + rect.w * 0.5f};
                                if (action == "scroll")
                                {
                                    const auto delta = arguments.find("delta");
                                    if (dynamic_cast<UI::ScrollView *>(&element) == nullptr || delta == arguments.end() || !delta->second.IsNumber() ||
                                        !std::isfinite(delta->second.AsFloat()) || std::abs(delta->second.AsFloat()) > 10000.0)
                                    {
                                        return AutomationResult::Fail("invalid_argument", "scroll requires a ScrollView and finite delta in [-10000,10000]");
                                    }
                                    event._scroll_delta = static_cast<f32>(delta->second.AsFloat());
                                }
                                element.OnEvent(event);
                                handled = event._is_handled;
                            }
                        }
                        const auto status = owner->PreviewStatus();
                        Array emitters;
                        for (const auto &emitter: status._runtime._emitters)
                        {
                            emitters.emplace_back(Value(Body{{"id", Value(emitter._emitter_id.ToString())},
                                                             {"alive", Value(emitter._alive)},
                                                             {"capacity", Value(emitter._capacity)},
                                                             {"spawned", Value(emitter._spawned)},
                                                             {"dropped", Value(emitter._dropped_spawn)}}));
                        }
                        Body result{{"source", Value("held_vfx_editor_test_fixture")},
                                    {"native_input", Value(false)},
                                    {"frontend", VfxEditorLifecycleProbe::Observe(*owner)},
                                    {"observation", VfxEditorLifecycleProbe::Particles(*owner)},
                                    {"handled", Value(handled)},
                                    {"asset_guid", Value(status._asset_guid.ToString())},
                                    {"asset_revision", Value(status._asset_revision)},
                                    {"snapshot_revision", Value(status._snapshot_revision)},
                                    {"tick", Value(status._tick)},
                                    {"actual_time", Value(status._actual_time)},
                                    {"requested_time", Value(status._requested_time)},
                                    {"state", Value(static_cast<u32>(status._playback_state))},
                                    {"seek_state", Value(static_cast<u32>(status._seek_state))},
                                    {"render_generation", Value(status._render_generation)},
                                    {"render_pending", Value(status._render_pending)},
                                    {"alive", Value(status._runtime._diagnostics._alive)},
                                    {"trail_points", Value(status._runtime._diagnostics._trail_points)},
                                    {"trail_capacity", Value(status._runtime._diagnostics._trail_capacity)},
                                    {"trail_allocated_bytes", Value(status._runtime._diagnostics._trail_allocated_bytes)},
                                    {"trail_dropped_points", Value(status._runtime._diagnostics._trail_dropped_points)},
                                    {"runtime_available", Value(status._runtime._available)},
                                    {"runtime_error", Value(status._runtime._error_code)},
                                    {"error", Value(status._error)},
                                    {"dirty", Value(owner->IsDirty())},
                                    {"draft", Value(owner->HasDraft())},
                                    {"emitters", Value(std::move(emitters))},
                                    {"controls_before_action", Value(std::move(controls))}};
                        AppendVfxCompositionFields(result, status._runtime);
                        if (!matches.empty())
                        {
                            result.emplace("element", Value(ObserveElement(*matches.front())));
                        }
                        return AutomationResult::Ok(Value(std::move(result)));
                    });
        }

        struct Receipt
        {
            fs::path _root;
            String _phase = "setup";
            String _result = "RUNNING";
            String _error;
            String _asset_guid;
            String _asset_uri;
            bool _hold = false;
            bool _workspace = false;
            Array _checks;
            Array _operations;
            void Write() const
            {
                const Value report(Body{{"result", Value(_result)},
                                        {"phase", Value(_phase)},
                                        {"error", Value(_error)},
                                        {"checks", Value(_checks)},
                                        {"operations", Value(_operations)},
                                        {"native_input", Value("NOT_RUN")},
                                        {"visual_acceptance", Value("NOT_RUN")},
                                        {"hold", Value(_hold)},
                                        {"workspace", Value(_workspace)},
                                        {"asset_guid", Value(_asset_guid)},
                                        {"asset_uri", Value(_asset_uri)},
                                        {"limits", Value("Production Editor/Registry business paths at a joined owner-thread safe point; "
                                                         "no native input or visual claim.")}});
                const String json = AutomationJson::Write(report);
                std::ofstream output(_root / "report.json", std::ios::binary | std::ios::trunc);
                output.write(json.data(), static_cast<std::streamsize>(json.size()));
                if (!output.good())
                {
                    throw std::runtime_error("Cannot write VFX editor lifecycle report");
                }
            }
            void Check(bool passed, const String &name)
            {
                _checks.emplace_back(Value(Body{{"phase", Value(_phase)}, {"name", Value(name)}, {"passed", Value(passed)}}));
                Write();
                if (!passed)
                {
                    throw std::runtime_error(name);
                }
            }
        };

        AutomationResult Invoke(EditorAutomationService &service, Receipt &receipt, StringView method, Body arguments)
        {
            AutomationRequest request;
            request._method = method;
            request._arguments = std::move(arguments);
            const auto permissions = AutomationPermissionSet::All();
            EditorAutomationContext context;
            context._request = &request._context;
            context._policy = &permissions;
            context._registry = &service.Registry();
            const auto result = service.Registry().Invoke(method, context, request._arguments);
            receipt._operations.emplace_back(Value(Body{{"method", Value(String(method))},
                                                        {"success", Value(result._success)},
                                                        {"error_code", Value(result._error._code)},
                                                        {"data", result._data}}));
            receipt.Write();
            return result;
        }

        String Canonical(const Guid &guid)
        {
            VfxEffectDesc description;
            String error;
            if (!VfxAuthoring::ReadDescription(guid, description, error))
            {
                throw std::runtime_error(error);
            }
            return EncodeVfxEffect(description);
        }

        Value Json(const String &text)
        {
            Value value;
            if (!AutomationJson::Read(text, value))
            {
                throw std::runtime_error("Fixture could not parse canonical VFX JSON");
            }
            return value;
        }

        Body Inspect(EditorAutomationService &service, Receipt &receipt, const Guid &guid)
        {
            const auto result = Invoke(service, receipt, "asset.inspect", {{"asset_guid", Value(guid.ToString())}});
            receipt.Check(result._success && result._data.IsObject(), "asset.inspect reads the registered VFX asset");
            return result._data.AsObject();
        }

        AutomationResult Patch(EditorAutomationService &service, Receipt &receipt, const Guid &guid, const String &emitter_id, const String &name)
        {
            const auto inspected = Inspect(service, receipt, guid);
            const Value operation(Body{{"op", Value("set")}, {"emitter_id", Value(emitter_id)}, {"path", Value("name")}, {"value", Value(name)}});
            return Invoke(service, receipt, "vfx.patch",
                          {{"asset_guid", Value(guid.ToString())},
                           {"expected_revision", inspected.at("revision")},
                           {"expected_snapshot_revision", inspected.at("snapshot_revision")},
                           {"operations", Value(Array{operation})}});
        }

        void CheckEmitterEdit(Receipt &receipt, VfxAssetEditor &editor, const Guid &guid, const VfxEffectDesc &next, const String &name)
        {
            const String before = Canonical(guid);
            const auto undo_count = EditorCommandManager::Get().UndoCount();
            const auto body = Json(EncodeVfxEffect(next));
            receipt.Check(editor.SetDraftValue("emitters", body.AsObject().at("emitters")) && editor.ApplyDraft(), name + " applies through the GUI draft");
            const String after = Canonical(guid);
            receipt.Check(before != after && after == EncodeVfxEffect(next) && EditorCommandManager::Get().UndoCount() == undo_count + 1u,
                          name + " publishes one command and exactly the typed description");
            receipt.Check(EditorCommandManager::Get().Undo()._success && Canonical(guid) == before, name + " Undo restores the complete previous description");
            receipt.Check(EditorCommandManager::Get().Redo()._success && Canonical(guid) == after, name + " Redo restores the complete edited description");
            editor.CancelDraft();
        }
    }// namespace

    bool Run(Editor::EditorApp &app, const fs::path &fresh_output, const fs::path &expected_project)
    {
        std::unique_ptr<Receipt> receipt;
        bool owns_history = false;
        try
        {
            const auto allowed = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts");
            const auto project = fs::weakly_canonical(expected_project);
            const auto output = fs::weakly_canonical(fresh_output);
            if (!expected_project.is_absolute() || !fresh_output.is_absolute() || !Within(project, allowed) || !Within(output, allowed) ||
                project.filename() != L"project" || !Within(output, project.parent_path()) || Within(output, project) || fs::exists(output) ||
                !fs::is_directory(project) || !Application::IsMainThread() || !ProjectManager::Get().HasOpenedProject() ||
                !fs::equivalent(ProjectManager::Get().CurrentProject().RootDirectory(), project))
            {
                return false;
            }
            fs::create_directories(output);
            receipt = std::make_unique<Receipt>();
            receipt->_root = output;
            receipt->Write();
            receipt->Check(EditorCommandManager::Get().UndoCount() == 0u && EditorCommandManager::Get().RedoCount() == 0u,
                           "fresh dedicated Editor process has no user command history");
            owns_history = true;
            auto *service = app.GetAutomationService();
            receipt->Check(service != nullptr && service->IsReady(), "production Automation service is initialized");
            const char *children_only = std::getenv("AILU_VFX_CHILDREN_ONLY");
            if (children_only != nullptr && StringView(children_only) == "1")
            {
                receipt->_phase = "children-public-controls-agent-parity";
                Ref<VfxAssetEditor> child_editor;
                for (const auto &check: Ailu::Tests::VfxChildEditorSmoke::RunGui(*service, output, HoldRequested() ? &child_editor : nullptr))
                    receipt->Check(true, check);
                if (child_editor)
                {
                    const auto queued = VfxEditorLifecycleProbe::Observe(*child_editor).AsObject();
                    receipt->Check(queued.at("control_requests").AsUInt() == 5u && queued.at("trigger_requests").AsUInt() == 1u &&
                                           child_editor->PreviewStatus()._tick == 0u,
                                   "five native callbacks queued frontend requests without initial simulation; last Restart resets HOLD boundary");
                    auto &docks = DockManager::Get();
                    docks.AddDock(child_editor);
                    receipt->Check(docks.OpenInWorkspace(child_editor.get()) && docks.IsWorkspaceWindow(child_editor.get()),
                                   "child fixture promotes the production editor into the native Workspace");
                    RegisterHeldEditor(service->Registry(), child_editor);
                    receipt->_asset_guid = child_editor->GetAssetGuid().ToString();
                    receipt->_asset_uri = "project://Vfx/ChildrenGui.alasset";
                    receipt->_hold = true;
                    receipt->_workspace = true;
                }
                receipt->_phase = "complete";
                receipt->_result = "PASS";
                receipt->Write();
                return true;
            }
            const char *parameters_only = std::getenv("AILU_VFX_PARAMETERS_ONLY");
            if (parameters_only != nullptr && StringView(parameters_only) == "1")
            {
                receipt->_phase = "parameters-public-controls-agent-parity";
                Ref<VfxAssetEditor> parameter_editor;
                for (const auto &check: Ailu::Tests::VfxParameterEditorSmoke::RunGui(*service, output, HoldRequested() ? &parameter_editor : nullptr))
                    receipt->Check(true, check);
                if (parameter_editor)
                {
                    const char *fifo_only = std::getenv("AILU_VFX_PARAMETERS_FIFO_ONLY");
                    if (HoldRequested() && fifo_only != nullptr && StringView(fifo_only) == "1")
                    {
                        const auto before = VfxEditorLifecycleProbe::Observe(*parameter_editor).AsObject();
                        receipt->Check(before.at("parameter_requests").AsUInt() == 1u && before.at("control_requests").AsUInt() == 1u &&
                                               before.at("queued_controls").AsArray().front().AsObject().at("action").AsString() == "parameter",
                                       "FIFO fixture starts with the existing native Size setter2 queued once");
                        const auto guid = parameter_editor->GetAssetGuid();
                        const auto handle = AssetSystem::Get().GetHandle<VfxAsset>(guid);
                        const auto asset = handle.Resolve();
                        receipt->Check(asset != nullptr, "FIFO fixture resolves its published parameter definitions");
                        const auto &parameters = asset->GetDescription()._parameters;
                        const auto size = std::find_if(parameters.begin(), parameters.end(), [](const auto &parameter)
                                { return parameter._name == "Size"; });
                        receipt->Check(size != parameters.end() && size->_type == EVfxParameterType::kFloat &&
                                               size->_default_value._value.x == 1.5f, "FIFO uses the actual stable Size identity and authored default1.5");
                        const auto velocity = std::find_if(parameters.begin(), parameters.end(), [](const auto &parameter)
                                { return parameter._name == "Velocity"; });
                        const auto &emitter = asset->GetDescription()._emitters.front();
                        receipt->Check(velocity != parameters.end() && velocity->_type == EVfxParameterType::kVector &&
                                               velocity->_default_value._value.x == 0.1f && velocity->_default_value._value.y == 0.0f &&
                                               velocity->_default_value._value.z == 0.0f && emitter._initialize._speed._min == 0.0f &&
                                               emitter._initialize._speed._max == 0.0f && velocity->_bindings.size() == 1u &&
                                               velocity->_bindings.front()._target == EVfxParameterTarget::kBirthVelocity,
                                       "FIFO fixture has authored Velocity default(.1,0,0), birth-only binding and zero initialize speed");
                        const auto find = [&](const String &name)
                        {
                            UI::UIElement *found = nullptr;
                            const auto visit = [&](auto &&self, UI::UIElement *node) -> void
                            {
                                if (!node || found)
                                    return;
                                if (node->Name() == name)
                                    found = node;
                                for (const auto &child: node->GetChildren())
                                    self(self, child.get());
                            };
                            visit(visit, parameter_editor->ContentWidget()->Root());
                            receipt->Check(found != nullptr, "FIFO native control exists in the current production widget tree");
                            return found;
                        };
                        const u64 revision = AssetSystem::Get().Authoring().EditState(guid)._revision;
                        const u64 snapshot_revision = handle.GetRevision();
                        const u64 tick = parameter_editor->PreviewStatus()._tick;
                        auto *velocity_input = dynamic_cast<UI::InputBlock *>(find("Vfx.Parameter." + velocity->_id.ToString() + ".0"));
                        receipt->Check(velocity_input != nullptr, "FIFO birth velocity override uses the current native X InputBlock");
                        velocity_input->SetContent("1", true);
                        auto *step = find("Vfx.Step");
                        receipt->Check(dynamic_cast<UI::Button *>(step) != nullptr, "FIFO Step is a real native button");
                        UI::UIEvent click{};
                        click._type = UI::UIEvent::EType::kMouseClick;
                        click._key_code = static_cast<u32>(EKey::kLBUTTON);
                        click._target = step;
                        click._current_target = step;
                        step->OnEvent(click);
                        receipt->Check(click._is_handled, "FIFO native Step handles its synthetic click callback");
                        auto *input = dynamic_cast<UI::InputBlock *>(find("Vfx.Parameter." + size->_id.ToString() + ".0"));
                        receipt->Check(input != nullptr, "FIFO Size override is the native InputBlock for the published stable parameter ID");
                        input->SetContent("3", true);
                        velocity_input->SetContent("2", true);
                        const auto queued = VfxEditorLifecycleProbe::Observe(*parameter_editor).AsObject();
                        const auto &controls = queued.at("queued_controls").AsArray();
                        receipt->Check(queued.at("parameter_requests").AsUInt() == 4u && controls.size() == 5u &&
                                               controls[0].AsObject().at("action").AsString() == "parameter" &&
                                               controls[1].AsObject().at("action").AsString() == "parameter" &&
                                               controls[2].AsObject().at("action").AsString() == "step" &&
                                               controls[3].AsObject().at("action").AsString() == "parameter" &&
                                               controls[4].AsObject().at("action").AsString() == "parameter" &&
                                               parameter_editor->PreviewStatus()._tick == tick,
                                       "native Size2, Velocity1, Step, Size3, Velocity2 preserve five queued FIFO actions without simulation");
                        receipt->Check(controls[0].AsObject().at("parameter_id").AsString() == size->_id.ToString() &&
                                               controls[1].AsObject().at("parameter_id").AsString() == velocity->_id.ToString() &&
                                               controls[3].AsObject().at("parameter_id").AsString() == size->_id.ToString() &&
                                               controls[4].AsObject().at("parameter_id").AsString() == velocity->_id.ToString() &&
                                               controls[0].AsObject().at("parameter_value").AsFloat() == 2.0 &&
                                               controls[3].AsObject().at("parameter_value").AsFloat() == 3.0,
                                       "FIFO payloads contain two actual setter values for each published Size and Velocity identity");
                        const auto &velocity_before = controls[1].AsObject().at("parameter_value");
                        const auto &velocity_after = controls[4].AsObject().at("parameter_value");
                        receipt->Check(velocity_before.IsArray() && velocity_before.AsArray().size() == 3u &&
                                               velocity_after.IsArray() && velocity_after.AsArray().size() == 3u &&
                                               velocity_before.AsArray()[0].AsFloat() == 1.0 && velocity_after.AsArray()[0].AsFloat() == 2.0 &&
                                               velocity_before.AsArray()[1].AsFloat() == 0.0 && velocity_before.AsArray()[2].AsFloat() == 0.0 &&
                                               velocity_after.AsArray()[1].AsFloat() == 0.0 && velocity_after.AsArray()[2].AsFloat() == 0.0,
                                       "birth-sensitive FIFO payloads retain velocity(1,0,0) before Step and velocity(2,0,0) after Step");
                        receipt->Check(AssetSystem::Get().Authoring().EditState(guid)._revision == revision &&
                                               handle.GetRevision() == snapshot_revision && !parameter_editor->HasDraft(),
                                       "FIFO callbacks do not publish or dirty the shared asset");
                        std::ofstream fifo_report(output / "parameters-fifo-queued.json", std::ios::binary);
                        fifo_report << AutomationJson::Write(Value(Body{{"size_parameter_id", Value(size->_id.ToString())},
                                {"velocity_parameter_id", Value(velocity->_id.ToString())},
                                {"queued", Value(queued)}, {"expected_tick_after_frontend", Value(1u)},
                                {"expected_active_after_frontend", Value(2.0)}, {"expected_pending_after_frontend", Value(3.0)},
                                {"expected_velocity_active_after_frontend", Value(Array{Value(1.0), Value(0.0), Value(0.0)})},
                                {"expected_velocity_pending_after_frontend", Value(Array{Value(2.0), Value(0.0), Value(0.0)})},
                                {"expected_initial_particle_velocity", Value(Array{Value(1.0), Value(0.0), Value(0.0)})},
                                {"expected_initialize_speed", Value(Array{Value(0.0), Value(0.0)})},
                                {"authored_velocity_default", Value(Array{Value(velocity->_default_value._value.x),
                                        Value(velocity->_default_value._value.y), Value(velocity->_default_value._value.z)})},
                                {"runtime_validation", Value("deferred_to_external_frontend_driver")}, {"synthetic_callbacks", Value(true)},
                                {"physical_input", Value(false)}}));
                        receipt->Check(fifo_report.good(), "FIFO report records queued work and deferred runtime expectations only");
                    }
                    auto &docks = DockManager::Get();
                    docks.AddDock(parameter_editor);
                    receipt->Check(docks.OpenInWorkspace(parameter_editor.get()) && docks.IsWorkspaceWindow(parameter_editor.get()),
                                   "parameter fixture promotes production editor into the native Workspace");
                    RegisterHeldEditor(service->Registry(), parameter_editor);
                    receipt->_asset_guid = parameter_editor->GetAssetGuid().ToString();
                    receipt->_asset_uri = "project://Vfx/ParametersGui.alasset";
                    receipt->_hold = true;
                    receipt->_workspace = true;
                }
                receipt->_phase = "complete";
                receipt->_result = "PASS";
                receipt->Write();
                return true;
            }
            const char *trail_only = std::getenv("AILU_VFX_TRAIL_ONLY");
            if (trail_only != nullptr && StringView(trail_only) == "1")
            {
                receipt->_phase = "trail-public-controls-agent-parity";
                Ref<VfxAssetEditor> trail_editor;
                for (const auto &check: Ailu::Tests::VfxTrailEditorSmoke::RunGui(*service, output, HoldRequested() ? &trail_editor : nullptr))
                    receipt->Check(true, check);
                if (trail_editor)
                {
                    auto &docks = DockManager::Get();
                    docks.AddDock(trail_editor);
                    receipt->Check(docks.OpenInWorkspace(trail_editor.get()) && docks.IsWorkspaceWindow(trail_editor.get()),
                                   "Trail hold fixture promotes the production editor into the native Workspace");
                    RegisterHeldEditor(service->Registry(), trail_editor);
                    receipt->_asset_guid = trail_editor->GetAssetGuid().ToString();
                    receipt->_asset_uri = "project://Vfx/TrailGui.alasset";
                    receipt->_hold = true;
                    receipt->_workspace = true;
                }
                receipt->_phase = "complete";
                receipt->_result = "PASS";
                receipt->Write();
                return true;
            }
            const char *mesh_only = std::getenv("AILU_VFX_MESH_ONLY");
            if (mesh_only != nullptr && StringView(mesh_only) == "1")
            {
                receipt->_phase = "mesh-public-controls-agent-parity";
                Ref<VfxAssetEditor> mesh_editor;
                for (const auto &check: Ailu::Tests::VfxMeshEditorSmoke::RunGui(*service, output, HoldRequested() ? &mesh_editor : nullptr))
                    receipt->Check(true, check);
                if (mesh_editor)
                {
                    auto &docks = DockManager::Get();
                    docks.AddDock(mesh_editor);
                    receipt->Check(docks.OpenInWorkspace(mesh_editor.get()) && docks.IsWorkspaceWindow(mesh_editor.get()),
                                   "Mesh hold fixture promotes the production editor into the native Workspace");
                    RegisterHeldEditor(service->Registry(), mesh_editor);
                    receipt->_asset_guid = mesh_editor->GetAssetGuid().ToString();
                    receipt->_asset_uri = "project://Vfx/MeshGui.alasset";
                    receipt->_hold = true;
                    receipt->_workspace = true;
                }
                receipt->_phase = "complete";
                receipt->_result = "PASS";
                receipt->Write();
                return true;
            }
            receipt->_phase = "inspector-public-ui";
            for (const String &check: Ailu::Tests::VfxComponentEditorSmoke::Run())
            {
                receipt->Check(true, check);
            }
            // Inspector regression intentionally authors/removes a private leaf; preview isolation starts after its cleanup.
            auto *active_scene = SceneManagement::SceneMgr::Get().ActiveScene();
            const auto scene_revision = active_scene != nullptr ? active_scene->EditRevision() : 0u;
            receipt->_phase = "timeline-public-ui";
            for (const String &check: Ailu::Tests::VfxEditorTimelineSmoke::Run())
            {
                receipt->Check(true, check);
            }
            receipt->_phase = "templates";
            const auto described = Invoke(*service, *receipt, "vfx.describe", {});
            const auto names = VfxAuthoring::TemplateNames();
            receipt->Check(described._success && described._data.AsObject().contains("templates") && names.size() == 6u &&
                                   described._data.AsObject().at("templates").AsArray().size() == names.size(),
                           "vfx.describe exposes the same six shared templates as the GUI");
            for (const auto &name: names)
            {
                VfxEffectDesc first, second;
                receipt->Check(VfxAuthoring::CreateTemplate(name, first) && VfxAuthoring::CreateTemplate(name, second) && ValidateVfxEffect(first) &&
                                       ValidateVfxEffect(second),
                               "template validates through the canonical codec: " + name);
                std::unordered_set<Guid, GuidHasher> identities;
                for (const auto *description: {&first, &second})
                {
                    for (const auto &emitter: description->_emitters)
                    {
                        receipt->Check(identities.insert(emitter._id).second, "template emitter identity is fresh: " + name);
                        for (const auto &renderer: emitter._renderers)
                        {
                            receipt->Check(identities.insert(renderer._id).second, "template renderer identity is fresh: " + name);
                        }
                    }
                }
            }
            receipt->_phase = "create-open";
            VfxEffectDesc initial;
            receipt->Check(VfxAuthoring::CreateTemplate("explosion", initial), "shared explosion template is available");
            const String uri = "project://VfxEditorLifecycle/" + Guid::Generate().ToString() + ".alasset";
            auto &resources = AssetSystem::Get();
            receipt->Check(!resources.Database().Find(uri) && !fs::exists(AssetSystem::GetResSysPath(uri)), "fixture asset URI is fresh");
            const auto created =
                    Invoke(*service, *receipt, "asset.create", {{"kind", Value("vfx")}, {"asset_path", Value(uri)}, {"vfx", Json(EncodeVfxEffect(initial))}});
            const auto record = resources.Database().Find(uri);
            receipt->Check(created._success && record.has_value(), "public asset.create saves a real isolated project VFX asset");
            const auto &creators = AssetTypeRegistry::Get().Creators();
            const auto creator =
                    std::find_if(creators.begin(), creators.end(), [](const AssetCreatorDesc &entry) { return entry._menu_name == "New VFX Asset"; });
            receipt->Check(creator != creators.end() && bool(creator->_create), "AssetBrowser Create menu registers the real VFX creator");
            const String gui_name = "GuiBlank-" + Guid::Generate().ToString();
            const String gui_uri = "project://" + gui_name + ".alasset";
            receipt->Check(creator->_create(project / "Assets", gui_name), "native Create menu callback saves a fresh blank VFX asset");
            const auto gui_record = resources.Database().Find(gui_uri);
            receipt->Check(gui_record && gui_record->_type == VfxAsset::StaticType(), "GUI-created blank has the registered VFX asset type");
            const String gui_before = Canonical(gui_record->_guid);
            receipt->Check(!creator->_create(project / "Assets", gui_name) && Canonical(gui_record->_guid) == gui_before,
                           "native Create refuses an existing file without overwriting it");
            receipt->Check(!creator->_create(project / "Assets", "../InvalidVfx") && !creator->_create(resources.EngineResRootPath(), "DisallowedVfx"),
                           "native Create rejects invalid names and non-project destinations");
            auto gui_editor = std::dynamic_pointer_cast<VfxAssetEditor>(AssetEditorRegistry::Get().CreateEditor(gui_record->_guid));
            receipt->Check(gui_editor != nullptr && !gui_editor->HasDraft(), "GUI-created VFX opens through the same registered native editor");
            gui_editor->Update(0.0f);
            gui_editor->Close();
            gui_editor.reset();
            const Guid guid = record->_guid;
            receipt->_asset_guid = guid.ToString();
            receipt->_asset_uri = uri;
            auto registered = AssetEditorRegistry::Get().CreateEditor(guid);
            auto editor = std::dynamic_pointer_cast<VfxAssetEditor>(registered);
            receipt->Check(editor != nullptr && editor->GetAssetGuid() == guid && !editor->HasDraft(), "registered native VFX editor opens the created asset");
            editor->Update(0.0f);
            receipt->Check(Canonical(guid) == EncodeVfxEffect(initial), "opening and selecting an asset does not edit its description");
            const String before = Canonical(guid);
            const auto before_snapshot = resources.GetHandle<VfxAsset>(guid).GetRevision();
            const auto before_edit = resources.Authoring().EditState(guid)._revision;
            receipt->_phase = "draft-undo-redo";
            const Value curve(Array{Value(Body{{"t", Value(0.0f)}, {"value", Value(0.25f)}}), Value(Body{{"t", Value(1.0f)}, {"value", Value(1.5f)}})});
            receipt->Check(editor->SetDraftValue("emitters/0/name", Value("GuiExplosion")) &&
                                   editor->SetDraftValue("emitters/0/update/size_over_lifetime", curve) &&
                                   editor->SetDraftValue("emitters/0/initialize/color", Value(Array{Value(4.0f), Value(1.0f), Value(0.25f), Value(0.75f)})) &&
                                   editor->SetDraftValue("seed", Value(std::numeric_limits<u64>::max())) && editor->HasDraft(),
                           "GUI stages name, curve, linear HDR RGBA and full-width seed in one draft");
            receipt->Check(Canonical(guid) == before && resources.GetHandle<VfxAsset>(guid).GetRevision() == before_snapshot &&
                                   resources.Authoring().EditState(guid)._revision == before_edit && EditorCommandManager::Get().UndoCount() == 0u,
                           "draft typing and curve movement do not publish revisions or history");
            receipt->Check(editor->ApplyDraft() && !editor->HasDraft() && EditorCommandManager::Get().UndoCount() == 1u,
                           "Apply publishes the complete draft as exactly one shared authoring command");
            const String after = Canonical(guid);
            receipt->Check(after != before && Inspect(*service, *receipt, guid).at("vfx") == Json(after),
                           "Agent asset.inspect observes exactly the GUI-authored canonical content");
            receipt->Check(EditorCommandManager::Get().Undo()._success && Canonical(guid) == before,
                           "one Undo restores all fields before the multi-field GUI edit");
            receipt->Check(EditorCommandManager::Get().Redo()._success && Canonical(guid) == after,
                           "one Redo restores all fields after the multi-field GUI edit");
            editor->CancelDraft();
            receipt->_phase = "emitter-renderer-edits";
            VfxEffectDesc next;
            String error;
            receipt->Check(VfxAuthoring::ReadDescription(guid, next, error), "read current emitter description");
            auto copied = next._emitters.front();
            copied._id = Guid::Generate();
            copied._name = "GuiDuplicate";
            for (auto &renderer: copied._renderers)
            {
                renderer._id = Guid::Generate();
            }
            next._emitters.push_back(copied);
            CheckEmitterEdit(*receipt, *editor, guid, next, "emitter duplicate with fresh identities");
            std::swap(next._emitters.front(), next._emitters.back());
            CheckEmitterEdit(*receipt, *editor, guid, next, "emitter reorder preserving identities");
            next._emitters.front()._enabled = !next._emitters.front()._enabled;
            CheckEmitterEdit(*receipt, *editor, guid, next, "emitter enabled toggle");
            next._emitters.front()._renderers.push_back(VfxRendererDesc{});
            CheckEmitterEdit(*receipt, *editor, guid, next, "renderer add");
            next._emitters.front()._renderers.back()._blend = EVfxBlendMode::kAdditive;
            CheckEmitterEdit(*receipt, *editor, guid, next, "renderer blend edit");
            next._emitters.front()._renderers.pop_back();
            CheckEmitterEdit(*receipt, *editor, guid, next, "renderer remove");
            next._emitters.pop_back();
            CheckEmitterEdit(*receipt, *editor, guid, next, "emitter remove");
            receipt->_phase = "agent-conflict";
            const String emitter_id = next._emitters.front()._id.ToString();
            receipt->Check(Patch(*service, *receipt, guid, emitter_id, "AgentCleanEdit")._success, "public Agent patch succeeds while the GUI has no draft");
            editor->Update(0.0f);
            receipt->Check(editor->GetDraft() == Json(Canonical(guid)) && !editor->HasDraft(), "clean GUI refresh follows the Agent publication");
            receipt->Check(editor->SetDraftValue("emitters/0/name", Value("GuiStaleEdit")), "GUI begins a draft against the current version");
            receipt->Check(Patch(*service, *receipt, guid, emitter_id, "AgentConcurrentEdit")._success, "Agent publishes after the GUI draft was prepared");
            const String concurrent = Canonical(guid);
            const auto concurrent_edit = resources.Authoring().EditState(guid)._revision;
            const auto concurrent_snapshot = resources.GetHandle<VfxAsset>(guid).GetRevision();
            const auto concurrent_history = EditorCommandManager::Get().UndoCount();
            editor->Update(0.0f);
            receipt->Check(!editor->ApplyDraft() && Canonical(guid) == concurrent && resources.Authoring().EditState(guid)._revision == concurrent_edit &&
                                   resources.GetHandle<VfxAsset>(guid).GetRevision() == concurrent_snapshot &&
                                   EditorCommandManager::Get().UndoCount() == concurrent_history,
                           "stale GUI Apply rejects without overwriting Agent content, tokens or command history");
            editor->CancelDraft();
            receipt->Check(!editor->HasDraft() && editor->GetDraft() == Json(concurrent), "Cancel recovers the GUI to the current Agent content");
            receipt->_phase = "invalid-draft";
            receipt->Check(editor->SetDraftValue("emitters/0/capacity", Value(-1)) && !editor->ApplyDraft() && Canonical(guid) == concurrent,
                           "invalid capacity is rejected without publishing");
            editor->CancelDraft();
            receipt->Check(editor->SetDraftValue("emitters/0/renderers/0/material_guid", Value(Guid::Generate().ToString())) && !editor->ApplyDraft() &&
                                   Canonical(guid) == concurrent,
                           "unregistered material reference is rejected through shared resource validation");
            editor->CancelDraft();
            receipt->Check(resources.Authoring().EditState(guid)._revision == concurrent_edit &&
                                   resources.GetHandle<VfxAsset>(guid).GetRevision() == concurrent_snapshot &&
                                   EditorCommandManager::Get().UndoCount() == concurrent_history,
                           "all invalid edits preserve edit/snapshot revisions and Undo count");
            receipt->_phase = "discard-applied-edit";
            const auto discard_snapshot = resources.GetHandle<VfxAsset>(guid).GetRevision();
            receipt->Check(Canonical(guid) != before && editor->IsDirty(), "applied but unsaved content differs from the original disk asset");
            receipt->Check(editor->DiscardChanges() && Canonical(guid) == before && !editor->IsDirty() && !editor->HasDraft() &&
                                   resources.GetHandle<VfxAsset>(guid).GetRevision() > discard_snapshot,
                           "Discard restores the validated saved document, clears dirty state and publishes a fresh snapshot");
            receipt->_phase = "curve-hdr-public-controls";
            for (const String &check: Ailu::Tests::VfxAssetEditorControlsSmoke::Run(*editor, guid))
            {
                receipt->Check(true, check);
            }
            receipt->_phase = "save-close-reload";
            receipt->Check(editor->SetDraftValue("emitters/0/name", Value("SavedAfterDiscard")) && editor->Save() && !editor->IsDirty(),
                           "new GUI draft Save after Discard applies and persists the current shared snapshot");
            const String saved = Canonical(guid);
            editor->Close();
            receipt->Check(!editor->HasAsset(), "Close releases the production editor session");
            editor.reset();
            registered.reset();
            EditorCommandManager::Get().Clear();
            receipt->Check(resources.ReloadAsset(guid) && Canonical(guid) == saved, "real disk reload after close preserves the complete saved asset");
            auto reopened = std::dynamic_pointer_cast<VfxAssetEditor>(AssetEditorRegistry::Get().CreateEditor(guid));
            receipt->Check(reopened != nullptr && reopened->GetDraft() == Json(saved) && !reopened->HasDraft() && !reopened->IsDirty(),
                           "registered editor reopens the same saved canonical content without a draft or dirty state");
            reopened->Update(0.0f);
            const auto status = reopened->PreviewStatus();
            receipt->Check(status._asset_guid.IsEmpty(), "business-only Update keeps preview allocation queued for the real frontend upload phase");
            if (HoldRequested())
            {
                // Existing Dock paths own/update/render the actual editor in the main native host. No product API or synthetic overlay.
                auto &docks = DockManager::Get();
                docks.AddDock(reopened);
                receipt->Check(docks.OpenInWorkspace(reopened.get()) && docks.IsWorkspaceWindow(reopened.get()),
                               "hold fixture promotes the real VFX editor into the main Workspace tab");
                RegisterHeldEditor(service->Registry(), reopened);
                receipt->_hold = true;
                receipt->_workspace = true;
            }
            else
            {
                reopened->Close();
            }
            reopened.reset();
            // M2 GPU asset authoring uses the same real native editor command stack.
            // Keep this after the original CPU history-count assertions and only in the
            // disposable M2 project explicitly selected by the harness.
            const auto m2_project=fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan/m2/editor-lifecycle-followup/project");
            if (!HoldRequested() && project==m2_project)
            {
                receipt->_phase="m2-gpu-asset-undo-redo";
                VfxEffectDesc gpu;
                receipt->Check(VfxAuthoring::CreateTemplate("gpu_fountain",gpu) &&
                               gpu._emitters.front()._backend==EVfxBackend::kGpu,"M2 GPU template remains a GPU asset");
                const String gpu_uri="project://VfxEditorLifecycle/M2GpuUndo-"+Guid::Generate().ToString()+".alasset";
                const auto gpu_path=fs::weakly_canonical(fs::path(AssetSystem::GetResSysPath(gpu_uri)));
                const auto relative=gpu_path.lexically_relative(m2_project/"Assets");
                receipt->Check(!relative.empty()&&!relative.is_absolute()&&*relative.begin()!=L"..","GPU Undo fixture asset confined to the isolated F: project");
                auto created_gpu=Invoke(*service,*receipt,"asset.create",
                       {{"kind",Value("vfx")},{"asset_path",Value(gpu_uri)},{"vfx",Json(EncodeVfxEffect(gpu))}});
                auto gpu_record=resources.Database().Find(gpu_uri);
                receipt->Check(created_gpu._success && gpu_record.has_value(),"GPU asset.create publishes canonical snapshot");
                auto gpu_editor=std::dynamic_pointer_cast<VfxAssetEditor>(AssetEditorRegistry::Get().CreateEditor(gpu_record->_guid));
                receipt->Check(gpu_editor!=nullptr,"GPU asset opens in production VFX editor");
                const auto old_gpu=resources.GetHandle<VfxAsset>(gpu_record->_guid).Resolve();
                receipt->Check(old_gpu!=nullptr,"GPU asset immutable snapshot available");
                const String before_gpu=EncodeVfxEffect(old_gpu->GetDescription());
                gpu._emitters.front()._capacity+=16u;
                gpu._emitters.front()._space=EVfxSimulationSpace::kLocal;
                gpu._emitters.front()._renderers.front()._type=EVfxRendererType::kStretchedBillboard;
                gpu._emitters.front()._update._size_over_lifetime._keys={{0.0f,0.5f},{0.4f,1.3f},{1.0f,0.8f}};
                CheckEmitterEdit(*receipt,*gpu_editor,gpu_record->_guid,gpu,"GPU capacity/local/stretch/curve edit");
                receipt->Check(EncodeVfxEffect(old_gpu->GetDescription())==before_gpu,"GPU Undo/Redo preserves the prior immutable snapshot");
                gpu_editor->Close();
                EditorCommandManager::Get().Clear();
            }
            receipt->Check(SceneManagement::SceneMgr::Get().ActiveScene() == active_scene &&
                                   (active_scene == nullptr || active_scene->EditRevision() == scene_revision),
                           "independent GUI previews never replace or author the active Scene");
            receipt->_phase = "complete";
            receipt->_result = "PASS";
            receipt->Write();
            return true;
        }
        catch (const std::exception &error)
        {
            if (receipt)
            {
                receipt->_result = "FAIL";
                receipt->_error = error.what();
                try
                {
                    receipt->Write();
                }
                catch (...)
                {
                }
            }
            if (owns_history)
            {
                EditorCommandManager::Get().Clear();
            }
            return false;
        }
    }
}// namespace Ailu::Tests::VfxEditorLifecycleSmoke
#endif
