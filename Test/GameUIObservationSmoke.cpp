#include "Assets/WidgetAsset.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Render/Camera.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Assets/ScriptAsset.h"
#include "Automation/AutomationService.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationUIService.h"
#include "Common/Undo.h"
#include "Objects/Type.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/KeyCode.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Script/ScriptSystem.h"
#if AILU_ENABLE_LUA_SCRIPTING
#include <sol/sol.hpp>
#endif
#include "Gameplay/GameplayRunSession.h"
#include "Input/InputSystem.h"
#include "Input/Devices/GamepadDevice.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/Features/RenderFeature.h"
#include "Scene/Scene.h"
#include "Scene/EntitySerializer.h"
#include "Scene/Components/ScriptComponents.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/UIFramework.h"
#include "UI/WidgetObservation.h"
#include "UI/WidgetEditing.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::Editor;
using namespace Ailu::SceneManagement;
namespace fs = std::filesystem;
namespace Ailu::Editor { CommandManager *g_pCommandMgr = nullptr; }

namespace
{
    u32 s_checks = 0u;
    void Check(bool passed, const String &name)
    {
        std::ofstream("checks.txt", std::ios::app) << (passed ? "PASS " : "FAIL ") << name << std::endl;
        if (!passed)
        {
            throw std::runtime_error(name);
        }
        ++s_checks;
    }
    class ObservationPipeline final : public Render::RenderPipeline {};
    class ObservationApplication final : public Application
    {
    public:
        void Frame()
        {
            BeginFrame();
            PrepareRender();
            UpdateResources(1.0f / 60.0f);
            RenderFrame();
            RenderEditor();
            PresentFrame();
            EndFrame();
            WaitForPendingRenderFrame();
        }
    };
    AutomationResult Invoke(EditorAutomationService &automation, const String &name, AutomationObject arguments, bool writable = false)
    {
        const auto policy = writable ? AutomationPermissionSet::All() : AutomationPermissionSet::ReadOnly();
        EditorAutomationContext context;
        context._policy = &policy;
        context._registry = &automation.Registry();
        return automation.Registry().Invoke(name, context, arguments);
    }
    bool HasDiagnostic(const Vector<UI::UIObservationDiagnostic> &diagnostics, const String &code)
    {
        return std::any_of(diagnostics.begin(), diagnostics.end(), [&](const auto &value) { return value._code == code; });
    }
    Ref<WidgetAsset> MakeHud()
    {
        auto asset = MakeRef<WidgetAsset>("ObservationHUD");
        asset->SetDesignSize({320.0f, 180.0f});
        auto *root = dynamic_cast<UI::Canvas *>(asset->Root());
        auto *label = root->AddChild<UI::Text>("Ready");
        label->Name("StatusLabel");
        label->GetSlotAs<UI::CanvasSlot>().Position({12.0f, 12.0f}).Size({140.0f, 24.0f});
        for (u32 index = 0u; index < 2u; ++index)
        {
            auto *button = root->AddChild<UI::Button>(index == 0u ? "Action" : "Second");
            button->Name(index == 0u ? "ActionButton" : "SecondButton");
            button->GetSlotAs<UI::CanvasSlot>().Position({24.0f + index * 144.0f, 64.0f}).Size({112.0f, 36.0f});
        }
        auto *progress = root->AddChild<UI::ProgressBar>();
        progress->Name("Progress");
        progress->SetValue(0.5f);
        progress->GetSlotAs<UI::CanvasSlot>().Position({12.0f, 120.0f}).Size({140.0f, 12.0f});
        return asset;
    }
    void LayoutPreview(UI::Widget &widget)
    {
        for (u32 index = 0u; index < 4u; ++index)
        {
            widget.PreUpdate(0.0f);
            widget.Update(0.0f);
            if (widget.CompletedLayout()._ready)
            {
                return;
            }
        }
    }
    void CheckProfileMatrix(EditorAutomationService &automation, const AssetRecord &asset)
    {
        const Vector<Vector2f> resolutions{{1920.0f, 1080.0f}, {3440.0f, 1440.0f}, {800.0f, 600.0f}, {1080.0f, 1920.0f}};
        for (const auto pixels : resolutions)
        {
            for (const char *mode : {"constant_pixel_size", "scale_with_screen_size", "letterbox", "expand"})
            {
                UI::WidgetLayoutObservation baseline;
                for (const f64 dpi : {1.0, 1.5, 2.0})
                {
                    AutomationObject profile{{"width", AutomationValue(static_cast<u32>(pixels.x))},
                        {"height", AutomationValue(static_cast<u32>(pixels.y))}, {"scale_mode", AutomationValue(mode)},
                        {"dpi", AutomationValue(dpi)}, {"match", AutomationValue(0.5)}};
                    Ref<UI::Widget> preview;
                    Check(AutomationUIService::PreparePreview(*AssetSystem::Get().GetHandle<WidgetAsset>(asset._guid).ResolveMutableSnapshot(), profile, preview, true)._success,
                          "resolution/scaler/DPI profile creates an isolated native layout");
                    const auto layout = UI::InspectWidgetLayout(*preview, pixels, 128u);
                    const String scale_mode(mode);
                    const f32 fit = std::min(pixels.x / 320.0f, pixels.y / 180.0f);
                    const f32 expected_scale = scale_mode == "constant_pixel_size" ? 1.0f :
                        scale_mode == "scale_with_screen_size" ? std::sqrt((pixels.x / 320.0f) * (pixels.y / 180.0f)) : fit;
                    const Vector2f expected_size = scale_mode == "letterbox" ? Vector2f{320.0f, 180.0f} : pixels / expected_scale;
                    const Vector2f expected_offset = scale_mode == "letterbox" ? (pixels - Vector2f{320.0f, 180.0f} * fit) * 0.5f :
                        Vector2f::kZero;
                    const auto is_close = [](f32 first, f32 second) { return std::abs(first - second) < 0.02f; };
                    Check(layout._available && layout._layout._ready && !layout._truncated &&
                        is_close(layout._scale.x, expected_scale) && is_close(layout._scale.y, expected_scale) &&
                        is_close(layout._layout_size.x, expected_size.x) && is_close(layout._layout_size.y, expected_size.y) &&
                        is_close(layout._offset.x, expected_offset.x) && is_close(layout._offset.y, expected_offset.y),
                        "native arranged layout matches independent pixel/design scaling and centering oracle");
                    if (dpi == 1.0)
                    {
                        baseline = layout;
                    }
                    else
                    {
                        Check(layout._elements.size() == baseline._elements.size() &&
                            std::equal(layout._elements.begin(), layout._elements.end(), baseline._elements.begin(), [&](const auto &first, const auto &second)
                            {
                                return first._guid == second._guid && is_close(first._pixel_rect.x, second._pixel_rect.x) &&
                                    is_close(first._pixel_rect.y, second._pixel_rect.y) && is_close(first._pixel_rect.z, second._pixel_rect.z) &&
                                    is_close(first._pixel_rect.w, second._pixel_rect.w);
                            }), "host DPI does not double-scale Game UI viewport geometry");
                    }
                    if (scale_mode == "letterbox")
                    {
                        const auto validated = Invoke(automation, "ui.validate_layout", {{"asset_guid", AutomationValue(asset._guid.ToString())},
                            {"profiles", AutomationValue(AutomationArray{AutomationValue(profile)})}});
                        Check(validated._success && validated._data.AsObject().at("valid").AsBool(),
                              "declared letterbox desktop and portrait constraint profiles remain valid");
                    }
                }
            }
        }
    }
    void CheckPreview(EditorAutomationService &automation, const AssetRecord &asset)
    {
        const String before = SerializeWidgetAuthoringBody(*AssetSystem::Get().GetHandle<WidgetAsset>(asset._guid).ResolveMutableSnapshot());
        CheckProfileMatrix(automation, asset);
        const u64 revision = AssetSystem::Get().Authoring().EditState(asset._guid)._revision, history = EditorCommandManager::Get().UndoCount();
        const auto body = AutomationValue(AutomationObject{{"width", AutomationValue(800u)}, {"height", AutomationValue(600u)},
            {"scale_mode", AutomationValue("letterbox")}});
        auto validated = Invoke(automation, "ui.validate_layout", {{"asset_guid", AutomationValue(asset._guid.ToString())},
            {"profiles", AutomationValue(AutomationArray{body})}});
        Check(validated._success && validated._data.AsObject().at("valid").AsBool(), "actual isolated CPU preview layout validates");
        Check(before == SerializeWidgetAuthoringBody(*AssetSystem::Get().GetHandle<WidgetAsset>(asset._guid).ResolveMutableSnapshot()) && AssetSystem::Get().Authoring().EditState(asset._guid)._revision == revision &&
            EditorCommandManager::Get().UndoCount() == history, "preview preserves source tree/revision/history");
        for (const AutomationObject invalid : {
            AutomationObject{{"width", AutomationValue(0u)}, {"height", AutomationValue(600u)}},
            AutomationObject{{"width", AutomationValue(4097u)}, {"height", AutomationValue(600u)}},
            AutomationObject{{"width", AutomationValue(4096u)}, {"height", AutomationValue(4096u)}},
            AutomationObject{{"width", AutomationValue(800u)}, {"height", AutomationValue(600u)}, {"dpi", AutomationValue(0.0)}},
            AutomationObject{{"width", AutomationValue(800u)}, {"height", AutomationValue(600u)}, {"match", AutomationValue(1.1)}},
            AutomationObject{{"width", AutomationValue(800u)}, {"height", AutomationValue(600u)}, {"scale_mode", AutomationValue("unknown")}},
            AutomationObject{{"width", AutomationValue(800u)}, {"height", AutomationValue(600u)}, {"extra", AutomationValue(true)}}})
        {
            Ref<UI::Widget> rejected;
            Check(!AutomationUIService::PreparePreview(*AssetSystem::Get().GetHandle<WidgetAsset>(asset._guid).ResolveMutableSnapshot(), invalid, rejected, true)._success && rejected == nullptr,
                  "invalid/capacity profile fails without publishing a partial clone");
        }
        AutomationArray excessive_profiles(17u, body);
        Check(!Invoke(automation, "ui.validate_layout", {{"asset_guid", AutomationValue(asset._guid.ToString())},
            {"profiles", AutomationValue(excessive_profiles)}})._success, "layout profile count rejects above its bounded capacity");
        Ref<UI::Widget> preview;
        Check(AutomationUIService::PreparePreview(*AssetSystem::Get().GetHandle<WidgetAsset>(asset._guid).ResolveMutableSnapshot(), body.AsObject(), preview, true)._success,
              "native preview owns a separate real Widget clone");
        auto first = UI::InspectWidgetLayout(*preview, {800.0f, 600.0f}, 128u);
        Check(first._layout._ready && first._available && !first._has_window_mapping && !first._input_enabled,
              "preview layout is ready but never claims an OS input window or live interaction");
        const u64 stable_revision = first._layout._revision;
        preview->Update(0.0f);
        Check(preview->CompletedLayout()._revision == stable_revision, "unchanged Update does not invent a new layout revision");
        const auto limited = UI::InspectWidgetLayout(*preview, {800.0f, 600.0f}, 1u);
        Check(limited._truncated && limited._elements.size() == 1u, "inspection copies are explicitly bounded and truncated");
        preview->Root()->Rotate(17.0f);
        Check(!preview->CompletedLayout()._ready, "transform invalidation revokes completed geometry before the next layout");
        const auto stale = UI::InspectWidgetLayout(*preview, {800.0f, 600.0f}, 128u);
        Check(!stale._layout._ready && !stale._elements.empty() && !stale._elements[0]._geometry_available,
              "not-ready inspection still copies semantics without publishing old geometry");
        LayoutPreview(*preview);
        const auto rotated = UI::InspectWidgetLayout(*preview, {800.0f, 600.0f}, 128u);
        Check(rotated._layout._ready && rotated._layout._revision > stable_revision &&
            std::abs(rotated._elements[0]._logical_quad[1].y - rotated._elements[0]._logical_quad[0].y) > 1.0f,
            "actual matrix transforms all four rotated corners");
        auto bad = MakeRef<WidgetAsset>("Defects");
        bad->SetDesignSize({320.0f, 180.0f});
        auto *root = dynamic_cast<UI::Canvas *>(bad->Root());
        auto *target = root->AddChild<UI::Button>("Covered");
        target->Name("DuplicateName");
        target->GetSlotAs<UI::CanvasSlot>().Position({20.0f, 40.0f}).Size({100.0f, 32.0f});
        auto *cover = root->AddChild<UI::Button>("Cover");
        cover->Name("DuplicateName");
        cover->GetSlotAs<UI::CanvasSlot>().Position({20.0f, 40.0f}).Size({100.0f, 32.0f});
        auto *outside = root->AddChild<UI::ProgressBar>();
        outside->GetSlotAs<UI::CanvasSlot>().Position({500.0f, 10.0f}).Size({40.0f, 12.0f});
        auto *long_text = root->AddChild<UI::Text>("A deliberately long glyph layout");
        long_text->GetSlotAs<UI::CanvasSlot>().Position({0.0f, 0.0f}).Size({8.0f, 12.0f});
        Check(AutomationUIService::PreparePreview(*bad, {{"width", AutomationValue(320u)}, {"height", AutomationValue(180u)}}, preview, true)._success,
              "fault fixture uses native controls and exact parent slots");
        preview->Root()->FindChildByGuid(target->GuidValue())->SetFocusable(false);
        auto faults = UI::InspectWidgetLayout(*preview, {320.0f, 180.0f}, 128u);
        Check(HasDiagnostic(faults._diagnostics, "UI_VIEWPORT_OVERFLOW"), "actual fixed-coordinate overflow is diagnosed");
        Check(HasDiagnostic(faults._diagnostics, "UI_TEXT_OVERFLOW"), "actual native glyph cache overflow is diagnosed");
        Check(HasDiagnostic(faults._diagnostics, "UI_AMBIGUOUS_NAME") && HasDiagnostic(faults._diagnostics, "UI_HIT_POINT_NOT_FOUND") &&
            HasDiagnostic(faults._diagnostics, "UI_FOCUS_UNREACHABLE"), "ambiguity, covered Button samples and actual focusability are diagnosed");
        auto *identity = UI::UIElement::StaticType()->FindPropertyByName("_guid");
        Check(identity != nullptr, "intentional GUID fault uses the real reflected identity field");
        identity->Set<Guid>(preview->Root()->FindChildByGuid(cover->GuidValue()), target->GuidValue());
        LayoutPreview(*preview);
        Check(HasDiagnostic(UI::InspectWidgetLayout(*preview, {320.0f, 180.0f}, 128u)._diagnostics, "UI_ELEMENT_GUID_INVALID"),
              "duplicate native element identity is diagnosed");
        auto missing = MakeHud();
        dynamic_cast<UI::Canvas *>(missing->Root())->AddChild<UI::Image>()->_texture_guid = Guid::Generate().ToString();
        Check(HasDiagnostic(UI::InspectWidgetAssetDiagnostics(*missing), "UI_TEXTURE_MISSING"), "missing real texture GUID is diagnosed before preview");
        auto scroll_asset = MakeRef<WidgetAsset>("IntentionalClip");
        scroll_asset->SetDesignSize({320.0f, 180.0f});
        auto *scroll = dynamic_cast<UI::Canvas *>(scroll_asset->Root())->AddChild<UI::ScrollView>();
        scroll->GetSlotAs<UI::CanvasSlot>().Size({120.0f, 60.0f});
        auto *content = scroll->AddChild<UI::Canvas>();
        content->GetSlot()->Size({100.0f, 400.0f});
        content->AddChild<UI::Text>("Scrolled content")->GetSlotAs<UI::CanvasSlot>().Position({0.0f, 200.0f}).Size({100.0f, 30.0f});
        Check(AutomationUIService::PreparePreview(*scroll_asset, {{"width", AutomationValue(320u)}, {"height", AutomationValue(180u)}}, preview, true)._success,
              "legacy native ScrollView preview remains supported");
        const auto clipped = UI::InspectWidgetLayout(*preview, {320.0f, 180.0f}, 128u);
        Check(HasDiagnostic(clipped._diagnostics, "UI_CONTENT_CLIPPED") && !HasDiagnostic(clipped._diagnostics, "UI_VIEWPORT_OVERFLOW"),
              "intentional ScrollView clipping is information rather than a hard viewport error");
    }
    AutomationObject Assertion(const GameplayRunSession &session, UI::GameUIHandle handle, const String &type)
    {
        const auto &status = session.Status();
        return {{"type", AutomationValue(type)}, {"run_id", AutomationValue(status._run_id)}, {"run_instance", AutomationValue(status._run_instance)},
            {"scene_guid", AutomationValue(status._scene_guid)},
            {"scene_revision", AutomationValue(session.RuntimeScene() != nullptr ? session.RuntimeScene()->EditRevision() : status._scene_revision)},
            {"step_index", AutomationValue(status._step_index)},
            {"widget_handle", AutomationValue(AutomationObject{{"index", AutomationValue(handle._index)},
                {"generation", AutomationValue(handle._generation)}})}};
    }
    void CheckRunIdentityRegressions(ObservationApplication &app, EditorAutomationService &automation, GameplayRunSession &session,
                                     const Ref<Scene> &scene, Render::Camera &camera, const fs::path &root)
    {
#if AILU_ENABLE_LUA_SCRIPTING
        GameplayRunConfig config;
        config._run_id = "ui-identity-reused-label";
        config._scene_guid = scene->AssetGuid().ToString();
        String error;
        Check(session.Start(config, error), "first identity probe starts a real isolated run");
        const String previous_instance = session.Status()._run_instance;
        Check(Guid(previous_instance).IsValid() && session.Stop(false, error), "first real run exposes a valid opaque incarnation and stops normally");
        Check(session.Start(config, error) && session.RuntimeScene() != nullptr && session.Status()._run_id == config._run_id,
              "second real run deliberately reuses the same caller run_id label");
        const String current_instance = session.Status()._run_instance;
        Check(Guid(current_instance).IsValid() && current_instance != previous_instance,
              "fresh Start generates a different server run incarnation despite an identical caller label");
        Render::Camera::sCurrent = Render::Camera::sMain = &camera;
        auto *service = UI::GameUIService::Get();
        const auto hud = service->GetSceneHudHandle();
        for (u32 index = 0u; index < 3u; ++index)
        {
            app.Frame();
        }
        const auto action = service->FindElementHandleByName(hud, "ActionButton");
        Check(action.IsValid() && service->GetWidget(hud)->CompletedLayout()._ready,
              "identity probes use the second run's actual complete-layout HUD and authored Button");
        auto current_assertion = Assertion(session, hud, "ui_widget_visible");
        current_assertion.emplace("visible", AutomationValue(true));
        auto old_assertion = current_assertion;
        old_assertion["run_instance"] = AutomationValue(previous_instance);
        EditorAutomationContext context;
        const auto old_asserted = AutomationUIService::AssertOne(context, old_assertion, session);
        const auto new_asserted = AutomationUIService::AssertOne(context, current_assertion, session);
        Check(!old_asserted._success && old_asserted._error._code == "run_identity_conflict" && new_asserted._success &&
            new_asserted._data.AsObject().at("passed").AsBool(),
            "only changing a current valid assertion's incarnation to the old run token rejects it; current token succeeds");
        const auto handle_value = [](UI::GameUIHandle handle)
        {
            return AutomationValue(AutomationObject{{"index", AutomationValue(handle._index)}, {"generation", AutomationValue(handle._generation)}});
        };
        const auto interaction = [&]()
        {
            return AutomationObject{{"run_id", AutomationValue(session.Status()._run_id)}, {"run_instance", AutomationValue(current_instance)},
                {"widget_handle", handle_value(hud)}, {"element_guid", AutomationValue(action._element.ToString())},
                {"expected_layout_revision", AutomationValue(std::to_string(service->GetWidget(hud)->CompletedLayout()._revision))},
                {"action", AutomationValue("focus")}};
        };
        u32 clicks = 0u;
        auto click_view = service->GetButtonClickView(action);
        const auto click_token = click_view.Subscribe([&]() { ++clicks; });
        auto *scripts = ScriptSystem::TryGet();
        Check(scripts != nullptr && scripts->IsEnabled(), "identity fixed-step probe uses the actual Lua ScriptSystem");
        struct ProbeCleanup
        {
            ScriptSystem *_scripts;
            Delegate<>::EventView _clicks;
            Delegate<>::Handle _click_token;
            ~ProbeCleanup()
            {
                _clicks.Unsubscribe(_click_token);
                _scripts->GetState()["reg_ui_step_probe"] = sol::nil;
            }
        } cleanup{scripts, click_view, click_token};
        auto current_input = interaction();
        auto old_input = current_input;
        old_input["run_instance"] = AutomationValue(previous_instance);
        const auto stale_input = Invoke(automation, "ui.interact", old_input, true);
        const auto fresh_input = Invoke(automation, "ui.interact", current_input, true);
        Check(!stale_input._success && stale_input._error._code == "run_identity_conflict" && fresh_input._success &&
            fresh_input._data.AsObject().at("applied").AsBool() && clicks == 0u,
            "current native focus interaction accepts the fresh incarnation and rejects the old token without any click");
        for (u32 index = 0u; index < 2u; ++index)
        {
            app.Frame();
        }
        auto *runtime_scene = const_cast<Scene *>(session.RuntimeScene());
        const auto source_path = root / "project/Assets/Scripts/IdentityStepProbe.lua";
        fs::create_directories(source_path.parent_path());
        std::ofstream(source_path) << R"LUA(
local Probe = {}
function Probe:on_fixed_update(dt)
    reg_ui_step_probe()
end
return Probe
)LUA";
        const auto script_asset = AssetSystem::Get().Authoring().CreateAndSave("project://Scripts/IdentityStepProbe.lua.alasset",
            MakeRef<ScriptAsset>(source_path.string()));
        Check(script_asset._success, "runtime probe publishes its registered Script snapshot through the normal owner path");
        const Guid script_guid = script_asset._guid;
        const auto entity = runtime_scene->AddObject("IdentityStepProbe");
        auto &component = runtime_scene->GetRegister().AddComponent<ECS::ScriptComponent>(entity, script_guid);
        u32 probe_calls = 0u;
        bool inside_step = false, assertion_blocked = false, inspect_blocked = false, interact_blocked = false, legacy_snapshot_available = false;
        scripts->GetState()["reg_ui_step_probe"] = [&]()
        {
            ++probe_calls;
            inside_step = session.IsStepInProgress();
            auto assertion = Assertion(session, hud, "ui_widget_visible");
            assertion.emplace("visible", AutomationValue(true));
            const auto asserted = AutomationUIService::AssertOne(context, assertion, session);
            const auto inspected = Invoke(automation, "ui.inspect", {{"widget_handle", handle_value(hud)}});
            const auto interacted = Invoke(automation, "ui.interact", interaction(), true);
            GameplayRunSnapshot partial;
            String snapshot_error;
            assertion_blocked = !asserted._success && asserted._error._code == "not_ready";
            inspect_blocked = !inspected._success && inspected._error._code == "not_ready";
            interact_blocked = !interacted._success && interacted._error._code == "not_ready";
            legacy_snapshot_available = session.Snapshot(partial, 8u, {}, 8u, snapshot_error);
        };
        scripts->UpdateComponent(runtime_scene, entity, component, 0.0f);
        Check(session.RequestSteps(1u, error), "identity fixture requests one actual fixed step through its real session");
        session.Tick();
        Check(probe_calls == 1u && inside_step && assertion_blocked && inspect_blocked && interact_blocked,
              "actual on_fixed_update observes step-in-progress and rejects UI assertion/registered inspect/interact as not ready");
        Check(legacy_snapshot_available,
              "legacy native snapshot remains available during the step for compatibility; this is not a safe completed UI projection");
        GameplayRunSnapshot completed;
        Check(!session.IsStepInProgress() && session.Snapshot(completed, 8u, {}, 8u, error) &&
            completed._status._run_instance == current_instance && completed._status._step_index == 1u &&
            completed._status._scene_revision == runtime_scene->EditRevision(),
            "after the same real fixed step completes a fresh native snapshot carries the current run incarnation and actual Scene revision");
        auto completed_assertion = Assertion(session, hud, "ui_widget_visible");
        completed_assertion.emplace("visible", AutomationValue(true));
        const auto after_asserted = AutomationUIService::AssertOne(context, completed_assertion, session);
        const auto after_inspected = Invoke(automation, "ui.inspect", {{"widget_handle", handle_value(hud)}});
        const auto after_interacted = Invoke(automation, "ui.interact", interaction(), true);
        Check(after_asserted._success && after_asserted._data.AsObject().at("passed").AsBool() && after_inspected._success &&
            after_interacted._success && after_interacted._data.AsObject().at("applied").AsBool() && clicks == 0u,
            "once the boundary completes the same run token permits UI assertion/inspect/focus and still produces no fabricated click");
        Check(session.Stop(false, error), "identity-only fixture stops its own run and restores the authored Scene");
        std::ofstream(root / "identity-regressions.json") << "{\"passed\":true,\"previous_instance\":" << AutomationValue(previous_instance).Dump()
            << ",\"current_instance\":" << AutomationValue(current_instance).Dump() << ",\"probe_calls\":" << probe_calls
            << ",\"completed_step\":" << completed._status._step_index << ",\"clicks\":" << clicks
            << ",\"legacy_native_snapshot_during_step\":" << (legacy_snapshot_available ? "true" : "false")
            << ",\"legacy_snapshot_is_safe_ui_projection\":false}\n";
#else
        (void) app;
        (void) automation;
        (void) session;
        (void) scene;
        (void) camera;
        (void) root;
        Check(false, "identity fixed-step regression requires Lua scripting enabled");
#endif
    }

}

int main(int argc, char **argv)
{
    if ((argc != 2 && argc != 3) || (argc == 3 && String(argv[2]) != "--review-regressions-only" &&
        String(argv[2]) != "--identity-regressions-only"))
    {
        return 2;
    }
    const bool review_regressions_only = argc == 3 && String(argv[2]) == "--review-regressions-only";
    const bool identity_regressions_only = argc == 3 && String(argv[2]) == "--identity-regressions-only";
    const auto root = fs::absolute(argv[1]).lexically_normal();
    if ((!root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/native-ui/") &&
         !root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/") &&
         !root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/AssetSystemStreaming_MainMerge_20261206_01/")) ||
        fs::exists(root))
    {
        return 2;
    }
    fs::create_directories(root / "project/Assets/Scenes");
    fs::current_path(root);
    const auto project_file = root / "project/Observation.ailuproject", config_file = root / "EngineConfig.json";
    std::ofstream(project_file) << R"({"_file_version":1,"_project_name":"Observation","_project_guid":"0d936fdd-b159-4f66-936c-208b4354eb06"})";
    std::ofstream(config_file) << R"({"None":0,"Default":1,"All":4294967295,"isMultiThreadRender":false,"enable_graphics_job":false})";
    LogMgr::Init();
    Application::SetEngineConfigPath(config_file.wstring());
    ObservationApplication app;
    ApplicationInitContext init;
    init._project_file_path = project_file.wstring();
    init._enable_audio = false;
    init._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
    ApplicationDesc desc;
    desc._window_width = desc._gameview_width = 320u;
    desc._window_height = desc._gameview_height = 180u;
    if (app.Initialize(desc, init) != 0)
    {
        LogMgr::Shutdown();
        return 3;
    }
    app.SetMultiThreadRendering(false);
    auto pipeline = MakeScope<ObservationPipeline>();
    Render::RenderPipeline::Register(pipeline.get());
    pipeline->SetWindowPresentation(true);
    for (auto *feature : pipeline->GetRenderer()->GetFeatures())
    {
        feature->SetActive(false);
    }
    auto camera_owner = MakeScope<Render::Camera>(16.0f / 9.0f, 0.1f, 100.0f);
    auto &camera = *camera_owner;
    camera.OutputSize(320u, 180u);
    auto session_owner = MakeScope<GameplayRunSession>();
    auto &session = *session_owner;
    String failure;
    try
    {
        auto &resources = AssetSystem::Get();
        auto authored = MakeHud();
        const auto created = resources.Authoring().CreateAndSave("project://UI/Observation.alasset", authored);
        Check(created._success, "normal Widget fixture authoring");
        auto scene = MakeRef<Scene>("Observation", false);
        scene->SetGameUIAssetGuid(created._guid);
        auto scene_document = MakeRef<SceneAssetDocument>();
        Check(EntitySerializer::BuildSceneDocument(*scene, *scene_document), "normal authored Scene document capture");
        const auto scene_asset = resources.Authoring().CreateAndSave("project://Scenes/Observation.almap", scene_document);
        Check(scene_asset._success, "normal authored Scene fixture");
        scene = SceneMgr::Get().OpenScene("project://Scenes/Observation.almap");
        Check(scene != nullptr && scene->AssetGuid() == scene_asset._guid,
              "fixture opens a concrete instance through the actual registered Scene document handler");
        EditorAutomationService automation;
        automation.Initialize();
        AutomationUIService::Register(automation.Registry(), &session);
        Render::Camera::sCurrent = Render::Camera::sMain = &camera;
        if (identity_regressions_only)
        {
            CheckRunIdentityRegressions(app, automation, session, scene, camera, root);
        }
        else
        {
            if (!review_regressions_only)
            {
                CheckPreview(automation, *resources.Database().Find(created._guid));
            }
            GameplayRunConfig config;
            config._run_id = "ui-observation-native";
            config._scene_guid = scene->AssetGuid().ToString();
            config._observe_ui_events = true;
            String error;
            Check(session.Start(config, error) && session.RuntimeScene() != nullptr, "actual observed run has a trusted runtime Scene");
            Render::Camera::sCurrent = Render::Camera::sMain = &camera;
            auto *service = UI::GameUIService::Get();
            const auto hud = service->GetSceneHudHandle();
            Check(hud.IsValid(), "actual runtime Scene HUD is instantiated");
            const auto action = service->FindElementHandleByName(hud, "ActionButton");
            if (!review_regressions_only)
            {
                UI::GameUIObservationRequest query;
                query._scene = session.RuntimeScene();
                query._has_widget_whitelist = true;
                query._widget_handles = {hud};
                const auto before_layout = service->Inspect(query);
                Check(!before_layout._widgets[0]._tree._layout._ready, "a completed gameplay start does not manufacture UI layout readiness");
                for (u32 index = 0u; index < 3u; ++index)
                {
                    app.Frame();
                }
                auto observed = service->Inspect(query);
                Check(observed._available && observed._widgets.size() == 1u && observed._widgets[0]._tree._layout._ready,
                      "natural Application frames complete real UI layout");
                const auto stable_stamp = observed._widgets[0]._tree._layout;
                app.Frame();
                const auto repeated_stamp = service->GetWidget(hud)->CompletedLayout();
                Check(repeated_stamp._ready && repeated_stamp._revision == stable_stamp._revision &&
                    repeated_stamp._frame_index == stable_stamp._frame_index,
                    "unchanged natural frames preserve the exact layout version token");
                Check(observed._widgets[0]._has_origin_revision && observed._widgets[0]._origin_asset_revision == resources.Authoring().EditState(created._guid)._revision,
                      "runtime metadata retains origin asset publication identity");
                const auto label = service->FindElementHandleByName(hud, "StatusLabel");
                Check(action.IsValid() && label.IsValid(), "real runtime elements keep authored GUIDs");
                const auto handle_value = [](UI::GameUIHandle handle)
                {
                    return AutomationValue(AutomationObject{{"index", AutomationValue(handle._index)}, {"generation", AutomationValue(handle._generation)}});
                };
                const auto persistent = service->CreateWidget(authored, UI::EGameUIOwnership::kPersistent, UI::EGameUILayer::kHud);
                Check(persistent.IsValid(), "explicit persistent owner fixture creates an independent instance");
                const auto persistent_inspect = Invoke(automation, "ui.inspect", {{"owner", AutomationValue("persistent")},
                    {"widget_handle", handle_value(persistent)}});
                Check(persistent_inspect._success && persistent_inspect._data.AsObject().at("widgets").AsArray().size() == 1u &&
                    persistent_inspect._data.AsObject().at("widgets").AsArray()[0].AsObject().at("ownership").AsString() == "persistent",
                    "explicit persistent public inspection resolves the actual owner");
                Check(!Invoke(automation, "ui.inspect", {{"owner", AutomationValue("scene")}, {"widget_handle", handle_value(persistent)}})._success &&
                    !Invoke(automation, "ui.inspect", {{"owner", AutomationValue("persistent")}, {"widget_handle", handle_value(hud)}})._success,
                    "scene and persistent selectors never broaden across owner boundaries");
                Check(!Invoke(automation, "ui.inspect", {{"owner", AutomationValue("any")}})._success,
                      "unsupported UI inspection owner is rejected");
                EditorAutomationContext snapshot_context;
                const auto null_snapshot = AutomationUIService::Snapshot(snapshot_context, {}, nullptr);
                Check(null_snapshot._success && !null_snapshot._data.AsObject().at("available").AsBool(),
                      "trusted Snapshot null Scene never falls back to persistent global observation");
                for (const AutomationObject invalid : {
                    AutomationObject{{"max_items", AutomationValue(0u)}}, AutomationObject{{"max_items", AutomationValue(129u)}},
                    AutomationObject{{"max_elements", AutomationValue(1025u)}},
                    AutomationObject{{"widget_handles", AutomationValue(AutomationArray{handle_value(hud), handle_value(hud)})}},
                    AutomationObject{{"widget_handles", AutomationValue(AutomationArray{AutomationValue(AutomationObject{{"index", AutomationValue(0u)}})})}},
                    AutomationObject{{"widget_handles", AutomationValue(AutomationArray(129u, handle_value(hud)))}}})
                {
                    Check(!AutomationUIService::Snapshot(snapshot_context, invalid, session.RuntimeScene())._success,
                          "malformed/duplicate/oversized selectors fail instead of broadening the native snapshot");
                }
                const auto empty_snapshot = AutomationUIService::Snapshot(snapshot_context,
                    {{"widget_handles", AutomationValue(AutomationArray{})}}, session.RuntimeScene());
                Check(empty_snapshot._success && empty_snapshot._data.AsObject().at("widgets").AsArray().empty(),
                      "empty full-handle whitelist selects no Widgets");
                Check(service->DestroyWidget(persistent), "persistent owner fixture explicitly releases its instance");
                const auto peer = service->CreateWidget(authored, UI::EGameUIOwnership::kScene, UI::EGameUILayer::kHud);
                Check(peer.IsValid() && peer != hud, "a second instance is an independent full-generation identity");
                Check(service->SetText(peer, label._element, "PeerOnly") &&
                    authored->Root()->FindChildByGuid(label._element)->As<UI::Text>()->GetText() == "Ready",
                      "runtime edits preserve source and the other instance");
                query._widget_handles = {peer};
                const auto peer_pending = service->Inspect(query);
                Check(!peer_pending._widgets[0]._tree._layout._ready &&
                    std::any_of(peer_pending._widgets[0]._tree._elements.begin(), peer_pending._widgets[0]._tree._elements.end(),
                        [](const auto &element) { return element._text == "PeerOnly" && !element._geometry_available; }),
                    "pending real runtime layout exposes current semantics with no stale rect");
                Check(service->DestroyWidget(peer), "real peer destroy succeeds");
                Check(service->Inspect(query)._reason == "invalid_handle", "destroyed full-generation selector rejects explicitly");
                const auto replacement = service->CreateWidget(authored);
                Check(replacement._index == peer._index && replacement._generation != peer._generation && service->GetWidget(peer) == nullptr,
                      "slot reuse never redirects the old generation");
                service->DestroyWidget(replacement);
                query._widget_handles = {hud};
                for (u32 index = 0u; index < 2u; ++index)
                {
                    app.Frame();
                }
            }
            else
            {
                for (u32 index = 0u; index < 3u; ++index)
                {
                    app.Frame();
                }
                Check(action.IsValid() && service->GetWidget(hud)->CompletedLayout()._ready,
                      "review regression setup completes the actual HUD layout before routed input");
            }
            const auto script_path = root / "project/Assets/Scripts/ObservationProbe.lua";
            fs::create_directories(script_path.parent_path());
            std::ofstream(script_path) << R"LUA(
    local Probe = {}
    function Probe:on_create()
        ui_observation_lua_clicks = 0
        self.hud = ui.get_scene_hud()
        self.button = self.hud:find_button("ActionButton")
        self.button:on_click(function()
            ui_observation_lua_clicks = ui_observation_lua_clicks + 1
        end)
    end
    return Probe
    )LUA";
            const auto script_asset = resources.Authoring().CreateAndSave("project://Scripts/ObservationProbe.lua.alasset",
                MakeRef<ScriptAsset>(script_path.string()));
            Check(script_asset._success, "runtime probe publishes its registered Script snapshot through the normal owner path");
            const Guid script_guid = script_asset._guid;
            auto *runtime_scene = const_cast<Scene *>(session.RuntimeScene());
            const auto entity = runtime_scene->AddObject("ObservationLuaProbe");
            auto &script_component = runtime_scene->GetRegister().AddComponent<ECS::ScriptComponent>(entity, script_guid);
            ScriptSystem::Get().UpdateComponent(runtime_scene, entity, script_component, 0.0f);
            Check(ScriptSystem::Get().GetGlobalInt("ui_observation_lua_clicks", -1) == 0, "actual Lua component subscribes to its runtime HUD Button");
            Check(session.RequestSteps(1u, error), "real fixed step request succeeds without directly advancing UI");
            session.Tick();
            auto clicks = service->GetButtonClickView(action);
            u32 callback_count = 0u;
            bool callback_edited_scene = false;
            auto pre_click_identity = Assertion(session, hud, "ui_widget_visible");
            pre_click_identity.emplace("visible", AutomationValue(true));
            const u64 pre_click_revision = runtime_scene->EditRevision(), pre_click_step = session.CurrentStep();
            const auto click_token = clicks.Subscribe([&]()
            {
                ++callback_count;
                if (!callback_edited_scene)
                {
                    runtime_scene->AddObject("NativeUICallbackRevisionProbe");
                    callback_edited_scene = true;
                }
            });
            UI::GameUIInteractionRequest input;
            input._target = action;
            input._action = "pointer_click";
            input._expected_layout_revision = service->GetWidget(hud)->CompletedLayout()._revision;
            const auto click = service->Interact(input);
            Check(click._applied && click._clicked && callback_count == 1u &&
                ScriptSystem::Get().GetGlobalInt("ui_observation_lua_clicks", -1) == 1 && UI::UIManager::Get()->_capture_target == nullptr,
                  "semantic click traverses actual hit-test/down/up/capture and invokes its native channel once");
            EditorAutomationContext revision_context;
            Check(callback_edited_scene && runtime_scene->EditRevision() > pre_click_revision && session.CurrentStep() == pre_click_step,
                  "real Button callback creates an entity and changes the Scene revision without advancing a fixed step");
            const auto stale_scene_assertion = AutomationUIService::AssertOne(revision_context, pre_click_identity, session);
            Check(!stale_scene_assertion._success && stale_scene_assertion._error._code == "run_identity_conflict",
                  "UI assertion rejects a Scene revision invalidated synchronously by its real click callback");
            GameplayRunSnapshot after_click_snapshot;
            Check(session.Snapshot(after_click_snapshot, 8u, {}, 8u, error) &&
                after_click_snapshot._status._scene_revision == runtime_scene->EditRevision() &&
                after_click_snapshot._status._step_index == pre_click_step,
                "native snapshot reports actual current runtime Scene revision at the unchanged fixed step");
            auto current_scene_assertion = pre_click_identity;
            current_scene_assertion["scene_revision"] = AutomationValue(after_click_snapshot._status._scene_revision);
            const auto current_scene_asserted = AutomationUIService::AssertOne(revision_context, current_scene_assertion, session);
            Check(current_scene_asserted._success && current_scene_asserted._data.AsObject().at("passed").AsBool(),
                  "UI assertion accepts the actual post-callback snapshot Scene revision");
            EditorAutomationContext context;
            if (!review_regressions_only)
            {
                Check(std::any_of(session.Events().begin(), session.Events().end(), [&](const auto &event)
                    { return event._domain == "ui" && event._ui_event.has_value() && event._ui_event->_source._widget == hud; }),
                    "opt-in run observes actual native UI events in its single event queue");
                auto assertion = Assertion(session, hud, "ui_event_occurred");
                assertion.emplace("element_guid", AutomationValue(action._element.ToString()));
                assertion.emplace("event_type", AutomationValue("click"));
                assertion.emplace("after_sequence", AutomationValue(0u));
                assertion.emplace("receipt_id", AutomationValue(std::to_string(click._receipt_id)));
                const auto event_asserted = AutomationUIService::AssertOne(context, assertion, session);
                Check(event_asserted._success && event_asserted._data.AsObject().at("passed").AsBool(), "actual receipt/handle/GUID event assertion succeeds");
                auto stale_assertion = assertion;
                stale_assertion["step_index"] = AutomationValue(session.CurrentStep() + 1u);
                Check(!AutomationUIService::AssertOne(context, stale_assertion, session)._success, "stale assertion step identity rejects");
                service->FindElement(hud, action._element)->SetInteractiveEnabled(false);
                input._expected_layout_revision = service->GetWidget(hud)->CompletedLayout()._revision;
                const auto disabled = service->Interact(input);
                Check(!disabled._applied && callback_count == 1u && ScriptSystem::Get().GetGlobalInt("ui_observation_lua_clicks", -1) == 1,
                      "disabled actual Button does not receive a fabricated click");
                service->FindElement(hud, action._element)->SetInteractiveEnabled(true);
                const auto popup = service->CreateWidget(authored, UI::EGameUIOwnership::kScene, UI::EGameUILayer::kPopup);
                for (u32 index = 0u; index < 2u; ++index)
                {
                    app.Frame();
                }
                input._expected_layout_revision = service->GetWidget(hud)->CompletedLayout()._revision;
                Check(service->IsGameplayInputBlocked() && !service->Interact(input)._applied && callback_count == 1u &&
                    ScriptSystem::Get().GetGlobalInt("ui_observation_lua_clicks", -1) == 1,
                      "top popup blocks gameplay and prevents clicking the covered HUD Button");
                const auto popup_action = service->FindElementHandleByName(popup, "ActionButton");
                Check(service->FocusElement(popup, popup_action._element), "semantic focus is labeled and uses the native focus scope");
                Check(service->HandleKeyPressed(EKey::kTAB, app.GetWindowPtr()), "keyboard path navigates through the actual UI key router");
                Check(service->GetFocusedGameElement() == service->FindElementByName(popup, "SecondButton"), "keyboard navigation changes actual focus");
                auto &inputs = app.GetInputSystem();
                auto *gamepad = dynamic_cast<GamepadDevice *>(inputs.FindDeviceByType(EInputDeviceType::kGamepad));
                Check(gamepad != nullptr, "actual registered gamepad device supports deterministic simulation");
                const bool polling = inputs.IsDevicePollingEnabled();
                inputs.SetDevicePollingEnabled(true);
                gamepad->SetSimulatedEnabled(true);
                gamepad->SetSimulatedButton(EGamepadControl::kDpadLeft, true);
                inputs.Update(1.0f / 60.0f);
                service->TickNavigation(1.0f / 60.0f);
                Check(service->GetFocusedGameElement() == service->FindElement(popup, popup_action._element),
                      "simulated gamepad uses device poll/action map/native navigation rather than direct delegate input");
                gamepad->ClearSimulatedState();
                gamepad->SetSimulatedEnabled(false);
                inputs.SetDevicePollingEnabled(polling);
                auto cancel = service->GetWidgetCancelView(popup);
                const auto cancel_token = cancel.Subscribe([service, popup]() { service->DestroyWidget(popup); });
                Check(service->CancelActive() && !service->IsGameplayInputBlocked(), "native cancel destroys popup and restores gameplay routing");
                cancel.Unsubscribe(cancel_token);
                UI::UIEvent empty{};
                empty._type = UI::UIEvent::EType::kMouseDown;
                empty._key_code = EKey::kLBUTTON;
                empty._mouse_position = {318.0f, 178.0f};
                Check(!service->HandleMouseEvent(empty, app.GetWindowPtr(), false, nullptr), "nonblocking HUD empty area passes through input route");
                Check(service->FocusElement(hud, action._element), "actual native focus selects the HUD scope for submit events");
                u32 submitted = 0u;
                for (u32 index = 0u; index < 140u; ++index)
                {
                    submitted += service->SubmitFocused() ? 1u : 0u;
                }
                Check(submitted == 140u && session.EventsTruncated() && session.Events().size() == 128u,
                      "140 real native submissions retain earliest128 and report drop-new loss");
                const u64 first_sequence = session.Events().front()._sequence, last_sequence = session.Events().back()._sequence;
                Check(std::is_sorted(session.Events().begin(), session.Events().end(), [](const auto &first, const auto &second)
                    { return first._sequence < second._sequence; }), "retained native event sequences are monotonic");
                Check(service->SubmitFocused() && session.Events().front()._sequence == first_sequence && session.Events().back()._sequence == last_sequence,
                      "later real UI emission does not overwrite the earliest bounded queue");
                Check(!AutomationUIService::AssertOne(context, assertion, session)._success, "UI event assertion rejects a truncated observation queue");
            }
            clicks.Unsubscribe(click_token);
            const auto runtime_lifetime = session.RuntimeScene()->LifetimeReference();
            Check(session.Stop(false, error) && !session.IsUIObservationEnabled(), "normal stop releases its UI event observer");
            service->Tick();
            Check(runtime_lifetime.expired() || runtime_lifetime.lock()->_scene == nullptr, "run actually destroys the old Scene owner");
            Check(service->GetWidget(hud) == nullptr && session.RuntimeScene() == nullptr, "stop invalidates old UI/Scene identities");
            if (!review_regressions_only)
            {
                bool stop_during_dispatch = true, earlier_ran = false;
                auto event_view = service->GetObservationEventView();
                const auto earlier = event_view.Subscribe([&](const UI::GameUIObservationEvent &)
                {
                    if (stop_during_dispatch)
                    {
                        stop_during_dispatch = false;
                        earlier_ran = true;
                        Check(session.Stop(true, error), "earlier real native UI event listener stops its run during copied dispatch");
                    }
                });
                config._run_id = "ui-copied-observer";
                Check(session.Start(config, error), "fresh observed run installs its callback after the earlier real listener");
                Render::Camera::sCurrent = Render::Camera::sMain = &camera;
                for (u32 index = 0u; index < 2u; ++index)
                {
                    app.Frame();
                }
                const auto copied_hud = service->GetSceneHudHandle();
                const auto copied_button = service->FindElementHandleByName(copied_hud, "ActionButton");
                Check(service->FocusElement(copied_hud, copied_button._element) && service->SubmitFocused(),
                      "real submit exercises copied native observation dispatch");
                Check(earlier_ran && !session.HasActiveRun() && !session.IsUIObservationEnabled() &&
                    std::none_of(session.Events().begin(), session.Events().end(), [](const auto &event) { return event._domain == "ui"; }),
                    "invalidated per-run weak token prevents the copied callback from recording after stop");
                event_view.Unsubscribe(earlier);
                service->Tick();
                config._run_id = "ui-default-legacy";
                config._observe_ui_events = false;
                Check(session.Start(config, error), "default run does not opt into UI observation");
                Render::Camera::sCurrent = Render::Camera::sMain = &camera;
                for (u32 index = 0u; index < 2u; ++index)
                {
                    app.Frame();
                }
                const auto legacy_hud = service->GetSceneHudHandle();
                const auto legacy_button = service->FindElementHandleByName(legacy_hud, "ActionButton");
                auto legacy_clicks = service->GetButtonClickView(legacy_button);
                u32 legacy_calls = 0u;
                const auto legacy_token = legacy_clicks.Subscribe([&]() { ++legacy_calls; });
                const size_t event_count = session.Events().size();
                Check(service->FocusElement(legacy_hud, legacy_button._element) && service->SubmitFocused() && legacy_calls == 1u,
                      "unobserved default run still routes genuine native button input");
                Check(!session.IsUIObservationEnabled() && session.Events().size() == event_count,
                      "default run UI actions do not consume or change the legacy event queue");
                auto unavailable_event = Assertion(session, legacy_hud, "ui_event_occurred");
                unavailable_event.emplace("element_guid", AutomationValue(legacy_button._element.ToString()));
                unavailable_event.emplace("event_type", AutomationValue("click"));
                unavailable_event.emplace("after_sequence", AutomationValue(0u));
                const auto not_observed = AutomationUIService::AssertOne(context, unavailable_event, session);
                Check(!not_observed._success && not_observed._error._code == "not_ready", "event assertions never silently enable or backfill UI observation");
                legacy_clicks.Unsubscribe(legacy_token);
                Check(session.Stop(false, error), "default run stops and restores original owner state");
            }
            app._is_playing_mode = true;
            service->Tick();
            const auto reload_hud = service->GetSceneHudHandle();
            Check(reload_hud.IsValid(), "reload fixture uses the real authored Scene HUD");
            Check(resources.ReloadAsset(created._guid), "actual Widget handler reload publishes a replacement authored snapshot");
            UI::GameUIObservationRequest stale_query;
            stale_query._scene = SceneMgr::Get().ActiveScene();
            stale_query._has_widget_whitelist = true;
            stale_query._widget_handles = {reload_hud};
            Check(service->Inspect(stale_query)._reason == "invalid_handle", "actual reload rejects the old full-generation observation selector");
            const auto reloaded_hud = service->GetSceneHudHandle();
            Check(reloaded_hud.IsValid() && reloaded_hud != reload_hud, "actual reload rebuilds the HUD with a different full identity");
            auto other_scene = MakeRef<Scene>("ObservationOther", false);
            auto other_document = MakeRef<SceneAssetDocument>();
            Check(EntitySerializer::BuildSceneDocument(*other_scene, *other_document), "scene-switch captures an explicit Scene document");
            const auto other_asset = resources.Authoring().CreateAndSave("project://Scenes/ObservationOther.almap", other_document);
            Check(other_asset._success, "scene-switch fixture persists through the normal Scene document handler");
            Render::Camera::sCurrent = Render::Camera::sMain = &camera;
            for (u32 index = 0u; index < 2u; ++index)
            {
                app.Frame();
            }
            const auto switch_button = service->FindElementHandleByName(reloaded_hud, "ActionButton");
            auto *switch_target = service->FindElement(reloaded_hud, switch_button._element);
            Check(switch_target != nullptr && service->GetWidget(reloaded_hud)->CompletedLayout()._ready,
                  "scene-switch regression begins with an actual completed-layout HUD Button");
            u32 switched_up_count = 0u, switched_click_count = 0u, switched_new_click_count = 0u;
            bool switched_in_down = false, old_alive_in_down = false;
            auto switch_up = switch_target->OnMouseUp();
            auto switch_clicks = service->GetButtonClickView(switch_button);
            const auto switch_up_token = switch_up.Subscribe([&](UI::UIEvent &) { ++switched_up_count; });
            const auto switch_click_token = switch_clicks.Subscribe([&]() { ++switched_click_count; });
            UI::GameUIHandle switched_new_widget;
            Delegate<>::EventView switched_new_clicks;
            Delegate<>::Handle switched_new_click_token = 0u;
            auto switch_down = switch_target->OnMouseDown();
            const auto switch_down_token = switch_down.Subscribe([&](UI::UIEvent &)
            {
                other_scene = SceneMgr::Get().OpenScene("project://Scenes/ObservationOther.almap");
                switched_in_down = other_scene != nullptr && other_scene->AssetGuid() == other_asset._guid;
                old_alive_in_down = service->GetWidget(reloaded_hud) != nullptr;
                switched_new_widget = service->CreateWidget("project://UI/Observation.alasset", UI::EGameUIOwnership::kScene, UI::EGameUILayer::kHud);
                const auto new_button = service->FindElementHandleByName(switched_new_widget, "ActionButton");
                switched_new_clicks = service->GetButtonClickView(new_button);
                switched_new_click_token = switched_new_clicks.Subscribe([&]() { ++switched_new_click_count; });
            });
            UI::GameUIInteractionRequest switch_input;
            switch_input._target = switch_button;
            switch_input._action = "pointer_click";
            switch_input._expected_layout_revision = service->GetWidget(reloaded_hud)->CompletedLayout()._revision;
            const auto switched_receipt = service->Interact(switch_input);
            Check(switched_in_down && old_alive_in_down && service->GetWidget(reloaded_hud) != nullptr && switched_new_widget.IsValid(),
                  "real OnMouseDown switches Scene synchronously while old Widget remains alive before the next service Tick");
            Check(!switched_receipt._clicked && switched_up_count == 0u && switched_click_count == 0u && switched_new_click_count == 0u,
                  "semantic pointer click never sends release/click to the stale HUD or redirects to a new Scene Widget");
            Check(UI::UIManager::Get()->_capture_target == nullptr,
                  "aborted cross-Scene semantic click releases its old target mouse capture");
            switch_down.Unsubscribe(switch_down_token);
            switch_up.Unsubscribe(switch_up_token);
            switch_clicks.Unsubscribe(switch_click_token);
            switched_new_clicks.Unsubscribe(switched_new_click_token);
            service->Tick();
            stale_query._scene = other_scene.get();
            stale_query._widget_handles = {reloaded_hud};
            Check(service->Inspect(stale_query)._reason == "invalid_handle", "actual Scene switch retires the old Scene-owned Widget selector");
            Check(SceneMgr::Get().OpenScene("project://Scenes/Observation.almap").get() == scene.get(),
                  "replacement-capture fixture returns to its actual authored Scene");
            service->Tick();
            Render::Camera::sCurrent = Render::Camera::sMain = &camera;
            for (u32 index = 0u; index < 2u; ++index)
            {
                app.Frame();
            }
            const auto capture_hud = service->GetSceneHudHandle();
            const auto capture_button = service->FindElementHandleByName(capture_hud, "ActionButton");
            auto *capture_target = service->FindElement(capture_hud, capture_button._element);
            Check(capture_target != nullptr && service->GetWidget(capture_hud)->CompletedLayout()._ready,
                  "replacement-capture regression starts from a fresh naturally laid-out HUD");
            u32 capture_old_up = 0u, capture_old_click = 0u, capture_new_up = 0u, capture_new_click = 0u;
            bool capture_scene_switched = false, capture_old_alive = false;
            auto capture_up = capture_target->OnMouseUp();
            auto capture_clicks = service->GetButtonClickView(capture_button);
            const auto capture_up_token = capture_up.Subscribe([&](UI::UIEvent &) { ++capture_old_up; });
            const auto capture_click_token = capture_clicks.Subscribe([&]() { ++capture_old_click; });
            UI::UIElement *replacement_capture = nullptr;
            UI::ElementEvent::EventView replacement_up;
            UI::ElementEvent::Handle replacement_up_token = 0u;
            Delegate<>::EventView replacement_clicks;
            Delegate<>::Handle replacement_click_token = 0u;
            auto capture_down = capture_target->OnMouseDown();
            const auto capture_down_token = capture_down.Subscribe([&](UI::UIEvent &)
            {
                capture_scene_switched = SceneMgr::Get().OpenScene("project://Scenes/ObservationOther.almap").get() == other_scene.get();
                capture_old_alive = service->GetWidget(capture_hud) != nullptr;
                const auto new_widget = service->CreateWidget("project://UI/Observation.alasset", UI::EGameUIOwnership::kScene, UI::EGameUILayer::kHud);
                const auto new_button = service->FindElementHandleByName(new_widget, "ActionButton");
                replacement_capture = service->FindElement(new_widget, new_button._element);
                if (replacement_capture != nullptr)
                {
                    replacement_up = replacement_capture->OnMouseUp();
                    replacement_up_token = replacement_up.Subscribe([&](UI::UIEvent &) { ++capture_new_up; });
                }
                replacement_clicks = service->GetButtonClickView(new_button);
                replacement_click_token = replacement_clicks.Subscribe([&]() { ++capture_new_click; });
                UI::UIManager::Get()->_capture_target = replacement_capture;
            });
            switch_input._target = capture_button;
            switch_input._expected_layout_revision = service->GetWidget(capture_hud)->CompletedLayout()._revision;
            const auto capture_receipt = service->Interact(switch_input);
            Check(capture_scene_switched && capture_old_alive && replacement_capture != nullptr &&
                UI::UIManager::Get()->_capture_target == replacement_capture,
                "cross-Scene down callback replacement capture survives both Widget dispatch and semantic abort cleanup");
            Check(!capture_receipt._clicked && capture_old_up == 0u && capture_old_click == 0u && capture_new_up == 0u && capture_new_click == 0u,
                  "aborted semantic click sends no release or click to either old or replacement capture owner");
            UI::UIManager::Get()->ClearMouseCapture();
            capture_down.Unsubscribe(capture_down_token);
            capture_up.Unsubscribe(capture_up_token);
            capture_clicks.Unsubscribe(capture_click_token);
            replacement_up.Unsubscribe(replacement_up_token);
            replacement_clicks.Unsubscribe(replacement_click_token);
            app._is_playing_mode = false;
            service->Tick();
            Check(SceneMgr::Get().OpenScene("project://Scenes/Observation.almap").get() == scene.get(),
                  "scene-switch fixture restores its original authored Scene");
        }
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        std::cerr << failure << std::endl;
    }
    String stop_error;
    if (session.HasActiveRun())
    {
        session.Stop(true, stop_error);
    }
    app._is_playing_mode = false;
    EditorCommandManager::Get().Clear();
    Render::Camera::sCurrent = Render::Camera::sScene = Render::Camera::sMain = nullptr;
    session_owner.reset();
    camera_owner.reset();
    pipeline.reset();
    app.Finalize();
    LogMgr::Shutdown();
    std::ofstream report(root / "report.json");
    report << "{\"passed\":" << (failure.empty() ? "true" : "false")
           << ",\"review_regressions_only\":" << (review_regressions_only ? "true" : "false")
           << ",\"identity_regressions_only\":" << (identity_regressions_only ? "true" : "false")
           << ",\"checks\":" << s_checks << ",\"failure\":"
           << AutomationValue(failure).Dump() << ",\"visual_acceptance\":\"NOT_RUN\"}\n";
    std::cout << "GameUIObservationSmoke " << (failure.empty() ? "PASS" : "FAIL") << " (" << s_checks << " checks)" << std::endl;
    return failure.empty() ? 0 : 1;
}
