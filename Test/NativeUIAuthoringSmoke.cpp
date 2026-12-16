#include "Assets/Documents/SceneDocuments.h"
#include "Objects/Object.h"
#include "Assets/AssetEditor.h"
#include "Assets/WidgetAsset.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationService.h"
#include "Automation/AutomationUIService.h"
#include "Automation/AutomationWriteService.h"
#include "Common/Undo.h"
#include "Framework/Common/Application.h"
#include "Framework/Script/ScriptSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/RenderPipeline.h"
#include "Scene/Scene.h"
#include "UI/WidgetEditing.h"
#include "UI/GameUI.h"
#include "UI/Widget.h"
#include "Render/Camera.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::Editor;
using namespace Ailu::SceneManagement;
namespace fs = std::filesystem;

namespace Ailu::Editor
{
    CommandManager *g_pCommandMgr = nullptr;
}

namespace
{
    u32 s_checks = 0u;

    class NativeUIPipeline final : public Render::RenderPipeline
    {
    };

    void Require(bool value, const char *message)
    {
        std::ofstream("checks.txt", std::ios::app) << (value ? "PASS " : "FAIL ") << message << std::endl;
        if (!value)
        {
            throw std::runtime_error(message);
        }
        ++s_checks;
    }

    AutomationResult Invoke(EditorAutomationService &service, StringView method, AutomationObject arguments, bool writable = true)
    {
        const auto policy = writable ? AutomationPermissionSet::All() : AutomationPermissionSet::ReadOnly();
        EditorAutomationContext context;
        context._policy = &policy;
        context._registry = &service.Registry();
        return service.Registry().Invoke(method, context, arguments);
    }

    AutomationObject HudArguments(const Scene &scene, const Guid &widget)
    {
        AutomationObject result{{"scene_guid", AutomationValue(scene.AssetGuid().ToString())},
                                {"expected_scene_revision", AutomationValue(scene.EditRevision())}};
        if (widget.IsValid())
        {
            result.emplace("widget_asset_guid", AutomationValue(widget.ToString()));
        }
        else
        {
            result.emplace("clear", AutomationValue(true));
        }
        return result;
    }
}

int main(int argc, char **argv)
{
    if (argc != 2)
    {
        return 2;
    }
    const fs::path root = fs::absolute(argv[1]);
    if (!root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/") || fs::exists(root))
    {
        return 2;
    }
    fs::create_directories(root / "project/Assets/Scenes");
    fs::current_path(root);
    const fs::path project_file = root / "project/NativeUI.ailuproject", config_file = root / "EngineConfig.json";
    std::ofstream(project_file) << R"({"_file_version":1,"_project_name":"NativeUI","_project_guid":"da5f2abb-81d8-47fa-a7ba-6c6a68b5b08c"})";
    std::ofstream(config_file) << R"({"None":0,"Default":1,"All":4294967295,"isMultiThreadRender":true,"enable_graphics_job":true,)"
        R"("_enable_async_pso_compilation":true,"_enable_d3d12_debug_layer":true,"_enable_rdc":false,"_enable_pix":false})";
    LogMgr::Init();
    Application::SetEngineConfigPath(config_file.wstring());
    Application app;
    ApplicationInitContext init;
    init._project_file_path = project_file.wstring();
    init._runtime_engine_root = (fs::path(Application::GetAiluRoot()) / "Engine/Res").wstring();
    init._enable_audio = false;
    init._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
    ApplicationDesc desc;
    desc._window_width = desc._gameview_width = 320u;
    desc._window_height = desc._gameview_height = 180u;
    const int initialize_result = app.Initialize(desc, init);
    if (initialize_result != 0)
    {
        std::cerr << "NativeUIAuthoringSmoke initialization failed: code=" << initialize_result
                  << " engine_root=" << fs::path(init._runtime_engine_root).generic_string() << '\n';
        LogMgr::Flush();
        LogMgr::Shutdown();
        return 3;
    }
    app.SetMultiThreadRendering(true);
    auto pipeline = MakeScope<NativeUIPipeline>();
    Render::RenderPipeline::Register(pipeline.get());
    String failure;
    try
    {
        Require(!AssetSystem::Get().IsCpuOnly(), "real Application owns graphics-capable Scene loading");
        EditorAutomationService automation;
        automation.Initialize();
        AutomationWriteService::Register(automation.Registry());
        AutomationUIService::Register(automation.Registry());
        auto &resources = AssetSystem::Get();
        const auto widget_result = resources.Authoring().CreateAndSave("project://UI/HUD.alasset", MakeRef<WidgetAsset>("HUD"));
        Require(widget_result._success, "normal Widget authoring fixture creation");
        const Guid widget_guid = widget_result._guid;
        const auto widget_before = resources.GetHandle<WidgetAsset>(widget_guid).ResolveMutableSnapshot();
        auto isolated_instance = widget_before->CreateInstance();
        const String original_root_name = widget_before->Root()->Name();
        AutomationObject rename{{"op", AutomationValue("rename")}, {"guid", AutomationValue(widget_before->Root()->GuidValue().ToString())},
                                {"value", AutomationValue("PatchedRoot")}};
        AutomationObject patch{{"asset_guid", AutomationValue(widget_guid.ToString())},
                               {"expected_revision", AutomationValue(resources.Authoring().EditState(widget_guid)._revision)},
                               {"operations", AutomationValue(AutomationArray{AutomationValue(rename)})}};
        const auto history_before_patch = EditorCommandManager::Get().UndoCount();
        const auto denied_patch = Invoke(automation, "ui.patch", patch, false);
        Require(!denied_patch._success && denied_patch._error._code == AutomationErrors::kPermissionDenied &&
                resources.GetHandle<WidgetAsset>(widget_guid).ResolveMutableSnapshot().get()->Root()->Name() == original_root_name, "read-only policy rejects the real destructive UI patch");
        const auto preview = Invoke(automation, "ui.validate", patch, false);
        Require(preview._success && EditorCommandManager::Get().UndoCount() == history_before_patch &&
                resources.GetHandle<WidgetAsset>(widget_guid).ResolveMutableSnapshot().get()->Root()->Name() == original_root_name, "read-only preview creates no command or source edit");
        const String source_before_invalid = SerializeWidgetAuthoringBody(*widget_before);
        const u64 revision_before_invalid = resources.Authoring().EditState(widget_guid)._revision;
        const auto snapshot_before_invalid = resources.GetHandle<Object>(widget_guid).GetRevision();
        const auto ui_schema = Invoke(automation, "ui.describe", {});
        Require(ui_schema._success, "actual UI schema supplies complete Canvas defaults and parent-owned slot");
        const auto &canvas_schema = ui_schema._data.AsObject().at("controls").AsArray()[0].AsObject();
        auto anonymous_node = canvas_schema.at("defaults").AsObject();
        anonymous_node.erase("_guid");
        anonymous_node["_slot_obj"] = canvas_schema.at("child_slot");
        for (const String invalid_parent : {String{}, String("malformed"), String("00000000-0000-0000-0000-000000000000")})
        {
            AutomationObject anonymous_canvas{{"op", AutomationValue("add")},
                {"parent_guid", AutomationValue(widget_before->Root()->GuidValue().ToString())}, {"index", AutomationValue(0u)},
                {"node", AutomationValue(anonymous_node)}};
            AutomationObject invalid_text{{"op", AutomationValue("add")}, {"parent_guid", AutomationValue(invalid_parent)},
                {"index", AutomationValue(0u)}, {"node", AutomationValue(AutomationObject{{"_type_name", AutomationValue("Ailu::UI::Text")}})}};
            auto invalid_patch = patch;
            invalid_patch["operations"] = AutomationValue(AutomationArray{AutomationValue(anonymous_canvas), AutomationValue(invalid_text)});
            const auto rejected = Invoke(automation, "ui.patch", invalid_patch);
            Require(!rejected._success && rejected._error._code == "ui_validation_failed" && resources.GetHandle<WidgetAsset>(widget_guid).ResolveMutableSnapshot() == widget_before &&
                    SerializeWidgetAuthoringBody(*resources.GetHandle<WidgetAsset>(widget_guid).ResolveMutableSnapshot().get()) == source_before_invalid &&
                    resources.Authoring().EditState(widget_guid)._revision == revision_before_invalid &&
                    resources.GetHandle<Object>(widget_guid).GetRevision() == snapshot_before_invalid &&
                    EditorCommandManager::Get().UndoCount() == history_before_patch,
                    "two-operation anonymous Canvas/invalid parent rejects without source, edit/published revision or history changes");
        }
        Require(Invoke(automation, "ui.patch", patch)._success && resources.GetHandle<WidgetAsset>(widget_guid).ResolveMutableSnapshot().get()->Root()->Name() == "PatchedRoot" &&
                isolated_instance->Root()->Name() == original_root_name, "real UI command publishes a new source while existing instance stays isolated");
        auto dirty_patch = patch;
        dirty_patch["expected_revision"] = AutomationValue(resources.Authoring().EditState(widget_guid)._revision);
        Require(!Invoke(automation, "ui.patch", dirty_patch)._success, "dirty authoring source rejects another patch");
        Require(EditorCommandManager::Get().Undo()._success && resources.GetHandle<WidgetAsset>(widget_guid).ResolveMutableSnapshot().get()->Root()->Name() == original_root_name,
                "actual UI command Undo restores authored root");
        Require(EditorCommandManager::Get().Redo()._success && resources.GetHandle<WidgetAsset>(widget_guid).ResolveMutableSnapshot().get()->Root()->Name() == "PatchedRoot",
                "actual UI command Redo restores candidate root");
        Require(resources.Authoring().Save(widget_guid), "UI candidate persists through the normal asset handler");
        EditorCommandManager::Get().Clear();

        const String first_path = "project://Scenes/First.almap", second_path = "project://Scenes/Second.almap";
        auto first_document = MakeRef<SceneAssetDocument>();
        first_document->_header._asset_name = "First";
        auto second_document = MakeRef<SceneAssetDocument>();
        second_document->_header._asset_name = "Second";
        const auto first_asset = resources.Authoring().CreateAndSave(first_path, first_document);
        const auto second_asset = resources.Authoring().CreateAndSave(second_path, second_document);
        Require(first_asset._success && second_asset._success, "normal registered authored Scene document fixtures");
        auto second = SceneMgr::Get().OpenScene(second_path);
        auto first = SceneMgr::Get().OpenScene(first_path);
        Require(first && second && first->AssetGuid() == first_asset._guid && second->AssetGuid() == second_asset._guid,
                "Scene fixtures persist through normal handlers and create distinct manager-owned editing instances");
        Require(SceneMgr::Get().OpenScene(first_path).get() == first.get(), "active Scene is the manager-owned original instance");
        const auto initial_revision = first->EditRevision();
        const auto initial_history = EditorCommandManager::Get().UndoCount();
        const auto denied = Invoke(automation, "scene.set_hud", HudArguments(*first, widget_guid), false);
        Require(!denied._success && denied._error._code == AutomationErrors::kPermissionDenied && first->EditRevision() == initial_revision &&
                EditorCommandManager::Get().UndoCount() == initial_history, "read-only policy rejects HUD mutation without side effects");
        const auto assigned = Invoke(automation, "scene.set_hud", HudArguments(*first, widget_guid));
        Require(assigned._success && first->GameUIAssetGuid() == widget_guid && first->EditRevision() == initial_revision + 1u &&
                EditorCommandManager::Get().UndoCount() == initial_history + 1u, "HUD set changes the actual Scene and exactly one undo entry");
        const auto no_op = Invoke(automation, "scene.set_hud", HudArguments(*first, widget_guid));
        Require(no_op._success && !no_op._data.AsObject().at("changed").AsBool() && first->EditRevision() == initial_revision + 1u &&
                EditorCommandManager::Get().UndoCount() == initial_history + 1u, "HUD no-op changes neither revision nor history");
        auto stale = HudArguments(*first, Guid::EmptyGuid());
        stale["expected_scene_revision"] = AutomationValue(initial_revision);
        const auto rejected_stale = Invoke(automation, "scene.set_hud", stale);
        Require(!rejected_stale._success && rejected_stale._error._code == AutomationErrors::kSceneRevisionConflict &&
                first->GameUIAssetGuid() == widget_guid, "stale revision rejected without mutation");
        Require(!Invoke(automation, "scene.set_hud", HudArguments(*first, first->AssetGuid()))._success && first->GameUIAssetGuid() == widget_guid,
                "non-Widget asset rejected without mutation");
        Require(!Invoke(automation, "scene.set_hud", HudArguments(*first, Guid::Generate()))._success && first->GameUIAssetGuid() == widget_guid,
                "missing asset rejected without mutation");
        auto wrong_scene = HudArguments(*first, Guid::EmptyGuid());
        wrong_scene["scene_guid"] = AutomationValue(second->AssetGuid().ToString());
        Require(!Invoke(automation, "scene.set_hud", wrong_scene)._success && first->GameUIAssetGuid() == widget_guid,
                "wrong Scene identity rejected without mutation");
        Require(EditorCommandManager::Get().Undo()._success && first->GameUIAssetGuid().IsEmpty(), "Undo restores actual before HUD");
        Require(EditorCommandManager::Get().Redo()._success && first->GameUIAssetGuid() == widget_guid, "Redo restores actual after HUD");
        Require(Invoke(automation, "scene.set_hud", HudArguments(*first, Guid::EmptyGuid()))._success && first->GameUIAssetGuid().IsEmpty(),
                "explicit clear updates actual HUD");
        Require(EditorCommandManager::Get().Undo()._success && first->GameUIAssetGuid() == widget_guid, "clear is undoable");
        EditorCommandManager::Get().Clear();
        first->SetGameUIAssetGuid(Guid::EmptyGuid());
        first->MarkEdited();
        Require(Invoke(automation, "scene.set_hud", HudArguments(*first, widget_guid))._success, "lifetime test command installed");
        const u64 first_revision = first->EditRevision(), second_revision = second->EditRevision();
        SceneMgr::Get().OpenScene(second_path);
        Require(!EditorCommandManager::Get().Undo()._success && first->GameUIAssetGuid() == widget_guid && second->GameUIAssetGuid().IsEmpty() &&
                first->EditRevision() == first_revision && second->EditRevision() == second_revision, "scene switch rejects stale command without redirecting");
        SceneMgr::Get().OpenScene(first_path);
        auto temporary = MakeRef<Scene>("Temporary", false);
        SceneMgr::Get().OpenTemporaryScene(temporary);
        Require(!Invoke(automation, "scene.set_hud", HudArguments(*first, Guid::EmptyGuid()))._success && temporary->GameUIAssetGuid().IsEmpty(),
                "temporary Scene rejects authored HUD mutation");
        SceneMgr::Get().CloseTemporaryScene();
        SceneMgr::Get().EnterSimulateMode();
        Require(SceneMgr::Get().IsSimulating() && !Invoke(automation, "scene.set_hud", HudArguments(*first, Guid::EmptyGuid()))._success &&
                !EditorCommandManager::Get().Undo()._success && first->GameUIAssetGuid() == widget_guid, "real Simulate rejects mutation and stale Undo");
        SceneMgr::Get().ExitSimulateMode();
        SceneMgr::Get().EnterPlayMode();
        Require(SceneMgr::Get().IsPlaying() && !Invoke(automation, "scene.set_hud", HudArguments(*first, Guid::EmptyGuid()))._success &&
                !EditorCommandManager::Get().Undo()._success && first->GameUIAssetGuid() == widget_guid, "real Play rejects authored mutation and stale Undo");
        auto *game_ui = UI::GameUIService::Get();
        Require(game_ui != nullptr, "real Application owns the GameUIService");
        Render::Camera camera(16.0f / 9.0f, 0.1f, 100.0f);
        camera.OutputSize(320u, 180u);
        Render::Camera::sCurrent = Render::Camera::sMain = &camera;
        const auto live_hud = game_ui->GetSceneHudHandle();
        auto *live_widget = game_ui->GetWidget(live_hud);
        Require(live_hud.IsValid() && live_widget != nullptr && live_widget->Root() != resources.GetHandle<WidgetAsset>(widget_guid).ResolveMutableSnapshot().get()->Root() &&
                live_widget->Root()->GuidValue() == resources.GetHandle<WidgetAsset>(widget_guid).ResolveMutableSnapshot().get()->Root()->GuidValue(),
                "public authored HUD binding creates a separate real Play instance with preserved element GUIDs");
        live_widget->Root()->Name("LiveOnly");
        Require(resources.GetHandle<WidgetAsset>(widget_guid).ResolveMutableSnapshot().get()->Root()->Name() == "PatchedRoot", "live instance mutation does not edit the source asset");
        SceneMgr::Get().ExitPlayMode();
        game_ui->Tick();
        Require(game_ui->GetWidget(live_hud) == nullptr, "leaving Play invalidates its actual HUD instance");
        Render::Camera::sCurrent = Render::Camera::sMain = nullptr;
        Require(SceneMgr::Get().SaveScene(*first), "bound HUD persists through Scene handler");
        Require(resources.ReloadAsset(first_asset._guid), "actual handler reload publishes only the Scene document before explicit safe reopen");
        auto replacement = SceneMgr::Get().OpenScene(first_path);
        Require(replacement != nullptr && replacement.get() != first.get() && replacement->AssetGuid() == first->AssetGuid() &&
                replacement->GameUIAssetGuid() == widget_guid, "save/reload preserves GUID and HUD in a distinct actual Scene instance");
        const u64 replacement_revision = replacement->EditRevision();
        Require(!EditorCommandManager::Get().Undo()._success && first->GameUIAssetGuid() == widget_guid && replacement->GameUIAssetGuid() == widget_guid &&
                replacement->EditRevision() == replacement_revision, "same-GUID replacement rejects old command without mutating either instance");
        const auto lifetime = first->LifetimeReference();
        SceneShutdownContext shutdown;
        shutdown._scripts = &ScriptSystem::Get();
        SceneMgr::Get().ShutdownScenes(shutdown);
        first.reset();
        Require(lifetime.expired() || lifetime.lock()->_scene == nullptr, "original command owner was actually destroyed");
        SceneMgr::Get().OpenScene(second_path);
        Require(!EditorCommandManager::Get().Undo()._success && second->GameUIAssetGuid().IsEmpty() && second->EditRevision() == second_revision,
                "destroyed original Scene rejects stale command without touching a new active Scene");
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        std::cerr << "FAIL: " << failure << '\n';
    }
    EditorCommandManager::Get().Clear();
    Render::Camera::sCurrent = Render::Camera::sMain = nullptr;
    Render::RenderPipeline::Register(nullptr);
    pipeline.reset();
    app.Finalize();
    LogMgr::Shutdown();
    std::ofstream(root / "report.json") << AutomationJson::Write(AutomationValue(AutomationObject{{"passed", AutomationValue(failure.empty())},
        {"checks", AutomationValue(s_checks)}, {"failure", AutomationValue(failure)}}));
    std::cout << "NativeUIAuthoringSmoke " << (failure.empty() ? "PASS" : "FAIL") << " (" << s_checks << " checks)\n";
    return failure.empty() ? 0 : 1;
}
